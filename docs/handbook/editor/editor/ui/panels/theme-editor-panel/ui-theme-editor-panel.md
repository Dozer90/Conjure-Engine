---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [theme_editor_panel.h](../theme-editor-panel.md)

# ui::theme_editor_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/theme_editor_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/theme_editor_panel.cpp` |
| API ↗ | [The editor](../../../../../../api/editor/index.md), [Themes](../../../../../../api/editor/themes.md), [The workspace UI](../../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API theme_editor_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::theme_editor_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">theme_editor_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~theme_editor_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">DELETE_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete_theme"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DELETE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DISCARD_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"discard"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DUPLICATE_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"duplicate"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EDIT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"edit"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EXPORT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"export"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EXPORT_<wbr>PATH_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"export_path"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FLOATING_<wbr>HEIGHT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">700.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FLOATING_<wbr>WIDTH</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">560.0</span>f</code></td><td>The panel&#x27;s size when first opened floating, in pixels at 100 %: the list and a screenful of values.</td></tr>
<tr><td>public</td><td><code class="signature">GRID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"values"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>PATH_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import_path"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LIST_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"themes"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LIST_ROWS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">8</span></code></td><td>The most rows the list shows before it scrolls.</td></tr>
<tr><td>private</td><td><code class="signature">mEditedTheme</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExportPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHints</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImportPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMessage</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpenDelete</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete<wbr>File</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviewed</code></td><td><code class="signature">std::optional&lt;<a href="../../../theme/theme.html">theme</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviewSet</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProblem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProblems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../../theme/theme-problem.html">theme_<wbr>problem</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelected</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selected<wbr>File</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mShownRow</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">~static_<wbr>cast&lt;<wbr><a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt;(<span class="mi">0</span>)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUnsaved</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWorking</code></td><td><code class="signature">std::optional&lt;<a href="../../../theme/theme.html">theme</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Working<wbr>Source</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NAME_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"name"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REGISTRY_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"theme_editor"</span></code></td><td>The panel&#x27;s registry name (the Window menu, the layout file).</td></tr>
<tr><td>public</td><td><code class="signature">RELOAD_<wbr>FONTS_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"reload_fonts"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SAVE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"save"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SET_<wbr>ACTIVE_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"set_active"</span></code></td><td>The keys of the panel&#x27;s controls in the kit&#x27;s frame record: the tool row&#x27;s buttons, the list, the grid and its fields, and the delete dialog.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_fill_stop` {#function-add-fill-stop}

<div class="function-declaration" id="function-add-fill-stop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> add_fill_stop(
    <a href="../../../theme/theme-fill.html">theme_fill</a> &amp;fill);</code></pre></div>

<p>Adds a stop for a tool that drives the panel without its widgets (the fill editor&#x27;s gradient editor adds one where its bar is clicked): a stop between the last two, at their middle and in their mixed colour, so the gradient looks the same. False (nothing changes) for a flat fill, a fill with fewer than <code>MIN_GRADIENT_STOPS</code> stops or one at its kind&#x27;s limit (<code>MAX_LINEAR_STOPS</code>, <code>MAX_RADIAL_STOPS</code>).</p>

#### `change_fill_kind` {#function-change-fill-kind}

<div class="function-declaration" id="function-change-fill-kind-1"><pre><code><span class="k">static</span> <span class="k">void</span> change_fill_kind(
    <a href="../../../theme/theme-fill.html">theme_fill</a> &amp;fill,
    <a href="../../../theme.html#symbol-theme-fill-kind">theme_fill_kind</a> kind);</code></pre></div>

<p>The fill editor&#x27;s kind choice: changes a fill&#x27;s kind, keeping its colours. A flat colour becomes two equal stops at 0 and 1; a gradient keeps its stops, the ones beyond the radial limit dropped from the middle; a gradient made flat keeps its first colour. The members the new kind does not use go back to their defaults, as <code>parse_theme</code> gives them, so the fill compares equal to the file written from it.</p>

#### `copy_name` {#function-copy-name}

<div class="function-declaration" id="function-copy-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string copy_name(
    <span class="k">const</span> <a href="../../../theme-library/theme-library.html">theme_library</a> &amp;library,
    std::string_view name);</code></pre></div>

<p>A name for a copy of <code>name</code> that no theme of the library has: &quot;&lt;name&gt; copy&quot;, then &quot;&lt;name&gt; copy 2&quot;, ..., the original cut (at a character boundary) so the result stays within <code>MAX_THEME_NAME_LENGTH</code> bytes.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The tab&#x27;s unsaved dot while the working copy has unsaved changes (<code><a href="#function-unsaved-1">unsaved</a>()</code>), and the panel&#x27;s size when first opened floating (<code>FLOATING_WIDTH</code> by <code>FLOATING_HEIGHT</code>, held to the work area).</p>

#### `discard` {#function-discard}

<div class="function-declaration" id="function-discard-1"><pre><code><span class="k">void</span> discard(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Drops the working copy and ends the preview.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `duplicate` {#function-duplicate}

<div class="function-declaration" id="function-duplicate-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; duplicate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name);</code></pre></div>

<p>A working copy of the theme of that name under a new name (<code><a href="#function-copy-name-1">copy_name</a>()</code>), a new theme for Save. <code>INVALID_STATE</code> while the working copy has unsaved changes (Save or Discard them first), <code>NOT_FOUND</code> for an unknown theme, <code>INVALID_ARGUMENT</code> for one whose file does not parse.</p>

#### `edit` {#function-edit}

<div class="function-declaration" id="function-edit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; edit(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../theme/theme.html">theme</a> value);</code></pre></div>

<p>Replaces the working copy with <code>value</code> (what the panel&#x27;s fields do), checks it and updates the preview. Without a working copy the selected theme&#x27;s working copy is made first (<code>start_editing</code>, the active theme when nothing is selected; a built-in&#x27;s copy keeps its new name unless <code>value</code> renames it); the error of <code>start_editing</code> when none can be made, <code>INVALID_STATE</code> when the selected entry is shadowed (<code>start_editing</code> would edit the other entry of its name).</p>

#### `export_file` {#function-export-file}

<div class="function-declaration" id="function-export-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;std::filesystem::path&gt; export_file(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name,
    std::string_view path);</code></pre></div>

<p>Writes the theme of that name as a theme file (<code>serialise_theme</code>) to an absolute path, atomically: an existing folder takes <code>theme_file_name(name)</code>, anything else is the file, in a folder that must exist. Returns the file written. <code>NOT_FOUND</code> for an unknown theme or a missing folder, <code>INVALID_ARGUMENT</code> for a path that is not absolute, a file name that is not portable or a theme whose file does not parse; the file system&#x27;s error otherwise.</p>

#### `import_file` {#function-import-file}

<div class="function-declaration" id="function-import-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;std::string&gt; import_file(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view path);</code></pre></div>

<p>Reads a theme file from an absolute path (UTF-8, quotes around it allowed), parses it and saves it as a user theme through <code>editor.theme.save</code>; its name on success. <code>INVALID_ARGUMENT</code> for a path that is not absolute or a file that is no theme (the problems listed), <code>NOT_FOUND</code> for a missing file; the command&#x27;s error otherwise (a built-in&#x27;s name, a rule broken).</p>

#### `key_title` {#function-key-title}

<div class="function-declaration" id="function-key-title-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string key_title(
    std::string_view key);</code></pre></div>

<p>The words a key of the theme file reads as in the grid: sentence words, as every row of the editor reads (<code>display::sentence_words</code>: &quot;accentSoft&quot; is &quot;Accent soft&quot;, &quot;viewportBackdrop&quot; &quot;Viewport backdrop&quot;, &quot;statusText&quot; &quot;Status text&quot;), and &quot;Tab bar&quot; and &quot;Line 2&quot; for &quot;tabbar&quot; and &quot;line2&quot;, which have no break to split at. A row&#x27;s tooltip names the key in the file (&quot;<code>colours.accentSoft</code> in the theme file&quot;).</p>

#### `label_slot` {#function-label-slot}

<div class="function-declaration" id="function-label-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> label_slot(
    <span class="k">const</span> <a href="../../../kit/kit-context/kit-kit-context.html">kit::kit_context</a> &amp;kit);</code></pre></div>

<p>The width of the grid&#x27;s label slot, in pixels at 100 % as <code>kit::property_grid_props::labelWidth</code> takes it: the widest of its row labels, colour roles, fill groups (after their chevron) and a fill&#x27;s rows (indented one depth), measured with the kit&#x27;s text metrics. The grid takes at most what leaves the values 198 px after the rows&#x27; status column (<code>kit::property_label_room</code>).</p>

#### `last_problem` {#function-last-problem}

<div class="function-declaration" id="function-last-problem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;last_problem() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `message` {#function-message}

<div class="function-declaration" id="function-message-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;message() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the last action did (&quot;Saved Ocean Night.&quot;) and why the last one failed (&quot;&quot; when none did).</p>

#### `problems` {#function-problems}

<div class="function-declaration" id="function-problems-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::vector&lt;<a href="../../../theme/theme-problem.html">theme_problem</a>&gt; &amp;problems() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>validate_theme</code> of the working copy (empty without one).</p>

#### `remove` {#function-remove}

<div class="function-declaration" id="function-remove-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; remove(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name);</code></pre></div>

<p><code>editor.theme.delete</code> {name}: deletes a user theme&#x27;s file (a working copy of it stays, unsaved). The command&#x27;s error (<code>INVALID_ARGS</code> for a built-in or an unknown theme).</p>

#### `remove_fill_stop` {#function-remove-fill-stop}

<div class="function-declaration" id="function-remove-fill-stop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> remove_fill_stop(
    <a href="../../../theme/theme-fill.html">theme_fill</a> &amp;fill,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Drops stop <code>index</code> for a tool that drives the panel without its widgets (the fill editor&#x27;s gradient editor removes its selected stop). False (nothing changes) at <code>MIN_GRADIENT_STOPS</code> stops or for an index past the end.</p>

#### `role_may_be_translucent` {#function-role-may-be-translucent}

<div class="function-declaration" id="function-role-may-be-translucent-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> role_may_be_translucent(
    std::string_view role) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a colour role may be translucent (no readability rule reads it): tabbar, menu, line, line2, control, controlLine, persistSoft, prefab, prefabLine, script, warning, error, overlay and frame. The colour pickers of the other roles have no alpha.</p>

#### `save` {#function-save}

<div class="function-declaration" id="function-save-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;std::string&gt; save(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p><code>editor.theme.save</code> of the working copy under the name it has; its name on success, after which the copy has no unsaved changes and edits the saved theme. A copy renamed away from the user theme it edits is saved as a new theme and the original stays. <code>INVALID_STATE</code> without a working copy; <code>ALREADY_EXISTS</code> when another user theme has the copy&#x27;s name (letter case ignored), whose file is left alone; the command&#x27;s error otherwise (<code>INVALID_ARGS</code> with the problems, a built-in&#x27;s name).</p>

#### `select` {#function-select}

<div class="function-declaration" id="function-select-1"><pre><code><span class="k">void</span> select(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name,
    std::string_view fileName = {});</code></pre></div>

<p>Selects an entry of the list: the user theme file <code>fileName</code> when given (one of two files that name one theme), otherwise the first entry of that name. Nothing else changes; a working copy without unsaved changes is dropped.</p>

#### `selected` {#function-selected}

<div class="function-declaration" id="function-selected-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;selected() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `selected_entry` {#function-selected-entry}

<div class="function-declaration" id="function-selected-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../theme-library/theme-entry.html">theme_entry</a> *selected_entry(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The selected entry of the list (the selected file&#x27;s entry when there is one), <code>nullptr</code> when the selection names no entry of the library.</p>

#### `selected_file` {#function-selected-file}

<div class="function-declaration" id="function-selected-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;selected_file() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The file of the selected user theme entry (&quot;&quot; for a built-in).</p>

#### `selection_is_shadowed` {#function-selection-is-shadowed}

<div class="function-declaration" id="function-selection-is-shadowed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> selection_is_shadowed(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the selected entry is not the one its name finds (another file, or a built-in, has that name first): the commands act by name, so the panel offers no action on it.</p>

#### `set_active` {#function-set-active}

<div class="function-declaration" id="function-set-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_active(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name);</code></pre></div>

<p><code>editor.theme.set</code> {name}: the active theme from now on (saved in the user settings). The command&#x27;s error (<code>INVALID_ARGS</code> for an unknown or invalid theme, <code>NOT_AVAILABLE</code> without the windowed UI). The message says when the preview of a working copy still covers it.</p>

#### `start_editing` {#function-start-editing}

<div class="function-declaration" id="function-start-editing-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_editing(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name);</code></pre></div>

<p>A working copy of the theme of that name to change: a user theme keeps its name (Save replaces its file), a built-in is duplicated. Errors as <code><a href="#function-duplicate-1">duplicate</a>()</code>.</p>

#### `unsaved` {#function-unsaved}

<div class="function-declaration" id="function-unsaved-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> unsaved() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Keeps the preview in step with the panel: the working copy&#x27;s last valid version while the panel is open, the active theme otherwise.</p>

#### `working` {#function-working}

<div class="function-declaration" id="function-working-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../../../theme/theme.html">theme</a>&gt; &amp;working() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

### Private

#### `draw_actions` {#function-draw-actions}

<div class="function-declaration" id="function-draw-actions-1"><pre><code><span class="k">void</span> draw_actions(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_delete_confirmation` {#function-draw-delete-confirmation}

<div class="function-declaration" id="function-draw-delete-confirmation-1"><pre><code><span class="k">void</span> draw_delete_confirmation(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_files` {#function-draw-files}

<div class="function-declaration" id="function-draw-files-1"><pre><code><span class="k">void</span> draw_files(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid);</code></pre></div>

#### `draw_list` {#function-draw-list}

<div class="function-declaration" id="function-draw-list-1"><pre><code><span class="k">void</span> draw_list(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_status` {#function-draw-status}

<div class="function-declaration" id="function-draw-status-1"><pre><code><span class="k">void</span> draw_status(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-section.html">kit::property_section</a> &amp;section);</code></pre></div>

#### `draw_values` {#function-draw-values}

<div class="function-declaration" id="function-draw-values-1"><pre><code><span class="k">void</span> draw_values(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-property-grid.html">kit::property_grid</a> &amp;grid);</code></pre></div>

#### `fail` {#function-fail}

<div class="function-declaration" id="function-fail-1"><pre><code><span class="k">void</span> fail(
    <span class="k">const</span> <a href="../../../../../engine/core/error/error.html">core::error</a> &amp;error);</code></pre></div>

#### `refresh_preview` {#function-refresh-preview}

<div class="function-declaration" id="function-refresh-preview-1"><pre><code><span class="k">void</span> refresh_preview(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `refuse_shadowed_selection` {#function-refuse-shadowed-selection}

<div class="function-declaration" id="function-refuse-shadowed-selection-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; refuse_shadowed_selection(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `require_no_unsaved_copy` {#function-require-no-unsaved-copy}

<div class="function-declaration" id="function-require-no-unsaved-copy-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; require_no_unsaved_copy();</code></pre></div>

#### `set_working` {#function-set-working}

<div class="function-declaration" id="function-set-working-1"><pre><code><span class="k">void</span> set_working(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../theme/theme.html">theme</a> value,
    <span class="k">bool</span> fresh,
    <span class="k">bool</span> unsaved);</code></pre></div>

#### `succeed` {#function-succeed}

<div class="function-declaration" id="function-succeed-1"><pre><code><span class="k">void</span> succeed(
    std::string message);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
