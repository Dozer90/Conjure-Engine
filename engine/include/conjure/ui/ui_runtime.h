#pragma once

#include "conjure/ui/context.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/providers.h"
#include "conjure/ui/value.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/platform/event.h"
#include "conjure/text/glyph_pool.h"

#include <cstddef>
#include <memory>
#include <string_view>
#include <vector>

// The game UI runtime (docs/design/19_ui_system.md 4, 6, 10.10, 16.4): its contexts and their instances, the
// subscriptions C# holds, the events queued for the next dispatch and the frame's draw data. The engine holds one
// (engine_context::ui, ui_subsystem) and drives it through the five steps of 4.1, all on the main thread:
//
//   step 1  route_event(event) for each pumped event (surface pixels); captures_pointer() settles the capture flags
//   step 2  take_events(records, payload) at scripting.ui_dispatch; Game code reads and stages values
//   step 3  publish(frameIndex): queued manager operations, then every staged value (engine.ui_publish)
//   step 4  update(): apply, bind, layout and paint the contexts with work (engine.ui_update)
//   step 5  draw_data_of(context) is copied into render_scene::uiLists (engine.ui_extract)
//
//   ui::ui_runtime runtime({});
//   CONJURE_TRY_ASSIGN(const ui::instance_handle hud, runtime.create_instance(ui::GAME_CONTEXT, document));
//   CONJURE_TRY(runtime.register_instance(ui::GAME_CONTEXT, "Gameplay", hud));
//   CONJURE_TRY(runtime.show_screen(hud));                         // presented at the next step 3
//
// Nothing a backend does runs frontend behaviour inline (4.3): writes are staged, manager operations are queued for
// step 3, events raised in step 4 wait for the next step 2.

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::ui {

    class ui_document;  // conjure/ui/ui_document.h: an imported UI document (its compiled program and contract)

    /// <summary>
    /// What a runtime starts with.
    /// </summary>
    struct runtime_desc {
        context_desc game = {};                                 // the GAME context; its kind must be GAME
        const image_metrics_provider *images = nullptr;         // may be set later; nullptr sizes images at zero
        const font_provider *fonts = nullptr;                   // may be set later; nullptr draws every label as tofu
        text::glyph_pool_desc pool = {};                        // ui.text's dynamic_pool_pages, rasterise_per_frame
        core::jobs::job_system *jobs = nullptr;                 // the workers glyphs rasterise on; nullptr: this thread
    };

    /// <summary>
    /// A C# subscription to one event of one instance (19 8.5): native keeps the managed slot and generation, never
    /// a delegate (03 D9).
    /// </summary>
    struct subscription_desc {
        instance_handle instance = {};
        member_index event = NO_MEMBER;         // the event's member index, a declared or a generated Changed event
        u32 managedSlot = 0;                    // the slot of the handler in the managed dispatcher's table
        u32 managedGeneration = 0;
        u32 ownerScript = 0;                    // the script slot that subscribed; 0 for none
    };

    /// <summary>
    /// One delivery of one queued occurrence to one live subscription (19 8.5), in delivery order, or one release of
    /// a subscription whose instance is gone (8.6). The engine copies these into the scripting layer's
    /// conjure_ui_event_record array (status PENDING, or RELEASED for a release); payloads share one blob.
    /// </summary>
    struct event_delivery {
        instance_handle instance = {};
        u32 managedSlot = 0;
        u32 managedGeneration = 0;
        u32 payloadOffset = 0;                  // into the payload blob take_events fills; 0 for a release
        u32 payloadSize = 0;                    // 0 for a release
        member_index event = NO_MEMBER;
        context_id context = context_id::NONE;
        change_method method = change_method::INDIRECT;
        u8 player = PLAYER_ANY;
        bool released = false;                  // the instance is gone: managed frees the slot and calls no handler
    };

    /// <summary>
    /// The most manager operations one context queues in a frame (19 16.4); a further one fails with QUEUE_FULL.
    /// </summary>
    inline constexpr u32 MAX_MANAGER_OPERATIONS = 4096;

    /// <summary>
    /// The most event occurrences one context holds for step 2 (19 4.5): while dispatch does not run (the editor is
    /// paused) the oldest are dropped past it, with one WARN per frame naming the count.
    /// </summary>
    inline constexpr u32 MAX_QUEUED_OCCURRENCES = 1024;

    /// <summary>
    /// Work counters since the runtime was created (19 10.10's push tests and the inspector): an idle frame moves
    /// none of them.
    /// </summary>
    struct runtime_counters {
        u64 instancesPublished = 0;     // instances visited by step 3
        u64 changesPublished = 0;
        u64 bindingsEvaluated = 0;      // step 4.2
        u64 occurrencesQueued = 0;      // events and Changed occurrences raised for step 2
        u64 layoutsRun = 0;             // instances laid out at 4.7
        u64 paintsRun = 0;              // instances painted at 4.8
        u64 managerOperations = 0;      // ShowScreen and later manager operations applied at step 3
    };

    /// <summary>
    /// The runtime. Owned by the thread that creates it (the main thread); calls from any other thread fail with
    /// WRONG_THREAD or assert. Not copyable or movable: the engine and the bindings keep a pointer to it.
    /// </summary>
    class CONJURE_API ui_runtime {
        private:
            struct state;
            std::unique_ptr<state> mState{};

        public:
            /// <summary>
            /// A runtime with its GAME context. A game context that is not of kind GAME, or whose scale policy is
            /// not MATCH_MIN, asserts and is created as the default.
            /// </summary>
            explicit ui_runtime(const runtime_desc &desc);
            ~ui_runtime();

            ui_runtime(const ui_runtime &) = delete;
            ui_runtime &operator=(const ui_runtime &) = delete;
            ui_runtime(ui_runtime &&) = delete;
            ui_runtime &operator=(ui_runtime &&) = delete;

        public:
            /// <summary>
            /// The GAME context.
            /// </summary>
            [[nodiscard]] ui_context &game_context() noexcept;

            /// <summary>
            /// The context of that id, or nullptr.
            /// </summary>
            [[nodiscard]] ui_context *find_context(context_id context) noexcept;

            /// <summary>
            /// Installs the image metrics provider layout asks (nullptr removes it); every measure is taken again.
            /// Main thread.
            /// </summary>
            void set_image_metrics_provider(const image_metrics_provider *provider) noexcept;

            /// <summary>
            /// Installs the font provider layout and paint ask (nullptr removes it: every label draws as tofu); every
            /// measure is taken again. Main thread.
            /// </summary>
            void set_font_provider(const font_provider *provider) noexcept;

            /// <summary>
            /// Sets the family that ends every font's fallback chain, for a character no family of the chain has (19
            /// 12.1.16); the tofu family for none. Shares the family's payload, so it need not outlive the call; every
            /// measure is taken again. Main thread.
            /// </summary>
            void set_global_font_fallback(const text::font_family &family) noexcept;

            /// <summary>
            /// Takes every measure again at the next step 4: an image changed size, so it may measure differently with
            /// no value written. Main thread.
            /// </summary>
            void invalidate_content() noexcept;

            /// <summary>
            /// invalidate_content() for fonts: a family finished loading, reloaded or went, or the default font
            /// changed. The glyphs of every label are also rasterised ahead again (19 12.1.8). Main thread.
            /// </summary>
            void invalidate_fonts() noexcept;

            /// <summary>
            /// The DYNAMIC glyph pool every context draws its text from: after step 4 the renderer uploads its
            /// dirty_pages(), and a draw command's glyph_page_ref names one of its pages.
            /// </summary>
            [[nodiscard]] const text::glyph_pool &glyph_pool() const noexcept;

            /// <summary>
            /// Sets a context's surface for this frame (19 6.5, 14.8); the engine passes the GAME surface each frame,
            /// the window's whole picture before a host maps one. Main thread.
            /// </summary>
            void set_surface(context_id context, const math::rect &surface) noexcept;

            /// <summary>
            /// Creates a hidden instance of an imported document in a context (19 6.2: STARTUP entries are created
            /// LOADED and hidden). Fails with WRONG_THREAD, CONTEXT_NOT_FOUND, INVALID_ARGUMENT (a document that holds
            /// no program), LIMIT_REACHED and the context's errors.
            /// </summary>
            [[nodiscard]] core::result<instance_handle> create_instance(
              context_id context,
              const ui_document &document
            );

            /// <summary>
            /// Destroys an instance at once; queued manager operations and queued occurrences naming it are dropped,
            /// and so are its subscriptions: the next take_events appends one released delivery for each (19 8.6),
            /// so managed frees their slots. Fails with WRONG_THREAD and INSTANCE_NOT_ALIVE.
            /// </summary>
            core::result<void> destroy_instance(instance_handle instance);

            /// <summary>
            /// Destroys every instance, subscription and queued occurrence of every context (Play stopping, 19 8.6),
            /// appending no released deliveries: the managed side is torn down with it.
            /// </summary>
            void destroy_all_instances();

            /// <summary>
            /// Registers an instance under a name in its context (19 6.1). Errors as ui_context::register_instance.
            /// </summary>
            [[nodiscard]] core::result<void> register_instance(
              context_id context,
              std::string_view name,
              instance_handle instance
            );

            /// <summary>
            /// The instance registered under 'name' in the context, or the null handle.
            /// </summary>
            [[nodiscard]] instance_handle find_registered(context_id context, std::string_view name) const noexcept;

            /// <summary>
            /// True while the instance lives (19 6.1: every native call revalidates).
            /// </summary>
            [[nodiscard]] bool is_alive(instance_handle instance) const noexcept;

            /// <summary>
            /// True when the live instance's contract hash is 'contractHash' (19 8.8). Fails with
            /// INSTANCE_NOT_ALIVE.
            /// </summary>
            [[nodiscard]] core::result<bool> matches(instance_handle instance, u64 contractHash) const;

            /// <summary>
            /// Stages a backend value (19 5.2, 4.3, 8.2) with origin BACKEND. 'contractHash' is the C# facade's: one
            /// u64 compare with the instance's, before the member index is read, fails with CONTRACT_MISMATCH and
            /// writes nothing, so a facade older than a reloaded document never writes the wrong slot. Every hash is
            /// checked; no value skips the check. Other errors as ui_context::stage.
            /// </summary>
            [[nodiscard]] core::result<void> set_value(
              instance_handle instance,
              u64 contractHash,
              member_index member,
              const value_view &value,
              u32 writerTag = 0
            );

            /// <summary>
            /// The value Game code reads (read-your-writes, 19 8.2). Fails with CONTRACT_MISMATCH as set_value, then
            /// as ui_context::read.
            /// </summary>
            [[nodiscard]] core::result<value_view> get_value(
              instance_handle instance,
              u64 contractHash,
              member_index member
            ) const;

            /// <summary>
            /// Subscribes a managed handler to an instance's event (19 8.5, 8.6). Fails with WRONG_THREAD,
            /// INSTANCE_NOT_ALIVE and UNKNOWN_MEMBER (no event of that index).
            /// </summary>
            [[nodiscard]] core::result<subscription_handle> subscribe(const subscription_desc &desc);

            /// <summary>
            /// Ends a subscription (19 8.6, UiSubscription.Dispose); occurrences already taken are not recalled. A
            /// subscription that is already gone (ended, released with its instance, or cleared at a Game reload)
            /// succeeds and changes nothing, so Dispose never throws for it. Fails with WRONG_THREAD only.
            /// </summary>
            core::result<void> unsubscribe(subscription_handle subscription);

            /// <summary>
            /// Drops every subscription of every context, appending no released deliveries and dropping the ones not
            /// yet taken (19 8.6: the Game assembly reloads, and managed has dropped every delegate and the slot
            /// table they name). Instances, stores and queued occurrences are untouched, so an occurrence queued
            /// before the reload reaches the subscriptions made after it at the next take_events, exactly once. Main
            /// thread.
            /// </summary>
            void clear_subscriptions();

            /// <summary>
            /// Queues ShowScreen (19 16.4): at the next step 3 the instance becomes its context's base screen,
            /// instantly, and the screen shown before is hidden and kept; showing the base screen again changes
            /// nothing. Fails with WRONG_THREAD, INSTANCE_NOT_ALIVE and QUEUE_FULL (MAX_MANAGER_OPERATIONS queued in
            /// the context this frame).
            /// </summary>
            [[nodiscard]] core::result<void> show_screen(instance_handle instance);

            /// <summary>
            /// The instance shown as its context's base screen, or the null handle.
            /// </summary>
            [[nodiscard]] instance_handle active_screen(context_id context) const noexcept;

            /// <summary>
            /// Step 1 (19 4.2, 14.2): routes one pumped event to the GAME context, pointer positions in its surface
            /// pixels. A left press on a button of the shown screen arms it and returns true; the release over the
            /// same button is its click, which runs the button's routes (emit queues the event for step 2) and returns
            /// false, as releases and level events always do. While the context's surface is empty, every event but
            /// focus and cursor enter or leave is ignored, and an armed press is forgotten.
            /// </summary>
            [[nodiscard]] bool route_event(const platform::event &event);

            /// <summary>
            /// True when the pointer is over an interactive element of the GAME context (19 4.2, UI.CapturesPointer).
            /// </summary>
            [[nodiscard]] bool captures_pointer() const noexcept;

            /// <summary>
            /// Step 2a (19 8.5, 8.6): the released deliveries of subscriptions whose instance was destroyed since the
            /// last call, then every queued occurrence fanned out to the subscriptions live now, in delivery order,
            /// into 'records' and 'payload' (both cleared first, capacity kept); empties both queues. Returns the
            /// number of records.
            /// </summary>
            u32 take_events(std::vector<event_delivery> &records, std::vector<std::byte> &payload);

            /// <summary>
            /// Step 3 (19 4.1, 5.1, 16.4): applies queued manager operations, then publishes every staged value;
            /// Changed occurrences are queued for members with a live subscription. Returns the number of changes.
            /// </summary>
            u32 publish(u64 frameIndex);

            /// <summary>
            /// Step 4 (19 4.1, 10.4): 4.1 apply, 4.2 bind (only bindings whose sources changed), 4.7 layout and 4.8
            /// paint of the contexts with work; a context with an empty surface keeps its layout, paints nothing and
            /// forgets an armed press.
            /// </summary>
            void update(f32 deltaSeconds);

            /// <summary>
            /// The context's paint of the last update, or nullptr for an unknown context.
            /// </summary>
            [[nodiscard]] const draw_data *draw_data_of(context_id context) const noexcept;

            /// <summary>
            /// The work counters.
            /// </summary>
            [[nodiscard]] const runtime_counters &counters() const noexcept;
    };
}
