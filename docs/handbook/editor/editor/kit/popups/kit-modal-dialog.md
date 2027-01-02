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
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> modal_dialog(
    std::string_view key);</code></td><td>Opens a prompt without a title bar, ready for <code>title()</code>.</td></tr>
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
<tr><td>private</td><td><code class="signature">mForm</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNote</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrompt</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPromptKey</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTitle</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Topmost<wbr>Before</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWarning</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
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

<p>The dialog&#x27;s note as the body&#x27;s last line, when it has one, and the button row, <code>DIALOG_PADDING</code> below the body: kit buttons keyed &quot;confirm&quot;, &quot;extra&quot;, &quot;alternative&quot;, and &quot;cancel&quot;. Returns the button pressed, or <code>CONFIRM</code> on Enter (when the default button is enabled and not destructive; <code>ALTERNATIVE</code> when that is the safe primary action beside a destructive one) and <code>CANCEL</code> on Escape, as long as the dialog has the keyboard and nothing was open above it when the frame began: Enter on another item the keyboard focused (a button of the row or of the body) presses that one instead, Enter or Escape that a field being edited takes ends the edit (Enter commits it and then confirms; Escape only cancels the edit), and the key that opened the dialog or closed a popup above it does nothing more. <code>NONE</code> when nothing happened. A row with a way out (its cancel button, or the only button it has) also puts a button with a cross at the right end of the title. It reports <code>CANCEL</code>, as Escape does. A dialog that needs one of several answers has none. The dialog stays open: the caller closes it once it acted on the choice.</p>

#### `close` {#function-close}

<div class="function-declaration" id="function-close-1"><pre><code><span class="k">void</span> close();</code></pre></div>

<p>Closes the dialog (from inside its scope); the focus goes back to the window that had it.</p>

#### `form_row` {#function-form-row}

<div class="function-declaration" id="function-form-row-1"><pre><code><span class="k">void</span> form_row(
    std::string_view label);</code></pre></div>

<p>A labelled row. The next field takes the rest of the line.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the dialog is open and begun this frame: submit its body and <code><a href="#function-buttons-1">buttons</a>()</code> then.</p>

#### `title` {#function-title}

<div class="function-declaration" id="function-title-1"><pre><code><span class="k">void</span> title(
    std::string_view text,
    std::string_view icon,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <span class="k">bool</span> guarded = false);</code></pre></div>

<p>A prompt&#x27;s short name with an optional icon in its colour before it. <code>guarded</code> keeps Enter from pressing any button but the one that closes the dialog; Space and a click press the others.</p>

#### `title_row` {#function-title-row}

<div class="function-declaration" id="function-title-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> title_row(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height);</code></pre></div>

<p>A title row <code>height</code> tall that the caller fills itself, in place of <code><a href="#function-title-1">title</a>()</code>: its rectangle, up to the button that closes the dialog.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-choice"></a>
<a id="function-choice-1"></a>
<a id="function-fact-table"></a>
<a id="function-fact-table-1"></a>
<a id="function-facts"></a>
<a id="function-facts-1"></a>
<a id="function-files"></a>
<a id="function-files-1"></a>
<a id="function-headline"></a>
<a id="function-headline-1"></a>
<a id="function-message"></a>
<a id="function-message-1"></a>
<a id="function-progress"></a>
<a id="function-progress-1"></a>
<a id="function-skipped"></a>
<a id="function-skipped-1"></a>
<!-- doc-legacy-anchors:end -->
