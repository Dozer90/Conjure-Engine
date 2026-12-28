---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# handles.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/handles.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>The game UI&#x27;s identities and its error category. An instance is named by an <code><a href="handles/instance-handle.html">instance_handle</a></code>, a <code><a href="../core/containers/slot-map/slot-map.html">core::slot_map</a></code> key packed as generation &lt;&lt; 32 | index: erase bumps the generation, 0 is never issued and a wrapped slot is retired, so a stale handle fails with <code>INSTANCE_NOT_ALIVE</code> and never aliases. Every call that takes a handle revalidates it.</p>

## Structs

| File | Description |
|---|---|
| [`element_handle`](handles/element-handle.md) | An element of an instance: the instance and a per-instance <code><a href="../core/containers/slot-map/slot-map.html">slot_map</a></code> key of the element, packed as an <code><a href="handles/instance-handle.html">instance_handle</a></code> is. An authored node keeps its handle while its node lives; a removed one fails with <code>ELEMENT_NOT_ALIVE</code>. |
| [`instance_handle`](handles/instance-handle.md) | An instance of a UI document: its context and slot in the context&#x27;s instance table, and the generation of that slot when the instance was created. The all-zero handle is <code>null</code> (an empty registration); generation 0 is never issued. |
| [`renderer_target_ref`](handles/renderer-target-ref.md) | An opaque render target the engine maps to a renderer target, so <code>conjure_ui</code> stays free of renderer types. The <code>null</code> reference is the game view. |
| [`subscription_handle`](handles/subscription-handle.md) | A subscription a C# handler holds on an instance&#x27;s event, packed as an <code><a href="handles/instance-handle.html">instance_handle</a></code> is. The <code>null</code> handle is no subscription. |

## Enumerations

### `context_id` {#symbol-context-id}

```cpp
enum class context_id : u16 {
    NONE = 0,
    GAME = 1
};
```

A context&#x27;s id. The runtime creates the <code>GAME</code> context as <code>GAME_CONTEXT</code>; 0 is never a context, and an id fits the 16 bits an <code><a href="handles/instance-handle.html">instance_handle</a></code> gives it.

### `ui_error` {#symbol-ui-error}

```cpp
enum class ui_error : u16 {
    NONE = 0,
    INSTANCE_NOT_ALIVE,     // a stale or never-issued instance handle
    ELEMENT_NOT_ALIVE,      // a stale element handle (elements arrive with the element tree)
    CONTEXT_NOT_FOUND,      // no context has the id
    ALREADY_REGISTERED,     // the context already holds a registration of that name
    READ_ONLY,              // a write its direction refuses: backend to OUTPUT, player or frontend to INPUT
    KIND_MISMATCH,          // the value's kind is not the member's
    CONTRACT_MISMATCH,      // the instance's contract hash is not the one the caller compiled against
    UNKNOWN_MEMBER,         // the member index is outside the instance's store
    WRONG_THREAD,           // a call from a thread other than the context's owner
    LIMIT_REACHED,          // a context already holds MAX_INSTANCES_PER_CONTEXT instances
    NOT_YET_SUPPORTED,      // a form this build of the runtime does not run yet (a 's kind or option)
    DOCUMENT_INVALID,       // a UI or registry document failed its schema; the diagnostics say where
    QUEUE_FULL,             // a context's manager queue, or an instance's element writes, are full this frame
    NOT_EXPOSED,            // the element is not exposed in the contract, so Game code does not reach it
    BINDING_OWNED,          // a binding of the document writes the property, so Game code only reads it
    WRONG_PRESENTATION,     // a modal cannot replace a screen, and a screen cannot be pushed
    ALREADY_PRESENTED,      // an earlier call already opened that menu
    COUNT
};
```

Failure conditions of the game UI runtime. Values are stable: the bindings map each to a status C# turns into an exception (8.7).

## Type Aliases

### `member_index` {#symbol-member-index}

```cpp
using member_index = u16;
```

A member&#x27;s dense index in its instance&#x27;s store: valid only under the contract hash it was resolved against.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-GAME_CONTEXT"></a><code>GAME_CONTEXT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="handles.html#symbol-context-id">context_<wbr>id</a></code> | <code class="signature">context_id::GAME</code> | The one <code>GAME</code> context of a runtime (id 1, player <code>ANY</code>, the whole game surface). |
| <a id="variable-INSTANCE_SLOT_BITS"></a><code>INSTANCE_SLOT_BITS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16</span></code> | The bits of <code>instance_handle::index</code> that hold the slot in the context&#x27;s instance table; the bits above hold the context id, so a handle alone names its context (C# keeps only the packed <code><a href="../core/types.html#symbol-u64">u64</a></code>). |
| <a id="variable-INVALID_INSTANCE_SLOT"></a><code>INVALID_INSTANCE_SLOT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>xFFFFFFFF</code> | The instance slot that names no instance: a change with no place. |
| <a id="variable-MAX_INSTANCES_PER_CONTEXT"></a><code>MAX_INSTANCES_PER_CONTEXT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4096</span></code> | Instances one context may hold in every configuration; a further create fails with <code>LIMIT_REACHED</code>. |
| <a id="variable-NO_MEMBER"></a><code>NO_MEMBER</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="handles.html#symbol-member-index">member_<wbr>index</a></code> | <code class="signature"><span class="mi">0</span>xFFFF</code> | The member index that names no member. |
| <a id="variable-NO_NODE"></a><code>NO_NODE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u16">u16</a></code> | <code class="signature"><span class="mi">0</span>xFFFF</code> | The node index that names no node: a change whose place is the instance itself. |

## Macros

### `CONJURE_DECLARE_ERROR_CATEGORY` {#symbol-conjure-declare-error-category}

```cpp
CONJURE_DECLARE_ERROR_CATEGORY(conjure::ui::ui_error, "ui", conjure::ui::ui_error_name)
```

## Functions

### Public

#### `ui_error_name` {#function-ui-error-name}

<div class="function-declaration" id="function-ui-error-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view ui_error_name(
    <a href="handles.html#symbol-ui-error">ui_error</a> code) <span class="k">noexcept</span>;</code></pre></div>

<p>The stable upper-case enumerator name of a code (&quot;<code>INSTANCE_NOT_ALIVE</code>&quot;); &quot;&quot; for unknown values.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
