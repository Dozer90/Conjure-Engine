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

## Structs

| File | Description |
|---|---|
| [`script_build_changes`](project-scripts/script-build-changes.md) | How the files of now differ from those a build was made from. |
| [`script_build_input`](project-scripts/script-build-input.md) | One file a build depends on, with the 64-bit FNV-1a hash of its bytes (<code>core::hash::fnv1a64</code>). For a script this is also the sourceHash of its record in the asset database. |
| [`script_build_inputs`](project-scripts/script-build-inputs.md) | Everything a build of the scripts depends on. Take the scripts and project files before the build starts, and the references with <code>hash_noted_references()</code> before it and <code>hash_used_references()</code> after it. |
| [`script_build_list`](project-scripts/script-build-list.md) | What a build that passed the check was made from. |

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

#### `compare_script_build` {#function-compare-script-build}

<div class="function-declaration" id="function-compare-script-build-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="project-scripts/script-build-changes.html">script_build_changes</a> compare_script_build(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot,
    <span class="k">const</span> std::filesystem::path &amp;assembly,
    std::span&lt;<span class="k">const</span> <a href="project-scripts/script-build-input.html">script_build_input</a>&gt; scripts,
    <span class="k">const</span> std::filesystem::path &amp;managedFolder);</code></pre></div>

<p>Compares the note beside <code>assembly</code> with <code>scripts</code>, which are the project&#x27;s scripts of now, and with the project files and references on disk. <code>managedFolder</code> holds the SDK in use (<code>application::managed_directory()</code>): the <code>Conjure.Managed.dll</code> and <code>Conjure.Ui.dll</code> there are compared with those of the build, wherever that one took them from, unless they lie in the project. An input that cannot be read counts as changed. Each list is sorted. Not noticed before the next build: a DLL that a wildcard in the project file would newly match, and one that was missing and is there now.</p>

#### `find_script_project_files` {#function-find-script-project-files}

<div class="function-declaration" id="function-find-script-project-files-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;std::filesystem::path&gt; find_script_project_files(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>The files besides the scripts that MSBuild and NuGet read for <code><a href="#function-game-project-file-1">game_project_file</a>()</code>, as far as they exist: the project file and its .user file; and in its folder and every folder above it <code>Directory.Build.props</code>, .targets and .rsp, <code>Directory.Packages.props</code>, <code>NuGet.config</code>, <code>packages.lock.json</code> and <code>global.json</code>. A file those import by a line of their own is not among them. <code>projectRoot</code> is absolute.</p>

#### `find_scripts` {#function-find-scripts}

<div class="function-declaration" id="function-find-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;std::filesystem::path&gt;&gt; find_scripts(
    <span class="k">const</span> std::filesystem::path &amp;folder,
    <a href="project-scripts.html#symbol-unreadable-folders">unreadable_folders</a> unreadable = unreadable_folders::REFUSE);</code></pre></div>

<p>Every .cs file below <code>folder</code>, sorted and spelled below <code>folder</code> as it was given, without what <code><a href="#function-is-script-build-output-1">is_script_build_output</a>()</code> names. The ending is matched in lower case only, as MSBuild&#x27;s glob does on Linux, and a link to a folder is not followed. Empty when there is no such folder. <code>IO_FAILURE</code> (core) naming <code>folder</code> and the folder below it that cannot be listed.</p>

#### `game_project_file` {#function-game-project-file}

<div class="function-declaration" id="function-game-project-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path game_project_file(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>The project file of a project&#x27;s scripts. It need not exist: a project without scripts has none.</p>

#### `hash_noted_references` {#function-hash-noted-references}

<div class="function-declaration" id="function-hash-noted-references-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;<a href="project-scripts/script-build-input.html">script_build_input</a>&gt; hash_noted_references(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot,
    <span class="k">const</span> std::filesystem::path &amp;assembly);</code></pre></div>

<p>The references the note beside <code>assembly</code> names, hashed as they are now. Call it before the next build, which most likely uses the same ones. One that cannot be read is left out; empty without a note.</p>

#### `hash_script_build_inputs` {#function-hash-script-build-inputs}

<div class="function-declaration" id="function-hash-script-build-inputs-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="project-scripts/script-build-input.html">script_build_input</a>&gt;&gt; hash_script_build_inputs(
    std::span&lt;<span class="k">const</span> std::filesystem::path&gt; files);</code></pre></div>

<p>The files with their hashes, in the same order. <code>IO_FAILURE</code> (core) naming the first that cannot be read.</p>

#### `hash_used_references` {#function-hash-used-references}

<div class="function-declaration" id="function-hash-used-references-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="project-scripts/script-build-input.html">script_build_input</a>&gt;&gt; hash_used_references(
    std::span&lt;<span class="k">const</span> std::filesystem::path&gt; used,
    std::span&lt;<span class="k">const</span> <a href="project-scripts/script-build-input.html">script_build_input</a>&gt; before);</code></pre></div>

<p>The references of a build that ended, in the order of <code>used</code> (<code>script_build_list::references</code>). One in <code>before</code>, which <code><a href="#function-hash-noted-references-1">hash_noted_references</a>()</code> gave when the build started, is taken from there. The others are hashed now, so a change to one of them while the build ran is not noticed. <code>IO_FAILURE</code> (core) naming the first that cannot be read.</p>

#### `is_script_build_output` {#function-is-script-build-output}

<div class="function-declaration" id="function-is-script-build-output-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_script_build_output(
    <span class="k">const</span> std::filesystem::path &amp;relative);</code></pre></div>

<p>True for a path relative to the scripts folder that lies inside one of MSBuild&#x27;s own folders there, bin/ and obj/ at the top. The project file leaves both out of its compile glob, so a source in them is no script.</p>

#### `managed_build_targets` {#function-managed-build-targets}

<div class="function-declaration" id="function-managed-build-targets-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view managed_build_targets() <span class="k">noexcept</span>;</code></pre></div>

<p>The text of the MSBuild file Conjure imports into the managed projects it builds, through the property CustomAfterMicrosoftCommonTargets. It does two things, each only when asked. With DeterministicSourcePaths, as in the CI build of an export, it adds the source roots MSBuild lacks, so the paths the compiler records are mapped to /_/, /_1/, ...: the project&#x27;s folder when source control gives no root, and always the intermediate folder. A source outside both keeps its path. With the property ConjureAssetsDir, the project&#x27;s assets folder, it checks the scripts of a game. A C# file from anywhere else stops the build with CONJURE001 before the compiler runs, or after it when a target adds the file that late; a reference to another C# project stops it with CONJURE002. Each error names the file and the project file that adds it, and the earlier build stays as it is. The files the .NET SDK writes itself are left alone, but not the C# files it takes out of a NuGet package. The compiler then runs in every build, and the property ConjureBuildList names the file that takes the list <code><a href="#function-read-script-build-list-1">read_script_build_list</a>()</code> reads.</p>

#### `read_script_build_list` {#function-read-script-build-list}

<div class="function-declaration" id="function-read-script-build-list-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="project-scripts/script-build-list.html">script_build_list</a>&gt; read_script_build_list(
    <span class="k">const</span> std::filesystem::path &amp;file);</code></pre></div>

<p>Reads the file the property ConjureBuildList named. Delete that file before a build: one that fails before the check, while it restores packages or on a broken project file, leaves the list of the build before. <code>NOT_FOUND</code> (core) without a file, <code>PARSE_FAILURE</code> (core) for a line that is neither a script nor a reference.</p>

#### `script_build_folder` {#function-script-build-folder}

<div class="function-declaration" id="function-script-build-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path script_build_folder(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot,
    std::string_view configuration);</code></pre></div>

<p>The folder <code>script.compile</code> has dotnet put the build of <code>configuration</code> in (&quot;Debug&quot;). <code>configuration</code> is a plain name without separators.</p>

#### `scripts_folder` {#function-scripts-folder}

<div class="function-declaration" id="function-scripts-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::filesystem::path scripts_folder(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>The folder of a project&#x27;s scripts, which is also the folder dotnet runs in.</p>

#### `write_managed_build_targets` {#function-write-managed-build-targets}

<div class="function-declaration" id="function-write-managed-build-targets-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write_managed_build_targets(
    <span class="k">const</span> std::filesystem::path &amp;file);</code></pre></div>

<p>Writes <code><a href="#function-managed-build-targets-1">managed_build_targets</a>()</code> to <code>file</code>, with its missing folders. A file that holds just that text is not written again. The errors are those of <code>core::vfs::write_native_file_atomic</code>.</p>

#### `write_script_build_note` {#function-write-script-build-note}

<div class="function-declaration" id="function-write-script-build-note-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write_script_build_note(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot,
    <span class="k">const</span> std::filesystem::path &amp;assembly,
    <span class="k">const</span> <a href="project-scripts/script-build-inputs.html">script_build_inputs</a> &amp;inputs);</code></pre></div>

<p>Writes the note <code>build.json</code> beside the assembly a build just wrote: the assembly&#x27;s hash and <code>inputs</code>. Paths below <code>projectRoot</code> are written relative to it, so a project keeps its build when its folder is moved. <code>INVALID_STATE</code> (core) naming the first input whose file is not in the state it was hashed in, even when its text is back: the build may have read another one. Then no note is written, so nothing calls that build current. <code>IO_FAILURE</code> (core) when the assembly cannot be read or the note cannot be written.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
