---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [editor_context.h](../editor-context.md)

# export_frame_budget
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_context.h` |
| Source File Path | `engine/src/editor/core/editor_context.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class export_frame_budget final
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">ACTIVE_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.006</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">IDLE_SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.025</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MAX_RECORDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">4096</span></code></td><td>Guard against a stopped clock. On a running clock the time allowance normally wins.</td></tr>
<tr><td>private</td><td><code class="signature">mCompleted</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDeadline</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEvents</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastInput</code></td><td><code class="signature">std::optional&lt;<a href="../../../engine/core/types.html#symbol-f64">f64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">QUIET_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.5</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin` {#function-begin}

<div class="function-declaration" id="function-begin-1"><pre><code><span class="k">void</span> begin(
    <span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> &amp;time,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> events,
    <span class="k">bool</span> dragging,
    <span class="k">bool</span> inFront);</code></pre></div>

#### `more` {#function-more}

<div class="function-declaration" id="function-more-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> more(
    <span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> &amp;time);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
