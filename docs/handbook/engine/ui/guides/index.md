[Engine](../../../engine.md) → [UI](../../ui.md)

# UI
<!-- doc-template:guide-index -->

<!-- doc-content:purpose:start -->
The UI module runs the game UI: documents authored as `.ui.json` files, imported into compiled programs, instantiated
in a context, fed values by Game code, laid out, painted into draw data the renderer draws, and hit by the pointer.
Everything lives in `namespace conjure::ui`. Engine code works through `ui_runtime`; the layers under it are public
too, for tests, tools and the runtime itself. Start with [Running the game UI](running-game-ui.md).

| Page | Covers | Headers |
|---|---|---|
| [Running the game UI](running-game-ui.md) | `ui_runtime`, the frame steps, modal requests, navigation, capture, subscriptions, and events, the empty surface, the image and font providers, the capability table | `conjure/ui/ui_runtime.h`, `conjure/ui/providers.h` |
| [Store and values](store-and-values.md) | values and change origins, the presentation store, staging with read-your-writes, writers, conflicts, slider edits, and conversions, publication, handles and error codes, instances, contexts and the empty surface, the registry document and its codes, draw data | `conjure/ui/value.h`, `conjure/ui/store.h`, `conjure/ui/handles.h`, `conjure/ui/instance.h`, `conjure/ui/context.h`, `conjure/ui/ui_registry.h`, `conjure/ui/draw_data.h` |
| [Documents and registries](documents-and-registries.md) | the document schema, the asset types and importers, `ui_document` and its contract, the model folder and its include rule, the program layout and its cooked bytes, member indices, the hash encoding | `conjure/ui/ui_document.h`, `conjure/ui/contract.h`, `conjure/ui/register.h` |
| [Layout and paint](layout-and-paint.md) | the axis arithmetic, the element tree, layout and measuring, state precedence, paint, hit testing, and drag cancellation | `conjure/ui/layout_axis.h` |
| this page | the module's log category | `conjure/ui/log_category.h` |
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## At a glance

| You want to... | Use |
|---|---|
| Show a UI document and write its values | `ui_runtime`: `create_instance()`, `show_screen()`, `set_value()` ([Running the game UI](running-game-ui.md)) |
| Run the UI's frame | `route_event()`, `take_events()`, `publish()`, `update()`, `draw_data_of()` ([Running the game UI](running-game-ui.md#the-frame-steps)) |
| Give the UI image sizes and fonts | `image_metrics_provider`, `font_provider` ([Running the game UI](running-game-ui.md#providers)) |
| Stage and publish values without the runtime | `presentation_store`, `ui_context` ([Store and values](store-and-values.md)) |
| Read a `.uiregistry.json` file | `parse_registry_document()` ([Store and values](store-and-values.md#the-registry-document)) |
| Find a member's index in a document | `ui_document::contract()`, `contract::find_property()` ([Documents and registries](documents-and-registries.md)) |
| Change the document format or the cooked bytes | [Documents and registries](documents-and-registries.md#the-program-layout) |
| Place an element on one axis | `arrange_axis()` ([Layout and paint](layout-and-paint.md)) |
| Filter the module's log lines | `LOG_UI` from `conjure/ui/log_category.h` |

## How the pieces fit

| Piece | What it is | Page |
|---|---|---|
| Document | a `.ui.json` file: a contract, a node tree, bindings and routes; imported as `ui_document` | [Documents and registries](documents-and-registries.md) |
| Contract | the members Game code reads and writes, by member index, and the hash the generated C# checks | [Documents and registries](documents-and-registries.md#member-indices) |
| Registry | the project's `.uiregistry.json`: the named instances created at start-up | [Store and values](store-and-values.md#the-registry-document) |
| Instance | one live copy of a document, named by an `instance_handle`, with its presentation store | [Store and values](store-and-values.md#the-presentation-store) |
| Context | A surface and its instances, shared by players, assigned to one player, or used for preview | [Contexts and the empty surface](store-and-values.md#contexts-and-the-empty-surface) |
| Runtime | `ui_runtime`, including the stack, input, and per-player navigation | [Running the game UI](running-game-ui.md#presenting-menus) |
| Controls | A button press, slider drag, or script change through to publication and paint | [Slider Writes](store-and-values.md#slider-writes) and [State Order](layout-and-paint.md#state-order) |
| Draw data | what a context paints in a frame, copied into the renderer's UI draw lists | [Store and values](store-and-values.md#draw-data) |

`LOG_UI` (`conjure/ui/log_category.h`) is the module's log category, named `"ui"`; it may be logged under from any
thread.
<!-- doc-content:body:end -->
