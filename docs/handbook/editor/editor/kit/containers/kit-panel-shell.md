---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::panel_shell
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API panel_shell final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> panel_shell(
    <a href="kit-panel-chrome.html">panel_chrome</a> &amp;chrome);</code></td><td>Starts a frame of the panel: the decoration is cleared (each frame publishes its own) and nothing is begun yet. The chrome must outlive the shell.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~panel_shell();</code></td><td>Ends what <code>begin()</code> opened: the content child, the footer under it, then the window (End is due whatever <code>begin()</code> returned).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mActionWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBegun</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChrome</code></td><td><code class="signature"><a href="kit-panel-chrome.html">panel_chrome</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChromeOn</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Close<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContentOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Floating<wbr>Size</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(FLOATING_<wbr>PANEL_<wbr>WIDTH,<wbr> FLOATING_<wbr>PANEL_<wbr>HEIGHT)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFlush</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooter</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFromTop</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOverlaid</code></td><td><code class="signature"><a href="../containers.html">ImGuiWindow</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOwnWindow</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrompt</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prompt<wbr>Content</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prompt<wbr>Height</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScrollable</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSideCorner</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSideOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSubject</code></td><td><code class="signature">std::optional&lt;<a href="../widget/kit-id-scope.html">id_scope</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mVisible</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWindow</code></td><td><code class="signature"><a href="../containers.html">ImGuiWindow</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin` {#function-begin}

<div class="function-declaration" id="function-begin-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> begin();</code></pre></div>

<p>Begins the panel&#x27;s window: with the dock chrome, under the name that spells the tab&#x27;s width (rebuilt only when the width changes, so a badge of the same width keeps it) in the chrome font and metrics, with the panel window class; a node whose tab bar a layout file hid gets it back. True when the window&#x27;s contents are visible: draw the body then, and nothing otherwise. Once per shell (asserts otherwise).</p>

#### `begin_content` {#function-begin-content}

<div class="function-declaration" id="function-begin-content-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> begin_content();</code></pre></div>

<p>Opens the scrolling child the rest of the body goes in, below what was submitted so far (the panel&#x27;s strips) and, when the panel shows a footer (<code><a href="#function-footer-1">footer</a>()</code> this frame or the last), above its height. Keyboard navigation crosses into it; a flush panel&#x27;s scrollbar lies over it (<code>set_flush</code>). True when its contents are visible; the shell ends it. Once per frame, after a visible <code><a href="#function-begin-1">begin</a>()</code>.</p>

<div class="function-declaration" id="function-begin-content-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> begin_content(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> bottomReserve);</code></pre></div>

<p>As <code><a href="#function-begin-content-1">begin_content</a>()</code>, keeping <code>bottomReserve</code> screen pixels free at the bottom of <code><a href="#function-body-1">body</a>()</code> for pinned actions. Draw them there first inside a <code><a href="../widget/kit-layout-guard.html">layout_guard</a></code>, then open the content after the guard ends. A footer goes above the actions. A non-positive or non-finite reserve keeps no space. Returns <code>false</code> when the actions leave no room for the scrolling child.</p>

#### `begin_side` {#function-begin-side}

<div class="function-declaration" id="function-begin-side-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> begin_side(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;padding);</code></pre></div>

<p>Opens the column at the left of a window of its own (<code>set_window</code>), <code>width</code> pixels at 100 % wide and as tall as the body, on sunken with a line2 at its right. It scrolls by itself and pads its contents by <code>padding</code> pixels at 100 %; what is submitted inside stacks without a gap. True when its contents are visible. Once per frame, after a visible <code><a href="#function-begin-1">begin</a>()</code> and before <code><a href="#function-begin-content-1">begin_content</a>()</code>; <code><a href="#function-end-side-1">end_side</a>()</code> closes it, also when this returned <code>false</code>.</p>

#### `body` {#function-body}

<div class="function-declaration" id="function-body-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> body() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>After <code><a href="#function-begin-1">begin</a>()</code>, the room the body has, before anything is laid out in it: under the bar&#x27;s line, inside the window&#x27;s padding. Also of a window whose tab is behind another one of its node, which has the node&#x27;s size: the room it will have once it shows. Empty for a window that is neither visible nor docked, whose size says nothing.</p>

#### `chrome` {#function-chrome}

<div class="function-declaration" id="function-chrome-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> chrome() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True after a <code><a href="#function-begin-1">begin</a>()</code> with the dock chrome.</p>

#### `close_requested` {#function-close-requested}

<div class="function-declaration" id="function-close-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> close_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>After <code><a href="#function-begin-1">begin</a>()</code>, <code>true</code> in the frame a window of its own (<code>set_window</code>) asks to be closed: its close button, or Escape while it has the keyboard, no popup is open and no field is being typed in.</p>

#### `content_from_top` {#function-content-from-top}

<div class="function-declaration" id="function-content-from-top-1"><pre><code><span class="k">void</span> content_from_top() <span class="k">noexcept</span>;</code></pre></div>

<p>Shows this frame&#x27;s content from its top, however far it was scrolled down: for a body that shows something else than in the last frame. Before <code><a href="#function-begin-content-1">begin_content</a>()</code>.</p>

#### `end_side` {#function-end-side}

<div class="function-declaration" id="function-end-side-1"><pre><code><span class="k">void</span> end_side();</code></pre></div>

<p>Ends the column <code><a href="#function-begin-side-1">begin_side</a>()</code> opened. The body goes on at its right.</p>

#### `footer` {#function-footer}

<div class="function-declaration" id="function-footer-1"><pre><code><span class="k">void</span> footer(
    std::string_view start,
    std::string_view end = {});</code></pre></div>

<p>The panel&#x27;s footer: 24 px with a 1 px line2 line above, padding 0 10, <code>start</code> at the left and <code>end</code> at the right in <code>CAPTION</code> faint, ellipsised. Drawn when the shell ends, under the content child (<code>begin_content</code>), so call it before <code><a href="#function-begin-content-1">begin_content</a>()</code> in the frame it first appears; the texts are copied.</p>

#### `header_action` {#function-header-action}

<div class="function-declaration" id="function-header-action-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> header_action(
    std::string_view key,
    std::string_view icon,
    std::string_view label);</code></pre></div>

<p>A header action: a 22 px icon button at the trailing edge of the panel&#x27;s bar (from the edge inwards in the order they are added, the first one outermost), its icon 12 px, <code>label</code> its accessible name and its tooltip (shown while the pointer rests on it, also when it is disabled). It is registered in the dock host&#x27;s tab bar after the bar&#x27;s own items, so it wins the hover over them, and painted with the decoration. Shown while the panel&#x27;s tab is the one its node shows; a panel without the dock chrome gets an icon button at the layout cursor instead (with the same tooltip), and a panel loose for its undock frame none. True in the frame it is pressed (never while disabled). After a visible <code><a href="#function-begin-1">begin</a>()</code>, before <code><a href="#function-begin-content-1">begin_content</a>()</code>; a key is unique within the panel.</p>

#### `header_checkbox` {#function-header-checkbox}

<div class="function-declaration" id="function-header-checkbox-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> header_checkbox(
    std::string_view key,
    std::string_view label,
    <span class="k">bool</span> checked);</code></pre></div>

<p>A dock bar checkbox. True on a press. Hidden without a bar.</p>

#### `header_dropdown` {#function-header-dropdown}

<div class="function-declaration" id="function-header-dropdown-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> header_dropdown(
    std::string_view key,
    std::string_view value,
    <span class="k">bool</span> open,
    <a href="../layout/kit-rect.html">rect</a> &amp;anchor);</code></pre></div>

<p>A field dropdown to the left of earlier header actions. Returns a press and gives the popup its anchor in window coordinates. An empty anchor means the tabs left no room for the dropdown.</p>

#### `prompt_room` {#function-prompt-room}

<div class="function-declaration" id="function-prompt-room-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/types.html#symbol-f32">f32</a> prompt_room();</code></pre></div>

<p>How tall the body of a prompt can be in the work area, in pixels, before its window scrolls.</p>

#### `set_badge` {#function-set-badge}

<div class="function-declaration" id="function-set-badge-1"><pre><code><span class="k">void</span> set_badge(
    std::string_view text,
    <a href="../tokens.html#symbol-kit-tone">tone</a> emphasis = tone::PERSIST);</code></pre></div>

<p>A badge pill after the title in a tone&#x27;s soft fill and text (&quot;&quot; for none): a count, such as the Persist panel&#x27;s pins. Before <code><a href="#function-begin-1">begin</a>()</code>.</p>

#### `set_floating_size` {#function-set-floating-size}

<div class="function-declaration" id="function-set-floating-size-1"><pre><code><span class="k">void</span> set_floating_size(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) <span class="k">noexcept</span>;</code></pre></div>

<p>The size, in pixels at 100 %, the panel&#x27;s window takes when it is first opened floating (no layout file places it): <code>FLOATING_PANEL_WIDTH</code> by <code>FLOATING_PANEL_HEIGHT</code> unless set, held to the work area and centred in it (<code>first_floating_place</code>). A window the caller already sized or placed this frame keeps that, and a window the layout knows keeps its place. Before <code><a href="#function-begin-1">begin</a>()</code>, as the decoration (it asserts after, and is ignored).</p>

#### `set_flush` {#function-set-flush}

<div class="function-declaration" id="function-set-flush-1"><pre><code><span class="k">void</span> set_flush(
    <span class="k">bool</span> flush) <span class="k">noexcept</span>;</code></pre></div>

<p>Begins the window without ImGui&#x27;s window padding, so the body (<code>begin_content</code>) spans the panel from edge to edge: a panel drawn with the kit alone, whose containers keep their own padding (the Inspector&#x27;s sections fill their headers across the panel). With the dock chrome the body starts under the 1 px line the chrome paints below the tab bar or header, as the window&#x27;s first row. A flush body&#x27;s scrollbar takes no gutter: it lies over the body&#x27;s right edge, in the padding its containers keep, its grab painted over them, as a tree view&#x27;s does, so the body keeps the panel&#x27;s whole width while it scrolls (a 340 px inspector&#x27;s rows keep their whole 211 px values slot, scrolled or not). The padding ImGui would add to unmigrated stock widgets stays for every other panel. Before <code><a href="#function-begin-1">begin</a>()</code>, as the decoration (it asserts after, and is ignored).</p>

#### `set_icon` {#function-set-icon}

<div class="function-declaration" id="function-set-icon-1"><pre><code><span class="k">void</span> set_icon(
    std::string_view icon,
    std::optional&lt;<a href="../tokens.html#symbol-kit-colour-token">colour_token</a>&gt; colour = {});</code></pre></div>

<p>The 12 px icon of the kit&#x27;s registry before the title (&quot;&quot; for none), drawn in <code>colour</code> or, without one, as the title is. Before <code><a href="#function-begin-1">begin</a>()</code> (this and the other decoration setters assert after it, and the call is ignored).</p>

#### `set_prompt` {#function-set-prompt}

<div class="function-declaration" id="function-set-prompt-1"><pre><code><span class="k">void</span> set_prompt(
    std::string_view content,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height = <span class="mi">0.0</span>f) <span class="k">noexcept</span>;</code></pre></div>

<p>A floating, non-dockable window with the width and insets of a prompt, inside the work area. Its body supplies the heading and actions and may change in place while a command runs: <code>content</code> names what it shows, and the window is centred again when that is another one. <code>height</code> is the body&#x27;s, in pixels. When only the body knows it (0), the window is hidden for the one frame that finds it out. The name lives until <code><a href="#function-begin-1">begin</a>()</code>.</p>

#### `set_scrollable` {#function-set-scrollable}

<div class="function-declaration" id="function-set-scrollable-1"><pre><code><span class="k">void</span> set_scrollable(
    <span class="k">bool</span> scrollable) <span class="k">noexcept</span>;</code></pre></div>

<p>False begins the window with neither a scrollbar nor wheel scrolling: a body that fills the panel to its edges and takes the wheel itself (the Scene view&#x27;s picture zooms its camera with it), where a rounding or an overlay past the edge must never scroll the window. Every other panel scrolls. Before <code><a href="#function-begin-1">begin</a>()</code>, as the decoration (it asserts after, and is ignored).</p>

#### `set_status_dot` {#function-set-status-dot}

<div class="function-declaration" id="function-set-status-dot-1"><pre><code><span class="k">void</span> set_status_dot(
    <span class="k">bool</span> shown) <span class="k">noexcept</span>;</code></pre></div>

<p>The 7 px connected dot in online after the title (the AI session while an agent is connected). Before <code><a href="#function-begin-1">begin</a>()</code>.</p>

#### `set_subject` {#function-set-subject}

<div class="function-declaration" id="function-set-subject-1"><pre><code><span class="k">void</span> set_subject(
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> subject);</code></pre></div>

<p>Gives the body, its content included, ids of its own for the thing it shows, such as one of several open prefabs: two of them share no scroll position, open row or edited field. An <code><a href="../widget/kit-id-scope.html">id_scope</a></code> around <code><a href="#function-begin-content-1">begin_content</a>()</code> would end inside the content child, so the shell holds this one. Once per frame, after a visible <code><a href="#function-begin-1">begin</a>()</code> and before anything of the body.</p>

#### `set_unsaved` {#function-set-unsaved}

<div class="function-declaration" id="function-set-unsaved-1"><pre><code><span class="k">void</span> set_unsaved(
    <span class="k">bool</span> unsaved) <span class="k">noexcept</span>;</code></pre></div>

<p>The 6 px unsaved dot in play after the title (a panel holding changes not saved yet). Before <code><a href="#function-begin-1">begin</a>()</code>.</p>

#### `set_window` {#function-set-window}

<div class="function-declaration" id="function-set-window-1"><pre><code><span class="k">void</span> set_window(
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;size) <span class="k">noexcept</span>;</code></pre></div>

<p>A window of its own instead of a panel: never docked and without a tab, <code>size</code> pixels at 100 % when it first opens, centred in the work area, then where the person puts it and as large as they make it (never under <code>OWN_WINDOW_LEAST</code>, never past the work area). No layout file keeps its place. <code><a href="#function-begin-1">begin</a>()</code> draws its header: <code>HEADER</code> high on head, the panel&#x27;s title, and a close button at its right, over a line2. The body below has no padding of its own: <code><a href="#function-begin-side-1">begin_side</a>()</code> opens its column at the left, <code><a href="#function-begin-content-1">begin_content</a>()</code> the page right of it. Without a kit context it stays an ordinary panel. Before <code><a href="#function-begin-1">begin</a>()</code>, as the decoration (it asserts after, and is ignored).</p>

#### `visible` {#function-visible}

<div class="function-declaration" id="function-visible-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> visible() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True after a <code><a href="#function-begin-1">begin</a>()</code> whose contents are visible.</p>

### Private

#### `action_bar` {#function-action-bar}

<div class="function-declaration" id="function-action-bar-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> action_bar(
    <a href="../layout/kit-rect.html">rect</a> &amp;bar) <span class="k">const</span>;</code></pre></div>

#### `decorating` {#function-decorating}

<div class="function-declaration" id="function-decorating-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> decorating() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the decoration may still be set (before <code><a href="#function-begin-1">begin</a>()</code>); asserts otherwise.</p>

#### `draw_footer` {#function-draw-footer}

<div class="function-declaration" id="function-draw-footer-1"><pre><code><span class="k">void</span> draw_footer();</code></pre></div>

#### `draw_window_header` {#function-draw-window-header}

<div class="function-declaration" id="function-draw-window-header-1"><pre><code><span class="k">void</span> draw_window_header();</code></pre></div>

#### `submit_action` {#function-submit-action}

<div class="function-declaration" id="function-submit-action-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> submit_action(
    std::string_view key,
    std::string_view icon,
    std::string_view label,
    std::optional&lt;<span class="k">bool</span>&gt; checked,
    <a href="../layout/kit-rect.html">rect</a> *anchor = nullptr,
    <span class="k">bool</span> open = false);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
