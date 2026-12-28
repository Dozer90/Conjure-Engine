---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# project.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/project.h` |
| C++ guides | [Engine: the application and the frame](guides/index.md), [Running the engine](guides/running-the-engine.md) |

<p>A .cnjr <code><a href="project/project.html">project</a></code> or cooked <code><a href="project/project.html">project</a>.json</code>: version 1, <code>snake_case</code> keys. Unknown top-level keys log one <code>WARN</code> each and are preserved in <code>extensions</code> on save, unless <code>extensions</code> already has a member of that name, which wins; relative paths resolve against the <code><a href="project/project.html">project</a></code> root; &quot;<code>fixed_hz</code>&quot; is stored for readability and converted to fixedDeltaSeconds. The export pipeline writes the same file with &quot;cooked&quot;: <code>true</code> and &quot;<code>runtime_components</code>&quot;, the components the exported game may load at run time (conjure/core/runtime_loading.h).</p>

## Structs

| File | Description |
|---|---|
| [`project_description`](project/project-description.md) |  |
| [`project_module_entry`](project/project-module-entry.md) | A module manifest the <code><a href="project/project.html">project</a></code> refers to: the root <code>module.json</code> (the single game module, required) or one found under <code>modules.search_paths</code>. |
| [`startup_problem`](project/startup-problem.md) | Why a start with a window would refuse a <code><a href="project/project.html">project</a></code>&#x27;s settings, or run the game without sound. |
| [`ui_project_settings`](project/ui-project-settings.md) | The &quot;ui&quot; section of <code><a href="project/project.html">project</a>.json</code>: the registry the game&#x27;s UI starts from and the family that text with no font of its own uses. Both paths are asset paths (&quot;assets://ui/project.uiregistry.json&quot;); empty means none. <code>project::parse</code> refuses a path that names no document of its kind (a .<code>uiregistry.json</code> or a .<code>font.json</code> file inside its mount) without looking for the file. The scale says how large a unit of a UI document is on the game&#x27;s picture. |
| [`ui_text_field`](project/ui-text-field.md) | A numeric member of <code>ui.text</code>. Read the default through member on a default-constructed <code><a href="project/ui-text-settings.html">ui_text_settings</a></code>. |
| [`ui_text_settings`](project/ui-text-settings.md) | The &quot;<code>ui.text</code>&quot; object of <code><a href="project/project.html">project</a>.json</code>: the text renderer&#x27;s budgets. The defaults are the text module&#x27;s (<code>text::DEFAULT_GLYPH_POOL_PAGES</code>, <code>text::DEFAULT_RASTERISE_PER_FRAME</code>). The engine reads them once, at startup, so a change made while it runs takes effect at its next start. |

## Classes

| File | Description |
|---|---|
| [`project`](project/project.md) |  |

## Enumerations

### `project_parse_warnings` {#symbol-project-parse-warnings}

```cpp
enum class project_parse_warnings : u8 {
    LOG,
    QUIET,
};
```

Whether <code>project::parse</code> logs its WARNs: one for each unknown top-level key, one for a source <code><a href="project/project.html">project</a></code>&#x27;s <code>runtime_components</code> and one for a legacy <code>rendering.anti_aliasing</code>. <code>QUIET</code> is for a further parse of a file whose warnings were already logged when it was opened, such as the editor comparing <code><a href="project/project.html">project</a>.json</code> with the copy it holds; the parsed <code><a href="project/project.html">project</a></code> is the same either way.

### `startup_check` {#symbol-startup-check}

```cpp
enum class startup_check : u8 {
    CONFIGURATION,      // engine_config::validate()
    PHYSICS,            // the physics section and layers
    AUDIO,              // audio_settings::validate()
};
```

The checks of a start that <code>project::startup_problems()</code> makes, in its order.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-PROJECT_EXTENSION"></a><code>PROJECT_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".cnjr"</span></code> |  |
| <a id="variable-PROJECT_FILE_NAME"></a><code>PROJECT_FILE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"project.json"</span></code> |  |
| <a id="variable-PROJECT_SCHEMA_VERSION"></a><code>PROJECT_SCHEMA_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> |  |

## Functions

### Public

#### `detail::generic_path_text` {#function-detail-generic-path-text}

<div class="function-declaration" id="function-detail-generic-path-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string generic_path_text(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>A <code><a href="project/project.html">project</a></code> path as text in generic form (&#x27;/&#x27; separators). A scheme-qualified path (&quot;assets://scenes/x.scene.json&quot;, a scheme <code>core::vfs::mount_table::split</code> accepts) keeps its &quot;//&quot;, which the generic form of the whole text collapses on POSIX (libstdc++ gives &quot;assets:/scenes/x.scene.json&quot;), and the part after the scheme is made lexically normal (&quot;assets://a//b&quot; gives &quot;assets://a/b&quot;). Any other path is <code>path.generic_string()</code>.</p>

#### `detail::startup_scene_asset_path` {#function-detail-startup-scene-asset-path}

<div class="function-declaration" id="function-detail-startup-scene-asset-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string startup_scene_asset_path(<span class="k">const</span> std::filesystem::path &amp;scene);</code></pre></div>

<p>The asset path the engine loads a startup scene from: a scheme-qualified path as <code>generic_path_text()</code> spells it, anything else lexically normal and relative to the assets root (&quot;levels/main.scene.json&quot; and &quot;/levels/main.scene.json&quot; both give &quot;assets://levels/main.scene.json&quot;).</p>

#### `game_file_stem` {#function-game-file-stem}

<div class="function-declaration" id="function-game-file-stem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string game_file_stem(
    std::string_view name);</code></pre></div>

<p>One portable filename stem for the game, in UTF-8. Two display names can give the same stem.</p>

#### `parse_scale_policy` {#function-parse-scale-policy}

<div class="function-declaration" id="function-parse-scale-policy-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../ui/context.html#symbol-scale-policy">ui::scale_policy</a>&gt; parse_scale_policy(
    std::string_view text);</code></pre></div>

<p>Parses the names above case-insensitively. Fails with <code>BAD_ARGUMENTS</code> for anything else.</p>

#### `project_file_name` {#function-project-file-name}

<div class="function-declaration" id="function-project-file-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string project_file_name(
    std::string_view name);</code></pre></div>

<p>The proposed UTF-8 source filename for a new or legacy <code><a href="project/project.html">project</a></code>. A later title change never renames it.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="../ui/context.html#symbol-scale-policy">ui::scale_policy</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>The name <code><a href="project/project.html">project</a>.json</code> uses for a scale policy: &quot;<code>match_min</code>&quot;, &quot;<code>match_height</code>&quot; or &quot;physical&quot;.</p>

#### `ui_text_fields` {#function-ui-text-fields}

<div class="function-declaration" id="function-ui-text-fields-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="project/ui-text-field.html">ui_text_field</a>&gt; ui_text_fields() <span class="k">noexcept</span>;</code></pre></div>

<p>The fields the <code><a href="project/project.html">project</a></code> loader reads, in file order, with inclusive limits. Valid for the life of the process.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="project"></a>
<a id="project_description"></a>
<a id="project_descriptionassets"></a>
<a id="project_descriptionassetsroot"></a>
<a id="project_descriptionaudio"></a>
<a id="project_descriptioncooked"></a>
<a id="project_descriptioncookedroot"></a>
<a id="project_descriptionengineversion"></a>
<a id="project_descriptionextensions"></a>
<a id="project_descriptionlayers"></a>
<a id="project_descriptionmodules"></a>
<a id="project_descriptionname"></a>
<a id="project_descriptionphysics"></a>
<a id="project_descriptionphysicssection"></a>
<a id="project_descriptionrendering"></a>
<a id="project_descriptionschemaversion"></a>
<a id="project_descriptionscripting"></a>
<a id="project_descriptionstartupscene"></a>
<a id="project_descriptiontime"></a>
<a id="project_descriptionversion"></a>
<a id="project_descriptionwindow"></a>
<a id="project_file_name"></a>
<a id="project_module_entry"></a>
<a id="project_module_entrymanifestpath"></a>
<a id="project_module_entryname"></a>
<a id="project_module_entryoperator"></a>
<a id="project_module_entryrequired"></a>
<a id="project_schema_version"></a>
<a id="projectapply_to"></a>
<a id="projectassets_directory"></a>
<a id="projectcooked_directory"></a>
<a id="projectdescription"></a>
<a id="projectfile_path"></a>
<a id="projectload"></a>
<a id="projectmdescription"></a>
<a id="projectmodule_manifests"></a>
<a id="projectmrootdirectory"></a>
<a id="projectoperator"></a>
<a id="projectparse"></a>
<a id="projectproject"></a>
<a id="projectproject_1"></a>
<a id="projectroot_directory"></a>
<a id="projectsave"></a>
<a id="projectto_json"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
