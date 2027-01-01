#pragma once

#include "conjure/editor/editor_context.h"

#include "conjure/ecs/world.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_runtime.h"

#include <utility>
#include <vector>

namespace conjure::editor::access {

    // The runtime owns all the sets, but resolves an entity only in the running level. An
    // identical handle in an isolated document need not even have a script component.
    [[nodiscard]] inline const scripting::script_component *document_scripts(
      editor_context &context, ecs::entity object
    ) {
        return std::as_const(context.world()).get<scripting::script_component>(object);
    }

    [[nodiscard]] inline bool has_script(editor_context &context, ecs::entity object, u64 hash) {
        const auto *runtime = context.scripting();
        if (!runtime) {
            return false;
        }
        if (!context.editing_prefab()) {
            return runtime->has_script(object, hash); // includes deferred attachments in Play
        }
        const auto *component = document_scripts(context, object);
        const auto *set = component ? runtime->store().find(component->setHandle) : nullptr;
        return set && scripting::script_set::contains_class(set->entries, hash);
    }

    [[nodiscard]] inline std::vector<scripting::script_entry_id> scripts_of(
      editor_context &context, ecs::entity object
    ) {
        const auto *runtime = context.scripting();
        if (!runtime) {
            return {};
        }
        if (!context.editing_prefab()) {
            return runtime->scripts_of(object);
        }
        const auto *component = document_scripts(context, object);
        const auto *set = component ? runtime->store().find(component->setHandle) : nullptr;
        std::vector<scripting::script_entry_id> entries = {};
        if (set) {
            for (usize i = 0; i < set->entries.size(); ++i) {
                entries.push_back({component->setHandle, static_cast<u8>(i)});
            }
        }
        return entries;
    }

}
