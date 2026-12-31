---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [editor_application.h](../editor-application.md)

# editor_application
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_application.h` |
| Source File Path | `engine/src/editor/core/editor_application.cpp` |
| C++ guides | [The AI control protocol](../guides/ai-protocol.md), [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API editor_application final : public editor_host
```

## Inheritance Hierarchy


[`editor_host`](../editor-context/editor-host.md) → `editor_application`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">editor_application();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~editor_application() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-context/editor-context.html">editor_<wbr>context</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEngine</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../../../engine/engine/application/application.html">engine::<wbr>application</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Exec<wbr>Requests</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../protocol/protocol-message/protocol-request.html">protocol_<wbr>request</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExitCode</code></td><td><code class="signature"><span class="k">int</span></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInitialised</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Move<wbr>Warnings</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpening</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../editor-application.html">opening</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOptions</code></td><td><code class="signature"><a href="../editor-options/editor-options.html">editor_options</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPendingMode</code></td><td><code class="signature"><a href="../project-trust.html#symbol-project-open-mode">project_open_mode</a></code></td><td><code class="signature">project_<wbr>open_<wbr>mode::<wbr>TRUSTED</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Project</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Rename</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../editor-context.html">project_<wbr>rename</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Quit<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScripts</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-application.html">script_<wbr>build</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mServer</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../protocol/protocol-server/protocol-server.html">protocol_<wbr>server</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Startup<wbr>Problem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Startup<wbr>Settings</code></td><td><code class="signature"><a href="../user-settings/editor-user-settings.html">editor_user_settings</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTicks</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTrust</code></td><td><code class="signature"><a href="../project-trust/project-trust.html">project_trust</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUiFactory</code></td><td><code class="signature"><a href="../editor-application.html#symbol-editor-application-layer-factory">layer_factory</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `can_ask_about_trust` {#function-can-ask-about-trust}

<div class="function-declaration" id="function-can-ask-about-trust-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> can_ask_about_trust(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options) <span class="k">noexcept</span>;</code></pre></div>

<p>Whether a session with these options has somebody to ask about a project nobody answered for: a window, and neither --exec nor --export, which run to their end unattended. <code><a href="#function-initialise-1">initialise</a>()</code> starts such a session without its untrusted project and asks; every other session is refused.</p>

#### `compiles_scripts` {#function-compiles-scripts}

<div class="function-declaration" id="function-compiles-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> compiles_scripts(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a session with these options compiles changed scripts without being asked: <code>options.compileScripts</code> when it is set, otherwise a windowed editor run by a person, not --headless, --exec or --export. Exposed for tests.</p>

#### `context` {#function-context}

<div class="function-declaration" id="function-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context/editor-context.html">editor_context</a> &amp;context() <span class="k">noexcept</span>;</code></pre></div>

#### `engine` {#function-engine}

<div class="function-declaration" id="function-engine-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/engine/application/application.html">engine::application</a> &amp;engine() <span class="k">noexcept</span>;</code></pre></div>

#### `engine_starting` {#function-engine-starting}

<div class="function-declaration" id="function-engine-starting-1"><pre><code><span class="k">void</span> engine_starting(
    <a href="../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;context);</code></pre></div>

<p>The engine has scanned the project&#x27;s assets and opens no scene yet: the build of the project&#x27;s scripts is loaded when it belongs to their files. Called by the frame layer.</p>

#### `engine_stopping` {#function-engine-stopping}

<div class="function-declaration" id="function-engine-stopping-1"><pre><code><span class="k">void</span> engine_stopping();</code></pre></div>

<p>The engine is shutting down and has detached the editor&#x27;s frame layer (<code><a href="#function-shutdown-1">shutdown</a>()</code>, the restart of <code>project.open</code>, an engine that failed to initialise): the context&#x27;s frame tasks release what they hold of it (<code>editor_context::release_engine_work</code>) while its asset manager and database still exist. Called by the frame layer; nothing happens before a context exists.</p>

#### `exit_code` {#function-exit-code}

<div class="function-declaration" id="function-exit-code-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">int</span> exit_code() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `falls_back_to_start_screen` {#function-falls-back-to-start-screen}

<div class="function-declaration" id="function-falls-back-to-start-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> falls_back_to_start_screen(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a --project that cannot be opened leaves a session with these options on the start screen instead of failing <code><a href="#function-initialise-1">initialise</a>()</code>: <code>options.fallBackToStartScreen</code> when it is set, otherwise a windowed editor run by a person, not --headless, --exec or --export (their callers need exit code 2). Exposed for tests.</p>

#### `has_pending_project_open` {#function-has-pending-project-open}

<div class="function-declaration" id="function-has-pending-project-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_project_open() <span class="k">const</span> <span class="k">noexcept</span> <span class="k">override</span>;</code></pre></div>

#### `headless_tick` {#function-headless-tick}

<div class="function-declaration" id="function-headless-tick-1"><pre><code><span class="k">void</span> headless_tick();</code></pre></div>

<p>The frame body outside a frame (tests): what the frame layer calls once per frame.</p>

#### `initialise` {#function-initialise}

<div class="function-declaration" id="function-initialise-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; initialise(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options,
    <a href="../editor-application.html#symbol-editor-application-layer-factory">layer_factory</a> uiFactory);</code></pre></div>

<p>Builds the engine over the options (headless: <code>null</code> platform, rhi and audio; the scripting runtime on the <code>null</code> host so script.* commands work without .NET), initialises it, creates the context, pushes the frame layer (and the UI layer from the factory when not headless) and starts the protocol server. Fails with the engine&#x27;s error or, headless, <code>IO_ERROR</code> when an explicit port is busy (a windowed editor logs that and runs without the server). Nothing heavy starts before the cheap checks are through, in this order: the arguments, <code>project.json</code> and the merged configuration (<code>make_engine_desc</code>), then the command file of --exec when <code><a href="#function-run-1">run</a>()</code> will execute it (<code>headless_runner::load_command_file</code>; a missing or malformed file is the engine&#x27;s <code>BAD_ARGUMENTS</code> with the runner&#x27;s message), then whether the project may be opened, and only then the engine. <code>conjure_editor</code>&#x27;s main exits 3 for <code>BAD_ARGUMENTS</code> or an <code>INVALID_CONFIG</code> that a flag caused, otherwise 2. A --project that cannot be opened (<code>project.json</code> missing or invalid, or settings that do not validate even without an engine flag) fails the start only when <code><a href="#function-falls-back-to-start-screen-1">falls_back_to_start_screen</a>()</code> is <code>false</code>: otherwise it is one ERROR, the engine starts without a project (the workspace shows the start screen), <code><a href="#function-options-1">options</a>()</code>.<code>projectPath</code> is empty, <code><a href="#function-startup-problem-1">startup_problem</a>()</code> says why and nobody is asked to trust the project. When the context is created the user configuration folder is resolved (<code>user_config_directory_for</code>) and its <code>editor_settings.json</code> loaded into the context, before the UI layer exists; a windowed editor that started over a project records it as the most recent one (<code>records_recent_projects</code>), as it does after every successful <code>project.open</code> restart. Neither step can fail the start. Project trust. <code>options.trustStoreFile</code> names the store of remembered answers (empty: nothing is remembered) and <code>options.trustProject</code> answers for <code>options.projectPath</code> for this session. A project nobody answered for is not opened. Where nobody can be asked (headless, --exec, --export) initialise fails with <code>PROJECT_NOT_TRUSTED</code> and no engine starts. A windowed session that runs neither --exec nor --export starts without the project instead (<code><a href="#function-options-1">options</a>()</code> then names none) and asks: the context&#x27;s <code>trust_prompt()</code> names the project, a <code>WARN</code> says so, and <code>project.trust</code> followed by <code>project.open</code> opens it. With <code>options.safeMode</code> the project is opened in Safe Mode instead, trusted or not: nobody is asked and nothing of it runs. An old <code>project.json</code>, which needs a new name first, counts as one that cannot be opened. <code>resolve_startup_project</code> is that decision, and the engine is started from the description <code>plan_startup</code> makes from its answer alone.</p>

#### `is_initialised` {#function-is-initialised}

<div class="function-declaration" id="function-is-initialised-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_initialised() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_quit_requested` {#function-is-quit-requested}

<div class="function-declaration" id="function-is-quit-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_quit_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True once <code><a href="#function-request-quit-1">request_quit</a>()</code> was called on the editor; it stays <code>true</code> for the application&#x27;s lifetime. A quit the engine asked for by itself is read from <code><a href="#function-engine-1">engine</a>()</code>.<code><a href="#function-is-quit-requested-1">is_quit_requested</a>()</code> and is not included.</p>

#### `keeps_column_widths` {#function-keeps-column-widths}

<div class="function-declaration" id="function-keeps-column-widths-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> keeps_column_widths(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a session with these options keeps dragged column widths in the user settings (#352): a window run by a person, an AI client attached or not; never --headless, --exec or --export.</p>

#### `make_engine_desc` {#function-make-engine-desc}

<div class="function-declaration" id="function-make-engine-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/engine/application-desc/application-desc.html">engine::application_desc</a>&gt; make_engine_desc(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options,
    <span class="k">const</span> std::filesystem::path &amp;projectPath,
    <a href="../../../engine/engine/project.html#symbol-project-parse-warnings">engine::project_parse_warnings</a> warnings = engine::project_parse_warnings::LOG,
    <a href="../project-trust.html#symbol-project-open-mode">project_open_mode</a> mode = project_open_mode::TRUSTED,
    <span class="k">const</span> <a href="../user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings = {});</code></pre></div>

<p>The engine configuration the options produce for a project directory (empty = none): the merge of <code>engine_config::defaults()</code> (editor = <code>true</code>), --headless, <code>project.json</code> and the engine arguments, plus the editor&#x27;s scripting policy (<code>scripting.gameAssembly</code> is empty: the editor loads the build of the project&#x27;s own scripts, <code><a href="#function-engine-starting-1">engine_starting</a>()</code>) and, for a headless session that serves the AI protocol (--ai-stdio or a TCP server, without --exec and --export), <code>pacing.paceForcedDelta</code>. An editor with a window renders whatever the project&#x27;s <code>rendering.enabled</code> says (that is its exported game&#x27;s), and only --no-render turns it off. It draws with the backend and the GPU validation of <code>settings</code>, not the project&#x27;s, which are its exported game&#x27;s too: --rhi and --gpu-validation win, a Debug build keeps the debug layer, and a backend that is no --rhi is a preference (<code>rendering_settings::tryOtherBackends</code>), so a choice this PC can&#x27;t start never keeps the editor shut. <code>SAFE_MODE</code> over a project clears runsProjectCode and asks for no <code>null</code> script host, since the engine brings its own; without a project there is nothing to hold back and the mode changes nothing. Fails with <code>BAD_ARGUMENTS</code> naming every option neither the editor nor the engine knows, before the project is loaded. Exposed for tests.</p>

#### `options` {#function-options}

<div class="function-declaration" id="function-options-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `plan_startup` {#function-plan-startup}

<div class="function-declaration" id="function-plan-startup-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="startup-plan.html">startup_plan</a>&gt; plan_startup(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options,
    <a href="../project-trust/project-trust.html">project_trust</a> &amp;trust,
    <span class="k">const</span> <a href="../user-settings/editor-user-settings.html">editor_user_settings</a> &amp;settings = {});</code></pre></div>

<p><code>resolve_startup_project</code>, then <code>make_engine_desc</code> over the project it lets through: the description <code><a href="#function-initialise-1">initialise</a>()</code> starts the engine from. A project left out for the window is in neither the description nor anything made from it (its <code>project.json</code>, native modules and game assembly are not loaded); <code>plan.unanswered</code> names it. Fails as either of the two does.</p>

#### `pump_frame` {#function-pump-frame}

<div class="function-declaration" id="function-pump-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; pump_frame();</code></pre></div>

<p>Runs one engine frame (the frame layer ticks the context) and applies a pending project restart afterwards. Tests and the headless runner pump with it.</p>

#### `quit_requested` {#function-quit-requested}

<div class="function-declaration" id="function-quit-requested-1"><pre><code>[[<span class="na">deprecated</span>(<span class="s">"use is_quit_requested()"</span>)]] [[<span class="na">nodiscard</span>]] <span class="k">bool</span> quit_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The former name of <code><a href="#function-is-quit-requested-1">is_quit_requested</a>()</code>, kept for one wave; returns <code><a href="#function-is-quit-requested-1">is_quit_requested</a>()</code>.</p>

#### `records_recent_projects` {#function-records-recent-projects}

<div class="function-declaration" id="function-records-recent-projects-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> records_recent_projects(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a session with these options records the projects it opens in the user&#x27;s recent list: <code>options.recordRecentProjects</code> when it is set, otherwise a windowed editor run by a person, not --headless, --exec or --export (scripted and CI runs leave the list alone). Exposed for tests.</p>

#### `request_close_project` {#function-request-close-project}

<div class="function-declaration" id="function-request-close-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_close_project() <span class="k">override</span>;</code></pre></div>

<p>Schedules the restart without a project, onto the start screen. Refused while a project&#x27;s file is being renamed. When the engine cannot start without a project, the one before comes back in the mode it was open in.</p>

#### `request_open_project` {#function-request-open-project}

<div class="function-declaration" id="function-request-open-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_open_project(
    <span class="k">const</span> std::filesystem::path &amp;directory,
    <a href="../project-trust.html#symbol-project-open-mode">project_open_mode</a> mode = project_open_mode::TRUSTED) <span class="k">override</span>;</code></pre></div>

<p>Checks <code>project.json</code> in the directory, then that the project is trusted (<code>PROJECT_NOT_TRUSTED</code> otherwise, and nothing is scheduled), then schedules the engine restart over it for the next frame boundary. A project whose trust is revoked before that boundary is not opened: the restart is dropped with a <code>WARN</code> and the editor stays on the project it has. <code>SAFE_MODE</code> asks for no trust. When the project cannot be opened, the one before comes back in the mode it was open in.</p>

#### `request_project_rename` {#function-request-project-rename}

<div class="function-declaration" id="function-request-project-rename-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_project_rename(
    std::shared_ptr&lt;<span class="k">const</span> <a href="../editor-context.html">project_rename</a>&gt; request,
    <a href="../project-trust.html#symbol-project-open-mode">project_open_mode</a> mode = project_open_mode::TRUSTED) <span class="k">override</span>;</code></pre></div>

#### `request_quit` {#function-request-quit}

<div class="function-declaration" id="function-request-quit-1"><pre><code><span class="k">void</span> request_quit(
    <span class="k">int</span> exitCode) <span class="k">override</span>;</code></pre></div>

#### `resolve_startup_project` {#function-resolve-startup-project}

<div class="function-declaration" id="function-resolve-startup-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="startup-project.html">startup_project</a>&gt; resolve_startup_project(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options,
    <a href="../project-trust/project-trust.html">project_trust</a> &amp;trust);</code></pre></div>

<p>What <code><a href="#function-initialise-1">initialise</a>()</code> does about <code>options.projectPath</code>, decided before any engine exists. No project named: nothing to open, nothing to ask. <code>options.safeMode</code>: the project is the one to open, in Safe Mode, and <code>trust</code> is neither read nor changed. <code>options.trustProject</code> first records a session answer in <code>trust</code> (&quot;command line&quot;). A project <code>trust</code> holds an answer for is the one to open. One nobody answered for is left out and named as unanswered where <code><a href="#function-can-ask-about-trust-1">can_ask_about_trust</a>(options)</code> holds; everywhere else the call fails with <code>PROJECT_NOT_TRUSTED</code>, and the message names the project and the ways to answer. Fails as <code>project_trust::trust</code> does when --trust-project names a path that has no key. Whether the folder holds a project is not looked at here (<code>make_engine_desc</code> does that first).</p>

#### `run` {#function-run}

<div class="function-declaration" id="function-run-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">int</span> run();</code></pre></div>

<p>--export: runs <code>project.export</code> and returns 0 or 1. --exec: runs the requests <code><a href="#function-initialise-1">initialise</a>()</code> parsed and returns the headless runner&#x27;s exit code (2 when --out cannot be written). --export wins when both are given. Otherwise frames until quit; returns the exit code. A headless --ai-stdio session without a TCP server quits by itself and returns 0 once standard input has ended and every request that arrived before is answered (a pending one with <code>TIMEOUT</code> at the latest).</p>

#### `server` {#function-server}

<div class="function-declaration" id="function-server-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/protocol-server/protocol-server.html">protocol_server</a> &amp;server() <span class="k">noexcept</span>;</code></pre></div>

#### `show_startup` {#function-show-startup}

<div class="function-declaration" id="function-show-startup-1"><pre><code><span class="k">void</span> show_startup(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options,
    std::shared_ptr&lt;<a href="../editor-application.html">startup_window</a>&gt; window);</code></pre></div>

<p>Installs the windowed host&#x27;s startup display before <code><a href="#function-initialise-1">initialise</a>()</code>. Command and protocol launches ignore it. The same display covers subsequent project switches.</p>

#### `shutdown` {#function-shutdown}

<div class="function-declaration" id="function-shutdown-1"><pre><code><span class="k">void</span> shutdown();</code></pre></div>

<p>Stops the server and shuts the engine down (idempotent).</p>

#### `startup_problem` {#function-startup-problem}

<div class="function-declaration" id="function-startup-problem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;startup_problem() <span class="k">const</span> <span class="k">noexcept</span> <span class="k">override</span>;</code></pre></div>

<p>The sentence that says why --project could not be opened when the editor started on the start screen instead (<code>falls_back_to_start_screen</code>): &quot;The project &#x27;&lt;folder&gt;&#x27; could not be opened: &lt;reason&gt;&quot;. Later, why a restart over another project was dropped, why an old project could not be renamed, or why the engine did not start over another project. Empty otherwise, and again once a <code>project.open</code> restarted the engine.</p>

#### `startup_scene_warning` {#function-startup-scene-warning}

<div class="function-declaration" id="function-startup-scene-warning-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../engine/core/json/document/json-document.html">core::json::document</a>&gt; startup_scene_warning() <span class="k">const</span>;</code></pre></div>

<p>The data of the <code>warning</code> event that reports a startup scene the running engine could not load: {code: &quot;<code>STARTUP_SCENE_FAILED</code>&quot;, message}, the message being the engine&#x27;s (<code>engine::application::startup_scene_failure</code>). nullopt when the scene loaded, when the project names none, or without an engine. The headless runner writes it as the first line of its output; after a <code>project.open</code> restart the application emits it to every client by itself.</p>

#### `ticks` {#function-ticks}

<div class="function-declaration" id="function-ticks-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u32">u32</a> ticks() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Frames pumped since <code><a href="#function-initialise-1">initialise</a>()</code>.</p>

#### `trust` {#function-trust}

<div class="function-declaration" id="function-trust-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-trust/project-trust.html">project_trust</a> &amp;trust() <span class="k">noexcept</span>;</code></pre></div>

<p>The answers about which projects this application opens. Valid before <code><a href="#function-initialise-1">initialise</a>()</code> and across engine restarts; the context&#x27;s <code><a href="#function-trust-1">trust</a>()</code> points at it.</p>

#### `user_config_directory_for` {#function-user-config-directory-for}

<div class="function-declaration" id="function-user-config-directory-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::filesystem::path user_config_directory_for(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options);</code></pre></div>

<p>The user configuration folder the options select: --user-config made absolute against the working folder and lexically normal when given, otherwise <code>platform::user_config_directory()</code>. Empty, after one <code>WARN</code>, when none can be resolved: the editor then keeps its user settings and its recent projects in memory only. Never fails. Exposed for tests.</p>

### Private

#### `apply_pending_project_open` {#function-apply-pending-project-open}

<div class="function-declaration" id="function-apply-pending-project-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; apply_pending_project_open();</code></pre></div>

#### `boot_engine` {#function-boot-engine}

<div class="function-declaration" id="function-boot-engine-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; boot_engine(
    <a href="../../../engine/engine/application-desc/application-desc.html">engine::application_desc</a> desc);</code></pre></div>

<p>The one place an engine starts. <code>PROJECT_NOT_TRUSTED</code>, before anything of the project is touched, for a description that runs the code of a project nobody answered for.</p>

#### `engine_settings` {#function-engine-settings}

<div class="function-declaration" id="function-engine-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../user-settings/editor-user-settings.html">editor_user_settings</a> &amp;engine_settings() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The user settings an engine start reads: the context&#x27;s, or before there is one what the settings file held as <code><a href="#function-initialise-1">initialise</a>()</code> began.</p>

#### `load_user_configuration` {#function-load-user-configuration}

<div class="function-declaration" id="function-load-user-configuration-1"><pre><code><span class="k">void</span> load_user_configuration();</code></pre></div>

<p>Resolves the user configuration folder and hands it and the settings it holds to the new context.</p>

#### `make_startup_desc` {#function-make-startup-desc}

<div class="function-declaration" id="function-make-startup-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/engine/application-desc/application-desc.html">engine::application_desc</a>&gt; make_startup_desc(
    <span class="k">const</span> <a href="../editor-options/editor-options.html">editor_options</a> &amp;options);</code></pre></div>

<p><code>make_engine_desc</code> over <code>options.projectPath</code>, or, when that fails because of the project alone and <code><a href="#function-falls-back-to-start-screen-1">falls_back_to_start_screen</a>()</code> says so, the configuration without a project, with <code>mStartupProblem</code> set and <code>mOptions.projectPath</code> cleared for the start screen; <code><a href="#function-initialise-1">initialise</a>()</code> logs the one ERROR once the run&#x27;s log file is held.</p>

#### `remember_open_project` {#function-remember-open-project}

<div class="function-declaration" id="function-remember-open-project-1"><pre><code><span class="k">void</span> remember_open_project();</code></pre></div>

<p>Records the context&#x27;s open project as the most recent one when <code><a href="#function-records-recent-projects-1">records_recent_projects</a>()</code> says so: in the file of the user configuration folder, whose recent list the context then adopts (keeping its own theme), or, without a folder or when the file cannot be written (one <code>WARN</code>), in the context&#x27;s list alone.</p>

#### `require_trusted` {#function-require-trusted}

<div class="function-declaration" id="function-require-trusted-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; require_trusted(
    <span class="k">const</span> std::filesystem::path &amp;projectPath) <span class="k">const</span>;</code></pre></div>

#### `run_exec` {#function-run-exec}

<div class="function-declaration" id="function-run-exec-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">int</span> run_exec();</code></pre></div>

#### `run_export` {#function-run-export}

<div class="function-declaration" id="function-run-export-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">int</span> run_export();</code></pre></div>

#### `start_engine` {#function-start-engine}

<div class="function-declaration" id="function-start-engine-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_engine(
    <span class="k">const</span> std::filesystem::path &amp;projectPath,
    <a href="../project-trust.html#symbol-project-open-mode">project_open_mode</a> mode);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
