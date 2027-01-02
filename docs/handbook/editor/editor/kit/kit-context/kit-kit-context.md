---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [kit_context.h](../kit-context.md)

# kit::kit_context
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/kit_context.h` |
| Source File Path | `engine/src/editor/kit/kit_context.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API kit_context final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">kit_context();</code></td><td>A context with Midnight&#x27;s tokens at 100 %, the built-in icons registered, <code>DEFAULT_STOCK_STYLE</code> and the canary on in Debug builds.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~kit_context();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCanary</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragRefusal</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drag<wbr>Refusal<wbr>Frame</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEdits</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../kit-context.html">edit_<wbr>session</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIcons</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../icons/kit-icon-registry.html">icon_<wbr>registry</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Keyboard<wbr>Tooltip<wbr>Id</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Keyboard<wbr>Tooltips<wbr>Held</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Keyboard<wbr>Tooltip<wbr>Since</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLink</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLinkCheck</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(std::<wbr>string_<wbr>view)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Metrics<wbr>Override</code></td><td><code class="signature"><span class="k">const</span> <a href="../paint/kit-text-metrics.html">text_metrics</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavIdSeen</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavKeyFrame</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPicker</code></td><td><code class="signature"><a href="kit-path-picker.html">path_picker</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pointer<wbr>Held<wbr>X</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pointer<wbr>Held<wbr>Y</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pointer<wbr>Tooltips<wbr>Held</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPopupsSeen</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-i32">i32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviewLook</code></td><td><code class="signature"><a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a></code></td><td><code class="signature">item_<wbr>state_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecord</code></td><td><code class="signature"><a href="../record/kit-frame-record.html">frame_record</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Splitter<wbr>Depth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSplitters</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../kit-context.html">Im<wbr>Draw<wbr>List<wbr>Splitter</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStockStyle</code></td><td><code class="signature"><a href="../kit-context.html#symbol-kit-stock-style">stock_style</a></code></td><td><code class="signature">DEFAULT_<wbr>STOCK_<wbr>STYLE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTheme</code></td><td><code class="signature">std::optional&lt;<a href="../../theme/theme.html">theme</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTileTaken</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTokens</code></td><td><code class="signature"><a href="../tokens/kit-token-set.html">token_set</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypography</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../kit-context.html">typography</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Typography<wbr>Metrics</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../kit-context.html">typography_<wbr>metrics</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUiScale</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Warned<wbr>Windows</code></td><td><code class="signature">std::vector&lt;<a href="../../../../engine/core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWidths</code></td><td><code class="signature"><a href="kit-width-store.html">width_store</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `acquire_splitter` {#function-acquire-splitter}

<div class="function-declaration" id="function-acquire-splitter-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../kit-context.html">ImDrawListSplitter</a> &amp;acquire_splitter();</code></pre></div>

<p>A draw-list splitter for a container that paints behind what it holds once it knows its size (<code><a href="../containers/kit-toolbar-strip.html">toolbar_strip</a></code>&#x27;s group backgrounds): one per nesting depth, reused every frame, so steady frames allocate nothing. Each <code><a href="#function-acquire-splitter-1">acquire_splitter</a>()</code> is paired with <code><a href="#function-release-splitter-1">release_splitter</a>()</code>, innermost first. Main thread, inside an ImGui frame.</p>

#### `applied_theme` {#function-applied-theme}

<div class="function-declaration" id="function-applied-theme-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../../theme/theme.html">theme</a>&gt; &amp;applied_theme() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The last applied theme; nullopt before the first <code><a href="#function-apply-theme-1">apply_theme</a>()</code>.</p>

#### `apply_theme` {#function-apply-theme}

<div class="function-declaration" id="function-apply-theme-1"><pre><code><span class="k">void</span> apply_theme(
    <span class="k">const</span> <a href="../../theme/theme.html">theme</a> &amp;value,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> uiScale = <span class="mi">1.0</span>f);</code></pre></div>

<p>Resolves the theme&#x27;s tokens at <code>uiScale</code> and, when an ImGui context is current, writes its global style (<code>apply_stock_style</code> with <code><a href="#function-stock-1">stock</a>()</code>) at the theme&#x27;s own scale, <code>fonts.size</code> / 13, without <code>uiScale</code>: that style serves stock widgets (a legacy module panel&#x27;s), whose fonts ignore the UI scale too (<code>typography.h</code>), while kit widgets size themselves from the tokens. Cached icon meshes are dropped when the tokens&#x27; scale changes. Inside or outside a frame; the fonts are rebuilt separately, outside a frame (typography).</p>

#### `begin_frame` {#function-begin-frame}

<div class="function-declaration" id="function-begin-frame-1"><pre><code><span class="k">void</span> begin_frame();</code></pre></div>

<p>Starts a kit frame: the frame record forgets the last frame, and the tooltip rule (<code>tooltip_allowed</code>) notes ImGui&#x27;s input: whether a popup closed since the last frame, a mouse button is down, a navigation key went down or the keyboard&#x27;s focus moved. Inside the ImGui frame, before any kit widget.</p>

#### `canary_enabled` {#function-canary-enabled}

<div class="function-declaration" id="function-canary-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> canary_enabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether <code><a href="kit-stock-canary-scope.html">stock_canary_scope</a></code> pushes the canary and <code><a href="#function-end-frame-1">end_frame</a>()</code> counts it: on by default in Debug builds.</p>

#### `canary_warnings` {#function-canary-warnings}

<div class="function-declaration" id="function-canary-warnings-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> canary_warnings() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many windows have been warned about the canary since the context was made.</p>

#### `drag_refusal` {#function-drag-refusal}

<div class="function-declaration" id="function-drag-refusal-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view drag_refusal() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What <code><a href="#function-refuse-drag-1">refuse_drag</a>()</code> said in this frame, or in the last one, for a source drawn before the target; &quot;&quot; otherwise. Valid until the next <code><a href="#function-refuse-drag-1">refuse_drag</a>()</code>.</p>

#### `edits` {#function-edits}

<div class="function-declaration" id="function-edits-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../kit-context.html">edit_session</a> &amp;edits() <span class="k">noexcept</span>;</code></pre></div>

<p>The one edit session the text fields share (only one item is active at a time).</p>

#### `end_frame` {#function-end-frame}

<div class="function-declaration" id="function-end-frame-1"><pre><code><a href="kit-canary-report.html">canary_report</a> end_frame();</code></pre></div>

<p>Ends a kit frame. When <code><a href="#function-canary-enabled-1">canary_enabled</a>()</code>, counts the canary vertices in the current ImGui context&#x27;s draw lists drawn this frame (every window begun in it, plus the foreground and background lists used in it; a window or list left alone still holds an earlier frame&#x27;s vertices, which are not counted again) and logs one <code>WARN</code> for each window that shows any for the first time. Inside the ImGui frame (or after Render, before the next NewFrame); an empty report without an ImGui context or with the canary off.</p>

#### `follow_link` {#function-follow-link}

<div class="function-declaration" id="function-follow-link-1"><pre><code><span class="k">void</span> follow_link(
    std::string target) <span class="k">noexcept</span>;</code></pre></div>

<p>Notes that the person clicked the name of a file or folder. Whoever owns the panels takes the note and shows the file there. A second click before that replaces the first.</p>

#### `frame` {#function-frame}

<div class="function-declaration" id="function-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u64">u64</a> frame() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many kit frames <code><a href="#function-begin-frame-1">begin_frame</a>()</code> has started.</p>

#### `host` {#function-host}

<div class="function-declaration" id="function-host-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../widget/kit-layout-host.html">layout_host</a> *host() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The container that places the widgets of a measured size (<code>widget.h</code>, <code><a href="../widget/kit-layout-host.html">layout_host</a></code>); <code>nullptr</code>: they go at ImGui&#x27;s cursor. Containers set themselves and restore the previous host when they close.</p>

#### `icons` {#function-icons}

<div class="function-declaration" id="function-icons-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../icons/kit-icon-registry.html">icon_registry</a> &amp;icons() <span class="k">noexcept</span>;</code></pre></div>

<p>The icon registry, the built-in icons registered.</p>

<div class="function-declaration" id="function-icons-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../icons/kit-icon-registry.html">icon_registry</a> &amp;icons() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `link_exists` {#function-link-exists}

<div class="function-declaration" id="function-link-exists-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> link_exists(
    std::string_view target) <span class="k">const</span>;</code></pre></div>

<p>False for a file or folder that is gone. Without a check everything counts as there.</p>

#### `metrics` {#function-metrics}

<div class="function-declaration" id="function-metrics-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../paint/kit-text-metrics.html">text_metrics</a> &amp;metrics() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The text metrics widgets measure with: an injected one (<code>set_metrics</code>) or the typography&#x27;s.</p>

#### `picker` {#function-picker}

<div class="function-declaration" id="function-picker-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-path-picker.html">path_picker</a> &amp;picker() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The system&#x27;s picker the path fields ask (<code><a href="kit-path-picker.html">path_picker</a></code>); empty: none, &quot;...&quot; is disabled.</p>

#### `preview_look` {#function-preview-look}

<div class="function-declaration" id="function-preview-look-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a> preview_look() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The states widgets are drawn in on top of their own (<code><a href="../widget/kit-state-preview-scope.html">state_preview_scope</a></code>); <code>NONE</code> outside one.</p>

#### `record` {#function-record}

<div class="function-declaration" id="function-record-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../record/kit-frame-record.html">frame_record</a> &amp;record() <span class="k">noexcept</span>;</code></pre></div>

<p>The frame record of the widgets submitted since <code><a href="#function-begin-frame-1">begin_frame</a>()</code>.</p>

<div class="function-declaration" id="function-record-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../record/kit-frame-record.html">frame_record</a> &amp;record() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `refuse_drag` {#function-refuse-drag}

<div class="function-declaration" id="function-refuse-drag-1"><pre><code><span class="k">void</span> refuse_drag(
    std::string_view reason);</code></pre></div>

<p>Says why the target under the pointer does not take what is being dragged, in one short line; a target says it in every frame it refuses. The drag&#x27;s source shows it under the dragged name (<code>drag_refusal</code>).</p>

#### `release_splitter` {#function-release-splitter}

<div class="function-declaration" id="function-release-splitter-1"><pre><code><span class="k">void</span> release_splitter() <span class="k">noexcept</span>;</code></pre></div>

<p>Gives back the innermost splitter <code><a href="#function-acquire-splitter-1">acquire_splitter</a>()</code> handed out; it stays allocated for the next frame.</p>

#### `set_canary_enabled` {#function-set-canary-enabled}

<div class="function-declaration" id="function-set-canary-enabled-1"><pre><code><span class="k">void</span> set_canary_enabled(
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Turns the canary on or off (<code><a href="#function-canary-enabled-1">canary_enabled</a>()</code>).</p>

#### `set_host` {#function-set-host}

<div class="function-declaration" id="function-set-host-1"><pre><code><span class="k">void</span> set_host(
    <a href="../widget/kit-layout-host.html">layout_host</a> *host) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the container that places measured widgets (<code><a href="#function-host-1">host</a>()</code>); <code>nullptr</code>: ImGui&#x27;s cursor.</p>

#### `set_link_check` {#function-set-link-check}

<div class="function-declaration" id="function-set-link-check-1"><pre><code><span class="k">void</span> set_link_check(
    std::function&lt;<span class="k">bool</span>(std::string_view target)&gt; check);</code></pre></div>

<p>Sets how a text finds out whether the file or folder it names is still there.</p>

#### `set_metrics` {#function-set-metrics}

<div class="function-declaration" id="function-set-metrics-1"><pre><code><span class="k">void</span> set_metrics(
    <span class="k">const</span> <a href="../paint/kit-text-metrics.html">text_metrics</a> *metrics) <span class="k">noexcept</span>;</code></pre></div>

<p>Injects text metrics (tests, an embedder without fonts); <code>nullptr</code> restores the typography&#x27;s. The object must outlive its use.</p>

#### `set_picker` {#function-set-picker}

<div class="function-declaration" id="function-set-picker-1"><pre><code><span class="k">void</span> set_picker(
    <a href="kit-path-picker.html">path_picker</a> picker);</code></pre></div>

#### `set_preview_look` {#function-set-preview-look}

<div class="function-declaration" id="function-set-preview-look-1"><pre><code><span class="k">void</span> set_preview_look(
    <a href="../record.html#symbol-kit-item-state-flags">item_state_flags</a> look) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the states widgets are drawn in on top of their own (<code><a href="#function-preview-look-1">preview_look</a>()</code>); <code><a href="../widget/kit-state-preview-scope.html">state_preview_scope</a></code> calls it.</p>

#### `set_stock_style` {#function-set-stock-style}

<div class="function-declaration" id="function-set-stock-style-1"><pre><code><span class="k">void</span> set_stock_style(
    <a href="../kit-context.html#symbol-kit-stock-style">stock_style</a> style);</code></pre></div>

<p>Sets the style the <code>STOCK_WIDGET</code> colours take and, when a theme was applied and an ImGui context is current, rewrites its global style as <code><a href="#function-apply-theme-1">apply_theme</a>()</code> does (at the theme&#x27;s own scale), so only the colours change.</p>

#### `set_widths` {#function-set-widths}

<div class="function-declaration" id="function-set-widths-1"><pre><code><span class="k">void</span> set_widths(
    <span class="k">const</span> <a href="kit-width-store.html">width_store</a> &amp;store);</code></pre></div>

#### `splitter_depth` {#function-splitter-depth}

<div class="function-declaration" id="function-splitter-depth-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> splitter_depth() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many splitters are acquired now.</p>

#### `stock` {#function-stock}

<div class="function-declaration" id="function-stock-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../kit-context.html#symbol-kit-stock-style">stock_style</a> stock() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The style the <code>STOCK_WIDGET</code> colours take globally (<code>DEFAULT_STOCK_STYLE</code>: <code>CANARY</code> in Debug builds). Setting it rewrites the current ImGui context&#x27;s style when a theme was applied.</p>

#### `take_link` {#function-take-link}

<div class="function-declaration" id="function-take-link-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string take_link() <span class="k">noexcept</span>;</code></pre></div>

<p>What was clicked since the last call. Empty for nothing.</p>

#### `tokens` {#function-tokens}

<div class="function-declaration" id="function-tokens-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../tokens/kit-token-set.html">token_set</a> &amp;tokens() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tokens resolved by the last <code><a href="#function-apply-theme-1">apply_theme</a>()</code> (Midnight&#x27;s at 100 % before it).</p>

#### `tooltip_allowed` {#function-tooltip-allowed}

<div class="function-declaration" id="function-tooltip-allowed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> tooltip_allowed(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> item,
    <span class="k">bool</span> keyboard) <span class="k">const</span>;</code></pre></div>

<p>Whether the item <code>item</code> (an ImGui id) may show its tooltip now, by the tooltip rule (ImGui&#x27;s own delay and stationary pointer come on top). For the keyboard&#x27;s focus (<code>keyboard</code>: ImGui&#x27;s keyboard cursor shows, and ImGui shows the focused item&#x27;s tooltip rather than the hovered one&#x27;s), only an item a navigation key (an arrow, Tab, Home, End, Page Up or Down) moved the focus to, once it has rested there <code>KEYBOARD_TOOLTIP_DELAY</code>: never one a closing popup or menu gave the focus back to, or an opening window put it on, which covered what the user was reading (the real-window run). For the pointer, unless a popup or menu closed since the pointer last moved, or a mouse button is down or was since it last moved: one left resting on an item as its menu closed, or where a press left it, shows nothing until it moves. False without an ImGui context.</p>

#### `type` {#function-type}

<div class="function-declaration" id="function-type-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../kit-context.html">typography</a> &amp;type() <span class="k">noexcept</span>;</code></pre></div>

<p>The typography of the twelve type roles.</p>

<div class="function-declaration" id="function-type-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../kit-context.html">typography</a> &amp;type() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `ui_scale` {#function-ui-scale}

<div class="function-declaration" id="function-ui-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> ui_scale() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The UI scale the last <code><a href="#function-apply-theme-1">apply_theme</a>()</code> resolved the tokens at (1 before it).</p>

#### `widths` {#function-widths}

<div class="function-declaration" id="function-widths-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-width-store.html">width_store</a> &amp;widths() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where dragged widths are kept beyond the session (<code><a href="kit-width-store.html">width_store</a></code>); empty: nowhere.</p>

### Private

#### `note_tooltip_input` {#function-note-tooltip-input}

<div class="function-declaration" id="function-note-tooltip-input-1"><pre><code><span class="k">void</span> note_tooltip_input();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
