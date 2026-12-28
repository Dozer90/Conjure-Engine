[Engine](../../../engine.md) → [Engine](../../engine.md) → [Engine: the application and the frame](index.md)

# The frame, layers and time
<!-- doc-template:guide -->

|---|---|
| Name | The frame, layers and time |
| Module | Engine |
| `#include` | `conjure/engine/debug_overlay_layer.h`, `conjure/engine/engine_phase.h`, `conjure/engine/engine_subsystem.h`, `conjure/engine/engine_time.h`, `conjure/engine/fixed_step_clock.h`, `conjure/engine/frame_memory.h`, `conjure/engine/frame_stats.h`, `conjure/engine/game_layer.h`, `conjure/engine/imgui_layer.h`, `conjure/engine/layer.h`, `conjure/engine/layer_stack.h`, `conjure/engine/ui_event_router.h` |
| Overview | [Engine](../../engine.md) |

<!-- doc-content:purpose:start -->
What happens inside one `step_frame()` and how your code takes part: layers (`conjure/engine/layer.h`,
`conjure/engine/layer_stack.h`, `conjure/engine/game_layer.h`, `conjure/engine/imgui_layer.h`,
`conjure/engine/debug_overlay_layer.h`), the game UI's input seam and surface (`conjure/engine/ui_event_router.h`) and
what the engine's UI subsystem does with them each frame, subsystems (`conjure/engine/engine_subsystem.h`), time
(`conjure/engine/engine_time.h`, `conjure/engine/fixed_step_clock.h`, `conjure/engine/engine_phase.h`) and the per-frame
statistics and scratch memory (`conjure/engine/frame_stats.h`, `conjure/engine/frame_memory.h`).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
Usage and complete examples are described in the reference sections below.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| React to window events, draw ImGui, run code once per frame outside the ECS | derive from `layer`, push it with `application::layers().push_layer()` |
| Add an object with systems of its own to an executable | derive from `engine_subsystem`, `application::add_subsystem()` before `initialise()` |
| Read the frame delta, the fixed delta, the frame index | `application::time()` (an `engine_time`), or `system_context::frame()` inside a system |
| Know whether a phase is a fixed one | `is_fixed_phase(phase)`, `FIXED_PHASES`, `to_string(phase)` |
| Profile the last frames | `application::stats().latest()`, `history()`, `average_frame_milliseconds(n)` |
| Allocate scratch memory that dies at the next frame | `context.frameMemory->allocate_span<T>(count)` |
| Quit when the window closes | nothing: the engine quits with `exit_code::OK` unless a layer keeps the window open |
| Ask the player before the window closes (unsaved work) | override `layer::on_close_request` and return `true` |
| Let a game UI take presses before gameplay sees them | derive from `ui_event_router`, install it with `application::set_ui_event_router(&router)` ([The game UI's input seam](#the-game-uis-input-seam)) |
| Know whether the game UI holds the pointer, keyboard or gamepad this frame | `application::ui_capture()` (`ui_capture_flags`) |
| Tell the game UI where the game's picture is | `application::set_game_ui_surface(make_game_ui_surface(rect, pixels))`; `game_ui_surface::hidden()` for none |
| Draw the game UI onto a picture you render off-screen | set `game_ui_surface::pictureTarget` to that target ([The game UI surface](#the-game-ui-surface)) |
| Know what the engine's UI subsystem runs each frame | `engine.ui_publish`, `engine.ui_update`, `engine.ui_extract` ([The game UI each frame](#the-game-ui-each-frame)) |
| Pause or slow a game's world from the next frame | `application::request_time_scale(scale)`; `restore_configured_time_scale()` to return ([Changing the time scale](#changing-the-time-scale)) |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The frame in order

Every phase is an `ecs::system_phase`; the engine calls `scheduler.run_phase(phase, frame_info)` and the
scheduler flushes command buffers at every stage boundary, so a structural change made in one phase is visible
in the next, never in the same one.

```
(before the frame opens: the queued module load, unload and reload requests)
the pending time scale -> begin_frame (engine_time) -> frame_memory.reset
-> pump events (a close: layers.on_close_request), layers.on_event, ui_event_router.route_event, input.apply,
   input.end_frame -> ui_event_router.settle_capture_flags -> the swapchain resize, when one is due
-> main-thread queue -> subsystems.begin_frame, layers.on_frame_begin
-> FRAME_BEGIN
-> [FIXED_UPDATE, PHYSICS_STEP, FIXED_END] x fixed steps this frame   (skipped while PAUSED, unless step_fixed)
-> UPDATE -> layers.on_update -> LATE_UPDATE -> TRANSFORM -> SYNC
-> layers.on_imgui, layers.on_imgui_end -> EXTRACT -> render_frame (OUT_OF_DATE queues a resize)
-> FRAME_END -> subsystems.end_frame, layers.on_frame_end, layers.apply_pending -> pacer -> stats.commit
```

`step_frame()` applies the module requests before the frame opens, because the module manager refuses them inside
one ([Loading and managing modules](../../modules/guides/loading-and-managing.md#unloading-and-reloading)).

While `simulation_mode::PAUSED` the fixed loop is skipped and UPDATE / LATE_UPDATE run only the systems flagged
`RUNS_WHILE_PAUSED`; TRANSFORM, SYNC and EXTRACT keep running so an editor still renders edits. `STEP_ONCE` runs
one frame and returns to PAUSED.

`application::step_fixed(n)` asks the next frame for `n` fixed steps' worth of time, even while PAUSED, and leaves
the mode PAUSED after that frame. The time scale applies to the request: the frame runs
`floor(n * timeScale + carry)` steps and carries the fraction of a step left over to the next such frame (see
[Time](#time)). At a time scale of 0 it runs no step at all. At a scale of one or less the count is exact. Above
one it stops at the larger of `n` and `MAX_SCALED_FIXED_STEPS` (100000, the editor's `play.step` bound), so a game's
huge time scale cannot turn one Step into billions of fixed steps on the main thread (see
[A capped step](#a-capped-step)). `fixed_steps_pending()` is true until
the frame has taken the request, and `cancel_fixed_steps()` drops a request before that frame consumes it, with the
carried fraction (the editor's `play.stop` does, so a step never runs over the restored editing scene).

## Layers

A `layer` is a named object with virtual hooks: `on_attach` (startup step 19; a failure fails `initialise()`
with `LAYER_ATTACH_FAILED`), `on_detach`, `on_frame_begin`, `on_update` (after UPDATE, also while paused),
`on_imgui` and `on_imgui_end` (editor builds, with the ImGui frame open), `on_frame_end`, `on_event`, which
returns `true` to consume a window or input event before it reaches the input state and the layers below, and
`on_close_request`, which returns `true` to keep the window open (see [Closing the window](#closing-the-window)).

`layer_stack` keeps ordinary layers below overlays: `push_layer` and `push_overlay` (a request made inside a
frame is applied at the frame boundary), `pop(layer)`, `dispatch_event` (top-down until consumed),
`dispatch_close_request` (top-down until a layer keeps the window open), `layers()`, `overlay_count()`,
`pending_count()`. The three built-in layers:

| Layer | What it does |
|---|---|
| `game_layer` | sees the window-close event and calls `request_quit(OK)` without consuming it; `close_requests()` counts them |
| `imgui_layer` | editor builds only: owns the one `ImGuiContext`, begins the frame in `on_frame_begin`, ends it in `on_imgui_end` and hands the draw data to the renderer; `context()`, `is_frame_open()`, `stats()`, clipboard helpers |
| `debug_overlay_layer` | outside Distribution: the frame-time overlay; `text()`, `set_visible()`, `set_log_interval_frames()`, `format_sample(context)` |

```cpp
#include "conjure/engine/layer.h"

class fps_layer final : public conjure::engine::layer {
    public:
        fps_layer() : layer("fps") {}

    public:
        void on_frame_end(conjure::engine::engine_context &context) override {
            if (context.time->frameIndex % 60 == 0) {
                const conjure::engine::frame_sample &last = context.stats->latest();
                CONJURE_LOG_INFO(LOG_GAME, "{:.2f} ms/frame", last.frameMilliseconds);
            }
        }
};

app.layers().push_layer(std::make_unique<fps_layer>());    // before initialise(), or at any frame boundary
```

> [!WARNING]
> Layer hooks run on the main thread between phases. Mutating the world from `on_update` is allowed (no system
> is running), mutating it from a job is not.

### Editor cursor

An editor widget can request a cursor with `ImGui::SetMouseCursor()` during `on_imgui`. After `ImGui::Render()`,
`imgui_layer::on_imgui_end` applies the final request to the window if the
[cursor shape](../../platform/guides/windows-and-events.md#cursor-shapes) changed.
The layer sets the shape in `NORMAL` and `CAPTURED` modes, where the pointer is visible, and leaves the
pointer to the game in `HIDDEN` and `DISABLED`. A request for no cursor hides the pointer only in `NORMAL`; in
`CAPTURED` the arrow shows. The layer honours `ImGuiConfigFlags_NoMouseCursorChange`. Detaching the
layer releases a hide it requested, leaving the game's cursor mode intact.

### Modifier keys and clicks

Every key and mouse button event carries Ctrl, Shift, Alt and Super flags, and `imgui_layer` gives them to ImGui just
before the event. On X11 and Wayland the release of a modifier key that the keyboard layout remaps can still carry the
old flag; the next click brings its own flags, so it does not count as a Ctrl+click. The layer holds a press back until
ImGui has seen the pointer move before it; the press and its release each keep their own flags. A wheel event carries
none, so it can still meet an old flag until the next key or mouse button event.

## Closing the window

When the window is asked to close, the engine asks the layers first, top-down, during the event pump of the frame:

- On a `close_event` (the title-bar button, Alt+F4), before any layer's `on_event` sees that event.
- On `window::should_close()` at the end of the pump when no `close_event` came, which is how a
  `window::request_close()` from code is noticed.

`on_close_request` returns `false` by default, and the application then quits with `exit_code::OK`. A layer that
returns `true` keeps the window open. The engine withdraws the window's close request (`window::cancel_close()`),
requests no quit, and the `close_event` reaches no layer's `on_event` and not the input state. The layers below
the one that kept the window open are not asked. The layer then asks the player and quits later with
`context.app->request_quit()`, or not at all. The editor does this while its scene has unsaved changes.

```cpp
#include "conjure/engine/application.h"
#include "conjure/engine/layer.h"

// Keeps the window open while there is unsaved work, so the game can ask first.
class save_prompt_layer final : public conjure::engine::layer {
    private:
        bool mAsking = false;

    public:
        bool unsavedWork = false;

    public:
        save_prompt_layer() :
            layer("save_prompt") {}

    public:
        [[nodiscard]] bool on_close_request(conjure::engine::engine_context &context) override {
            CONJURE_UNUSED(context);
            if (!unsavedWork) {
                return false;      // nothing to ask: the application quits with exit_code::OK
            }
            mAsking = true;
            return true;           // the window stays open
        }

        // True while the game should show its prompt; the prompt's Quit button calls context.app->request_quit().
        [[nodiscard]] bool is_asking() const noexcept {
            return mAsking;
        }
};
```

> [!WARNING]
> A layer that returns `true` owns the quit. If it never calls `application::request_quit`, the window cannot be
> closed. Return `false` once there is nothing left to ask about.

## Resizing the window

The event pump never resizes the swapchain. It keeps the newest non-zero size that a `framebuffer_resized_event`
brings, and the frame resizes once, right after the pump, so a drag that brings several sizes in one pump costs one
resize. Layers see the event in `on_event` while the swapchain still has the old size; nothing renders in between.
A layer that consumes the event does not stop the resize.

A failed resize logs a warning and is tried once more in the next frame, after that frame's pump; a second failure
of the same size quits with `exit_code::RUNTIME_FAILURE`. A newer size replaces the queued retry and gets one retry
of its own, so each size of a drag may fail once.

The swapchain can also ask to be resized. When it refuses an acquire or a present with `rhi_error::OUT_OF_DATE`, the
renderer sets `render_stats::swapchainOutOfDate`, and the frame queues a resize to the window's current framebuffer
size for the next frame. This matters when the surface changes without changing size (a display-mode or output
change): no resize event comes, and every later acquire would fail. Nothing is queued while the window is
minimised (0 x 0) or while another resize is already queued, and a failure of that resize counts towards the same
two-failure quit. [Swapchain resizes](../../engine.md#swapchain-resizes) has the full rules.

## The game UI's input seam

A game UI gets the player's input before gameplay does through one seam in the event pump. A `ui_event_router`
(`conjure/engine/ui_event_router.h`) installed on the application is offered every event the layers did not
consume, in arrival order, before `input::apply`. It sits below every layer, whatever the push order, so in the
editor ImGui decides first. Without a router, input behaves exactly as if the seam were not there.

```cpp
#include "conjure/engine/application.h"
#include "conjure/engine/ui_event_router.h"

using namespace conjure;

// A HUD that takes the clicks over its button. The application never owns it.
class hud_router final : public engine::ui_event_router {
    public:
        bool overButton = false;

    public:
        [[nodiscard]] bool route_event(const platform::event &event) override {
            return overButton && platform::event_as<platform::mouse_button_event>(event) != nullptr;
        }

        [[nodiscard]] engine::ui_capture_flags settle_capture_flags() override {
            return overButton ? engine::ui_capture_flags::POINTER : engine::ui_capture_flags::NONE;
        }
};

void attach_hud(engine::application &app, hud_router &router) {
    app.set_ui_event_router(&router);                       // main thread; the next pump offers it events
}

// Before 'router' is destroyed.
void detach_hud(engine::application &app, hud_router &router) {
    if (app.current_ui_event_router() == &router) {         // leave a router installed after this one alone
        app.set_ui_event_router(nullptr);
    }
}
```

### Installing and removing a router

- `application::set_ui_event_router(&router)` installs it, on the main thread, before `initialise()` or at any time
  after. There is one router at a time; a second call replaces the first.
- The application does not own the router. Whoever installs it removes it with `set_ui_event_router(nullptr)`
  before destroying it. `current_ui_event_router()` returns the router installed now, so whoever installed a router
  removes only that one and never one that a later installer put in its place.
- Removing the router sets `ui_capture()` to `NONE` at once. `shutdown()` removes the router and clears the flags
  too, so the application never calls a router after it shuts down.
- A router may remove itself from inside its own `route_event`. It sees no later event; the rest of the pump's
  events reach the input state, and that frame's flags stay `NONE`.

### What a router may consume

`route_event` returns `true` to consume an event, but the pump, not the router, decides what may be consumed
(`ui_may_consume(event)`):

| Event | A `true` answer |
|---|---|
| key presses and repeats, text, mouse button presses, scroll, gamepad button presses | consumes it: the input state never sees it |
| key, mouse button and gamepad button releases; `mouse_move`, `gamepad_axis` and `cursor_enter`; gamepad connections; every window event | is ignored: the event still reaches the input state |

So no key or button stays down after the UI took its press, and no cursor position or stick level freezes. The
router is still offered those events, so it can follow the pointer and the releases.

### The capture flags

After the frame's last pumped event, and also on a frame that pumped none, the frame loop calls the router's
`settle_capture_flags()` once. Its answer is this frame's `application::ui_capture()`, which gameplay reads to skip
input meant for the UI:

| Flag | The game UI holds... |
|---|---|
| `POINTER` | the pointer: it is over an interactive element, under a blocking modal or held by a drag the UI started |
| `KEYBOARD` | the keyboard: a document that captures navigation, a text field or a trapped popup has focus |
| `GAMEPAD` | the gamepad, for the same reasons as the keyboard |

A router routes the events it queued itself (protocol or replay input) inside `settle_capture_flags`, so they
follow the pumped events. The flags are `NONE` without a router, before the first frame and after `shutdown()`. The
engine's scripting subsystem copies them into the frame block, where C# reads them as `UI.CapturesPointer`,
`UI.CapturesKeyboard` and `UI.CapturesGamepad`.

> [!WARNING]
> A router that removes or replaces itself inside `settle_capture_flags` leaves that frame's flags `NONE`: what it
> answered no longer describes the input of the router now installed.

### The game UI surface

The application also holds the `game_ui_surface`: where the game's picture is, which a game UI lays out against
and maps pointer events into. `set_game_ui_surface(surface)` sets it on the main thread and
`current_game_ui_surface()` reads it.

| `game_ui_surface_mode` | Who sets it | The surface |
|---|---|---|
| `WINDOW`, the default | nobody: a runtime never sets it, and a headless editor has no Game panel | the game's whole picture: the window's framebuffer, or a headless runtime's off-screen target. Its size and scale come from that picture: the rectangle and size stay unset and the transform is the identity |
| `PICTURE` | the editor's Game panel, every frame it draws while a game runs, playing or paused | the picture's rectangle in window coordinates (`windowRect`), the pixel size of its target (`surfaceSize`) and the map between the two |
| `HIDDEN` | the editor's Game panel, while it is hidden or closed, has no area, or no game runs | empty (`is_empty()`): a game UI keeps the layout of its last non-empty surface, paints nothing and ignores pointer events |

`make_game_ui_surface(windowRect, surfacePixels)` builds a `PICTURE` surface. Pointer events carry window
coordinates; `to_surface(windowPoint)` turns one into surface pixels with the surface's 2 x 3 affine transform
(`xAxis`, `yAxis`, `offset`), which maps `windowRect.min` to (0, 0) and `windowRect.max` to `surfacePixels`. A
picture at (100, 50) drawn 400 x 300 in the window from a 600 x 450 target is at 150 %, so the window point
(300, 200) is the surface pixel (300, 225). A rectangle or a size with no area, or one that is not finite, gives a
`HIDDEN` surface instead. `shutdown()` restores `WINDOW`.

`pictureTarget` names the render target that holds the picture, as `renderer::render_target_id::to_u64()` gives it,
and the game UI draws into that target. A host that renders the game off-screen sets it: the editor's Game panel and
a screenshot of the game do. 0, the default, means the window's swapchain, or a headless runtime's off-screen target.

> [!TIP]
> A default `game_ui_surface` is `WINDOW`, the whole picture, not an empty surface. A host that shows no picture
> sets `game_ui_surface::hidden()`.

### The engine's own router

The engine's `ui` subsystem is a router too: it hands the game's UI runtime the player's input. It installs itself
when the project's `ui.registry` names a registry, at startup or when Play starts the game UI with settings that
name one, and only when no router is installed yet: a router a host installed first stays. Its shutdown removes it
only while it is still the installed one.

- A pointer move is mapped into surface pixels before the runtime sees it: through the surface's transform for a
  `PICTURE` surface, or scaled by the picture's size over the window's for a `WINDOW` surface (they differ when a
  windowed runtime's framebuffer is not the window's size).
- The runtime uses the last published stack and hit list. The top navigation owner can take keys and pad
  buttons. A blocking layer can take a press over empty space. A drag can keep the pointer beyond a control.
  See [Who Receives Input](../../ui/guides/running-game-ui.md#who-receives-input).
- `refresh_surface()` reports the window's actual cursor mode. A disabled cursor provides no physical
  position for a hit. On unlocking, the UI waits for fresh pointer information. A blocking layer can
  still consume a press while the position is unknown.
- With an empty surface the subsystem retains the last missed pointer move until a leave or a new move.
  When the surface returns it can replay that position before another event or during settlement. Focus,
  cursor entry or exit, pad connection and axis events, and keyboard and pad releases still reach the runtime.
  Capture flags are clear.
- With a surface, `settle_capture_flags()` sets `POINTER` for pointer capture and sets `KEYBOARD` and
  `GAMEPAD` together for navigation capture. With navigation captured, the subsystem calls `route_tick`
  using unscaled elapsed time when available. Editor Pause skips the tick. The flags apply to the
  whole game, even when just one player owns a menu.

## The game UI each frame

The engine's `ui` subsystem (C++ guide: [The game UI subsystem](running-the-engine.md#the-game-ui-subsystem))
registers three systems, each also run while the game is paused, so a pause menu works:

| System | Phase | Flags | Order | Work |
|---|---|---|---|---|
| `engine.ui_publish` | SYNC | `MAIN_THREAD`, `RUNS_WHILE_PAUSED` | before `engine.render_sync` and `engine.audio_sync` | reads the surface, applies queued store operations and publishes the values staged this frame |
| `engine.ui_update` | SYNC | `EXCLUSIVE`, `RUNS_WHILE_PAUSED` | after `engine.ui_publish`, before `engine.audio_sync` | applies, binds, lays out and paints the contexts with work |
| `engine.ui_extract` | EXTRACT | `MAIN_THREAD`, `RUNS_WHILE_PAUSED` | registered only with a renderer | hands the game context's paint to the renderer |

The game context lays out against the surface. Before the first surface that is not empty it lays out against the
`WINDOW` surface, so a game's first frame, or Play's, has a layout before there is a picture, while routing, capture
and extraction stay off. A `HIDDEN` surface keeps the last non-empty surface's layout (the `WINDOW` one if there was
none) and paints nothing. Stopping the game UI resets this, so the next start lays out before its first picture
again.

Extraction does two things each frame:

1. It uploads every glyph pool page the frame changed (`renderer_subsystem::upload_ui_glyph_page`).
2. It adds the game context's draw list, with `ui_draw_list::gamePicture` set, onto the game picture: the
   surface's `pictureTarget` when it names one, otherwise the renderer subsystem's `game_picture_target()` (a
   headless runtime's off-screen target, whose size `game_picture_size()` gives), otherwise a windowed runtime's
   swapchain. The editor's own window is never the game's picture, so the editor extracts only for a host's
   `pictureTarget`. `IMAGE` commands get the texture of their asset, and text commands the texture of their glyph
   pool page.

Nothing is extracted while the surface is empty. When the UI stops painting, one empty list clears the picture a
last time, and no list is sent after that. A game picture no camera renders into gets the renderer's
[UI-only view](../../renderer/guides/rendering-a-frame.md#the-game-picture-and-the-ui-only-view), so the UI of a
scene with no camera still reaches the screen.

## Subsystems

`engine_subsystem` is the adapter interface the engine uses for its own modules and offers to
executables: `name()`, `startup(context)` (create the module object, publish its pointer), `post_startup(context)`
(after every startup), `register_systems(scheduler, context)` (before the scheduler is finalised),
`begin_frame`, `end_frame` and `shutdown(context)`, which must be safe after a failed or skipped startup.
Executables add subsystems with `application::add_subsystem()` before `initialise()`. A module cannot add one yet:
called from a module's entry or `onActivated`, the subsystem never starts and the module fails to load (issue
#351). The bindings module's `scripting_bindings_subsystem` is the first user (C++ guide:
[Scripting from C#](../../bindings/guides/index.md)).

## Time

`engine_time` is written once per frame and read everywhere: `time` and `unscaledTime` (seconds since the first
frame), `deltaTime` and `unscaledDeltaTime` (clamped to `maxFrameDeltaSeconds`), `fixedDeltaTime`, `fixedTime`,
`timeScale`, `interpolationAlpha` (where the frame sits between the last two fixed steps, valid from UPDATE on),
`frameIndex`, `fixedStepIndex`, `fixedStepsThisFrame`, `inFixedStep`, `droppedFixedTime` (the spiral-of-death
guard fired, or a `step_fixed` frame stopped at its cap) and `simulatedThisFrame`. That last one says the frame
ran the simulation branch (`RUNNING`, a `STEP_ONCE` frame or a `step_fixed` frame), not that time moved: it is true
at a time scale of 0 too, false while `PAUSED`, and set only after `FRAME_BEGIN`, when that branch starts
(`begin_frame` clears it). The first frame
of an application uses the fixed delta whatever the clock says, so every run starts the same way.
`make_frame_info(time)` builds the `ecs::frame_info` a system sees.

The time scale is applied once, to the frame delta. The scaled delta advances `time` and decides how many fixed
steps the frame runs; each step then adds the unscaled `fixedDeltaTime` to `fixedTime` (`advance_fixed_step`). At a
scale of 0.5 frames run half as many steps on average, and each one is still a whole fixed step. The two clocks
therefore advance together only while fixed steps run, and never exactly:

- In a RUNNING or STEP_ONCE frame the accumulator holds back less than one fixed step, and time the step cap drops
  is never simulated.
- A `step_fixed` frame carries the fraction of a step it could not run to the next `step_fixed` frame, so a run of
  them stays within one step too. Moving between forced and ordinary frames drops the fraction left over, and so
  does a `step_fixed` frame that stops at its cap, which also drops the steps past it.
- A PAUSED frame advances `time` and not `fixedTime`, and the paused time is never made up.

Use `fixedTime` for simulation timing and do not expect it to equal `time`;
[Time and the fixed step](../../engine.md#time-and-the-fixed-step) has the exact rules.

### A capped step

A game may request any finite time scale of 0 or more (`request_time_scale(1.0e9f)`, or
`Time.TimeScale = float.MaxValue` from C#), and a `step_fixed` frame honours it. Above a scale of one the frame
therefore runs at most the larger of `n` and `MAX_SCALED_FIXED_STEPS` (100000) fixed steps. A request already past
the cap keeps its own count, so a capped step never runs fewer steps than the same request at a scale of one. When
the scaled count is cut short, the frame:

- runs the capped count and drops the steps past it, with the fraction it would have carried
  (`interpolationAlpha` is 0, and the next `step_fixed` frame starts from no carry);
- sets `engine_time::droppedFixedTime`, which `frame_stats` counts like a frame the spiral-of-death guard cut;
- logs one `WARN` with the request, the time scale and the steps it ran.

`fixedTime` then falls behind `time` by what was dropped, and the mode stays `PAUSED`. This cap is not the
accumulator's `maxStepsPerFrame`, which a `step_fixed` frame never applies. At a scale of one or less nothing is
capped: the count is exactly `floor(n * timeScale + carry)`, never more than `n`.

### Changing the time scale

A game changes its time scale with a request. `application::request_time_scale(scale)` asks for `scale` from the
next frame on: the frame loop applies it in that frame's first step, before `begin_frame` reads the scale.

- The frame that asked keeps the scale it started with, so `engine_time` changes only between frames.
- The last request before a frame starts wins.
- The configured scale (`engine_config::time.timeScale`) is left alone.
- A negative or non-finite scale fails with core `INVALID_ARGUMENT` and changes nothing; an earlier valid request
  still stands.
- A scale of 0 is a pause: `deltaTime` is 0 and no fixed step runs while `unscaledDeltaTime` moves, and UPDATE
  still runs.

`restore_configured_time_scale()` requests the configured scale again, replacing any pending request. The editor's
Play calls it before the scripts' `OnCreate` and Stop after their `OnDestroy`, so a game's scale never outlives its
play session. C#'s `Time.TimeScale` setter goes through `request_time_scale`.

`set_time_scale(scale)` is the other path, for tools and hosts. It writes `engine_time::timeScale` and the
configured scale at once (the frame's delta follows from the next frame) and stores a negative or non-finite scale
as 0. It also drops a request or a restore that no frame has applied yet, so whichever call is made last wins:

| Calls before the next frame | That frame's scale | The configured scale |
|---|---|---|
| `request_time_scale(0.25f)`, then `set_time_scale(0.5f)` | 0.5 | 0.5 |
| `restore_configured_time_scale()`, then `set_time_scale(0.5f)` | 0.5 | 0.5 |
| `set_time_scale(0.5f)`, then `request_time_scale(0.25f)` | 0.25 | 0.5 |
| `set_time_scale(0.5f)`, then `restore_configured_time_scale()` | 0.5, the scale just set | 0.5 |

```cpp
#include "conjure/engine/application.h"

using namespace conjure;

// A pause menu: the world stops from the next frame on, and resumes at the project's scale.
core::result<void> set_paused(engine::application &app, bool paused) {
    if (paused) {
        return app.request_time_scale(0.0f);
    }
    app.restore_configured_time_scale();
    return core::result<void>::success();
}
```

> [!WARNING]
> `request_time_scale` and `restore_configured_time_scale` belong to the main thread.

`fixed_step_clock` is the accumulator behind the fixed loop: `advance(scaledDelta)` returns how many steps to
run and the new alpha, caps the steps at `maxStepsPerFrame` (dropping the remainder and flagging it),
`set_fixed_delta`, `reset`. `engine_phase.h` adds `to_string(phase)`, `is_fixed_phase(phase)`, `phase_index(phase)`
and the `FIXED_PHASES` span.

> [!NOTE]
> With `time_settings::forcedFrameDeltaSeconds > 0` (the headless default, 1/60) the wall clock is never read,
> so a headless run is repeatable frame for frame; `jobs.workerCount = 0` makes it repeatable across machines too.
> The frame pacer leaves such a run unpaced, its frames back to back, unless `pacing_settings::paceForcedDelta` is
> set: it is then paced to `targetHz`, or else to the forced delta's own rate (the nearest whole one). At that rate
> game time is at most real time, because a frame that comes late is not made up; a `targetHz` above it plays faster
> than real time, one below it slower. The pacing changes when frames run, not what they compute. Only a headless
> editor that serves the AI protocol sets it.

## Frame statistics and scratch memory

`frame_stats` is a ring of 240 `frame_sample`s committed at the end of each frame: `frameMilliseconds`,
`phaseMilliseconds[phase]`, `submitMilliseconds`, `pacerSleepMilliseconds`, `fixedSteps`, `jobsExecuted`,
`frameMemoryHighWater`, `droppedFixedTime`. `latest()`, `sample_at(age)`, `history()`,
`average_frame_milliseconds(count)`, `total_committed()` and `total_frames_with_dropped_time()` (the number of
frames that dropped fixed time, one per frame: the spiral-of-death guard fired, or a `step_fixed` frame stopped at
its cap) read it; the editor's profiler panel
and the C# `Diagnostics.Stats` show the same numbers. `frameMilliseconds` includes the pacer sleep: the debug
overlay prints `cpu` as `frameMilliseconds - pacerSleepMilliseconds` next to the whole `frame` time.

`frame_memory` is per-frame scratch over the core frame allocator: `allocate(bytes, alignment)`,
`allocate_span<T>(count)`, `construct<T>(args...)`; everything is released by `reset()` at the start of the next
frame. Jobs of the scheduler may allocate from it; an overflow falls back to the heap and is counted
(`stats().overflowCount`), never fatal.

> [!CAUTION]
> A pointer into frame memory is valid until the next `reset()`, which the engine performs at step 2 of the next
> frame. Keeping one across frames is a use-after-free.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `class layer { virtual on_attach / on_detach / on_frame_begin / on_update / on_imgui / on_imgui_end / on_frame_end / on_event / on_close_request }` | the layer hooks |
| `bool layer::on_close_request(engine_context &)` | `true` keeps the window open when it is asked to close; the default `false` quits |
| `layer_stack::push_layer(unique_ptr<layer>)` / `push_overlay` / `pop(layer &)` / `dispatch_event` / `dispatch_close_request` | the stack |
| `class engine_subsystem { name, startup, post_startup, register_systems, begin_frame, end_frame, shutdown }` | the adapter interface |
| `struct engine_time` / `make_frame_info(const engine_time &)` | the frame clock |
| `fixed_step_result fixed_step_clock::advance(f32)` | steps and alpha for this frame |
| `bool is_fixed_phase(system_phase)` / `std::string_view to_string(system_phase)` | phase helpers |
| `const frame_sample &frame_stats::latest()` / `span<const frame_sample> history()` | profiling |
| `void *frame_memory::allocate(usize, usize)` / `span<T> allocate_span<T>(usize)` / `T *construct<T>(...)` | scratch memory |
| `class ui_event_router { route_event, settle_capture_flags }` | the game UI's side of the event pump |
| `void application::set_ui_event_router(ui_event_router *)` / `ui_event_router *current_ui_event_router() const` | install (`nullptr` removes) and read the router; not owned; main thread |
| `ui_capture_flags application::ui_capture() const` / `bool ui_may_consume(const platform::event &)` | this frame's settled capture flags; which events a router may consume |
| `void application::set_game_ui_surface(const game_ui_surface &)` / `const game_ui_surface &current_game_ui_surface() const` | where the game's picture is; main thread |
| `game_ui_surface make_game_ui_surface(math::rect windowRect, math::vec2 surfacePixels)` / `game_ui_surface::hidden()` / `to_surface(math::vec2)` / `is_empty()` | build a `PICTURE` or `HIDDEN` surface, map a window point into surface pixels |
| `u64 game_ui_surface::pictureTarget` | the render target that holds the picture, which the game UI draws into; 0 is the swapchain or a headless runtime's off-screen target |
| `result<void> application::request_time_scale(f32)` / `void restore_configured_time_scale()` | the time scale from the next frame on; main thread |
| `void application::set_time_scale(f32)` | the scale and the configured scale at once; drops a request no frame has applied |
| `void application::step_fixed(u32)` / `MAX_SCALED_FIXED_STEPS` | `n` fixed steps' worth of time in the next frame, also while `PAUSED`; above a time scale of one at most the larger of `n` and 100000 steps |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Running the engine](running-the-engine.md), [Queries, views and systems](../../ecs/guides/queries-views-and-systems.md), [Jobs and threading](../../core/guides/jobs.md)
- 🛠 Handbook: [Engine module](../../engine.md), [Data-oriented design](../../../architecture-and-design/data-oriented-design.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
