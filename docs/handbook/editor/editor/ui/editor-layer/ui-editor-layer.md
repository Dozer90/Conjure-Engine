---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [editor_layer.h](../editor-layer.md)

# ui::editor_layer
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/editor_layer.h` |
| Source File Path | `engine/src/editor/ui/editor_layer.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API editor_layer final : public engine::layer, public editor_ui_host
```

## Inheritance Hierarchy


[`engine::layer`](../../../../engine/engine/layer/layer.md) → `ui::editor_layer`

[`editor_ui_host`](../../editor-ui-host/editor-ui-host.md) → `ui::editor_layer`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> editor_layer(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~editor_layer() <span class="k">override</span>;</code></td><td>A layer destroyed while still the context&#x27;s UI host (attached, never detached) unregisters itself; the context must then still be alive, as it is whenever the engine detaches its layers first.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../../editor-context/editor-context.html">editor_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFramesDrawn</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Host<wbr>Registered</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../../kit/kit-context/kit-kit-context.html">kit::kit_context</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Consumer</code></td><td><code class="signature"><span class="k">const</span> <a href="../../editor-module-consumer/editor-module-consumer.html">editor_<wbr>module_<wbr>consumer</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mModuleIcons</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Icons<wbr>Changed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Records</code></td><td><code class="signature"><a href="../../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNumberPress</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProjectRoot</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Theme<wbr>Refresh<wbr>Pending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mThemes</code></td><td><code class="signature"><a href="../theme-applier/ui-theme-applier.html">theme_applier</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWorkspace</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace/ui-editor-workspace.html">editor_<wbr>workspace</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `frames_drawn` {#function-frames-drawn}

<div class="function-declaration" id="function-frames-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> frames_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `kit` {#function-kit}

<div class="function-declaration" id="function-kit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../kit/kit-context/kit-kit-context.html">kit::kit_context</a> &amp;kit() <span class="k">noexcept</span>;</code></pre></div>

<p>The widget kit&#x27;s context: tokens, typography, icons, the edit session and the frame record.</p>

<div class="function-declaration" id="function-kit-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../kit/kit-context/kit-kit-context.html">kit::kit_context</a> &amp;kit() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `module_icons` {#function-module-icons}

<div class="function-declaration" id="function-module-icons-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::vector&lt;std::string&gt; &amp;module_icons() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The module icons the layer added to its kit&#x27;s registry, in the consumer&#x27;s order.</p>

#### `number_captured` {#function-number-captured}

<div class="function-declaration" id="function-number-captured-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> number_captured() <span class="k">const</span> <span class="k">noexcept</span> <span class="k">override</span>;</code></pre></div>

<p>A number field owns the hidden pointer, so the Game panel must leave it to the editor.</p>

#### `on_attach` {#function-on-attach}

<div class="function-declaration" id="function-on-attach-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; on_attach(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext) <span class="k">override</span>;</code></pre></div>

<p>Creates the workspace and its default panels, points it at the project&#x27;s layout file, loads that file and applies the theme (colours, metrics and fonts) when an ImGui context exists (otherwise the first draw and the first frame end do) and registers the layer as the context&#x27;s UI host.</p>

#### `on_close_request` {#function-on-close-request}

<div class="function-declaration" id="function-on-close-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> on_close_request(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext) <span class="k">override</span>;</code></pre></div>

<p>The window was asked to close: <code>editor_workspace::request_close</code>. True (the window stays open) while an export runs, so the workspace asks Stop export / Keep going, or while the scene has unsaved changes, so it asks Save / Discard / Cancel, and quits after the answers that go on; <code>false</code> (the engine quits) otherwise and without a workspace.</p>

#### `on_detach` {#function-on-detach}

<div class="function-declaration" id="function-on-detach-1"><pre><code><span class="k">void</span> on_detach(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext) <span class="k">override</span>;</code></pre></div>

<p>Saves the layout (unless the context moved on to another project meanwhile), destroys the workspace, ends a theme preview and unregisters the UI host when it is still this layer.</p>

#### `on_event` {#function-on-event}

<div class="function-declaration" id="function-on-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> on_event(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext,
    <span class="k">const</span> <a href="../../../../engine/platform/event.html#symbol-event">platform::event</a> &amp;event) <span class="k">override</span>;</code></pre></div>

<p>Hands files dropped on the window to the workspace (<code>editor_workspace::drop_files</code>), whose Assets panel imports a drop on it. Consumes nothing: the panels read ImGui&#x27;s own input state.</p>

#### `on_frame_end` {#function-on-frame-end}

<div class="function-declaration" id="function-on-frame-end-1"><pre><code><span class="k">void</span> on_frame_end(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext) <span class="k">override</span>;</code></pre></div>

<p>Reloads the fonts when the shown theme&#x27;s fonts are not the loaded ones, or were loaded at another UI scale, framebuffer scale or texture limit (<code>theme_applier::fonts_due</code>; the ImGui frame is closed here).</p>

#### `on_imgui` {#function-on-imgui}

<div class="function-declaration" id="function-on-imgui-1"><pre><code><span class="k">void</span> on_imgui(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext) <span class="k">override</span>;</code></pre></div>

<p>Applies the theme&#x27;s colours and metrics when they are due (see the header comment), then draws the workspace. Nothing outside an ImGui frame.</p>

#### `on_update` {#function-on-update}

<div class="function-declaration" id="function-on-update-1"><pre><code><span class="k">void</span> on_update(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext) <span class="k">override</span>;</code></pre></div>

#### `request_layout_reset` {#function-request-layout-reset}

<div class="function-declaration" id="function-request-layout-reset-1"><pre><code><span class="k">void</span> request_layout_reset() <span class="k">override</span>;</code></pre></div>

<p><code><a href="../../editor-ui-host/editor-ui-host.html">editor_ui_host</a></code>: the workspace rebuilds the default layout at the start of its next draw, before the dockspace is submitted, and saves it.</p>

#### `request_theme_refresh` {#function-request-theme-refresh}

<div class="function-declaration" id="function-request-theme-refresh-1"><pre><code><span class="k">void</span> request_theme_refresh() <span class="k">override</span>;</code></pre></div>

<p><code><a href="../../editor-ui-host/editor-ui-host.html">editor_ui_host</a></code>: records that the active theme changed (<code><a href="#function-theme-refresh-pending-1">theme_refresh_pending</a>()</code>); the next <code>on_imgui</code> applies it before the workspace draws and clears the flag.</p>

#### `theme_refresh_pending` {#function-theme-refresh-pending}

<div class="function-declaration" id="function-theme-refresh-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> theme_refresh_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `themes` {#function-themes}

<div class="function-declaration" id="function-themes-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../theme-applier/ui-theme-applier.html">theme_applier</a> &amp;themes() <span class="k">noexcept</span>;</code></pre></div>

<p>The theme applier: the shown theme and the Theme editor&#x27;s preview.</p>

<div class="function-declaration" id="function-themes-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../theme-applier/ui-theme-applier.html">theme_applier</a> &amp;themes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `workspace` {#function-workspace}

<div class="function-declaration" id="function-workspace-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-workspace/ui-editor-workspace.html">editor_workspace</a> *workspace() <span class="k">noexcept</span>;</code></pre></div>

### Private

#### `release_module_icons` {#function-release-module-icons}

<div class="function-declaration" id="function-release-module-icons-1"><pre><code><span class="k">void</span> release_module_icons();</code></pre></div>

<p>Removes the module icons the layer added and stops listening to the consumer.</p>

#### `release_number_pointer` {#function-release-number-pointer}

<div class="function-declaration" id="function-release-number-pointer-1"><pre><code><span class="k">void</span> release_number_pointer(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext,
    <span class="k">bool</span> restore);</code></pre></div>

#### `sync_module_icons` {#function-sync-module-icons}

<div class="function-declaration" id="function-sync-module-icons-1"><pre><code><span class="k">void</span> sync_module_icons();</code></pre></div>

<p>Makes the module icons of the kit&#x27;s registry those of the loaded modules (see the header comment); a frame in which no module came or went does nothing.</p>

#### `unregister_host` {#function-unregister-host}

<div class="function-declaration" id="function-unregister-host-1"><pre><code><span class="k">void</span> unregister_host() <span class="k">noexcept</span>;</code></pre></div>

#### `update_number_pointer` {#function-update-number-pointer}

<div class="function-declaration" id="function-update-number-pointer-1"><pre><code><span class="k">void</span> update_number_pointer(
    <a href="../../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engineContext);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
