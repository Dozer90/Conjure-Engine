---
kind: class
---

[Editor](../../../editor.md) → [Commands and Undo](../../commands-and-undo.md) → [undo_stack.h](../undo-stack.md)

# undo_stack
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/undo_stack.h` |
| Source File Path | `engine/src/editor/core/undo_stack.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API undo_stack
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">undo_stack();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~undo_stack();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">DEFAULT_<wbr>BYTE_<wbr>BUDGET</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">256</span> * MIB</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DEFAULT_<wbr>MAX_<wbr>DEPTH</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">1024</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DEFAULT_<wbr>SIZE_<wbr>LIMIT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">4</span> * <a href="../../../engine/core/types.html#symbol-u64">u64</a>{GIB}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBeforePlay</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../undo-stack.html">link_<wbr>history</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mByteBudget</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">DEFAULT_<wbr>BYTE_<wbr>BUDGET</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBytes</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../editor-context/editor-context.html">editor_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDiskBytes</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEdited</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntries</code></td><td><code class="signature">std::<wbr>deque&lt;<wbr>std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="undo-entry.html">undo_<wbr>entry</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrozen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInterrupted</code></td><td><code class="signature">std::vector&lt;<a href="../../../engine/core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Limit<wbr>Lowered</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLinks</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../undo-stack.html">link_<wbr>history</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Links<wbr>Trimmed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMaxDepth</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">DEFAULT_<wbr>MAX_<wbr>DEPTH</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Retry<wbr>Revision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRetryUndo</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSaved</code></td><td><code class="signature">std::<wbr>weak_<wbr>ptr&lt;<wbr><a href="undo-entry.html">undo_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Saved<wbr>At<wbr>Start</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSizeLimit</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature">DEFAULT_<wbr>SIZE_<wbr>LIMIT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSourceOf</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><a href="../undo-stack.html#symbol-undo-source">undo_<wbr>source</a>(u32)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Transactions</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>pair&lt;<wbr>u32,<wbr> <a href="undo-entry.html">undo_<wbr>entry</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `at_save_point` {#function-at-save-point}

<div class="function-declaration" id="function-at-save-point-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> at_save_point() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True at the saved step, never at the same depth on a different branch.</p>

#### `begin_replay` {#function-begin-replay}

<div class="function-declaration" id="function-begin-replay-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<span class="k">const</span> <a href="undo-entry.html">undo_entry</a>&gt; begin_replay(
    <span class="k">bool</span> undo);</code></pre></div>

<p>Moves the cursor for Undo or Redo and holds the command data through dispatch, even if the row leaves the history. Null if there is no such step. File ownership stays with the stack.</p>

#### `begin_transaction` {#function-begin-transaction}

<div class="function-declaration" id="function-begin-transaction-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; begin_transaction(
    std::string_view label,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p>Opens a transaction for the client. <code>INVALID_REQUEST</code> when one is already open.</p>

#### `byte_budget` {#function-byte-budget}

<div class="function-declaration" id="function-byte-budget-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> byte_budget() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `byte_size` {#function-byte-size}

<div class="function-declaration" id="function-byte-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> byte_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Approximate bytes currently held in memory.</p>

#### `can_redo` {#function-can-redo}

<div class="function-declaration" id="function-can-redo-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_redo() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `can_redo_locally` {#function-can-redo-locally}

<div class="function-declaration" id="function-can-redo-locally-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_redo_locally() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A client&#x27;s pending edits will replace the redo steps when the group is interrupted.</p>

#### `can_undo` {#function-can-undo}

<div class="function-declaration" id="function-can-undo-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_undo() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `can_undo_locally` {#function-can-undo-locally}

<div class="function-declaration" id="function-can-undo-locally-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_undo_locally() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Local Undo also takes back a client&#x27;s edits before that client ends its group.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear();</code></pre></div>

<p>Forgets every entry and every open transaction, and deletes the files they keep.</p>

#### `cursor` {#function-cursor}

<div class="function-declaration" id="function-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> cursor() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `discard_at_cursor` {#function-discard-at-cursor}

<div class="function-declaration" id="function-discard-at-cursor-1"><pre><code><span class="k">bool</span> discard_at_cursor(
    <span class="k">bool</span> afterUndo);</code></pre></div>

<p>Removes the entry a failed undo or redo just popped (the one at the cursor for a failed undo, the one below it for a failed redo). False when there is no such entry.</p>

#### `discard_restored_step` {#function-discard-restored-step}

<div class="function-declaration" id="function-discard-restored-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> discard_restored_step(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> coalesceKey);</code></pre></div>

<p>Forget a drag that restored a number, a rotation or the same volume&#x27;s size and offset. Require the sole staged pair to match in both directions and session. The transaction stays open. Ending it empty keeps the cursor, the redo tail, and both history budgets untouched.</p>

#### `disk_size` {#function-disk-size}

<div class="function-declaration" id="function-disk-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> disk_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Bytes of the files the entries keep in the session&#x27;s undo folder.</p>

#### `drop_redo_tail` {#function-drop-redo-tail}

<div class="function-declaration" id="function-drop-redo-tail-1"><pre><code><a href="../../../engine/core/types.html#symbol-usize">usize</a> drop_redo_tail();</code></pre></div>

<p>Removes every entry from the cursor up (the redo tail), with the same bookkeeping as <code>discard_at_cursor</code> (the bytes they held, one revision step when anything went). <code>history.undo</code> calls it after applying an entry that cannot be redone (a file it needs could not be kept). The files of a drop are deleted, being copies of what was dropped; one that may be the only copy is moved to .conjure/recovered. A deletion whose undo is still blocked, because something else has the place, is the only one to have its file: it becomes the next step to undo. So it does wherever else the redo tail goes. Returns how many entries left the redo tail.</p>

#### `end_transaction` {#function-end-transaction}

<div class="function-declaration" id="function-end-transaction-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../undo-stack.html#symbol-undo-push">undo_push</a>&gt; end_transaction(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p>Closes the client&#x27;s transaction and pushes it when it recorded anything (push). <code>INVALID_REQUEST</code> when none is open.</p>

#### `entries` {#function-entries}

<div class="function-declaration" id="function-entries-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<span class="k">const</span> <a href="undo-entry.html">undo_entry</a> *&gt; entries() <span class="k">const</span>;</code></pre></div>

<p>Every entry, oldest first (entries below <code><a href="#function-cursor-1">cursor</a>()</code> are undoable).</p>

#### `fits` {#function-fits}

<div class="function-declaration" id="function-fits-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> fits(
    <span class="k">const</span> <a href="undo-size.html">undo_size</a> &amp;size) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether an otherwise empty history could hold an entry of this size.</p>

#### `forget_save_point` {#function-forget-save-point}

<div class="function-declaration" id="function-forget-save-point-1"><pre><code><span class="k">void</span> forget_save_point() <span class="k">noexcept</span>;</code></pre></div>

<p>An edit outside this history can no longer be undone back to the saved document.</p>

#### `frozen` {#function-frozen}

<div class="function-declaration" id="function-frozen-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> frozen() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `has_open_transaction` {#function-has-open-transaction}

<div class="function-declaration" id="function-has-open-transaction-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_open_transaction() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a client has a transaction that has not yet been interrupted.</p>

#### `has_transaction` {#function-has-transaction}

<div class="function-declaration" id="function-has-transaction-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_transaction(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the client has an open transaction.</p>

#### `keep_failed_step` {#function-keep-failed-step}

<div class="function-declaration" id="function-keep-failed-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> keep_failed_step(
    <span class="k">bool</span> afterUndo);</code></pre></div>

<p>Immediately after a popped step failed without changing anything, put the cursor back and return <code>true</code>. A second consecutive failure in the same direction discards the step and returns <code>false</code> so history can continue. Any intervening change to the entries or cursor resets the retry.</p>

#### `mark_saved` {#function-mark-saved}

<div class="function-declaration" id="function-mark-saved-1"><pre><code><span class="k">void</span> mark_saved() <span class="k">noexcept</span>;</code></pre></div>

<p>Remember the current clean document, separating the next drag from the last saved edit.</p>

#### `max_depth` {#function-max-depth}

<div class="function-declaration" id="function-max-depth-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> max_depth() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `measure` {#function-measure}

<div class="function-declaration" id="function-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a> measure(
    <span class="k">const</span> <a href="undo-entry.html">undo_entry</a> &amp;entry);</code></pre></div>

<p>The memory an entry accounts for: its label, its command names and about what their arguments would take as JSON text. Nothing is written out for it.</p>

#### `memory_budget` {#function-memory-budget}

<div class="function-declaration" id="function-memory-budget-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> memory_budget() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The most memory one entry may take: <code><a href="#function-byte-budget-1">byte_budget</a>()</code>, or <code><a href="#function-size-limit-1">size_limit</a>()</code> when that is less.</p>

#### `pop_for_redo` {#function-pop-for-redo}

<div class="function-declaration" id="function-pop-for-redo-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="undo-entry.html">undo_entry</a>&gt; pop_for_redo();</code></pre></div>

<p>A value snapshot of the entry to redo next (the cursor moves up); nullopt when nothing can be redone.</p>

#### `pop_for_undo` {#function-pop-for-undo}

<div class="function-declaration" id="function-pop-for-undo-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="undo-entry.html">undo_entry</a>&gt; pop_for_undo();</code></pre></div>

<p>A value snapshot of the entry to undo next (the cursor moves down); nullopt when nothing can be undone.</p>

#### `prepare_local_change` {#function-prepare-local-change}

<div class="function-declaration" id="function-prepare-local-change-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> prepare_local_change();</code></pre></div>

<p>Before a person replaces the scene or project, split client groups unless a local edit is still open. Returns <code>false</code> when that local edit must finish first.</p>

#### `push` {#function-push}

<div class="function-declaration" id="function-push-1"><pre><code><a href="../undo-stack.html#symbol-undo-push">undo_push</a> push(
    <a href="undo-entry.html">undo_entry</a> entry);</code></pre></div>

<p>Pushes a complete entry (a batch). Empty entries are ignored. One that does not fit becomes an entry per command, &quot;&lt;label&gt; (1 of 3)&quot;, so when room is needed its own first commands go like any oldest step.</p>

#### `put_back_step` {#function-put-back-step}

<div class="function-declaration" id="function-put-back-step-1"><pre><code><span class="k">void</span> put_back_step(
    <span class="k">bool</span> afterUndo);</code></pre></div>

<p>Puts the cursor back after a popped step that had to wait: nothing changed, and it is no failed try, so the step stays however often this happens.</p>

#### `record` {#function-record}

<div class="function-declaration" id="function-record-1"><pre><code><a href="../undo-stack.html#symbol-undo-push">undo_push</a> record(
    <a href="../editor-command/command-request.html">command_request</a> replay,
    <a href="../editor-command/command-inverse.html">command_inverse</a> inverse,
    std::string_view label,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> coalesceKey);</code></pre></div>

<p>Records one mutating command: appended to the client&#x27;s open transaction when there is one (coalesced with the transaction&#x27;s last record when the key and command match), coalesced into the top entry when the keys match (same non-zero key, same single command name: the new replay replaces the old, the first inverse is kept) and the merged entry fits, otherwise pushed as a new entry after discarding the redo tail. Nothing is recorded while frozen.</p>

#### `revision` {#function-revision}

<div class="function-declaration" id="function-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> revision() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Counts every change of the entries or the cursor: a push, a record coalesced into the top entry, an undo, a redo, a discard, an eviction and <code><a href="#function-clear-1">clear</a>()</code>. A view that follows the stack compares it, as the cursor and the size alone stay the same when an edit at the depth cap evicts the oldest entry.</p>

#### `set_byte_budget` {#function-set-byte-budget}

<div class="function-declaration" id="function-set-byte-budget-1"><pre><code><span class="k">void</span> set_byte_budget(
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> bytes) <span class="k">noexcept</span>;</code></pre></div>

<p>Changes the budget of the entries&#x27; memory and evicts entries until it holds: the oldest undo steps, then, with none left, the redo steps furthest from the cursor (a redo needs those before it). A budget that is not lower than before evicts nothing, also not a redone entry above it (<code>settle_step</code>).</p>

#### `set_frozen` {#function-set-frozen}

<div class="function-declaration" id="function-set-frozen-1"><pre><code><span class="k">void</span> set_frozen(
    <span class="k">bool</span> frozen) <span class="k">noexcept</span>;</code></pre></div>

<p>Suspends recording during Play. Only the objects present at snapshot time acquire their restored handles when recording resumes. A size limit lowered in between takes effect then.</p>

#### `set_limits` {#function-set-limits}

<div class="function-declaration" id="function-set-limits-1"><pre><code><span class="k">void</span> set_limits(
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> steps,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> sizeBytes) <span class="k">noexcept</span>;</code></pre></div>

<p><code><a href="#function-set-max-depth-1">set_max_depth</a>()</code> and <code><a href="#function-set-size-limit-1">set_size_limit</a>()</code> in one, as the user&#x27;s settings give them.</p>

#### `set_max_depth` {#function-set-max-depth}

<div class="function-declaration" id="function-set-max-depth-1"><pre><code><span class="k">void</span> set_max_depth(
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> depth) <span class="k">noexcept</span>;</code></pre></div>

<p>Changes the depth cap (at least 1) and evicts like <code>set_byte_budget</code>.</p>

#### `set_size_limit` {#function-set-size-limit}

<div class="function-declaration" id="function-set-size-limit-1"><pre><code><span class="k">void</span> set_size_limit(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> bytes) <span class="k">noexcept</span>;</code></pre></div>

<p>Changes the limit of what the entries hold in memory and on disk together, and evicts like <code>set_byte_budget</code>.</p>

#### `set_source_resolver` {#function-set-source-resolver}

<div class="function-declaration" id="function-set-source-resolver-1"><pre><code><span class="k">void</span> set_source_resolver(
    std::function&lt;<a href="../undo-stack.html#symbol-undo-source">undo_source</a>(u32)&gt; resolver);</code></pre></div>

<p>How the stack tells who made an entry from its client id as the entry is pushed (<code>undo_entry::source</code>): the editor context asks its protocol server. Without one, client 0 is <code>EDITOR</code> and any other <code>CLIENT</code>.</p>

#### `settle_step` {#function-settle-step}

<div class="function-declaration" id="function-settle-step-1"><pre><code><a href="../../../engine/core/types.html#symbol-usize">usize</a> settle_step(
    <span class="k">bool</span> afterUndo);</code></pre></div>

<p>Counts the entry an undo or redo has just applied anew: an undone or redone step moves files into the undo folder or out of it. When it needs more room than before and the limits are passed, the redo steps furthest from the cursor go first (the undone entry itself can be the last of them), then the oldest undo steps. A redone entry stays whatever its size until the next one is pushed: it can hold the only copy of a file, and nobody was asked. Returns how many redo steps were removed.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `size_limit` {#function-size-limit}

<div class="function-declaration" id="function-size-limit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> size_limit() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `size_of` {#function-size-of}

<div class="function-declaration" id="function-size-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="undo-size.html">undo_size</a> size_of(
    <span class="k">const</span> <a href="undo-entry.html">undo_entry</a> &amp;entry);</code></pre></div>

<p><code><a href="#function-measure-1">measure</a>()</code>, and the bytes of the files the entry&#x27;s requests keep on disk now, each file once.</p>

<div class="function-declaration" id="function-size-of-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="undo-size.html">undo_size</a> size_of(
    std::string_view label,
    <span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a> &amp;replay,
    <span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a> &amp;inverse);</code></pre></div>

<p><code><a href="#function-size-of-1">size_of</a>()</code> an entry of this one command.</p>

#### `split_client_groups` {#function-split-client-groups}

<div class="function-declaration" id="function-split-client-groups-1"><pre><code><span class="k">void</span> split_client_groups();</code></pre></div>

<p>Interrupts groups before a local history or scene command. Their labels survive until their clients end them, and their next edits start fresh steps.</p>

#### `start_new` {#function-start-new}

<div class="function-declaration" id="function-start-new-1"><pre><code><span class="k">void</span> start_new();</code></pre></div>

<p>Forgets every entry and what open transactions recorded; those stay open. For a change that was not recorded: nothing from before it can be taken back correctly any more.</p>

#### `total_size` {#function-total-size}

<div class="function-declaration" id="function-total-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> total_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code><a href="#function-byte-size-1">byte_size</a>()</code> and <code><a href="#function-disk-size-1">disk_size</a>()</code> together: what <code><a href="#function-size-limit-1">size_limit</a>()</code> limits.</p>

#### `transaction_of` {#function-transaction-of}

<div class="function-declaration" id="function-transaction-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="undo-entry.html">undo_entry</a> *transaction_of(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the client&#x27;s open transaction has recorded so far; <code>null</code> when none is open.</p>

### Private

#### `add_size` {#function-add-size}

<div class="function-declaration" id="function-add-size-1"><pre><code><span class="k">void</span> add_size(
    <a href="undo-entry.html">undo_entry</a> &amp;entry);</code></pre></div>

#### `append` {#function-append}

<div class="function-declaration" id="function-append-1"><pre><code><span class="k">void</span> append(
    <a href="undo-entry.html">undo_entry</a> entry);</code></pre></div>

#### `drop_last_redo` {#function-drop-last-redo}

<div class="function-declaration" id="function-drop-last-redo-1"><pre><code><span class="k">void</span> drop_last_redo(
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> blockedAt,
    <span class="k">bool</span> expires);</code></pre></div>

#### `drop_oldest` {#function-drop-oldest}

<div class="function-declaration" id="function-drop-oldest-1"><pre><code><span class="k">void</span> drop_oldest();</code></pre></div>

#### `evict` {#function-evict}

<div class="function-declaration" id="function-evict-1"><pre><code><span class="k">void</span> evict(
    <span class="k">bool</span> byDepth = true,
    <span class="k">bool</span> bySize = true);</code></pre></div>

#### `find_transaction` {#function-find-transaction}

<div class="function-declaration" id="function-find-transaction-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="undo-entry.html">undo_entry</a> *find_transaction(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">noexcept</span>;</code></pre></div>

#### `has_client_edits` {#function-has-client-edits}

<div class="function-declaration" id="function-has-client-edits-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_client_edits() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_over_size` {#function-is-over-size}

<div class="function-declaration" id="function-is-over-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_over_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `order_edits` {#function-order-edits}

<div class="function-declaration" id="function-order-edits-1"><pre><code><span class="k">void</span> order_edits(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

#### `push_entry` {#function-push-entry}

<div class="function-declaration" id="function-push-entry-1"><pre><code><a href="../undo-stack.html#symbol-undo-push">undo_push</a> push_entry(
    <a href="undo-entry.html">undo_entry</a> entry);</code></pre></div>

#### `release_unused_links` {#function-release-unused-links}

<div class="function-declaration" id="function-release-unused-links-1"><pre><code><span class="k">void</span> release_unused_links() <span class="k">noexcept</span>;</code></pre></div>

#### `retained_links` {#function-retained-links}

<div class="function-declaration" id="function-retained-links-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<a href="../undo-stack.html">link_history</a>&gt; retained_links(
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> first,
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a>&gt; inverses,
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a>&gt; replays) <span class="k">const</span>;</code></pre></div>

#### `steps_over_size` {#function-steps-over-size}

<div class="function-declaration" id="function-steps-over-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> steps_over_size() <span class="k">const</span>;</code></pre></div>

#### `subtract_size` {#function-subtract-size}

<div class="function-declaration" id="function-subtract-size-1"><pre><code><span class="k">void</span> subtract_size(
    <span class="k">const</span> <a href="undo-entry.html">undo_entry</a> &amp;entry);</code></pre></div>

#### `trim_links` {#function-trim-links}

<div class="function-declaration" id="function-trim-links-1"><pre><code><span class="k">void</span> trim_links();</code></pre></div>

#### `with_links` {#function-with-links}

<div class="function-declaration" id="function-with-links-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="undo-size.html">undo_size</a> with_links(
    <a href="undo-size.html">undo_size</a> size,
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a>&gt; inverses,
    std::span&lt;<span class="k">const</span> <a href="../editor-command/command-request.html">command_request</a>&gt; replays,
    <span class="k">bool</span> keepTop = false) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-undo-source"></a>
<a id="function-undo-source-1"></a>
<!-- doc-legacy-anchors:end -->
