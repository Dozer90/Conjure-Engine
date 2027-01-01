---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [example_packs.h](../example-packs.md)

# example_packs
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/example_packs.h` |
| Source File Path | `engine/src/editor/core/example_packs.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
class CONJURE_API example_packs
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">example_packs() = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~example_packs() = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `cancel` {#function-cancel}

<div class="function-declaration" id="function-cancel-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> cancel(
    std::string_view id) = <span class="mi">0</span>;</code></pre></div>

<p>Request cancellation of unfinished work. An already installed example is kept.</p>

#### `download` {#function-download}

<div class="function-declaration" id="function-download-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; download(
    std::string_view id) = <span class="mi">0</span>;</code></pre></div>

<p>Start one user-requested transfer. Later failures appear in the entry&#x27;s error.</p>

#### `entries` {#function-entries}

<div class="function-declaration" id="function-entries-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> std::span&lt;<span class="k">const</span> <a href="example-pack.html">example_pack</a>&gt; entries() <span class="k">const</span> <span class="k">noexcept</span> = <span class="mi">0</span>;</code></pre></div>

<p>Local snapshot, valid until the next operation on the service.</p>

#### `refresh` {#function-refresh}

<div class="function-declaration" id="function-refresh-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> refresh() = <span class="mi">0</span>;</code></pre></div>

<p>Recheck local installations now, for example on regaining focus. No download.</p>

#### `revision` {#function-revision}

<div class="function-declaration" id="function-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../../engine/core/types.html#symbol-u64">u64</a> revision() <span class="k">const</span> <span class="k">noexcept</span> = <span class="mi">0</span>;</code></pre></div>

<p>Changes when the installed selection changes. Refresh the form&#x27;s catalogue then.</p>

#### `tick` {#function-tick}

<div class="function-declaration" id="function-tick-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> tick() = <span class="mi">0</span>;</code></pre></div>

<p>Called by <code><a href="../editor-context/editor-context.html">editor_context</a></code> once per tick, including while the start screen is hidden.</p>

#### `uninstall` {#function-uninstall}

<div class="function-declaration" id="function-uninstall-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; uninstall(
    std::string_view id) = <span class="mi">0</span>;</code></pre></div>

<p>Remove just this installed example. Projects created with it keep their copies.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
