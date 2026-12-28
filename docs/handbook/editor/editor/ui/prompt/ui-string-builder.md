---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [prompt.h](../prompt.md)

# ui::string_builder
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/prompt.h` |
| Source File Path | `engine/src/editor/ui/prompt.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API string_builder final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">string_builder();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">template</span> &lt;std::convertible_to&lt;std::string_view&gt; Text&gt; string_builder(
    <span class="k">const</span> Text &amp;text);</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mPieces</code></td><td><code class="signature">std::vector&lt;<a href="ui-string-builder-piece.html">piece</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `append` {#function-append}

<div class="function-declaration" id="function-append-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append(
    std::string_view text);</code></pre></div>

#### `append_asset_ref` {#function-append-asset-ref}

<div class="function-declaration" id="function-append-asset-ref-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_asset_ref(
    std::string_view path);</code></pre></div>

<p>A file or folder of the project&#x27;s assets, by its path (&quot;assets://a/b.png&quot;, &quot;a/b.png&quot;): its icon and its name. The name is never split between lines. Resting the pointer on it shows the path, a click shows the file in the Assets panel. A path outside the assets is plain text instead (<code>append_strong</code>).</p>

<div class="function-declaration" id="function-append-asset-ref-2"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_asset_ref(
    std::string_view path,
    <a href="ui-prompt-icon.html">prompt_icon</a> icon);</code></pre></div>

#### `append_file_ref` {#function-append-file-ref}

<div class="function-declaration" id="function-append-file-ref-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_file_ref(
    std::string_view path);</code></pre></div>

<p>The same for a file that can lie outside the assets, by its path from the project&#x27;s folder (&quot;scripts/Swing.cs&quot;, &quot;assets/a/b.png&quot;) or its asset path. The Assets panel doesn&#x27;t show one outside, so that one has its tooltip and no link.</p>

#### `append_name` {#function-append-name}

<div class="function-declaration" id="function-append-name-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_name(
    std::string_view name,
    <a href="ui-prompt-icon.html">prompt_icon</a> icon);</code></pre></div>

<p>The name of something that is no file of the project: an entity, a theme, a file still to import.</p>

#### `append_note` {#function-append-note}

<div class="function-declaration" id="function-append-note-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_note(
    std::string_view text);</code></pre></div>

<p>A quiet note, such as the line numbers after a script&#x27;s name.</p>

#### `append_problem` {#function-append-problem}

<div class="function-declaration" id="function-append-problem-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_problem(
    std::string_view text);</code></pre></div>

#### `append_strong` {#function-append-strong}

<div class="function-declaration" id="function-append-strong-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_strong(
    std::string_view text);</code></pre></div>

<p>Words that stand out from the rest of the line.</p>

#### `append_warning` {#function-append-warning}

<div class="function-declaration" id="function-append-warning-1"><pre><code><a href="ui-string-builder.html">string_builder</a> &amp;append_warning(
    std::string_view text);</code></pre></div>

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `pieces` {#function-pieces}

<div class="function-declaration" id="function-pieces-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::vector&lt;<a href="ui-string-builder-piece.html">piece</a>&gt; &amp;pieces() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `text` {#function-text}

<div class="function-declaration" id="function-text-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string text() <span class="k">const</span>;</code></pre></div>

<p>The line as plain text.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
