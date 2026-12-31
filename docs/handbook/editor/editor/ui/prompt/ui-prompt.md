---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [prompt.h](../prompt.md)

# ui::prompt
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/prompt.h` |
| Source File Path | `engine/src/editor/ui/prompt.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API prompt final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">prompt();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> prompt(
    std::string_view title,
    <a href="ui-prompt-icon.html">prompt_icon</a> icon = icons::NONE);</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">MAX_<wbr>ASSET_<wbr>LINES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">500</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBox</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mButtons</code></td><td><code class="signature">std::vector&lt;<a href="ui-prompt-button.html">button</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Enter<wbr>Presses</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIcon</code></td><td><code class="signature"><a href="ui-prompt-icon.html">prompt_icon</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLines</code></td><td><code class="signature">std::vector&lt;<a href="ui-prompt-line.html">line</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTitle</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature">kit::<wbr>DIALOG_<wbr>MIN_<wbr>WIDTH</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_asset_lines` {#function-add-asset-lines}

<div class="function-declaration" id="function-add-asset-lines-1"><pre><code><span class="k">void</span> add_asset_lines(
    <span class="k">const</span> std::vector&lt;std::string&gt; &amp;paths,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> most = MAX_ASSET_LINES);</code></pre></div>

<p>One line for each path, as <code>string_builder::append_file_ref()</code> shows it. After <code>most</code> a last line says how many more there are. A list the person decides on takes them all, in a prompt that is kept (<code>add_content</code>).</p>

#### `add_button` {#function-add-button}

<div class="function-declaration" id="function-add-button-1"><pre><code><span class="k">template</span> &lt;std::invocable Action&gt; <span class="k">void</span> add_button(
    std::string_view label,
    <a href="../prompt.html#symbol-ui-button-look">button_look</a> look,
    Action &amp;&amp;action,
    <span class="k">bool</span> enabled = true);</code></pre></div>

<p>A button. They stand at the right in the order they are added. An action that returns nothing closes the prompt, one that returns <code>false</code> keeps it open. A prompt takes four buttons at most: a fourth one needs a <code>PRIMARY</code> one and a <code>DESTRUCTIVE</code> one beside it. The last <code>PLAIN</code> one is the way out, which Escape presses.</p>

<div class="function-declaration" id="function-add-button-2"><pre><code><span class="k">void</span> add_button(
    std::string_view label,
    <a href="../prompt.html#symbol-ui-button-look">button_look</a> look = button_look::PLAIN);</code></pre></div>

<p>A button that only closes the prompt.</p>

#### `add_cell` {#function-add-cell}

<div class="function-declaration" id="function-add-cell-1"><pre><code><span class="k">void</span> add_cell(
    <a href="ui-string-builder.html">string_builder</a> label,
    std::function&lt;<span class="k">void</span>(<span class="k">const</span> <a href="../../kit/layout/kit-rect.html">kit::rect</a> &amp;)&gt; draw);</code></pre></div>

<p>A label and a cell the caller draws with the widget kit, such as an asset picker.</p>

#### `add_checkbox` {#function-add-checkbox}

<div class="function-declaration" id="function-add-checkbox-1"><pre><code><span class="k">void</span> add_checkbox(
    std::string_view label,
    <span class="k">bool</span> checked,
    std::function&lt;<span class="k">void</span>(<span class="k">bool</span>)&gt; toggled,
    std::string_view help = {});</code></pre></div>

<p>A checkbox. <code>help</code> shows when the pointer rests on it.</p>

#### `add_content` {#function-add-content}

<div class="function-declaration" id="function-add-content-1"><pre><code><span class="k">void</span> add_content(
    std::shared_ptr&lt;<a href="ui-prompt.html">prompt</a>&gt; content);</code></pre></div>

<p>The lines of another prompt, without its title and buttons. A caller that makes its question again in every frame keeps this one while a long list in it stays the same: the list is put together and measured once, and only its lines in view are drawn. Not inside a content box.</p>

#### `add_dropdown` {#function-add-dropdown}

<div class="function-declaration" id="function-add-dropdown-1"><pre><code><span class="k">void</span> add_dropdown(
    <a href="ui-string-builder.html">string_builder</a> label,
    std::vector&lt;<a href="ui-prompt-option.html">prompt_option</a>&gt; options,
    std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; selected,
    std::function&lt;<span class="k">void</span>(usize)&gt; chosen,
    std::string_view placeholder = <span class="s">"Choose..."</span>);</code></pre></div>

<p>A dropdown after its label. <code>placeholder</code> shows until something is chosen. A label that is a reference keeps the room and the dropdown goes to the right.</p>

#### `add_label_line` {#function-add-label-line}

<div class="function-declaration" id="function-add-label-line-1"><pre><code><span class="k">void</span> add_label_line(
    std::string_view label,
    <a href="ui-string-builder.html">string_builder</a> text);</code></pre></div>

<p>A label and its text: &quot;Last Saved&quot;, &quot;02:00 pm on December 28th 2026&quot;. The texts of neighbours line up.</p>

#### `add_name_lines` {#function-add-name-lines}

<div class="function-declaration" id="function-add-name-lines-1"><pre><code><span class="k">void</span> add_name_lines(
    <span class="k">const</span> std::vector&lt;std::string&gt; &amp;names,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> most = MAX_ASSET_LINES);</code></pre></div>

<p>The same for files that are not in the project, such as those of an import: names without a link.</p>

#### `add_problem` {#function-add-problem}

<div class="function-declaration" id="function-add-problem-1"><pre><code><span class="k">void</span> add_problem(
    std::string_view text);</code></pre></div>

<p>What went wrong, in the error colour. Nothing for an empty text.</p>

#### `add_progress` {#function-add-progress}

<div class="function-declaration" id="function-add-progress-1"><pre><code><span class="k">void</span> add_progress(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> done = <span class="mi">0</span>,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> total = <span class="mi">0</span>);</code></pre></div>

<p>A progress bar with &quot;3 of 8&quot; below it, or a moving one while the total is not known (0).</p>

#### `add_step` {#function-add-step}

<div class="function-declaration" id="function-add-step-1"><pre><code><span class="k">void</span> add_step(
    <a href="ui-prompt-step.html">prompt_step</a> step,
    std::function&lt;<span class="k">void</span>(<span class="k">bool</span>)&gt; toggled);</code></pre></div>

<p>The next of a list of steps: its number, which has a ring while the step runs and becomes a check or an X, its name, and at the right what shows or hides its log in a box below it. <code>toggled</code> is told whether the log opens. Without it an open log can&#x27;t be closed.</p>

#### `add_subtitle` {#function-add-subtitle}

<div class="function-declaration" id="function-add-subtitle-1"><pre><code><span class="k">void</span> add_subtitle(
    std::string_view text);</code></pre></div>

<p>A small heading above the lines that follow.</p>

#### `add_text_field` {#function-add-text-field}

<div class="function-declaration" id="function-add-text-field-1"><pre><code><span class="k">void</span> add_text_field(
    std::string_view label,
    std::string_view value,
    std::function&lt;<span class="k">void</span>(std::string_view)&gt; edited,
    std::string_view placeholder = {});</code></pre></div>

#### `add_text_line` {#function-add-text-line}

<div class="function-declaration" id="function-add-text-line-1"><pre><code><span class="k">void</span> add_text_line(
    <a href="ui-string-builder.html">string_builder</a> text);</code></pre></div>

<p>A line of text, wrapped between words. Lines that start with a reference stand close together, as a list.</p>

#### `add_widgets` {#function-add-widgets}

<div class="function-declaration" id="function-add-widgets-1"><pre><code><span class="k">void</span> add_widgets(
    std::function&lt;<span class="k">void</span>()&gt; draw,
    <span class="k">bool</span> form = false);</code></pre></div>

<p>Widgets the caller draws at the layout cursor. Not inside a content box. When they are the rows of a <code>form</code>, the checkboxes and label lines of the prompt start where its fields do.</p>

#### `begin_content_box` {#function-begin-content-box}

<div class="function-declaration" id="function-begin-content-box-1"><pre><code><span class="k">void</span> begin_content_box(
    <a href="ui-content-box.html">content_box</a> box = {});</code></pre></div>

<p>Everything added until <code><a href="#function-end-content-box-1">end_content_box</a>()</code> goes into one darker box. Boxes do not nest.</p>

#### `close` {#function-close}

<div class="function-declaration" id="function-close-1"><pre><code><span class="k">static</span> <span class="k">void</span> close(
    std::string_view key);</code></pre></div>

<p>Closes the popup of this key: what it asked about is gone.</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">void</span> draw(
    std::string_view key);</code></pre></div>

<p>Draws the prompt while the popup of this key is open, and closes the popup after a button that says so.</p>

<div class="function-declaration" id="function-draw-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw(
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

<p>Draws the prompt into a dialog the caller has open. True: a button was pressed that closes it, which is the caller&#x27;s to do.</p>

#### `draw_lines` {#function-draw-lines}

<div class="function-declaration" id="function-draw-lines-1"><pre><code><span class="k">void</span> draw_lines();</code></pre></div>

<p>Draws the lines alone in the caller&#x27;s window, without the title and the buttons.</p>

#### `end_content_box` {#function-end-content-box}

<div class="function-declaration" id="function-end-content-box-1"><pre><code><span class="k">void</span> end_content_box();</code></pre></div>

#### `log_height` {#function-log-height}

<div class="function-declaration" id="function-log-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/types.html#symbol-f32">f32</a> log_height(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> steps,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> room);</code></pre></div>

<p>How tall the box of a log is, in pixels, when this many steps have to fit into <code>room</code>: the usual height, or what is left of it, but three lines of text at least.</p>

#### `set_button_enabled` {#function-set-button-enabled}

<div class="function-declaration" id="function-set-button-enabled-1"><pre><code><span class="k">void</span> set_button_enabled(
    std::string_view label,
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Turns the button with this label on or off. A field may call it while it is drawn: the buttons come after it in the same frame.</p>

#### `set_enter_presses` {#function-set-enter-presses}

<div class="function-declaration" id="function-set-enter-presses-1"><pre><code><span class="k">void</span> set_enter_presses(
    <span class="k">bool</span> presses) <span class="k">noexcept</span>;</code></pre></div>

<p>False: Enter presses only the button that leaves everything as it is, for a step a person has to take on purpose.</p>

#### `set_title` {#function-set-title}

<div class="function-declaration" id="function-set-title-1"><pre><code><span class="k">void</span> set_title(
    std::string_view title);</code></pre></div>

<p>A short name for what the prompt is about: &quot;Delete Files&quot;, &quot;File Recovery&quot;.</p>

#### `set_title_icon` {#function-set-title-icon}

<div class="function-declaration" id="function-set-title-icon-1"><pre><code><span class="k">void</span> set_title_icon(
    <a href="ui-prompt-icon.html">prompt_icon</a> icon);</code></pre></div>

#### `set_width` {#function-set-width}

<div class="function-declaration" id="function-set-width-1"><pre><code><span class="k">void</span> set_width(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> width) <span class="k">noexcept</span>;</code></pre></div>

<p>The prompt&#x27;s width at 100 %. It never gets narrower than its buttons.</p>

#### `steps_height` {#function-steps-height}

<div class="function-declaration" id="function-steps-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/types.html#symbol-f32">f32</a> steps_height(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> steps,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> logHeight);</code></pre></div>

<p>How tall this many steps are, in pixels, while the log of one of them is open in a box of this height.</p>

#### `title` {#function-title}

<div class="function-declaration" id="function-title-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;title() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

### Private

#### `append_button` {#function-append-button}

<div class="function-declaration" id="function-append-button-1"><pre><code><span class="k">void</span> append_button(
    std::string_view label,
    <a href="../prompt.html#symbol-ui-button-look">button_look</a> look,
    <span class="k">bool</span> enabled,
    <a href="../prompt.html#symbol-ui-prompt-action">prompt_action</a> action);</code></pre></div>

#### `append_line` {#function-append-line}

<div class="function-declaration" id="function-append-line-1"><pre><code><a href="ui-prompt-line.html">line</a> &amp;append_line(
    <a href="../prompt.html#symbol-ui-prompt-line-kind">line_kind</a> kind);</code></pre></div>

#### `append_names` {#function-append-names}

<div class="function-declaration" id="function-append-names-1"><pre><code><span class="k">template</span> &lt;<span class="k">typename</span> Append&gt; <span class="k">void</span> append_names(
    <span class="k">const</span> std::vector&lt;std::string&gt; &amp;names,
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> most,
    Append &amp;&amp;append);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
