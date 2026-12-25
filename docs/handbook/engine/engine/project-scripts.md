---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# project_scripts.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/project_scripts.h` |
| C++ guides | N/A |

<p>Where a project keeps its C# scripts, the project file that compiles them and the assembly that build writes. The editor&#x27;s script commands, <code>ui.generate</code> and the export all ask here, so a folder name stands in one place.</p>

## Enumerations

### `unreadable_folders` {#symbol-unreadable-folders}

```cpp
enum class unreadable_folders : u8 {
    REFUSE,     // fails: the list would be missing scripts without saying so
    SKIP,       // leaves the folder out
};
```

What <code>find_scripts()</code> does about a folder it may not list.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-GAME_PROJECT_FILE_NAME"></a><code>GAME_PROJECT_FILE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"Game.csproj"</span></code> | The name of the project file dotnet compiles a game&#x27;s scripts with. |

## Functions

### Public

#### `built_game_assembly` {#function-built-game-assembly}

<div class="function-declaration" id="function-built-game-assembly-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path built_game_assembly(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot,
    std::string_view configuration);</code></pre></div>

<p>The assembly in <code><a href="#function-script-build-folder-1">script_build_folder</a>()</code>. It need not exist.</p>

#### `find_scripts` {#function-find-scripts}

<div class="function-declaration" id="function-find-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;std::filesystem::path&gt;&gt; find_scripts(
    <span class="k">const</span> std::filesystem::path &amp;folder,
    <a href="project-scripts.html#symbol-unreadable-folders">unreadable_folders</a> unreadable = unreadable_folders::REFUSE);</code></pre></div>

<p>Every .cs file below <code>folder</code>, sorted and spelled below <code>folder</code> as it was given, without what <code><a href="#function-is-script-build-output-1">is_script_build_output</a>()</code> names. The ending is matched in lower case only, as MSBuild&#x27;s glob does on Linux, and a link to a folder is not followed. Empty when there is no such folder. <code>IO_FAILURE</code> (core) naming <code>folder</code> and the folder below it that cannot be listed.</p>

#### `game_project_file` {#function-game-project-file}

<div class="function-declaration" id="function-game-project-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path game_project_file(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>The project file of a project&#x27;s scripts. It need not exist: a project without scripts has none.</p>

#### `is_script_build_output` {#function-is-script-build-output}

<div class="function-declaration" id="function-is-script-build-output-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_script_build_output(
    <span class="k">const</span> std::filesystem::path &amp;relative);</code></pre></div>

<p>True for a path relative to the scripts folder that lies inside one of MSBuild&#x27;s own folders there, bin/ and obj/ at the top. The project file leaves both out of its compile glob, so a source in them is no script.</p>

#### `script_build_folder` {#function-script-build-folder}

<div class="function-declaration" id="function-script-build-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path script_build_folder(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot,
    std::string_view configuration);</code></pre></div>

<p>The folder <code>script.compile</code> has dotnet put the build of <code>configuration</code> in (&quot;Debug&quot;). <code>configuration</code> is a plain name without separators.</p>

#### `scripts_folder` {#function-scripts-folder}

<div class="function-declaration" id="function-scripts-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path scripts_folder(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>The folder of a project&#x27;s scripts, which is also the folder dotnet runs in.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
