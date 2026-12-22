#pragma once

#include "conjure/modules/module_types.h"

#include "conjure/core/error.h"
#include "conjure/core/string_id.h"

// Events the module manager publishes on the engine's core::event_bus (docs/design/07_modules.md
// 4.7). All are published synchronously on the main thread from inside the manager's mutators.

namespace conjure::modules {

    /// <summary>
    /// A module is LOADED: every consumer attached and onActivated ran.
    /// </summary>
    struct module_loaded_event {
        module_id id = {};
    };

    /// <summary>
    /// A module is about to detach. 'reloading' is true during a reload cascade, when the module
    /// comes back under the same id. Also published for a module that the host refused from its
    /// onActivated (module_manager::refuse_loading): it is taken out as an unload takes one out, or
    /// in a reload as a reload does ('reloading' is true again), although no module_loaded_event
    /// announced it.
    /// </summary>
    struct module_unloading_event {
        module_id id = {};
        bool reloading = false;
    };

    /// <summary>
    /// The shared library of a module is about to be closed: the last moment at which code and data inside it
    /// can be used, so whatever still points into it must go now. module_manager::binary_contains(id, address)
    /// tells what does. Published wherever the manager closes a library. In an unload or a full reload the
    /// order is: the module deactivates, module_unloading_event, the consumers detach, the module's context
    /// and registrations go, this event, the library closes. A load that fails after its entry ran publishes
    /// it too, with no module_unloading_event before; only a load that the host refused from the module's
    /// onActivated is taken back in the order of an unload. Never for a module built into the program, a
    /// managed-only reload, a FAULTED module (its library stays mapped) or a manager that keeps binaries
    /// resident. A handler must not load or unload modules.
    /// </summary>
    struct module_binary_closing_event {
        module_id id = {};
    };

    /// <summary>
    /// A module is UNLOADED and its id is stale; the name is kept for listeners that key by name.
    /// </summary>
    struct module_unloaded_event {
        module_id id = {};
        core::string_id name = {};
    };

    /// <summary>
    /// A load attempt failed and left nothing applied; the error is also module_registry::last_error().
    /// </summary>
    struct module_load_failed_event {
        module_id id = {};
        core::error error = {};
    };
}
