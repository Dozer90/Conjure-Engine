---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [export_dialog.h](../export-dialog.md)

# ui::export_dialog
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/export_dialog.h` |
| Source File Path | `engine/src/editor/ui/panels/export_dialog.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API export_dialog final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::export_dialog`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">export_dialog();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~export_dialog() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">BACKEND_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"graphics"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CANCEL_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"cancel_export"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CHECK_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"keep_export"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DIRECTORY_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"directory"</span></code></td><td>The form fields and actions. Only Cancel remains while an export runs.</td></tr>
<tr><td>public</td><td><code class="signature">EXPORT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"export"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Append<wbr>Timecode</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBackend</code></td><td><code class="signature">std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../../../editor-context/editor-context.html">editor_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDirectory</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"exported/"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFailed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFollows</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mName</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProgress</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRefused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Replace<wbr>Folder</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReview</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../../../../../engine/engine/export/export-review.html">engine::<wbr>export_<wbr>review</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRunning</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../export-dialog.html">export_<wbr>state</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStatus</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStopping</code></td><td><code class="signature">std::weak_ptr&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSubmitted</code></td><td><code class="signature"><a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWaiting</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWarned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWarnings</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NAME_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"name"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REPLACE_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"replace_export"</span></code></td><td>The kit key of the question whether an exported game may be replaced.</td></tr>
<tr><td>public</td><td><code class="signature">STARTUP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"check_startup"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STOP_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"stop_export"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">TIMECODE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"append_<wbr>timecode"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `asks_to_replace` {#function-asks-to-replace}

<div class="function-declaration" id="function-asks-to-replace-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> asks_to_replace() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the question is open whether the exported game in the folder may be replaced.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Shows the form, the outcome, or a running export&#x27;s destination and progress. Only the initiating window asks whether to keep an export that failed its startup check.</p>

#### `failed` {#function-failed}

<div class="function-declaration" id="function-failed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> failed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last export ended in an error (<code><a href="#function-status-1">status</a>()</code> says which; it is drawn as a problem, in the error colour), until the next export starts.</p>

#### `is_running` {#function-is-running}

<div class="function-declaration" id="function-is-running-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_running() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while an export runs, whoever started it.</p>

#### `set_directory` {#function-set-directory}

<div class="function-declaration" id="function-set-directory-1"><pre><code><span class="k">void</span> set_directory(
    std::string directory);</code></pre></div>

#### `start_export` {#function-start-export}

<div class="function-declaration" id="function-start-export-1"><pre><code><span class="k">void</span> start_export(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Starts the export of the directory field (tests call it directly). When the folder holds an exported game nothing is written and <code><a href="#function-asks-to-replace-1">asks_to_replace</a>()</code> turns <code>true</code>.</p>

#### `status` {#function-status}

<div class="function-declaration" id="function-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;status() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

### Private

#### `draw_buttons` {#function-draw-buttons}

<div class="function-declaration" id="function-draw-buttons-1"><pre><code><span class="k">void</span> draw_buttons(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_check_question` {#function-draw-check-question}

<div class="function-declaration" id="function-draw-check-question-1"><pre><code><span class="k">void</span> draw_check_question(
    <span class="k">bool</span> replaces);</code></pre></div>

#### `draw_form` {#function-draw-form}

<div class="function-declaration" id="function-draw-form-1"><pre><code><span class="k">void</span> draw_form(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_replace_question` {#function-draw-replace-question}

<div class="function-declaration" id="function-draw-replace-question-1"><pre><code><span class="k">void</span> draw_replace_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_stop_question` {#function-draw-stop-question}

<div class="function-declaration" id="function-draw-stop-question-1"><pre><code><span class="k">void</span> draw_stop_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `end_export` {#function-end-export}

<div class="function-declaration" id="function-end-export-1"><pre><code><span class="k">void</span> end_export();</code></pre></div>

#### `follow_export` {#function-follow-export}

<div class="function-declaration" id="function-follow-export-1"><pre><code><span class="k">void</span> follow_export(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Shows an export that something else started, from the step it has reached: its answer goes there, so the dialog reads the progress events and sees the end in <code>editor_context::export_cancel_flag()</code>.</p>

#### `release_callbacks` {#function-release-callbacks}

<div class="function-declaration" id="function-release-callbacks-1"><pre><code><span class="k">void</span> release_callbacks();</code></pre></div>

#### `send_export` {#function-send-export}

<div class="function-declaration" id="function-send-export-1"><pre><code><span class="k">void</span> send_export(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> replaces);</code></pre></div>

#### `show_export` {#function-show-export}

<div class="function-declaration" id="function-show-export-1"><pre><code><span class="k">void</span> show_export(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Listens to the progress events and shows an export at its first step.</p>

#### `take_progress` {#function-take-progress}

<div class="function-declaration" id="function-take-progress-1"><pre><code><span class="k">void</span> take_progress();</code></pre></div>

<p>Shows how far the running export is, as its last progress event said.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
