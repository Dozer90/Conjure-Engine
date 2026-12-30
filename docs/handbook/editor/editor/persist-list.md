---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# persist_list.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/persist_list.h` |
| C++ guides | [Headless mode and the command model](guides/headless-and-commands.md), [The editor](guides/index.md) |

<p>Play-mode persist. While playing or paused a user or a protocol client pins a field, a whole component or a whole entity; <code>play.stop</code> reads the pinned values before the snapshot restore and applies them after it as one undo entry, &quot;Persist from play (N)&quot;. Pins are UI state like the selection: not undoable, cleared at <code>play.start</code> and after <code>play.stop</code>, never saved. The <code><a href="play-controller/play-controller.html">play_controller</a></code> owns the list (main thread only) and announces every change with the <code>persist.changed</code> event.</p>

## Structs

| File | Description |
|---|---|
| [`persist_capture`](persist-list/persist-capture.md) | The pinned values read at <code>play.stop</code>, in the order <code>apply()</code> takes them (<code>ENTITY</code> in hierarchy order, then <code>COMPONENT</code>, then <code>FIELD</code>), and the pins that could not be read. |
| [`persist_captured_entry`](persist-list/persist-captured-entry.md) | What <code>capture()</code> read for one pin. |
| [`persist_entry`](persist-list/persist-entry.md) | One pin. |
| [`persist_list::level_source`](persist-list/persist-list-level-source.md) |  |
| [`persist_member`](persist-list/persist-member.md) | One entity an <code>ENTITY</code> pin keeps: the entity, or with children each entity of its subtree at the stop. |
| [`persist_pin_result`](persist-list/persist-pin-result.md) | What <code>pin()</code> did. |
| [`persist_reference`](persist-list/persist-reference.md) | An entity reference inside a captured component value. |
| [`persist_report`](persist-list/persist-report.md) | The outcome of the pins at <code>play.stop</code>. |
| [`persist_request`](persist-list/persist-request.md) | What <code>play.persist</code> asks for: no component and no path is <code>ENTITY</code>, a component without a path <code>COMPONENT</code>, a path <code>FIELD</code> (the component then is the path&#x27;s first segment; one given as well must name the same type). |
| [`persist_skip`](persist-list/persist-skip.md) | One pin <code>play.stop</code> did not apply. |
| [`persist_unpin_request`](persist-list/persist-unpin-request.md) | What <code>play.unpersist</code> asks for: all without an entity removes every pin, all with an entity every pin on it; otherwise the entity&#x27;s <code>ENTITY</code>, <code>COMPONENT</code> or <code>FIELD</code> pin as for <code><a href="persist-list/persist-request.html">persist_request</a></code>. |
| [`persist_value`](persist-list/persist-value.md) | One component as <code>play.stop</code> read it. A reflected component is in the protocol form (entity references are guid strings, resolved again when the value is written). A component whose serializer owns its form (the script component) holds the packed entity ids of the play session: <code>retarget</code> is set, and the value is written with its references as <code>component.set</code> / add entityRefs, which rewrite them to the entities that carry their guids each time the command runs (the apply and every redo). |

## Classes

| File | Description |
|---|---|
| [`persist_list`](persist-list/persist-list.md) |  |

## Enumerations

### `persist_scope` {#symbol-persist-scope}

```cpp
enum class persist_scope : u8 {
    FIELD = 0,      // one property path inside one component ("transform.position", "script.scripts[0].fields.x")
    COMPONENT,      // one whole component
    ENTITY          // every component, the name, the enabled state and the parent; the subtree with `children`
};
```

What a pin keeps.

## Forward Declarations

### `editor_context` {#symbol-editor-context}

```cpp
class editor_context;
```

### `scene_records` {#symbol-scene-records}

```cpp
struct scene_records;
```

### `scene_snapshot` {#symbol-scene-snapshot}

```cpp
struct scene_snapshot;
```

## Functions

### Public

#### `persist_covers` {#function-persist-covers}

<div class="function-declaration" id="function-persist-covers-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> persist_covers(
    <span class="k">const</span> <a href="persist-list/persist-entry.html">persist_entry</a> &amp;entry,
    <span class="k">const</span> <a href="../../engine/core/uuid/uuid.html">core::uuid</a> &amp;entity,
    std::string_view component,
    std::string_view pointer,
    <a href="../../engine/core/types.html#symbol-u64">u64</a> scriptIdentity = <span class="mi">0</span>) <span class="k">noexcept</span>;</code></pre></div>

<p>True when the pin keeps a place of its own entity, by the list&#x27;s rules: <code>component</code> is the registered name (&quot;&quot; = the entity as a whole) and <code>pointer</code> the place inside it (&quot;&quot; = all of it). An <code>ENTITY</code> pin keeps every place of its entity; a <code>COMPONENT</code> pin every place of its component; a <code>FIELD</code> pin the places within its pointer, so a whole component is kept only by a <code>COMPONENT</code> or an <code>ENTITY</code> pin and the entity as a whole only by an <code>ENTITY</code> pin. A place of another entity is <code>false</code>: what a children pin keeps below its entity depends on the tree, which the caller walks.</p>

#### `pinned_script` {#function-pinned-script}

<div class="function-declaration" id="function-pinned-script-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="../../engine/core/types.html#symbol-u32">u32</a>&gt; pinned_script(
    <span class="k">const</span> <a href="persist-list/persist-entry.html">persist_entry</a> &amp;entry) <span class="k">noexcept</span>;</code></pre></div>

<p>The script whose section the pin keeps, or nothing for an individual field or another component.</p>

#### `to_json` {#function-to-json}

<div class="function-declaration" id="function-to-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../engine/core/json/document/json-document.html">core::json::document</a> to_json(
    <span class="k">const</span> <a href="persist-list/persist-entry.html">persist_entry</a> &amp;entry);</code></pre></div>

<p>The wire form of a pin: {entity, scope, component, path, children, <code>clientId</code>, <code>pinnedAtFrame</code>}.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="persist-list.html#symbol-persist-scope">persist_scope</a> scope) <span class="k">noexcept</span>;</code></pre></div>

<p>The wire name of a scope (&quot;field&quot;, &quot;component&quot;, &quot;entity&quot;).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
