---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [sprite_sheet.h](../sprite-sheet.md)

# sprite_sheet
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/sprite_sheet.h` |
| Source File Path | `engine/src/renderer/assets/sprite_sheet.cpp` |
| C++ guides | [Renderer assets](../guides/renderer-assets.md) |

## Syntax

```cpp
struct CONJURE_API sprite_sheet
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">cellSize</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">clips</code></td><td><code class="signature">std::vector&lt;<a href="sprite-clip.html">sprite_clip</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">margin</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MAX_CLIPS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">128</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MAX_FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">4096</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">names</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">spacing</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">x</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">y</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `from_json` {#function-from-json}

<div class="function-declaration" id="function-from-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="sprite-sheet.html">sprite_sheet</a>&gt; from_json(
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;source);</code></pre></div>

<p>Checks sheet settings independently of the picture. An omitted names array requests numbered frames.</p>

#### `layout` {#function-layout}

<div class="function-declaration" id="function-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="sprite-grid.html">sprite_grid</a>&gt; layout(
    <a href="../../core/types.html#symbol-u32">u32</a> width,
    <a href="../../core/types.html#symbol-u32">u32</a> height) <span class="k">const</span>;</code></pre></div>

<p>Counts whole cells from the top left. Fails with <code>INVALID_ARGUMENT</code> for a partial grid, no whole cells, more than <code>MAX_FRAMES</code>, or names or clips that no longer fit.</p>

#### `to_json` {#function-to-json}

<div class="function-declaration" id="function-to-json-1"><pre><code><span class="k">void</span> to_json(
    <a href="../../core/json/writer/json-writer.html">core::json::writer</a> &amp;out) <span class="k">const</span>;</code></pre></div>

<p>Writes a complete cut for the texture importer and the cooked texture.</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="sprite-sheet.html">sprite_sheet</a> &amp;) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
