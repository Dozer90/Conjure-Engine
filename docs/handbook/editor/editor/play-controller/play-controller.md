---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [play_controller.h](../play-controller.md)

# play_controller
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/play_controller.h` |
| Source File Path | `engine/src/editor/core/play_controller.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API play_controller
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> play_controller(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~play_controller();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">FILE_<wbr>EDITS_<wbr>LABEL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"File changes during play"</span></code></td><td>The label of the undo entry <code>stop()</code> pushes for the file edits of a play session.</td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../editor-context/editor-context.html">editor_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dirty<wbr>Before<wbr>Play</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEdits</code></td><td><code class="signature"><a href="../play-edit-log/play-edit-log.html">play_edit_log</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ended<wbr>Fixed<wbr>Steps</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ended<wbr>Simulation<wbr>Time</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFileEdits</code></td><td><code class="signature"><a href="../undo-stack/undo-entry.html">undo_entry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastPersist</code></td><td><code class="signature"><a href="../persist-list/persist-report.html">persist_report</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Marker<wbr>Version</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPendingStep</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="play-controller-pending-step.html">pending_<wbr>step</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPersist</code></td><td><code class="signature"><span class="k">mutable</span> <a href="../persist-list/persist-list.html">persist_list</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinsAdded</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>Records</code></td><td><code class="signature"><a href="../../../engine/scene/scene-manager/scene-records.html">scene::scene_records</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>Selected</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selection<wbr>Backup</code></td><td><code class="signature">std::vector&lt;<a href="../../../engine/core/uuid/uuid.html">core::uuid</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Session<wbr>Changes</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Session<wbr>Start<wbr>Fixed<wbr>Step</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Session<wbr>Start<wbr>Fixed<wbr>Time</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Session<wbr>Start<wbr>Frame</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Simulation<wbr>Frames</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSnapshot</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../engine/scene/scene-snapshot/scene-snapshot.html">scene::<wbr>scene_<wbr>snapshot</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Snapshot<wbr>Json</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>std::<wbr>pair&lt;<wbr>core::<wbr>uuid,<wbr> <a href="../../../engine/core/types.html#symbol-u16">u16</a>&gt;,<wbr> <a href="../../../engine/core/json/document/json-document.html">core::<wbr>json::<wbr>document</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sound<wbr>Before<wbr>Play</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../play-controller.html">game_<wbr>sound</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSpriteClips</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>std::<wbr>pair&lt;<wbr>core::<wbr>uuid,<wbr> std::<wbr>string&gt;,<wbr> std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature"><a href="../play-controller.html#symbol-play-state">play_state</a></code></td><td><code class="signature">play_<wbr>state::<wbr>EDITING</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>State<wbr>Changes</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTouched</code></td><td><code class="signature">std::vector&lt;<a href="../../../engine/core/uuid/uuid.html">core::uuid</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUiOrigin</code></td><td><code class="signature"><a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a></code></td><td><code class="signature">edit_<wbr>origin::<wbr>EDITOR</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Warned<wbr>File<wbr>Edit</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Warned<wbr>Unrecorded<wbr>Edit</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply_engine_mode` {#function-apply-engine-mode}

<div class="function-declaration" id="function-apply-engine-mode-1"><pre><code><span class="k">void</span> apply_engine_mode();</code></pre></div>

<p>Puts the engine into the mode the state requires (<code>PAUSED</code> while <code>EDITING</code>): called after the engine is (re)initialised.</p>

#### `can_listen` {#function-can-listen}

<div class="function-declaration" id="function-can-listen-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_listen() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when a preview can use the editor&#x27;s mixer. After Stop the last game voices must fade out and the saved gains return before a looping preview can start.</p>

#### `changed_by` {#function-changed-by}

<div class="function-declaration" id="function-changed-by-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a> changed_by(
    <span class="k">const</span> <a href="../persist-list/persist-entry.html">persist_entry</a> &amp;entry);</code></pre></div>

<p>What last changed what a pin keeps during this play session (<code>play_edit_log::changed_by</code>): the Persist panel&#x27;s &quot;Changed by&quot; and <code>play.persisted</code>&#x27;s changedBy. <code>NONE</code> while <code>EDITING</code>.</p>

#### `describe` {#function-describe}

<div class="function-declaration" id="function-describe-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> describe() <span class="k">const</span>;</code></pre></div>

<p>The <code>play.state</code> event and the play.* results: {state, frame (the engine frame), simulationFrame, simulationTime, fixedStepIndex}, the last three from this play session (<code><a href="#function-simulation-frame-1">simulation_frame</a>()</code>, <code><a href="#function-simulation-time-1">simulation_time</a>()</code>, <code><a href="#function-simulation-fixed-steps-1">simulation_fixed_steps</a>()</code>).</p>

#### `dirty_after_stop` {#function-dirty-after-stop}

<div class="function-declaration" id="function-dirty-after-stop-1"><pre><code><span class="k">void</span> dirty_after_stop() <span class="k">noexcept</span>;</code></pre></div>

<p>The scene <code><a href="#function-stop-1">stop</a>()</code> brings back differs from its file: a reload dropped values it has there.</p>

#### `drop_file_edits` {#function-drop-file-edits}

<div class="function-declaration" id="function-drop-file-edits-1"><pre><code><span class="k">void</span> drop_file_edits() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets the file edits kept so far: a change that was not recorded came after them.</p>

#### `edits` {#function-edits}

<div class="function-declaration" id="function-edits-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../play-edit-log/play-edit-log.html">play_edit_log</a> &amp;edits() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Who changed what this session&#x27;s scene edits reached (empty while <code>EDITING</code>; <code><a href="#function-start-1">start</a>()</code> and <code><a href="#function-stop-1">stop</a>()</code> clear it).</p>

#### `has_pending_step` {#function-has-pending-step}

<div class="function-declaration" id="function-has-pending-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_step() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_editing` {#function-is-editing}

<div class="function-declaration" id="function-is-editing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_editing() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `keep_file_edit` {#function-keep-file-edit}

<div class="function-declaration" id="function-keep-file-edit-1"><pre><code><span class="k">void</span> keep_file_edit(
    std::string_view command,
    <a href="../editor-command/command-request.html">command_request</a> replay,
    <a href="../editor-command/command-inverse.html">command_inverse</a> inverse);</code></pre></div>

<p>Keeps the replay and the inverse of an <code>ON_DISK</code> command that ran while not <code>EDITING</code>: its effect lives in the project&#x27;s files, which the snapshot restore does not touch, so <code><a href="#function-stop-1">stop</a>()</code> pushes everything kept, in the order it ran, as one undo entry. Emits warning <code>PLAY_FILE_EDIT</code> once per session with the command&#x27;s name as cmd. Ignored while <code>EDITING</code>, when the undo stack records the command itself.</p>

#### `kept_file_edits` {#function-kept-file-edits}

<div class="function-declaration" id="function-kept-file-edits-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> kept_file_edits() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The file edits kept in this play session so far (what the entry <code><a href="#function-stop-1">stop</a>()</code> pushes will hold); 0 while <code>EDITING</code>.</p>

#### `last_persist_report` {#function-last-persist-report}

<div class="function-declaration" id="function-last-persist-report-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../persist-list/persist-report.html">persist_report</a> &amp;last_persist_report() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the last <code><a href="#function-stop-1">stop</a>()</code> did with the pins (empty before the first stop with pins).</p>

#### `marker_version` {#function-marker-version}

<div class="function-declaration" id="function-marker-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> marker_version() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Moves whenever a play-mode marker can change: a pin, an unpin, an entity touched for the first time, <code>play.start</code> and <code>play.stop</code>. UI caches compare it instead of the lists.</p>

#### `note_play_edit` {#function-note-play-edit}

<div class="function-declaration" id="function-note-play-edit-1"><pre><code><span class="k">void</span> note_play_edit(
    <span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a> &amp;inverse,
    <span class="k">const</span> <a href="../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;result,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p>Logs what a scene edit that ran while not <code>EDITING</code> changed (<code>play_edit_log::note</code>), as the edit of the UI origin of now (<code><a href="edit-origin-scope.html">edit_origin_scope</a></code>) for the UI&#x27;s client 0, of a protocol client otherwise. Ignored while <code>EDITING</code>.</p>

#### `note_unrecorded_edit` {#function-note-unrecorded-edit}

<div class="function-declaration" id="function-note-unrecorded-edit-1"><pre><code><span class="k">void</span> note_unrecorded_edit(
    std::span&lt;<span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a>&gt; touched = {});</code></pre></div>

<p>A scene edit ran while not <code>EDITING</code>: it is not recorded for undo and <code><a href="#function-stop-1">stop</a>()</code> discards it with the snapshot restore. Emits warning <code>UNRECORDED_PLAY_EDIT</code> once per session; its message names the <code>ON_DISK</code> commands, whose file changes are kept instead. <code>touched</code> are the guids the edit named, kept for <code><a href="#function-touched-in-play-1">touched_in_play</a>()</code> until the session ends.</p>

#### `pause` {#function-pause}

<div class="function-declaration" id="function-pause-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; pause();</code></pre></div>

<p><code>PLAYING</code> -&gt; <code>PAUSED</code>.</p>

#### `persisted` {#function-persisted}

<div class="function-declaration" id="function-persisted-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../persist-list/persist-list.html">persist_list</a> &amp;persisted() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The pins of this play session (empty while <code>EDITING</code>).</p>

#### `pin` {#function-pin}

<div class="function-declaration" id="function-pin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../persist-list/persist-pin-result.html">persist_pin_result</a>&gt; pin(
    <span class="k">const</span> <a href="../persist-list/persist-request.html">persist_request</a> &amp;request);</code></pre></div>

<p>Pins a field, a component or an entity (<code>persist_list::pin</code>) and emits <code>persist.changed</code> when the list changed. <code>WRONG_PLAY_STATE</code> while <code>EDITING</code>.</p>

#### `pin_enabled` {#function-pin-enabled}

<div class="function-declaration" id="function-pin-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<span class="k">bool</span>&gt; pin_enabled(
    <span class="k">const</span> <a href="../persist-list/persist-entry.html">persist_entry</a> &amp;entry,
    <span class="k">bool</span> before);</code></pre></div>

<p>The current or original switch of a pinned component or script section, if it has one.</p>

#### `pin_many` {#function-pin-many}

<div class="function-declaration" id="function-pin-many-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../../../engine/core/error/error.html">core::error</a>&gt; pin_many(
    std::span&lt;<span class="k">const</span> <a href="../persist-list/persist-request.html">persist_request</a>&gt; requests);</code></pre></div>

<p>Pins several values in order for one Inspector edit. Keeps each success, returns the individual errors, and emits <code>persist.changed</code> once with the final list if any request added a pin.</p>

#### `pins_added` {#function-pins-added}

<div class="function-declaration" id="function-pins-added-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> pins_added() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many requests added an entry (<code>persist_pin_result::added</code>) since the controller was made, over every play session: the Inspector&#x27;s pins, Alt+click, entity pins and the protocol&#x27;s <code>play.persist</code> alike. A request an existing pin covered, an unpin and <code>play.start</code>&#x27;s clearing of the list do not move it. The workspace brings the Persist panel forward when it grows.</p>

#### `resume` {#function-resume}

<div class="function-declaration" id="function-resume-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; resume();</code></pre></div>

<p><code>PAUSED</code> -&gt; <code>PLAYING</code>.</p>

#### `session_changes` {#function-session-changes}

<div class="function-declaration" id="function-session-changes-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> session_changes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Counts starts and stops, even between draws. Pause and Resume keep the session.</p>

#### `set_ui_origin` {#function-set-ui-origin}

<div class="function-declaration" id="function-set-ui-origin-1"><pre><code><span class="k">void</span> set_ui_origin(
    <a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a> origin) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the UI&#x27;s origin; <code><a href="edit-origin-scope.html">edit_origin_scope</a></code> sets it for a scope and puts the one before back.</p>

#### `simulation_fixed_steps` {#function-simulation-fixed-steps}

<div class="function-declaration" id="function-simulation-fixed-steps-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> simulation_fixed_steps() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Fixed steps run in this play session, from the engine&#x27;s fixedStepIndex at <code>play.start</code>; while <code>EDITING</code> the count of the session that ended last (0 before the first <code>play.start</code>).</p>

#### `simulation_frame` {#function-simulation-frame}

<div class="function-declaration" id="function-simulation-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> simulation_frame() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Frames simulated in this play session (<code>play.step</code> counts one); while <code>EDITING</code> the count of the session that ended last (0 before the first <code>play.start</code>).</p>

#### `simulation_time` {#function-simulation-time}

<div class="function-declaration" id="function-simulation-time-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-f64">f64</a> simulation_time() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Simulated seconds of this play session, from the engine&#x27;s fixedTime at <code>play.start</code>: it advances only with fixed steps, so it stops while paused; while <code>EDITING</code> the time of the session that ended last.</p>

#### `snapshot` {#function-snapshot}

<div class="function-declaration" id="function-snapshot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/scene/scene-snapshot/scene-snapshot.html">scene::scene_snapshot</a> *snapshot() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The snapshot of the running play session; <code>nullptr</code> while <code>EDITING</code>.</p>

#### `snapshot_component_enabled` {#function-snapshot-component-enabled}

<div class="function-declaration" id="function-snapshot-component-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<span class="k">bool</span>&gt; snapshot_component_enabled(
    <span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view component) <span class="k">const</span>;</code></pre></div>

<p>The switch of a component when Play started. Empty for missing or unswitchable components.</p>

#### `snapshot_component_json` {#function-snapshot-component-json}

<div class="function-declaration" id="function-snapshot-component-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/json/document/json-document.html">core::json::document</a>&gt; snapshot_component_json(
    <span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid,
    std::string_view component);</code></pre></div>

<p>The component as the entity held it when play started, in the form <code>component.get</code> reads the live one (<code>scene_snapshot::component_json</code>): an unchanged component compares equal, except a running script (its live JSON adds &quot;started&quot; and &quot;created&quot; and the class&#x27;s default fields) and a reflected reference to an entity destroyed during play (a guid here, <code>null</code> live). Decoded on demand and cached for the play session. <code>WRONG_PLAY_STATE</code> while <code>EDITING</code>, <code>ENTITY_NOT_FOUND</code> for a guid the snapshot does not hold (an entity created during play), <code>COMPONENT_NOT_FOUND</code> when the entity had no such component, the errors of the type name otherwise.</p>

#### `start` {#function-start}

<div class="function-declaration" id="function-start-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start();</code></pre></div>

<p><code>EDITING</code> -&gt; <code>PLAYING</code>: snapshot, with the scene manager&#x27;s load records (<code>capture_records</code>, whose batch copies keep the loaded scenes&#x27; assets resident until <code><a href="#function-stop-1">stop</a>()</code>), the scene&#x27;s dirty flag kept for <code><a href="#function-stop-1">stop</a>()</code>, freeze undo, <code>PLAY</code> scripts, <code>RUNNING</code> engine, the session&#x27;s clocks back to 0. <code>WRONG_PLAY_STATE</code> otherwise; a failed snapshot is <code>INTERNAL</code> and nothing changes. <code>BUSY</code> while a <code>project.open</code> is pending and while imports the start put off are left (<code><a href="../background-imports/background-imports.html">background_imports</a></code>): a script may load any asset.</p>

#### `start_checked` {#function-start-checked}

<div class="function-declaration" id="function-start-checked-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_checked(
    <span class="k">const</span> std::function&lt;<a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;()&gt; &amp;check);</code></pre></div>

<p>Like <code><a href="#function-start-1">start</a>()</code>, with a final read-only check after refreshing the script assembly. An error refuses Play before the snapshot or any game callback. The check runs inline and must not change the session.</p>

#### `start_from_here` {#function-start-from-here}

<div class="function-declaration" id="function-start-from-here-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/json/document/json-document.html">core::json::document</a>&gt; start_from_here(
    <span class="k">const</span> std::function&lt;<a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;()&gt; &amp;check);</code></pre></div>

<p>Like <code><a href="#function-start-checked-1">start_checked</a>()</code>, placing a character, a Rigid Body, or the game camera once, between the scene snapshot and the first script callback. Returns the object&#x27;s guid, name and kind. No automatic persist pin.</p>

#### `state` {#function-state}

<div class="function-declaration" id="function-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../play-controller.html#symbol-play-state">play_state</a> state() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `state_changes` {#function-state-changes}

<div class="function-declaration" id="function-state-changes-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> state_changes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many state transitions <code><a href="#function-start-1">start</a>()</code>, <code><a href="#function-stop-1">stop</a>()</code>, <code><a href="#function-pause-1">pause</a>()</code> and <code><a href="#function-resume-1">resume</a>()</code> made so far (failed calls do not count). An asynchronous command compares it at completion with the value at dispatch: equal values mean the play state never changed in between, even across a stop and a start that ended in the state it began in.</p>

#### `step` {#function-step}

<div class="function-declaration" id="function-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; step(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> fixedSteps,
    <a href="../editor-command/async-reply.html">async_reply</a> reply);</code></pre></div>

<p><code>PAUSED</code> only: the next frame is forced (<code>application::step_fixed</code>): it takes <code>fixedSteps</code> fixed steps of unscaled time and runs the fixed steps the time scale makes of them, carrying a fraction of a step to the next <code>play.step</code> of the session, so at a time scale of 0 it advances nothing. The reply completes in <code><a href="#function-tick-1">tick</a>()</code> once that frame has run (<code>application::fixed_steps_pending</code> turned <code>false</code>), however many steps it ran. A second step while one is pending is <code>BUSY</code>; zero steps are <code>INVALID_ARGS</code>.</p>

#### `stop` {#function-stop}

<div class="function-declaration" id="function-stop-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; stop(
    <a href="../play-controller.html#symbol-play-stop-mode">play_stop_mode</a> mode = play_stop_mode::DISCARD_PINS);</code></pre></div>

<p><code>PLAYING</code> or <code>PAUSED</code> -&gt; <code>EDITING</code>: <code>PAUSED</code> engine, a forced step not run yet cancelled (its <code>play.step</code> answers <code>CANCELLED</code>) and the fraction of a step a scaled <code>play.step</code> carried dropped (<code>application::cancel_fixed_steps</code>); with <code>APPLY_PINS</code> the pinned values read (before the script runtime leaves play mode, since OnDestroy may change the scene); <code>EDIT</code> scripts; then, when the engine has a renderer, its anti-aliasing override (<code>renderer::set_anti_aliasing</code>, C# <code>Rendering.AntiAliasing</code>) cleared, so one set in the session or by OnDestroy does not outlive it and the project&#x27;s and the scene&#x27;s group render again; snapshot restored, then the load records of <code><a href="#function-start-1">start</a>()</code> (<code>restore_records</code>: scenes loaded during play are forgotten, unloaded or replaced ones come back under their ids, and loads and unloads still pending are dropped); a failed restore logs an ERROR, leaves the scene empty with no record and drops the read values; the scene&#x27;s dirty flag put back to what it was at <code><a href="#function-start-1">start</a>()</code>, since the scene is again the one it was then (set after a failed restore: the scene differs from its file); selection remapped; undo thawed; the file edits kept by <code><a href="#function-keep-file-edit-1">keep_file_edit</a>()</code> pushed as one undo entry labelled <code>FILE_EDITS_LABEL</code> (also after a failed restore: the files do not depend on the scene); the read values applied as one more entry (<code>persist_list::apply</code>) and the selection of before play put back once more, since the apply may destroy entities (the applied values mark the scene dirty like any scene edit); the pins cleared. When a prefab was applied while playing, the entry of the file edits comes after the read values instead: the restored scene first gets what that Apply did to the scene&#x27;s text, which marks it dirty, and the entry takes that back with the file. Before the read values are applied, every sound of the game ends; once they have faded out, <code><a href="#function-tick-1">tick</a>()</code> gives the mix groups the gains and pauses of <code><a href="#function-start-1">start</a>()</code> back. Emits <code>persist.applied</code> (<code>APPLY_PINS</code> with pins), <code>persist.changed</code> (when there were pins), <code>play.state</code> with the ended session&#x27;s clocks, which stay until the next <code><a href="#function-start-1">start</a>()</code>, and <code>selection.changed</code>. The default discards the pins: only the paths that keep the scene apply them.</p>

#### `tick` {#function-tick}

<div class="function-declaration" id="function-tick-1"><pre><code><span class="k">void</span> tick();</code></pre></div>

<p>Once per frame, after the frame&#x27;s fixed steps (the editor&#x27;s layer update): completes a pending step whose forced frame has run and counts simulation frames.</p>

#### `touched_entities` {#function-touched-entities}

<div class="function-declaration" id="function-touched-entities-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a>&gt; touched_entities() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The entities editor commands changed during this play session, sorted.</p>

#### `touched_in_play` {#function-touched-in-play}

<div class="function-declaration" id="function-touched-in-play-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> touched_in_play(
    <span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when an editor command changed the entity during this play session (the hierarchy marker; it never diffs the scene). False while <code>EDITING</code>.</p>

#### `ui_origin` {#function-ui-origin}

<div class="function-declaration" id="function-ui-origin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a> ui_origin() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The origin the UI&#x27;s commands (client 0) are logged with: <code>EDITOR</code> unless a panel&#x27;s <code><a href="edit-origin-scope.html">edit_origin_scope</a></code> says otherwise.</p>

#### `unpin` {#function-unpin}

<div class="function-declaration" id="function-unpin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt; unpin(
    <span class="k">const</span> <a href="../persist-list/persist-unpin-request.html">persist_unpin_request</a> &amp;request);</code></pre></div>

<p>Removes pins (<code>persist_list::unpin</code>) and emits <code>persist.changed</code> when any went.</p>

### Private

#### `emit_persist_changed` {#function-emit-persist-changed}

<div class="function-declaration" id="function-emit-persist-changed-1"><pre><code><span class="k">void</span> emit_persist_changed();</code></pre></div>

#### `emit_state` {#function-emit-state}

<div class="function-declaration" id="function-emit-state-1"><pre><code><span class="k">void</span> emit_state();</code></pre></div>

#### `end_game_sound` {#function-end-game-sound}

<div class="function-declaration" id="function-end-game-sound-1"><pre><code><span class="k">void</span> end_game_sound();</code></pre></div>

<p>Ends every sound of the game, those its scripts started without an entity too, and a pause of the mixer. The mix groups follow in <code><a href="#function-tick-1">tick</a>()</code>, once the voices have faded out.</p>

#### `game_sound_ended` {#function-game-sound-ended}

<div class="function-declaration" id="function-game-sound-ended-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> game_sound_ended() <span class="k">const</span>;</code></pre></div>

<p>True when no voice is left, fading ones included.</p>

#### `hold_game_sound` {#function-hold-game-sound}

<div class="function-declaration" id="function-hold-game-sound-1"><pre><code><span class="k">void</span> hold_game_sound(
    <span class="k">bool</span> held);</code></pre></div>

<p>Holds the game&#x27;s sound at silence, or lets it go on from where it was held, unless the game had paused the mixer itself; each with the audio engine&#x27;s short fade.</p>

#### `remember_mix_groups` {#function-remember-mix-groups}

<div class="function-declaration" id="function-remember-mix-groups-1"><pre><code><span class="k">void</span> remember_mix_groups();</code></pre></div>

#### `restore_mix_groups` {#function-restore-mix-groups}

<div class="function-declaration" id="function-restore-mix-groups-1"><pre><code><span class="k">void</span> restore_mix_groups();</code></pre></div>

<p>Puts back the gain and the pause of each mix group that a script or a module changed since <code><a href="#function-remember-mix-groups-1">remember_mix_groups</a>()</code>. Nothing the second time.</p>

#### `set_script_mode` {#function-set-script-mode}

<div class="function-declaration" id="function-set-script-mode-1"><pre><code><span class="k">void</span> set_script_mode(
    <span class="k">bool</span> playing);</code></pre></div>

#### `start_session` {#function-start-session}

<div class="function-declaration" id="function-start-session-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; start_session(
    <span class="k">const</span> std::function&lt;<a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;()&gt; &amp;check,
    <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> *placed);</code></pre></div>

#### `update_audio_starts` {#function-update-audio-starts}

<div class="function-declaration" id="function-update-audio-starts-1"><pre><code><span class="k">void</span> update_audio_starts();</code></pre></div>

<p>Sets <code>engine_context::audioStartsHeld</code>: <code>true</code> unless the game runs, in play or in a forced frame.</p>

#### `update_interpolation` {#function-update-interpolation}

<div class="function-declaration" id="function-update-interpolation-1"><pre><code><span class="k">void</span> update_interpolation();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-remember-game-volumes"></a>
<a id="function-remember-game-volumes-1"></a>
<!-- doc-legacy-anchors:end -->
