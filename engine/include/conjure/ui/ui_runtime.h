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
#include <optional>
#include <span>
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

namespace conjure::platform {
    enum class cursor_mode : u8;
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
    /// A second display's geometry and the private pages its dynamic text uses. Upload those pages separately
    /// from the runtime's live pool. The picture owns its data even after the screen closes.
    /// </summary>
    struct surface_paint {
        draw_data data = {};
        text::glyph_pool glyphs = {};
    };

    /// <summary>
    /// A C# subscription to one event of one instance (19 8.5): native keeps the managed slot and generation, never
    /// a delegate (03 D9).
    /// </summary>
    struct subscription_desc {
        instance_handle instance = {};
        member_index event = NO_MEMBER;         // the event's member index, a declared or a generated Changed event
        u64 contractHash = 0;                   // the contract the index is of, the instance's or a base's; 0: its own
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
    /// What a finder found (19 6.3, 8.3): a finder reports and never fails. The values are stable.
    /// </summary>
    enum class lookup_status : u8 {
        OK,
        NOT_FOUND,              // nothing in the instance's document has the name
        NOT_EXPOSED,            // something has it that the contract does not expose
        AMBIGUOUS,              // several rows of a repeat have it
        KIND_MISMATCH,          // what has the name is of another kind than the finder looks for
        CONTRACT_MISMATCH,      // the widget's contract is not the one asked for
        INSTANCE_NOT_ALIVE
    };

    /// <summary>
    /// What an exposed element is, which decides the C# type that shows it.
    /// </summary>
    enum class element_type : u8 {
        PANEL,
        IMAGE,
        LABEL,
        BUTTON,
        CONTAINER       // a stack, a grid or another node that lays its children out
    };

    /// <summary>
    /// What Game code reads and writes of an exposed element (19 7.1).
    /// </summary>
    enum class element_property : u8 {
        VISIBLE,        // BOOL, every type
        ENABLED,        // BOOL, a button
        LABEL_TEXT,     // STRING, a label
        COLOUR,         // COLOUR, every type but a container
        IMAGE,          // ASSET, an image
        VALUE           // no element of this version has one
    };

    /// <summary>
    /// An exposed property found by name.
    /// </summary>
    struct param_lookup {
        lookup_status status = lookup_status::NOT_FOUND;
        value_kind kind = value_kind::BOOL;                 // the rest only with OK
        member_direction direction = member_direction::SHARED;
        member_index member = NO_MEMBER;
        // What tells the type from another of its kind: for ENUM, RECORD and LIST the hash of the enum or the record,
        // which the generated C# type has too; for ASSET 1 an image, 2 a document, 3 audio, 4 a font and 0 any.
        u64 typeHash = 0;
    };

    /// <summary>
    /// An exposed element found by name.
    /// </summary>
    struct element_lookup {
        lookup_status status = lookup_status::NOT_FOUND;
        element_type type = element_type::PANEL;            // the rest only with OK
        element_handle element = {};
    };

    /// <summary>
    /// The most contexts a runtime has at a time.
    /// </summary>
    inline constexpr u32 MAX_CONTEXTS = 256;

    /// <summary>
    /// The most manager operations one context queues in a frame (19 16.4); a further one fails with QUEUE_FULL.
    /// </summary>
    inline constexpr u32 MAX_MANAGER_OPERATIONS = 4096;

    /// <summary>
    /// The most element properties Game code writes of one instance in a frame that are no members of its contract
    /// (set_element); a further one fails with QUEUE_FULL.
    /// </summary>
    inline constexpr u32 MAX_ELEMENT_WRITES = 4096;

    /// <summary>
    /// The most event occurrences a runtime's contexts hold for step 2 (19 4.5), in one queue that keeps their order:
    /// while dispatch does not run (the editor is paused) the oldest are dropped past it, with one WARN per frame
    /// naming the count.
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
            /// A runtime with its GAME context. A game context that is not of kind GAME, or that create_context would
            /// refuse, asserts and is created as the default.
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
            /// Adds a context (19 6.5): one of kind GAME for a player of a split screen, whose surface is that player's
            /// part of the game picture, or a PREVIEW with a target of its own. Contexts are drawn, and asked for the
            /// pointer from the last one on, in the order of their ids. Fails with WRONG_THREAD, NOT_YET_SUPPORTED (a
            /// PANEL), INVALID_ARGUMENT (a player that is neither below MAX_PLAYERS nor PLAYER_ANY, a reference size
            /// that is not finite and above 0) and LIMIT_REACHED (MAX_CONTEXTS).
            /// </summary>
            [[nodiscard]] core::result<context_id> create_context(const context_desc &desc);

            /// <summary>
            /// Destroys a context and its instances, each as destroy_instance does. Its id may be given out again;
            /// handles from before stay dead. Fails with WRONG_THREAD, CONTEXT_NOT_FOUND and INVALID_ARGUMENT (the
            /// GAME context, which lives as long as the runtime).
            /// </summary>
            core::result<void> destroy_context(context_id context);

            /// <summary>
            /// The ids of the live contexts, the GAME context's first, in the order they are drawn. Valid until a
            /// context is created or destroyed.
            /// </summary>
            [[nodiscard]] std::span<const context_id> contexts() const noexcept;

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
            /// Sets what a context's safe_area containers keep clear at each edge of its surface, in pixels (19 11.3).
            /// Main thread.
            /// </summary>
            void set_safe_area(context_id context, const insets &safeArea) noexcept;

            /// <summary>
            /// Sets the OS scale of the window the contexts show in, by which one that scales PHYSICAL multiplies (19
            /// 11.3); the engine passes it each frame. Main thread.
            /// </summary>
            void set_content_scale(f32 contentScale) noexcept;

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
            /// Destroys the instances of the GAME context, and every other context but the previews, with their
            /// subscriptions and queued occurrences (Play stopping, 19 8.6). No released deliveries are appended: the
            /// managed side is torn down with it. The editor's previews stay as they are (19 17.3).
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
            /// True when 'contractHash' is the live instance's contract (19 8.8) or one that it extends (18.9): a
            /// facade of a base works on every widget derived from it, its member indices with it. Fails with
            /// INSTANCE_NOT_ALIVE.
            /// </summary>
            [[nodiscard]] core::result<bool> matches(instance_handle instance, u64 contractHash) const;

            /// <summary>
            /// Stages a backend value (19 5.2, 4.3, 8.2) with origin BACKEND. 'contractHash' is the C# facade's, whose
            /// index 'member' is: one that does not match (matches) fails with CONTRACT_MISMATCH and
            /// writes nothing, so a facade older than a reloaded document never writes the wrong slot. Every hash is
            /// checked; no value skips the check. A member of an exposed element that a binding writes fails with
            /// BINDING_OWNED. Other errors as ui_context::stage.
            /// </summary>
            [[nodiscard]] core::result<void> set_value(
              instance_handle instance,
              u64 contractHash,
              member_index member,
              const value_view &value,
              u32 writerTag = 0
            );

            /// <summary>
            /// The value Game code reads (read-your-writes, 19 8.2); for a member of an exposed element that a binding
            /// writes, what the binding last gave it. Fails with CONTRACT_MISMATCH as set_value, then as
            /// ui_context::read.
            /// </summary>
            [[nodiscard]] core::result<value_view> get_value(
              instance_handle instance,
              u64 contractHash,
              member_index member
            ) const;

            /// <summary>
            /// The exposed property of that name (19 6.3); KIND_MISMATCH for an exposed event or element, NOT_EXPOSED
            /// for a node the contract does not list. Main thread, as the finders below.
            /// </summary>
            [[nodiscard]] param_lookup find_param(instance_handle instance, std::string_view name) const;

            /// <summary>
            /// The exposed element at 'path' (19 6.3): its name, or names with '/' between them where the earlier ones
            /// are scopes of their own, which no element of this version is. The statuses are find_param's.
            /// </summary>
            [[nodiscard]] element_lookup find_element(instance_handle instance, std::string_view path) const;

            /// <summary>
            /// Every exposed element at 'path', those of a repeat's rows each, into 'elements' as far as it reaches.
            /// Returns how many there are.
            /// </summary>
            u32 find_elements(
              instance_handle instance,
              std::string_view path,
              std::span<element_handle> elements
            ) const;

            /// <summary>
            /// The instances of a context whose contract matches (matches; 19 6.4), shown or not, into 'instances' as
            /// far as it reaches. Returns how many there are.
            /// </summary>
            u32 find_instances(context_id context, u64 contractHash, std::span<instance_handle> instances) const;

            /// <summary>
            /// Writes a property of an exposed element (19 5.2). One the contract lists is that member: it is staged as
            /// set_value stages it. Another waits in the instance's queue for the next step 4.1; the last write of a
            /// frame stands. Fails with WRONG_THREAD, INSTANCE_NOT_ALIVE, ELEMENT_NOT_ALIVE, NOT_EXPOSED,
            /// UNKNOWN_MEMBER (a property its type lacks), KIND_MISMATCH, INVALID_ARGUMENT (a STRING over
            /// MAX_STRING_BYTES), BINDING_OWNED and QUEUE_FULL (MAX_ELEMENT_WRITES).
            /// </summary>
            [[nodiscard]] core::result<void> set_element(
              element_handle element,
              element_property property,
              const value_view &value,
              u32 writerTag = 0
            );

            /// <summary>
            /// The value of an exposed element's property: the one written this frame, if any, else the one it shows. A
            /// STRING views bytes that live until the property's next write or the next frame step. Fails as
            /// set_element does for the handle and the property.
            /// </summary>
            [[nodiscard]] core::result<value_view> get_element(element_handle element, element_property property) const;

            /// <summary>
            /// Subscribes a managed handler to an instance's event (19 8.5, 8.6), an event of the contract or the
            /// Changed event of a property. Fails with WRONG_THREAD, INSTANCE_NOT_ALIVE and UNKNOWN_MEMBER (no event of
            /// that index; an exposed element's member has none).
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
            /// Presents the registry's initial SCREEN immediately, before the first OnCreate. The context must be
            /// empty of screens, modals, and queued operations. Use show_screen for subsequent changes.
            /// </summary>
            [[nodiscard]] core::result<void> show_start_screen(instance_handle instance);

            /// <summary>
            /// The instance shown as its context's base screen, or the null handle.
            /// </summary>
            [[nodiscard]] instance_handle active_screen(context_id context) const noexcept;

            /// <summary>
            /// Queues a modal over this context's screen. Duplicates and a seventeenth modal are refused.
            /// </summary>
            [[nodiscard]] core::result<void> push_modal(instance_handle instance);

            /// <summary>
            /// Queues closing the top modal in the game's context, or the named modal in its own context if it
            /// still tops the projected stack. Returns false when there is no matching modal.
            /// </summary>
            [[nodiscard]] core::result<bool> pop_modal(instance_handle expected = {});

            /// <summary>
            /// Hides an instance at publication. A hidden modal takes its descendants with it. Values are kept.
            /// </summary>
            [[nodiscard]] core::result<void> hide(instance_handle instance);

            /// <summary>
            /// The highest published modal, or the null handle.
            /// </summary>
            [[nodiscard]] instance_handle top_modal(context_id context) const noexcept;

            /// <summary>
            /// Sets the window cursor mode before routing its events. A change resets the movement baseline.
            /// A disabled cursor reports virtual positions which cannot target controls.
            /// </summary>
            void set_cursor_mode(platform::cursor_mode mode) noexcept;

            /// <summary>
            /// Step 1 (19 4.2, 6.5, 14.2): routes one pumped event to the game's contexts the mouse belongs to, those
            /// of player 0 and of any player; positions are pixels of the game picture, which their surfaces are parts
            /// of. A left press on a button of a shown screen arms it and returns true; where contexts lie over one
            /// another, the one drawn last is asked first and a press it takes goes no further. The release over the
            /// same button is its click, which runs the button's routes (emit queues the event for step 2, with the
            /// context and acting player). Releases and level events always reach the game. Keyboard and mouse
            /// act as player 0. A pad navigates its player's menu or a shared one, with its own focus and repeat.
            /// An empty surface takes no press and forgets an armed one. When shown it knows the last pointer.
            /// </summary>
            [[nodiscard]] bool route_event(const platform::event &event);

            /// <summary>
            /// True when the pointer is over an interactive element of a context route_event asks (19 4.2,
            /// UI.CapturesPointer).
            /// </summary>
            [[nodiscard]] bool captures_pointer() const noexcept;

            /// <summary>
            /// Whether the game has a menu which takes navigation. Stick levels still reach gameplay.
            /// </summary>
            [[nodiscard]] bool captures_navigation() const noexcept;

            /// <summary>
            /// Advances held directions after the pump, on the unscaled UI clock.
            /// </summary>
            void route_tick(f32 seconds);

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
            /// Step 4 (19 4.1, 10.4): 4.1 apply (what Game code wrote of exposed elements), 4.2 bind (only bindings
            /// whose sources changed), 4.7 layout and 4.8 paint of the contexts with work; a context with an empty
            /// surface keeps its layout, paints nothing and forgets an armed press.
            /// </summary>
            void update(f32 deltaSeconds);

            /// <summary>
            /// Fit the screens already presented to a host's new surface between update and extraction. Reuses the
            /// controls and glyph pages of this frame without advancing input, bindings or the glyph pool. Only
            /// between two non-empty surfaces of different sizes. Owner thread.
            /// </summary>
            void refit_surface(context_id context, const math::rect &surface);

            /// <summary>
            /// The context's paint of the last update, or nullptr for an unknown context.
            /// </summary>
            [[nodiscard]] const draw_data *draw_data_of(context_id context) const noexcept;

            /// <summary>
            /// After update, lay out the presented screens for another display in its own pixels. Keeps the current
            /// values and control states without advancing the UI or changing input or the live layout. Call on the
            /// owner thread. An empty surface, unknown context, or empty stack returns no picture.
            /// </summary>
            [[nodiscard]] std::optional<surface_paint> paint_surface(context_id context, math::rect surface) const;

            /// <summary>
            /// The work counters.
            /// </summary>
            [[nodiscard]] const runtime_counters &counters() const noexcept;
    };
}
