---
kind: struct
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [script_runtime.h](../script-runtime.md)

# script_runtime::fixed_input_edges
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/script_runtime.h` |
| Source File Path | `engine/src/scripting/script_runtime.cpp` |
| C++ guides | [Scripting](../guides/index.md), [Scripts, components and the runtime](../guides/scripts-and-components.md) |

## Syntax

```cpp
struct CONJURE_API fixed_input_edges
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">KEY_WORDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">std::<wbr>extent_<wbr>v&lt;<wbr><span class="k">decltype</span>(conjure_<wbr>input_<wbr>block::<wbr>keys_<wbr>pressed)&gt;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keysPressed</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>u64,<wbr> KEY_<wbr>WORDS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">keysReleased</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>u64,<wbr> KEY_<wbr>WORDS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">mousePressed</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">mouse<wbr>Released</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">padPressed</code></td><td><code class="signature">std::array&lt;u32, PADS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">padReleased</code></td><td><code class="signature">std::array&lt;u32, PADS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PADS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">std::<wbr>extent_<wbr>v&lt;<wbr><span class="k">decltype</span>(conjure_<wbr>input_<wbr>block::<wbr>gamepads)&gt;</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `swap_with` {#function-swap-with}

<div class="function-declaration" id="function-swap-with-1"><pre><code><span class="k">void</span> swap_with(
    <a href="../native-api/conjure-input-block.html">conjure_input_block</a> &amp;input) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
