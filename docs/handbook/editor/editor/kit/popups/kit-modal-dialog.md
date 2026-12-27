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
    std::string_view key);</code></td><td>Opens a prompt without a title bar, ready for <code>headline()</code> or <code>message()</code>.</td></tr>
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
<tr><td>private</td><td><code class="signature">mChoice</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFileList</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mForm</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNote</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrompt</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPromptKey</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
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

<p>The dialog&#x27;s note as the body&#x27;s last line, when it has one, and the button row, <code>DIALOG_PADDING</code> below the body: kit buttons keyed &quot;confirm&quot;, &quot;alternative&quot; and &quot;cancel&quot;. Returns the button pressed, or <code>CONFIRM</code> on Enter (when the default button is enabled and not destructive) and <code>CANCEL</code> on Escape, as long as the dialog has the keyboard and nothing was open above it when the frame began: Enter on another item the keyboard focused (a button of the row or of the body) presses that one instead, Enter or Escape that a field being edited takes ends the edit (Enter commits it and then confirms; Escape only cancels the edit), and the key that opened the dialog or closed a popup above it does nothing more. <code>NONE</code> when nothing happened. The dialog stays open: the caller closes it once it acted on the choice.</p>

#### `choice` {#function-choice}

<div class="function-declaration" id="function-choice-1"><pre><code><span class="k">void</span> choice(
    std::string_view key,
    std::string_view label,
    <span class="k">bool</span> &amp;checked,
    std::string_view help);</code></pre></div>

<p>The one optional check above the buttons. Its explanation appears on hover.</p>

#### `close` {#function-close}

<div class="function-declaration" id="function-close-1"><pre><code><span class="k">void</span> close();</code></pre></div>

<p>Closes the dialog (from inside its scope); the focus goes back to the window that had it.</p>

#### `fact_table` {#function-fact-table}

<div class="function-declaration" id="function-fact-table-1"><pre><code><span class="k">void</span> fact_table(
    std::initializer_list&lt;<a href="kit-prompt-fact.html">prompt_fact</a>&gt; values);</code></pre></div>

<p>One inset of labelled facts with the values aligned and continuations in the value column.</p>

#### `facts` {#function-facts}

<div class="function-declaration" id="function-facts-1"><pre><code><span class="k">void</span> facts(
    std::initializer_list&lt;<a href="kit-prompt-fact.html">prompt_fact</a>&gt; values);</code></pre></div>

<p>Centred values in a sunken strip. Long facts wrap to keep the whole value visible.</p>

#### `files` {#function-files}

<div class="function-declaration" id="function-files-1"><pre><code><span class="k">void</span> files(
    std::string_view key,
    std::span&lt;<span class="k">const</span> std::string&gt; names,
    std::string_view counted = {});</code></pre></div>

<p>A scrolling list. Pass the counted noun (&quot;3 Files&quot;) for a disclosure, or leave it open.</p>

#### `form_row` {#function-form-row}

<div class="function-declaration" id="function-form-row-1"><pre><code><span class="k">void</span> form_row(
    std::string_view label);</code></pre></div>

<p>A labelled row. The next field takes the rest of the line.</p>

#### `headline` {#function-headline}

<div class="function-declaration" id="function-headline-1"><pre><code><span class="k">void</span> headline(
    std::string_view text,
    std::string_view line = {},
    <a href="../popups.html#symbol-kit-prompt-sign">prompt_sign</a> sign = prompt_sign::NONE,
    <a href="kit-prompt-span.html">prompt_span</a> folder = {},
    <a href="kit-prompt-span.html">prompt_span</a> lineFolder = {});</code></pre></div>

<p>The action and optional consequence. A folder named in either sentence is marked inline.</p>

#### `message` {#function-message}

<div class="function-declaration" id="function-message-1"><pre><code><span class="k">void</span> message(
    std::string_view text,
    <a href="kit-prompt-span.html">prompt_span</a> subject = {});</code></pre></div>

<p>A question or message with an optional subject to emphasise.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the dialog is open and begun this frame: submit its body and <code><a href="#function-buttons-1">buttons</a>()</code> then.</p>

#### `progress` {#function-progress}

<div class="function-declaration" id="function-progress-1"><pre><code><span class="k">void</span> progress(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> done = <span class="mi">0</span>,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> total = <span class="mi">0</span>);</code></pre></div>

<p>A moving bar, or a measured fraction and its count when total is known.</p>

#### `skipped` {#function-skipped}

<div class="function-declaration" id="function-skipped-1"><pre><code><span class="k">void</span> skipped(
    std::string_view heading,
    std::span&lt;<span class="k">const</span> <a href="kit-prompt-fact.html">prompt_fact</a>&gt; reasons);</code></pre></div>

<p>Show skipped names and reasons together, outside any folded list. The action remains available.</p>

#### `title` {#function-title}

<div class="function-declaration" id="function-title-1"><pre><code><span class="k">void</span> title(
    std::string_view text,
    std::string_view icon,
    <a href="../tokens.html#symbol-kit-colour-token">colour_token</a> colour,
    <span class="k">bool</span> guarded = false);</code></pre></div>

<p>A prompt&#x27;s short name with an optional icon in its colour before it. <code>guarded</code> keeps Enter from pressing the default button.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
