[Engine](../../../engine.md) → [UI](../../ui.md) → [UI](index.md)

# Running the game UI
<!-- doc-template:guide -->

|---|---|
| Name | Running the game UI |
| Module | UI |
| `#include` | `conjure/ui/providers.h`, `conjure/ui/ui_runtime.h` |
| Overview | [UI](../../ui.md) |

<!-- doc-content:purpose:start -->
`ui_runtime` (`conjure/ui/ui_runtime.h`) runs the game UI: its GAME context and the instances in it, the screen
shown, the subscriptions C# holds, the events waiting for Game code and each frame's draw data. The engine holds one
and drives it through five frame steps on the main thread. It reads what other modules own through the providers in
`conjure/ui/providers.h`: image sizes from an `image_metrics_provider` and font families from a `font_provider`.
This page covers the frame steps, the push rule that keeps an idle UI free, and the providers.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
```cpp
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"

#include <cstddef>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

// Steps 2 to 4 of a frame, as the engine's systems run them on the main thread.
class hud_driver {
    private:
        ui_runtime &mRuntime;
        std::vector<event_delivery> mRecords = {};      // kept between frames, so a steady frame allocates nothing
        std::vector<std::byte> mPayload = {};
        u64 mFrameIndex = 0;

    public:
        explicit hud_driver(ui_runtime &runtime) : mRuntime(runtime) {}

        core::result<instance_handle> show(const ui_document &hud) {
            CONJURE_TRY_ASSIGN(const instance_handle instance, mRuntime.create_instance(GAME_CONTEXT, hud));
            CONJURE_TRY(mRuntime.register_instance(GAME_CONTEXT, "Hud", instance));
            CONJURE_TRY(mRuntime.show_screen(instance));     // the base screen from the next step 3
            return instance;
        }

        void frame(f32 deltaSeconds) {
            mRuntime.take_events(mRecords, mPayload);        // step 2: deliveries for Game code
            mRuntime.publish(++mFrameIndex);                 // step 3: manager operations, then staged values
            mRuntime.update(deltaSeconds);                   // step 4: bind, layout and paint
        }
};
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Create the runtime | `ui_runtime runtime(runtime_desc{.fonts = &fonts, .pool = pool})` |
| Show a document | `create_instance(GAME_CONTEXT, document)`, then `show_screen(instance)` |
| Write a value from Game code | `set_value(instance, document.contract_hash(), member, value_view::of_int(50))` |
| Read it back before it publishes | `get_value(instance, contractHash, member)` |
| Hear an event or a property change | `subscribe(subscription_desc)`; deliveries come from `take_events()` |
| Feed it input | `route_event(event)` with positions in surface pixels; `captures_pointer()` |
| Give it image sizes and fonts | `set_image_metrics_provider()`, `set_font_provider()` |
| End every font's fallback chain with one more font | `set_global_font_fallback(family)` |
| Hide the UI without losing its layout | `set_surface(GAME_CONTEXT, {})` |
| Get the frame's paint | `draw_data_of(GAME_CONTEXT)` after `update()`; `glyph_pool().dirty_pages()` to upload |
| Prove a frame did no work | `counters()` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `runtime_desc` | `game` (the GAME context's `context_desc`), `images`, `fonts` (may be set later), `pool` (`text::glyph_pool_desc`), `jobs` (the workers glyphs rasterise on; `nullptr` for this thread) |
| `subscription_desc` | `instance`, `event` (a member index), `managedSlot`, `managedGeneration`, `ownerScript` |
| `event_delivery` | `instance`, `managedSlot`, `managedGeneration`, `payloadOffset`, `payloadSize`, `event`, `context`, `method`, `player`, `released` |
| `runtime_counters` | `instancesPublished`, `changesPublished`, `bindingsEvaluated`, `occurrencesQueued`, `layoutsRun`, `paintsRun`, `managerOperations` |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The runtime

`ui_runtime(desc)` creates the runtime and its GAME context, owned by the calling thread. A `game` description whose
kind is not `GAME`, or whose scale policy is not `MATCH_MIN`, asserts and is replaced by the default. The runtime is
neither copyable nor movable: the engine and the bindings keep a pointer to it. `game_context()` returns the
context, and `find_context(id)` a context by id or `nullptr`.

`create_instance(context, document)` creates a hidden instance of an imported document; it fails with
`WRONG_THREAD`, `CONTEXT_NOT_FOUND`, `INVALID_ARGUMENT` (a document that holds no program), `LIMIT_REACHED` and the
context's errors. `show_screen(instance)` queues ShowScreen: at the next step 3 the instance becomes its context's
base screen, and the screen shown before is hidden and kept. Showing the base screen again changes nothing, a queued
ShowScreen of an instance destroyed before step 3 is dropped, and more than `MAX_MANAGER_OPERATIONS` (4096) in one
frame fail with `QUEUE_FULL`. Only the shown screen is laid out and painted. `active_screen(context)` is the shown
instance or the null handle.

`destroy_instance(instance)` destroys an instance at once, drops its queued operations and occurrences, and releases
its subscriptions: the next `take_events()` appends one released delivery for each, so C# frees their slots.
`destroy_all_instances()` ends every instance, subscription and occurrence and releases nothing, because the managed
side is torn down with it. `register_instance(context, name, instance)` and `find_registered(context, name)` work as
the context's do ([Store and values](store-and-values.md#handles-and-registrations)).

`set_value(instance, contractHash, member, value, writerTag)` is how Game code writes. It compares the C# facade's
contract hash with the instance's before it reads the member index, and fails with `CONTRACT_MISMATCH` without
writing, so a facade older than a reloaded document never writes the wrong slot. It then stages the value with
origin `BACKEND`, a cause of method `SCRIPT` that names the instance, and the writer tag. `get_value()` makes the same
check and returns the staged value while one waits (read-your-writes). `matches(instance, hash)` compares the hash.

> [!IMPORTANT]
> Pass the hash the member index was generated with, never a hash read back from the instance. The check is what
> makes an index from generated code safe after a document reloads; every call makes it.

## Subscriptions and events

`subscribe(desc)` subscribes a managed handler to one event of an instance: a declared event's member index, or a
property's index for its Changed event. Native keeps the handler's managed slot and generation, never a delegate. It
fails with `WRONG_THREAD`, `INSTANCE_NOT_ALIVE` and `UNKNOWN_MEMBER` (an index past the contract). `unsubscribe()`
of a subscription already gone succeeds and changes nothing, so disposing never throws. `clear_subscriptions()`
drops every subscription, and the released deliveries not taken yet, when the Game assembly reloads; queued
occurrences stay and reach the subscriptions made after the reload, exactly once.

An occurrence is queued when a button's route emits a declared event (method `DIRECT`) and when a published change
reaches a property with a live subscription (the change's method, `SCRIPT` for a Game code write). A context holds
at most `MAX_QUEUED_OCCURRENCES` (1024): past it the oldest are dropped, with one WARN per frame naming the count.
`take_events(records, payload)` clears both buffers (keeping their capacity), appends the released deliveries, then
fans every occurrence out to the subscriptions live now, in the order they were made. Events carry no payload in
this version, so `payloadSize` is 0.

## The frame steps

The engine runs five steps per frame, all on the main thread:

| Step | Call | Engine system | Does |
|---|---|---|---|
| 1 | `route_event(event)`, `captures_pointer()` | the application's UI event router | each pumped event the layers did not consume, positions in surface pixels; a left press on a shown, enabled button is consumed and arms it, the release over it is its click and runs its routes |
| 2 | `take_events(records, payload)` | `scripting.ui_dispatch` | hands the deliveries to Game code, whose handlers read and stage values |
| 3 | `publish(frameIndex)` | `engine.ui_publish` | applies queued manager operations (ShowScreen), then publishes every staged value; marks each change's dependent bindings and queues its Changed occurrence |
| 4 | `update(deltaSeconds)` | `engine.ui_update` | binds (a new instance evaluates every binding once, others only the bindings marked at step 3), begins the glyph pool's frame, then lays out and paints the shown screen ([Layout and paint](layout-and-paint.md)) |
| 5 | `draw_data_of(context)` | `engine.ui_extract` | the engine uploads the pool's dirty pages and copies the draw data into the renderer's UI draw lists |

Nothing runs frontend behaviour inline. A write is staged and publishes at step 3, a ShowScreen waits for step 3,
and an event raised in step 1 or step 4 waits for the next step 2. A click in step 1 whose step-2 handler writes a
value therefore shows that value in the same frame's draw data.

> [!WARNING]
> The order is fixed: route, take, publish, update, extract. A value staged after `publish()` waits a frame, and
> `draw_data_of()` read before `update()` is the previous frame's paint. A `bool` from `route_event()` says only
> whether the UI consumed a press; releases and level events are never consumed.

## The push rule

The UI does work only when something changed, and only the work the change needs:

- **An idle frame evaluates nothing.** No instance is published, no binding evaluated, nothing laid out or painted,
  no occurrence queued; a context with nothing staged visits no instance.
- **A write evaluates exactly its dependents.** Publication marks the bindings that read the member (as their source
  or as a `ratio` maximum) through the program's reverse index, and step 4 evaluates only those. A text or image
  change lays the tree out again; a colour change only repaints it.
- **An equal write publishes nothing.** Two writes to one member in a frame are one staged value, and a final value
  equal to the published one changes nothing: no binding, no occurrence, no paint.
- **A steady frame allocates nothing.** Every buffer keeps its capacity across frames.

`counters()` counts the work since the runtime was created, and an idle frame moves none of them;
`tests/ui/test_ui_runtime.cpp` proves each rule with them.

Two things repaint without a write:

- A frame that drew stand-in glyphs (past the pool's rasterise budget, or turned away by a full pool), or got no answer
  for a glyph, paints again until every glyph is resident. So does a frame after the pool evicted a page.
- `invalidate_content()` and `invalidate_fonts()` drop every measure, so the next step 4 lays out and paints once. The
  engine calls the first when an image changes size, and the second when a font family finished loading, reloaded or
  went, or the default font changed. `invalidate_fonts()` also has the glyphs of every label
  [rasterised ahead](layout-and-paint.md#text-rasterised-ahead) again.

## The empty surface

`set_surface(context, rect)` sets the surface for the frame; the engine passes the game picture's rectangle each
frame. An empty surface hides the UI without losing it: the layout is kept, nothing is painted (the draw data is
empty), an armed press is forgotten, and every event but focus and cursor enter or leave is ignored, so
`captures_pointer()` is false. The next non-empty surface paints again, and at the same size nothing is laid out
again.

## Providers

`conjure_ui` never links the renderer or reads project settings. The engine installs two providers instead, and layout
and paint ask them on the main thread during step 4; each provider must outlive its installation. Installing or
removing one takes every measure again.

`image_metrics_provider::find_image(id)` returns an image's `image_metrics` (`width`, `height` in pixels and
`colourSpace`, `SRGB` or `LINEAR`), or nothing while the image is not loaded or is not an image: layout then sizes a
`FIT` image at zero and paint draws it white until it is ready. Without a provider every image measures zero.

`font_provider::find_family(id)` resolves the font family a label draws with:

| Asked for | Returns |
|---|---|
| the null id, a label with no font of its own | the project's default family, `ui.default_font` |
| a family a label names | that family |
| a family still loading | the asset system's fallback, the tofu family |
| a family that resolves to none | `nullptr`: the label draws as tofu boxes |

The runtime logs one ERROR per family that resolves to none; for the null id it says to set `ui.default_font` in
`project.json`. Without a provider every label draws as tofu. The engine's UI subsystem implements both providers,
image sizes from the renderer's texture assets and families from the loaded font assets; tests install fakes:

```cpp
#include "conjure/text/text_layout.h"
#include "conjure/ui/providers.h"

using namespace conjure;
using namespace conjure::ui;

// One family for every label, named or not.
class single_family final : public font_provider {
    public:
        text::font_family family = {};

    public:
        [[nodiscard]] const text::font_family *find_family(assets::asset_id) const noexcept override {
            return &family;
        }
};

// runtime.set_font_provider(&fonts);                  // main thread; nullptr removes it
```

> [!WARNING]
> The family a provider returns must stay alive until the next step 4, so a provider that replaces a family (a font
> reloaded) keeps the old one alive until then. The engine then calls `invalidate_fonts()` so labels measure again.

`set_global_font_fallback(family)` gives the family that ends every font's fallback chain, for a character no font of
the chain has ([Laying out text](../../text/guides/laying-out-text.md#fallback-fonts)). It shares the family's payload
and takes every measure again; the tofu family means none. The UI subsystem passes the engine font while
`ui_project_settings::engineFontFallback` is set. `project.json` does not carry that setting yet, so only code sets it.

`glyph_pool()` is the dynamic glyph pool every context draws DYNAMIC text from; after step 4 the renderer uploads its
`dirty_pages()`, and a draw command's `glyph_page_ref` names one of its pages, or a page of a RASTER or SDF font, whose
pages the UI subsystem uploads when the font loads. The pool's settings come from
`runtime_desc::pool`. See [The glyph pool](../../text/guides/glyph-pool.md) for its pages and budgets, and
[Fonts and import](../../text/guides/fonts-and-import.md) for the font assets families come from.

## The capability table

Everything a document can make the runtime do is listed in one closed table in `engine/src/ui/capability_table.h`:
the action `emit`, the converters `fmt`, `ratio` and `select`, the element event `clicked`, and the services
`document_assets` (the sizes and families of the assets the document names) and `glyph_lookup`. Nothing in it names
an entity, a component, a scene, physics, a C# member or an engine service: the UI changes presentation and raises
declared events, and gameplay decides what they mean.

> [!IMPORTANT]
> The code that runs a capability checks it with `static_assert(detail::admits(...))`, so a new opcode does not
> build without its row, and `tests/ui/test_capabilities.cpp` compares the table with
> `tests/ui/data/capabilities.approved.json`. Add the row and the approved entry in the same change, with the use
> it serves.

## Threads

The runtime belongs to the thread that created it, the main thread. Calls that change or read instances from another
thread fail with `WRONG_THREAD`, and the frame steps and `destroy_all_instances()` assert, so nothing is ever applied
inline from a worker. Inside step 4 glyphs rasterise across `runtime_desc::jobs`, and the pool packs them on the
main thread before paint draws.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Function | Purpose |
|---|---|
| `explicit ui_runtime(const runtime_desc &)` | the runtime and its GAME context |
| `ui_context &game_context()` / `ui_context *find_context(context_id)` | the contexts |
| `void set_image_metrics_provider(const image_metrics_provider *)` / `void set_font_provider(const font_provider *)` / `void set_global_font_fallback(const text::font_family &)` / `void invalidate_content()` / `void invalidate_fonts()` | providers and measures |
| `const text::glyph_pool &glyph_pool()` | the dynamic glyph pool |
| `void set_surface(context_id, const math::rect &)` | the frame's surface |
| `result<instance_handle> create_instance(context_id, const ui_document &)` / `result<void> destroy_instance(instance_handle)` / `void destroy_all_instances()` | instance lifetime |
| `result<void> register_instance(context_id, string_view, instance_handle)` / `instance_handle find_registered(context_id, string_view)` / `bool is_alive(instance_handle)` | names and liveness |
| `result<bool> matches(instance_handle, u64)` / `result<void> set_value(instance_handle, u64, member_index, const value_view &, u32 writerTag = 0)` / `result<value_view> get_value(instance_handle, u64, member_index)` | values, checked against the contract hash |
| `result<subscription_handle> subscribe(const subscription_desc &)` / `result<void> unsubscribe(subscription_handle)` / `void clear_subscriptions()` | subscriptions |
| `result<void> show_screen(instance_handle)` / `instance_handle active_screen(context_id)` | the shown screen |
| `bool route_event(const platform::event &)` / `bool captures_pointer()` | step 1 |
| `u32 take_events(vector<event_delivery> &, vector<std::byte> &)` | step 2 |
| `u32 publish(u64 frameIndex)` | step 3 |
| `void update(f32 deltaSeconds)` | step 4 |
| `const draw_data *draw_data_of(context_id)` / `const runtime_counters &counters()` | step 5 and the work counters |
| `optional<image_metrics> image_metrics_provider::find_image(assets::asset_id)` | an image's size, to implement |
| `const text::font_family *font_provider::find_family(assets::asset_id)` | a label's family, to implement |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Store and values](store-and-values.md) for staging, publication and contexts under the runtime
- C++ guide: [Layout and paint](layout-and-paint.md) for what step 4 does with the shown screen
- C++ guide: [Documents and registries](documents-and-registries.md) for documents, contracts and member indices
- C++ guide: [The glyph pool](../../text/guides/glyph-pool.md) for the pool labels draw from
- C++ guide: [Fonts and import](../../text/guides/fonts-and-import.md) for the font assets a provider resolves
- C++ guide: [The frame, layers and time](../../engine/guides/frame-layers-and-time.md) for the engine's frame
- C++ guide: [Jobs and threading](../../core/guides/jobs.md) for the job system glyphs rasterise on
- 🛠 Handbook: [UI module](../../ui.md)
<!-- doc-content:related:end -->
