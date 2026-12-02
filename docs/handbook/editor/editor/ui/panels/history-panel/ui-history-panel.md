---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [history_panel.h](../history-panel.md)

# ui::history_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/history_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/history_panel.cpp` |
| API ↗ | [The editor](../../../../../../api/editor/index.md), [The workspace UI](../../../../../../api/editor/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API history_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::history_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">history_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~history_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">CLEAR_<wbr>FROZEN_<wbr>HINT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Frozen while playing: Clear works again after Stop"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CLEAR_HINT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Forgets every entry: nothing can be undone or redone after it"</span></code></td><td>Clear&#x27;s tooltip, and its tooltip while play freezes the stack (it is disabled then: <code>history.clear</code> is refused in play, as undo and redo are).</td></tr>
<tr><td>public</td><td><code class="signature">CLEAR_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"clear"</span></code></td><td>The keys of the panel&#x27;s kit widgets (tests and automation find them in the frame record): the tool strip&#x27;s Clear, the list of entries and the empty state.</td></tr>
<tr><td>public</td><td><code class="signature">EMPTY_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_entries"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ENTRIES_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"entries"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FROZEN_HINT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Frozen while playing: the history steps again after Stop"</span></code></td><td>The tooltip of a row while play freezes the stack: why its click sends nothing.</td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drawn<wbr>Since<wbr>Update</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Entries<wbr>Drawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterEnd</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterStart</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHint</code></td><td><code class="signature">std::array&lt;<span class="k">char</span>, <span class="mi">160</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Reveal<wbr>Frames</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevealRow</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">kit::NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Shown<wbr>Last<wbr>Frame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Shown<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSource</code></td><td><code class="signature">std::array&lt;<span class="k">char</span>, <span class="mi">32</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REVEAL_<wbr>FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">3</span></code></td><td>How many frames of a list that draws the current entry&#x27;s row it is scrolled to after it came into view or the stack moved: a list that has just appeared does not know its height yet, and a docked window&#x27;s first frame draws nothing (as the Hierarchy&#x27;s reveal, <code>hierarchy_panel::REVEAL_FRAMES</code>).</td></tr>
<tr><td>public</td><td><code class="signature">START_HINT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Before every entry: a click undoes all those applied"</span></code></td><td>The leading row&#x27;s tooltip while the stack is not frozen.</td></tr>
<tr><td>public</td><td><code class="signature">START_LABEL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Start"</span></code></td><td>The leading row&#x27;s label, the state before every entry.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the strip and the rows run across the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `entries_drawn` {#function-entries-drawn}

<div class="function-declaration" id="function-entries-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> entries_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rows the last draw drew (the list&#x27;s visible entries).</p>

#### `rewind` {#function-rewind}

<div class="function-declaration" id="function-rewind-1"><pre><code><span class="k">bool</span> rewind(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Undoes every entry applied, one <code>history.undo</code> with the cursor&#x27;s count: what a click on the leading Start row sends. Nothing while none is applied or the stack is frozen. Returns whether a command was sent.</p>

#### `source_text` {#function-source-text}

<div class="function-declaration" id="function-source-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view source_text(
    <a href="../../../undo-stack.html#symbol-undo-source">undo_source</a> source,
    <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    std::span&lt;<span class="k">char</span>&gt; buffer) <span class="k">noexcept</span>;</code></pre></div>

<p>Who made an entry, as a row shows it: &quot;Editor&quot; for the editor&#x27;s own UI, &quot;Agent N&quot; for an agent, &quot;Client N&quot; for another client, from the kind the stack told as the entry was pushed (<code>undo_entry::source</code>) and the entry&#x27;s client id. Written into <code>buffer</code> (at least 24 bytes), whose part written is returned.</p>

#### `step_to` {#function-step-to}

<div class="function-declaration" id="function-step-to-1"><pre><code><span class="k">bool</span> step_to(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Steps the undo stack so the entry at <code>index</code> (oldest first) is the last one applied: <code>history.undo</code> with the count of entries after it that are applied, or <code>history.redo</code> with the count up to it that are not. What a click on a row sends; public so tests and tools drive it. Nothing for the entry already last applied, an index past the entries, or while the stack is frozen. Returns whether a command was sent.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Notes whether the list drew in the frame before (a list drawn again after a frame without it reveals the current entry).</p>

### Private

#### `entry_hint` {#function-entry-hint}

<div class="function-declaration" id="function-entry-hint-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view entry_hint(
    <span class="k">const</span> <a href="../../../undo-stack/undo-entry.html">undo_entry</a> &amp;entry,
    <span class="k">bool</span> frozen);</code></pre></div>

<p>An entry&#x27;s tooltip, written into <code>mHint</code>: how many commands it undoes and redoes and its size (&quot;1 undo command, 2 redo commands, 340 bytes&quot;), and on a line of its own <code>FROZEN_HINT</code> while <code>frozen</code>.</p>

#### `update_footer` {#function-update-footer}

<div class="function-declaration" id="function-update-footer-1"><pre><code><span class="k">void</span> update_footer(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
