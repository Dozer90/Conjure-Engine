#pragma once

#include "conjure/ui/handles.h"
#include "conjure/ui/instance.h"
#include "conjure/ui/store.h"
#include "conjure/ui/value.h"

#include "conjure/core/api.h"
#include "conjure/core/containers/slot_map.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// A UI context (docs/design/19_ui_system.md 6.5): a surface, the instances shown on it and the names they are
// registered under. The runtime holds the game's own context and those a split screen or a preview adds
// (ui_runtime::create_context); in-world panels are a later kind. A context is owned by the thread that created it (the
// main thread): a value write or read from any other thread fails with WRONG_THREAD (4.3), so nothing is ever applied
// inline from a worker.
//
//   ui::ui_context &game = runtime.game_context();
//   CONJURE_TRY_ASSIGN(const ui::instance_handle hud, game.create_instance(desc));
//   CONJURE_TRY(game.register_instance("Gameplay", hud));
//   CONJURE_TRY(game.stage(hud, SCORE, ui::value_view::of_int(10), ui::change_origin::BACKEND, {}));
//   game.publish(frameIndex, sink);                               // step 3: visits only instances written to

namespace conjure::ui {

    /// <summary>
    /// What a context serves (19 6.5).
    /// </summary>
    enum class context_kind : u8 {
        GAME,       // the game's own UI on the game picture
        PREVIEW,    // an editor preview drawing into its own target
        PANEL       // an in-world panel
    };

    /// <summary>
    /// The owning player of a context every player's input reaches (19 6.5).
    /// </summary>
    inline constexpr u8 PLAYER_ANY = 0xFF;

    /// <summary>
    /// The players a context can belong to: 0 to 3.
    /// </summary>
    inline constexpr u8 MAX_PLAYERS = 4;

    /// <summary>
    /// How reference units become surface pixels (19 11.3).
    /// </summary>
    enum class scale_policy : u8 {
        MATCH_MIN,      // the smaller of the two axis ratios, so a HUD fits at any aspect
        MATCH_HEIGHT,   // the vertical ratio: from 16:9 to 32:9 everything keeps its height, and the width grows
        PHYSICAL        // the operating system's scale (contentScale): a unit has one size on any window
    };

    /// <summary>
    /// Safe-area insets in surface pixels, zero on desktop (19 6.5, 11.3).
    /// </summary>
    struct insets {
        f32 left = 0.0f;
        f32 top = 0.0f;
        f32 right = 0.0f;
        f32 bottom = 0.0f;

        [[nodiscard]] bool operator==(const insets &) const noexcept = default;
    };

    /// <summary>
    /// The settings a context is created with (19 6.5).
    /// </summary>
    struct context_desc {
        math::rect surface = {};                                // game-screen pixels; empty until the host sets one
        math::vec2 referenceSize = math::vec2(1920.0f, 1080.0f);
        insets safeArea = {};
        renderer_target_ref target = {};                        // the null reference is the game view
        context_kind kind = context_kind::GAME;
        scale_policy scalePolicy = scale_policy::MATCH_MIN;
        u8 owningPlayer = PLAYER_ANY;                           // 0-3, or PLAYER_ANY
        f32 contentScale = 1.0f;                                // the window's OS scale (DPI / 96), for PHYSICAL
    };

    /// <summary>
    /// A context: its instances, registrations, dirty-instance list and surface. Not copyable or movable: the
    /// runtime hands out references to it.
    /// </summary>
    class CONJURE_API ui_context {
        private:
            struct registration {
                std::string name = {};
                instance_handle instance = {};
            };

            core::slot_map<ui_instance> mInstances = {};        // keys become handles with the context id added
            std::vector<instance_handle> mDirtyInstances = {};  // first staged write of a frame appends; capacity kept
            std::vector<registration> mRegistrations = {};
            context_desc mDesc = {};
            math::rect mLayoutSurface = {};                     // the last non-empty surface (6.5)
            std::thread::id mOwnerThread = {};
            context_id mId = context_id::NONE;
            bool mHasLayoutSurface = false;
            bool mPublishing = false;                           // inside publish(): the sink may not change the context

        public:
            /// <summary>
            /// A context named 'id', owned by the calling thread. 'id' NONE asserts. Its handles carry 'id', so
            /// another context's handle is never alive here.
            /// </summary>
            ui_context(context_id id, const context_desc &desc);
            ~ui_context();

            ui_context(const ui_context &) = delete;
            ui_context &operator=(const ui_context &) = delete;
            ui_context(ui_context &&) = delete;
            ui_context &operator=(ui_context &&) = delete;

        public:
            /// <summary>
            /// Starts over as a new context of the same id: every instance and registration is destroyed and no surface
            /// is known but the one 'desc' names. A handle from before stays dead. Owner thread only, outside publish.
            /// </summary>
            void reset(const context_desc &desc);

            /// <summary>
            /// The context's id.
            /// </summary>
            [[nodiscard]] context_id id() const noexcept {
                return mId;
            }

            /// <summary>
            /// The settings the context was created with; the surface, the safe area and the content scale are the
            /// ones last set.
            /// </summary>
            [[nodiscard]] const context_desc &desc() const noexcept {
                return mDesc;
            }

            /// <summary>
            /// True on the thread that created the context.
            /// </summary>
            [[nodiscard]] bool is_owner_thread() const noexcept;

            /// <summary>
            /// Creates an instance with every member at its default and returns its handle. Fails with
            /// WRONG_THREAD, LIMIT_REACHED (MAX_INSTANCES_PER_CONTEXT live instances) and INVALID_STATE (inside
            /// publish).
            /// </summary>
            [[nodiscard]] core::result<instance_handle> create_instance(const instance_desc &desc);

            /// <summary>
            /// Destroys an instance at once (19 16.4: the handle is invalid from the call) and removes every
            /// registration naming it. Fails with WRONG_THREAD, INSTANCE_NOT_ALIVE and INVALID_STATE (inside
            /// publish).
            /// </summary>
            core::result<void> destroy_instance(instance_handle instance);

            /// <summary>
            /// Destroys every instance and registration (Play stopping, shutdown). Owner thread only, outside
            /// publish.
            /// </summary>
            void destroy_all_instances();

            /// <summary>
            /// True while the handle's instance lives in this context.
            /// </summary>
            [[nodiscard]] bool is_alive(instance_handle instance) const noexcept;

            /// <summary>
            /// The instance, or nullptr for a stale or null handle. The pointer lives until the next create or
            /// destroy.
            /// </summary>
            [[nodiscard]] ui_instance *find(instance_handle instance) noexcept;

            /// <summary>
            /// The instance, read-only, or nullptr.
            /// </summary>
            [[nodiscard]] const ui_instance *find(instance_handle instance) const noexcept;

            /// <summary>
            /// The number of live instances.
            /// </summary>
            [[nodiscard]] usize instance_count() const noexcept {
                return mInstances.size();
            }

            /// <summary>
            /// Registers an instance under a name (19 6.1, 6.2). Fails with WRONG_THREAD, INVALID_ARGUMENT (an empty
            /// name), INSTANCE_NOT_ALIVE, ALREADY_REGISTERED (the name is taken; the existing registration stays) and
            /// INVALID_STATE (inside publish). One instance may have several names.
            /// </summary>
            [[nodiscard]] core::result<void> register_instance(std::string_view name, instance_handle instance);

            /// <summary>
            /// The instance registered under 'name', or the null handle (an empty registration). The handle may be
            /// stale only if the caller kept it past a destroy; the context drops registrations of destroyed
            /// instances.
            /// </summary>
            [[nodiscard]] instance_handle find_registered(std::string_view name) const noexcept;

            /// <summary>
            /// Stages a value (19 5.2, 4.3), as presentation_store::stage, after checking the thread and the handle:
            /// fails with WRONG_THREAD, INSTANCE_NOT_ALIVE, INVALID_STATE (inside publish) and the store's errors.
            /// An instance's first staged write in a frame puts it on the dirty-instance list. The context checks no
            /// contract hash: ui_runtime checks the C# facade's hash before it stages (8.8), and editor and protocol
            /// writes name members by the instance's own contract.
            /// </summary>
            [[nodiscard]] core::result<void> stage(
              instance_handle instance,
              member_index member,
              const value_view &value,
              change_origin origin,
              const change_cause &cause,
              u32 writerTag = 0
            );

            /// <summary>
            /// The value Game code reads (read-your-writes, 19 5.2). Fails with WRONG_THREAD, INSTANCE_NOT_ALIVE and
            /// UNKNOWN_MEMBER; like stage(), it checks no contract hash. A STRING views the store's bytes until the
            /// member's next write or publication.
            /// </summary>
            [[nodiscard]] core::result<value_view> read(instance_handle instance, member_index member) const;

            /// <summary>
            /// Step 3 (19 5.1, 10.10): publishes the instances on the dirty-instance list, in the order of their
            /// first staged write, and empties it; an idle frame visits no instance. Returns the number of changes.
            /// While it runs, the sink's calls to stage, create_instance, destroy_instance, destroy_all_instances,
            /// register_instance and publish assert and are refused (INVALID_STATE; publish returns 0).
            /// </summary>
            u32 publish(u64 frameIndex, change_sink &changes);

            /// <summary>
            /// The instances holding staged values, in the order of their first staged write this frame.
            /// </summary>
            [[nodiscard]] std::span<const instance_handle> dirty_instances() const noexcept {
                return mDirtyInstances;
            }

            /// <summary>
            /// Sets the surface for this frame (19 6.5). An empty surface keeps the last non-empty one for layout and
            /// hit testing.
            /// </summary>
            void set_surface(const math::rect &surface) noexcept;

            /// <summary>
            /// The surface last set; may be empty.
            /// </summary>
            [[nodiscard]] const math::rect &surface() const noexcept {
                return mDesc.surface;
            }

            /// <summary>
            /// True when the surface last set has no area: layout, paint and pointer input skip the context.
            /// </summary>
            [[nodiscard]] bool surface_is_empty() const noexcept {
                return mDesc.surface.is_empty();
            }

            /// <summary>
            /// The surface layout uses: the last non-empty one set. False before the first.
            /// </summary>
            [[nodiscard]] bool has_layout_surface() const noexcept {
                return mHasLayoutSurface;
            }

            /// <summary>
            /// The last non-empty surface; empty before the first.
            /// </summary>
            [[nodiscard]] const math::rect &layout_surface() const noexcept {
                return mLayoutSurface;
            }

            /// <summary>
            /// Sets what a safe_area container keeps clear at each edge of the surface, in surface pixels (19 11.3): a
            /// television's overscan, or a preview of it. A negative or unordered inset counts as 0.
            /// </summary>
            void set_safe_area(const insets &safeArea) noexcept;

            /// <summary>
            /// Sets how a unit's size follows from the surface (19 11.3). A reference size with a side that is not a
            /// finite number above 0 changes nothing.
            /// </summary>
            void set_scaling(scale_policy policy, math::vec2 referenceSize) noexcept;

            /// <summary>
            /// Sets the OS scale of the window the context shows in, which PHYSICAL multiplies by. One that is not a
            /// finite number above 0 changes nothing.
            /// </summary>
            void set_content_scale(f32 contentScale) noexcept;

            /// <summary>
            /// Surface pixels per reference unit under the context's policy (19 11.3) on the layout surface; 0 before
            /// the first non-empty surface.
            /// </summary>
            [[nodiscard]] f32 scale() const noexcept;

            /// <summary>
            /// scale() for a document that is laid out in 'frame', a part of the layout surface (its root's aspect
            /// frame, 19 11.3): MATCH_MIN and MATCH_HEIGHT measure the frame instead of the surface.
            /// </summary>
            [[nodiscard]] f32 scale_in(const math::rect &frame) const noexcept;

        private:
            void apply_desc(const context_desc &desc) noexcept;
    };
}
