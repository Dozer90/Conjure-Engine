---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# user_settings.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/user_settings.h` |
| C++ guides | [Fonts and code ligatures](guides/fonts.md), [Headless mode and the command model](guides/headless-and-commands.md), [The editor](guides/index.md), [Themes](guides/themes.md) |

<p>Per-user editor preferences: the active theme, the recent projects, the UI scale, the code ligatures switch, the limits of the undo history, the question before a change that cannot be undone, the dragged column widths, the forms values are shown in, the Assets panel&#x27;s view and how a box in the Scene view selects, kept in &lt;user config&gt;/editor_settings.json, never in a project. The file is UTF-8 JSON:</p>

## Structs

| File | Description |
|---|---|
| [`editor_user_settings`](user-settings/editor-user-settings.md) | The per-user preferences of the editor. |
| [`game_previews`](user-settings/game-previews.md) | The local Game menu. Each name identifies one entry, including devices that share dimensions. |
| [`game_shape`](user-settings/game-shape.md) | A Game preview named in the user&#x27;s settings. With pixels off, width and height are the two parts of a ratio. |
| [`recent_project`](user-settings/recent-project.md) | A project the editor opened. |
| [`user_settings_load`](user-settings/user-settings-load.md) | The result of <code>load_user_settings</code>: the settings to use and where they came from. |

## Enumerations

### `assets_view` {#symbol-assets-view}

```cpp
enum class assets_view : u8 {
    LIST = 0,       // a table: name, type, status
    TILES           // a grid of tiles with a picture or an icon each
};
```

How the Assets panel shows the open folder (#183).

### `box_selection` {#symbol-box-selection}

```cpp
enum class box_selection : u8 {
    INTERSECT = 0,  // what the box touches, but not what fills all of it
    ORIGIN,         // what has its origin in the box
    ENCOMPASS       // what lies in the box whole
};
```

What a box drawn in the Scene view selects (Preferences &gt; Scene View, #381).

### `user_settings_state` {#symbol-user-settings-state}

```cpp
enum class user_settings_state : u8 {
    MISSING = 0,    // no file (or no user configuration folder): the defaults
    LOADED,         // the file's settings
    INVALID,        // not JSON, or a member of the wrong type or value: the defaults; the next save copies it aside
    UNREADABLE      // the file exists but could not be read: the defaults; saving fails until it can be read
};
```

What <code>load_user_settings</code> found.

## Type Aliases

### `user_settings_change` {#symbol-user-settings-change}

```cpp
using user_settings_change = std::function<void(editor_user_settings &settings)>;
```

Changes the settings in place (<code>update_user_settings</code> hands them to it).

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-ALL_CONSOLE_LEVELS"></a><code>ALL_CONSOLE_LEVELS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>b111111u</code> |  |
| <a id="variable-DEFAULT_CONSOLE_LEVELS"></a><code>DEFAULT_CONSOLE_LEVELS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>b111100u</code> | One bit per level from Trace to Fatal. Info through Fatal by default. |
| <a id="variable-DEFAULT_THEME_NAME"></a><code>DEFAULT_THEME_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"Midnight"</span></code> | The theme of a user who never chose one (the first of the built-in themes). |
| <a id="variable-DEFAULT_UI_SCALE"></a><code>DEFAULT_UI_SCALE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">100</span></code> | The UI scale in percent (the kit&#x27;s sizes and text scale by <code>fonts.size</code> / 13 times <code>ui::editor_ui_scale</code>, which is <code>uiScale</code> times the OS UI scale of the window&#x27;s monitor over its framebuffer scale, clamped to <code>kit::MIN_KIT_SCALE</code> to <code>kit::MAX_KIT_SCALE</code>; the panels the kit has not taken over yet ignore it): the default and the range a file may hold. |
| <a id="variable-DEFAULT_UNDO_SIZE_MIB"></a><code>DEFAULT_UNDO_SIZE_MIB</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4096</span></code> |  |
| <a id="variable-DEFAULT_UNDO_STEPS"></a><code>DEFAULT_UNDO_STEPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1024</span></code> | How many steps the undo history keeps, and how large it may grow in MiB, in memory and on disk together (<code>undo_stack::set_limits</code>): the defaults and the ranges a file may hold. |
| <a id="variable-MAX_COLUMN_WIDTH"></a><code>MAX_COLUMN_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">4096.0</span>f</code> | The widest dragged column width kept, in pixels at 100 %, and the longest key, in bytes (#352). |
| <a id="variable-MAX_COLUMN_WIDTH_KEY"></a><code>MAX_COLUMN_WIDTH_KEY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">256</span></code> |  |
| <a id="variable-MAX_RECENT_PROJECTS"></a><code>MAX_RECENT_PROJECTS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">10</span></code> | How many recent projects are remembered; the oldest falls off the end. |
| <a id="variable-MAX_UI_SCALE"></a><code>MAX_UI_SCALE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">300</span></code> |  |
| <a id="variable-MAX_UNDO_SIZE_MIB"></a><code>MAX_UNDO_SIZE_MIB</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">65536</span></code> |  |
| <a id="variable-MAX_UNDO_STEPS"></a><code>MAX_UNDO_STEPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">10000</span></code> |  |
| <a id="variable-MAX_VALUE_FORM"></a><code>MAX_VALUE_FORM</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">64</span></code> |  |
| <a id="variable-MAX_VALUE_FORM_KEY"></a><code>MAX_VALUE_FORM_KEY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">256</span></code> | The longest key and form of a value&#x27;s form kept, in bytes. |
| <a id="variable-MIN_UI_SCALE"></a><code>MIN_UI_SCALE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">50</span></code> |  |
| <a id="variable-MIN_UNDO_SIZE_MIB"></a><code>MIN_UNDO_SIZE_MIB</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">64</span></code> |  |
| <a id="variable-MIN_UNDO_STEPS"></a><code>MIN_UNDO_STEPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16</span></code> |  |
| <a id="variable-USER_SETTINGS_BACKUP_FILE_NAME"></a><code>USER_SETTINGS_BACKUP_FILE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"editor_<wbr>settings.json.bak"</span></code> | Where the next save keeps a copy of a settings file the editor could not use. |
| <a id="variable-USER_SETTINGS_FILE_NAME"></a><code>USER_SETTINGS_FILE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"editor_settings.json"</span></code> | The settings file inside the user configuration folder. |
| <a id="variable-USER_SETTINGS_SCHEMA_VERSION"></a><code>USER_SETTINGS_SCHEMA_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> | The <code>schema_version</code> this editor writes and reads; a file naming another version is not used. |

## Functions

### Public

#### `add_recent_project` {#function-add-recent-project}

<div class="function-declaration" id="function-add-recent-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_recent_project(
    <a href="user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings,
    <span class="k">const</span> std::filesystem::path &amp;root,
    std::string_view name,
    <a href="../../engine/core/types.html#symbol-i64">i64</a> openedAt = <span class="mi">0</span>);</code></pre></div>

<p>Puts a project at the front of the recent list: an entry naming the same project (<code>same_recent_root</code>) is removed first and the list is cut to <code>MAX_RECENT_PROJECTS</code>. An empty <code>name</code> is replaced by the root&#x27;s folder name. <code>openedAt</code> (<code>recent_project::lastOpened</code>) never puts back the time of an entry it replaces: the later one stays. <code>INVALID_ARGUMENT</code>, and the list unchanged, when <code>root</code> is empty or not absolute.</p>

#### `load_user_settings` {#function-load-user-settings}

<div class="function-declaration" id="function-load-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="user-settings/user-settings-load.html">user_settings_load</a> load_user_settings(
    <span class="k">const</span> std::filesystem::path &amp;configDirectory);</code></pre></div>

<p>Reads &lt;<code>configDirectory</code>&gt;/editor_settings.json. Never fails: a missing folder or file gives the defaults (<code>MISSING</code>); a file that is not usable gives the defaults and one <code>WARN</code> (<code>INVALID</code>, <code>UNREADABLE</code>). An empty <code>configDirectory</code> (none could be resolved) is <code>MISSING</code> without a message.</p>

#### `normalise_recent_root` {#function-normalise-recent-root}

<div class="function-declaration" id="function-normalise-recent-root-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path normalise_recent_root(
    <span class="k">const</span> std::filesystem::path &amp;root);</code></pre></div>

<p>The canonical form of a project root in the list: lexically normal, without a trailing separator.</p>

#### `parse_box_selection` {#function-parse-box-selection}

<div class="function-declaration" id="function-parse-box-selection-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="user-settings.html#symbol-box-selection">box_selection</a>&gt; parse_box_selection(
    std::string_view text) <span class="k">noexcept</span>;</code></pre></div>

<p>The style with that spelling; nullopt for anything else.</p>

#### `parse_gpu_validation` {#function-parse-gpu-validation}

<div class="function-declaration" id="function-parse-gpu-validation-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../engine/engine/engine-config.html#symbol-gpu-validation-level">engine::gpu_validation_level</a>&gt; parse_gpu_validation(
    std::string_view text);</code></pre></div>

<p>The GPU validation a person can choose for the editor, by its spelling in the settings file (&quot;off&quot;, &quot;<code>debug_layer</code>&quot;, &quot;<code>gpu_based</code>&quot;); nullopt for anything else.</p>

#### `parse_graphics_backend` {#function-parse-graphics-backend}

<div class="function-declaration" id="function-parse-graphics-backend-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../engine/engine/engine-config.html#symbol-rhi-backend-choice">engine::rhi_backend_choice</a>&gt; parse_graphics_backend(
    std::string_view text);</code></pre></div>

<p>The graphics backend a person can choose for the editor, by its spelling in the settings file (&quot;auto&quot;, &quot;d3d12&quot;, &quot;vulkan&quot;); nullopt for anything else, the <code>null</code> device included.</p>

#### `parse_user_settings` {#function-parse-user-settings}

<div class="function-declaration" id="function-parse-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/result/result.html">core::result</a>&lt;<a href="user-settings/editor-user-settings.html">editor_user_settings</a>&gt; parse_user_settings(
    std::string_view text);</code></pre></div>

<p>Reads settings from the text of a settings file. Members may be missing (their defaults apply) and unknown members are ignored; the recent list is put in canonical form (normalised roots, entries spelled like a more recent one dropped, cut to <code>MAX_RECENT_PROJECTS</code>) without touching the disk. <code>PARSE_FAILURE</code> when the text is not JSON; <code>INVALID_ARGUMENT</code> naming the member when the root is not an object, <code>schema_version</code> is not <code>USER_SETTINGS_SCHEMA_VERSION</code>, <code>activeTheme</code> is not a non-empty string, <code>uiScale</code> is not an integer from <code>MIN_UI_SCALE</code> to <code>MAX_UI_SCALE</code>, <code>codeLigatures</code> or <code>warnUnrecorded</code> is not a boolean, <code>undoSteps</code> or <code>undoSizeMib</code> is not an integer in its range, <code>recentProjects</code> is not an array, or an entry is not an object with a string root naming an absolute folder and a string name. An unknown <code>rotationForm</code> or <code>colourForm</code> falls back to its own default. A <code>columnWidths</code> or <code>valueForms</code> member that is not an object, each entry of them <code>set_column_width</code> or <code>set_value_form</code> would not keep, an <code>assetsView</code> that names no view, a <code>boxSelection</code> that names no style, a non-boolean <code>matchGameExposure</code> or <code>preciseIntersect</code>, a <code>graphicsBackend</code> or <code>gpuValidation</code> that names no choice, a <code>lastOpened</code> that is not a whole number above 0, and a <code>newProjectLocation</code> that is not an absolute folder are dropped on their own, without a message.</p>

#### `peek_user_settings` {#function-peek-user-settings}

<div class="function-declaration" id="function-peek-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="user-settings/editor-user-settings.html">editor_user_settings</a> peek_user_settings(
    <span class="k">const</span> std::filesystem::path &amp;configDirectory);</code></pre></div>

<p>The settings <code>load_user_settings</code> gives, without its warnings: what the engine&#x27;s first start needs before the editor has a context, whose console then records the messages of the real load.</p>

#### `record_recent_project` {#function-record-recent-project}

<div class="function-declaration" id="function-record-recent-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/result/result.html">core::result</a>&lt;<a href="user-settings/editor-user-settings.html">editor_user_settings</a>&gt; record_recent_project(
    <span class="k">const</span> std::filesystem::path &amp;configDirectory,
    <span class="k">const</span> std::filesystem::path &amp;root,
    std::string_view name,
    <a href="../../engine/core/types.html#symbol-i64">i64</a> openedAt = <span class="mi">0</span>);</code></pre></div>

<p>Records a project as the most recent one: <code>update_user_settings</code> with <code>add_recent_project</code>. <code>INVALID_ARGUMENT</code>, nothing written, when <code>root</code> is empty or not absolute.</p>

#### `same_recent_root` {#function-same-recent-root}

<div class="function-declaration" id="function-same-recent-root-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> same_recent_root(
    <span class="k">const</span> std::filesystem::path &amp;first,
    <span class="k">const</span> std::filesystem::path &amp;second);</code></pre></div>

<p>True when the two roots name one project: their canonical forms are equal, or they differ in ASCII letter case alone and both folders exist and are the same folder on disk (a volume that ignores case). Only that second case touches the disk, so a root on a drive or share that is offline costs nothing; a link to a folder and the folder are two projects.</p>

#### `save_user_settings` {#function-save-user-settings}

<div class="function-declaration" id="function-save-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; save_user_settings(
    <span class="k">const</span> std::filesystem::path &amp;configDirectory,
    <span class="k">const</span> <a href="user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings);</code></pre></div>

<p>Writes the settings to &lt;<code>configDirectory</code>&gt;/editor_settings.json atomically, creating the folder, and keeps the members of the existing file this version does not know. An existing file that is not usable (<code>INVALID</code>) is first copied, <code><a href="../../engine/core/types.html#symbol-byte">byte</a></code> for <code><a href="../../engine/core/types.html#symbol-byte">byte</a></code> as it was read, to <code>editor_settings.json.bak</code> with a <code>WARN</code>. <code>INVALID_ARGUMENT</code> for an empty <code>configDirectory</code>; the file system&#x27;s error when the existing file cannot be read or the copy cannot be written (nothing is saved then), or the new file cannot be written.</p>

#### `serialise_user_settings` {#function-serialise-user-settings}

<div class="function-declaration" id="function-serialise-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string serialise_user_settings(
    <span class="k">const</span> <a href="user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings);</code></pre></div>

<p>The text of a settings file holding exactly these settings (pretty JSON, UTF-8, forward slashes in roots).</p>

#### `set_column_width` {#function-set-column-width}

<div class="function-declaration" id="function-set-column-width-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_column_width(
    <a href="user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings,
    std::string_view key,
    std::optional&lt;<a href="../../engine/core/types.html#symbol-f32">f32</a>&gt; width);</code></pre></div>

<p>Keeps a dragged column width for <code>key</code> (pixels at 100 %), or forgets the key for nullopt (a double click put the column back). A key that is empty or longer than <code>MAX_COLUMN_WIDTH_KEY</code>, or a width that is not finite, not above 0 or above <code>MAX_COLUMN_WIDTH</code>, forgets it too.</p>

#### `set_value_form` {#function-set-value-form}

<div class="function-declaration" id="function-set-value-form-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_value_form(
    <a href="user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings,
    std::string_view key,
    std::string_view form);</code></pre></div>

<p>Keeps the form a value is shown in for <code>key</code> (&quot;&lt;component&gt;.&lt;field&gt;&quot;), or forgets the key for an empty form (its type&#x27;s first one). A key that is empty or longer than <code>MAX_VALUE_FORM_KEY</code>, or a form longer than <code>MAX_VALUE_FORM</code>, forgets it too.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="user-settings.html#symbol-assets-view">assets_view</a> view) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;list&quot;, &quot;tiles&quot; (the settings file&#x27;s spelling); &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="user-settings.html#symbol-box-selection">box_selection</a> style) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;intersect&quot;, &quot;origin&quot;, &quot;encompass&quot; (the settings file&#x27;s spelling); &quot;&quot; outside the enumeration.</p>

#### `update_user_settings` {#function-update-user-settings}

<div class="function-declaration" id="function-update-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/result/result.html">core::result</a>&lt;<a href="user-settings/editor-user-settings.html">editor_user_settings</a>&gt; update_user_settings(
    <span class="k">const</span> std::filesystem::path &amp;configDirectory,
    <span class="k">const</span> <a href="user-settings.html#symbol-user-settings-change">user_settings_change</a> &amp;change);</code></pre></div>

<p>Read-modify-write of the file, for editors that share it: reads the settings the file holds now (the defaults when it is missing or not usable), applies <code>change</code> and saves the result as <code>save_user_settings</code> does. Returns the settings written. Fails like <code>save_user_settings</code>; nothing is written then.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
