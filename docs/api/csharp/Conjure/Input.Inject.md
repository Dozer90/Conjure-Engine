---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md) → [Input](Input.md)

# Input.Inject
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Declared in | [`Input`](Input.md) |

<p>Synthetic input (tests, replays, accessibility tools): each call feeds the platform input accumulator like a window event, so it is visible from the next frame on.</p>

## Syntax

```csharp
public static class Inject
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `GamepadAxis` {#function-gamepadaxis}

<div class="function-declaration" id="function-gamepadaxis-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> GamepadAxis(
    <span class="k">int</span> index,
    <a href="GamepadAxis.html">GamepadAxis</a> axis,
    <span class="k">float</span> value)</code></pre></div>

#### `GamepadButton` {#function-gamepadbutton}

<div class="function-declaration" id="function-gamepadbutton-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> GamepadButton(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button,
    <a href="ButtonAction.html">ButtonAction</a> action)</code></pre></div>

#### `Key` {#function-key}

<div class="function-declaration" id="function-key-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Key(
    <a href="Key.html">Key</a> key,
    <a href="ButtonAction.html">ButtonAction</a> action)</code></pre></div>

#### `MouseButton` {#function-mousebutton}

<div class="function-declaration" id="function-mousebutton-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> MouseButton(
    <a href="MouseButton.html">MouseButton</a> button,
    <a href="ButtonAction.html">ButtonAction</a> action)</code></pre></div>

#### `MouseMove` {#function-mousemove}

<div class="function-declaration" id="function-mousemove-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> MouseMove(
    <span class="k">float</span> x,
    <span class="k">float</span> y)</code></pre></div>

<p>Moves the mouse to a point in the coordinates of MousePosition, which reads the same point in the next frame: logical units from the top left corner of the game screen.</p>
