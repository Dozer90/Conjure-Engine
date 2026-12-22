#include "engine/module_consumers/ecs_module_consumer.h"

#include "conjure/engine/log_category.h"

#include "conjure/core/containers/small_vector.h"
#include "conjure/core/log.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_error.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] std::string_view module_name(const modules::module_registry &registry, modules::module_id id) {
        if (!registry.is_valid(id)) {
            return "<unknown>";
        }
        return registry.manifest(id).name;
    }

    /// <summary>
    /// True when a type's description points into the code of the binary that registered it: lifecycle ops (a
    /// type that is not trivially copyable) or serializer hooks (a type without reflection). Only such a type
    /// needs its code taken out before that binary closes (code sweep A14-3); the registry deep-copies the
    /// reflection description itself.
    /// </summary>
    [[nodiscard]] bool references_module_code(const ecs::component_info &info) noexcept {
        const ecs::component_ops &ops = info.ops;
        const ecs::component_serializer &serializer = info.serializer;
        return ops.constructDefault != nullptr || ops.destruct != nullptr || ops.relocate != nullptr
          || ops.copy != nullptr || serializer.writeJson != nullptr || serializer.readJson != nullptr
          || serializer.remapEntities != nullptr;
    }

    [[nodiscard]] core::error conflict(std::string_view module, std::string_view detail) {
        return core::make_error(
          modules::module_error::REGISTRATION_CONFLICT,
          "ecs: module '{}': {}",
          module,
          detail
        );
    }

    /// <summary>
    /// The component names a module system declared, copied out of the module's record so the system's
    /// resolveAccess hook owns them.
    /// </summary>
    struct access_names {
        std::vector<core::string_id> reads = {};
        std::vector<core::string_id> writes = {};
    };

    /// <summary>
    /// Sets the bit of every name the registry knows; a name it does not know yet is left out.
    /// </summary>
    void set_registered(
      const ecs::component_registry &registry,
      std::span<const core::string_id> names,
      ecs::component_mask &mask
    ) {
        for (const core::string_id name : names) {
            const ecs::component_id id = registry.find(name);
            if (id.is_valid()) {
                mask.set(id);
            }
        }
    }

    /// <summary>
    /// One WARN per name of the list the registry does not know.
    /// </summary>
    void warn_unregistered(
      const ecs::component_registry &registry,
      std::string_view module,
      const char *system,
      std::string_view list,
      std::span<const core::string_id> names
    ) {
        for (usize index = 0; index < names.size(); ++index) {
            if (registry.find(names[index]).is_valid()) {
                continue;
            }
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "ecs module consumer: module '{}': system '{}' names component '{}' ({}[{}]), which is not "
              "registered; the system runs without that access until a component of the name is registered",
              module,
              system,
              names[index],
              list,
              index
            );
        }
    }

    /// <summary>
    /// Turns a trivially copyable system record into the scheduler's system_desc. The read and write
    /// names become the resolveAccess hook instead of fixed masks (01_ecs.md D15): the scheduler calls it
    /// when the system is added and again whenever the registry has gained component types, so a name
    /// that is unknown at attach (a component of an optional dependency that is not loaded) joins the
    /// access set once it is registered.
    /// </summary>
    [[nodiscard]] ecs::system_desc to_system_desc(const ecs::system_extension_desc &record) {
        ecs::system_desc desc = {};
        // Interned so scheduler diagnostics and the profiler can print the module system's name.
        desc.name = core::string_id::intern(std::string_view(record.name));
        desc.phase = record.phase;
        desc.flags = record.flags;
        access_names names = {};
        names.reads.assign(record.reads, record.reads + record.readCount);
        names.writes.assign(record.writes, record.writes + record.writeCount);
        desc.resolveAccess = [names = std::move(names)](
          const ecs::component_registry &registry,
          ecs::component_mask &reads,
          ecs::component_mask &writes
        ) {
            set_registered(registry, names.reads, reads);
            set_registered(registry, names.writes, writes);
        };
        for (u32 index = 0; index < record.afterCount; ++index) {
            desc.after.push_back(record.after[index]);
        }
        for (u32 index = 0; index < record.beforeCount; ++index) {
            desc.before.push_back(record.before[index]);
        }
        void (*run)(ecs::system_context &) = record.run;
        desc.run = [run](ecs::system_context &context) {
            run(context);
        };
        return desc;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

ecs_module_consumer::ecs_module_consumer(
  ecs::component_registry &registry,
  ecs::world &world,
  ecs::scheduler &scheduler
) :
    mRegistry(&registry),
    mWorld(&world),
    mScheduler(&scheduler),
    mName(core::string_id::intern("ecs")) {}

ecs_module_consumer::~ecs_module_consumer() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::string_id ecs_module_consumer::name() const noexcept {
    return mName;
}

void ecs_module_consumer::set_archive_release_hook(std::function<void(std::span<const ecs::component_id>)> hook) {
    mReleaseArchived = std::move(hook);
}

core::result<void> ecs_module_consumer::validate(
  modules::module_id id,
  const modules::module_registration_set &set,
  const modules::module_registry &registry
) {
    const std::string_view module = module_name(registry, id);

    for (const ecs::component_type_desc *record : modules::extensions_of<ecs::component_type_desc>(set)) {
        if (record->name == nullptr || std::string_view(record->name).empty()) {
            return conflict(module, "a component record has no name");
        }
        if (record->size > ecs::MAX_COMPONENT_SIZE) {
            return conflict(module, std::format("component '{}' is larger than MAX_COMPONENT_SIZE", record->name));
        }
        const ecs::component_id existing = mRegistry->find(core::string_id(std::string_view(record->name)));
        if (!existing.is_valid()) {
            continue;
        }
        const ecs::component_info &info = mRegistry->info(existing);
        if (info.size != record->size || info.alignment != record->alignment) {
            return conflict(
              module,
              std::format("component '{}' is already registered with another layout", record->name)
            );
        }
    }

    const core::small_vector<const ecs::system_extension_desc *, 8> systems =
      modules::extensions_of<ecs::system_extension_desc>(set);
    for (usize index = 0; index < systems.size(); ++index) {
        const ecs::system_extension_desc *record = systems[index];
        if (record->name == nullptr || std::string_view(record->name).empty()) {
            return conflict(module, "a system record has no name");
        }
        if (record->run == nullptr) {
            return conflict(module, std::format("system '{}' has no run function", record->name));
        }
        if (static_cast<u32>(record->phase) >= ecs::SYSTEM_PHASE_COUNT) {
            return conflict(module, std::format("system '{}' names an unknown phase", record->name));
        }
        const bool exclusive = has_flag(record->flags, ecs::system_flags::EXCLUSIVE);
        if (!exclusive && record->readCount == 0 && record->writeCount == 0) {
            return conflict(module, std::format("system '{}' declares no access set", record->name));
        }

        // scheduler::add_system refuses a name its phase already holds (01_ecs.md D13). Checked here,
        // against the scheduler and against the module's own earlier records, so the clash fails the load
        // instead of leaving attach() to drop the system. Only the systems added so far can clash: the
        // engine adds its own at startup step 18, after the startup modules, and is then the one refused.
        const std::string_view systemName(record->name);
        const std::string_view phaseName = ecs::to_string(record->phase);
        if (mScheduler->find_system(record->phase, core::string_id(systemName)).is_valid()) {
            return conflict(
              module,
              std::format("system '{}' is already registered in phase {}", systemName, phaseName)
            );
        }
        for (usize earlier = 0; earlier < index; ++earlier) {
            if (systems[earlier]->phase == record->phase && std::string_view(systems[earlier]->name) == systemName) {
                return conflict(
                  module,
                  std::format("system '{}' is registered twice in phase {}", systemName, phaseName)
                );
            }
        }
    }
    return core::result<void>::success();
}

void ecs_module_consumer::attach(
  modules::module_id id,
  modules::module_context &context,
  const modules::module_registration_set &set
) {
    const std::string_view module = context.manifest().name;
    module_record record = {};
    record.id = id;

    for (const ecs::component_type_desc *desc : modules::extensions_of<ecs::component_type_desc>(set)) {
        const ecs::component_id existing = mRegistry->find(core::string_id(std::string_view(desc->name)));
        const bool unavailable = existing.is_valid() && !mRegistry->is_available(existing);
        const auto waiting = std::find(mOrphaned.begin(), mOrphaned.end(), existing);
        const bool orphaned = existing.is_valid() && waiting != mOrphaned.end();
        if (unavailable || orphaned) {
            // The binary that supplied the type has closed (a reload of this module, or another module that
            // registered the name unloaded). This binary takes over: its code (code sweep A14-3), and the
            // starting values and the description it gives the type (code sweep F008). A re-registration alone
            // would keep the old ones.
            const core::result<void> rebound = mRegistry->rebind_ops(existing, *desc);
            if (rebound.has_value()) {
                if (orphaned) {
                    mOrphaned.erase(waiting);
                }
                record.components.push_back(existing);
                record.descriptions.push_back(*desc);
                record.supplied.push_back(existing);
                continue;
            }
            if (unavailable) {
                CONJURE_LOG_ERROR(
                  LOG_ENGINE,
                  "ecs module consumer: module '{}': component '{}' could not take this module's code and stays "
                  "unavailable: {}",
                  module,
                  desc->name,
                  rebound.get_error().to_string()
                );
                continue;
            }
            // A type without code stays usable as it is.
            if (rebound.get_error().is(ecs::ecs_error::REGISTRY_BUSY)) {
                // A matter of timing: the module registers the type below and supplies it from now on, so its
                // next reload tries again.
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "ecs module consumer: module '{}': component '{}' keeps the starting values and the field "
                  "description it had before this module loaded; reload the module to apply its own: {}",
                  module,
                  desc->name,
                  rebound.get_error().to_string()
                );
            } else {
                // The record itself is refused, and it would be again: a member that was renamed, moved or
                // retyped gives a record without a description, because the process-wide reflection registry
                // keeps the first description of a name until the engine restarts. The registration below is
                // refused for the same reason, so the module does not get the type.
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "ecs module consumer: module '{}': component '{}' keeps the starting values and the field "
                  "description it had before this module loaded, and reloading the module will not change that; "
                  "restart the engine to apply the module's own: {}",
                  module,
                  desc->name,
                  rebound.get_error().to_string()
                );
            }
        }
        core::result<ecs::component_id> registered = mRegistry->register_described(*desc);
        if (!registered.has_value()) {
            // validate() accepted the layout; anything left is a registry limit worth hearing about.
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ecs module consumer: component '{}' could not be registered: {}",
              desc->name,
              registered.get_error().to_string()
            );
            continue;
        }
        record.components.push_back(registered.value());
        record.descriptions.push_back(*desc);
        if (orphaned) {
            mOrphaned.erase(std::find(mOrphaned.begin(), mOrphaned.end(), existing));
        }
        if (!existing.is_valid() || orphaned) {
            // A name already registered (by the engine or a loaded module) keeps what that one gave it.
            record.supplied.push_back(registered.value());
        }
    }

    for (const ecs::system_extension_desc *desc : modules::extensions_of<ecs::system_extension_desc>(set)) {
        core::result<ecs::system_id> added = mScheduler->add_system(to_system_desc(*desc));
        if (!added.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ecs module consumer: system '{}' could not be added: {}",
              desc->name,
              added.get_error().to_string()
            );
            continue;
        }
        record.systems.push_back(added.value());
        // The module's own components are registered above, so a name unknown here belongs to a module
        // that is not loaded, or is misspelt. Neither fails the load (the first is what an optional
        // dependency looks like); both are said once, and the scheduler completes the access set when
        // the component appears.
        const std::span<const core::string_id> reads(desc->reads, desc->readCount);
        const std::span<const core::string_id> writes(desc->writes, desc->writeCount);
        warn_unregistered(*mRegistry, module, desc->name, "reads", reads);
        warn_unregistered(*mRegistry, module, desc->name, "writes", writes);
    }

    const core::result<void> finalised = mScheduler->finalise();
    if (!finalised.has_value()) {
        CONJURE_LOG_ERROR(
          LOG_ENGINE,
          "ecs module consumer: scheduler finalise failed: {}",
          finalised.get_error().to_string()
        );
    }
    mRecords.push_back(std::move(record));
}

core::result<void> ecs_module_consumer::can_detach(modules::module_id id, modules::unload_policy policy) {
    // detach takes the module's code out of its types, which needs a quiescent registry. An asset loader
    // reading component descriptions on a job thread makes it busy for a moment: refuse now rather than
    // keep the binary resident later (code sweep A14-3). Under either policy, and before the in-use count. The
    // engine holds the registry across the requests it applies, so there this sees the hold and passes.
    const module_record *record = find_record(id);
    if (record != nullptr && supplies_code(*record) && !mRegistry->is_quiescent()) {
        return core::make_error(
          modules::module_error::UNLOAD_BLOCKED,
          "ecs: the component registry is busy (a reader on another thread or a locked world), so the code of "
          "module {}'s components cannot be taken out now; try again",
          modules::to_string(id)
        );
    }
    if (policy != modules::unload_policy::REFUSE_IF_IN_USE) {
        return core::result<void>::success();
    }
    const u32 uses = live_use_count(id);
    if (uses == 0) {
        return core::result<void>::success();
    }
    return core::make_error(
      modules::module_error::IN_USE,
      "ecs: {} entity component(s) of module {} are still alive",
      uses,
      modules::to_string(id)
    );
}

void ecs_module_consumer::detach(modules::module_id id, modules::reload_context *reload) {
    module_record *record = find_record(id);
    if (record == nullptr || record->detached) {
        return;
    }

    for (const ecs::system_id system : record->systems) {
        const core::result<void> removed = mScheduler->remove_system(system);
        CONJURE_UNUSED(removed);
    }

    for (const ecs::component_id component : record->components) {
        const ecs::component_info &info = mRegistry->info(component);
        const bool keep = reload != nullptr && info.is_trivial();
        if (keep) {
            continue;
        }
        const core::result<void> stripped = mWorld->remove_from_all(component);
        if (!stripped.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ecs module consumer: could not strip component '{}': {}",
              info.name.to_string(),
              stripped.get_error().to_string()
            );
        }
    }

    if (reload != nullptr) {
        // The snapshot is the list of component names whose columns stayed in place.
        std::string names = {};
        for (const ecs::component_id component : record->components) {
            if (!names.empty()) {
                names.push_back(';');
            }
            names += mRegistry->info(component).name.to_string();
        }
        const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(names.data()), names.size());
        reload->store(core::string_id(std::string_view("ecs.snapshot")), bytes);
    }

    // Decoded archives drop the values this binary's code made while it is still mapped (before-U0 review W1 S3);
    // only a type whose values can carry code pointers (not trivially copyable) needs it.
    if (mReleaseArchived) {
        std::vector<ecs::component_id> released = {};
        for (const ecs::component_id component : record->supplied) {
            if (!mRegistry->info(component).is_trivial()) {
                released.push_back(component);
            }
        }
        if (!released.empty()) {
            mReleaseArchived(released);
        }
    }

    // The binary closes after detach (code sweep A14-3). A type it supplied is handed to another loaded module
    // that registered the same type. With none, a type whose code is the binary's is left without code
    // (unavailable) until a binary that supplies it loads again; one the registry refuses keeps this record,
    // so live_use_count keeps the module counted and the module manager keeps the binary resident instead of
    // closing it under the type. A type without code stays usable and waits for the next record of its name,
    // which brings its starting values and its description (code sweep F008).
    std::vector<ecs::component_id> stuck = {};
    for (const ecs::component_id component : record->supplied) {
        const bool hasCode = references_module_code(mRegistry->info(component));
        if (hand_over(*record, component)) {
            continue;
        }
        if (!hasCode) {
            if (std::find(mOrphaned.begin(), mOrphaned.end(), component) == mOrphaned.end()) {
                mOrphaned.push_back(component);
            }
            continue;
        }
        const core::result<void> detached = mRegistry->detach_ops(component);
        if (!detached.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ENGINE,
              "ecs module consumer: the code of component '{}' could not be taken out before its module "
              "unloads, so the module's binary stays resident: {}",
              mRegistry->info(component).name.to_string(),
              detached.get_error().to_string()
            );
            stuck.push_back(component);
        }
    }
    if (!stuck.empty()) {
        record->systems.clear();
        record->components.clear();
        record->descriptions.clear();
        record->supplied = std::move(stuck);
        record->detached = true;
        return;
    }

    const usize index = static_cast<usize>(record - mRecords.data());
    mRecords.erase(mRecords.begin() + static_cast<isize>(index));
}

void ecs_module_consumer::restore(modules::module_id id, const modules::reload_context &reload) {
    CONJURE_UNUSED(reload);
    CONJURE_LOG_DEBUG(
      LOG_ENGINE,
      "ecs module consumer: module {} restored (columns kept in place)",
      modules::to_string(id)
    );
}

u32 ecs_module_consumer::live_use_count(modules::module_id id) const {
    const module_record *record = find_record(id);
    if (record == nullptr) {
        return 0;
    }
    if (record->detached) {
        // The types whose code the registry would not take out (detach): the binary must stay resident.
        return static_cast<u32>(record->supplied.size());
    }
    u32 total = 0;
    for (const ecs::component_id component : record->components) {
        total += mWorld->instance_count(component);
    }
    return total;
}

std::vector<ecs::component_id> ecs_module_consumer::components_of(modules::module_id id) const {
    const module_record *record = find_record(id);
    return record == nullptr ? std::vector<ecs::component_id>{} : record->components;
}

std::vector<ecs::system_id> ecs_module_consumer::systems_of(modules::module_id id) const {
    const module_record *record = find_record(id);
    return record == nullptr ? std::vector<ecs::system_id>{} : record->systems;
}

modules::module_id ecs_module_consumer::module_of_system(ecs::system_id id) const noexcept {
    if (!id.is_valid()) {
        return {};
    }
    for (const module_record &record : mRecords) {
        if (std::find(record.systems.begin(), record.systems.end(), id) != record.systems.end()) {
            return record.id;
        }
    }
    return {};
}

modules::module_id ecs_module_consumer::module_holding(ecs::system_phase phase, core::string_id name) const {
    return module_of_system(mScheduler->find_system(phase, name));
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

bool ecs_module_consumer::supplies_code(const module_record &record) const {
    return std::any_of(record.supplied.begin(), record.supplied.end(), [this](ecs::component_id component) {
        return references_module_code(mRegistry->info(component));
    });
}

bool ecs_module_consumer::hand_over(const module_record &record, ecs::component_id component) {
    for (module_record &other : mRecords) {
        if (&other == &record || other.detached) {
            continue;
        }
        const auto found = std::find(other.components.begin(), other.components.end(), component);
        if (found == other.components.end()) {
            continue;
        }
        const usize slot = static_cast<usize>(found - other.components.begin());
        const core::result<void> rebound = mRegistry->rebind_ops(component, other.descriptions[slot]);
        if (!rebound.has_value()) {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "ecs module consumer: component '{}' could not be taken over by module {}, which registered it "
              "too: {}",
              mRegistry->info(component).name.to_string(),
              modules::to_string(other.id),
              rebound.get_error().to_string()
            );
            continue;
        }
        other.supplied.push_back(component);
        return true;
    }
    return false;
}

ecs_module_consumer::module_record *ecs_module_consumer::find_record(modules::module_id id) noexcept {
    for (module_record &record : mRecords) {
        if (record.id == id) {
            return &record;
        }
    }
    return nullptr;
}

const ecs_module_consumer::module_record *ecs_module_consumer::find_record(modules::module_id id) const noexcept {
    for (const module_record &record : mRecords) {
        if (record.id == id) {
            return &record;
        }
    }
    return nullptr;
}
