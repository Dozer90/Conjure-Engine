---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::panel_chrome
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API panel_chrome final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> panel_chrome(
    std::string_view title = {},
    std::string_view registryName = {});</code></td><td>The chrome of a panel titled <code>title</code>, registered as <code>registryName</code> (&quot;&quot; for a panel drawn on its own).</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~panel_chrome();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mActions</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="kit-header-action-state.html">header_<wbr>action_<wbr>state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCanUndock</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDecoration</code></td><td><code class="signature"><a href="kit-tab-decoration.html">tab_decoration</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDockNode</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterEnd</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterShown</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterStart</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKeysTaken</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Registry<wbr>Name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSpacerName</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTabMenuAt</code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tab<wbr>Menu<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTabWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTitle</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWindowId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWindowName</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `can_undock` {#function-can-undock}

<div class="function-declaration" id="function-can-undock-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_undock() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when, at the panel&#x27;s last begin, undocking (<code>dock_chrome::undock</code>) would take its window out of its node: docked in the dockspace, or in a floating node that holds other windows (as tabs or in a split). False for a panel alone in a floating node, a loose one and one that never began.</p>

#### `decoration` {#function-decoration}

<div class="function-declaration" id="function-decoration-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-tab-decoration.html">tab_decoration</a> &amp;decoration() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The decoration the current or last frame published.</p>

#### `dock_node` {#function-dock-node}

<div class="function-declaration" id="function-dock-node-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> dock_node() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui id of the dock node the panel&#x27;s window was docked in at its last begin (its tab, or its header when alone, in that node&#x27;s bar); 0 when it was not docked then (loose: a window of its own, or the one frame of an undock) or never began. Panels of one node share it.</p>

#### `frame` {#function-frame}

<div class="function-declaration" id="function-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u64">u64</a> frame() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui frame of the last begin (0 before the first).</p>

#### `header_actions` {#function-header-actions}

<div class="function-declaration" id="function-header-actions-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="kit-header-action-state.html">header_action_state</a>&gt; header_actions() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Every header action the panel has submitted; those of the frame that drew them have that frame&#x27;s number in <code>frame</code>.</p>

#### `registry_name` {#function-registry-name}

<div class="function-declaration" id="function-registry-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view registry_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `set_identity` {#function-set-identity}

<div class="function-declaration" id="function-set-identity-1"><pre><code><span class="k">void</span> set_identity(
    std::string_view title,
    std::string_view registryName);</code></pre></div>

<p>Sets the title and the registry name; the window name becomes the plain one (<code><a href="#function-window-name-1">window_name</a>()</code>) until the next begin with the dock chrome spells it.</p>

#### `spacer_name` {#function-spacer-name}

<div class="function-declaration" id="function-spacer-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> spacer_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the window name is spelt in the chrome&#x27;s spacers (the last begin had the dock chrome).</p>

#### `tab_menu_at` {#function-tab-menu-at}

<div class="function-declaration" id="function-tab-menu-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;tab_menu_at() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the right mouse button was released for the tab&#x27;s context menu, in screen pixels: where the menu opens. Meaningful while <code><a href="#function-tab-menu-requested-1">tab_menu_requested</a>()</code> is <code>true</code>.</p>

#### `tab_menu_requested` {#function-tab-menu-requested}

<div class="function-declaration" id="function-tab-menu-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> tab_menu_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True after a begin that saw the right mouse button released over the panel&#x27;s tab, its header, or its title bar while it is loose, with nothing above them: the tab&#x27;s context menu (Close, Close others, Undock, Reset layout) is asked for, and the workspace opens it. Also without the dock chrome, for a panel with a registry name (ImGui&#x27;s own tab or title bar then). Holds until the next begin.</p>

#### `tab_width` {#function-tab-width}

<div class="function-declaration" id="function-tab-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> tab_width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tab width the window name spells (<code><a href="#function-tab-width-1">tab_width</a>()</code> of the title and decoration); 0 while the name is the plain one.</p>

#### `title` {#function-title}

<div class="function-declaration" id="function-title-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view title() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `window_id` {#function-window-id}

<div class="function-declaration" id="function-window-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> window_id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui id of the window of the last begin (0 before the first).</p>

#### `window_name` {#function-window-name}

<div class="function-declaration" id="function-window-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view window_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui window name: with the dock chrome, spacers and &quot;###&lt;registry name&gt;&quot; (<code>spell_window_name</code>); without it, &quot;&lt;title&gt;###&lt;registry name&gt;&quot;, or the title while there is no registry name. ImGui identifies the window by the part from &quot;###&quot; on, so the layout file never sees the spacers.</p>

### Private

#### `use_plain_name` {#function-use-plain-name}

<div class="function-declaration" id="function-use-plain-name-1"><pre><code><span class="k">void</span> use_plain_name();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
