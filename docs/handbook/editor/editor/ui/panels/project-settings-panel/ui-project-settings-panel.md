---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [project_settings_panel.h](../project-settings-panel.md)

# ui::project_settings_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/project_settings_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/project_settings_panel.cpp` |
| API ↗ | [The editor](../../../../../../api/editor/index.md), [The workspace UI](../../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API project_settings_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::project_settings_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">project_settings_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~project_settings_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">GRID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"settings"</span></code></td><td>The keys of the panel&#x27;s kit containers (tests and automation find them in the frame record): the grid, the project&#x27;s own section (each other section is keyed by its member&#x27;s name, &quot;window&quot;) and the empty state shown without a project. A row is keyed by <code>field_pointer()</code> and its field by <code>VALUE_KEY</code> inside it.</td></tr>
<tr><td>private</td><td><code class="signature">mEditPointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditSeen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditsSent</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditValue</code></td><td><code class="signature"><a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">core::<wbr>json::<wbr>document::<wbr>object()</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Error<wbr>Pointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFieldsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastError</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>PROJECT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_project"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PROJECT_<wbr>SECTION_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"project"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">VALUE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"value"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply_setting` {#function-apply-setting}

<div class="function-declaration" id="function-apply-setting-1"><pre><code><span class="k">bool</span> apply_setting(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view section,
    std::string_view key,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

<p>Sends <code>project.set_settings</code> with <code>value</code> at <code>key</code> of the settings object <code>section</code> (&quot;window&quot;, &quot;width&quot;), or at the top-level member <code>key</code> when <code>section</code> is empty (&quot;&quot;, &quot;<code>startup_scene</code>&quot;). What the panel&#x27;s fields do when an edit is committed; public so tests and tools drive it. Nothing is sent, and <code>true</code> is returned, when the project already holds that value. False without a project or when the command fails; <code><a href="#function-last-error-1">last_error</a>()</code> then says why, and the panel shows it under the row it is about.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the sections fill across the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `edits_sent` {#function-edits-sent}

<div class="function-declaration" id="function-edits-sent-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> edits_sent() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>project.set_settings</code> requests sent (successful or not) since construction.</p>

#### `field_pointer` {#function-field-pointer}

<div class="function-declaration" id="function-field-pointer-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string field_pointer(
    std::string_view section,
    std::string_view key);</code></pre></div>

<p>The key of a member&#x27;s row in its section: &quot;/&lt;section&gt;/&lt;key&gt;&quot;, or &quot;/&lt;key&gt;&quot; for a top-level member (the Project section&#x27;s rows).</p>

#### `fields_drawn` {#function-fields-drawn}

<div class="function-declaration" id="function-fields-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> fields_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Rows drawn in the last frame (editable or not, the folder&#x27;s and each layer name&#x27;s included); 0 without a project.</p>

#### `last_error` {#function-last-error}

<div class="function-declaration" id="function-last-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;last_error() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The error of the last refused edit, &quot;&quot; after a successful one.</p>

### Private

#### `draw_field` {#function-draw-field}

<div class="function-declaration" id="function-draw-field-1"><pre><code><span class="k">void</span> draw_field(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;row,
    std::string_view section,
    std::string_view key,
    std::string_view label,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored);</code></pre></div>

#### `draw_project_section` {#function-draw-project-section}

<div class="function-declaration" id="function-draw-project-section-1"><pre><code><span class="k">void</span> draw_project_section(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;file);</code></pre></div>

#### `draw_read_only` {#function-draw-read-only}

<div class="function-declaration" id="function-draw-read-only-1"><pre><code><span class="k">void</span> draw_read_only(
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;row,
    std::string_view text);</code></pre></div>

#### `draw_row` {#function-draw-row}

<div class="function-declaration" id="function-draw-row-1"><pre><code><span class="k">void</span> draw_row(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view sectionKey,
    std::string_view key,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored,
    <span class="k">bool</span> editable);</code></pre></div>

#### `draw_section` {#function-draw-section}

<div class="function-declaration" id="function-draw-section-1"><pre><code><span class="k">void</span> draw_section(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    std::string_view section,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;members);</code></pre></div>

#### `end_edit` {#function-end-edit}

<div class="function-declaration" id="function-end-edit-1"><pre><code><span class="k">void</span> end_edit();</code></pre></div>

#### `hold_edit` {#function-hold-edit}

<div class="function-declaration" id="function-hold-edit-1"><pre><code><span class="k">void</span> hold_edit(
    std::string_view pointer,
    <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> value);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
