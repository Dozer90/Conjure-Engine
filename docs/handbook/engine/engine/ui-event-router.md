---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# ui_event_router.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/ui_event_router.h` |
| C++ guides | [The frame, layers and time](guides/frame-layers-and-time.md), [Engine: the application and the frame](guides/index.md) |

<p>The game UI&#x27;s side of frame step 3, on the main thread: <code>route_event</code> inside the pump, <code>settle_capture_flags</code> right after it. The engine never owns the router: its installer removes it (<code>application::set_ui_event_router(nullptr)</code>) before it is destroyed; <code>application::shutdown()</code> also removes it.</p>

## Structs

| File | Description |
|---|---|
| [`game_ui_surface`](ui-event-router/game-ui-surface.md) | The game&#x27;s picture in the window and the map from window coordinates (those pointer events carry, <code>platform::mouse_move_event::position</code>) to surface pixels: surface = <code>xAxis</code> * x + <code>yAxis</code> * y + offset, a 2 x 3 affine transform. Only a <code>PICTURE</code> surface sets the rectangle, the size and the transform; a <code>WINDOW</code> surface takes its size and scale from the game&#x27;s whole picture (the window, or a headless runtime&#x27;s off-screen target). <code>pictureTarget</code> names the render target that holds the picture, which the game UI draws into: a host that renders the picture off-screen (the editor&#x27;s Game panel, a screenshot of the game) sets its target; 0, the default, is the window&#x27;s swapchain, or a headless runtime&#x27;s off-screen target. |

## Classes

| File | Description |
|---|---|
| [`ui_event_router`](ui-event-router/ui-event-router.md) | The game UI&#x27;s side of frame step 3, on the main thread: <code>route_event</code> inside the pump, <code>settle_capture_flags</code> right after it. The engine never owns the router: its installer removes it (<code>application::set_ui_event_router(nullptr)</code>) before it is destroyed; <code>application::shutdown()</code> also removes it. |

## Enumerations

### `game_ui_surface_mode` {#symbol-game-ui-surface-mode}

```cpp
enum class game_ui_surface_mode : u8 {
    WINDOW,     // no host maps the picture: the surface is the game's whole picture (the window's framebuffer;
                // a headless runtime's off-screen target)
    PICTURE,    // a host shows the picture at windowRect: pointer events map through the transform
    HIDDEN      // a host shows no picture: the surface is empty; the UI keeps its last non-empty surface's
                // layout (the WINDOW surface's when it has had none), paints nothing and ignores pointers
};
```

Where the game&#x27;s picture is, which decides the <code>GAME</code> surface the game UI lays out against and maps pointer events into.

### `ui_capture_flags` {#symbol-ui-capture-flags}

```cpp
enum class ui_capture_flags : u8 {
    NONE = 0,
    POINTER = 1 << 0,
    KEYBOARD = 1 << 1,
    GAMEPAD = 1 << 2
};
```

What the game UI holds this frame, settled after the last pumped event. <code>POINTER</code>: the pointer is over an interactive element, under a blocking modal or held by a drag; <code>KEYBOARD</code> and <code>GAMEPAD</code>: a document that captures navigation, a text field or a trapped popup holds focus.

## Macros

### `CONJURE_ENUM_FLAGS` {#symbol-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(ui_capture_flags)
```

## Functions

### Public

#### `make_game_ui_surface` {#function-make-game-ui-surface}

<div class="function-declaration" id="function-make-game-ui-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="ui-event-router/game-ui-surface.html">game_ui_surface</a> make_game_ui_surface(
    <a href="../core/math/rect/rect.html">math::rect</a> windowRect,
    <a href="../core/math/glm-types.html#symbol-vec2">math::vec2</a> surfacePixels) <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>PICTURE</code> surface for a picture drawn at <code>windowRect</code> (window coordinates) whose target is <code>surfacePixels</code> in size: <code>windowRect.min</code> maps to (0, 0) and <code>windowRect.max</code> to <code>surfacePixels</code>. A <code>HIDDEN</code> surface when either has no area or is not finite.</p>

#### `ui_may_consume` {#function-ui-may-consume}

<div class="function-declaration" id="function-ui-may-consume-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <span class="k">bool</span> ui_may_consume(
    <span class="k">const</span> <a href="../platform/event.html#symbol-event">platform::event</a> &amp;event) <span class="k">noexcept</span>;</code></pre></div>

<p>True for the events the game UI may consume: key presses and repeats, text, mouse button presses, scroll and gamepad button presses. Releases, level events (<code>mouse_move</code>, <code><a href="../platform/gamepad.html#symbol-gamepad-axis">gamepad_axis</a></code>, <code>cursor_enter</code>), gamepad connections and window events always reach the input state: the pump ignores a router that claims one.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
