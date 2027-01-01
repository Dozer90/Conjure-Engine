---
kind: class
---

[Editor](../../../editor.md) → [Commands and Undo](../../commands-and-undo.md) → [command_dispatcher.h](../command-dispatcher.md)

# command_dispatcher
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/command_dispatcher.h` |
| Source File Path | `engine/src/editor/core/command_dispatcher.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API command_dispatcher
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">command_dispatcher(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../command-registry/command-registry.html">command_registry</a> &amp;registry,
    <a href="../undo-stack/undo-stack.html">undo_stack</a> &amp;undo);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~command_dispatcher();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">DEFAULT_<wbr>ASYNC_<wbr>TIMEOUT_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">120.0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DEFAULT_<wbr>MAX_<wbr>PENDING_<wbr>PER_<wbr>CLIENT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">8</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Async<wbr>Timeout<wbr>Seconds</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature">DEFAULT_<wbr>ASYNC_<wbr>TIMEOUT_<wbr>SECONDS</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBatch</code></td><td><code class="signature"><a href="command-dispatcher-batch-state.html">batch_state</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClock</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCompleted</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../protocol/protocol-message/protocol-response.html">protocol_<wbr>response</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../editor-context/editor-context.html">editor_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dispatching<wbr>Ticket</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Max<wbr>Pending<wbr>Per<wbr>Client</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>MAX_<wbr>PENDING_<wbr>PER_<wbr>CLIENT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNextTicket</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Noted<wbr>Selection</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> std::<wbr>vector&lt;<wbr><a href="../../../engine/core/uuid/uuid.html">core::<wbr>uuid</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>On<wbr>Local<wbr>Response</code></td><td><code class="signature"><a href="../../../engine/core/event/event.html">core::<wbr>event</a>&lt;<wbr><span class="k">const</span> <a href="../protocol/protocol-message/protocol-response.html">protocol_<wbr>response</a> &amp;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPending</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="command-dispatcher-pending-request.html">pending_<wbr>request</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Project<wbr>Locked</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRegistry</code></td><td><code class="signature"><a href="../command-registry/command-registry.html">command_registry</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>Selection</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> std::<wbr>vector&lt;<wbr><a href="../../../engine/core/uuid/uuid.html">core::<wbr>uuid</a>&gt;&gt;</code></td><td><code class="signature">std::<wbr>make_<wbr>shared&lt;<wbr><span class="k">const</span> std::<wbr>vector&lt;<wbr><a href="../../../engine/core/uuid/uuid.html">core::<wbr>uuid</a>&gt;&gt;()</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selection<wbr>Changed</code></td><td><code class="signature"><a href="../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Suppress<wbr>Recording</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Suppress<wbr>Revision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Synchronous<wbr>Response</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../protocol/protocol-message/protocol-response.html">protocol_<wbr>response</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUndo</code></td><td><code class="signature"><a href="../undo-stack/undo-stack.html">undo_stack</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `async_timeout_seconds` {#function-async-timeout-seconds}

<div class="function-declaration" id="function-async-timeout-seconds-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-f64">f64</a> async_timeout_seconds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `cancel_all` {#function-cancel-all}

<div class="function-declaration" id="function-cancel-all-1"><pre><code><span class="k">void</span> cancel_all(
    <a href="../editor-error.html#symbol-protocol-error-code">protocol_error_code</a> code,
    std::string_view message);</code></pre></div>

<p>Completes every pending request with the given error (<code>CANCELLED</code> when the engine restarts or shuts down); the responses are delivered by the next <code><a href="#function-resolve-completed-1">resolve_completed</a>()</code>.</p>

#### `cancel_client` {#function-cancel-client}

<div class="function-declaration" id="function-cancel-client-1"><pre><code><span class="k">void</span> cancel_client(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p>Drops the pending requests of a disconnected client (<code>CANCELLED</code>, logged) and commits its open transaction.</p>

#### `cancel_for_prefab` {#function-cancel-for-prefab}

<div class="function-declaration" id="function-cancel-for-prefab-1"><pre><code><span class="k">void</span> cancel_for_prefab();</code></pre></div>

<p>Invalidate parked agent edits, scene queries and command files before entering a prefab. Pure frame waits, project jobs and the screenshot service keep their tickets.</p>

#### `changes_scene_or_play` {#function-changes-scene-or-play}

<div class="function-declaration" id="function-changes-scene-or-play-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> changes_scene_or_play(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request) <span class="k">const</span>;</code></pre></div>

<p>True for a request that can change the open scene, replace it or change the play state: an <code>editor.exec_file</code> too, whose file may hold any command. An unknown command changes nothing.</p>

#### `commit_steps` {#function-commit-steps}

<div class="function-declaration" id="function-commit-steps-1"><pre><code><span class="k">void</span> commit_steps(
    <a href="command-dispatcher-batch-state.html">batch_state</a> batch);</code></pre></div>

<p>Finish a successful batch as one history entry, in the open transaction or in Play as applicable.</p>

#### `complete` {#function-complete}

<div class="function-declaration" id="function-complete-1"><pre><code><span class="k">void</span> complete(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> ticket,
    <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> response);</code></pre></div>

<p>Completes a parked request (called by <code><a href="../editor-command/async-reply.html">async_reply</a></code>). A failure of client 0 (the UI, which does not wait for its answers) is logged as a <code>WARN</code> naming the command.</p>

#### `complete_mutation` {#function-complete-mutation}

<div class="function-declaration" id="function-complete-mutation-1"><pre><code><span class="k">void</span> complete_mutation(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> ticket,
    <a href="../editor-command/command-outcome.html">command_outcome</a> outcome);</code></pre></div>

<p>Completes the parked request of an <code>ASYNC</code> | <code>MUTATES</code> command with its outcome (called by <code>async_reply::succeed_mutation</code>): records it the way a synchronous mutation is recorded at dispatch, with the request&#x27;s args, client and coalesce key (the undo stack, the client&#x27;s transaction, the running batch, or the play controller while frozen), marks the scene dirty unless <code>NO_UNDO</code> or <code>ON_DISK</code> and, outside an undo or redo step, bumps the revision, sets <code>result.revision</code> and emits <code>scene.changed</code>. A completion inside the handler (a batch child, a replay) is recorded under the state it runs in. Asserted: the ticket is pending and its command is <code>MUTATES</code>.</p>

#### `dispatch` {#function-dispatch}

<div class="function-declaration" id="function-dispatch-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../protocol/protocol-message/protocol-response.html">protocol_response</a>&gt; dispatch(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request);</code></pre></div>

<p>Validates and executes one request. Returns the response, or nullopt when the command is asynchronous and will answer through <code><a href="#function-resolve-completed-1">resolve_completed</a>()</code> later. A known command the client&#x27;s token does not open (<code>required_access(flags)</code> above what <code>protocol_server::access_of_client</code> reports) answers <code>UNAUTHORISED</code> with details {required, granted} before its arguments are validated; the client stays connected. Every request of a transport client, refused ones and unknown commands included, is handed to <code>protocol_server::record_command</code> once it was dispatched; so is every child of an <code>editor.batch</code>.</p>

#### `dispatch_independent_inverses` {#function-dispatch-independent-inverses}

<div class="function-declaration" id="function-dispatch-independent-inverses-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;std::string&gt; dispatch_independent_inverses(
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a>&gt; inverses,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <span class="k">bool</span> *outSkipped = nullptr);</code></pre></div>

<p>Dispatches, newest first, the inverses of an entry whose steps do not depend on each other (<code>undo_entry::independent</code>): one that fails does not stop the rest. Returns the message of each that left something behind; an asset that is gone already (<code>ASSET_NOT_FOUND</code>) leaves nothing. Recording and revision follow <code>dispatch_inverses</code>. For a handler recovering a failed write, <code>outSkipped</code> reports whether a guard declined any inverse, even if the file and its record had already disappeared.</p>

#### `dispatch_inverses` {#function-dispatch-inverses}

<div class="function-declaration" id="function-dispatch-inverses-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; dispatch_inverses(
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a>&gt; inverses,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <span class="k">bool</span> *outUnchanged = nullptr,
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a>&gt; replays = {});</code></pre></div>

<p>Dispatches recorded inverses or replays with undo recording suppressed (<code>history.undo</code>/redo). The commands neither bump the revision nor emit <code>scene.changed</code>: the history command does both once per step. <code>outUnchanged</code> reports a failure after which everything is as it was, so that the step can be tried again: the failing command changed nothing, and what the step had done before it was taken back with <code>replays</code>, the other direction of the same step (a request for each inverse).</p>

#### `dispatch_replays` {#function-dispatch-replays}

<div class="function-declaration" id="function-dispatch-replays-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; dispatch_replays(
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a>&gt; replays,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <span class="k">bool</span> *outUnchanged = nullptr,
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a>&gt; inverses = {});</code></pre></div>

<p>Replays the commands forwards. Recording, revision and <code>outUnchanged</code> follow <code>dispatch_inverses</code>, with <code>inverses</code> to take back a step that fails halfway.</p>

#### `exceeds_pending_limit` {#function-exceeds-pending-limit}

<div class="function-declaration" id="function-exceeds-pending-limit-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> exceeds_pending_limit(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the client has more parked requests than <code><a href="#function-max-pending-per-client-1">max_pending_per_client</a>()</code>. Inside an <code>ASYNC</code> handler the request being dispatched is parked already and counts.</p>

#### `execute` {#function-execute}

<div class="function-declaration" id="function-execute-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/json/document/json-document.html">core::json::document</a>&gt; execute(
    <span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a> &amp;request);</code></pre></div>

<p>UI convenience: dispatches from client 0 and returns the result object or the error (the error&#x27;s code is the protocol code). An asynchronous command answers through <code>on_local_response</code>; when such a reply of client 0 fails, <code><a href="#function-complete-1">complete</a>()</code> also logs a <code>WARN</code> &quot;ui: &lt;command&gt; failed: &lt;message&gt;&quot;.</p>

#### `exempt_from_timeout` {#function-exempt-from-timeout}

<div class="function-declaration" id="function-exempt-from-timeout-1"><pre><code><span class="k">void</span> exempt_from_timeout(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> ticket) <span class="k">noexcept</span>;</code></pre></div>

<p>No timeout answers the parked request any more (called by <code><a href="../editor-command/async-reply.html">async_reply</a></code>): its frame task does, however long that takes. A ticket that is not pending changes nothing.</p>

#### `extend_deadlines` {#function-extend-deadlines}

<div class="function-declaration" id="function-extend-deadlines-1"><pre><code><span class="k">void</span> extend_deadlines(
    <a href="../../../engine/core/types.html#symbol-f64">f64</a> seconds) <span class="k">noexcept</span>;</code></pre></div>

<p>Moves the deadline of every pending request <code>seconds</code> later: time the editor stood still where no request could complete (a system file dialog the person had open) does not count against their timeout. The editor&#x27;s file picker calls it with how long its dialog was up. 0 or less changes nothing.</p>

#### `has_pending_first` {#function-has-pending-first}

<div class="function-declaration" id="function-has-pending-first-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_first() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while such a request that an action of the person waits for (<code>protocol_request::goesFirst</code>) is still pending.</p>

#### `has_request_without_timeout` {#function-has-request-without-timeout}

<div class="function-declaration" id="function-has-request-without-timeout-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_request_without_timeout(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the client has a parked request that no timeout answers. Whoever waits for the client&#x27;s requests with a limit of its own must not apply it then.</p>

#### `in_batch` {#function-in-batch}

<div class="function-declaration" id="function-in-batch-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> in_batch() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a batch runs (nested batches are refused).</p>

#### `is_pending` {#function-is-pending}

<div class="function-declaration" id="function-is-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_pending(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> ticket) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the ticket is parked and not completed.</p>

#### `max_pending_per_client` {#function-max-pending-per-client}

<div class="function-declaration" id="function-max-pending-per-client-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u32">u32</a> max_pending_per_client() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `note_scene` {#function-note-scene}

<div class="function-declaration" id="function-note-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-command/scene-note.html">scene_note</a> note_scene();</code></pre></div>

<p>The selection and the unsaved mark as they are, for <code>command_outcome::before</code>. A handler that completes its reply with <code>succeed_mutation()</code> calls it directly before it changes the scene; for any other command the dispatcher does. The notes share one copy of the selection until that changes.</p>

#### `on_local_response` {#function-on-local-response}

<div class="function-declaration" id="function-on-local-response-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/event/event.html">core::event</a>&lt;<span class="k">const</span> <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> &amp;&gt; &amp;on_local_response() <span class="k">noexcept</span>;</code></pre></div>

<p>Responses of asynchronous commands issued by client 0 (the UI).</p>

#### `owes_response` {#function-owes-response}

<div class="function-declaration" id="function-owes-response-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> owes_response(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while an answer is owed to the client: one of its requests is pending, or the response to one completed and <code><a href="#function-resolve-completed-1">resolve_completed</a>()</code> has not taken it yet.</p>

#### `pending_allows_unrecorded` {#function-pending-allows-unrecorded}

<div class="function-declaration" id="function-pending-allows-unrecorded-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pending_allows_unrecorded(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> ticket) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the parked request of <code>ticket</code> may run without an undo record, as <code><a href="#function-allows-unrecorded-1">allows_unrecorded</a>()</code> says of a request at its dispatch: for a command that asks for undo room only once it has waited (<code>async_reply::allows_unrecorded</code>). False for a ticket that is not parked.</p>

#### `pending_count` {#function-pending-count}

<div class="function-declaration" id="function-pending-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> pending_count(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-pending-count-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> pending_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `refuse` {#function-refuse}

<div class="function-declaration" id="function-refuse-1"><pre><code><span class="k">void</span> refuse(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <a href="../editor-error.html#symbol-protocol-error-code">protocol_error_code</a> code,
    std::string_view message);</code></pre></div>

<p>Answers a request that was held and is not carried out any more; the next <code><a href="#function-resolve-completed-1">resolve_completed</a>()</code> delivers it. If it was already accepted, the refusal completes its audit record.</p>

#### `refuse_undo_files` {#function-refuse-undo-files}

<div class="function-declaration" id="function-refuse-undo-files-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../editor-command.html#symbol-undo-keeping">undo_keeping</a>&gt; refuse_undo_files(
    <a href="../editor-command/command-invocation.html">command_invocation</a> &amp;invocation,
    std::string_view label,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> bytes,
    std::string_view cause);</code></pre></div>

<p>The same answers, <code>RECORDED</code> excepted, for files of <code>bytes</code> that can be kept nowhere: the undo folder refused them (<code>cause</code>) and they are too large for the memory of an undo step.</p>

#### `replaying` {#function-replaying}

<div class="function-declaration" id="function-replaying-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> replaying() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while <code>history.undo</code> / redo or a batch rollback dispatch recorded inverses and replays. Handlers use it to accept values a client may not send but an earlier state legitimately held (a legacy entity name restored by undo).</p>

#### `requires_synchronous_completion` {#function-requires-synchronous-completion}

<div class="function-declaration" id="function-requires-synchronous-completion-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> requires_synchronous_completion() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a request dispatched now must answer before its handler returns: inside a batch (its children are recorded into one entry and rolled back together), an undo or redo step and a batch rollback (<code><a href="#function-replaying-1">replaying</a>()</code>). A <code>SYNC_IN_BATCH</code> handler checks it and completes its reply synchronously; an <code>ASYNC</code> handler that does not is answered with <code>INTERNAL</code> and its reply is dropped.</p>

#### `reserve_undo` {#function-reserve-undo}

<div class="function-declaration" id="function-reserve-undo-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../editor-command.html#symbol-undo-keeping">undo_keeping</a>&gt; reserve_undo(
    <a href="../editor-command/command-invocation.html">command_invocation</a> &amp;invocation,
    std::string_view label,
    <span class="k">const</span> <a href="../undo-stack/undo-size.html">undo_size</a> &amp;size);</code></pre></div>

<p>For a handler that knows how large its undo record will be before it changes anything: <code>RECORDED</code> when an empty history could hold it; <code>UNRECORDED</code> when it could not and the request allows that, the handler then builds no record (<code>support::mark_unrecorded</code>); otherwise <code>UNDO_TOO_LARGE</code> with <code>invocation.errorDetails</code> filled. <code>RECORDED</code> for a step of undo, redo or a rollback, whose record nobody keeps. A handler that does not ask is checked by the dispatcher afterwards, which takes the change back.</p>

#### `resolve_completed` {#function-resolve-completed}

<div class="function-declaration" id="function-resolve-completed-1"><pre><code><span class="k">void</span> resolve_completed(
    std::vector&lt;<a href="../protocol/protocol-message/protocol-response.html">protocol_response</a>&gt; &amp;outResponses);</code></pre></div>

<p>Moves the responses of completed and timed-out asynchronous requests into <code>outResponses</code>.</p>

#### `rollback_steps` {#function-rollback-steps}

<div class="function-declaration" id="function-rollback-steps-1"><pre><code><span class="k">void</span> rollback_steps(
    <a href="../undo-stack/undo-entry.html">undo_entry</a> &amp;entry,
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> first);</code></pre></div>

<p>Takes back the steps of <code>entry</code> from index <code>first</code> on, newest first: their inverses run without being recorded (a failure is logged), and the pairs leave the entry. The rollback of a <code><a href="#function-run-step-1">run_step</a>()</code> sequence.</p>

#### `run_batch` {#function-run-batch}

<div class="function-declaration" id="function-run-batch-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="../protocol/protocol-message/protocol-response.html">protocol_response</a>&gt;&gt; run_batch(
    <span class="k">const</span> <a href="../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;commands,
    std::string_view label,
    <span class="k">bool</span> atomic,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;outDetails,
    <a href="../editor-command/file-history-step.html">file_history_step</a> files = {});</code></pre></div>

<p>Runs the children of <code>editor.batch</code> (docs 3.4): one undo entry, atomic rollback through the recorded inverses on a failure. Returns the children&#x27;s responses; the error of the failing child with <code>details.failedIndex</code> when atomic. For a paired file step each child gets its own guard so events from the first write cannot invalidate the second check.</p>

#### `run_step` {#function-run-step}

<div class="function-declaration" id="function-run-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/json/document/json-document.html">core::json::document</a>&gt; run_step(
    <span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a> &amp;request,
    <a href="../undo-stack/undo-entry.html">undo_entry</a> &amp;entry);</code></pre></div>

<p>Runs one request as a step of an undo entry the caller assembles (play-mode persist at <code>play.stop</code>): it runs like an <code>editor.batch</code> child (validation, preconditions, revision and <code>scene.changed</code>), and its undo pair is appended to <code>entry</code> instead of reaching the undo stack or a transaction. Returns the result, or the request&#x27;s error with nothing appended. <code>INVALID_ARGS</code> inside a running batch and for a command that may not run inside one (<code>NOT_IN_BATCH</code>, <code>ASYNC</code>).</p>

<div class="function-declaration" id="function-run-step-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/json/document/json-document.html">core::json::document</a>&gt; run_step(
    <span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a> &amp;request,
    <a href="command-dispatcher-batch-state.html">batch_state</a> &amp;batch);</code></pre></div>

<p>Run one child of a batch whose next request uses this one&#x27;s result (placing a dropped asset). Preserves the play markers as well as the inverses. On failure, use <code>rollback_steps</code> on <code>batch.entry</code>.</p>

#### `set_async_timeout_seconds` {#function-set-async-timeout-seconds}

<div class="function-declaration" id="function-set-async-timeout-seconds-1"><pre><code><span class="k">void</span> set_async_timeout_seconds(
    <a href="../../../engine/core/types.html#symbol-f64">f64</a> seconds) <span class="k">noexcept</span>;</code></pre></div>

#### `set_clock` {#function-set-clock}

<div class="function-declaration" id="function-set-clock-1"><pre><code><span class="k">void</span> set_clock(
    <span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> *clock) <span class="k">noexcept</span>;</code></pre></div>

<p>The clock deadlines are measured with (the engine&#x27;s clock by default).</p>

#### `set_max_pending_per_client` {#function-set-max-pending-per-client}

<div class="function-declaration" id="function-set-max-pending-per-client-1"><pre><code><span class="k">void</span> set_max_pending_per_client(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> count) <span class="k">noexcept</span>;</code></pre></div>

<p>The most requests one client may leave parked. An <code>ASYNC</code> request beyond it answers <code>BUSY</code>, except one that must complete inside its handler (<code><a href="#function-requires-synchronous-completion-1">requires_synchronous_completion</a>()</code>), which cannot stay parked and is never refused. A <code>SYNC_IN_BATCH</code> request may also finish inside its handler elsewhere (a prefab that is already loaded), so it is counted only when its handler leaves it parked: the dispatcher answers <code>BUSY</code> then and drops its reply, and the handler checks <code><a href="#function-exceeds-pending-limit-1">exceeds_pending_limit</a>()</code> before it starts waiting, so it can refuse with nothing changed.</p>

### Private

#### `access_of_client` {#function-access-of-client}

<div class="function-declaration" id="function-access-of-client-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/access-token.html#symbol-access-level">access_level</a> access_of_client(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `acts_on_scene` {#function-acts-on-scene}

<div class="function-declaration" id="function-acts-on-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> acts_on_scene(
    <span class="k">const</span> <a href="../editor-command/command-descriptor.html">command_descriptor</a> &amp;descriptor,
    <span class="k">const</span> <a href="../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;args) <span class="k">const</span>;</code></pre></div>

<p>True for a command that is meant for the scene its sender knew: it changes, writes, closes or plays it or moves its undo history. True for an <code>editor.batch</code> that has one.</p>

#### `allows_unrecorded` {#function-allows-unrecorded}

<div class="function-declaration" id="function-allows-unrecorded-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> allows_unrecorded(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when this request may run without an undo record: it is neither a child of a batch, which promises a rollback, nor a step of undo, redo or a rollback, which keeps no record, and it carries <code>allowUnrecorded</code>, or comes from the UI of a window whose user turned the question off (<code>editor_user_settings::warnUnrecorded</code>) and does not delete (<code>command_flags::DELETES</code>).</p>

#### `announce_mutation` {#function-announce-mutation}

<div class="function-declaration" id="function-announce-mutation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> announce_mutation(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    std::string_view label,
    <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> result);</code></pre></div>

#### `audit` {#function-audit}

<div class="function-declaration" id="function-audit-1"><pre><code><a href="../../../engine/core/uuid/uuid.html">core::uuid</a> audit(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <span class="k">const</span> std::optional&lt;<a href="../protocol/protocol-message/protocol-response.html">protocol_response</a>&gt; &amp;response,
    <span class="k">bool</span> batchChild) <span class="k">const</span>;</code></pre></div>

#### `check_preconditions` {#function-check-preconditions}

<div class="function-declaration" id="function-check-preconditions-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../editor-error.html#symbol-protocol-error-code">protocol_error_code</a>&gt; check_preconditions(
    <span class="k">const</span> <a href="../editor-command/command-descriptor.html">command_descriptor</a> &amp;descriptor,
    <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;details) <span class="k">const</span>;</code></pre></div>

#### `conclude_mutation` {#function-conclude-mutation}

<div class="function-declaration" id="function-conclude-mutation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> conclude_mutation(
    <a href="../command-desc.html#symbol-command-flags">command_flags</a> flags,
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <a href="../editor-command/command-outcome.html">command_outcome</a> &amp;outcome);</code></pre></div>

#### `dispatch_internal` {#function-dispatch-internal}

<div class="function-declaration" id="function-dispatch-internal-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../protocol/protocol-message/protocol-response.html">protocol_response</a>&gt; dispatch_internal(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <a href="../editor-command/file-history-step.html">file_history_step</a> files = {},
    <a href="../../../engine/core/json/value/json-value.html">core::json::value</a> heldArgs = {});</code></pre></div>

#### `dispatch_step` {#function-dispatch-step}

<div class="function-declaration" id="function-dispatch-step-1"><pre><code><span class="k">template</span>&lt;<span class="k">typename</span> Request, <span class="k">typename</span> Opposite&gt; [[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; dispatch_step(
    std::span&lt;<span class="k">const</span> Request&gt; requests,
    std::span&lt;<span class="k">const</span> Opposite&gt; opposites,
    <span class="k">bool</span> undo,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <span class="k">bool</span> *outUnchanged);</code></pre></div>

#### `excess_of` {#function-excess-of}

<div class="function-declaration" id="function-excess-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../command-dispatcher.html">undo_excess</a> excess_of(
    <span class="k">const</span> <a href="../undo-stack/undo-size.html">undo_size</a> &amp;size) <span class="k">const</span>;</code></pre></div>

#### `finish_audit` {#function-finish-audit}

<div class="function-declaration" id="function-finish-audit-1"><pre><code><span class="k">void</span> finish_audit(
    <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> id,
    <a href="../editor-error.html#symbol-protocol-error-code">protocol_error_code</a> error) <span class="k">const</span>;</code></pre></div>

#### `keep_play_edits` {#function-keep-play-edits}

<div class="function-declaration" id="function-keep-play-edits-1"><pre><code><span class="k">void</span> keep_play_edits(
    <a href="command-dispatcher-batch-state.html">batch_state</a> &amp;batch);</code></pre></div>

#### `note_touched` {#function-note-touched}

<div class="function-declaration" id="function-note-touched-1"><pre><code><span class="k">void</span> note_touched(
    <span class="k">const</span> <a href="../editor-command/command-outcome.html">command_outcome</a> &amp;outcome,
    std::vector&lt;<a href="../../../engine/core/uuid/uuid.html">core::uuid</a>&gt; &amp;outTouched) <span class="k">const</span>;</code></pre></div>

#### `now_seconds` {#function-now-seconds}

<div class="function-declaration" id="function-now-seconds-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-f64">f64</a> now_seconds() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `offer_unrecorded` {#function-offer-unrecorded}

<div class="function-declaration" id="function-offer-unrecorded-1"><pre><code><span class="k">void</span> offer_unrecorded(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> &amp;response);</code></pre></div>

<p>Hands a request of the UI (client 0) that was refused as too large to undo, and that <code>allowUnrecorded</code> would let run, to the window&#x27;s question (<code>editor_context::raise_unrecorded_prompt</code>). <code>response</code> is asked when the question took it.</p>

#### `put_back` {#function-put-back}

<div class="function-declaration" id="function-put-back-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> put_back(
    <a href="../command-desc.html#symbol-command-flags">command_flags</a> flags,
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <span class="k">const</span> <a href="../editor-command/command-outcome.html">command_outcome</a> &amp;outcome,
    <span class="k">const</span> <a href="../command-dispatcher.html">undo_excess</a> &amp;excess);</code></pre></div>

<p>Takes back a change whose undo record turned out too large, through its own inverse, and answers <code>UNDO_TOO_LARGE</code>. When the inverse fails the change stands: <code>INTERNAL</code>, and the history starts new.</p>

#### `record` {#function-record}

<div class="function-declaration" id="function-record-1"><pre><code><span class="k">void</span> record(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <span class="k">const</span> std::optional&lt;<a href="../protocol/protocol-message/protocol-response.html">protocol_response</a>&gt; &amp;response) <span class="k">const</span>;</code></pre></div>

<p>Records a synchronous answer or finishes the link of a held request. A parked reply owns its link.</p>

#### `record_outcome` {#function-record-outcome}

<div class="function-declaration" id="function-record-outcome-1"><pre><code><span class="k">void</span> record_outcome(
    <a href="../command-desc.html#symbol-command-flags">command_flags</a> flags,
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <a href="../editor-command/command-outcome.html">command_outcome</a> &amp;outcome);</code></pre></div>

#### `refuse_undo` {#function-refuse-undo}

<div class="function-declaration" id="function-refuse-undo-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../editor-command.html#symbol-undo-keeping">undo_keeping</a>&gt; refuse_undo(
    <a href="../editor-command/command-invocation.html">command_invocation</a> &amp;invocation,
    std::string_view label,
    <span class="k">const</span> <a href="../command-dispatcher.html">undo_excess</a> &amp;excess) <span class="k">const</span>;</code></pre></div>

#### `too_large` {#function-too-large}

<div class="function-declaration" id="function-too-large-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/error/error.html">core::error</a> too_large(
    std::string_view label,
    <span class="k">const</span> <a href="../command-dispatcher.html">undo_excess</a> &amp;excess,
    <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;outDetails) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-edits-scene"></a>
<a id="function-edits-scene-1"></a>
<!-- doc-legacy-anchors:end -->
