---
kind: class
---

[Engine](../../../engine.md) → [Core](../../core.md) → [com_scope.h](../com-scope.md)

# com_scope
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::core` |
| Include File Path | `engine/include/conjure/core/com_scope.h` |
| Source File Path | N/A |
| C++ guides | [Processes, libraries and images](../guides/system.md) |

## Syntax

```cpp
class CONJURE_API com_scope
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">com_scope() <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~com_scope();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mEntered</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `entered` {#function-entered}

<div class="function-declaration" id="function-entered-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> entered() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the scope set COM up or nested in the same mode, and so has something to take back. False when the thread already had the other mode, when COM could not be set up, and outside Windows.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
