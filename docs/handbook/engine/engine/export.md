---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# export.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/export.h` |
| C++ guides | [Export and diagnostics](guides/export-and-diagnostics.md), [Engine: the application and the frame](guides/index.md) |

<p>The export pipeline: the one owner of <code>conjure_editor --export &lt;dir&gt;</code> and the editor&#x27;s <code>project.export</code> command. <code>export_pipeline::run()</code> is synchronous; <code>begin()</code> and <code>export_run::advance()</code> let a host spread the same work over its frames: a step starts cmake or a dotnet command, and the host looks at it between two frames instead of waiting for it. The pipeline runs on the main thread, at a point where no job reads the asset database. Only the optional player check runs on its own thread with no access to the engine context. Steps, each logged; the first that fails ends the export with <code>EXPORT_FAILED</code>.</p>

## Structs

| File | Description |
|---|---|
| [`export_file_hint`](export/export-file-hint.md) | A script warning that a project can address by listing files. Empty type means any packable file. A computed path has a call site and may have a known prefix. The log text stays independent of the picker. |
| [`export_piece`](export/export-piece.md) | Detail within the current step for a window. Zero total means the amount of work is not known yet. |
| [`export_report`](export/export-report.md) |  |
| [`export_review`](export/export-review.md) | One interactive export. After a failed player check a polling host can keep the staged export (still subject to verification), discard it, or leave keep empty until the person decides. Releasing the review while waiting discards the stage. Blocking exports never ask. |
| [`export_settings`](export/export-settings.md) |  |
| [`export_startup_check`](export/export-startup-check.md) | Evidence from a staged player. A passed check means 60 completed headless updates and a clean exit. |

## Classes

| File | Description |
|---|---|
| [`export_pipeline`](export/export-pipeline.md) |  |
| [`export_run`](export/export-run.md) | One export in progress (<code>export_pipeline::begin</code>), for a host that spreads the six steps over its frames. Main thread only, and only where <code>export_pipeline::run()</code> may be called. It holds copies of the project and the engine configuration taken at <code>begin()</code>, so a change to either after that does not reach the export, and pointers to the engine&#x27;s asset database, job system and module manager: destroy it before the engine shuts those down. Destroying an unfinished run is <code>cancel()</code>. |

## Enumerations

### `export_wait` {#symbol-export-wait}

```cpp
enum class export_wait : u8 {
    POLL,
    BLOCK
};
```

What <code>export_run::advance()</code> does about a tool a step runs (cmake in step 1, each dotnet command of step 3). <code>POLL</code> returns at once while the tool runs, for a host that draws between two calls. <code>BLOCK</code> waits for the tool to exit, as <code>export_pipeline::run()</code> does.

## Type Aliases

### `hidden_line_fn` {#symbol-hidden-line-fn}

```cpp
using hidden_line_fn = std::function<void(core::log_level level, std::string_view line)>;
```

Gets a line of an export that the log level keeps out of the log.

### `progress_fn` {#symbol-progress-fn}

```cpp
using progress_fn = std::function<void(std::string_view step, f32 fraction)>;
```

Called before each step with its name and the fraction of steps completed so far, and with &quot;done&quot; after the last. With <code>export_settings::checkStartup</code>, step 6 is told as &quot;<code>write_project</code>&quot;, as &quot;<code>check_startup</code>&quot; while the game is checked, and as &quot;<code>write_project</code>&quot; again when its files go to their place; &quot;<code>check_startup</code>&quot; once more says that they had changed since the check, which ends the run. The call comes from inside <code>export_pipeline::run()</code>, <code>begin()</code> or <code>export_run::advance()</code>: the callback must not call into the run it reports on, nor destroy it.

## Forward Declarations

### `export_review::destination` {#symbol-export-review-destination}

```cpp
struct destination;
```

### `export_run::state` {#symbol-export-run-state}

```cpp
struct state;
```

## Functions

### Public

#### `add_ui_reference_to_game_project` {#function-add-ui-reference-to-game-project}

<div class="function-declaration" id="function-add-ui-reference-to-game-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">bool</span>&gt; add_ui_reference_to_game_project(
    <span class="k">const</span> std::filesystem::path &amp;project);</code></pre></div>

<p>Adds the <code>Conjure.Ui</code> reference to the scripts project at <code>project</code> in place when the project references <code>Conjure.Managed.dll</code> and not <code>Conjure.Ui</code>, as every <code>Game.csproj</code> the editor wrote before <code>Conjure.Ui</code> existed does; <code>true</code> when it replaced the file. Anything else is left as it is and gives <code>false</code>: a path with no regular file, a symbolic link (replacing it would not change its target), a project that names <code>Conjure.Ui</code> already (it is not written, so the file is unchanged) or does not reference <code>Conjure.Managed.dll</code>, and text with nowhere to put the reference (<code><a href="#function-game-project-with-ui-reference-1">game_project_with_ui_reference</a>()</code> refuses it); the build then reports what is wrong with the file. The new text is <code><a href="#function-game-project-with-ui-reference-1">game_project_with_ui_reference</a>()</code>&#x27;s, written through <code>core::vfs::write_native_file_atomic</code>, so the file holds the old bytes or the new ones; a read-only file is not replaced. <code>IO_FAILURE</code> (core) naming the file when it cannot be read or replaced.</p>

#### `addon_build_arguments` {#function-addon-build-arguments}

<div class="function-declaration" id="function-addon-build-arguments-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;std::string&gt;&gt; addon_build_arguments(
    <span class="k">const</span> <a href="project/project.html">project</a> &amp;loaded,
    std::string_view name,
    <span class="k">const</span> std::filesystem::path &amp;folder,
    std::string_view configuration);</code></pre></div>

<p>What cmake is told, in the project&#x27;s folder, to build the C++ add-on <code>name</code> in <code>folder</code>: the preset that &quot;extensions&quot;: {&quot;build&quot;: ...} of the project names, else the build folder CMake has configured in <code>folder</code>/build. <code>INVALID_STATE</code> (core), saying what the person has to set up, when there is neither or the preset&#x27;s name is not safe. Step 1 of an export and <code>module.build</code> share it.</p>

#### `addon_toolchain_advice` {#function-addon-toolchain-advice}

<div class="function-declaration" id="function-addon-toolchain-advice-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view addon_toolchain_advice(
    std::string_view output);</code></pre></div>

<p>Advice when a failed add-on build needs a Visual Studio build environment. Empty when the tool output and the inherited environment do not identify that problem.</p>

#### `deep_build_folder_message` {#function-deep-build-folder-message}

<div class="function-declaration" id="function-deep-build-folder-message-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string deep_build_folder_message(
    <span class="k">const</span> std::filesystem::path &amp;folder,
    std::string_view name = <span class="s">"project's folder"</span>);</code></pre></div>

<p>The message for a folder no build tool can run in because it is longer than Windows allows (<code>core::can_start_process_in()</code>): how long it is, the limit and what to do. Empty when they can. <code>folder</code> is the one the tool runs in and <code>name</code> what the message calls it. <code>module.build</code>, <code>script.compile</code> and an export ask this before they start any work, so that a person is not told to install a tool they have.</p>

#### `dotnet_sdk_download_page` {#function-dotnet-sdk-download-page}

<div class="function-declaration" id="function-dotnet-sdk-download-page-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string dotnet_sdk_download_page();</code></pre></div>

<p>Microsoft&#x27;s official download page of the release that holds <code><a href="#function-required-dotnet-sdk-version-1">required_dotnet_sdk_version</a>()</code>, named by its major and minor version (&quot;https://dotnet.microsoft.com/download/dotnet/10.0&quot;).</p>

#### `find_dotnet_sdk` {#function-find-dotnet-sdk}

<div class="function-declaration" id="function-find-dotnet-sdk-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::string&gt; find_dotnet_sdk(
    std::string_view dotnet,
    <span class="k">const</span> std::filesystem::path &amp;workingDirectory,
    <a href="../core/types.html#symbol-f64">f64</a> timeoutSeconds,
    <span class="k">const</span> std::stop_token &amp;stop = {});</code></pre></div>

<p>Runs <code>&lt;dotnet&gt; --version</code> in <code>workingDirectory</code> (dotnet reads the <code>global.json</code> in it or above it from there) and returns the version of the SDK it selects. <code>DEPENDENCY_FAILURE</code> (core) carrying <code><a href="#function-missing-dotnet-sdk-message-1">missing_dotnet_sdk_message</a>()</code> when dotnet could not be started, did not answer within <code>timeoutSeconds</code> (0 waits without a limit), exited with a code other than 0 (no SDK installed, or none that such a <code>global.json</code> accepts) or printed a version that <code><a href="#function-is-usable-dotnet-sdk-version-1">is_usable_dotnet_sdk_version</a>()</code> refuses; <code>UNSUPPORTED</code> (core) carrying <code><a href="#function-deep-build-folder-message-1">deep_build_folder_message</a>()</code> when Windows starts no program in <code>workingDirectory</code>, which must exist; empty runs in the current directory. Blocks the calling thread while dotnet runs, or until a stop is requested through <code>stop</code>.</p>

#### `game_project_with_ui_reference` {#function-game-project-with-ui-reference}

<div class="function-declaration" id="function-game-project-with-ui-reference-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::optional&lt;std::string&gt;&gt; game_project_with_ui_reference(
    std::string_view text);</code></pre></div>

<p>The text of a game&#x27;s scripts project (<code>Game.csproj</code>) with a reference to <code>Conjure.Ui.dll</code> in ConjureManagedDir, the way the game template managed/Conjure.Templates/Game/Game.csproj holds it: right after the element of the text&#x27;s <code>Conjure.Managed</code> reference (its &lt;/Reference&gt;, or its &quot;/&gt;&quot; when it closes itself) with that reference&#x27;s indentation, so it shares that reference&#x27;s ItemGroup and any condition on it; in an ItemGroup of its own before the last &lt;/Project&gt; when there is no such reference, or when that reference does not end before the next Reference or the end of its ItemGroup. Text inside XML comments is ignored throughout. The added lines end as the text&#x27;s do (CRLF when it holds one, LF otherwise) and nothing else changes. Nothing (nullopt) when the text already names Include=&quot;<code>Conjure.Ui</code>&quot;. <code>INVALID_ARGUMENT</code> (core) when there is neither a place after a <code>Conjure.Managed</code> reference nor a &lt;/Project&gt;.</p>

#### `is_safe_tool_argument` {#function-is-safe-tool-argument}

<div class="function-declaration" id="function-is-safe-tool-argument-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_safe_tool_argument(
    std::string_view text) <span class="k">noexcept</span>;</code></pre></div>

<p>True for a non-empty text of letters, digits, <code>&#x27;_&#x27;</code>, &#x27;-&#x27;, and &#x27;.&#x27; that does not start with &#x27;-&#x27;, so that no tool can read it as an option.</p>

#### `is_usable_dotnet_sdk_version` {#function-is-usable-dotnet-sdk-version}

<div class="function-declaration" id="function-is-usable-dotnet-sdk-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_usable_dotnet_sdk_version(
    std::string_view version) <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>version</code>, the text <code>dotnet --version</code> prints (&quot;10.0.103&quot;, &quot;11.0.100-preview.1&quot;), names <code><a href="#function-required-dotnet-sdk-version-1">required_dotnet_sdk_version</a>()</code> or a later SDK. Major, minor and patch compare as numbers, and a prerelease of the required version itself is older than it. Whitespace around the text is ignored; text that does not start with three dot-separated numbers, or that continues after them with anything but a &#x27;-&#x27; or &#x27;+&#x27; suffix, is <code>false</code>.</p>

#### `lock_addon_builds` {#function-lock-addon-builds}

<div class="function-declaration" id="function-lock-addon-builds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../core/file-lock/file-lock.html">core::file_lock</a>&gt; lock_addon_builds(
    <span class="k">const</span> <a href="project/project.html">project</a> &amp;loaded);</code></pre></div>

<p>Takes .conjure/addon_build.lock in the project&#x27;s folder. Two cmakes at once spoil each other&#x27;s files, and one must not write a binary that is being copied. <code>module.build</code> holds it until the cmake of <code><a href="#function-addon-build-arguments-1">addon_build_arguments</a>()</code> has ended. An export of a game with C++ add-ons holds it from <code>begin()</code> until step 4 has copied them, also when it builds none. <code>INVALID_STATE</code> (core), with a text for the person, while another one has it, in this editor or in a second one. Not held on a volume without locks.</p>

#### `missing_dotnet_sdk_message` {#function-missing-dotnet-sdk-message}

<div class="function-declaration" id="function-missing-dotnet-sdk-message-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string missing_dotnet_sdk_message(
    std::string_view detail);</code></pre></div>

<p>The message for a build that found no usable SDK: <code>detail</code> (what was found instead), the version required as <code>global.json</code> names it and the download page. It never asks for anything to be fetched automatically.</p>

#### `repair_interrupted_export` {#function-repair-interrupted-export}

<div class="function-declaration" id="function-repair-interrupted-export-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">bool</span>&gt; repair_interrupted_export(
    <span class="k">const</span> std::filesystem::path &amp;folder);</code></pre></div>

<p>Makes <code>folder</code> whole again when an export into it was killed. True when that export was being moved into place and the files it had put aside, the earlier export&#x27;s, are back; <code>false</code> when it had nothing to put back. Either way what the killed export left in .<code>conjure_export</code> there is gone. Every export does this for its own output directory, so only a host that knows of an earlier one calls it. <code>ALREADY_EXISTS</code> (core) when .<code>conjure_export</code> was not made by an export, <code>INVALID_STATE</code> (core) while another export writes into the folder, <code>UNSUPPORTED</code> (core) when another version of Conjure left it, <code>NOT_FOUND</code> (core) when it lost its <code>state.json</code> but holds files that were put aside, <code>PERMISSION_DENIED</code> (core) when that file names a path outside <code>folder</code>. A <code>state.json</code> that cannot be used stops every later call too, and the error says what a person has to do. Any other error names every file that is in the way (one is removed from <code>folder</code> only when it is the one the killed export wrote, or a copy of the one it put aside), and then nothing has changed, or the one that could not be moved or removed. A later call goes on from there.</p>

#### `required_dotnet_sdk_version` {#function-required-dotnet-sdk-version}

<div class="function-declaration" id="function-required-dotnet-sdk-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view required_dotnet_sdk_version() <span class="k">noexcept</span>;</code></pre></div>

<p>The SDK version <code>global.json</code> at the root of the engine&#x27;s source names (&quot;10.0.100&quot;), as it read when the engine was configured.</p>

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
<a id="export_pipeline"></a>
<a id="export_pipelineexport_pipeline"></a>
<a id="export_pipelineexport_pipeline_1"></a>
<a id="export_pipelinemcontext"></a>
<a id="export_pipelinenotices_file_name"></a>
<a id="export_pipelineoperator"></a>
<a id="export_pipelinerun"></a>
<a id="export_pipelinestep_names"></a>
<a id="export_report"></a>
<a id="export_reportassetcount"></a>
<a id="export_reportcontenthash"></a>
<a id="export_reportcopiedfiles"></a>
<a id="export_reportelapsedseconds"></a>
<a id="export_reportmanagedpublished"></a>
<a id="export_reportmodulesexported"></a>
<a id="export_reportnativemodulebuilt"></a>
<a id="export_reportpackbytes"></a>
<a id="export_reportsteps"></a>
<a id="export_reportwarnings"></a>
<a id="export_settings"></a>
<a id="export_settingsalwaysinclude"></a>
<a id="export_settingsbootstrapproject"></a>
<a id="export_settingsbuildnativemodule"></a>
<a id="export_settingscmakeexecutable"></a>
<a id="export_settingscopyruntime"></a>
<a id="export_settingscopyshaders"></a>
<a id="export_settingsdistributiondirectory"></a>
<a id="export_settingsdotnetexecutable"></a>
<a id="export_settingsoutputdirectory"></a>
<a id="export_settingsprocesstimeoutseconds"></a>
<a id="export_settingspublishmanaged"></a>
<a id="export_settingsruntimeidentifier"></a>
<a id="export_settingsscriptsproject"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="other-declarations"></a>
<a id="progress_fn"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
