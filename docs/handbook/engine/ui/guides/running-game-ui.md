[Engine](../../../engine.md) → [UI](../../ui.md) → [UI](index.md)

# Running the game UI
<!-- doc-template:guide -->

|---|---|
| Name | Running the game UI |
| Module | UI |
| `#include` | `conjure/ui/providers.h`, `conjure/ui/ui_runtime.h` |
| Overview | [UI](../../ui.md) |

<!-- doc-content:purpose:start -->
`ui_runtime` (`conjure/ui/ui_runtime.h`) runs the game's contexts, screen and menu instances, subscriptions,
and draw data. This guide follows a request from input through publication to paint. It covers the rules
for sharing a screen, finding the next control, and returning a captured mouse to gameplay.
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
| Feed it input | `set_cursor_mode`, `route_event` in surface pixels, `captures_pointer`, `captures_navigation`, and `route_tick` |
| Manage a menu | `push_modal`, `top_modal`, `pop_modal`, and `hide` |
| Give it image sizes and fonts | `set_image_metrics_provider()`, `set_font_provider()` |
| End every font's fallback chain with one more font | `set_global_font_fallback(family)` |
| Hide the UI without losing its layout | `set_surface(GAME_CONTEXT, {})` |
| Get the frame's paint | `draw_data_of(GAME_CONTEXT)` after `update()`; `glyph_pool().dirty_pages()` to upload |
| Count changes, layouts, and paints | `counters()` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Type | Fields |
|---|---|
| `runtime_desc` | `game` (the GAME context's `context_desc`), `images`, `fonts` (may be set later), `pool` (`text::glyph_pool_desc`), `jobs` (the workers glyphs rasterise on; `nullptr` for this thread) |
| `subscription_desc` | `instance`, `event` (a member index), `contractHash`, `managedSlot`, `managedGeneration`, and `ownerScript` |
| `event_delivery` | `instance`, `managedSlot`, `managedGeneration`, `payloadOffset`, `payloadSize`, `event`, `context`, `method`, `player`, `released` |
| `runtime_counters` | `instancesPublished`, `changesPublished`, `bindingsEvaluated`, `occurrencesQueued`, `layoutsRun`, `paintsRun`, `managerOperations` |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The runtime

`ui_runtime(desc)` creates the GAME context on the calling thread. The game description needs kind `GAME`,
a player from 0 to 3 or `PLAYER_ANY`, and finite positive reference dimensions. An invalid description trips
the assertion and falls back to the default. Additional contexts can serve other players or a `PREVIEW`.
`PANEL` is unsupported. `MAX_CONTEXTS` is 256. The engine and bindings keep a pointer to the runtime.

`create_instance(context, document)` makes a hidden instance. Use `game_context()` for the main context and
`find_context(id)` for the others. A missing context gives `CONTEXT_NOT_FOUND`.

`destroy_instance(instance)` destroys an instance at once, drops its queued operations and occurrences, and releases
its subscriptions. The next `take_events()` appends one released delivery for each, so C# frees their slots.
`destroy_all_instances()` ends the instances, subscriptions, and occurrences of every context but the previews. It
emits no releases because the managed side is torn down with it. `register_instance(context, name, instance)` and
`find_registered(context, name)` work as the context's do
([Store and values](store-and-values.md#handles-and-registrations)).

`set_value(instance, contractHash, member, value, writerTag)` validates the contract before it uses the
index. Like `matches(instance, hash)`, it accepts the instance's own hash or a recorded ancestor hash.
A mismatch gives `CONTRACT_MISMATCH` without a write. `contract::own_index` translates a base index.
The store stages a `BACKEND` write with method `SCRIPT`, the instance as the cause, and the writer tag.
`get_value` applies the same contract check and reads a staged value while one waits.

> [!IMPORTANT]
> Pass the hash the member index was generated with. Reading the current hash back from a reloaded
> document would defeat this check. Presentation takes an instance handle and uses no member index.

## Presenting Menus

Each context has one base slot, room for 16 modals, and a queue of up to 4,096 manager operations per frame.
`active_screen` reads the live base. `top_modal` reads the live top menu. Either can be empty. `manager.cpp`
also maintains a projected stack. Each accepted request updates that projection immediately. Step 3 publishes
it. This makes a sequence of conditional pops in one script callback well defined.

| Request | Effect At Publication |
|---|---|
| `show_screen` | Replace the base, keeping the modal stack and the old instance's values. |
| `push_modal` | Put a modal on top. A duplicate gives `ALREADY_PRESENTED`, a full stack `LIMIT_REACHED`. |
| `pop_modal()` | Close the projected top modal of the GAME context. Return false if empty. |
| `pop_modal(expected)` | Use the expected instance's context. A mismatch warns `NOT_TOP` and returns false. |
| `hide` | Clear the base slot or remove the named menu and all menus above it. |

Show and push reject the opposite presentation kind with `WRONG_PRESENTATION`. A full request queue gives
`QUEUE_FULL`. Forgetting a destroyed target removes its pending requests and rebuilds the projection.
A changed top cancels presses and navigation holds. Instances absent from the old stack start with fresh focus.
Uncovering a menu already in the stack keeps an eligible old stop. The stack changes no simulation clock.

A `pop` route action checks the live top first. A second pop in the same route can close the next level.
A separate click before publication still addresses the old live top. Back first cancels a slider drag, then
on another press prefers `back.emit` to `closeOnBack`. A Back that emits or closes sets `backPending` until
publication.
The held Escape or B latch also needs release before another press can dismiss a menu. On refreshing focus, a
modal without a Back handler or auto-close warns once per presentation if no route node is among the live stops.
That check cannot establish whether a script will actually close the menu.

## Who Receives Input

The game router uses the last published stack and hit list. A live, non-empty `GAME` context with a capturing
top can own navigation. Search contexts in reverse order for the particular player first, then repeat for
`PLAYER_ANY`. The keyboard belongs to player zero and a pad to its index, 0 through 3. Each has a separate
focus position, with the keyboard and pad zero sharing one. A passive HUD can still handle Start with a
`MENU` action when no navigation owner takes precedence. A preview does not take game input.

The mouse uses a single reverse pass over contexts of player zero **and** shared contexts. The first context
to take a press cancels lower presses. A press on a control can move player zero's focus in the owning menu.
It leaves the other players' focus alone. Within a stack the highest `blocksInput` layer cuts off lower targets.
It also takes presses and scrolling over empty space within the surface. See
[The Hit List](layout-and-paint.md#the-hit-list) for releases, drags, and lock changes.

`captures_navigation()` reports any such navigation owner. The engine sets both keyboard and gamepad flags
together. These flags are global hints for gameplay. The pump still delivers releases, moves, and axis levels,
as well as presses the menu leaves unhandled. For example, suppress steering in gameplay while a menu uses the
stick. A key press or a pad action can restore navigation focus. A mouse press or a displacement greater than
four surface pixels from the tracked point switches player zero to pointer input. The first move can establish
that point without hiding focus.

## Finding The Next Control

After layout, `focus_map::refresh` uses each eligible control's own clipped rectangle from the hit list.
Labels targeting an enclosing button add no stops. Hidden, disabled, clipped-away, and display-only controls
drop out. For a new presentation use `defaultFocus`, otherwise the root scope's default, falling back to the
first eligible stop. If a stop disappears, try its enclosing scopes from the inside out before returning to
the root rule. An invalidated confirm cannot trigger a replacement control.

- Arrows, W, A, S, D, the D-pad, and the left stick move directionally. On a slider Left and Right edit.
  Enter, Space, and pad A confirm on release over the same focused control. Confirm advances a slider.
- Tab, E, and the right bumper advance in node order. Shift + Tab, Q, and the left bumper go back.
  Tab ignores authored directions and directional wrap. It cycles inside a trap or at the root. It can leave
  a wrapping group with no trap.
- A directional link follows node ids through disabled or hidden stops. An explicit null or a return to
  the current stop ends movement. A broken chain or a cycle among unavailable targets falls back to geometry.
  A valid explicit target bypasses automatic scope entry, but cannot leave a trap.
- For automatic movement search ancestor groups from inside out. A group with `wrap` gets a second directional
  pass before the search goes out. A trap ends the outward search. On entering a focus scope, use its last
  eligible stop for `LAST`, then the configured default or first eligible stop.

### Ranking By Edges

For Right, let `g = B.left - A.right`, `r = A.left - B.right`, and
`c = max(B.top - A.bottom, A.top - B.bottom)` for current rectangle A and candidate B. Reflect the direction
or swap axes for the other moves. All distances are in surface pixels.

1. In the forward pass accept `g >= -1`. For deeper overlap also accept a candidate when `c < 0` and `g > r`.
   Touching at a corner does not give positive overlap across the movement axis.
2. Minimise `max(g, 0) + 2 * max(c, 0)`. On a wrap pass require `r >= -1` and minimise
   `g + 2 * max(c, 0)` instead. The signed gap lets the far edge win.
3. Break equal scores by preferring positive cross-axis overlap, then smaller cross-axis centre separation,
   then the earlier stop. `tests/ui/test_ui_runtime.cpp` exercises all four directions and overlapping cards.

### Repeating A Direction

Keyboard repeat follows key events for held keys. The last held D-pad direction takes precedence over the
stick. Releasing it can restart the delay for a previous direction. Settle the stick axes together. Engage at
radius 0.50, reset at or below 0.35, and favour horizontal on an initial tie. To change axes the other
magnitude must reach 1.2 times the current one. After cancellation a deflected stick must centre first.

`route_tick` handles pad repeats, with a 0.40 s initial delay, a 0.08 s interval, and at most one repeat per
player per tick. The engine supplies unscaled time while the simulation runs. Setting the game's time scale
to zero leaves this working. The editor's paused simulation skips that tick.

## Subscriptions And Events

`subscribe(desc)` takes the index of a declared event or a property's index for its Changed event.
`desc.contractHash` identifies the contract for that index. Zero means the instance's own. On a live
instance an unrelated hash gives `CONTRACT_MISMATCH`. An index past the contract or an exposed element
slot gives `UNKNOWN_MEMBER`. Other errors include `WRONG_THREAD` and `INSTANCE_NOT_ALIVE`.

Native code keeps a managed slot and generation. The delegate stays in the managed dispatcher.
`unsubscribe()` succeeds even when the subscription has already gone. At assembly reload,
`clear_subscriptions()` drops subscriptions and outstanding release records. Queued occurrences stay
available to the new subscriptions at the next dispatch.

A route can emit a declared event. A published property change with listeners queues a Changed occurrence.
All contexts share one queue per runtime. Past `MAX_QUEUED_OCCURRENCES` (1,024), it drops the oldest
occurrences first. Publication logs the number dropped. This can happen while dispatch is paused.
`take_events(records, payload)` clears both buffers, appends releases, and distributes occurrences to current
subscribers in subscription order. Declared events carry no data. A float change carries two floats, previous
then current, once for all matching deliveries. Each delivery names the slice by byte offset and size.
[Slider Writes](store-and-values.md#slider-writes) explains which change a handler receives.

## The frame steps

This is the order for a game with scripting and rendering active. Editor Pause leaves publication,
update, and extraction enabled but can delay script dispatch. A headless game without a renderer skips
extraction.

| Step | Call | Engine system | Does |
|---|---|---|---|
| 1 | `route_event`, `route_tick` | application router | Route input and settle capture and repeat using the last published UI. |
| 2 | `take_events(records, payload)` | `scripting.ui_dispatch` | hands the deliveries to Game code, whose handlers read and stage values |
| 3 | `publish(frameIndex)` | `engine.ui_publish` | Apply projected stacks, publish local slider edits and staged values, and mark affected bindings. |
| 4 | `update(deltaSeconds)` | `engine.ui_update` | Apply writes and bindings, lay out visible layers, refresh hits and focus, and paint. |
| 5 | `draw_data_of(context)` | `engine.ui_extract` | the engine uploads the pool's dirty pages and copies the draw data into the renderer's UI draw lists |

A slider edit can stage a write. A route can set selection, queue a menu operation, or raise an occurrence.
A step 1 click can reach a handler at step 2 of the same frame. A write there can reach paint in that frame.
A change raised in step 3 or 4 waits for the next step 2.

> [!WARNING]
> Route, take, publish, update, and extract in that order. A value staged after `publish()` waits a frame, and
> `draw_data_of()` before `update()` still sees the previous paint. A true result from `route_event()`
> marks handled input. Releases and level events pass through.

## The push rule

The runtime records work in `counters()`. Compare snapshots across an idle frame or a single write,
as in `tests/ui/test_ui_runtime.cpp`.

- On an idle frame, publication, binding evaluation, layout, and paint can all stay at their previous counts.
- Publication marks bindings through the reverse index. A change to the source or to a `ratio` maximum
  makes the binding dirty. Step 4 evaluates dirty bindings. A text change can require layout. A colour
  change only needs paint.
- Writes to the same property before publication share one staging slot. A final value equal to the
  published one produces no property change. An edit route can still have run.

Input state, stack changes, and surface changes can trigger paint too. Watch for two more causes.

- A frame that drew stand-in glyphs (past the pool's rasterise budget, or turned away by a full pool), or got no answer
  for a glyph, paints again until every glyph is resident. So does a frame after the pool evicted a page.
- `invalidate_content()` and `invalidate_fonts()` drop every measure, so the next step 4 lays out and paints once. The
  engine calls the first when an image changes size, and the second when a font family finished loading, reloaded or
  went, or the default font changed. `invalidate_fonts()` also has the glyphs of every label
  [rasterised ahead](layout-and-paint.md#text-rasterised-ahead) again.

## The empty surface

A call to `set_surface(context, {})` cancels the armed press and navigation holds. The next update clears
draw data and preserves the last layout. The context cannot own pointer input or navigation while empty.
The runtime still tracks releases and device state. When the picture returns the context paints again.
The engine also remembers a mouse move missed while hidden. See
[The Engine's Own Router](../../engine/guides/frame-layers-and-time.md#the-engines-own-router).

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
the project file. Without a provider every label draws as tofu. The engine's UI subsystem implements both providers,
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
`ui_project_settings::engineFontFallback` is set, which the project file holds as `ui.engine_font_fallback`.

`glyph_pool()` is the dynamic glyph pool every context draws DYNAMIC text from; after step 4 the renderer uploads its
`dirty_pages()`, and a draw command's `glyph_page_ref` names one of its pages, or a page of a RASTER or SDF font, whose
pages the UI subsystem uploads when the font loads. The pool's settings come from
`runtime_desc::pool`. See [The glyph pool](../../text/guides/glyph-pool.md) for its pages and budgets, and
[Fonts and import](../../text/guides/fonts-and-import.md) for the font assets families come from.

## The capability table

`engine/src/ui/capability_table.h` admits seven actions (`emit`, `show`, `push`, `hide`, `pop`, `back`, and
`set_state`), three converters (`fmt`, `ratio`, and `select`), three element events (`clicked`, `value_changed`,
and `user_value_edited`), and two services (`document_assets` and `glyph_lookup`). Game code decides what a
declared event means for gameplay.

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
| `show_screen` / `active_screen` | Set or inspect the base of the context. |
| `push_modal` / `pop_modal` / `hide` / `top_modal` | Request stack changes or inspect the live top. |
| `set_cursor_mode` / `route_event` / `route_tick` | Feed cursor mode, input, and elapsed time to step 1. |
| `captures_pointer` / `captures_navigation` | Read aggregate capture flags. |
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
