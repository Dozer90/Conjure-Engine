---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# layout.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/layout.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The kit&#x27;s pure layout core: the rectangle every kit signature uses, and a row of slots arranged along one axis with no ImGui, so rows, strips and table columns are measured and placed the same way in tests and in the editor. A slot is <code>FIXED</code> (its size), <code>FILL</code> (a share of what the fixed slots and gaps leave, by weight) or <code>FIT</code> (its measured content, which a <code>FILL</code> never takes from). Gaps go between slots, padding before the first and after the last. <code>ui::arrange_axis</code> (conjure/ui/layout_axis.h) places the slots, as it places the rows of a game&#x27;s UI.</p>

## Structs

| File | Description |
|---|---|
| [`kit::rect`](layout/kit-rect.md) | An axis-aligned rectangle in screen pixels, from its top-left corner <code>min</code> to its bottom-right corner <code>max</code> (max excluded, as ImGui&#x27;s rectangles are). |
| [`kit::row_arrangement`](layout/kit-row-arrangement.md) | The result of arranging a row: one box per slot, in the order they were added. |
| [`kit::slot`](layout/kit-slot.md) | One slot of a row. |
| [`kit::slot_box`](layout/kit-slot-box.md) | Where one slot landed: its start along the axis and its extent. |

## Classes

| File | Description |
|---|---|
| [`kit::row_layout`](layout/kit-row-layout.md) | A row of slots along one axis with a gap between neighbours and padding at both ends. |

## Enumerations

### `kit::slot_kind` {#symbol-kit-slot-kind}

```cpp
enum class slot_kind : u8 {
    FIXED = 0,      // exactly 'size'
    FIT,            // its measured content, 'size'; like FIXED, but named so a reader sees it was measured
    FILL            // a share of the free space by 'weight', at least 'size'
};
```

How a slot takes its size.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::MAX_ROW_SLOTS"></a><code>kit::MAX_ROW_SLOTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">32</span></code> | The most slots one <code><a href="layout/kit-row-layout.html">row_layout</a></code> holds. |

## Functions

### Public

#### `kit::centre_in` {#function-kit-centre-in}

<div class="function-declaration" id="function-kit-centre-in-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> centre_in(<a href="../../../engine/core/types.html#symbol-f32">f32</a> start, <a href="../../../engine/core/types.html#symbol-f32">f32</a> extent, <a href="../../../engine/core/types.html#symbol-f32">f32</a> size) <span class="k">noexcept</span>;</code></pre></div>

<p>The start that centres an extent of <code>size</code> in a span from <code>start</code> over <code>extent</code>, rounded down to a whole pixel (an odd remainder leaves the extra pixel below or to the right, as the mockup&#x27;s flex centring renders).</p>

#### `kit::snap` {#function-kit-snap}

<div class="function-declaration" id="function-kit-snap-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="layout/kit-rect.html">rect</a> snap(<span class="k">const</span> <a href="layout/kit-rect.html">rect</a> &amp;area) <span class="k">noexcept</span>;</code></pre></div>

<p>The rectangle with every edge rounded to the nearest whole pixel: where the kit draws a shape, so a 1 px line never straddles two pixels.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
