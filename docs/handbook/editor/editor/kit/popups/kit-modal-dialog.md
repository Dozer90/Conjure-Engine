---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [popups.h](../popups.md)

# kit::modal_dialog
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/popups.h` |
| Source File Path | `engine/src/editor/kit/popups.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API modal_dialog final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">modal_dialog(
    std::string_view key,
    <span class="k">const</span> <a href="kit-dialog-props.html">dialog_props</a> &amp;props);</code></td><td>Begins the dialog of this key when it is open, with its title row.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~modal_dialog();</code></td><td>Ends the dialog when it was begun, after <code>DIALOG_PADDING</code> below the last item.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mAppearing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBodyTop</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNote</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Topmost<wbr>Before</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `appearing` {#function-appearing}

<div class="function-declaration" id="function-appearing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> appearing() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the dialog appears (to give its first field the keyboard focus).</p>

#### `buttons` {#function-buttons}

<div class="function-declaration" id="function-buttons-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../popups.html#symbol-kit-dialog-choice">dialog_choice</a> buttons(
    <span class="k">const</span> <a href="kit-dialog-buttons.html">dialog_buttons</a> &amp;row);</code></pre></div>

<p>The dialog&#x27;s note as the body&#x27;s last line, when it has one, and the button row, <code>DIALOG_PADDING</code> below the body: kit buttons keyed &quot;confirm&quot;, &quot;alternative&quot; and &quot;cancel&quot;. Returns the button pressed, or <code>CONFIRM</code> on Enter (when the default button is enabled and not destructive) and <code>CANCEL</code> on Escape, as long as the dialog has the keyboard and nothing was open above it when the frame began: Enter on another item the keyboard focused (a button of the row or of the body) presses that one instead, Enter or Escape that a field being edited takes ends the edit (Enter commits it and then confirms; Escape only cancels the edit), and the key that opened the dialog or closed a popup above it does nothing more. <code>NONE</code> when nothing happened. The dialog stays open: the caller closes it once it acted on the choice.</p>

#### `close` {#function-close}

<div class="function-declaration" id="function-close-1"><pre><code><span class="k">void</span> close();</code></pre></div>

<p>Closes the dialog (from inside its scope); the focus goes back to the window that had it.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the dialog is open and begun this frame: submit its body and <code><a href="#function-buttons-1">buttons</a>()</code> then.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
