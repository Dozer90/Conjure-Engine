---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [gizmo_controller.h](../gizmo-controller.md)

# ui::gizmo_controller
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/gizmo_controller.h` |
| Source File Path | `engine/src/editor/ui/gizmo_controller.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API gizmo_controller
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">gizmo_controller();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~gizmo_controller();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">m<wbr>Await<wbr>Release</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragged</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-gizmo-controller-dragged-entity.html">dragged_<wbr>entity</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragging</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragMoment</code></td><td><code class="signature"><a href="../../protocol/protocol-message/scene-moment.html">scene_moment</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drag<wbr>Operation</code></td><td><code class="signature"><a href="../gizmo-controller.html#symbol-ui-gizmo-operation">gizmo_operation</a></code></td><td><code class="signature">gizmo_<wbr>operation::<wbr>TRANSLATE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragSession</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLitAxis</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../gizmo-controller.html#symbol-ui-gizmo-axis">gizmo_<wbr>axis</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLitScale</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../gizmo-controller.html#symbol-ui-scale-handle">scale_<wbr>handle</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Manipulations</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOperation</code></td><td><code class="signature"><a href="../gizmo-controller.html#symbol-ui-gizmo-operation">gizmo_operation</a></code></td><td><code class="signature">gizmo_<wbr>operation::<wbr>TRANSLATE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOverHandle</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOverRing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPivot</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRings</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../gizmo-controller.html">rotate_<wbr>rings</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScales</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../gizmo-controller.html">scale_<wbr>handles</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Snap<wbr>Rotate<wbr>Degrees</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">15.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSnapScale</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.1</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Snap<wbr>Translate</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.5</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSpace</code></td><td><code class="signature"><a href="../gizmo-controller.html#symbol-ui-gizmo-space">gizmo_space</a></code></td><td><code class="signature">gizmo_<wbr>space::<wbr>WORLD</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUseSnap</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `active_operation` {#function-active-operation}

<div class="function-declaration" id="function-active-operation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gizmo-controller.html#symbol-ui-gizmo-operation">gizmo_operation</a> active_operation() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tool the gizmo draws and edits with: the open drag&#x27;s, else the one chosen.</p>

#### `apply_delta` {#function-apply-delta}

<div class="function-declaration" id="function-apply-delta-1"><pre><code><span class="k">void</span> apply_delta(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a> &amp;deltaWorld);</code></pre></div>

<p>Applies a delta matrix to the selection as if the gizmo produced it (tests, keyboard nudges): begins the drag when none is open.</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">bool</span> draw(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rectMin,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rectSize,
    <span class="k">bool</span> navigating = false,
    <span class="k">bool</span> covered = false);</code></pre></div>

<p>Draws the gizmo for the current selection inside the viewport rectangle and applies the user&#x27;s manipulation. Call once per frame between <code>ImGui::Begin</code> and End of the viewport window. Returns <code>true</code> in a frame that moved the selection (ImGuizmo reported a manipulation, or a drag&#x27;s delta was applied). While <code>SELECT</code> is the active operation it draws nothing, reports no hover and starts no drag; a drag begun with another tool before <code>SELECT</code> was chosen finishes with that tool. While <code>covered</code>, something drawn over the handles has the pointer: they neither light nor take the press.</p>

#### `end_drag` {#function-end-drag}

<div class="function-declaration" id="function-end-drag-1"><pre><code><span class="k">void</span> end_drag(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Ends an open drag and its undo transaction (the release does it in <code><a href="#function-draw-1">draw</a>()</code>). When the left mouse button is still down, the drag was cut short (the viewport was hidden, the selection went away): <code><a href="#function-draw-1">draw</a>()</code> then shows no gizmo until the button is released, so the press that belonged to the ended drag cannot start another one.</p>

#### `highlight` {#function-highlight}

<div class="function-declaration" id="function-highlight-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../theme-applier.html#symbol-ui-gizmo-highlight">gizmo_highlight</a> highlight(
    <span class="k">const</span> <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

<p>The role the gizmo highlights its handles with (<code><a href="../theme-applier/ui-theme-applier.html">theme_applier</a>.h</code>): <code>ACCENT</code> while editing; while playing or paused <code>PERSIST</code> when every entity the gizmo moves has an entity pin of its own (stopping keeps the drag), <code>PLAY</code> otherwise, a field, component or ancestor pin included (stopping keeps only what those pins cover). <code><a href="#function-draw-1">draw</a>()</code> colours ImGuizmo with it before every draw.</p>

#### `is_dragging` {#function-is-dragging}

<div class="function-declaration" id="function-is-dragging-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_dragging() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_over` {#function-is-over}

<div class="function-declaration" id="function-is-over-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_over() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last <code><a href="#function-draw-1">draw</a>()</code> showed the gizmo and the mouse was over one of its handles (the previous frame&#x27;s hotspot, as ImGuizmo reports it) or a drag is in progress. False after a <code><a href="#function-draw-1">draw</a>()</code> that showed no gizmo (no frame, no scene, an empty selection, or a cut-short drag whose button is still down), so the viewport can pick again.</p>

#### `lit_axis` {#function-lit-axis}

<div class="function-declaration" id="function-lit-axis-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../gizmo-controller.html#symbol-ui-gizmo-axis">gizmo_axis</a>&gt; &amp;lit_axis() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The axis whose handle the last <code><a href="#function-draw-1">draw</a>()</code> lit in its hover colour (<code>gizmo_hover_colour</code>): in an edit, the axis handle (or the plane across that axis) ImGuizmo found under the pointer or dragged in its frame before. Nullopt when that was no axis handle, while playing or paused, and after a <code><a href="#function-draw-1">draw</a>()</code> that showed no gizmo.</p>

#### `lit_scale` {#function-lit-scale}

<div class="function-declaration" id="function-lit-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../gizmo-controller.html#symbol-ui-scale-handle">scale_handle</a>&gt; &amp;lit_scale() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The Scale tool&#x27;s handle under the pointer or held in the last <code><a href="#function-draw-1">draw</a>()</code>, in an edit and in play.</p>

#### `manipulation_count` {#function-manipulation-count}

<div class="function-declaration" id="function-manipulation-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> manipulation_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `operation` {#function-operation}

<div class="function-declaration" id="function-operation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gizmo-controller.html#symbol-ui-gizmo-operation">gizmo_operation</a> operation() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tool chosen; the one an open drag uses is <code><a href="#function-active-operation-1">active_operation</a>()</code>.</p>

#### `pivot_position` {#function-pivot-position}

<div class="function-declaration" id="function-pivot-position-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt; pivot_position() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>World centre of the handles, including the shared pivot of a multiple selection. Other Scene tools leave the gizmo&#x27;s centre clear even when their own object is away from that pivot.</p>

#### `set_operation` {#function-set-operation}

<div class="function-declaration" id="function-set-operation-1"><pre><code><span class="k">void</span> set_operation(
    <a href="../gizmo-controller.html#symbol-ui-gizmo-operation">gizmo_operation</a> operation) <span class="k">noexcept</span>;</code></pre></div>

<p>Chooses the tool. An open drag keeps the tool it began with until it ends: ImGuizmo finishes a drag only in the handler of its own operation, so switching mid-drag would leave it open (and its undo transaction with it) and make the entity jump when the tool came back.</p>

#### `set_snap` {#function-set-snap}

<div class="function-declaration" id="function-set-snap-1"><pre><code><span class="k">void</span> set_snap(
    <span class="k">bool</span> enabled,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> translate,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> rotateDegrees,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> scale) <span class="k">noexcept</span>;</code></pre></div>

<p>Snapping and its steps: world units for translate (and universal&#x27;s arrows and scale handles), degrees for rotate (and universal&#x27;s rings), a factor for scale. The defaults are 0.5, 15 and 0.1 with snapping off; the workspace toolbar&#x27;s Snap toggle and step field drive it. Ctrl, held during a drag, turns it round for that long.</p>

#### `set_space` {#function-set-space}

<div class="function-declaration" id="function-set-space-1"><pre><code><span class="k">void</span> set_space(
    <a href="../gizmo-controller.html#symbol-ui-gizmo-space">gizmo_space</a> space) <span class="k">noexcept</span>;</code></pre></div>

#### `snap_enabled` {#function-snap-enabled}

<div class="function-declaration" id="function-snap-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> snap_enabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `snap_rotate_degrees` {#function-snap-rotate-degrees}

<div class="function-declaration" id="function-snap-rotate-degrees-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> snap_rotate_degrees() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `snap_scale` {#function-snap-scale}

<div class="function-declaration" id="function-snap-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> snap_scale() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `snap_translate` {#function-snap-translate}

<div class="function-declaration" id="function-snap-translate-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> snap_translate() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `space` {#function-space}

<div class="function-declaration" id="function-space-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gizmo-controller.html#symbol-ui-gizmo-space">gizmo_space</a> space() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

### Private

#### `apply_axis_style` {#function-apply-axis-style}

<div class="function-declaration" id="function-apply-axis-style-1"><pre><code><span class="k">void</span> apply_axis_style(
    <a href="../theme-applier.html#symbol-ui-gizmo-highlight">gizmo_highlight</a> highlight,
    <span class="k">bool</span> wasOver);</code></pre></div>

#### `begin_drag` {#function-begin-drag}

<div class="function-declaration" id="function-begin-drag-1"><pre><code><span class="k">void</span> begin_drag(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_rings` {#function-draw-rings}

<div class="function-declaration" id="function-draw-rings-1"><pre><code><span class="k">void</span> draw_rings(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rectMin,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rectSize,
    <a href="../theme-applier.html#symbol-ui-gizmo-highlight">gizmo_highlight</a> highlight,
    std::optional&lt;<a href="../gizmo-controller.html#symbol-ui-ring-handle">ring_handle</a>&gt; over);</code></pre></div>

#### `draw_scale_handles` {#function-draw-scale-handles}

<div class="function-declaration" id="function-draw-scale-handles-1"><pre><code><span class="k">void</span> draw_scale_handles(
    <span class="k">const</span> <a href="../gizmo-controller.html">handle_view</a> &amp;view,
    <a href="../theme-applier.html#symbol-ui-gizmo-highlight">gizmo_highlight</a> highlight);</code></pre></div>

#### `gather_selection` {#function-gather-selection}

<div class="function-declaration" id="function-gather-selection-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> gather_selection(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `use_scale_handles` {#function-use-scale-handles}

<div class="function-declaration" id="function-use-scale-handles-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/math/glm-types.html#symbol-mat4">math::mat4</a> use_scale_handles(
    <span class="k">const</span> <a href="../gizmo-controller.html">handle_view</a> &amp;view,
    <a href="../theme-applier.html#symbol-ui-gizmo-highlight">gizmo_highlight</a> highlight,
    <span class="k">bool</span> locked,
    <span class="k">bool</span> snapping,
    <span class="k">bool</span> reachable,
    <span class="k">bool</span> pressed);</code></pre></div>

<p>Finds, takes, and draws the Scale tool&#x27;s handles; returns what the drag scales the selection by since the last frame.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
