---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [console_panel.h](../console-panel.md)

# ui::console_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/console_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/console_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API console_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::console_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">console_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~console_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">CATEGORY_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"category"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CLEAR_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"clear"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CLEAR_<wbr>MESSAGE_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"clear_message"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CLEAR_<wbr>SEARCH_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"clear_search"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FOLLOW_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"follow"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">GROUP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"group"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LEVEL_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"level"</span></code></td><td>The keys of the panel&#x27;s kit widgets (tests and automation find them in the frame record): the level dropdown and its list, the narrow search button, the message and category fields (an edit&#x27;s id is <code>kit::field_id(MESSAGE_KEY)</code>), the wide message clear button, the narrow button that clears both, the Group duplicates and Auto-scroll checkboxes, the Clear button, the lines, and what stands in their place when the search finds none.</td></tr>
<tr><td>public</td><td><code class="signature">LEVEL_<wbr>LIST_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"level_list"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LINES_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"lines"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAutoScroll</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Category<wbr>Filter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MESSAGE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"message"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFocusSearch</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGoal</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="ui-console-goal.html">console_<wbr>goal</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGrouped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGroups</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../console-panel.html">groups</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Indexed<wbr>First</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Indexed<wbr>Through</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Level<wbr>Override</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLevels</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>CONSOLE_<wbr>LEVELS</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLine</code></td><td><code class="signature"><a href="../../../console-buffer/console-record.html">console_record</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLinesDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Matched<wbr>Category</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Matched<wbr>Grouped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Matched<wbr>Levels</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Matched<wbr>Message</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMatches</code></td><td><code class="signature">std::vector&lt;<a href="../../../../../engine/core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMatchStart</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Message<wbr>Filter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Newest<wbr>Seq<wbr>Shown</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNote</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSaveWarned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSearchOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSearchShown</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelected</code></td><td><code class="signature"><a href="ui-console-panel-row-id.html">row_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selected<wbr>Text</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTimeText</code></td><td><code class="signature">std::<wbr>array&lt;<wbr><span class="k">char</span>,<wbr> core::<wbr>LOG_<wbr>TIME_<wbr>LENGTH&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWide</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_MATCH_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_match"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SEARCH_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"search"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `auto_scroll` {#function-auto-scroll}

<div class="function-declaration" id="function-auto-scroll-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> auto_scroll() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the list keeps to its newest line (Auto-scroll).</p>

#### `category_filter` {#function-category-filter}

<div class="function-declaration" id="function-category-filter-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;category_filter() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The text the lines are filtered by (&quot;&quot; for every category): a line is listed when its category contains it, in any letter case (<code>console_query::categoryPart</code>).</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The tab&#x27;s badge: the console&#x27;s warnings and errors since the last clear (<code>console_buffer::warning_count</code>), in the play tone; none while there are none. The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the filter strip and the lines run across the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `lines_drawn` {#function-lines-drawn}

<div class="function-declaration" id="function-lines-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> lines_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The lines the last draw drew (the list&#x27;s visible rows).</p>

#### `lines_listed` {#function-lines-listed}

<div class="function-declaration" id="function-lines-listed-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> lines_listed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The lines the last draw listed: every line the ring holds that the filter matches.</p>

#### `message_filter` {#function-message-filter}

<div class="function-declaration" id="function-message-filter-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;message_filter() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The text searched for in the messages (&quot;&quot; for every message): a line is listed when its message contains it, in any letter case, and its category matches <code><a href="#function-category-filter-1">category_filter</a>()</code> too.</p>

#### `min_level` {#function-min-level}

<div class="function-declaration" id="function-min-level-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/log.html#symbol-log-level">core::log_level</a> min_level() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The lowest ticked level, <code>OFF</code> if none.</p>

#### `newest_seq_shown` {#function-newest-seq-shown}

<div class="function-declaration" id="function-newest-seq-shown-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> newest_seq_shown() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The sequence number of the newest record the last draw listed (0 when it listed none). The panel lists every matching record the ring holds, so this follows <code>console_buffer::last_seq()</code> for unfiltered logs.</p>

#### `set_category_filter` {#function-set-category-filter}

<div class="function-declaration" id="function-set-category-filter-1"><pre><code><span class="k">void</span> set_category_filter(
    std::string_view category);</code></pre></div>

<p>Sets the part of a category&#x27;s name the lines are filtered by; &quot;&quot; lists every category. A text opens the search.</p>

#### `set_message_filter` {#function-set-message-filter}

<div class="function-declaration" id="function-set-message-filter-1"><pre><code><span class="k">void</span> set_message_filter(
    std::string_view message);</code></pre></div>

<p>Sets the part of a message the lines are filtered by; &quot;&quot; lists every message. A text opens the search.</p>

#### `set_min_level` {#function-set-min-level}

<div class="function-declaration" id="function-set-min-level-1"><pre><code><span class="k">void</span> set_min_level(
    <a href="../../../../../engine/core/log.html#symbol-log-level">core::log_level</a> level) <span class="k">noexcept</span>;</code></pre></div>

<p>For this panel, select this level and all higher ones.</p>

#### `take_goal` {#function-take-goal}

<div class="function-declaration" id="function-take-goal-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="ui-console-goal.html">console_goal</a>&gt; take_goal() <span class="k">noexcept</span>;</code></pre></div>

<p>What the last double click leads to, once. The workspace takes it after its panels drew and shows it in the Scene view and the Inspector, or in Assets.</p>

### Private

#### `draw_search` {#function-draw-search}

<div class="function-declaration" id="function-draw-search-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> draw_search(
    <a href="../../../kit/containers/kit-toolbar-strip.html">kit::toolbar_strip</a> &amp;strip,
    <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> controlsWidth);</code></pre></div>

#### `draw_strip` {#function-draw-strip}

<div class="function-declaration" id="function-draw-strip-1"><pre><code><span class="k">void</span> draw_strip(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `follow_line` {#function-follow-line}

<div class="function-declaration" id="function-follow-line-1"><pre><code><span class="k">void</span> follow_line(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `open_search` {#function-open-search}

<div class="function-declaration" id="function-open-search-1"><pre><code><span class="k">void</span> open_search(
    <span class="k">bool</span> open);</code></pre></div>

#### `refresh_matches` {#function-refresh-matches}

<div class="function-declaration" id="function-refresh-matches-1"><pre><code><span class="k">void</span> refresh_matches(
    <span class="k">const</span> <a href="../../../console-buffer/console-buffer.html">console_buffer</a> &amp;console);</code></pre></div>

#### `save_choice` {#function-save-choice}

<div class="function-declaration" id="function-save-choice-1"><pre><code><span class="k">void</span> save_choice(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> levelBit);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
