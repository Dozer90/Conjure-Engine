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
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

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
<tr><td>public</td><td><code class="signature">DEFAULTS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"defaults"</span></code></td><td>The rendering section&#x27;s defaults (each of their groups is keyed by its project key, &quot;ssao&quot;), the context menu a right click on a Defaults row opens, and its item for a row whose key is in the file.</td></tr>
<tr><td>public</td><td><code class="signature">DEFAULTS_<wbr>ROW_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"defaults_row"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENGINE_<wbr>DEFAULT_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Use engine default"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">GRID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"settings"</span></code></td><td>The keys of the panel&#x27;s kit containers (tests and automation find them in the frame record): the grid, the project&#x27;s own page (each other page and its section are keyed by the member&#x27;s name, &quot;window&quot;) and the empty state shown without a project. A row is keyed by <code>field_pointer()</code> and its field by <code>VALUE_KEY</code> inside it.</td></tr>
<tr><td>public</td><td><code class="signature">LAYERS_PAGE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"layers"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Defaults<wbr>Problems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-project-settings-panel-defaults-problem.html">defaults_<wbr>problem</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Defaults<wbr>Source</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditPointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditSeen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditsSent</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditValue</code></td><td><code class="signature"><a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">core::<wbr>json::<wbr>document::<wbr>object()</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Error<wbr>Pointer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFieldsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFiles</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../project-settings-panel.html">include_<wbr>files</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFocused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIcon</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../project-settings-panel.html">project_<wbr>icon</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIconShape</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Include<wbr>Generation</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIncludeRows</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastError</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLists</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../project-settings-panel.html">project_<wbr>list_<wbr>sections</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MSAA_<wbr>LIMIT_<wbr>HINT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"This PC can't render the greyed counts. To use one on PCs that can,<wbr> write it into the project file."</span></code></td><td>The line the MSAA row&#x27;s tooltip adds, after its help, while this machine cannot render every count (its list greys the others).</td></tr>
<tr><td>private</td><td><code class="signature">mUi</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../project-settings-panel.html">ui_<wbr>settings</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWindow</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../project-settings-panel.html">settings_<wbr>window</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>PROJECT_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_project"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PROJECT_<wbr>SECTION_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"project"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">VALUE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"value"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply_lists` {#function-apply-lists}

<div class="function-declaration" id="function-apply-lists-1"><pre><code><span class="k">bool</span> apply_lists(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Apply all list edits as one history item. On failure the draft remains in the panel.</p>

#### `apply_render_default` {#function-apply-render-default}

<div class="function-declaration" id="function-apply-render-default-1"><pre><code><span class="k">bool</span> apply_render_default(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view group,
    std::string_view field,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

<p>Sends <code>project.set_settings</code> with one leaf of <code>rendering.defaults</code>: <code>group</code> is the settings group&#x27;s project key (&quot;ssao&quot;), <code>field</code> the field&#x27;s reflected camelCase name (&quot;radius&quot;) and <code>value</code> its value as reflection JSON gives it (an enumerator upper case, &quot;<code>ACES_FITTED</code>&quot;), or <code>null</code> (an invalid root, a moved-from document&#x27;s, counts as <code>null</code>) for the engine default, which removes the key from the file. Exactly one <code>snake_case</code> leaf is sent (<code>renderer::render_setting_leaf_to_json</code>: {&quot;rendering&quot;: {&quot;defaults&quot;: {&quot;ssao&quot;: {&quot;radius&quot;: 2}}}}), and the command updates the live defaults, so the picture follows the edit and its undo. Nothing is sent, and <code>true</code> is returned, when the value equals the live one and the file&#x27;s defaults hold no problem at that leaf, its group or the defaults themselves, or when the value is <code>null</code> and the file has no such key (whatever problem its group or the defaults hold). False without a project, while the live defaults are not published (<code>engine_context::renderDefaults</code> <code>null</code>), for a group or field the settings do not have, in a build without the renderer (&quot;the renderer is not in this build&quot;, before any other check) and when the command refuses the value; <code><a href="#function-last-error-1">last_error</a>()</code> then says why, and a refusal shows under the row it is about.</p>

#### `apply_setting` {#function-apply-setting}

<div class="function-declaration" id="function-apply-setting-1"><pre><code><span class="k">bool</span> apply_setting(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view section,
    std::string_view key,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

<p>Sends <code>project.set_settings</code> with <code>value</code> at <code>key</code> of the settings object <code>section</code> (&quot;window&quot;, &quot;width&quot;), at a nested member (&quot;ui/text&quot;, &quot;<code>dynamic_pool_pages</code>&quot;) or at the top-level member <code>key</code> when <code>section</code> is empty (&quot;&quot;, &quot;<code>startup_scene</code>&quot;). What the panel&#x27;s fields do when an edit is committed; public so tests and tools drive it. Nothing is sent, and <code>true</code> is returned, when the project already holds that value. False without a project or when the command fails; <code><a href="#function-last-error-1">last_error</a>()</code> then says why, and the panel shows it under the row it is about.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `discard_lists` {#function-discard-lists}

<div class="function-declaration" id="function-discard-lists-1"><pre><code><span class="k">void</span> discard_lists();</code></pre></div>

<p>Discard the draft once the user has confirmed leaving the project.</p>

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

<p>Rows drawn in the last frame on the page shown (editable or not, each rendering default&#x27;s included; group headers are no rows, and the layer and sound group lists count their own); 0 without a project.</p>

#### `last_error` {#function-last-error}

<div class="function-declaration" id="function-last-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;last_error() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The error of the last refused edit, &quot;&quot; after a successful one.</p>

#### `list_question` {#function-list-question}

<div class="function-declaration" id="function-list-question-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string list_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

<p>Names each unsaved list and explains the effect on open objects. Empty without a draft.</p>

#### `lists_focused` {#function-lists-focused}

<div class="function-declaration" id="function-lists-focused-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> lists_focused() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether this panel&#x27;s draft takes Undo before the global history while it has focus.</p>

#### `show_page` {#function-show-page}

<div class="function-declaration" id="function-show-page-1"><pre><code><span class="k">void</span> show_page(
    std::string_view key);</code></pre></div>

<p>Shows the page with this key (&quot;window&quot;) when the panel is next drawn, without a search.</p>

#### `take_compile_request` {#function-take-compile-request}

<div class="function-declaration" id="function-take-compile-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> take_compile_request(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Whether the scripts are to be compiled now because Generate UI has written new names, once. The workspace then compiles as its Assets menu does.</p>

#### `undo_list_edit` {#function-undo-list-edit}

<div class="function-declaration" id="function-undo-list-edit-1"><pre><code><span class="k">bool</span> undo_list_edit();</code></pre></div>

<p>Undo one draft edit, leaving the project and the global history alone.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Run a requested generation once the working state has had a frame to display.</p>

### Private

#### `draw_default_field` {#function-draw-default-field}

<div class="function-declaration" id="function-draw-default-field-1"><pre><code><span class="k">void</span> draw_default_field(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../project-settings-panel.html">default_row</a> &amp;row,
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;propertyRow);</code></pre></div>

#### `draw_default_row` {#function-draw-default-row}

<div class="function-declaration" id="function-draw-default-row-1"><pre><code><span class="k">void</span> draw_default_row(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../project-settings-panel.html">default_row</a> &amp;row);</code></pre></div>

#### `draw_defaults_notes` {#function-draw-defaults-notes}

<div class="function-declaration" id="function-draw-defaults-notes-1"><pre><code><span class="k">void</span> draw_defaults_notes(
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    std::string_view pointer,
    <span class="k">bool</span> row);</code></pre></div>

#### `draw_field` {#function-draw-field}

<div class="function-declaration" id="function-draw-field-1"><pre><code><span class="k">void</span> draw_field(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;row,
    std::string_view section,
    std::string_view key,
    std::string_view label,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored);</code></pre></div>

#### `draw_icon` {#function-draw-icon}

<div class="function-declaration" id="function-draw-icon-1"><pre><code><span class="k">void</span> draw_icon(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section);</code></pre></div>

#### `draw_includes` {#function-draw-includes}

<div class="function-declaration" id="function-draw-includes-1"><pre><code><span class="k">void</span> draw_includes(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored);</code></pre></div>

#### `draw_page` {#function-draw-page}

<div class="function-declaration" id="function-draw-page-1"><pre><code><span class="k">void</span> draw_page(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    std::string_view page,
    std::string_view title,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;file);</code></pre></div>

#### `draw_project_section` {#function-draw-project-section}

<div class="function-declaration" id="function-draw-project-section-1"><pre><code><span class="k">void</span> draw_project_section(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;file);</code></pre></div>

#### `draw_read_only` {#function-draw-read-only}

<div class="function-declaration" id="function-draw-read-only-1"><pre><code><span class="k">void</span> draw_read_only(
    <span class="k">const</span> <a href="../../../kit/containers/kit-property-row.html">kit::property_row</a> &amp;row,
    std::string_view text,
    <a href="../../../kit/tokens.html#symbol-kit-type-role">kit::type_role</a> role = kit::type_role::BODY);</code></pre></div>

#### `draw_render_defaults` {#function-draw-render-defaults}

<div class="function-declaration" id="function-draw-render-defaults-1"><pre><code><span class="k">void</span> draw_render_defaults(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored);</code></pre></div>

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
    std::string_view title,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;members);</code></pre></div>

#### `draw_text_limits` {#function-draw-text-limits}

<div class="function-declaration" id="function-draw-text-limits-1"><pre><code><span class="k">void</span> draw_text_limits(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored);</code></pre></div>

#### `draws_render_defaults` {#function-draws-render-defaults}

<div class="function-declaration" id="function-draws-render-defaults-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draws_render_defaults(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view section) <span class="k">const</span>;</code></pre></div>

#### `end_edit` {#function-end-edit}

<div class="function-declaration" id="function-end-edit-1"><pre><code><span class="k">void</span> end_edit();</code></pre></div>

#### `group_key` {#function-group-key}

<div class="function-declaration" id="function-group-key-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string group_key(
    std::string_view key) <span class="k">const</span>;</code></pre></div>

#### `hold_edit` {#function-hold-edit}

<div class="function-declaration" id="function-hold-edit-1"><pre><code><span class="k">void</span> hold_edit(
    std::string_view pointer,
    <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> value);</code></pre></div>

#### `match_member` {#function-match-member}

<div class="function-declaration" id="function-match-member-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-settings-panel.html#symbol-ui-settings-match">settings_match</a> match_member(
    std::string_view section,
    std::string_view key) <span class="k">const</span>;</code></pre></div>

<p>How the search finds a member, by its label, its name in the file, or its help; and whether its row is drawn, which it is on every page the search does not narrow.</p>

#### `match_page` {#function-match-page}

<div class="function-declaration" id="function-match-page-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-settings-panel.html#symbol-ui-settings-match">settings_match</a> match_page(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view page,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;file) <span class="k">const</span>;</code></pre></div>

<p>The strongest match among what a page has to draw; the list leaves out a page without one.</p>

#### `match_render_default` {#function-match-render-default}

<div class="function-declaration" id="function-match-render-default-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-settings-panel.html#symbol-ui-settings-match">settings_match</a> match_render_default(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> group,
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored) <span class="k">const</span>;</code></pre></div>

<p>How the search finds the rendering group <code>group</code> or a row it has now, <code>stored</code> being the file&#x27;s defaults; the text limits by their heading, name, or help, which shows both; and the sound groups or one of them.</p>

#### `match_sound_groups` {#function-match-sound-groups}

<div class="function-declaration" id="function-match-sound-groups-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-settings-panel.html#symbol-ui-settings-match">settings_match</a> match_sound_groups(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

#### `match_text_limits` {#function-match-text-limits}

<div class="function-declaration" id="function-match-text-limits-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-settings-panel.html#symbol-ui-settings-match">settings_match</a> match_text_limits() <span class="k">const</span>;</code></pre></div>

#### `refresh_defaults_problems` {#function-refresh-defaults-problems}

<div class="function-declaration" id="function-refresh-defaults-problems-1"><pre><code><span class="k">void</span> refresh_defaults_problems(
    <span class="k">const</span> <a href="../../../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;stored);</code></pre></div>

#### `shows` {#function-shows}

<div class="function-declaration" id="function-shows-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> shows(
    std::string_view section,
    std::string_view key) <span class="k">const</span>;</code></pre></div>

#### `track_number_edit` {#function-track-number-edit}

<div class="function-declaration" id="function-track-number-edit-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> track_number_edit(
    <span class="k">const</span> <a href="../../../kit/widget/kit-edit-result.html">kit::edit_result</a> &amp;edit,
    std::string_view pointer,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;value);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-finds"></a>
<a id="function-finds-1"></a>
<a id="function-finds-render-default"></a>
<a id="function-finds-render-default-1"></a>
<a id="function-finds-sound-groups"></a>
<a id="function-finds-sound-groups-1"></a>
<a id="function-finds-text-limits"></a>
<a id="function-finds-text-limits-1"></a>
<a id="function-page-matches"></a>
<a id="function-page-matches-1"></a>
<!-- doc-legacy-anchors:end -->
