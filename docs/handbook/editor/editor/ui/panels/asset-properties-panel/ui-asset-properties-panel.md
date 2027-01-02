---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [asset_properties_panel.h](../asset-properties-panel.md)

# ui::asset_properties_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/asset_properties_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/asset_properties_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API asset_properties_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::asset_properties_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">asset_properties_panel();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">asset_properties_panel(
    <a href="ui-asset-properties-panel.html">asset_properties_panel</a> &amp;properties,
    <a href="../../../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> source,
    <a href="../asset-properties-panel.html#symbol-ui-asset-properties-panel-preview-kind">preview_kind</a> kind = preview_kind::PICTURE);</code></td><td>A tab for one file with its own view and the project&#x27;s shared pending import edits.</td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~asset_properties_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">MODEL_PREFIX</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"model_"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../../../../engine/core/event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PICTURE_<wbr>PREFIX</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"picture_"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REGISTRY_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"asset_<wbr>properties"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SOUND_PREFIX</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"sound_"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply_all` {#function-apply-all}

<div class="function-declaration" id="function-apply-all-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> apply_all(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Apply each waiting file through <code>asset.import</code>. Stop on the first failure and show that source.</p>

#### `apply_progress` {#function-apply-progress}

<div class="function-declaration" id="function-apply-progress-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string apply_progress(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

<p>Name the sources before Apply in the close dialog can hold the main thread.</p>

#### `can_undo_waiting` {#function-can-undo-waiting}

<div class="function-declaration" id="function-can-undo-waiting-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_undo_waiting(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

<p>Whether the displayed file is still present and has a local edit for Undo in this open panel.</p>

#### `close_question` {#function-close-question}

<div class="function-declaration" id="function-close-question-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string close_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The project close question, empty if nothing is waiting after reconciling external edits.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Fills the body to the edges with the property grid.</p>

#### `discard_all` {#function-discard-all}

<div class="function-declaration" id="function-discard-all-1"><pre><code><span class="k">void</span> discard_all();</code></pre></div>

<p>Drop every waiting edit after the user confirms Discard and the project can close.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Draws the file&#x27;s head, import problems, settings, cooked facts and source details.</p>

#### `file_tab` {#function-file-tab}

<div class="function-declaration" id="function-file-tab-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> file_tab(
    std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>These file tabs belong to the current session and dock next to Scene.</p>

#### `fit_picture` {#function-fit-picture}

<div class="function-declaration" id="function-fit-picture-1"><pre><code><span class="k">bool</span> fit_picture();</code></pre></div>

<p>Handles F for a focused picture or model instead of framing an object in Scene.</p>

#### `focused` {#function-focused}

<div class="function-declaration" id="function-focused-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> focused() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether Properties had keyboard focus on its last draw.</p>

#### `icon` {#function-icon}

<div class="function-declaration" id="function-icon-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view icon() <span class="k">const</span> <span class="k">noexcept</span> <span class="k">override</span>;</code></pre></div>

#### `locked` {#function-locked}

<div class="function-declaration" id="function-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> locked() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether a single click in Assets leaves the shown file alone.</p>

#### `show` {#function-show}

<div class="function-declaration" id="function-show-1"><pre><code><span class="k">void</span> show(
    <span class="k">const</span> <a href="../../../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <span class="k">bool</span> explicitOpen);</code></pre></div>

<p>Follows a selection while open and unlocked. An explicit request replaces even a locked selection.</p>

#### `shown` {#function-shown}

<div class="function-declaration" id="function-shown-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> shown() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The displayed file&#x27;s stable identity or the <code>null</code> uuid before a file has been chosen.</p>

#### `skip_contents` {#function-skip-contents}

<div class="function-declaration" id="function-skip-contents-1"><pre><code><span class="k">void</span> skip_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>A covered tab relinquishes the undo shortcut.</p>

#### `stage` {#function-stage}

<div class="function-declaration" id="function-stage-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> stage(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view key,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

<p>Stage a setting on the displayed file. A <code>null</code> value requests the importer&#x27;s default. Returns <code>false</code> if the setting or its editable source no longer exists.</p>

#### `undo_focused` {#function-undo-focused}

<div class="function-declaration" id="function-undo-focused-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> undo_focused(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Consume the undo shortcut for the focused file&#x27;s last waiting edit, if any.</p>

<div class="function-declaration" id="function-undo-focused-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> undo_focused(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> hadFocus);</code></pre></div>

<p>Apply the same local Undo after a menu has temporarily taken keyboard focus.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Dispatch a requested import after its progress frame, even if the tab has since been covered.</p>

#### `waiting_files` {#function-waiting-files}

<div class="function-declaration" id="function-waiting-files-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string waiting_files(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>All live paths to name when a command would abandon edits, after reconciling outside changes.</p>

### Private

#### `dragging_model` {#function-dragging-model}

<div class="function-declaration" id="function-dragging-model-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> dragging_model() <span class="k">const</span>;</code></pre></div>

#### `submit_model` {#function-submit-model}

<div class="function-declaration" id="function-submit-model-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> submit_model(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `take_material_request` {#function-take-material-request}

<div class="function-declaration" id="function-take-material-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> take_material_request();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
