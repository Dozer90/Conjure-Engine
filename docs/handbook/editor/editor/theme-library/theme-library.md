---
kind: class
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md) → [theme_library.h](../theme-library.md)

# theme_library
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/theme_library.h` |
| Source File Path | `engine/src/editor/core/theme_library.cpp` |
| API ↗ | [The editor](../../../../api/editor/index.md), [Themes](../../../../api/editor/themes.md) |

## Syntax

```cpp
class CONJURE_API theme_library
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">theme_library();</code></td><td>The built-in themes, Midnight requested and active, no themes folder.</td></tr>
<tr><td>public</td><td><code class="signature">theme_library(
    <a href="theme-library.html">theme_library</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~theme_library();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mActive</code></td><td><code class="signature"><a href="../theme/theme.html">theme</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Active<wbr>File<wbr>Name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDirectory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntries</code></td><td><code class="signature">std::vector&lt;<a href="theme-entry.html">theme_entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastWarning</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRequested</code></td><td><code class="signature">std::string</code></td><td><code class="signature">std::<wbr>string(DEFAULT_<wbr>THEME_<wbr>NAME)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStamps</code></td><td><code class="signature">std::vector&lt;<a href="theme-library-file-stamp.html">file_stamp</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `active` {#function-active}

<div class="function-declaration" id="function-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../theme/theme.html">theme</a> &amp;active() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The theme the editor shows: always complete and valid.</p>

#### `directory` {#function-directory}

<div class="function-declaration" id="function-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::filesystem::path &amp;directory() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `entries` {#function-entries}

<div class="function-declaration" id="function-entries-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="theme-entry.html">theme_entry</a>&gt; entries() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Every listed theme: the built-ins in their fixed order, then the user themes in file name order.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="theme-entry.html">theme_entry</a> *find(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first entry of that name (compared without ASCII case), <code>nullptr</code> when none.</p>

#### `reload` {#function-reload}

<div class="function-declaration" id="function-reload-1"><pre><code><span class="k">void</span> reload();</code></pre></div>

<p>Reads every user theme file again and resolves the active theme.</p>

#### `remove` {#function-remove}

<div class="function-declaration" id="function-remove-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;std::string&gt; remove(
    std::string_view name);</code></pre></div>

<p>Deletes the file of the user theme of that name and reads the folder again; returns the file name. Deleting the requested theme requests Midnight. <code>INVALID_ARGUMENT</code> for a built-in theme, <code>NOT_FOUND</code> when no user theme has the name, the file system&#x27;s error when the file cannot be deleted (a file that is already gone counts as deleted).</p>

#### `request` {#function-request}

<div class="function-declaration" id="function-request-1"><pre><code><span class="k">void</span> request(
    std::string_view name);</code></pre></div>

<p>The user&#x27;s choice: the active theme becomes the named theme when it is valid, Midnight otherwise (see the header comment). An empty name requests Midnight.</p>

#### `requested` {#function-requested}

<div class="function-declaration" id="function-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The name last requested.</p>

#### `rescan` {#function-rescan}

<div class="function-declaration" id="function-rescan-1"><pre><code><span class="k">bool</span> rescan();</code></pre></div>

<p>The watch: lists the folder and, when a theme file appeared, vanished or changed size or write time since the last read, reads the user themes again and resolves the active theme. True when it did. A cheap directory listing otherwise; the <code><a href="../editor-context/editor-context.html">editor_context</a></code> calls it every few frames.</p>

#### `revision` {#function-revision}

<div class="function-declaration" id="function-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> revision() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Incremented whenever <code><a href="#function-active-1">active</a>()</code> changes (another theme or new values).</p>

#### `save` {#function-save}

<div class="function-declaration" id="function-save-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;std::string&gt; save(
    <span class="k">const</span> <a href="../theme/theme.html">theme</a> &amp;value);</code></pre></div>

<p>Writes a user theme atomically to the themes folder (creating it) and reads the folder again; returns the file name. A user theme of the same name keeps its file (a file that gives that name); a file that cannot be read or parsed or gives no name is never replaced, whatever its stem. Otherwise the file is <code>theme_file_name()</code> of the name, numbered (&quot;-2&quot;, &quot;-3&quot;, ...) when another file has it. <code>INVALID_STATE</code> without a themes folder; <code>INVALID_ARGUMENT</code> for the name of a built-in theme (&quot;built-in themes are read-only&quot;) or a theme that breaks a rule of <code>validate_theme</code> (the message lists the problems); the file system&#x27;s error when the file cannot be written; <code>ALREADY_EXISTS</code> in the unlikely case that a thousand numbered file names are all taken.</p>

#### `set_directory` {#function-set-directory}

<div class="function-declaration" id="function-set-directory-1"><pre><code><span class="k">void</span> set_directory(
    std::filesystem::path directory);</code></pre></div>

<p>Points the library at a themes folder (&lt;user config&gt;/themes; empty for none) and reads it. The folder need not exist: <code><a href="#function-save-1">save</a>()</code> creates it.</p>

### Private

#### `broken_active_entry` {#function-broken-active-entry}

<div class="function-declaration" id="function-broken-active-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="theme-entry.html">theme_entry</a> *broken_active_entry(
    <span class="k">const</span> <a href="theme-entry.html">theme_entry</a> *requested) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `file_name_for` {#function-file-name-for}

<div class="function-declaration" id="function-file-name-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;std::string&gt; file_name_for(
    std::string_view themeName) <span class="k">const</span>;</code></pre></div>

#### `list_folder` {#function-list-folder}

<div class="function-declaration" id="function-list-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="theme-library-file-stamp.html">file_stamp</a>&gt; list_folder() <span class="k">const</span>;</code></pre></div>

#### `load_user_themes` {#function-load-user-themes}

<div class="function-declaration" id="function-load-user-themes-1"><pre><code><span class="k">void</span> load_user_themes(
    std::vector&lt;<a href="theme-library-file-stamp.html">file_stamp</a>&gt; stamps);</code></pre></div>

#### `resolve` {#function-resolve}

<div class="function-declaration" id="function-resolve-1"><pre><code><span class="k">void</span> resolve();</code></pre></div>

#### `warn_once` {#function-warn-once}

<div class="function-declaration" id="function-warn-once-1"><pre><code><span class="k">void</span> warn_once(
    std::string message);</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="theme-library.html">theme_library</a> &amp;<span class="k">operator</span>=(
    <a href="theme-library.html">theme_library</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
