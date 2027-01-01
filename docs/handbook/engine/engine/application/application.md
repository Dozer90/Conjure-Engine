---
kind: class
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [application.h](../application.md)

# application
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/application.h` |
| Source File Path | `engine/src/engine/application.cpp` |
| C++ guides | [The frame, layers and time](../guides/frame-layers-and-time.md), [Engine: the application and the frame](../guides/index.md), [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
class CONJURE_API application
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> application(
    <a href="../application-desc/application-desc.html">application_desc</a> desc);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~application();</code></td><td>Shuts down when the owner forgot (shutdown is idempotent).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mClock</code></td><td><code class="signature"><a href="../../core/clock/clock.html">core::clock</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../engine-context/engine-context.html">engine_context</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDesc</code></td><td><code class="signature"><a href="../application-desc/application-desc.html">application_desc</a></code></td><td>—</td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExitCode</code></td><td><code class="signature"><a href="../exit-code.html#symbol-exit-code">exit_code</a></code></td><td><code class="signature">exit_code::OK</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFixedClock</code></td><td><code class="signature"><a href="../fixed-step-clock/fixed-step-clock.html">fixed_step_clock</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Fixed<wbr>Steps<wbr>Pending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Forced<wbr>Step<wbr>Carry</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Framed<wbr>Screen</code></td><td><code class="signature"><a href="../game-screen/game-screen.html">game_screen</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrameLoop</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../application.html">frame_<wbr>loop</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Game<wbr>Aspect<wbr>Ratio</code></td><td><code class="signature"><a href="../aspect-ratio/aspect-ratio.html">aspect_ratio</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Game<wbr>Disabled<wbr>Cursor</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGameInput</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../platform/event.html#symbol-input-event">platform::<wbr>input_<wbr>event</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Game<wbr>Input<wbr>Generation</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGamePicture</code></td><td><code class="signature"><a href="../game-screen/game-picture.html">game_picture</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Game<wbr>Ui<wbr>Surface</code></td><td><code class="signature"><a href="../ui-event-router/game-ui-surface.html">game_ui_surface</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInFrame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>In<wbr>Ui<wbr>Callback</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLayers</code></td><td><code class="signature"><a href="../layer-stack/layer-stack.html">layer_stack</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Main<wbr>Thread<wbr>Queue</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../application.html">main_<wbr>thread_<wbr>queue</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOwnedClock</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../../core/clock/clock.html">core::<wbr>clock</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPacer</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../application.html">frame_<wbr>pacer</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Fixed<wbr>Steps</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Time<wbr>Scale</code></td><td><code class="signature"><a href="../../core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Quit<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Refused<wbr>Subsystems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="application-refused-subsystem.html">refused_<wbr>subsystem</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Released<wbr>Cursor</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../platform/window.html#symbol-cursor-mode">platform::<wbr>cursor_<wbr>mode</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Runtime<wbr>Components</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../core/runtime-loading.html#symbol-runtime-component">core::<wbr>runtime_<wbr>component</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sent<wbr>Input<wbr>Active</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSentPointer</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mServices</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../application.html">engine_<wbr>services</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Simulation<wbr>Mode</code></td><td><code class="signature"><a href="../application.html#symbol-simulation-mode">simulation_mode</a></code></td><td><code class="signature">simulation_<wbr>mode::<wbr>RUNNING</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Started<wbr>Subsystem<wbr>Count</code></td><td><code class="signature"><a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Startup<wbr>Scene<wbr>Failure</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../core/error/error.html">core::<wbr>error</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature"><a href="../application.html#symbol-application-state">application_state</a></code></td><td><code class="signature">application_<wbr>state::<wbr>CREATED</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStats</code></td><td><code class="signature"><a href="../frame-stats/frame-stats.html">frame_stats</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSubsystems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../engine-subsystem/engine-subsystem.html">engine_<wbr>subsystem</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTime</code></td><td><code class="signature"><a href="../engine-time/engine-time.html">engine_time</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Time<wbr>Scale<wbr>Pending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUiCapture</code></td><td><code class="signature"><a href="../ui-event-router.html#symbol-ui-capture-flags">ui_capture_flags</a></code></td><td><code class="signature">ui_<wbr>capture_<wbr>flags::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUiRouter</code></td><td><code class="signature"><a href="../ui-event-router/ui-event-router.html">ui_event_router</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>User<wbr>Subsystem<wbr>Begin</code></td><td><code class="signature"><a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>User<wbr>Subsystem<wbr>Count</code></td><td><code class="signature"><a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>User<wbr>Subsystems</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../engine-subsystem/engine-subsystem.html">engine_<wbr>subsystem</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Using<wbr>Sent<wbr>Pointer</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_subsystem` {#function-add-subsystem}

<div class="function-declaration" id="function-add-subsystem-1"><pre><code><span class="k">void</span> add_subsystem(
    std::unique_ptr&lt;<a href="../engine-subsystem/engine-subsystem.html">engine_subsystem</a>&gt; subsystem);</code></pre></div>

<p>An executable adds its subsystems before <code><a href="#function-initialise-1">initialise</a>()</code> only; afterwards the call asserts and is ignored. A <code>null</code> pointer asserts and is ignored. Startup order: the built-in adapters, the modules step (15), then the ones added here in push order (step 16); shutdown reverses it. A module cannot add one yet (issue #351): called from a module&#x27;s entry or onActivated, through the <code><a href="application.html">application</a></code> service, the subsystem never starts and the module&#x27;s load fails with a message that says so (<code>module_manager::refuse_loading</code>). The object lives until the module has run its last code, so the rest of the module&#x27;s entry or onActivated and its onDeactivating may still use it.</p>

#### `cancel_fixed_steps` {#function-cancel-fixed-steps}

<div class="function-declaration" id="function-cancel-fixed-steps-1"><pre><code><span class="k">void</span> cancel_fixed_steps() <span class="k">noexcept</span>;</code></pre></div>

<p>Drops a <code>step_fixed</code> request the next frame has not consumed yet, so that frame runs as the simulation mode says, and the fraction of a step scaled forced steps carried. Editor <code>play.stop</code> calls it: a forced step overrides <code>PAUSED</code>, and a step left behind would run the simulation over the restored editing scene. Without a request it only drops the carried fraction.</p>

#### `clear_game_input` {#function-clear-game-input}

<div class="function-declaration" id="function-clear-game-input-1"><pre><code><span class="k">void</span> clear_game_input() <span class="k">noexcept</span>;</code></pre></div>

<p>Drops waiting events and releases controls in both the game UI and gameplay. Main thread only.</p>

#### `clear_trail` {#function-clear-trail}

<div class="function-declaration" id="function-clear-trail-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; clear_trail(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> owner);</code></pre></div>

<p>Forget this object&#x27;s live trail, for instance after a warp. Main thread only.</p>

#### `clock` {#function-clock}

<div class="function-declaration" id="function-clock-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/clock/clock.html">core::clock</a> &amp;clock() <span class="k">noexcept</span>;</code></pre></div>

<p>The clock frames are timed with: the injected override or the owned steady clock.</p>

#### `context` {#function-context}

<div class="function-declaration" id="function-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../engine-context/engine-context.html">engine_context</a> &amp;context() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-context-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../engine-context/engine-context.html">engine_context</a> &amp;context() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `current_exit_code` {#function-current-exit-code}

<div class="function-declaration" id="function-current-exit-code-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../exit-code.html#symbol-exit-code">exit_code</a> current_exit_code() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The exit code <code><a href="#function-run-1">run</a>()</code> will return (<code>OK</code> until a quit request or a failure).</p>

#### `current_game_screen` {#function-current-game-screen}

<div class="function-declaration" id="function-current-game-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../game-screen/game-screen.html">game_screen</a> current_game_screen() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The screen of the game as it is now: the picture <code>set_game_picture</code> set, else a headless runtime&#x27;s off-screen target (<code>rendering.offscreenWidth</code> x offscreenHeight, its corner at the window&#x27;s), else the window&#x27;s framebuffer. The last two are framed (<code>framed_screen</code>), in a runtime to <code>window.aspectRatio</code> and in an editor to <code>set_game_aspect_ratio</code>&#x27;s; a host frames its picture before it sets it. Scripts, camera picking, the game UI and debug text all take the size of the picture and the map from window coordinates from here. Main thread only.</p>

#### `current_game_ui_surface` {#function-current-game-ui-surface}

<div class="function-declaration" id="function-current-game-ui-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../ui-event-router/game-ui-surface.html">game_ui_surface</a> &amp;current_game_ui_surface() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The surface <code>set_game_ui_surface</code> last set; <code>WINDOW</code> by default.</p>

#### `current_simulation_mode` {#function-current-simulation-mode}

<div class="function-declaration" id="function-current-simulation-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../application.html#symbol-simulation-mode">simulation_mode</a> current_simulation_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `current_ui_event_router` {#function-current-ui-event-router}

<div class="function-declaration" id="function-current-ui-event-router-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../ui-event-router/ui-event-router.html">ui_event_router</a> *current_ui_event_router() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The router <code>set_ui_event_router</code> installed; <code>nullptr</code> without one. The game UI runtime reads it when it shuts down, so it removes only its own router and never one a later installer put in its place.</p>

#### `desc` {#function-desc}

<div class="function-declaration" id="function-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../application-desc/application-desc.html">application_desc</a> &amp;desc() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The descriptor the <code><a href="application.html">application</a></code> was built from (the project lives in it).</p>

#### `emit_particles` {#function-emit-particles}

<div class="function-declaration" id="function-emit-particles-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; emit_particles(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> owner,
    <a href="../../core/types.html#symbol-u32">u32</a> count);</code></pre></div>

<p>Queue 1 to 4096 births at the current pose for the next fixed step. A disabled emitter or a time scale of zero ignores the request. A dead entity or a missing component is an error. Main thread only.</p>

#### `end_game_cursor` {#function-end-game-cursor}

<div class="function-declaration" id="function-end-game-cursor-1"><pre><code><span class="k">void</span> end_game_cursor(
    <span class="k">bool</span> hostHoldsPointer = false);</code></pre></div>

<p>The game ended while its host goes on (the editor&#x27;s Stop): a mode kept for it is dropped, and the window returns to <code>NORMAL</code> unless the host owns the current mode for an interaction. Main thread only.</p>

#### `engine_directory` {#function-engine-directory}

<div class="function-declaration" id="function-engine-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] std::filesystem::path engine_directory() <span class="k">const</span>;</code></pre></div>

<p>The directory of the running executable (absolute). The engine finds what ships with it next to the executable: shaders/, managed/, engine/ and its plugins.</p>

#### `fixed_steps_pending` {#function-fixed-steps-pending}

<div class="function-declaration" id="function-fixed-steps-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> fixed_steps_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True from <code><a href="#function-step-fixed-1">step_fixed</a>()</code> until the frame that runs it has taken the request (its step 1), or until <code><a href="#function-cancel-fixed-steps-1">cancel_fixed_steps</a>()</code>. Once it is <code>false</code> after a <code><a href="#function-step-fixed-1">step_fixed</a>()</code>, the forced frame has run or is running. The editor&#x27;s <code>play.step</code> answers on it: under the scaled rule the frame may run no fixed step at all.</p>

#### `game_cursor_mode` {#function-game-cursor-mode}

<div class="function-declaration" id="function-game-cursor-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../platform/window.html#symbol-cursor-mode">platform::cursor_mode</a> game_cursor_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The mode the game has: the one it last asked for while its cursor is released, else the window&#x27;s.</p>

#### `game_cursor_released` {#function-game-cursor-released}

<div class="function-declaration" id="function-game-cursor-released-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> game_cursor_released() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True from <code><a href="#function-release-game-cursor-1">release_game_cursor</a>()</code> to <code><a href="#function-return-game-cursor-1">return_game_cursor</a>()</code>, <code><a href="#function-end-game-cursor-1">end_game_cursor</a>()</code> or <code><a href="#function-shutdown-1">shutdown</a>()</code>.</p>

#### `game_input_generation` {#function-game-input-generation}

<div class="function-declaration" id="function-game-input-generation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> game_input_generation() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A delayed release belongs only to the generation in which its press was sent.</p>

#### `game_ui_has_list` {#function-game-ui-has-list}

<div class="function-declaration" id="function-game-ui-has-list-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> game_ui_has_list() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last frame drew the game UI onto the game picture (it extracted a list with at least one command): the editor&#x27;s Game panel shows the picture for it when no camera draws the game. False without a UI subsystem, before the first frame and after <code><a href="#function-shutdown-1">shutdown</a>()</code>.</p>

#### `initialise` {#function-initialise}

<div class="function-declaration" id="function-initialise-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; initialise();</code></pre></div>

<p>Starts every subsystem in the documented order. On the first failure the already-started subsystems are shut down in reverse and the error is returned; the object is then reusable. <code>ALREADY_INITIALISED</code> when the state is not <code>CREATED</code> or <code>STOPPED</code>. Step 1 holds <code>engine_config::logFile</code> with <code>core::log::hold_log_file</code> until the failure or <code><a href="#function-shutdown-1">shutdown</a>()</code>: a file a host holds as well (the editor across a project restart) goes on through the host&#x27;s sink, and a file the process held before (an earlier start of this or another <code><a href="application.html">application</a></code>) is appended to instead of emptied.</p>

#### `inject_render_failure` {#function-inject-render-failure}

<div class="function-declaration" id="function-inject-render-failure-1"><pre><code><span class="k">void</span> inject_render_failure(
    <a href="../../core/error/error.html">core::error</a> error,
    <a href="../../core/types.html#symbol-u32">u32</a> frameCount);</code></pre></div>

<p>Makes the next <code>frameCount</code> <code>render_frame</code> results fail with <code>error</code> (the renderer still runs; its result is replaced). Drives the failure rules in headless tests the way <code>rhi::device::simulate_device_loss()</code> drives device loss. Ignored (asserted) when not <code>RUNNING</code>; no effect without a renderer.</p>

#### `is_inside_frame` {#function-is-inside-frame}

<div class="function-declaration" id="function-is-inside-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_inside_frame() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a <code><a href="#function-step-frame-1">step_frame</a>()</code> is executing (module loading is refused inside a frame).</p>

#### `is_quit_requested` {#function-is-quit-requested}

<div class="function-declaration" id="function-is-quit-requested-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_quit_requested() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `layers` {#function-layers}

<div class="function-declaration" id="function-layers-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layer-stack/layer-stack.html">layer_stack</a> &amp;layers() <span class="k">noexcept</span>;</code></pre></div>

#### `managed_directory` {#function-managed-directory}

<div class="function-declaration" id="function-managed-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] std::filesystem::path managed_directory() <span class="k">const</span>;</code></pre></div>

<p>The directory holding <code>Conjure.Managed.dll</code> and the bootstrap, always absolute: the configuration&#x27;s <code>scripting.managedDirectory</code> when set (a relative one is taken against the current directory), otherwise <code><a href="#function-engine-directory-1">engine_directory</a>()</code> / &quot;managed&quot;. The script host starts from it, and a tool that builds game scripts hands it to MSBuild as ConjureManagedDir (the editor&#x27;s <code>script.compile</code>), so both always mean the same SDK.</p>

#### `pending_time_scale` {#function-pending-time-scale}

<div class="function-declaration" id="function-pending-time-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f32">f32</a> pending_time_scale() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The scale the next frame runs at: a request no frame has applied yet, else the current scale (<code>engine_time::timeScale</code>). A script reads it so a scale set in the frame it runs in shows at once.</p>

#### `post_to_main_thread` {#function-post-to-main-thread}

<div class="function-declaration" id="function-post-to-main-thread-1"><pre><code><span class="k">void</span> post_to_main_thread(
    std::function&lt;<span class="k">void</span>()&gt; task);</code></pre></div>

<p>Thread-safe. The task runs on the main thread before the next <code>FRAME_BEGIN</code> (frame step 4); a task posted during the drain runs in the next frame. Pending tasks are dropped at shutdown.</p>

#### `preview_world` {#function-preview-world}

<div class="function-declaration" id="function-preview-world-1"><pre><code><span class="k">void</span> preview_world(
    std::shared_ptr&lt;<a href="../../ecs/world/world.html">ecs::world</a>&gt; preview);</code></pre></div>

<p>Extracts this frame&#x27;s editor views from a separate, already posed world sharing this <code><a href="application.html">application</a></code>&#x27;s registry. Keeps the document alive until extraction, even on a Back click.</p>

#### `queue_game_input` {#function-queue-game-input}

<div class="function-declaration" id="function-queue-game-input-1"><pre><code><span class="k">void</span> queue_game_input(
    <span class="k">const</span> <a href="../../platform/event.html#symbol-input-event">platform::input_event</a> &amp;event);</code></pre></div>

<p>Sends one event to the game at frame step 3, after window events. It goes through the game&#x27;s bars and UI, bypassing the editor&#x27;s layers. Positions use logical window coordinates. Main thread only.</p>

#### `read_back_offscreen` {#function-read-back-offscreen}

<div class="function-declaration" id="function-read-back-offscreen-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/image/image.html">core::image</a>&gt; read_back_offscreen();</code></pre></div>

<p>Reads the off-screen target of a headless runtime back as an RGBA8 image of <code>rendering.offscreenWidth</code> x offscreenHeight: what the latest frame that drew a camera view or the game UI with no camera left in it, with <code>rendering.offscreenDebugView</code> applied to camera views. With no camera the game UI draws on the picture cleared to opaque black; a frame with neither a camera nor game UI leaves the target as it was, so the image is the older picture. Waits for the GPU. Main thread only (asserted on every call). Fails with core <code>UNSUPPORTED</code> in a build without the renderer (<code>CONJURE_WITH_RENDERER</code> off); <code>engine_error::NOT_AVAILABLE</code> when there is no target (not <code>RUNNING</code>, rendering off, the <code>null</code> device, a 0 x 0 size, the editor); core <code>INVALID_STATE</code> while no frame has drawn into the target (before the first <code>step_frame</code>, or neither a camera nor game UI so far); otherwise with what <code>renderer::read_back</code> fails with (<code>DEVICE_LOST</code> among others).</p>

#### `release_game_cursor` {#function-release-game-cursor}

<div class="function-declaration" id="function-release-game-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; release_game_cursor();</code></pre></div>

<p>Takes the cursor from a game that shares its window with a host, and shows it (<code>cursor_mode::NORMAL</code>). The game goes on and reads the mode it asked for; however often it asks again, the cursor stays the host&#x27;s until <code><a href="#function-return-game-cursor-1">return_game_cursor</a>()</code>. The editor&#x27;s Shift+<code>F1</code>. Does nothing while it is released.</p>

#### `request_quit` {#function-request-quit}

<div class="function-declaration" id="function-request-quit-1"><pre><code><span class="k">void</span> request_quit(
    <a href="../exit-code.html#symbol-exit-code">exit_code</a> code = exit_code::OK) <span class="k">noexcept</span>;</code></pre></div>

<p>Asks <code><a href="#function-run-1">run</a>()</code> to stop after the current frame; the first code wins unless a later one is worse (<code>OK</code> &lt; <code>INIT_FAILURE</code> &lt; <code>RUNTIME_FAILURE</code> &lt; ... in enumerator order).</p>

#### `request_time_scale` {#function-request-time-scale}

<div class="function-declaration" id="function-request-time-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_time_scale(
    <a href="../../core/types.html#symbol-f32">f32</a> timeScale);</code></pre></div>

<p>Requests <code>engine_time::timeScale</code> for the frames from the next one on (D37): the frame loop applies it at frame step 1, before <code>begin_frame</code> reads the scale, so the running frame keeps the scale it started with. Unlike <code>set_time_scale</code>, the configured scale (<code>engine_config::time.timeScale</code>) is left alone, so <code>restore_configured_time_scale</code> can return to it. The last request before a frame starts wins. A game&#x27;s script sets it (<code>time_set_scale</code>) to pause or slow its world; <code>UPDATE</code> still runs at a scale of 0, with no fixed steps. Fails with core <code>INVALID_ARGUMENT</code>, and changes nothing, for a negative or non-finite scale. Main thread only.</p>

#### `restore_configured_time_scale` {#function-restore-configured-time-scale}

<div class="function-declaration" id="function-restore-configured-time-scale-1"><pre><code><span class="k">void</span> restore_configured_time_scale() <span class="k">noexcept</span>;</code></pre></div>

<p>Requests the configured scale (<code>engine_config::time.timeScale</code>) for the frames from the next one on, replacing any pending request: the editor&#x27;s Play and Stop call it, so a game&#x27;s last time scale never outlives its play session. Main thread only.</p>

#### `return_game_cursor` {#function-return-game-cursor}

<div class="function-declaration" id="function-return-game-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; return_game_cursor();</code></pre></div>

<p>Gives the cursor back to the game in the mode it asked for last. The next mouse move has no delta, and in a mode whose pointer shows the UI router and the input state learn where it is now, since the host may have kept the moves. It is the game&#x27;s again even where the window refuses the mode. Does nothing while it is not released.</p>

#### `run` {#function-run}

<div class="function-declaration" id="function-run-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">int</span> run();</code></pre></div>

<p>Frames until quit or maxFrames, then <code><a href="#function-shutdown-1">shutdown</a>()</code>. Returns the process exit code; a <code>step_frame</code> failure logs, sets <code>RUNTIME_FAILURE</code> and stops. <code>INIT_FAILURE</code> when the <code><a href="application.html">application</a></code> was never initialised (the caller forgot <code><a href="#function-initialise-1">initialise</a>()</code>).</p>

#### `set_game_aspect_ratio` {#function-set-game-aspect-ratio}

<div class="function-declaration" id="function-set-game-aspect-ratio-1"><pre><code><span class="k">void</span> set_game_aspect_ratio(
    <span class="k">const</span> <a href="../aspect-ratio/aspect-ratio.html">aspect_ratio</a> &amp;ratio) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the ratio <code><a href="#function-current-game-screen-1">current_game_screen</a>()</code> frames an editor&#x27;s window to while no host shows the game&#x27;s picture. A headless editor, which has no Game panel, sets its project&#x27;s every frame, so scripts, picking and the game UI measure in the picture an exported game has in a window of that size. A runtime frames to <code>window.aspectRatio</code> and never calls this; <code><a href="#function-shutdown-1">shutdown</a>()</code> clears it. Main thread only.</p>

#### `set_game_cursor_mode` {#function-set-game-cursor-mode}

<div class="function-declaration" id="function-set-game-cursor-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_game_cursor_mode(
    <a href="../../platform/window.html#symbol-cursor-mode">platform::cursor_mode</a> mode);</code></pre></div>

<p>The cursor mode the game asks for (<code>Input.CursorMode</code>). It is the window&#x27;s at once, unless <code><a href="#function-release-game-cursor-1">release_game_cursor</a>()</code> took the cursor from the game: then it is kept for <code><a href="#function-return-game-cursor-1">return_game_cursor</a>()</code> and the call succeeds. Repeating <code>NORMAL</code> leaves a host&#x27;s pointer lock alone. Fails as <code>window::set_cursor_mode</code> does, and with <code>NOT_AVAILABLE</code> before <code><a href="#function-initialise-1">initialise</a>()</code>. Main thread only.</p>

#### `set_game_picture` {#function-set-game-picture}

<div class="function-declaration" id="function-set-game-picture-1"><pre><code><span class="k">void</span> set_game_picture(
    <span class="k">const</span> <a href="../game-screen/game-picture.html">game_picture</a> &amp;picture) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets where a host shows the game&#x27;s picture in the window and its size in pixels, which <code><a href="#function-current-game-screen-1">current_game_screen</a>()</code> reports from then on: the editor&#x27;s Game panel sets it every frame it is open, also while editing and behind another tab, so a game that starts reads the size it is shown at. Until the panel was open once, the screen is the editor&#x27;s window. A picture stays until the next call: a closed panel&#x27;s last one remains the game&#x27;s screen. A picture without area gives the screen back to the window, as a runtime, which never calls this, has it; <code><a href="#function-shutdown-1">shutdown</a>()</code> does so too. Main thread only.</p>

#### `set_game_ui_surface` {#function-set-game-ui-surface}

<div class="function-declaration" id="function-set-game-ui-surface-1"><pre><code><span class="k">void</span> set_game_ui_surface(
    <span class="k">const</span> <a href="../ui-event-router/game-ui-surface.html">game_ui_surface</a> &amp;surface) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets where the game&#x27;s picture sits in the window and how window coordinates map to its pixels: the editor&#x27;s Game panel sets a <code>PICTURE</code> surface every frame it draws while a game runs (<code>PLAYING</code> or <code>PAUSED</code>) and a <code>HIDDEN</code> one while it is hidden or closed, has no area, or no game runs (editing). A runtime never sets it and keeps the <code>WINDOW</code> surface, the game&#x27;s whole picture (<code>current_game_screen</code>); <code><a href="#function-shutdown-1">shutdown</a>()</code> restores <code>WINDOW</code>. Main thread only.</p>

#### `set_line_points` {#function-set-line-points}

<div class="function-declaration" id="function-set-line-points-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_line_points(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> owner,
    std::span&lt;<span class="k">const</span> <a href="../../core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt; points);</code></pre></div>

<p>Override local points until reset with an empty span. Main thread only.</p>

#### `set_simulation_mode` {#function-set-simulation-mode}

<div class="function-declaration" id="function-set-simulation-mode-1"><pre><code><span class="k">void</span> set_simulation_mode(
    <a href="../application.html#symbol-simulation-mode">simulation_mode</a> mode) <span class="k">noexcept</span>;</code></pre></div>

#### `set_time_scale` {#function-set-time-scale}

<div class="function-declaration" id="function-set-time-scale-1"><pre><code><span class="k">void</span> set_time_scale(
    <a href="../../core/types.html#symbol-f32">f32</a> timeScale) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets <code>engine_time::timeScale</code> from the next frame on, and the configured scale with it; negative and non-finite values (NaN, infinity) become zero. The call wins over a <code>request_time_scale</code> or <code>restore_configured_time_scale</code> made before it that no frame has applied yet: that request is dropped.</p>

#### `set_ui_event_router` {#function-set-ui-event-router}

<div class="function-declaration" id="function-set-ui-event-router-1"><pre><code><span class="k">void</span> set_ui_event_router(
    <a href="../ui-event-router/ui-event-router.html">ui_event_router</a> *router) <span class="k">noexcept</span>;</code></pre></div>

<p>Installs the router frame step 3 offers every event the layer stack did not consume, before the input state sees it; <code>nullptr</code> removes it. Not owned: whoever installs a router removes it before destroying it, and <code><a href="#function-shutdown-1">shutdown</a>()</code> removes it too. Without a router no event is consumed after the layers and <code><a href="#function-ui-capture-1">ui_capture</a>()</code> is <code>NONE</code>. Main thread only; a router may remove itself from inside its own <code>route_event</code>.</p>

#### `shutdown` {#function-shutdown}

<div class="function-declaration" id="function-shutdown-1"><pre><code><span class="k">void</span> shutdown();</code></pre></div>

<p>Shutdown in the documented order. Idempotent; a <code>CREATED</code> <code><a href="application.html">application</a></code> has nothing to do.</p>

#### `start_game_ui` {#function-start-game-ui}

<div class="function-declaration" id="function-start-game-ui-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_game_ui(
    <span class="k">const</span> <a href="../project/ui-project-settings.html">ui_project_settings</a> &amp;settings);</code></pre></div>

<p>Creates the game UI instances the registry <code>settings</code> names (<code>project.json</code> &quot;<code>ui.registry</code>&quot;) starts with, routes the game&#x27;s input to them and draws text that names no family with the settings&#x27; &quot;<code>default_font</code>&quot;. The editor&#x27;s Play calls it before scripts start, with the settings of the project it edits (UI commands change them while the editor runs), so every OnCreate finds the instances presented; a runtime (<code>engine_config::editor</code> <code>false</code>) starts them itself during <code><a href="#function-initialise-1">initialise</a>()</code>, before the startup scene loads, and the editor&#x27;s <code><a href="#function-initialise-1">initialise</a>()</code> starts none. Succeeds and creates nothing without a registry, without a UI subsystem, or when they exist already; fails with <code>NOT_FOUND</code>, the registry load&#x27;s error or <code>INVALID_STATE</code> for an asset that is not a UI registry, creating nothing. Main thread only.</p>

#### `startup_scene_failure` {#function-startup-scene-failure}

<div class="function-declaration" id="function-startup-scene-failure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../../core/error/error.html">core::error</a>&gt; &amp;startup_scene_failure() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Why the startup scene of the last <code><a href="#function-initialise-1">initialise</a>()</code> did not load: <code>STARTUP_SCENE_FAILED</code> with the reason (not a known asset, a source that no longer imports, a load failure). nullopt when it loaded, when none was named, or when startup failed before step 20. A runtime fails <code><a href="#function-initialise-1">initialise</a>()</code> with this error. An editor (<code>engine_config::editor</code>) starts with an empty world instead, so the failure is kept here for whoever reports it: the editor&#x27;s --exec output opens with it. It survives <code><a href="#function-shutdown-1">shutdown</a>()</code> and is cleared by the next <code><a href="#function-initialise-1">initialise</a>()</code>.</p>

#### `state` {#function-state}

<div class="function-declaration" id="function-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../application.html#symbol-application-state">application_state</a> state() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../frame-stats/frame-stats.html">frame_stats</a> &amp;stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `step_fixed` {#function-step-fixed}

<div class="function-declaration" id="function-step-fixed-1"><pre><code><span class="k">void</span> step_fixed(
    <a href="../../core/types.html#symbol-u32">u32</a> fixedSteps) <span class="k">noexcept</span>;</code></pre></div>

<p>Editor <code>play.step</code>: the next frame ignores the clock, takes <code>fixedSteps</code> * fixedDeltaTime as its unscaled delta (never clamped) and leaves the mode <code>PAUSED</code> afterwards. The step honours the time scale: the frame runs <code>floor(fixedSteps * timeScale + carry)</code> fixed steps, and carries the fraction of a step left over to the next forced frame, so a run of forced frames advances fixedTime by the same scaled time as time, to within one fixed step. Paused frames still advance time and not fixedTime. At a time scale of zero the frame advances nothing. At a scale of one or less the count is exact, with no step cap. Above one it stops at the larger of <code>fixedSteps</code> and <code>MAX_SCALED_FIXED_STEPS</code>: a frame cut short there drops the rest and the carried fraction, sets <code>engine_time::droppedFixedTime</code> and logs a <code>WARN</code>, so fixedTime falls behind time by what it dropped.</p>

#### `step_frame` {#function-step-frame}

<div class="function-declaration" id="function-step-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; step_frame();</code></pre></div>

<p>Runs exactly one frame. Public so tests, the editor step button and the AI command server drive the same code as <code><a href="#function-run-1">run</a>()</code>. Returns an error only for unrecoverable runtime failures; <code>NOT_INITIALISED</code> (asserted) when the <code><a href="application.html">application</a></code> is not <code>RUNNING</code>.</p>

<div class="function-declaration" id="function-step-frame-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; step_frame(
    <a href="../../core/types.html#symbol-f64">f64</a> deltaSeconds);</code></pre></div>

<p>As <code><a href="#function-step-frame-1">step_frame</a>()</code>, but <code>deltaSeconds</code> replaces the clock / forced delta for this frame (tests), except on the first frame, which always runs exactly fixedDeltaSeconds so a run is deterministic from frame 0. The value is clamped like any frame delta: a negative or non-finite delta is a zero-length frame.</p>

#### `stop_game_ui` {#function-stop-game-ui}

<div class="function-declaration" id="function-stop-game-ui-1"><pre><code><span class="k">void</span> stop_game_ui() <span class="k">noexcept</span>;</code></pre></div>

<p>Destroys every game UI instance with its subscriptions and queued events. The editor&#x27;s Stop calls it after scripts stop, so OnDestroy can still dispose its subscriptions. Safe when nothing was started and when called twice. Main thread only.</p>

#### `subsystems` {#function-subsystems}

<div class="function-declaration" id="function-subsystems-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::unique_ptr&lt;<a href="../engine-subsystem/engine-subsystem.html">engine_subsystem</a>&gt;&gt; subsystems() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Every subsystem in startup order: the built-in adapters, then the user-added ones. Empty before <code><a href="#function-initialise-1">initialise</a>()</code> and after <code><a href="#function-shutdown-1">shutdown</a>()</code>.</p>

#### `time` {#function-time}

<div class="function-declaration" id="function-time-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../engine-time/engine-time.html">engine_time</a> &amp;time() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `ui_capture` {#function-ui-capture}

<div class="function-declaration" id="function-ui-capture-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../ui-event-router.html#symbol-ui-capture-flags">ui_capture_flags</a> ui_capture() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The capture flags the router settled after this frame&#x27;s last pumped event (frame step 3); <code>NONE</code> without a router, before the first frame and after <code><a href="#function-shutdown-1">shutdown</a>()</code>. Gameplay reads them to skip input the game UI holds.</p>

### Private

#### `apply_game_cursor` {#function-apply-game-cursor}

<div class="function-declaration" id="function-apply-game-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; apply_game_cursor(
    <a href="../../platform/window.html#symbol-cursor-mode">platform::cursor_mode</a> mode);</code></pre></div>

#### `cancel_ui_input` {#function-cancel-ui-input}

<div class="function-declaration" id="function-cancel-ui-input-1"><pre><code><span class="k">void</span> cancel_ui_input() <span class="k">noexcept</span>;</code></pre></div>

#### `drop_refused_subsystems` {#function-drop-refused-subsystems}

<div class="function-declaration" id="function-drop-refused-subsystems-1"><pre><code><span class="k">void</span> drop_refused_subsystems(
    <a href="../../modules/module-types/module-id.html">modules::module_id</a> module);</code></pre></div>

#### `load_startup_scene` {#function-load-startup-scene}

<div class="function-declaration" id="function-load-startup-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_startup_scene();</code></pre></div>

#### `raise_exit_code` {#function-raise-exit-code}

<div class="function-declaration" id="function-raise-exit-code-1"><pre><code><span class="k">void</span> raise_exit_code(
    <a href="../exit-code.html#symbol-exit-code">exit_code</a> code) <span class="k">noexcept</span>;</code></pre></div>

#### `route_ui_event` {#function-route-ui-event}

<div class="function-declaration" id="function-route-ui-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> route_ui_event(
    <span class="k">const</span> <a href="../../platform/event.html#symbol-event">platform::event</a> &amp;event);</code></pre></div>

#### `run_frame` {#function-run-frame}

<div class="function-declaration" id="function-run-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; run_frame(
    std::optional&lt;<a href="../../core/types.html#symbol-f64">f64</a>&gt; deltaOverride);</code></pre></div>

#### `start_core` {#function-start-core}

<div class="function-declaration" id="function-start-core-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_core();</code></pre></div>

#### `start_subsystems` {#function-start-subsystems}

<div class="function-declaration" id="function-start-subsystems-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_subsystems();</code></pre></div>

#### `stop_core` {#function-stop-core}

<div class="function-declaration" id="function-stop-core-1"><pre><code><span class="k">void</span> stop_core();</code></pre></div>

#### `stop_subsystems` {#function-stop-subsystems}

<div class="function-declaration" id="function-stop-subsystems-1"><pre><code><span class="k">void</span> stop_subsystems();</code></pre></div>

#### `take_framed_screen` {#function-take-framed-screen}

<div class="function-declaration" id="function-take-framed-screen-1"><pre><code><span class="k">void</span> take_framed_screen() <span class="k">noexcept</span>;</code></pre></div>

<p>Keeps the screen of a picture with bars beside it, a runtime&#x27;s by its aspect ratio or a host&#x27;s (<code>game_picture::framed</code>), once per event pump: the pointer events of the pump are held against it, and while the window is minimised the picture&#x27;s corner stays where it was.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-apply-anti-aliasing"></a>
<a id="function-apply-anti-aliasing-1"></a>
<!-- doc-legacy-anchors:end -->
