---
kind: class
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [script_runtime.h](../script-runtime.md)

# ui_event_source
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/script_runtime.h` |
| Source File Path | `engine/src/scripting/script_runtime.cpp` |
| C++ guides | [Scripting](../guides/index.md), [Scripts, components and the runtime](../guides/scripts-and-components.md) |

## Syntax

```cpp
class CONJURE_API ui_event_source
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ui_event_source();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~ui_event_source();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `take_ui_events` {#function-take-ui-events}

<div class="function-declaration" id="function-take-ui-events-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="ui-event-batch.html">ui_event_batch</a> take_ui_events() = <span class="mi">0</span>;</code></pre></div>

<p>The deliveries of the occurrences queued since the last call, fanned out to the subscriptions live now: each record&#x27;s status is <code>PENDING</code>, or <code>RELEASED</code> for a subscription whose instance is gone, and its payload range lies inside <code>payload</code>. The source keeps both spans valid and unchanged until <code>ui_events_dispatched</code> returns. An empty batch makes no managed call and no <code>ui_events_dispatched</code> call.</p>

#### `ui_events_dispatched` {#function-ui-events-dispatched}

<div class="function-declaration" id="function-ui-events-dispatched-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> ui_events_dispatched(
    std::span&lt;<span class="k">const</span> <a href="../native-api/conjure-ui-event-record.html">conjure_ui_event_record</a>&gt; records,
    <a href="../../core/types.html#symbol-i32">i32</a> result) = <span class="mi">0</span>;</code></pre></div>

<p>Called once after every <code>take_ui_events</code> that returned records, with those records: <code>result</code> is what <code>dispatch_ui_events</code> returned (the handlers that returned), and each status is what managed wrote. When no managed call was made (the runtime is not ready), <code>result</code> is negative and every status is as the source wrote it; when the managed call failed, <code>result</code> is negative and a record managed did not reach keeps the status the source wrote.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
