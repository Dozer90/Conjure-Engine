[Engine](../../../engine.md) → [UI](../../ui.md) → [UI](index.md)

# Store and values
<!-- doc-template:guide -->

|---|---|
| Name | Store and values |
| Module | UI |
| `#include` | `conjure/ui/context.h`, `conjure/ui/draw_data.h`, `conjure/ui/handles.h`, `conjure/ui/instance.h`, `conjure/ui/store.h`, `conjure/ui/ui_registry.h`, `conjure/ui/value.h`, `conjure/ui/value_data.h` |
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
the native API name kinds by them. `value_kind_name()` gives the upper-case name a document uses.

| Kind | Holds | `value_view` |
|---|---|---|
| `BOOL` | a `bool` | `of_bool()`, `as_bool()` |
| `INT` | an `i32` | `of_int()`, `as_int()` |
| `FLOAT` | an `f32`, bit for bit | `of_float()`, `as_float()` |
| `ENUM` | the zero-based position of a name in the contract's enum, as a `u32` | `of_enum()`, `as_enum()` |
| `COLOUR` | linear RGBA as a `math::vec4` | `of_colour()`, `as_colour()` |
| `STRING` | UTF-8 bytes, at most `MAX_STRING_BYTES` (64 KiB) | `of_string()`, `as_string()` |
| `LOCALISED_TEXT` | a string-table key and up to four arguments | `of_bytes()`, `bytes()` |
| `ASSET` | an `assets::asset_id`; the null id is no asset | `of_asset()`, `as_asset()` |
| `ID` | an opaque `u64` | `of_id()`, `as_id()` |
| `DATETIME` | `i64` milliseconds since 1970-01-01T00:00:00Z | `of_datetime()`, `as_datetime()` |
| `ANCHOR` | an entity and an offset | `of_anchor()`, `as_anchor()` |
| `RECORD` | the fields of one record | `of_bytes()`, `bytes()` |
| `LIST` | rows of one record type | `of_bytes()`, `bytes()` |
| `DURATION` | a signed interval in milliseconds, as an `i64` | `of_duration()`, `as_duration()` |

A `value_view` is trivially copyable. `views_bytes(kind)` is true for `STRING`, `LOCALISED_TEXT`, `RECORD`,
and `LIST`. Keep their bytes alive while using the view. For the last three, `of_bytes()` takes the kind and
the encoding described in `conjure/ui/value_data.h`. The other kinds travel inside the view. A default view
is `BOOL` false. `zero_of(kind)` gives a kind's zero value.

Publication compares values with `values_equal()`. Different kinds never compare equal. A string compares by
bytes, localised text by key and arguments in order, a record by field, and a list by row. Floats, colours, and
anchor offsets compare bitwise after every NaN becomes one quiet NaN and -0 becomes +0. Other values compare bitwise.

A member's `member_direction` says who may write it: `SHARED` (both sides), `INPUT` (the backend writes, the frontend
reads) or `OUTPUT` (the frontend writes, a backend write fails with `READ_ONLY`).

Every change records where it came from:

| Type | Values | Meaning |
|---|---|---|
| `change_origin` | `DEFAULT`, `BACKEND`, `USER`, `FRONTEND`, `EDITOR`, `AGENT`, `PREVIEW`, `APPLY_STATE`, `RELOAD`, `RESET` | which writer staged or wrote the value; it decides when the value publishes |
| `change_method` | `DIRECT`, `SCRIPT`, `INDIRECT`, `TOOL`, `RESET` | how it came about, as an event handler sees it; `method_of(origin)` gives the method a write starts with |
| `change_cause` | `placeInstance`, `placeNode`, `method`, `flags` (`FROM_HOST_BIND`) | 8 bytes: what started the change and where; the default is `INDIRECT` with no place |

## The presentation store

`presentation_store` takes one `member_layout` per value in member-index order. `defaultValue` gives the kind and
the initial published value, with origin `DEFAULT`. `direction` controls who can write it. Set `enumValues` to the
number of names for an `ENUM`, or `record` to the type of a `RECORD` or of each `LIST` row.

Each `member_slot` holds three versions of the value. The frontend sees the **published** value. A writer stages
the **pending** value. The **previous** value is what was published before the last change. Inline values use
three `inline_value` fields. For kinds that view bytes, `byte_buffers` holds three strings instead. Each reserves
`capacity` bytes (256 by default), clamped between 1 and `MAX_STRING_BYTES` for strings or `MAX_ENCODED_BYTES`
for encoded values. Publication rotates the buffers. Staging within the reserved capacity avoids growing them.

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
| `INVALID_ARGUMENT` | a value that fails `check_value()`, such as an out-of-range enum or a string over `MAX_STRING_BYTES`, or the origin `FRONTEND` or `DEFAULT` |
| `INVALID_STATE` | a sink stages inside `publish()` (it also asserts) |

Reads come in three kinds. `read_backend(member)` is the value Game code reads: the staged value while one waits,
else the published one, so a writer sees its own write at once (read-your-writes) while the frontend keeps showing
the published value until step 3. `read_published(member)` is the frontend's value, `read_previous(member)` the value
before the last change (the default before any). `last_cause()` and `last_writer()` report the staged write while one
waits; `last_origin()` and `last_change_frame()` describe the published value.

> [!WARNING]
> For any kind that views bytes, the store returns a view into the member's buffers. Copy the bytes if you need
> them beyond that member's next stage, frontend write, or publication.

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

## Slider Writes

A local slider reads its pending edit if there is one. A two-way slider reads its source with read-your-writes.
Left and Right move by `keyStep`. On a stepped range the requested distance becomes at least one whole step,
rounded to the nearest number of steps. A short final interval still works in both directions. A pointer drag
snaps to the nearer stop, choosing the higher one on a tie. A zero step lets the pointer move continuously.
The arithmetic uses double precision before conversion back to `f32`.

1. A successful edit that moves the value runs `user_value_edited` with `DIRECT` and the editing player.
   An unbound slider keeps the latest edit locally. A two-way slider stages a `USER` write with the node as
   the cause. A later backend correction can prevent a published change without undoing the edit route.
2. At publication the local slider runs `value_changed` once if its final value differs. An unconverted
   binding runs that route when its source publishes a change. A subscribed float property queues its own
   Changed event with previous and current values. Several edits can therefore give one publication.
3. For a converted binding, evaluation in step 4 compares the clamped result with the previous slider value.
   Equal results suppress `value_changed` even when an input changed. For `ratio`, either the source or
   maximum can supply the cause. Merge methods and players independently. Different methods give `INDIRECT`,
   different players give `PLAYER_ANY`, and matching information survives.

A script writes a property with method `SCRIPT`. The control clamps to its range without snapping a script
value to the step grid. NaN places the thumb at the minimum. Neither operation rewrites the script's stored
value. The next player step starts from the clamped value. A script write can trigger a change route but
does not count as a player edit. A display-only slider takes no edits or focus.

## Handles And Registrations

`conjure/ui/handles.h` names things without pointers:

| Type | What it is |
|---|---|
| `context_id` | `NONE` (0) is invalid. `GAME_CONTEXT` (`GAME`, 1) is the default. `ui_runtime::create_context()` assigns further ids for split-screen players or previews. |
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

A `ui_context` (`conjure/ui/context.h`) owns a surface, instances, registered names, and a dirty list.
`context_desc` sets the surface, safe area, render target, player, reference size, scale policy, and content
scale. The runtime accepts `GAME` and `PREVIEW`. `PANEL` is reserved. `owningPlayer` defaults to `PLAYER_ANY`.
`scale()` returns zero until a non-empty surface is available. See
[Layout](layout-and-paint.md#layout) for the three scale policies.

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
| [`value_view` constructors and accessors](#values), `zero_of(value_kind)`, `kind()` | make or read a value |
| `bool values_equal(const value_view &, const value_view &)` | publication's equality |
| `bool views_bytes(value_kind)`, `string_view value_kind_name(value_kind)`, `change_method method_of(change_origin)` | kind and origin helpers |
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
