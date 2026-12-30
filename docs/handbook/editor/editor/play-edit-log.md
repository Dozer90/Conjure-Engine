---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# play_edit_log.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/play_edit_log.h` |
| C++ guides | [Headless mode and the command model](guides/headless-and-commands.md), [The editor](guides/index.md) |

<p>Who changed what during play (the Persist table&#x27;s &quot;Changed by&quot; column). While the scene plays or is paused, the dispatcher hands the play controller every scene edit a command makes, with the command&#x27;s origin: the Inspector, a gizmo drag in the Scene view, the editor&#x27;s other UI, or a protocol client. The log keeps, for each place an edit reached (a value inside a component, a whole component, or the entity as a whole), the latest edit&#x27;s origin and what that edit left: the component, every component of an entity a command changed as a whole, or that it removed the entity. A value changed without a command was changed by the running game (its scripts and systems): it no longer holds what the last edit left, or, with no edit, what the snapshot of <code>play.start</code> held; an entity gone without a command removing it last was destroyed by the game. The log names only what it can tell from those, never a guess. Main thread only; the play controller clears it at <code>play.start</code> and <code>play.stop</code>.</p>

## Structs

| File | Description |
|---|---|
| [`play_edit`](play-edit-log/play-edit.md) | One place a command changed during play, and the latest such change. |

## Classes

| File | Description |
|---|---|
| [`play_edit_log`](play-edit-log/play-edit-log.md) |  |

## Enumerations

### `edit_origin` {#symbol-edit-origin}

```cpp
enum class edit_origin : u8 {
    NONE = 0,       // nothing changed it in this play session
    EDITOR,         // a command of the editor's own UI other than the two below (a menu, the Hierarchy)
    INSPECTOR,      // a command of the Inspector (a value edited there)
    GIZMO,          // a command of a gizmo drag in the Scene view
    CLIENT,         // a command of a protocol client (an agent, a command file, the AI session panel)
    GAME            // no command: the running game, its scripts and systems
};
```

What last changed a value during play.

## Forward Declarations

### `editor_context` {#symbol-editor-context}

```cpp
class editor_context;
```

## Functions

### Public

#### `changed_from_edited` {#function-changed-from-edited}

<div class="function-declaration" id="function-changed-from-edited-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> changed_from_edited(
    <a href="editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view component,
    <span class="k">const</span> <a href="../../engine/core/json/document/json-document.html">core::json::document</a> &amp;live,
    <span class="k">const</span> <a href="../../engine/core/json/document/json-document.html">core::json::document</a> &amp;before,
    std::string_view pointer,
    std::optional&lt;<a href="../../engine/core/types.html#symbol-u8">u8</a>&gt; playIndex = {});</code></pre></div>

<p>True when play changed the value at <code>pointer</code> (&quot;&quot; = the whole component, <code>same_as_edited</code>) of a component: the running form differs from the edited form there, or only one of them has it. One script entry (&quot;/scripts/1&quot;) compares as <code>same_as_edited</code> compares the scripts, and a script field the edited form leaves out compares with its class default, as a place inside such a field does with the same place there.</p>

#### `same_as_edited` {#function-same-as-edited}

<div class="function-declaration" id="function-same-as-edited-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> same_as_edited(
    <a href="editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view component,
    <span class="k">const</span> <a href="../../engine/core/json/value/json-value.html">core::json::value</a> &amp;live,
    <span class="k">const</span> <a href="../../engine/core/json/value/json-value.html">core::json::value</a> &amp;before);</code></pre></div>

<p>True when the running form of a component (<code>live</code>, as <code>component.get</code> reads it) holds what its edited form held (<code>before</code>, a play snapshot&#x27;s <code>scene_snapshot::component_json</code>, or any edited JSON): the script component&#x27;s running scripts carry their started and created flags (runtime state, not values) and every field of their class, where the edited form holds only the fields set while editing, so a field it leaves out compares with the class default (a class the runtime does not know has no running instance to add fields). Any other component is compared exactly (<code><a href="../../engine/core/json/value/json-value.html">core::json::value</a></code>&#x27;s ==: an integer never equals a real, so 2 and 2.0 differ, as a native component writes its numbers one way). <code>component</code> is the registered name.</p>

#### `same_json_value` {#function-same-json-value}

<div class="function-declaration" id="function-same-json-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> same_json_value(
    <span class="k">const</span> <a href="../../engine/core/json/value/json-value.html">core::json::value</a> &amp;left,
    <span class="k">const</span> <a href="../../engine/core/json/value/json-value.html">core::json::value</a> &amp;right);</code></pre></div>

<p>Two JSON values compared as values: numbers by their value whatever their spelling (a script field set as 2 while editing reads 2.0 from the running instance), objects regardless of member order.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="play-edit-log.html#symbol-edit-origin">edit_origin</a> origin) <span class="k">noexcept</span>;</code></pre></div>

<p>The wire name of an origin: &quot;none&quot;, &quot;editor&quot;, &quot;inspector&quot;, &quot;gizmo&quot;, &quot;client&quot;, &quot;game&quot;.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
