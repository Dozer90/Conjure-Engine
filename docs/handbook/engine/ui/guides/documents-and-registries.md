[Engine](../../../engine.md) → [UI](../../ui.md) → [UI](index.md)

# Documents and registries
<!-- doc-template:guide -->

|---|---|
| Name | Documents and registries |
| Module | UI |
| `#include` | `conjure/ui/contract.h`, `conjure/ui/register.h`, `conjure/ui/ui_document.h` |
| Overview | [UI](../../ui.md) |

<!-- doc-content:purpose:start -->
How a `.ui.json` document becomes something the runtime runs: the asset types and importers the module registers
(`conjure/ui/register.h`), the imported `ui_document` (`conjure/ui/ui_document.h`), its `contract` with the member
indices and the hash the generated C# relies on (`conjure/ui/contract.h`), and, behind them, the document model in
`engine/src/ui/model/` that reads, checks and compiles a document into a program. Read this before changing the
document schema, the cooked bytes or anything the contract hash covers.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
```cpp
#include "conjure/ui/ui_document.h"

#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

// What the C# facade generator reads: a document's contract from its source text, without importing it.
core::result<member_index> health_index(std::string_view text) {
    std::vector<ui_diagnostic> diagnostics = {};
    CONJURE_TRY_ASSIGN(const contract hud, parse_ui_contract(text, "assets://ui/gameplay_hud.ui.json", diagnostics));
    const contract_property *health = hud.find_property("Health");     // nullptr for an unknown name
    return health != nullptr ? health->index : NO_MEMBER;               // its store slot and facade index
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Register the UI asset types and importers | `register_asset_types(types, importers)` |
| Load a document | the asset manager, type `ui_document` (`"conjure.ui.document"`) |
| Find a member's index by name | `contract::find_property(name)`, `contract::find_event(name)` |
| Check that generated code matches a document | `ui_document::contract_hash()` against the hash the code was generated with |
| Build an instance's store | `ui_document::members()`, one `member_layout` per property and per exposed element member |
| Read a contract without importing | `parse_ui_contract(text, file, diagnostics)` |
| List the fonts a cooked document uses | `read_text_nodes(payload)` or `ui_document::text_nodes()` |
| Read a loaded registry | `registry_asset::instances`, `registry_asset::find(name)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `contract` | `name`, `properties`, `events`, `elements`, `ancestors` (nearest first), and `hash` |
| `contract_property` | `id`, `name`, `kind`, `direction`, `index`, `maxBytes` (a `STRING`'s reserved bytes, 0 otherwise) |
| `contract_event` | `id`, `name`, `index` |
| `contract_element` | `id` and `name` |
| `contract_ancestor` | `hash` and the inherited counts of `properties`, `elementMembers`, and `events` |
| `text_node` | `nodeId`, `levelsUp` (0 in this document, 1 in its base, and so on), `name`, `source` (`NONE` for the default family, `LITERAL` for a named font, `BOUND` for a binding), and `family` |
| `registry_instance` | `name`, `document` (resolved to an asset id), `create` |
| `registry_asset` | `instances` in file order |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The document

A UI document is a `.ui.json` file (`UI_DOCUMENT_EXTENSION`) with `"format": "conjure.ui"` (`UI_DOCUMENT_FORMAT`)
and `"version": 1` (`UI_DOCUMENT_VERSION`). Its members:

| Member | Holds |
|---|---|
| `kind` | `SCREEN` for a base screen, `MODAL` for a menu, or `WIDGET` for a widget definition. `OVERLAY` gives `UI_NOT_YET_SUPPORTED`. |
| `nextNodeId`, `nextMemberId` | the next free ids; every node and member id is a whole number from 1 below them |
| `contract` | `name`, `properties`, and `events`. A property has an id, a name, and a kind. Its direction can be `"in"`, `"out"`, or `"shared"` (the default). An event has an id, a name, and an empty payload. |
| `root` | The tree of elements, including containers, buttons, and sliders. |
| `bindings` | `node`, `prop`, `source`, optional `convert` steps (`fmt`, `ratio`, and `select`), and `mode`. |
| `routes` | The control and event, or the `MENU` action, and the actions to run in order. |

### Menu Documents

A screen starts with `navigation` set to `PASSIVE` and `blocksInput` false. `CAPTURE` opts the top screen
into navigation. A modal always captures navigation, even if the file says `PASSIVE`. Its `blocksInput` starts
true and can be turned off independently. Only a modal can set `closeOnBack`.

The reader accepts a modal with `closeOnBack` true, a `back` object naming a contract event in `emit`, or
`"exit":"BACKEND"`. Otherwise it looks for a focusable button with a `clicked` route that emits, pops, or
hides. Failure gives `UI_MODAL_NO_EXIT`. A structurally valid button may still be unavailable after layout.
See [Running The Game UI](running-game-ui.md#presenting-menus) for the checks when the menu opens.

`defaultFocus` names a node id. On a button, `"focusable":false` takes it out of navigation.
`"nav":{"right":7,"down":null}` links Right to node 7 and stops Down. A missing direction leaves the search
to [navigation](running-game-ui.md#finding-the-next-control). Give a group
`"focusScope":{"enter":"LAST","default":2,"trap":true}` to remember each player's last stop, fall back to
node 2, and keep navigation inside. Use `DEFAULT` to skip memory on entry. `"wrap":true` on a container
such as a stack or grid allows a second directional search at the edge. A plain panel refuses it.

### Controls And Routes

A button holds children. A `slider` compiles as a button node with a slider specification and no children.
Both accept `enabled`. A slider's `min`, `max`, `step`, and `value` default to 0, 1, 0, and the minimum.
The maximum must exceed the minimum, the step must be non-negative, and `keyStep` must be positive.
The default key step is the larger of the step and 5% of the span, with a positive float floor.
The reader clamps the initial value. Bind `value` to a `FLOAT`. The default `ONE_WAY` makes it display-only.
`TWO_WAY` requires an unconverted `shared` or `out` float. See [Slider Writes](store-and-values.md#slider-writes).

A slider also accepts `knobWidth` and `trackHeight` in reference units. Each must be finite and positive
when read as an `f32`. The optional `trackColour` uses the same four linear RGBA numbers as `colour`.
All three belong on the node. An invalid value gives `UI_SCHEMA`, naming the slider and the property.
The `set` operation of `ui.edit` can write each property or clear it with `null`. These edits leave the
contract hash unchanged. See [Dragging A Slider](layout-and-paint.md#dragging-a-slider).

`states` maps state names to property objects. For example, this button can keep an outline as its opacity changes.

```json
{
  "id": 7, "type": "button",
  "states": {
    "focused": {"outline": "#ffcc55"},
    "pressed": {"opacity": 0.7}
  }
}
```

`opacity` is in [0, 1]. A button or slider takes `fill` and `outline`, and a plain panel takes `fill`.
Write linear RGBA numbers as an array or use `#RRGGBB` or `#RRGGBBAA`. The reader converts the hex RGB
channels from sRGB and divides the alpha byte by 255. See [State Order](layout-and-paint.md#state-order).

- A button takes `"on":"clicked"`. A slider takes `user_value_edited` and `value_changed`.
  Use `"action":"MENU"` instead of `node` and `on` for the controller Start action.
- In `do`, `emit` names an `event`. `show`, `push`, and `hide` name a registered `instance`. `pop` and
  `back` need no target. `{"do":"set_state","node":7,"state":"selected"}` sets the selection bit.
  `normal` clears it. Hover, focus, and press follow input.

### Stored Forms And Inheritance

`parse_document` checks the document and records recognised forms that cannot run yet. `check_supported`
reports those diagnostics when importing or reading a contract. A valid stored widget reference in `use`,
a spawn list, a repeat template, a drag preview, or a spawn action can therefore be found for an asset move
even when import reports `UI_NOT_YET_SUPPORTED`. Nested widget focus is unavailable.

Only a `WIDGET` extends a `WIDGET`. `extends` is a mounted path to a UI document on the same mount or in
`engine://`. Supply a `ui_source_reader` for bases. The chain includes the leaf and has at most four
documents. Repeated paths, excess depth, and illegal mounts give `UI_EXTENDS_CYCLE`, `UI_EXTENDS_DEPTH`,
and `UI_EXTENDS_MOUNT`. Contract reads include inherited members.

`document_asset_pointers` returns JSON pointers in the source file, including its direct `/extends` when
present. The `inherited` callback receives an inherited asset path and the file that stores it. The `required`
callback receives a local widget pointer that cannot be cleared. It does not classify `/extends`.
[Game UI authoring](../../../editor/editor/guides/game-ui-authoring.md#moving-and-deleting-ui-assets)
describes the separate checks before an edit.

## Importing and loading

`register_asset_types(types, importers)` registers, once at engine start-up on the main thread, three asset types and
their importers. Registering twice fails with the registries' own errors.

| Type | Name | Importer | Extension |
|---|---|---|---|
| `ui_document` | `UI_DOCUMENT_TYPE_NAME` (`"conjure.ui.document"`) | `UI_DOCUMENT_IMPORTER_ID` | `.ui.json` |
| `registry_asset` | `UI_REGISTRY_TYPE_NAME` (`"conjure.ui.registry"`) | `UI_REGISTRY_IMPORTER_ID` | `.uiregistry.json` (`UI_REGISTRY_EXTENSION`) |
| none (a source) | `UI_CONTRACTS_TYPE_NAME` (`"conjure.ui.contracts_manifest"`) | `UI_CONTRACTS_IMPORTER_ID` | `.contracts.json` (`UI_CONTRACTS_EXTENSION`) |

The contracts manifest is the list the editor writes beside the C# it makes of the UI documents. It is
`EXCLUDE_FROM_PACK` with no loader, and an import keeps only the hash of the file: the editor alone reads it.

Documents and registries are `COOK_WHEN_REFERENCED`: an export cooks them only when something reaches them. Neither has a
fallback, so a document that fails to load creates no instance. Import depends on the document, the base sources
it extends, and the project's asset paths.

The document importer reads the text strictly, compiles it and resolves every asset path to an asset id. It reports
every schema problem with its file, JSON pointer and line, and only when there are none, every path no asset has
(`UI_ASSET_NOT_FOUND`); any problem refuses the document with `DOCUMENT_INVALID`, one line per problem. The cooked
asset depends on every asset the document names, sorted and once (a document naming its own file excepted).

The registry importer reads the registry with `parse_registry_document()` (the codes are listed in
[Store and values](store-and-values.md#the-registry-document)), adds `UI_ASSET_NOT_FOUND` at
`/instances/<n>/asset` for an entry whose document no asset has, and cooks the registrations with each document
resolved to its id. The registry depends on every document it lists, so cooking the registry cooks them.

`ui_document::from_payload(id, bytes)` is the loader's read. A document is immutable after load and cheap to copy:
copies share the compiled `program()`. `members()` lists the [store layouts](store-and-values.md#the-presentation-store)
in member-index order, first the properties and then each exposed element's members. Events have no store slot.
Keep a copy of the document alive while using a default that views bytes.

`text_nodes()` lists the text-drawing nodes in document order for an export's font-use analysis.
`read_text_nodes(payload)` reads them from cooked bytes without loading the document. If a font binding supplies
no family, the node uses the default family.

### Diagnostics

Every problem is a `ui_diagnostic` with a stable code, the file, the JSON pointer and the line of its member, sorted
by line. A wrong `format` or `version` stops the read at once.

| Codes | Problem |
|---|---|
| `UI_JSON_INVALID`, `UI_SCHEMA`, `UI_UNSUPPORTED_VERSION` | not JSON; a missing, unknown or repeated member or a value of the wrong type; another version |
| `UI_NOT_YET_SUPPORTED` | a form this version of the engine does not run |
| `UI_ID_INVALID`, `UI_DUPLICATE_ID` | an id outside 1 to its next id less one, or used twice |
| `UI_NAME_INVALID`, `UI_DUPLICATE_NAME`, `UI_MEMBER_RESERVED_NAME` | a name C# cannot use, a name used twice, a member named like its contract |
| `UI_LAYOUT_INVALID` | an anchor, pivot, inset or size outside its rules |
| `UI_UNKNOWN_NODE`, `UI_UNKNOWN_MEMBER`, `UI_UNKNOWN_EVENT` | a binding or route naming something the document does not have |
| `UI_BIND_TARGET_INVALID`, `UI_DUPLICATE_BINDING`, `UI_KIND_MISMATCH`, `UI_FORMAT_INVALID` | a binding whose property, kinds or `fmt` pattern break the compiler's rules |
| `UI_ROUTE_INVALID` | A `clicked` route on a slider or another node that cannot click. |
| `UI_MODAL_NO_EXIT` | The reader found no declared exit or eligible exit route. |
| `UI_ASSET_PATH_INVALID`, `UI_ASSET_NOT_FOUND` | a path that is not `<mount>://<path>`, or one no asset has |

## The model folder and its include rule

`engine/src/ui/model/` holds the document model, reader and compiler: `json_reader` (strict JSON on yyjson, read in
place so each diagnostic names the line of its member's key), `document` (the `.ui.json` reader and the asset
resolution), `binding_compiler` (bindings, converters and the reverse index), `contract.cpp` (the hash) and `program`
(the compiled form and its bytes).

The folder includes only the standard library, core, yyjson, its own headers, and `conjure/ui/` headers that
themselves include only those. It links outside the folder only to core, yyjson and `ui_error_name()`, so it can
become a library of its own that takes `handles.cpp` along. `tests/ui/test_model_includes.cpp` checks the rule,
following every UI header it reaches. The program's enumerations that mirror public ones (`program_kind` and
`value_kind`, `program_direction` and `member_direction`) are pinned to them with `static_assert`s in
`ui_document.cpp`.

> [!IMPORTANT]
> Keep the rule when you add a file to `model/`: include no other engine module, and no UI header that does. If the
> model needs something from outside, pass it in as a value or a callback, as `resolve_document()` takes an
> `asset_resolver`.

## The program layout

A document compiles to a `ui_program`. Its bindings and actions use indices into these tables.

| Table | Contents |
|---|---|
| `contract` | Name, enum and record definitions, hash, properties, events, and exposed elements. |
| `nodes` | Pre-order from root 0, including layout, transforms, controls, states, scopes, and links. |
| `bindings` | Node property, source, mode, and converters. |
| `bindingStart`, `bindingsBySource` | Reverse index for source properties and `ratio` maxima. |
| `routes` | Node, trigger, and ordered actions with their event, instance, or node targets. |
| `textNodes` | the text-drawing nodes and their font source |
| `dependencies` | every asset id the document names, sorted and once |

`encode_program` in `model/program.cpp` writes the following groups in little-endian order.

```text
CUIP magic, PROGRAM_VERSION (4)
contract name, enums, records, hash, properties, events, exposed elements
public hash, ancestors, widget and modal flags, input and Back settings, default focus, aspect limits
nodes, bindings, routes, text nodes, dependencies
```

The UI document importer is at version 3. In the version 4 program, the slider tag is 0 for another
kind of node, 1 for a slider with the default grey track, or 2 for one with `trackColour`. Both slider
forms store the range, steps, and value, then a presence byte and optional `f32` for each of `knobWidth`
and `trackHeight`, in that order. Tag 2 adds four `f32` channels. The decoder checks the sizes and
rejects non-finite channels before the runtime can use them.

Strings and lists carry a `u32` byte or item count. The reverse index is rebuilt on decode. The decoder
checks the version, bounds, relationships, and binding and route targets before accepting the program.
A stale payload needs a fresh cook. The source JSON version is still 1.

> [!CAUTION]
> Any change to the bytes needs `PROGRAM_VERSION` raised (it is the document type's asset version), or a payload
> cooked by an older engine is read with the new layout. The decoder's checks are what let the runtime skip its own;
> a new table or index needs its rule in the decoder too.

A cooked registry is little-endian too: `u32` magic `"CUIR"`, `u32` version (1), `u32` count, then per registration
a `u32` name byte count and the name, the document id as `u64` high and `u64` low, and a `u8` `registry_create`.

## Member indices

Property indices start at zero in member-id order. The exposed element members take the next slots, one per
listed member. `program_contract::first_event()` counts both sets. The events follow in member-id order.
In the HUD fixture without exposed elements, seven properties put `PauseClicked` at index 7 despite its id of 5.

A subscription to a property index observes its published changes. Pass the contract hash used when
resolving the index. A derived widget accepts a base hash from its ancestor list. The members inherited
from each base precede additions **within each category**. Adding a property can therefore shift the
first event. `contract::own_index` maps a base index before a value access or subscription.

## The hash encoding

The contract hash is FNV-1a 64 over these bytes, numbers little-endian and strings as a `u32` byte count and their
bytes:

```text
string contract name
per exposed member in member-id order
    u32 id, u8 category (0 property, 1 event, 2 element), string name, then
    property: u8 kind, u8 direction, asset or type information where applicable
    event:    u32 payload field count (0)
    element:  u8 node type, u8 container flag, u32 member count, u8 per exposed member
```

A typed asset sets bit 7 on the kind and appends its asset type after the direction. Enum, record, and list
properties include a type hash. A rename, a changed direction, or a changed element interface can therefore
invalidate a facade. Defaults, `maxBytes`, notes, and source order do not enter this hash. See
`contract_add_member` in `model/contract.cpp` and the HUD fixture in `tests/ui/test_contract.cpp`.

> [!CAUTION]
> The generated C# bakes the hash, and a facade whose hash does not match an instance's is refused with
> `CONTRACT_MISMATCH` before it writes. Changing the bytes hashed changes the hash of every document already
> generated against: keep the encoding as it is, and the numbers of `value_kind` and `member_direction` with it.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Function | Purpose |
|---|---|
| `result<void> register_asset_types(assets::asset_type_registry &, assets::importer_registry &)` | the document, registry, and contracts manifest types and their importers |
| `static result<ui_document> ui_document::from_payload(assets::asset_id, span<const std::byte>)` | read a cooked document |
| `id()`, `contract()`, `contract_hash()`, `members()`, `text_nodes()`, `program()` | a loaded document |
| `result<contract> parse_ui_contract(string_view text, string_view file, vector<ui_diagnostic> &)` | a document's contract from its source text |
| `result<vector<text_node>> read_text_nodes(span<const std::byte> payload)` | the text nodes of a cooked document |
| `const contract_property *contract::find_property(string_view)` / `const contract_event *contract::find_event(string_view)` | a member by name |
| `const registry_instance *registry_asset::find(string_view)` | a registration by name |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Store and values](store-and-values.md) for the registry document, its codes and the store a contract sizes
- C++ guide: [Running the game UI](running-game-ui.md) for how instances of a document run and how bindings evaluate
- C++ guide: [Layout and paint](layout-and-paint.md) for what the node placements become
- C++ guide: [Database and import](../../assets/guides/database-and-import.md) for importers and asset paths
- C++ guide: [Cooking and packs](../../assets/guides/cooking-and-packs.md) for cooking and `COOK_WHEN_REFERENCED`
- 🛠 Handbook: [UI module](../../ui.md)
<!-- doc-content:related:end -->
