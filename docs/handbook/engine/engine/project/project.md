---
kind: class
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [project.h](../project.md)

# project
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/project.h` |
| Source File Path | `engine/src/engine/project.cpp` |
| C++ guides | [Engine: the application and the frame](../guides/index.md), [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
class CONJURE_API project
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">project();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">project(
    <span class="k">const</span> <a href="project.html">project</a> &amp;) = <span class="k">default</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">project(
    <a href="project.html">project</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~project();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mDescription</code></td><td><code class="signature"><a href="project-description.html">project_description</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFileName</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"project.cnjr"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Inherited<wbr>Window<wbr>Title</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpened</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Root<wbr>Directory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply_to` {#function-apply-to}

<div class="function-declaration" id="function-apply-to-1"><pre><code><span class="k">void</span> apply_to(
    <a href="../engine-config/engine-config.html">engine_config</a> &amp;config) <span class="k">const</span>;</code></pre></div>

<p>Copies the settings sections, the module settings and <code>startupScene</code> (as startupSceneOverride when the config has none) into a config; headless, editor, maxFrames, jobs, memory, pacing, log settings and projectPath are untouched. <code>rendering.enabled</code>, the rendering and audio backends, <code>assets.hotReload</code>, <code>scripting.enabled</code> and the window size are copied only when the config is not headless, so <code>headless_defaults()</code> survive a <code><a href="project.html">project</a></code> (the command line turns scripting back on with --scripting); <code>audio.enabled</code> is copied either way. <code>rendering.gpuValidation</code> is only raised, to the higher of the two levels: a saved <code><a href="project.html">project</a></code> always names one, usually <code>OFF</code>, and that must not drop the debug layer of a Debug build (--gpu-validation sets any level).</p>

#### `assets_directory` {#function-assets-directory}

<div class="function-declaration" id="function-assets-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] std::filesystem::path assets_directory() <span class="k">const</span>;</code></pre></div>

<p><code>assetsRoot</code> resolved against the root (an absolute <code>assetsRoot</code> is returned as is).</p>

#### `cooked_directory` {#function-cooked-directory}

<div class="function-declaration" id="function-cooked-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] std::filesystem::path cooked_directory() <span class="k">const</span>;</code></pre></div>

<p><code>cookedRoot</code> resolved against the root.</p>

#### `description` {#function-description}

<div class="function-declaration" id="function-description-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="project-description.html">project_description</a> &amp;description() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-description-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="project-description.html">project_description</a> &amp;description() <span class="k">noexcept</span>;</code></pre></div>

#### `file_name` {#function-file-name}

<div class="function-declaration" id="function-file-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;file_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The selected filename, in UTF-8.</p>

#### `file_path` {#function-file-path}

<div class="function-declaration" id="function-file-path-1"><pre><code>[[<span class="na">nodiscard</span>]] std::filesystem::path file_path() <span class="k">const</span>;</code></pre></div>

<p>The selected file under <code><a href="#function-root-directory-1">root_directory</a>()</code>.</p>

#### `game_name` {#function-game-name}

<div class="function-declaration" id="function-game-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;game_name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The game&#x27;s display name, before any adjustments to make a filename.</p>

#### `load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="project.html">project</a>&gt; load(
    <span class="k">const</span> std::filesystem::path &amp;path,
    <a href="../project.html#symbol-project-parse-warnings">project_parse_warnings</a> warnings = project_parse_warnings::LOG);</code></pre></div>

<p>Opens the selected <code><a href="project.html">project</a></code>. Unconverted source projects require an interactive rename first.</p>

#### `locate` {#function-locate}

<div class="function-declaration" id="function-locate-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;std::filesystem::path&gt; locate(
    <span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Selects one existing .cnjr file or <code><a href="project.html">project</a>.json</code>, without opening or logging. An explicit filename selects just that file. A folder must have at most one .cnjr, which takes priority over <code><a href="project.html">project</a>.json</code>. A link to a folder stands for that folder; a link in place of the file itself is refused.</p>

#### `module_manifests` {#function-module-manifests}

<div class="function-declaration" id="function-module-manifests-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="project-module-entry.html">project_module_entry</a>&gt; module_manifests() <span class="k">const</span>;</code></pre></div>

<p>The module manifests this <code><a href="project.html">project</a></code> names: &lt;root&gt;/module.json when it exists (required, the game module) and every &lt;searchPath&gt;/*/module.json found on disk, in path order; <code>required</code> follows <code>modules.required</code> by directory name.</p>

#### `parse` {#function-parse}

<div class="function-declaration" id="function-parse-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="project.html">project</a>&gt; parse(
    std::string_view text,
    std::filesystem::path rootDirectory,
    <a href="../project.html#symbol-project-parse-warnings">project_parse_warnings</a> warnings = project_parse_warnings::LOG);</code></pre></div>

<p>Parses JSON text for a <code><a href="project.html">project</a></code> rooted at <code>rootDirectory</code>. <code>PROJECT_PARSE_FAILED</code> (with yyjson&#x27;s line and column), <code>PROJECT_SCHEMA_TOO_NEW</code>, <code>PROJECT_INVALID</code> (a non-object root, a missing or empty &quot;name&quot;, a member of the wrong type, a &quot;ui&quot; path that names no document of its kind, &quot;<code>ui.text.dynamic_pool_pages</code>&quot; 0 or over 16383, &quot;<code>ui.text.rasterise_per_frame</code>&quot; 0). A legacy <code>rendering.anti_aliasing</code> is moved into <code>rendering.defaults</code>, or dropped or kept as <code>renderingSection</code> describes, with one <code>WARN</code>; its values are not checked here. <code>warnings</code> <code>QUIET</code> logs none of the WARNs.</p>

#### `read_icon` {#function-read-icon}

<div class="function-declaration" id="function-read-icon-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;std::string&gt; read_icon(
    <span class="k">const</span> <a href="../../core/json/value/json-value.html">core::json::value</a> &amp;given);</code></pre></div>

<p>The picture an &quot;icon&quot; member names, its path made lexically normal; &quot;&quot; (Conjure&#x27;s own) for an absent or empty one. <code>PROJECT_INVALID</code> for one that is no text, has no scheme, or lies outside its mount. Which files are pictures is the importers&#x27; to say, so any asset path is taken.</p>

#### `reparse` {#function-reparse}

<div class="function-declaration" id="function-reparse-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="project.html">project</a>&gt; reparse(
    std::string_view text,
    <a href="../project.html#symbol-project-parse-warnings">project_parse_warnings</a> warnings = project_parse_warnings::QUIET) <span class="k">const</span>;</code></pre></div>

<p>Reads edited JSON for this exact file, retaining its name independently of the new title.</p>

#### `root_directory` {#function-root-directory}

<div class="function-declaration" id="function-root-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::filesystem::path &amp;root_directory() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `save` {#function-save}

<div class="function-declaration" id="function-save-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; save() <span class="k">const</span>;</code></pre></div>

<p>Atomically writes the pretty printed JSON to the selected file. If a loaded file has disappeared or become a link, saving fails instead of recreating it or following the link.</p>

#### `startup_problems` {#function-startup-problems}

<div class="function-declaration" id="function-startup-problems-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="startup-problem.html">startup_problem</a>&gt; startup_problems() <span class="k">const</span>;</code></pre></div>

<p>What would keep an engine with a window from running this <code><a href="project.html">project</a></code> as it is set; empty when nothing would. The settings are applied to <code>engine_config::defaults()</code>, whatever this run is, and checked as a start checks them: <code>engine_config::validate()</code> and, with physics enabled, the physics section and layers (either refuses the start), then, with audio enabled, <code>audio_settings::validate()</code> (the game runs without sound). At most the first problem of each check: it may hide others of the same check. A build without physics or audio does not check it. Reading the physics section logs one <code>WARN</code> for each key it does not know, as a start does.</p>

#### `to_json` {#function-to-json}

<div class="function-declaration" id="function-to-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/json/document/json-document.html">core::json::document</a> to_json() <span class="k">const</span>;</code></pre></div>

<p>The document <code><a href="#function-save-1">save</a>()</code> writes: an inherited window title stays omitted. Every section in schema order, &quot;<code>fixed_hz</code>&quot; instead of the delta, unknown keys inside &quot;extensions&quot;. &quot;physics&quot; and &quot;rendering&quot; are the raw sections the file had (<code>physicsSection</code>, <code>renderingSection</code>) with the engine&#x27;s own keys written over them, so keys the engine does not read, <code>rendering.defaults</code> among them, are kept as they were; a legacy <code>rendering.anti_aliasing</code> is written as <code>rendering.defaults.anti_aliasing</code>, dropped when <code>rendering.defaults.anti_aliasing</code> is already there, and kept beside a <code>rendering.defaults</code> that is present and not an object (<code>renderingSection</code>). Logs nothing.</p>

### Private

#### `inherits_window_title` {#function-inherits-window-title}

<div class="function-declaration" id="function-inherits-window-title-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> inherits_window_title() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `parse_named` {#function-parse-named}

<div class="function-declaration" id="function-parse-named-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="project.html">project</a>&gt; parse_named(
    std::string_view text,
    std::filesystem::path rootDirectory,
    <a href="../project.html#symbol-project-parse-warnings">project_parse_warnings</a> warnings,
    std::string_view fileName);</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="project.html">project</a> &amp;<span class="k">operator</span>=(
    <span class="k">const</span> <a href="project.html">project</a> &amp;) = <span class="k">default</span>;</code></pre></div>

<div class="function-declaration" id="operator-3d-2"><pre><code><a href="project.html">project</a> &amp;<span class="k">operator</span>=(
    <a href="project.html">project</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
