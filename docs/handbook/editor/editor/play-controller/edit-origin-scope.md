---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [play_controller.h](../play-controller.md)

# edit_origin_scope
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/play_controller.h` |
| Source File Path | `engine/src/editor/core/play_controller.cpp` |
| API ↗ | [Headless mode and the command model](../../../../api/editor/headless-and-commands.md), [The editor](../../../../api/editor/index.md) |

## Syntax

```cpp
class CONJURE_API edit_origin_scope
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">edit_origin_scope(
    <a href="play-controller.html">play_controller</a> &amp;play,
    <a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a> origin) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~edit_origin_scope();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mPlay</code></td><td><code class="signature"><a href="play-controller.html">play_controller</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrevious</code></td><td><code class="signature"><a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a></code></td><td><code class="signature">edit_<wbr>origin::<wbr>EDITOR</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
