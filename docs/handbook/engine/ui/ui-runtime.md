---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# ui_runtime.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/ui_runtime.h` |
| C++ guides | [UI](guides/index.md), [Running the game UI](guides/running-game-ui.md) |

<p>The runtime. Owned by the thread that creates it (the main thread); calls from any other thread fail with <code>WRONG_THREAD</code> or assert. Not copyable or movable: the engine and the bindings keep a pointer to it.</p>

## Structs

| File | Description |
|---|---|
| [`event_delivery`](ui-runtime/event-delivery.md) | One delivery of one queued occurrence to one live subscription, in delivery order, or one release of a subscription whose instance is gone (8.6). The engine copies these into the scripting layer&#x27;s <code><a href="../scripting/native-api/conjure-ui-event-record.html">conjure_ui_event_record</a></code> array (status <code>PENDING</code>, or <code>RELEASED</code> for a release); payloads share one blob. |
| [`runtime_counters`](ui-runtime/runtime-counters.md) | Work counters since the runtime was created (&#x27;s push tests and the inspector): an idle frame moves none of them. |
| [`runtime_desc`](ui-runtime/runtime-desc.md) | What a runtime starts with. |
| [`subscription_desc`](ui-runtime/subscription-desc.md) | A C# subscription to one event of one instance: native keeps the managed slot and generation, never a delegate. |

## Classes

| File | Description |
|---|---|
| [`ui_runtime`](ui-runtime/ui-runtime.md) | The runtime. Owned by the thread that creates it (the main thread); calls from any other thread fail with <code>WRONG_THREAD</code> or assert. Not copyable or movable: the engine and the bindings keep a pointer to it. |

## Forward Declarations

### `jobs::job_system` {#symbol-jobs-job-system}

```cpp
class job_system;
```

### `ui_document` {#symbol-ui-document}

```cpp
class ui_document;
```

### `ui_runtime::state` {#symbol-ui-runtime-state}

```cpp
struct state;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-MAX_MANAGER_OPERATIONS"></a><code>MAX_MANAGER_OPERATIONS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4096</span></code> | The most manager operations one context queues in a frame; a further one fails with <code>QUEUE_FULL</code>. |
| <a id="variable-MAX_QUEUED_OCCURRENCES"></a><code>MAX_QUEUED_OCCURRENCES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1024</span></code> | The most event occurrences one context holds for step 2: while dispatch does not run (the editor is paused) the oldest are dropped past it, with one <code>WARN</code> per frame naming the count. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
