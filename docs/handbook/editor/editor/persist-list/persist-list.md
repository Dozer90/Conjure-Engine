---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [persist_list.h](../persist-list.md)

# persist_list
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/persist_list.h` |
| Source File Path | `engine/src/editor/core/persist_list.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API persist_list
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">persist_list();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">persist_list(
    <a href="persist-list.html">persist_list</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~persist_list();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mDisplaced</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-entry.html">persist_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntries</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-entry.html">persist_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLevels</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-list-level-source.html">level_<wbr>source</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Removed<wbr>Scripts</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="persist-entry.html">persist_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Revision</code></td><td><code class="signature">std::optional&lt;<a href="../../../engine/core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStructure</code></td><td><code class="signature">std::optional&lt;<a href="../../../engine/core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mVersion</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNDO_<wbr>LABEL_<wbr>FORMAT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Persist from play ({})"</span></code></td><td>The undo label of the applied pins; {} is their number.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply` {#function-apply}

<div class="function-declaration" id="function-apply-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="persist-report.html">persist_report</a> apply(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="persist-capture.html">persist_capture</a> &amp;captured);</code></pre></div>

<p>Applies captured values after the restore and the undo thaw, as one undo entry labelled <code>UNDO_LABEL_FORMAT</code> pushed past any open transaction. Each pin is all or nothing: a pin whose commands fail is rolled back and reported with the command&#x27;s error code, and the others still apply. When the failed pin restores entities created during play, every step is taken back and the apply starts over without it, so a pin whose values name those entities is reported with <code>REFERENCE_NOT_PERSISTED</code> instead of keeping a reference to an entity that is gone. Every <code>ENTITY</code> pin places its entities before a children pin destroys what play destroyed below it, so the destroy never takes an entity another pin placed elsewhere; a pin whose entity it takes anyway (one with no parent of the stop to go to) is reported with <code>ENTITY_NOT_FOUND</code>. Only existing commands run (<code>component.set</code> / add / remove, <code>entity.restore</code> / <code>set_parent</code> / <code>set_enabled</code> / destroy), so redo replays what happened: the script component&#x27;s packed entity ids travel with their guids (<code>component.set</code> / add entityRefs) and land on the entities the redo restores. A value already in place costs no command. Nothing is pushed when no command ran.</p>

#### `capture` {#function-capture}

<div class="function-declaration" id="function-capture-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="persist-capture.html">persist_capture</a> capture(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../engine/scene/scene-snapshot/scene-snapshot.html">scene::scene_snapshot</a> &amp;snapshot) <span class="k">const</span>;</code></pre></div>

<p>Reads every pinned value from the playing scene: <code>ENTITY</code> first, in hierarchy order, then <code>COMPONENT</code>, then <code>FIELD</code>. It changes nothing in the scene but the guid of a play-created entity an <code>ENTITY</code> pin keeps when it has none (the restore throws the play scene away). A pin is skipped with a reason, never dropped: its entity is gone (<code>ENTITY_DESTROYED</code>), its component is (<code>COMPONENT_REMOVED</code>), its path no longer resolves (<code>PATH_NOT_FOUND</code>), or a value names an entity that will not exist after the restore: one created during play that no <code>ENTITY</code> pin keeps (<code>REFERENCE_NOT_PERSISTED</code>). Pins inside the subtree a children pin keeps at the stop are applied with it. Runs before the script runtime leaves play mode, whose OnDestroy calls may change the scene.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">bool</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Removes every pin; <code>true</code> when there was one.</p>

#### `drop` {#function-drop}

<div class="function-declaration" id="function-drop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="persist-report.html">persist_report</a> drop(
    <span class="k">const</span> <a href="persist-capture.html">persist_capture</a> &amp;captured,
    std::string_view message);</code></pre></div>

<p>The report of captured values that could not be applied because the snapshot restore failed: every pin skipped with <code>RESTORE_FAILED</code> (or its capture reason).</p>

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `entries` {#function-entries}

<div class="function-declaration" id="function-entries-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="persist-entry.html">persist_entry</a>&gt; entries() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_pinned` {#function-is-pinned}

<div class="function-declaration" id="function-is-pinned-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_pinned(
    <span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;entity) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when a pin names the entity (any scope; a children pin covers only its own entity here).</p>

#### `pin` {#function-pin}

<div class="function-declaration" id="function-pin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="persist-pin-result.html">persist_pin_result</a>&gt; pin(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../engine/scene/scene-snapshot/scene-snapshot.html">scene::scene_snapshot</a> *snapshot,
    <span class="k">const</span> <a href="persist-request.html">persist_request</a> &amp;request);</code></pre></div>

<p>Validates and adds a pin. <code>WRONG_PLAY_STATE</code> while editing, <code>ENTITY_NOT_FOUND</code> for a dead entity, the path errors of <code>component.set</code> (<code>INVALID_ARGS</code>, <code>TYPE_NOT_FOUND</code>, <code>PATH_NOT_FOUND</code>, also for a path the component&#x27;s JSON does not have), <code>COMPONENT_NOT_FOUND</code> when the entity lacks the component, <code>INVALID_ARGS</code> for children on a <code>COMPONENT</code> or <code>FIELD</code> pin, a path and a component that disagree, and the guid, parent and disabled components (an <code>ENTITY</code> pin keeps the last two). <code>snapshot</code> tells play-created entities and components (promotion); <code>null</code> promotes nothing. Gives the entity a guid when it has none.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `unpin` {#function-unpin}

<div class="function-declaration" id="function-unpin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt; unpin(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="persist-unpin-request.html">persist_unpin_request</a> &amp;request);</code></pre></div>

<p>Removes the pins the request names (<code><a href="persist-unpin-request.html">persist_unpin_request</a></code>) and answers how many; 0 when none matched. <code>INVALID_ARGS</code> without an entity and without all, for all with a component or a path, and for a path and a component that disagree; the path errors of <code>component.set</code>.</p>

#### `version` {#function-version}

<div class="function-declaration" id="function-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> version() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Moves on every change of the list, so a UI cache (hierarchy markers, the Persist panel) can tell when to rebuild without comparing the entries.</p>

### Private

#### `check_destinations` {#function-check-destinations}

<div class="function-declaration" id="function-check-destinations-1"><pre><code><span class="k">void</span> check_destinations(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../engine/scene/scene-snapshot/scene-snapshot.html">scene::scene_snapshot</a> &amp;snapshot);</code></pre></div>

#### `follow_pins` {#function-follow-pins}

<div class="function-declaration" id="function-follow-pins-1"><pre><code><span class="k">void</span> follow_pins(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `level_of` {#function-level-of}

<div class="function-declaration" id="function-level-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/scene/scene/scene-id.html">scene::scene_id</a> level_of(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../engine/ecs/entity/entity.html">ecs::entity</a> target);</code></pre></div>

#### `remember_levels` {#function-remember-levels}

<div class="function-declaration" id="function-remember-levels-1"><pre><code><span class="k">void</span> remember_levels(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../engine/scene/scene-manager/scene-records.html">scene::scene_records</a> &amp;records);</code></pre></div>

#### `same_level` {#function-same-level}

<div class="function-declaration" id="function-same-level-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> same_level(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../engine/scene/scene/scene-id.html">scene::scene_id</a> a,
    <a href="../../../engine/scene/scene/scene-id.html">scene::scene_id</a> b) <span class="k">const</span>;</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="persist-list.html">persist_list</a> &amp;<span class="k">operator</span>=(
    <a href="persist-list.html">persist_list</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-follow-scripts"></a>
<a id="function-follow-scripts-1"></a>
<!-- doc-legacy-anchors:end -->
