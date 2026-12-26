#pragma once

#include "conjure/bindings/native_api_entries.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/event.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_subsystem.h"

#include <memory>
#include <string_view>

// Startup step 16 (docs/design/15_bindings.md 3.1, 4.2, B9): the subsystem that fills the bindings-owned
// native entries before scripting's post_startup runs the handshake, wraps the table in counting thunks
// outside Distribution (the core entries through script_runtime::on_core_entries_filled, before the game
// assembly loads), owns the asset residency scripts request through asset_load / asset_release and
// clears it when an unload leaves no other entity alive. The executables add it with
// application.add_subsystem(std::make_unique<scripting_bindings_subsystem>()) before initialise().

namespace conjure::bindings {

    /// <summary>
    /// The asset handles scripts hold through asset_load, keyed by uuid (B9). Repeat holds of one uuid are
    /// no-ops; release drops the handle (the slot stays, 05_assets.md). Main thread only.
    /// </summary>
    class CONJURE_API script_residency {
        private:
            core::flat_hash_map<core::uuid, assets::asset_handle> mHandles = {};

        public:
            script_residency();
            ~script_residency();

            script_residency(const script_residency &) = delete;
            script_residency &operator=(const script_residency &) = delete;

        public:
            /// <summary>
            /// Keeps the handle under its uuid; a uuid already held keeps its first handle. False for an
            /// unbound handle or the null uuid.
            /// </summary>
            bool hold(const core::uuid &id, assets::asset_handle handle);

            /// <summary>
            /// Drops the handle of a uuid. False when none was held.
            /// </summary>
            bool release(const core::uuid &id) noexcept;

            /// <summary>
            /// True while a handle is held for the uuid.
            /// </summary>
            [[nodiscard]] bool holds(const core::uuid &id) const noexcept;

            /// <summary>
            /// Drops every handle.
            /// </summary>
            void clear() noexcept;

            /// <summary>
            /// Handles held.
            /// </summary>
            [[nodiscard]] usize size() const noexcept;
    };

    class CONJURE_API scripting_bindings_subsystem final : public engine::engine_subsystem {
        private:
            binding_context mContext = {};
            script_residency mResidency = {};
            std::unique_ptr<detail::mesh_assignments> mMeshAssignments = nullptr;
            core::event_subscription mUnloadSubscription = {};
            bool mFilled = false;

        public:
            scripting_bindings_subsystem();
            ~scripting_bindings_subsystem() override;

        public:
            /// <summary>
            /// "bindings".
            /// </summary>
            [[nodiscard]] std::string_view name() const noexcept override;

            /// <summary>
            /// Step 16 (3.1): nothing to do without a script runtime; otherwise builds the binding_context from
            /// the engine_context, fills the owned slots, wraps every filled slot with counting thunks outside
            /// Distribution, verifies that no owned slot is null (TABLE_INCOMPLETE unwinds the startup), binds
            /// script_runtime::on_core_entries_filled to wrap_with_counters, so the core slots that scripting's
            /// initialise fills at step 17 are wrapped before the game assembly loads (its script_register_class,
            /// script_register_field and component_register_managed calls are counted), and subscribes to
            /// scene_manager::on_before_unload to clear the residency once nothing outside the unloading subtrees
            /// survives (unload_all's final pass, or a scene whose subtrees are every entity of the world): a hold
            /// records no scene, so an unload that leaves other entities alive (another scene's, an unsaved scene's
            /// authored ones, or ones scripts spawned) keeps every hold.
            /// </summary>
            [[nodiscard]] core::result<void> startup(engine::engine_context &context) override;

            /// <summary>
            /// Re-installs the counting thunks and the query_end hook when a core refill that bypassed
            /// on_core_entries_filled dropped them (is_scope_hook_installed), clears the last-error buffer and the
            /// per-frame rate-limit bits of the entry failure logs, and applies the scene fixups a force-closed
            /// scope left behind.
            /// </summary>
            void begin_frame(engine::engine_context &context) override;

            /// <summary>
            /// Unbinds script_runtime::on_core_entries_filled, drops the residency and the subscription and forgets
            /// the active context. Safe after a failed or never attempted startup and when called twice.
            /// </summary>
            void shutdown(engine::engine_context &context) override;

            /// <summary>
            /// The context the table was filled from (every pointer null before startup).
            /// </summary>
            [[nodiscard]] const binding_context &context() const noexcept {
                return mContext;
            }

            /// <summary>
            /// The handles scripts hold through asset_load.
            /// </summary>
            [[nodiscard]] script_residency &residency() noexcept {
                return mResidency;
            }

            /// <summary>
            /// True once startup filled the table (false when scripting was disabled).
            /// </summary>
            [[nodiscard]] bool is_filled() const noexcept {
                return mFilled;
            }

            /// <summary>
            /// The residency the active entries use (asset_load / asset_release), or nullptr when no
            /// subsystem started. Tests without an application install one with set_active_residency.
            /// </summary>
            [[nodiscard]] static script_residency *active_residency() noexcept;

            /// <summary>
            /// Installs (or, with nullptr, removes) the residency the entries use.
            /// </summary>
            static void set_active_residency(script_residency *residency) noexcept;
    };
}
