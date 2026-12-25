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
| Build an instance's store | `ui_document::members()`, one `member_layout` per property |
| Read a contract without importing | `parse_ui_contract(text, file, diagnostics)` |
| List the fonts a cooked document uses | `read_text_nodes(payload)` or `ui_document::text_nodes()` |
| Read a loaded registry | `registry_asset::instances`, `registry_asset::find(name)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `contract` | `name` (the generated C# class), `properties`, `events`, `hash` |
| `contract_property` | `id`, `name`, `kind`, `direction`, `index`, `maxBytes` (a `STRING`'s reserved bytes, 0 otherwise) |
| `contract_event` | `id`, `name`, `index` |
| `text_node` | `nodeId`, `name`, `source` (`NONE`: the default family; `LITERAL`: a font it names), `family` |
| `registry_instance` | `name`, `document` (resolved to an asset id), `create` |
| `registry_asset` | `instances` in file order |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The document

A UI document is a `.ui.json` file (`UI_DOCUMENT_EXTENSION`) with `"format": "conjure.ui"` (`UI_DOCUMENT_FORMAT`)
and `"version": 1` (`UI_DOCUMENT_VERSION`). Its members:

| Member | Holds |
|---|---|
| `kind` | `SCREEN` (`WIDGET`, `MODAL` and `OVERLAY` are refused as not yet supported) |
| `nextNodeId`, `nextMemberId` | the next free ids; every node and member id is a whole number from 1 below them |
| `contract` | `name`, `properties` (`id`, `name`, `kind`, `direction` `"in"`, `"out"` or `"shared"`, the default, `default`, `maxBytes`, `notes`) and `events` (`id`, `name`, an empty `payload`, `notes`) |
| `root` | the node tree: `panel`, `image`, `label` and `button` nodes with `id`, `name`, `notes`, `layout` (`x`, `y`, `pivot`), `visible`, `colour` and the members of their type (`children` for a panel or a button, `enabled` for a button, `text`, `size` and `font` for a label, `image` for an image) |
| `bindings` | `node`, `prop`, `source` (a property), `convert` (`fmt`, `ratio`, `select`) and `mode` (`ONE_WAY` only) |
| `routes` | `node` (a button), `on` (`clicked`) and `do` (`emit` of a declared event) |

The forms later versions of the engine will run (more node types, styles, transitions, two-way bindings, other
actions, the kinds the store does not hold) are refused with `UI_NOT_YET_SUPPORTED`, never ignored.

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
fallback, so a document that fails to load creates no instance. Their importers are deterministic: the output depends
only on the source text and the project's asset paths.

The document importer reads the text strictly, compiles it and resolves every asset path to an asset id. It reports
every schema problem with its file, JSON pointer and line, and only when there are none, every path no asset has
(`UI_ASSET_NOT_FOUND`); any problem refuses the document with `DOCUMENT_INVALID`, one line per problem. The cooked
asset depends on every asset the document names, sorted and once (a document naming its own file excepted).

The registry importer reads the registry with `parse_registry_document()` (the codes are listed in
[Store and values](store-and-values.md#the-registry-document)), adds `UI_ASSET_NOT_FOUND` at
`/instances/<n>/asset` for an entry whose document no asset has, and cooks the registrations with each document
resolved to its id. The registry depends on every document it lists, so cooking the registry cooks them.

`ui_document::from_payload(id, bytes)` is the loader's read. A document is immutable after load and cheap to copy:
copies share the compiled `program()`. `members()` is the store layout of its properties by member index; a `STRING`
default views the program's bytes, which live as long as any copy. `text_nodes()` lists the text-drawing nodes in
document order for an export's font-use analysis, and `read_text_nodes(payload)` reads them from cooked bytes
without loading the document.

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
| `UI_ROUTE_INVALID` | a `clicked` route on a node that is not a button |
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

A document compiles to a `ui_program`. Indices, not ids, link its tables:

| Table | Contents |
|---|---|
| `contract` | `name`, `properties` (`id`, `name`, `kind`, `direction`, `maxBytes`, `defaultValue`), `events` (`id`, `name`), `hash` |
| `nodes` | in pre-order, index 0 the root: `id`, `name`, `type`, `parent`, `firstChild`, `nextSibling`, the `x` and `y` placements, `pivot`, `visible`, `enabled`, `colour`, `text`, `size`, `image`, `font` |
| `bindings` | `node`, `property` (`VISIBLE`, `ENABLED`, `COLOUR`, `LABEL_TEXT`, `IMAGE`, `ANCHOR_END_X`, `ANCHOR_END_Y`), `source`, `converters` (`FMT`, `RATIO`, `SELECT`) |
| `bindingStart`, `bindingsBySource` | the reverse index: for each property, the bindings that read it as their source or as a `ratio` maximum |
| `routes` | `node` and `actions` (`EMIT` of an event's member index) |
| `textNodes` | the text-drawing nodes and their font source |
| `dependencies` | every asset id the document names, sorted and once |

The cooked payload is little-endian throughout:

```text
u32 magic "CUIP", u32 PROGRAM_VERSION (1)
contract: string name, u64 hash, list of properties, list of events
list of nodes, list of bindings, list of routes, list of text nodes, list of dependencies
```

A string is a `u32` byte count and its bytes, a list a `u32` count and its items, a uuid `u64` high then `u64` low,
an `f32` its bit pattern as a `u32`. A property is `u32 id`, `string name`, `u8 kind`, `u8 direction`,
`u32 maxBytes` and a value (`u8 kind`, `i32 integer`, four `f32`s, `string text`, `uuid asset`). The reverse index is
rebuilt on decode, not stored.

The decoder fails with `DOCUMENT_INVALID` on another magic or version ("cook it again"), a truncated payload,
trailing bytes, a string over 1 MiB or a list longer than the bytes left could hold. It also checks every index rule
(parents before children, children and siblings after their node, routes on buttons, actions naming events, defaults
of their property's kind, text nodes naming labels, sorted unique dependencies) and every binding against the
compiler's rules, so the runtime indexes the tables without checks.

> [!CAUTION]
> Any change to the bytes needs `PROGRAM_VERSION` raised (it is the document type's asset version), or a payload
> cooked by an older engine is read with the new layout. The decoder's checks are what let the runtime skip its own;
> a new table or index needs its rule in the decoder too.

A cooked registry is little-endian too: `u32` magic `"CUIR"`, `u32` version (1), `u32` count, then per registration
a `u32` name byte count and the name, the document id as `u64` high and `u64` low, and a `u8` `registry_create`.

## Member indices

Member indices are dense and come from member ids, not from the order members are written in: the properties take
`0..P-1` in member-id order, and these are their store slots; the events then take `P..P+E-1` in member-id order.
`contract_property::index` and `contract_event::index` hold them. In the HUD test fixture, the seven properties with
ids 1 to 8 take indices 0 to 6, and `PauseClicked`, member id 5, takes index 7.

A subscription to a property's index is its Changed event, raised when the property's published value changes. An
index means something only under the contract hash it was resolved against, which is why every runtime call that
takes one from generated code takes the hash too.

## The hash encoding

The contract hash is FNV-1a 64 over these bytes, numbers little-endian and strings as a `u32` byte count and their
bytes:

```text
string contract name
per member, properties and events merged in member-id order:
  u32 id, u8 category (0 property, 1 event), string name, then
  property: u8 kind (value_kind's value), u8 direction (member_direction's value)
  event:    u32 payload field count (0), then per field: string name, u8 kind
```

A rename, a kind, a direction, a category, a payload, an added or removed member, or the contract's name changes the
hash. Defaults, `maxBytes`, notes and the order members are written in do not, so editing a default keeps the
generated code valid. `tests/ui/test_contract.cpp` pins the HUD fixture's hash.

> [!CAUTION]
> The generated C# bakes the hash, and a facade whose hash does not match an instance's is refused with
> `CONTRACT_MISMATCH` before it writes. Changing the bytes hashed changes the hash of every document already
> generated against: keep the encoding as it is, and the numbers of `value_kind` and `member_direction` with it.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Function | Purpose |
|---|---|
| `result<void> register_asset_types(assets::asset_type_registry &, assets::importer_registry &)` | the two types and their importers |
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
