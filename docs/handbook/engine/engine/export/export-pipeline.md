---
kind: class
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [export.h](../export.md)

# export_pipeline
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/export.h` |
| Source File Path | N/A |
| C++ guides | [Export and diagnostics](../guides/export-and-diagnostics.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API export_pipeline
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> export_pipeline(
    <a href="../engine-context/engine-context.html">engine_context</a> &amp;context);</code></td><td>Binds the pipeline to a running application&#x27;s context: it needs the project, the asset database and manager, the module manager and the job system.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~export_pipeline();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">CONTENT_<wbr>NOTICES_<wbr>FILE_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"CONTENT_<wbr>NOTICES.txt"</span></code></td><td>The file step 2 writes into the output when a cooked asset&#x27;s licence asks for a notice: one entry per text of the notices the cook&#x27;s export inspectors gave (a font&#x27;s licence, copyright and licence text), under the names of the assets that share it (a font&#x27;s family and document), in the cook&#x27;s sorted order.</td></tr>
<tr><td>public</td><td><code class="signature">MANAGED_<wbr>SDK_<wbr>MANIFEST_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"conjure_<wbr>managed_<wbr>sdk.json"</span></code></td><td>The file that marks a folder as the prebuilt SDK of <code>export_settings::prebuiltManagedDirectory</code>. The build target <code>conjure_managed_sdk_export</code> writes it after its publish succeeded: a JSON object with &quot;<code>schema_version</code>&quot; 1, &quot;kind&quot; &quot;<code>conjure_managed_sdk_export</code>&quot;, &quot;<code><a href="../../scripting/script-host.html#symbol-host-mode">host_mode</a></code>&quot; &quot;<code>framework_dependent</code>&quot; and &quot;<code>native_api_hash</code>&quot;, the <code>CONJURE_NATIVE_API_HASH</code> (conjure/scripting/native_api_hash.h) of the build, as hexadecimal text (&quot;0x...&quot;).</td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../engine-context/engine-context.html">engine_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NOTICES_<wbr>FILE_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"THIRD_<wbr>PARTY_<wbr>NOTICES.txt"</span></code></td><td>The file of licence notices a build writes next to <code>conjure_runtime</code> and step 5 copies into the output: Conjure&#x27;s own notice and licence, then those of the third-party software that build links.</td></tr>
<tr><td>public</td><td><code class="signature">STEP_NAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="mi">6</span>&gt;</code></td><td><code class="signature">{ <span class="s">"build_<wbr>game_<wbr>module"</span>,<wbr> <span class="s">"cook_<wbr>assets"</span>,<wbr> <span class="s">"publish_<wbr>managed"</span>,<wbr> <span class="s">"export_<wbr>modules"</span>,<wbr> <span class="s">"copy_<wbr>runtime"</span>,<wbr> <span class="s">"write_<wbr>project"</span>,<wbr> }</code></td><td>The step names reported through <code><a href="../export.html#symbol-progress-fn">progress_fn</a></code> and <code>export_report::steps</code> or <code>skippedSteps</code>, in order.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin` {#function-begin}

<div class="function-declaration" id="function-begin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::unique_ptr&lt;<a href="export-run.html">export_run</a>&gt;&gt; begin(
    <span class="k">const</span> <a href="export-settings.html">export_settings</a> &amp;settings,
    <span class="k">const</span> <a href="../export.html#symbol-progress-fn">progress_fn</a> &amp;progress = {});</code></pre></div>

<p>Starts an export that the caller advances step by step. It checks the settings exactly as <code><a href="#function-run-1">run</a>()</code> does before step 1 (the same errors in the same order, and nothing written on a refusal), creates the output directory, tells <code>progress</code> the first step&#x27;s name and returns the run, which has done no step&#x27;s work yet. <code>settings</code> and <code>progress</code> are copied. <code><a href="#function-run-1">run</a>()</code> is <code><a href="#function-begin-1">begin</a>()</code> followed by <code>export_run::advance()</code> until the run has finished. Only one export at a time can write into an output directory, in this process or another: a second one is refused here, or by its step 2 when both had begun, also when the first one has finished by then and <code>settings</code> does not allow to replace its game. The modules that ship are the ones loaded now. A step may therefore fail with one error <code><a href="#function-run-1">run</a>()</code> cannot meet: <code>EXPORT_FAILED</code> naming <code>cook_assets</code> or <code>export_modules</code>, and the modules that came or went, when the modules that ship are no longer the same at the start of step 2 or of step 4 (a module that was unloaded and loaded again in between changes nothing).</p>

#### `run` {#function-run}

<div class="function-declaration" id="function-run-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="export-report.html">export_report</a>&gt; run(
    <span class="k">const</span> <a href="export-settings.html">export_settings</a> &amp;settings,
    <span class="k">const</span> <a href="../export.html#symbol-progress-fn">progress_fn</a> &amp;progress = {});</code></pre></div>

<p>Runs the six steps. <code>EXPORT_FAILED</code> names the step and the cause, and the output directory is as it was before the call. <code>ALREADY_EXISTS</code> (core), before step 1, when it holds an exported game and <code>export_settings::replaceEarlierExport</code> is not set, and <code>EXPORT_FAILED</code> when a program uses a file of that game or the drive has too little room. <code>INVALID_STATE</code> (core) when the context has no project or no asset database (a cooked project cannot be exported again). <code>BAD_ARGUMENTS</code> for an empty output directory, the project directory itself or another project&#x27;s, or a folder inside the assets root or the content folder of a loaded module, and for an artifacts directory inside the output directory or one of those (checked once the output directory exists, before step 1; the refusal removes the folders the export created for the output again, so it writes nothing). <code>EXPORT_FAILED</code> naming <code>build_game_module</code>, before the output directory is created, when <code>buildNativeModule</code> is set and the build of a C++ add-on is not set up (<code>addon_build_arguments()</code>), and when the game has C++ add-ons and another build or export of them is running (<code>lock_addon_builds()</code>). A new shippable C++ add-on that is absent from the open project&#x27;s registry needs a reopen first. <code>EXPORT_FAILED</code> naming <code>publish_managed</code>, before the output directory is created, when <code>publishManaged</code> is set and the project enables scripting but the engine&#x27;s configuration disables it (--no-scripting): the exported runtime would start the .NET host and find no managed code. <code>EXPORT_FAILED</code> naming <code>write_project</code>, before the output directory is created, when <code>project.json</code> &quot;<code>rendering.defaults</code>&quot; is not valid (<code>renderer::render_settings_from_json</code>; the message carries the first problem&#x27;s slash path and reason; unknown keys are not problems): the exported runtime reads it strictly and would refuse to start. A build without the renderer checks nothing. <code>BAD_ARGUMENTS</code>, before the output directory is created, when the settings name both <code>bootstrapProject</code> and <code>prebuiltManagedDirectory</code>, and, before step 1, when step 3 would copy a prebuilt SDK that lies inside the output directory (an existing one, then, which keeps what it held). <code>EXPORT_FAILED</code> naming <code>publish_managed</code>, before the output directory is created, when step 3 would copy a prebuilt SDK whose folder lacks <code>MANAGED_SDK_MANIFEST_NAME</code>, holds one of another kind, schema, host mode or native API hash than this engine&#x27;s, misses <code>Conjure.Bootstrap.dll</code>, its <code>runtimeconfig.json</code> or <code>Conjure.Managed.dll</code>, or when the export is self-contained. <code>EXPORT_FAILED</code> naming <code>publish_managed</code> and carrying <code>missing_dotnet_sdk_message()</code> when step 3 is about to run dotnet and <code>find_dotnet_sdk()</code> finds no usable SDK. A distribution directory without Visual C++ runtime DLLs is not an error: a pipeline built with MSVC against the DLL runtime reports it as a warning. Debug runtime DLLs in it are not copied and are named in a warning. Neither is a directory without <code>NOTICES_FILE_NAME</code> an error: the report warns that the game carries no licence notices. <code>EXPORT_FAILED</code> naming <code>copy_runtime</code>, the component and the file when the distribution directory lacks the library of a runtime component the cook needs or its <code>THIRD_PARTY_NOTICES</code>.&lt;id&gt;.txt. With <code>copyRuntime</code> <code>false</code> or no distribution directory such a component is not copied or listed, and the report warns that the game lacks it.</p>

#### `runtime_component_files` {#function-runtime-component-files}

<div class="function-declaration" id="function-runtime-component-files-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::vector&lt;std::string&gt; runtime_component_files();</code></pre></div>

<p>The files step 5 takes from <code>export_settings::distributionDirectory</code> for each runtime component the engine ships, component by component: its library (<code>conjure_freetype.dll</code> on Windows, <code>libconjure_freetype.so</code> on Linux), then its licence notices <code>THIRD_PARTY_NOTICES</code>.&lt;id&gt;.txt. Step 5 copies a component only into a game whose cook needs it, so a distribution directory that should serve every game, such as an installed editor&#x27;s player folder, holds them all.</p>

#### `runtime_executable_name` {#function-runtime-executable-name}

<div class="function-declaration" id="function-runtime-executable-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string runtime_executable_name();</code></pre></div>

<p>The file name of the runtime executable step 5 copies from <code>export_settings::distributionDirectory</code>: <code>conjure_runtime.exe</code> on Windows, <code>conjure_runtime</code> elsewhere.</p>

#### `steps_with_work` {#function-steps-with-work}

<div class="function-declaration" id="function-steps-with-work-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::vector&lt;std::string_view&gt; steps_with_work(
    <span class="k">const</span> <a href="../project/project.html">project</a> &amp;loaded,
    <span class="k">const</span> <a href="../../modules/module-manager/module-manager.html">modules::module_manager</a> *manager,
    <span class="k">bool</span> buildsModule);</code></pre></div>

<p>The steps, in order, that have something to do for this project: no step 1 without a C++ add-on to build or without <code>buildsModule</code> (<code>export_settings::buildNativeModule</code>), no step 3 without scripts, no step 4 without a module that ships. Step 1 is there for an add-on whose build is not set up, which <code><a href="#function-begin-1">begin</a>()</code> refuses. <code>manager</code> may be <code>null</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
