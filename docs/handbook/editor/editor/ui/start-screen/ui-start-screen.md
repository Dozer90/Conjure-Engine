---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [start_screen.h](../start-screen.md)

# ui::start_screen
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/start_screen.h` |
| Source File Path | `engine/src/editor/ui/start_screen.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API start_screen final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">start_screen();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~start_screen();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">CREATE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"create_project"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EXAMPLES_<wbr>TAB_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"examples_tab"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChosen</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntries</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-start-screen-entry.html">start_<wbr>screen_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MENU_<wbr>OPEN_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"open"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MENU_<wbr>REMOVE_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"remove"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MENU_<wbr>SHOW_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"show_in_folder"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExamples</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../start-screen.html">example_<wbr>projects</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFiles</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../start-screen.html">project_<wbr>flow::<wbr>recent_<wbr>files</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIcons</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../start-screen.html">recent_<wbr>icons</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mListed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mListedFrom</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../user-settings/recent-project.html">recent_<wbr>project</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNewProblem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNewProject</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../start-screen.html">new_<wbr>project_<wbr>form</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpenProblem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPickerHint</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Picker<wbr>Reason</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPointed</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Recent<wbr>Problem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStarted</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Startup<wbr>Problem<wbr>Taken</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTab</code></td><td><code class="signature"><a href="../start-screen.html#symbol-ui-start-screen-tab">tab</a></code></td><td><code class="signature">tab::RECENT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWordmark</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../start-screen.html">kit::<wbr>wordmark</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NEW_<wbr>FOLDER_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"folder"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NEW_NAME_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"name"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NEW_TAB_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"new_tab"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">OPEN_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"open_project"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">RECENT_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"recent_menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">RECENT_<wbr>ROW_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"recent"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">RECENT_<wbr>TAB_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"recent_tab"</span></code></td><td>The kit keys of the screen&#x27;s widgets, as the frame record lists them (a field&#x27;s key is its hidden label, &quot;##name&quot;). A recent project&#x27;s row is <code>RECENT_ROW_KEY</code> and its context menu <code>RECENT_MENU_KEY</code> under the id scope of its index (<code><a href="../../kit/widget/kit-id-scope.html">kit::id_scope</a></code>), and the menu&#x27;s items follow.</td></tr>
<tr><td>public</td><td><code class="signature">WINDOW_NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"Start###conjure_<wbr>start_<wbr>screen"</span></code></td><td>The ImGui window name of the screen.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `create_project` {#function-create-project}

<div class="function-declaration" id="function-create-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; create_project(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view parentFolder,
    std::string_view name);</code></pre></div>

<p>What Create does: checks the name and the folder to create the project in, sends <code>project.create</code> for &lt;<code>parentFolder</code>&gt;/&lt;name&gt; and the template chosen on the screen (Simple until one was), then <code>project.open</code>. On failure the sentence is kept (<code><a href="#function-new-problem-1">new_problem</a>()</code>) and the error returned: <code>INVALID_ARGUMENT</code>, <code>NOT_FOUND</code> or <code>ALREADY_EXISTS</code> from the check, or the failing command&#x27;s error.</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">void</span> draw(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Draws the screen over the main viewport&#x27;s work area (below the menu bar). Does nothing outside an ImGui frame. The first draw in a frame takes the host&#x27;s startup problem (why --project could not be opened) as the Open problem, so the screen says it until the next Open attempt, and starts on New Project when there is no recent one. The first draw after a question about renaming an old project takes the problem again (why the rename failed). Drawing needs a current kit context, without which nothing is drawn.</p>

#### `entries` {#function-entries}

<div class="function-declaration" id="function-entries-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="ui-start-screen-entry.html">start_screen_entry</a>&gt; entries() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The recent projects as listed (<code><a href="#function-refresh-1">refresh</a>()</code>, <code><a href="#function-follow-recent-1">follow_recent</a>()</code> or the last <code><a href="#function-draw-1">draw</a>()</code>).</p>

#### `follow_recent` {#function-follow-recent}

<div class="function-declaration" id="function-follow-recent-1"><pre><code><span class="k">void</span> follow_recent(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> opens);</code></pre></div>

<p>Brings <code><a href="#function-entries-1">entries</a>()</code> up to date for a list outside this screen (File &gt; Recent projects), each frame that list is drawn. <code>opens</code> in its first frame asks the disk again. What was known stays until the answers come.</p>

#### `new_problem` {#function-new-problem}

<div class="function-declaration" id="function-new-problem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;new_problem() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `open_problem` {#function-open-problem}

<div class="function-declaration" id="function-open-problem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;open_problem() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The last problem of Open, New and the recent list (&quot;&quot; when the last attempt worked). Opening a project one way takes back what the other way said.</p>

#### `open_project` {#function-open-project}

<div class="function-declaration" id="function-open-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; open_project(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view folder);</code></pre></div>

<p>What Open Project... does with the file it was given: checks the path (a project&#x27;s folder, or its .cnjr file; quotes around it are dropped) and sends <code>project.open</code>. On failure the sentence for the user is kept (<code><a href="#function-open-problem-1">open_problem</a>()</code>) and the error returned: <code>INVALID_ARGUMENT</code> or <code>NOT_FOUND</code> from the check, or the command&#x27;s error.</p>

#### `open_recent` {#function-open-recent}

<div class="function-declaration" id="function-open-recent-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; open_recent(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Opens the recent project at <code>index</code> of <code><a href="#function-entries-1">entries</a>()</code> as <code><a href="#function-open-project-1">open_project</a>()</code> does. <code>OUT_OF_RANGE</code> for an index past the list; <code>NOT_FOUND</code>, and the problem kept (<code><a href="#function-recent-problem-1">recent_problem</a>()</code>), for a project that is missing.</p>

#### `recent_problem` {#function-recent-problem}

<div class="function-declaration" id="function-recent-problem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;recent_problem() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `refresh` {#function-refresh}

<div class="function-declaration" id="function-refresh-1"><pre><code><span class="k">void</span> refresh(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Rebuilds the list from the context&#x27;s recent projects and checks again which folders still hold a project. The next <code><a href="#function-draw-1">draw</a>()</code> also does it by itself when the recent projects changed or one was asked for (opened, or shown in its folder); the disk is read only then, never every frame. A job reads it. The call waits a moment for the answers, and a drive that takes longer fills its entries in at a later <code><a href="#function-draw-1">draw</a>()</code>. The projects&#x27; own icons are read again too, each when its row is drawn.</p>

#### `remove_recent` {#function-remove-recent}

<div class="function-declaration" id="function-remove-recent-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; remove_recent(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> std::filesystem::path &amp;root);</code></pre></div>

<p>Removes a project from the recent list: from the context&#x27;s settings and, when the editor has a user configuration folder, from <code>editor_settings.json</code> (a read-modify-write, <code>update_user_settings</code>, so the lists of other editors are kept). <code>NOT_FOUND</code> when the root is not listed; the file&#x27;s error when it cannot be written (the project then leaves this session&#x27;s list only, and the problem is kept).</p>

### Private

#### `ask_for_project` {#function-ask-for-project}

<div class="function-declaration" id="function-ask-for-project-1"><pre><code><span class="k">void</span> ask_for_project(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_new` {#function-draw-new}

<div class="function-declaration" id="function-draw-new-1"><pre><code><span class="k">void</span> draw_new(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../kit/layout/kit-rect.html">kit::rect</a> &amp;area);</code></pre></div>

#### `draw_recent` {#function-draw-recent}

<div class="function-declaration" id="function-draw-recent-1"><pre><code><span class="k">void</span> draw_recent(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../kit/layout/kit-rect.html">kit::rect</a> &amp;area);</code></pre></div>

<p>A tab&#x27;s content, across <code>area</code> from its top down; its bottom is not read.</p>

#### `draw_tabs` {#function-draw-tabs}

<div class="function-declaration" id="function-draw-tabs-1"><pre><code><span class="k">void</span> draw_tabs(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../kit/layout/kit-rect.html">kit::rect</a> &amp;row,
    <span class="k">bool</span> busy);</code></pre></div>

<p>The three tabs from the left of <code>row</code> and Open Project... at its right end.</p>

#### `sync_entries` {#function-sync-entries}

<div class="function-declaration" id="function-sync-entries-1"><pre><code><span class="k">void</span> sync_entries(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `take_files` {#function-take-files}

<div class="function-declaration" id="function-take-files-1"><pre><code><span class="k">void</span> take_files();</code></pre></div>

#### `take_startup_problem` {#function-take-startup-problem}

<div class="function-declaration" id="function-take-startup-problem-1"><pre><code><span class="k">void</span> take_startup_problem(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-choose-row"></a>
<a id="function-choose-row-1"></a>
<a id="function-draw-open"></a>
<a id="function-draw-open-1"></a>
<!-- doc-legacy-anchors:end -->
