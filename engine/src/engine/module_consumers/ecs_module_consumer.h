#pragma once

#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/modules/module_consumer.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"

#include <functional>
#include <span>
#include <vector>

// The ECS module consumer (docs/design/07_modules.md D3, D6, 3.6, 9; R2, R19): turns the trivially
// copyable ecs::component_type_desc / ecs::system_extension_desc records a module registered into
// component_registry::register_described and scheduler::add_system calls, records ownership for the
// inspector, counts live instances and strips them on unload.
//
// Access sets: a system record names the components it reads and writes. The names become the system's
// resolveAccess hook, which the scheduler calls when the system is added and again whenever the registry
// has gained component types (docs/design/01_ecs.md D15). A name the registry does not know at attach is
// therefore no load failure (it is what a component of an absent optional dependency looks like): attach()
// logs one WARN per such name and the system gains the access when a component of that name is registered.
// A misspelt name stays a warning for good.
//
// Reload snapshot: component ids are assigned per name and never reused, and a module whose layout changed
// is refused with NAME_CONFLICT at validate(), so the columns of a trivially copyable component can stay in
// their chunks across a reload (the id, size and alignment are the same afterwards). Only the names are
// stored in the reload_context; non-trivial components (whose ops point into module code) are stripped.
// This replaces the column-blob snapshot of 07_modules.md 3.6 with a cheaper invariant that holds by
// construction; engine/src/engine/README.md records the deviation.
//
// Component code across unload and reload (code sweep A14-3): a type that is not trivially copyable, or has
// serializer hooks, points into the code of the binary that registered it first. A module "supplies" the types
// it registered first, and those it takes over. Before its binary closes, detach hands each supplied type to
// another loaded module that registered the same type (component_registry::rebind_ops), or else takes the code
// out (component_registry::detach_ops): the type stays registered but unavailable, so no instance of it is made
// and a scene keeps its data as unresolved. The next attach of a binary that registers the type, the same
// module reloaded or another one, gives it that binary's code (rebind_ops). When the registry refuses the
// detach, the record stays and live_use_count keeps counting it, so the module manager keeps the binary
// resident (FAULTED) rather than close it under the type.
//
// A supplied type without code (code sweep F008): a trivially copyable type described by reflection points at
// nothing in its binary, but the registry holds what that binary said about it: the bytes a new component starts
// from (its member initialisers) and its field description. Such a type keeps working when its supplier detaches,
// and its columns stay in place across a reload, so its code is not taken out. Detach still hands it to another
// loaded module that registered it; with none, the consumer remembers it as waiting for a supplier (mOrphaned).
// The next attach of a record of that name takes it over through rebind_ops, as for a type with code: a module
// rebuilt with other initialisers starts new components from the new values after its reload, with no engine
// restart. A member that was renamed, moved or retyped does need one: the process-wide reflection registry keeps
// the first description of a name, so the rebuilt module's record arrives without a description and is accepted
// neither as a take-over nor as a registration. Until the restart the component keeps its old description and
// values and is not this module's (components_of leaves it out), and a WARN says that a reload will not help.
// A type the engine registered itself is never supplied by a module and never taken over. When the registry
// refuses the take-over because it is busy, the type keeps what it has, with a WARN, until the next reload.
// rebind_ops and detach_ops run only at a quiescent point, so the engine holds the registry
// (component_registry::hold_for_redefinition) across every module request it applies (application::run_frame) and
// across the unload at shutdown: an off-thread reader that starts between can_detach and those steps waits
// instead of making them fail. A caller that drives the module_manager directly (tests, tools) gets can_detach's
// snapshot check only.
//
// Decoded archives (before-U0 review W1 S3): an entity_archive decoded from a scene or prefab asset holds values
// the supplying binary's code made, and a member that carries a code pointer into that binary (a std::function, a
// shared_ptr control block's deleter, a polymorphic member) would call unmapped code once another binary's copy or
// destroy ran on it. So detach, before it hands the module's types on or takes their code out, passes every
// non-trivial type the module supplies to the archive-release hook (set_archive_release_hook; the engine's calls
// asset_manager::release_component_values): the asset payloads swap their archives for copies without those
// values, destroyed by the binary's own code while it is still mapped, and decode again once the module is back
// (a FULL reload) or keep the data unresolved (an unload). Worlds are stripped as before. Two gaps remain (LATER
// items). Archives held outside the asset manager are not reached by the hook: their values are copied or destroyed
// by the next binary's code and can call unmapped code. Those are scene_snapshots (scene::capture), such as the
// editor's play snapshot, which its play-mode persist reads too; the editor stops Play, restoring and dropping that
// snapshot, before every module unload or reload and before it shuts the engine down, so only a snapshot other code
// keeps across a detach is exposed (the editor's undo history holds JSON inverses, no archive). And a load job that has
// left its loader's registry read scope but not yet queued its completion escapes the asset manager's drain, so its
// decoded output can still hold the closing binary's values when it lands.

namespace conjure::engine {

    class ecs_module_consumer final : public modules::module_consumer {
        private:
            struct module_record {
                modules::module_id id = {};
                std::vector<ecs::component_id> components = {};
                std::vector<ecs::component_type_desc> descriptions = {};   // the module's record per component
                std::vector<ecs::component_id> supplied = {};    // types whose code is this module's
                std::vector<ecs::system_id> systems = {};
                bool detached = false;  // detach left 'supplied' with this module's code: the binary stays
            };

            ecs::component_registry *mRegistry = nullptr;
            ecs::world *mWorld = nullptr;
            ecs::scheduler *mScheduler = nullptr;
            core::string_id mName = {};
            std::vector<module_record> mRecords = {};
            // Supplied types without code whose supplier has detached: the next record of the name takes each
            // over (see the header comment).
            std::vector<ecs::component_id> mOrphaned = {};
            std::function<void(std::span<const ecs::component_id>)> mReleaseArchived = {};   // see the header comment

        public:
            ecs_module_consumer(ecs::component_registry &registry, ecs::world &world, ecs::scheduler &scheduler);
            ~ecs_module_consumer() override;

        public:
            /// <summary>
            /// "ecs".
            /// </summary>
            [[nodiscard]] core::string_id name() const noexcept override;

            /// <summary>
            /// The hook detach calls, with the binary still mapped, with the non-trivial component types whose code
            /// the module supplies, so decoded archives drop the values that code made (see the header comment).
            /// Empty (the default): nothing outside the world is released.
            /// </summary>
            void set_archive_release_hook(std::function<void(std::span<const ecs::component_id>)> hook);

            /// <summary>
            /// REGISTRATION_CONFLICT for a component record without a name or with a size beyond
            /// MAX_COMPONENT_SIZE, for a component already registered with another size or alignment, and for
            /// a system record without a name or run function or without a declared access set when it is not
            /// EXCLUSIVE. Also for a system whose name its phase already holds, in the scheduler
            /// (scheduler::find_system) or earlier in the same set: scheduler::add_system would answer
            /// NAME_CONFLICT, so the module fails to load instead of losing the system at attach(). The
            /// lookup sees only the systems the scheduler holds when the module loads: the engine adds its
            /// own systems at startup step 18, after the modules loaded at startup (step 15), so a startup
            /// module that takes the name of an engine system passes here and keeps the name, and the
            /// engine's later add_system is the one refused with NAME_CONFLICT (01_ecs.md D13). A read
            /// or write name the registry does not know is not refused here (see attach()).
            /// </summary>
            [[nodiscard]] core::result<void> validate(
              modules::module_id id,
              const modules::module_registration_set &set,
              const modules::module_registry &registry
            ) override;

            /// <summary>
            /// Registers the components (noting ownership under "ecs.component") and adds the systems, then
            /// finalises the scheduler, which also completes the access set of every earlier system that
            /// named one of the components registered here. Each system's read and write names are
            /// resolved by the scheduler through its resolveAccess hook; one WARN is logged per name that
            /// is still not registered once the module's own components are (the system keeps running
            /// without that access and gains it when a component of the name is registered). A component
            /// registered but unavailable (its code was taken out when the binary that supplied it closed) gets
            /// this module's code through component_registry::rebind_ops; when the registry refuses, an ERROR
            /// is logged and the type stays unavailable.
            /// </summary>
            void attach(
              modules::module_id id,
              modules::module_context &context,
              const modules::module_registration_set &set
            ) override;

            /// <summary>
            /// IN_USE under REFUSE_IF_IN_USE while entities carry the module's components. UNLOAD_BLOCKED under
            /// either policy while the module supplies component code and the registry is not quiescent
            /// (component_registry::is_quiescent): detach could not take the code out. A snapshot unless the
            /// caller holds the registry, as application::run_frame does for the requests it applies.
            /// </summary>
            [[nodiscard]] core::result<void> can_detach(modules::module_id id, modules::unload_policy policy) override;

            /// <summary>
            /// Removes the systems; strips every instance of the module's components (all of them on a plain
            /// unload, the non-trivial ones on a reload); passes the non-trivial types whose code the module
            /// supplies to the archive-release hook; then hands each type whose code the module supplied
            /// to another loaded module that registered it, or takes the code out of it (see the header
            /// comment). A type the registry refuses keeps the record, counted by live_use_count.
            /// </summary>
            void detach(modules::module_id id, modules::reload_context *reload) override;

            /// <summary>
            /// Nothing to restore: trivially copyable columns stayed in place (see the header comment).
            /// </summary>
            void restore(modules::module_id id, const modules::reload_context &reload) override;

            /// <summary>
            /// Entities holding at least one of the module's components, summed over its component types.
            /// After a detach the registry refused, the number of types that keep the module's code.
            /// </summary>
            [[nodiscard]] u32 live_use_count(modules::module_id id) const override;

            /// <summary>
            /// The component ids a LOADED module registered (empty for an unknown id).
            /// </summary>
            [[nodiscard]] std::vector<ecs::component_id> components_of(modules::module_id id) const;

            /// <summary>
            /// The system ids a LOADED module registered (empty for an unknown id).
            /// </summary>
            [[nodiscard]] std::vector<ecs::system_id> systems_of(modules::module_id id) const;

            /// <summary>
            /// The LOADED module that added the system; an invalid module_id for a system no module added (an
            /// engine or user subsystem's) and for a stale id.
            /// </summary>
            [[nodiscard]] modules::module_id module_of_system(ecs::system_id id) const noexcept;

            /// <summary>
            /// The LOADED module whose system holds 'name' in 'phase': scheduler::find_system, then
            /// module_of_system. An invalid module_id when the phase holds no system of the name or a subsystem
            /// holds it. Startup step 18 names the module this returns when the scheduler refuses an engine
            /// system's name (01_ecs.md D13, #215).
            /// </summary>
            [[nodiscard]] modules::module_id module_holding(ecs::system_phase phase, core::string_id name) const;

        private:
            /// <summary>
            /// True when one of the types the record supplies points into its module's code.
            /// </summary>
            [[nodiscard]] bool supplies_code(const module_record &record) const;

            /// <summary>
            /// Hands 'component' to another loaded module that registered it too, which then supplies its code,
            /// its starting values and its description; false when there is none or the registry refuses
            /// every one.
            /// </summary>
            [[nodiscard]] bool hand_over(const module_record &record, ecs::component_id component);

            [[nodiscard]] module_record *find_record(modules::module_id id) noexcept;
            [[nodiscard]] const module_record *find_record(modules::module_id id) const noexcept;
    };
}
