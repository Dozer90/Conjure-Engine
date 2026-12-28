---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [editor_panel.h](../editor-panel.md)

# ui::editor_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/editor_panel.h` |
| Source File Path | `engine/src/editor/ui/editor_panel.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API editor_panel
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> editor_panel(
    std::string title,
    <span class="k">bool</span> open = true);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~editor_panel();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mChrome</code></td><td><code class="signature"><a href="../../kit/containers/kit-panel-chrome.html">kit::panel_chrome</a></code></td><td>—</td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLocalPicker</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-panel.html">asset_<wbr>picker</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Shared<wbr>Picker</code></td><td><code class="signature"><a href="../editor-panel.html">asset_picker</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `chrome` {#function-chrome}

<div class="function-declaration" id="function-chrome-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../kit/containers/kit-panel-chrome.html">kit::panel_chrome</a> &amp;chrome() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the dock chrome keeps of the panel: its window name, the decoration and header actions of the last frame, the window it was drawn in, and whether its tab asked for its context menu.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> decorate(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell);</code></pre></div>

<p>Publishes the rest of the tab&#x27;s decoration through <code>shell</code> (<code>set_badge</code>, <code>set_status_dot</code>, <code>set_unsaved</code>). Called every frame while open, before the window begins and whether or not its tab is the one its node shows, so a tab behind another stays current and the tab&#x27;s width follows from the next frame. The default publishes nothing.</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">void</span> draw(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Draws one frame of the panel through a <code><a href="../../kit/containers/kit-panel-shell.html">kit::panel_shell</a></code>: the icon and <code><a href="#function-decorate-1">decorate</a>()</code> publish the tab&#x27;s decoration, the shell begins the window (no close button: the Window menu and the tab&#x27;s context menu close panels), <code><a href="#function-draw-contents-1">draw_contents</a>()</code> runs while the contents are visible and <code><a href="#function-skip-contents-1">skip_contents</a>()</code> while they are not, and the shell ends the window. In a window of its own (<code>kit::panel_shell::set_window</code>) the close button and Escape close the panel, which keeps what it holds. Does nothing while closed or outside an ImGui frame.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> draw_contents(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) = <span class="mi">0</span>;</code></pre></div>

<p>The body between the window&#x27;s begin and end, while its contents are visible. <code>shell</code> adds header actions, the scrolling content child and the footer. Every panel draws its body here.</p>

#### `icon` {#function-icon}

<div class="function-declaration" id="function-icon-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> std::string_view icon() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The 12 px icon of the kit&#x27;s registry the panel&#x27;s tab shows before its title (&quot;<code>action.add</code>&quot;); &quot;&quot; for none, the default.</p>

#### `is_open` {#function-is-open}

<div class="function-declaration" id="function-is-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `registry_name` {#function-registry-name}

<div class="function-declaration" id="function-registry-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view registry_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The name the panel is registered under (&quot;viewport&quot;), &quot;&quot; until the workspace sets it.</p>

#### `set_open` {#function-set-open}

<div class="function-declaration" id="function-set-open-1"><pre><code><span class="k">void</span> set_open(
    <span class="k">bool</span> open) <span class="k">noexcept</span>;</code></pre></div>

#### `set_registry_name` {#function-set-registry-name}

<div class="function-declaration" id="function-set-registry-name-1"><pre><code><span class="k">void</span> set_registry_name(
    std::string_view name);</code></pre></div>

<p>Gives the panel its registry name, which becomes the identity of its window (the workspace calls it when it instantiates the panel). An empty name makes the window the title again.</p>

#### `skip_contents` {#function-skip-contents}

<div class="function-declaration" id="function-skip-contents-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> skip_contents(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell);</code></pre></div>

<p>Runs instead of <code><a href="#function-draw-contents-1">draw_contents</a>()</code> in a frame that shows none of the body: the panel&#x27;s tab is behind another one, or its window is clipped away. Nothing may be drawn here; <code>shell</code> tells the room the body would have (<code>panel_shell::body</code>). The default does nothing.</p>

#### `title` {#function-title}

<div class="function-declaration" id="function-title-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view title() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> update(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Called once per frame before drawing, open or not (caches, polling).</p>

#### `window_name` {#function-window-name}

<div class="function-declaration" id="function-window-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view window_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui window name: &quot;&lt;spacers&gt;###&lt;registry name&gt;&quot; once drawn with the dock chrome, before that (and without it) &quot;&lt;title&gt;###&lt;registry name&gt;&quot;, or the title while the panel has no registry name.</p>

#### `window_name_for` {#function-window-name-for}

<div class="function-declaration" id="function-window-name-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string window_name_for(
    std::string_view title,
    std::string_view registryName);</code></pre></div>

<p>The ImGui window name of a panel without the dock chrome: &quot;&lt;title&gt;###&lt;<code>registryName</code>&gt;&quot; (&quot;Scene###viewport&quot;), or the title alone when <code>registryName</code> is empty. ImGui identifies the window by the part from &quot;###&quot; on, so &quot;###viewport&quot; finds it whatever the name.</p>

### Protected

#### `asset_fields` {#function-asset-fields}

<div class="function-declaration" id="function-asset-fields-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-panel.html">asset_picker</a> &amp;asset_fields(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The workspace&#x27;s shared asset choices and previews, private to this panel when drawn on its own.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
