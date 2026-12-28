---
kind: class
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [editor_ui_host.h](../editor-ui-host.md)

# editor_ui_host
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_ui_host.h` |
| Source File Path | `engine/src/editor/core/editor_ui_host.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API editor_ui_host
```

## Derived Classes


<details><summary>Classes that use this as a base</summary>

<ul>

<li><a href="../ui/editor-layer/ui-editor-layer.html">ui::editor_layer</a></li>

</ul>

</details>

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">editor_ui_host();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~editor_ui_host();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `number_captured` {#function-number-captured}

<div class="function-declaration" id="function-number-captured-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <span class="k">bool</span> number_captured() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True during a number drag whose hidden pointer the game must leave to the editor.</p>

#### `request_layout_reset` {#function-request-layout-reset}

<div class="function-declaration" id="function-request-layout-reset-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> request_layout_reset() = <span class="mi">0</span>;</code></pre></div>

<p>Schedules the default workspace layout to be rebuilt before the next dockspace is drawn; the saved layout of the project is replaced by it.</p>

#### `request_theme_refresh` {#function-request-theme-refresh}

<div class="function-declaration" id="function-request-theme-refresh-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> request_theme_refresh() = <span class="mi">0</span>;</code></pre></div>

<p>Tells the UI that the active theme or its contents changed; the UI reads the active theme from the <code><a href="../editor-context/editor-context.html">editor_context</a></code> and applies it at its next safe point.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
