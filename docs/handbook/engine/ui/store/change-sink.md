---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [store.h](../store.md)

# change_sink
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/store.h` |
| Source File Path | `engine/src/ui/store.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API change_sink
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">change_sink();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~change_sink();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `on_conflict` {#function-on-conflict}

<div class="function-declaration" id="function-on-conflict-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> on_conflict(
    <span class="k">const</span> <a href="write-conflict.html">write_conflict</a> &amp;conflict);</code></pre></div>

<p>One settled conflict; does nothing unless overridden. Called inside <code>publish()</code>: must not stage, create, destroy, register or publish on the context being published.</p>

#### `on_published` {#function-on-published}

<div class="function-declaration" id="function-on-published-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> on_published(
    <span class="k">const</span> <a href="published-change.html">published_change</a> &amp;change) = <span class="mi">0</span>;</code></pre></div>

<p>One published change. Called inside <code>publish()</code>: must not stage, create, destroy, register or publish on the context being published.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
