---
kind: header
---

[Engine](../../engine.md) → [Modules](../modules.md)

# module_events.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/modules/module_events.h` |
| C++ guides | [Writing a module](guides/writing-a-module.md) |

<p>Events the module manager publishes on the engine&#x27;s <code><a href="../core/event-bus/event-bus.html">core::event_bus</a></code>. All are published synchronously on the main thread from inside the manager&#x27;s mutators.</p>

## Structs

| File | Description |
|---|---|
| [`module_binary_closing_event`](module-events/module-binary-closing-event.md) | The shared library of a module is about to be closed: the last moment at which code and data inside it can be used, so whatever still points into it must go now. <code>module_manager::binary_contains(id, address)</code> tells what does. Published wherever the manager closes a library. In an unload or a full reload the order is: the module deactivates, <code><a href="module-events/module-unloading-event.html">module_unloading_event</a></code>, the consumers detach, the module&#x27;s context and registrations go, this event, the library closes. A load that fails after its entry ran publishes it too, with no <code><a href="module-events/module-unloading-event.html">module_unloading_event</a></code> before; only a load that the host refused from the module&#x27;s onActivated is taken back in the order of an unload. Never for a module built into the program, a managed-only reload, a <code>FAULTED</code> module (its library stays mapped) or a manager that keeps binaries resident. A handler must not load or unload modules. |
| [`module_load_failed_event`](module-events/module-load-failed-event.md) | A load attempt failed and left nothing applied; the error is also <code>module_registry::last_error()</code>. |
| [`module_loaded_event`](module-events/module-loaded-event.md) | A module is <code>LOADED</code>: every consumer attached and onActivated ran. |
| [`module_unloaded_event`](module-events/module-unloaded-event.md) | A module is <code>UNLOADED</code> and its id is stale; the name is kept for listeners that key by name. |
| [`module_unloading_event`](module-events/module-unloading-event.md) | A module is about to detach. <code>reloading</code> is <code>true</code> during a reload cascade, when the module comes back under the same id. Also published for a module that the host refused from its onActivated (<code>module_manager::refuse_loading</code>): it is taken out as an unload takes one out, or in a reload as a reload does (<code>reloading</code> is <code>true</code> again), although no <code><a href="module-events/module-loaded-event.html">module_loaded_event</a></code> announced it. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="classes"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="module_load_failed_event"></a>
<a id="module_load_failed_eventerror"></a>
<a id="module_load_failed_eventid"></a>
<a id="module_loaded_event"></a>
<a id="module_loaded_eventid"></a>
<a id="module_unloaded_event"></a>
<a id="module_unloaded_eventid"></a>
<a id="module_unloaded_eventname"></a>
<a id="module_unloading_event"></a>
<a id="module_unloading_eventid"></a>
<a id="module_unloading_eventreloading"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
