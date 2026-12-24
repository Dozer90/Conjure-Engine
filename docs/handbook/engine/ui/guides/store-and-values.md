[Engine](../../../engine.md) → [UI](../../ui.md) → [UI](index.md)

# Store and values
<!-- doc-template:guide -->

|---|---|
| Name | Store and values |
| Module | UI |
| `#include` | `conjure/ui/context.h`, `conjure/ui/draw_data.h`, `conjure/ui/handles.h`, `conjure/ui/instance.h`, `conjure/ui/store.h`, `conjure/ui/ui_registry.h`, `conjure/ui/value.h` |
| Overview | [UI](../../ui.md) |

<!-- doc-content:purpose:start -->
The layers under the game UI runtime: the values a document's members hold (`conjure/ui/value.h`), the presentation
store that keeps them for one instance (`conjure/ui/store.h`), the handles and error codes that name things
(`conjure/ui/handles.h`), instances (`conjure/ui/instance.h`) and the contexts that own them
(`conjure/ui/context.h`), the project's registry document (`conjure/ui/ui_registry.h`), and the draw data a context
paints into (`conjure/ui/draw_data.h`). Everything is in `namespace conjure::ui`. Engine code normally reaches these
through `ui_runtime` ([Running the game UI](running-game-ui.md)); use them directly in tests, tools and the runtime
itself.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
```cpp
#include "conjure/ui/store.h"

#include <array>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

// Records what a publication settles; it acts on the records only after publish() returns.
class recording_sink final : public change_sink {
    public:
        std::vector<published_change> changes = {};

    public:
        void on_published(const published_change &change) override {
            changes.push_back(change);
        }
};

core::result<void> score_frame(u64 frameIndex, instance_handle owner) {
    const std::array<member_layout, 2> layout = {
      member_layout{.defaultValue = value_view::of_int(5)},                             // member 0: INT
      member_layout{.defaultValue = value_view::of_string("Ready"), .capacity = 64},    // member 1: STRING
    };
    presentation_store store{layout};
    recording_sink sink = {};

    CONJURE_TRY(store.stage(0, value_view::of_int(10), change_origin::BACKEND, {}));
    // store.read_backend(0).as_int() == 10: the writer reads its own write at once
    // store.read_published(0).as_int() == 5: the frontend still sees the default
    store.publish(frameIndex, owner, sink);                 // step 3: one change; member 0 is CHANGED
    return {};
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Hold one value of a member's kind | `value_view::of_int(120)`, `of_string("Ada")`, `of_colour(...)`; `as_int()`, `as_string()` |
| Compare two values as publication does | `values_equal(left, right)` |
| Stage a write for the next publication | `presentation_store::stage(member, value, origin, cause)` or `ui_context::stage(instance, ...)` |
| Read what Game code wrote this frame | `read_backend(member)` (store) or `ui_context::read(instance, member)` |
| Read what the frontend shows | `read_published(member)`; `read_previous(member)` for the value before the last change |
| Publish the staged writes | `presentation_store::publish(frameIndex, owner, sink)` or `ui_context::publish(frameIndex, sink)` |
| Create, find and name instances | `ui_context::create_instance(desc)`, `find(handle)`, `register_instance(name, handle)`, `find_registered(name)` |
| Keep an instance across the native boundary | `instance_handle::to_u64()` and `instance_handle::from_u64()` |
| Read a `.uiregistry.json` file | `parse_registry_document(text, diagnostics, file)`; `write_registry_document(document)` writes it back |
| Read a context's paint | `draw_data`: `vertices`, `indices`, `commands`, `effects` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
The types are described with the task they belong to in the sections below: values first, then the store, its
writers and publication, then handles, instances and contexts, the registry document and the draw data.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Values

A member's kind is a `value_kind`. The numbers are stable, because the contract hash, the generated C# facades and
the native API name kinds by them. The store holds six kinds (`is_stored_kind()` is true for them):

| Kind | Holds | `value_view` |
|---|---|---|
| `BOOL` | a `bool` | `of_bool()`, `as_bool()` |
| `INT` | an `i32` | `of_int()`, `as_int()` |
| `FLOAT` | an `f32`, bit for bit | `of_float()`, `as_float()` |
| `COLOUR` | linear RGBA as a `math::vec4` | `of_colour()`, `as_colour()` |
| `STRING` | UTF-8 bytes, at most `MAX_STRING_BYTES` (64 KiB) | `of_string()`, `as_string()` |
| `ASSET` | an `assets::asset_id`; the null id is no asset | `of_asset()`, `as_asset()` |

`ENUM`, `LOCALISED_TEXT`, `ID`, `DATETIME`, `ANCHOR`, `RECORD` and `LIST` are declared for later documents; the
document reader refuses them with `UI_NOT_YET_SUPPORTED`. `value_kind_name()` gives the upper-case name documents
use.

A `value_view` is a typed view of one value and is trivially copyable. Inline kinds are copied into it; a `STRING`
views bytes somebody else owns. A default view is `BOOL` false, `zero_of(kind)` is a kind's zero value, and reading a
view as another kind asserts and returns that kind's zero. `values_equal()` is the equality publication uses: `BOOL`,
`INT` and `ASSET` compare bitwise, `FLOAT` and `COLOUR` compare bitwise after every NaN becomes one quiet NaN and -0
becomes +0, `STRING` compares bytes, and values of two kinds are never equal.

A member's `member_direction` says who may write it: `SHARED` (both sides), `INPUT` (the backend writes, the frontend
reads) or `OUTPUT` (the frontend writes, a backend write fails with `READ_ONLY`).

Every change records where it came from:

| Type | Values | Meaning |
|---|---|---|
| `change_origin` | `DEFAULT`, `BACKEND`, `USER`, `FRONTEND`, `EDITOR`, `AGENT`, `PREVIEW`, `APPLY_STATE`, `RELOAD`, `RESET` | which writer staged or wrote the value; it decides when the value publishes |
| `change_method` | `DIRECT`, `SCRIPT`, `INDIRECT`, `TOOL`, `RESET` | how it came about, as an event handler sees it; `method_of(origin)` gives the method a write starts with |
| `change_cause` | `placeInstance`, `placeNode`, `method`, `flags` (`FROM_HOST_BIND`) | 8 bytes: what started the change and where; the default is `INDIRECT` with no place |

## The presentation store

`presentation_store` holds every member of one instance. It is built once from one `member_layout` per member, in
member-index order (`defaultValue`, whose kind is the member's kind; `capacity`, the bytes a `STRING` reserves,
`DEFAULT_STRING_CAPACITY` 256 unless the contract says otherwise; `direction`), and is never resized. Every member
starts published at its default with origin `DEFAULT`.

Each member is a 128-byte `member_slot`. An inline value lives in a 24-byte `value_cell`, and a slot has three: the
**published** value the frontend sees, the **pending** value a writer staged this frame, and the **previous** value,
the one published before the last change. A `STRING` member leaves its cells unused: its bytes live in three
`text_buffers`, `std::string`s that reserve the member's capacity (at least 1 byte, at most `MAX_STRING_BYTES`) when
the store is built. Publication rotates which buffer is pending, published and previous, so it copies nothing, and a
steady frame of staging and publishing allocates nothing.

A member's state is three `member_flags`:

| Flag | Set | Cleared |
|---|---|---|
| `PENDING` | a value is staged | at the next publication |
| `CHANGED` | the published value changed, at a publication or by a frontend write | at the store's next publication |
| `CONFLICT` | a staged `USER` edit was replaced by another writer in the same frame | at the next publication |

> [!NOTE]
> A store is published only in a frame something was staged into it, so a `CHANGED` mark can be several frames old.
> Code that reacts to changes uses what the sink is told, not `CHANGED`.

## Staging and read-your-writes

`stage(member, value, origin, cause, writerTag)` stages a value for the next publication. It takes the staged
origins: `BACKEND`, `USER`, `EDITOR`, `AGENT`, `PREVIEW`, `APPLY_STATE`, `RELOAD` and `RESET`. A later stage of the
same member replaces the earlier one. It fails, writing nothing, with:

| Error | When |
|---|---|
| `UNKNOWN_MEMBER` | the index is outside the store |
| `KIND_MISMATCH` | the value's kind is not the member's |
| `READ_ONLY` | a `BACKEND` write to an `OUTPUT` member, or a `USER` write to an `INPUT` one |
| `INVALID_ARGUMENT` | a `STRING` over `MAX_STRING_BYTES` (the message names the member), or the origin `FRONTEND` or `DEFAULT`, which never stage |
| `INVALID_STATE` | a sink stages inside `publish()` (it also asserts) |

Reads come in three kinds. `read_backend(member)` is the value Game code reads: the staged value while one waits,
else the published one, so a writer sees its own write at once (read-your-writes) while the frontend keeps showing
the published value until step 3. `read_published(member)` is the frontend's value, `read_previous(member)` the value
before the last change (the default before any). `last_cause()` and `last_writer()` report the staged write while one
waits; `last_origin()` and `last_change_frame()` describe the published value.

> [!WARNING]
> A `STRING` view the store returns points into the member's buffers. It is valid until that member's next stage,
> frontend write or publication; copy the bytes if you need them longer.

## Writers and conflicts

Writers reach a member in two ways. Staged writers (Game code, a player's step-1 input, the editor's inspector, the
protocol, preview samples, reloads and resets) go through `stage()` and publish together at step 3. The frontend's
own step-4 writes (a reaction, an action or a binding) go through `write_frontend(frameIndex, member, value, cause,
writerTag)`, straight to the published value with origin `FRONTEND`: the previous value is kept, `CHANGED` is set,
and an equal value changes nothing. `write_frontend()` fails with `READ_ONLY` on an `INPUT` member, and with the
`UNKNOWN_MEMBER`, `KIND_MISMATCH` and `INVALID_ARGUMENT` cases of `stage()`. A value still staged for the member
publishes at the next step 3 if it differs from the frontend's.

When a staged `USER` edit is replaced in the same frame by a writer of another origin, the store sets `CONFLICT` and
remembers the user's cause and writer. The publication that settles the member reports a `write_conflict` naming
both writers (`winnerOrigin`, `winnerCause`, `winnerTag`, `userCause`, `userTag`) and whether the final value changed
the published one, so the inspector's history can show which edit lost.

## Publication

`publish(frameIndex, owner, sink)` is step 3 for one store. It visits only the staged members, in member-index order.
A member whose final staged value differs from its published value under `values_equal()` becomes published, the old
value becomes previous, the staged origin, cause and writer are recorded, and the sink's `on_published()` receives a
`published_change` (`instance`, `member`, `origin`, `cause`, `writerTag`). An equal value publishes nothing and keeps
the published value's origin, cause and writer. A member with `CONFLICT` set reaches `on_conflict()` either way,
before its `on_published()`. Publication clears every `PENDING` and `CONFLICT` mark and the `CHANGED` marks left
from the store's previous publication, and returns the number of changes.

> [!WARNING]
> A `change_sink` records what it is told and acts after `publish()` returns. Inside `on_published()` or
> `on_conflict()` it must not stage into or publish the store, nor create, destroy, register, stage or publish on
> the context being published: each of these asserts and is refused with `INVALID_STATE` (a nested `publish()`
> returns 0).

## Handles and registrations

`conjure/ui/handles.h` names things without pointers:

| Type | What it is |
|---|---|
| `context_id` | `NONE` (0) or `GAME` (1); `GAME_CONTEXT` is the runtime's one game context |
| `instance_handle` | `index` (the context id in the high 16 bits, the slot in the low `INSTANCE_SLOT_BITS`) and `generation`; `is_valid()`, `context()`, `slot()`, `to_u64()` (the generation in the high 32 bits) and `from_u64()` |
| `element_handle` | an instance and an element of its tree |
| `subscription_handle` | a subscription to an event, from `ui_runtime::subscribe()` |
| `renderer_target_ref` | the render target a context draws to; the null reference is the game view |
| `member_index` | a member's index in its instance's store; `NO_MEMBER` is 0xFFFF |

An instance handle is a slot-map key: destroying an instance bumps its slot's generation, generation 0 is never
issued and a wrapped slot is retired, so a stale handle fails with `INSTANCE_NOT_ALIVE` and never names another
instance. Every call that takes a handle checks it again, and a handle carries its context id, so another context's
handle is never alive. `to_u64()` is what C# keeps.

Failures are `core::error`s of category `"ui"` with a `ui_error` code; `ui_error_name()` gives its name. The codes:
`INSTANCE_NOT_ALIVE`, `ELEMENT_NOT_ALIVE`, `CONTEXT_NOT_FOUND`, `ALREADY_REGISTERED`, `READ_ONLY`, `KIND_MISMATCH`,
`CONTRACT_MISMATCH` (the caller compiled against another contract hash), `UNKNOWN_MEMBER`, `WRONG_THREAD`,
`LIMIT_REACHED`, `NOT_YET_SUPPORTED`, `DOCUMENT_INVALID` (a document failed its schema; the diagnostics say where)
and `QUEUE_FULL`. See C++ guide: [Errors and results](../../core/guides/errors-and-results.md).

A `ui_instance` (`conjure/ui/instance.h`) is one instance of a document: its `document()` asset id, its
`contract_hash()`, its `context()` and its `store()`. `matches(hash)` compares the hash. An `instance_desc` gives the
document, the hash and the `members` span of `member_layout`s its store is built from.

## Contexts and the empty surface

A `ui_context` (`conjure/ui/context.h`) owns a surface, its instances, the names they are registered under and the
list of instances written this frame. A `context_desc` sets the `surface`, the `referenceSize` (1920 x 1080 by
default), the `safeArea` insets, the render `target`, the `kind` (`GAME`; `PREVIEW` and `PANEL` are later kinds),
the `scalePolicy` and the `owningPlayer` (`PLAYER_ANY` by default). Only `MATCH_MIN` is laid out: `scale()` is the
smaller of the layout surface's two axis ratios to the reference size, and 0 before the first non-empty surface.

| Call | Does |
|---|---|
| `create_instance(desc)` | an instance with every member at its default; fails with `WRONG_THREAD`, `LIMIT_REACHED` (`MAX_INSTANCES_PER_CONTEXT`, 4096, live) and `INVALID_STATE` inside publish |
| `destroy_instance(handle)` | destroys it at once and drops every registration naming it |
| `destroy_all_instances()` | every instance and registration, when Play stops or at shutdown |
| `find(handle)` | the instance or `nullptr`; `is_alive(handle)` |
| `register_instance(name, handle)` | fails with `INVALID_ARGUMENT` (empty name) and `ALREADY_REGISTERED` (the existing registration stays); one instance may have several names |
| `find_registered(name)` | the instance or the null handle, an empty registration |
| `stage(instance, member, value, origin, cause)` | the store's `stage()` after checking the thread and the handle; the first staged write of a frame puts the instance on the dirty list |
| `read(instance, member)` | the store's `read_backend()` |
| `publish(frameIndex, sink)` | publishes the dirty instances in the order of their first write and empties the list; an idle frame visits none |

> [!WARNING]
> `find()` returns a pointer that lives only until the next create or destroy in that context: keep the handle.
> The context checks no contract hash when it stages or reads; `ui_runtime::set_value()` checks the C# facade's hash
> before it stages, so call through the runtime when the member index comes from generated code.

`set_surface(rect)` sets the surface for this frame. An empty surface (no area) is allowed: `surface_is_empty()` is
then true and layout, paint and pointer input skip the context, while `layout_surface()` keeps the last non-empty
surface, so the layout and hit testing are still there when the picture comes back. `has_layout_surface()` is false
until the first non-empty surface.

## The registry document

A project's `.uiregistry.json` names the instances the runtime creates and registers. `parse_registry_document(json,
diagnostics, file)` reads one strictly into a `registry_document`, its `registry_entry`s (`name`, `asset` as written,
`create`) in file order; `find(name)` looks one up. Format `REGISTRY_FORMAT` (`"conjure.ui_registry"`), version
`REGISTRY_VERSION` (1):

```json
{
  "format": "conjure.ui_registry",
  "version": 1,
  "instances": [
    {"name": "Hud", "asset": "assets://ui/gameplay_hud.ui.json", "create": "STARTUP"}
  ]
}
```

`STARTUP` entries are created hidden and registered when the runtime starts or Play begins. A name must pass
`is_registration_name()`: an ASCII letter or `_`, then letters, digits and `_`, at most 64 bytes, and no reserved C#
keyword, so the generated `UI.Instances.<Name>` compiles.

Every problem the reader finds goes into `diagnostics` (cleared first) as a `ui_diagnostic`: a stable `code`, the
`file`, the JSON `pointer` of the value at fault, the 1-based `line` of its member and a `message` for the game maker.
They come in line order, and any problem fails the read with `DOCUMENT_INVALID`, one line per problem in the form
`<file>:<line>: <code> at '<pointer>': <message>`. A wrong `format` or `version` stops the read there.

| Code | Problem |
|---|---|
| `UI_JSON_INVALID` | the text is not JSON (the parser's line) |
| `UI_SCHEMA` | a missing or unknown member, a value of the wrong type, another format or version |
| `UI_REGISTRATION_NAME_INVALID` | `is_registration_name()` is false |
| `UI_DUPLICATE_NAME` | a name used twice |
| `UI_ASSET_PATH_INVALID` | not `<mount>://<path>`, or a path with an empty, `.` or `..` segment or a backslash |
| `UI_NOT_YET_SUPPORTED` | `"create": "MANUAL"`, `profiles` or `dragTypes` |

The importer adds `UI_ASSET_NOT_FOUND` for an entry whose path names no asset; see
[Documents and registries](documents-and-registries.md). `write_registry_document(document)` writes the canonical
text: two-space indentation, members in schema order, `create` always written and a final newline. Reading it back
gives an equal document, and writing that again gives the same bytes.

## Draw data

A `draw_data` is what one context paints in a frame, shaped like an ImGui draw list: `vertices`, `indices` (three per
triangle), `commands`, text `effects`, the `viewport` (the context's surface in its target) and the `target`.
`clear()` empties it and keeps the capacity; `empty()` is true when it holds no command.

A `draw_vertex` is 24 bytes: `position` in pixels of the target, `uv` as a fraction of the command's texture or
page, `colour` as straight-alpha RGBA8, display-referred, red in the low byte (`pack_display_colour()` turns a linear
colour into it, alpha kept linear), and `params` (`draw_vertex_params(effect, occlusionSlotPlusOne)`). Its layout is
the renderer's `ui_vertex`, so extraction copies vertices and indices flat into a
[`ui_draw_list`](../../renderer/ui-draw-list.md).

A `draw_command` draws `indexCount` indices from `firstIndex` under one `clip` rectangle with one `draw_material`:

| Material | Draws | Command field |
|---|---|---|
| `SOLID` | the vertex colour | none |
| `IMAGE` | the vertex colour times the image | `texture`, the image's texture asset |
| `SDF_TEXT` | the vertex colour, its alpha times a signed distance field page's coverage | `glyphs` and `effect` |
| `COVERAGE_TEXT` | the vertex colour, its alpha times a coverage page | `glyphs` |

The material order matches the renderer's `ui_material`. A `glyph_page_ref` names a page by `font` and `page`, `from` a
font document (`FONT_PAGE`) or the dynamic glyph pool (`DYNAMIC_POOL`). For a font document, `family` is the identity of
the payload that holds the page, so a command painted before a reload finds no page instead of the wrong glyphs. A
`text_effect` holds `softness` and `edgeGain`. The game UI's paint writes `SOLID`, `IMAGE`, `COVERAGE_TEXT` for DYNAMIC
and RASTER fonts and `SDF_TEXT` for SDF fonts; see [Layout and paint](layout-and-paint.md).
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Function | Purpose |
|---|---|
| `value_view::of_bool / of_int / of_float / of_colour / of_string / of_asset (value)`, `zero_of(value_kind)` | make a value |
| `as_bool() / as_int() / as_float() / as_colour() / as_string() / as_asset()`, `kind()` | read a value |
| `bool values_equal(const value_view &, const value_view &)` | publication's equality |
| `bool is_stored_kind(value_kind)`, `string_view value_kind_name(value_kind)`, `change_method method_of(change_origin)` | kind and origin helpers |
| `explicit presentation_store(span<const member_layout>)` | one member per layout entry, at its default |
| `result<void> stage(member_index, const value_view &, change_origin, const change_cause &, u32 writerTag = 0)` | stage a write |
| `result<void> write_frontend(u64 frameIndex, member_index, const value_view &, const change_cause &, u32 writerTag = 0)` | a step-4 write to the published value |
| `u32 publish(u64 frameIndex, instance_handle owner, change_sink &)` | step 3 for one store |
| `value_view read_backend / read_published / read_previous (member_index)` | the three reads |
| `member_flags flags(member_index)`, `last_origin`, `last_cause`, `last_writer`, `last_change_frame`, `kind_of`, `direction_of`, `member_count()`, `has_pending()` | member state |
| `ui_context(context_id, const context_desc &)` | a context owned by the calling thread |
| `result<instance_handle> create_instance(const instance_desc &)` / `result<void> destroy_instance(instance_handle)` / `void destroy_all_instances()` | instance lifetime |
| `result<void> register_instance(string_view, instance_handle)` / `instance_handle find_registered(string_view)` | registrations |
| `result<void> stage(instance_handle, member_index, const value_view &, change_origin, const change_cause &, u32 = 0)` / `result<value_view> read(instance_handle, member_index)` / `u32 publish(u64, change_sink &)` | values through a context |
| `void set_surface(const math::rect &)`, `surface_is_empty()`, `has_layout_surface()`, `layout_surface()`, `f32 scale()` | the surface |
| `string_view ui_error_name(ui_error)` | an error code's name |
| `result<registry_document> parse_registry_document(string_view json, vector<ui_diagnostic> &, string_view file = {})` | read a registry |
| `string write_registry_document(const registry_document &)`, `bool is_registration_name(string_view)` | write a registry, check a name |
| `u32 pack_display_colour(math::vec4)`, `u32 draw_vertex_params(u16 effect, u16 occlusionSlotPlusOne = 0)` | vertex helpers |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Documents and registries](documents-and-registries.md) for contracts, member indices and the importers
- C++ guide: [Running the game UI](running-game-ui.md) for the runtime that drives contexts frame by frame
- C++ guide: [Layout and paint](layout-and-paint.md) for how a context's draw data is made
- C++ guide: [Errors and results](../../core/guides/errors-and-results.md) for `core::result`
- C++ guide: [Containers](../../core/guides/containers.md) for the slot map behind instance handles
- 🛠 Handbook: [UI module](../../ui.md)
<!-- doc-content:related:end -->
