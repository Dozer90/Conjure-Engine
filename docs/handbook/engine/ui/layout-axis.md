---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# layout_axis.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/layout_axis.h` |
| C++ guides | [UI](guides/index.md), [Layout and paint](guides/layout-and-paint.md) |

<p>One axis of an anchored element&#x27;s placement: layout solves each axis on its own, so the arithmetic is a pure function of the axis&#x27;s rule, the parent&#x27;s content span, the pivot, the context&#x27;s scale and the element&#x27;s measured content. Lengths in a rule are reference units; spans are surface pixels.</p>

## Structs

| File | Description |
|---|---|
| [`axis_rule`](layout-axis/axis-rule.md) | One axis of a placement (11.1). <code>POINT</code>: the pivot sits at <code>anchor</code> (a fraction of the parent) plus <code>position</code>; the size is <code>sizeValue</code> (<code>FIXED</code>) or the measured content (<code>FIT</code>). <code>STRETCH</code>: the element spans <code>anchor</code> to <code>anchorEnd</code> of the parent less the insets (inward positive). Either way the size is clamped to [<code>sizeMin</code>, <code>sizeMax</code>] about the pivot; a <code>STRETCH</code> axis whose ends meet has no size and draws nothing. |
| [`axis_span`](layout-axis/axis-span.md) | A span of one axis in surface pixels: its start and its size. |

## Enumerations

### `axis_mode` {#symbol-axis-mode}

```cpp
enum class axis_mode : u8 {
    POINT,
    STRETCH
};
```

How an axis is anchored (11.1): at a point of the parent, or stretched between two fractions of it.

### `axis_size` {#symbol-axis-size}

```cpp
enum class axis_size : u8 {
    FIT,
    FIXED
};
```

How a <code>POINT</code> axis is sized: by its measured content (<code>FIT</code>) or by a value (<code>FIXED</code>).

## Functions

### Public

#### `arrange_axis` {#function-arrange-axis}

<div class="function-declaration" id="function-arrange-axis-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout-axis/axis-span.html">axis_span</a> arrange_axis(
    <span class="k">const</span> <a href="layout-axis/axis-rule.html">axis_rule</a> &amp;rule,
    <a href="layout-axis/axis-span.html">axis_span</a> parent,
    <a href="../core/types.html#symbol-f32">f32</a> pivot,
    <a href="../core/types.html#symbol-f32">f32</a> scale,
    <a href="../core/types.html#symbol-f32">f32</a> contentSize) <span class="k">noexcept</span>;</code></pre></div>

<p>Places one axis of an element in its parent&#x27;s content span. <code>pivot</code> is the fraction of the element the anchor point places and the origin of a size clamp; <code>scale</code> is surface pixels per reference unit (11.3); <code>contentSize</code> is the element&#x27;s measured content in pixels, read only by a <code>FIT</code> <code>POINT</code> axis. A size is never negative; insets wider than the parent give 0 before the clamp.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
