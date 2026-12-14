---
kind: class
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [ui_event_router.h](../ui-event-router.md)

# ui_event_router
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/ui_event_router.h` |
| Source File Path | `engine/src/engine/ui_event_router.cpp` |
| C++ guides | [The frame, layers and time](../guides/frame-layers-and-time.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API ui_event_router
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ui_event_router();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~ui_event_router();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `route_event` {#function-route-event}

<div class="function-declaration" id="function-route-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <span class="k">bool</span> route_event(
    <span class="k">const</span> <a href="../../platform/event.html#symbol-event">platform::event</a> &amp;event) = <span class="mi">0</span>;</code></pre></div>

<p>Every pumped event the layer stack did not consume, in arrival order, before <code>input::apply</code>. Return <code>true</code> to consume it; the answer counts only where <code>ui_may_consume(event)</code> is <code>true</code>.</p>

#### `settle_capture_flags` {#function-settle-capture-flags}

<div class="function-declaration" id="function-settle-capture-flags-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../ui-event-router.html#symbol-ui-capture-flags">ui_capture_flags</a> settle_capture_flags() = <span class="mi">0</span>;</code></pre></div>

<p>Once per frame after the last pumped event, also on a frame that pumped none: the capture flags of this frame, which <code>application::ui_capture()</code> then reports. Events the router queued for injection (protocol, replay) are routed here, before it settles, so they follow the pumped events. A router that removes or replaces itself here leaves this frame&#x27;s flags <code>NONE</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
