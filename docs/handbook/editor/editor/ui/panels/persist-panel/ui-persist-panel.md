---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [persist_panel.h](../persist-panel.md)

# ui::persist_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/persist_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/persist_panel.cpp` |
| API ↗ | [The editor](../../../../../../api/editor/index.md), [The workspace UI](../../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API persist_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::persist_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">persist_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~persist_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">EMPTY_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"nothing_pinned"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">INSPECTOR_<wbr>PANEL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"inspector"</span></code></td><td>The registry name of the panel a row&#x27;s go-to brings forward (the workspace shows it and hands it the pin).</td></tr>
<tr><td>private</td><td><code class="signature">mGoTo</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../persist-list/persist-entry.html">persist_<wbr>entry</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSkipsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SKIPPED_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"skipped"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SUMMARY_<wbr>LENGTH</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">48</span></code></td><td>The longest value summary in bytes; a longer one is cut at a character boundary and ends in an ellipsis (U+2026).</td></tr>
<tr><td>public</td><td><code class="signature">TABLE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"pins"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNPIN_<wbr>ALL_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"unpin_all"</span></code></td><td>The keys of the panel&#x27;s kit widgets (tests and automation find them in the frame record): Unpin all in the tool row, each pin&#x27;s unpin under its row&#x27;s index in the pins&#x27; table, the pins&#x27; table, the skipped pins&#x27; table and the empty state; and the names the unpins carry.</td></tr>
<tr><td>public</td><td><code class="signature">UNPIN_<wbr>ALL_<wbr>LABEL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Unpin all"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNPIN_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"unpin"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNPIN_LABEL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Unpin"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">WHOLE_ENTITY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Whole entity"</span></code></td><td>What an <code>ENTITY</code> pin keeps, as its row in the table says it.</td></tr>
<tr><td>public</td><td><code class="signature">WHOLE_<wbr>ENTITY_<wbr>WITH_<wbr>CHILDREN</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Whole entity + children"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `append_entity_label` {#function-append-entity-label}

<div class="function-declaration" id="function-append-entity-label-1"><pre><code><span class="k">static</span> <span class="k">void</span> append_entity_label(
    std::string &amp;text,
    <span class="k">const</span> scene::scene *scene,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid);</code></pre></div>

<p>Appends to <code>text</code> the name a pin&#x27;s row gives its entity, here and in the skipped pins&#x27; table: the entity&#x27;s name in <code>scene</code>, or its guid shortened to its first group (<code>display::short_guid</code>) when <code>scene</code> is <code>null</code>, the entity is gone (destroyed in play) or it has no name.</p>

#### `before_summary` {#function-before-summary}

<div class="function-declaration" id="function-before-summary-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string before_summary(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> maxLength = SUMMARY_LENGTH);</code></pre></div>

<p>The value a <code>FIELD</code> pin keeps as it was when play started (the snapshot&#x27;s), in short as <code>value_summary</code> writes it; a script field the snapshot leaves out held its class default. &quot;&quot; for a <code>COMPONENT</code> or <code>ENTITY</code> pin (no short form), for an entity or a component new in play, and outside play.</p>

#### `changed_by_text` {#function-changed-by-text}

<div class="function-declaration" id="function-changed-by-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view changed_by_text(
    <a href="../../../play-edit-log.html#symbol-edit-origin">edit_origin</a> origin) <span class="k">noexcept</span>;</code></pre></div>

<p>The Changed by column&#x27;s words for an origin: &quot;inspector&quot;, &quot;gizmo drag&quot;, &quot;editor&quot;, &quot;AI client&quot;, &quot;game&quot;, and &quot;&quot; for <code>NONE</code> (nothing changed it).</p>

#### `component_label` {#function-component-label}

<div class="function-declaration" id="function-component-label-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view component_label(
    std::string_view registered) <span class="k">noexcept</span>;</code></pre></div>

<p>The short name of a registered component, as a pin&#x27;s row names it here (&quot;<code><a href="../../../../../engine/scene/components/local-transform.html">local_transform</a></code>&quot; of &quot;<code>conjure.scene.<a href="../../../../../engine/scene/components/local-transform.html">local_transform</a></code>&quot;).</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The tab&#x27;s badge: the count of values pinned in the play session (<code>persisted()</code>) while there is one, in the persist tone. In play the body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>) so the tool row and the table run across the panel; while editing its sentences keep the window&#x27;s padding.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `field_label` {#function-field-label}

<div class="function-declaration" id="function-field-label-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view field_label(
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry) <span class="k">noexcept</span>;</code></pre></div>

<p>The field a <code>FIELD</code> pin names after its component, as a pin&#x27;s row shows it here: its path with the component left out (&quot;position&quot;, &quot;scripts[0].<code>fields.x</code>&quot;). &quot;&quot; for a <code>COMPONENT</code> or <code>ENTITY</code> pin.</p>

#### `rows_drawn` {#function-rows-drawn}

<div class="function-declaration" id="function-rows-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> rows_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Pins the last draw listed (the visible rows; 0 while editing).</p>

#### `skips_drawn` {#function-skips-drawn}

<div class="function-declaration" id="function-skips-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> skips_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Skipped pins of the last stop the last draw listed (0 while playing).</p>

#### `take_go_to_request` {#function-take-go-to-request}

<div class="function-declaration" id="function-take-go-to-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../persist-list/persist-entry.html">persist_entry</a>&gt; take_go_to_request() <span class="k">noexcept</span>;</code></pre></div>

<p>The pin a row went to since the last call (nullopt when none), and forgets it: a copy of the entry whose row was pressed or activated, set once its entity was selected (never for a pin whose entity is gone, or when <code>selection.set</code> was refused). The workspace takes it after its panels drew, shows <code>INSPECTOR_PANEL</code> (<code>editor_workspace::show_panel</code>, which gives it the focus) and hands it the pin (<code>inspector_panel::reveal_pin</code>).</p>

#### `target_text` {#function-target-text}

<div class="function-declaration" id="function-target-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string target_text(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry);</code></pre></div>

<p>What a pin keeps, as the table&#x27;s Value column says it: <code>target_title</code> for a <code>COMPONENT</code> or <code>FIELD</code> pin, <code>WHOLE_ENTITY</code> or <code>WHOLE_ENTITY_WITH_CHILDREN</code> for an <code>ENTITY</code> pin.</p>

#### `target_title` {#function-target-title}

<div class="function-declaration" id="function-target-title-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string target_title(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry);</code></pre></div>

<p>What a <code>COMPONENT</code> or <code>FIELD</code> pin keeps, in the names people see (the inspector&#x27;s section titles and row labels, <code>display_text.h</code>), as the table&#x27;s Value column reads it after the entity: &quot;Transform &gt; Position&quot;, &quot;Sprite&quot;; a script&#x27;s field under its class&#x27;s own name (&quot;CellBehaviour &gt; Revealed&quot;, read from the entity&#x27;s script while it is there, else &quot;Script &gt; Revealed&quot;). &quot;&quot; for an <code>ENTITY</code> pin.</p>

#### `value_summary` {#function-value-summary}

<div class="function-declaration" id="function-value-summary-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string value_summary(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> maxLength = SUMMARY_LENGTH);</code></pre></div>

<p>The value a <code>COMPONENT</code> or <code>FIELD</code> pin keeps, as the entity holds it now (a running script&#x27;s without its started and created flags), in short as the editor shows a value on one line (<code>display_text.h</code>&#x27;s <code>value_text</code>, never JSON), cut to <code>maxLength</code> bytes: a number held in an <code><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code> in the shortest text that reads back as the same <code><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code> (&quot;0.2&quot;, where its JSON form is &quot;0.20000000298023224&quot;), a vector &quot;(-1.25, -0.5, 0)&quot;, a colour &quot;#ffe2b8&quot;, an enumerator in sentence words (&quot;World&quot;), an entity reference shortened. The <code><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code> numbers are those the inspector draws as single-precision fields: below an <code>F32</code>, vector, quaternion, matrix or transform field of a reflected component, below a script&#x27;s <code>FLOAT</code>, vector, quaternion or colour field (or a list of them), and in a list of two to four numbers of JSON without a description; a colour is a <code>VEC3</code> or <code>VEC4</code> field whose name says colour (<code>display::names_colour</code>) or a script&#x27;s <code>COLOR</code> field. A whole component, or a struct, has no short form: &quot;&quot;. &quot;&quot; also for an <code>ENTITY</code> pin and when the entity, the component or the path is gone.</p>

### Private

#### `draw_editing` {#function-draw-editing}

<div class="function-declaration" id="function-draw-editing-1"><pre><code><span class="k">void</span> draw_editing(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell);</code></pre></div>

#### `draw_pin` {#function-draw-pin}

<div class="function-declaration" id="function-draw-pin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../persist-panel.html#symbol-ui-persist-panel-pin-action">pin_action</a> draw_pin(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/views/kit-table-view.html">kit::table_view</a> &amp;table,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>One pin&#x27;s row of the table, drawn selected while its entity is the primary selection; what the row asked for (its unpin&#x27;s press wins over the row&#x27;s).</p>

#### `draw_playing` {#function-draw-playing}

<div class="function-declaration" id="function-draw-playing-1"><pre><code><span class="k">void</span> draw_playing(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell);</code></pre></div>

#### `go_to_pin` {#function-go-to-pin}

<div class="function-declaration" id="function-go-to-pin-1"><pre><code><span class="k">void</span> go_to_pin(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry);</code></pre></div>

<p>Goes to a pin (a row&#x27;s press or activation): nothing for a pin whose entity is gone (<code>selection.set</code> would be refused with a <code>WARN</code>); otherwise <code>selection.set</code> from the UI client and, when it worked, the go-to request (a copy of <code>entry</code>).</p>

#### `summary_at` {#function-summary-at}

<div class="function-declaration" id="function-summary-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string summary_at(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/ecs/component/component-id.html">ecs::component_id</a> id,
    <span class="k">const</span> <a href="../../../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;component,
    <span class="k">const</span> <a href="../../../persist-list/persist-entry.html">persist_entry</a> &amp;entry,
    <span class="k">bool</span> classDefaults,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> maxLength);</code></pre></div>

<p>The short form of the value at a pin&#x27;s place in a component&#x27;s JSON (the whole component for a <code>COMPONENT</code> pin, which has none); with <code>classDefaults</code> a script field the JSON leaves out reads as its class&#x27;s default.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
