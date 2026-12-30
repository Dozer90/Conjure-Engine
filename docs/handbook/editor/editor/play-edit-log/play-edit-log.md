---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [play_edit_log.h](../play-edit-log.md)

# play_edit_log
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/play_edit_log.h` |
| Source File Path | `engine/src/editor/core/play_edit_log.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API play_edit_log
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">play_edit_log();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">play_edit_log(
    <a href="play-edit-log.html">play_edit_log</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~play_edit_log();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">MAX_PLACES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">4096</span></code></td><td>The most places the log keeps: past it the oldest place is forgotten, so an agent that sets thousands of different values in one session costs a bounded amount. A forgotten place&#x27;s value is then judged against the snapshot alone (the game, or nothing).</td></tr>
<tr><td>private</td><td><code class="signature">mEdits</code></td><td><code class="signature">std::vector&lt;<a href="play-edit.html">play_edit</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNextOrder</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Places<wbr>Version</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `changed_by` {#function-changed-by}

<div class="function-declaration" id="function-changed-by-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a> changed_by(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../persist-list/persist-entry.html">persist_entry</a> &amp;entry) <span class="k">const</span>;</code></pre></div>

<p>What last changed what a pin keeps, during this play session: the origin of the latest command that changed its place, while the place still holds what that command left (a command that changed the entity as a whole is held to every component it left); <code>GAME</code> when it holds something else, or when no command changed it and it differs from the snapshot of <code>play.start</code>; <code>NONE</code> when nothing changed it. A <code>FIELD</code> pin is judged at its value, a <code>COMPONENT</code> pin by its component, an <code>ENTITY</code> pin by every component its entity has or had (a children pin by its own entity). A gone entity was destroyed by the command whose edit removed it when that is the entity&#x27;s latest edit, and otherwise by the game (no command, or a command that left it alive, last). <code>NONE</code> while editing.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets every edit. <code><a href="#function-places-version-1">places_version</a>()</code> keeps counting: it moves once when a place was forgotten.</p>

#### `edits` {#function-edits}

<div class="function-declaration" id="function-edits-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="play-edit.html">play_edit</a>&gt; edits() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `note` {#function-note}

<div class="function-declaration" id="function-note-1"><pre><code><span class="k">void</span> note(
    <a href="../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../editor-command/command-inverse.html">command_inverse</a> &amp;inverse,
    <span class="k">const</span> <a href="../../../engine/core/json/value/json-value.html">core::json::value</a> &amp;result,
    <a href="../play-edit-log.html#symbol-edit-origin">edit_origin</a> origin);</code></pre></div>

<p>Records what a command that just ran changed, read from its inverse (which names the places it puts back) and its result: <code>component.set</code> and <code>set_many</code> their values, <code>component.add</code> and remove a whole component, <code>entity.rename</code>, <code>set_enabled</code> and <code>set_parent</code> the name, the disabled tag and the parent link, <code>entity.set_transform</code> each member of the local transform it changed (/position, /rotation, /scale: the inverse&#x27;s previous transform against the result&#x27;s <code>local</code>; the whole transform when no member changed or the result has no <code>local</code> object, as for a step of a batch), <code>editor.batch</code> each child; any other command the entities its inverse and result name, as wholes (a created or duplicated entity, a destroyed or restored subtree, a reverted prefab). Each place keeps its latest edit and what the command left, read now from the scene: the component, every editable component of an entity changed as a whole, or that the entity is gone.</p>

#### `places_version` {#function-places-version}

<div class="function-declaration" id="function-places-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> places_version() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Moves when the log gains a place it did not hold (a later edit of a place it holds does not move it) and when <code><a href="#function-clear-1">clear</a>()</code> forgets any place. It never goes back for the log&#x27;s lifetime, so a UI cache (the hierarchy&#x27;s unpinned-change dot) never sees one number in two play sessions.</p>

### Private

#### `keep` {#function-keep}

<div class="function-declaration" id="function-keep-1"><pre><code><span class="k">bool</span> keep(
    <a href="play-edit.html">play_edit</a> edit);</code></pre></div>

<p>Keeps the edit as its place&#x27;s latest; <code>true</code> when the log did not hold the place (<code>places_version</code> moved).</p>

#### `latest` {#function-latest}

<div class="function-declaration" id="function-latest-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="play-edit.html">play_edit</a> *latest(
    <span class="k">const</span> <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;entity,
    std::string_view component,
    std::string_view pointer,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> scriptIdentity = <span class="mi">0</span>) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="play-edit-log.html">play_edit_log</a> &amp;<span class="k">operator</span>=(
    <a href="play-edit-log.html">play_edit_log</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
