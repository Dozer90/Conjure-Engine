---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [ui_runtime.h](../ui-runtime.md)

# ui_runtime
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/ui_runtime.h` |
| Source File Path | `engine/src/ui/ui_runtime.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
class CONJURE_API ui_runtime
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> ui_runtime(
    <span class="k">const</span> <a href="runtime-desc.html">runtime_desc</a> &amp;desc);</code></td><td>A runtime with its <code>GAME</code> context. A game context that is not of kind <code>GAME</code>, or whose scale policy is not <code>MATCH_MIN</code>, asserts and is created as the default.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~ui_runtime();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../core/event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `active_screen` {#function-active-screen}

<div class="function-declaration" id="function-active-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles/instance-handle.html">instance_handle</a> active_screen(
    <a href="../handles.html#symbol-context-id">context_id</a> context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instance shown as its context&#x27;s base screen, or the <code>null</code> handle.</p>

#### `captures_pointer` {#function-captures-pointer}

<div class="function-declaration" id="function-captures-pointer-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> captures_pointer() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the pointer is over an interactive element of the <code>GAME</code> context (<code>UI.CapturesPointer</code>).</p>

#### `clear_subscriptions` {#function-clear-subscriptions}

<div class="function-declaration" id="function-clear-subscriptions-1"><pre><code><span class="k">void</span> clear_subscriptions();</code></pre></div>

<p>Drops every subscription of every context, appending no released deliveries and dropping the ones not yet taken (the Game assembly reloads, and managed has dropped every delegate and the slot table they name). Instances, stores and queued occurrences are untouched, so an occurrence queued before the reload reaches the subscriptions made after it at the next <code>take_events</code>, exactly once. Main thread.</p>

#### `counters` {#function-counters}

<div class="function-declaration" id="function-counters-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="runtime-counters.html">runtime_counters</a> &amp;counters() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The work counters.</p>

#### `create_instance` {#function-create-instance}

<div class="function-declaration" id="function-create-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../handles/instance-handle.html">instance_handle</a>&gt; create_instance(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <span class="k">const</span> <a href="../ui-document/ui-document.html">ui_document</a> &amp;document);</code></pre></div>

<p>Creates a hidden instance of an imported document in a context (<code>STARTUP</code> entries are created <code>LOADED</code> and hidden). Fails with <code>WRONG_THREAD</code>, <code>CONTEXT_NOT_FOUND</code>, <code>INVALID_ARGUMENT</code> (a document that holds no program), <code>LIMIT_REACHED</code> and the context&#x27;s errors.</p>

#### `destroy_all_instances` {#function-destroy-all-instances}

<div class="function-declaration" id="function-destroy-all-instances-1"><pre><code><span class="k">void</span> destroy_all_instances();</code></pre></div>

<p>Destroys every instance, subscription and queued occurrence of every context (Play stopping), appending no released deliveries: the managed side is torn down with it.</p>

#### `destroy_instance` {#function-destroy-instance}

<div class="function-declaration" id="function-destroy-instance-1"><pre><code><a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; destroy_instance(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Destroys an instance at once; queued manager operations and queued occurrences naming it are dropped, and so are its subscriptions: the next <code>take_events</code> appends one released delivery for each, so managed frees their slots. Fails with <code>WRONG_THREAD</code> and <code>INSTANCE_NOT_ALIVE</code>.</p>

#### `draw_data_of` {#function-draw-data-of}

<div class="function-declaration" id="function-draw-data-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../draw-data/draw-data.html">draw_data</a> *draw_data_of(
    <a href="../handles.html#symbol-context-id">context_id</a> context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The context&#x27;s paint of the last update, or <code>nullptr</code> for an unknown context.</p>

#### `find_context` {#function-find-context}

<div class="function-declaration" id="function-find-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../context/ui-context.html">ui_context</a> *find_context(
    <a href="../handles.html#symbol-context-id">context_id</a> context) <span class="k">noexcept</span>;</code></pre></div>

<p>The context of that id, or <code>nullptr</code>.</p>

#### `find_registered` {#function-find-registered}

<div class="function-declaration" id="function-find-registered-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles/instance-handle.html">instance_handle</a> find_registered(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instance registered under <code>name</code> in the context, or the <code>null</code> handle.</p>

#### `game_context` {#function-game-context}

<div class="function-declaration" id="function-game-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../context/ui-context.html">ui_context</a> &amp;game_context() <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>GAME</code> context.</p>

#### `get_value` {#function-get-value}

<div class="function-declaration" id="function-get-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../value/value-view.html">value_view</a>&gt; get_value(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash,
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span>;</code></pre></div>

<p>The value Game code reads (read-your-writes). Fails with <code>CONTRACT_MISMATCH</code> as <code>set_value</code>, then as <code>ui_context::read</code>.</p>

#### `glyph_pool` {#function-glyph-pool}

<div class="function-declaration" id="function-glyph-pool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../text/glyph-pool/glyph-pool.html">text::glyph_pool</a> &amp;glyph_pool() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>DYNAMIC</code> glyph pool every context draws its text from: after step 4 the renderer uploads its <code>dirty_pages()</code>, and a draw command&#x27;s <code><a href="../draw-data/glyph-page-ref.html">glyph_page_ref</a></code> names one of its pages.</p>

#### `invalidate_content` {#function-invalidate-content}

<div class="function-declaration" id="function-invalidate-content-1"><pre><code><span class="k">void</span> invalidate_content() <span class="k">noexcept</span>;</code></pre></div>

<p>Takes every measure again at the next step 4: an image changed size, so it may measure differently with no value written. Main thread.</p>

#### `invalidate_fonts` {#function-invalidate-fonts}

<div class="function-declaration" id="function-invalidate-fonts-1"><pre><code><span class="k">void</span> invalidate_fonts() <span class="k">noexcept</span>;</code></pre></div>

<p><code><a href="#function-invalidate-content-1">invalidate_content</a>()</code> for fonts: a family finished loading, reloaded or went, or the default font changed. The glyphs of every label are also rasterised ahead again. Main thread.</p>

#### `is_alive` {#function-is-alive}

<div class="function-declaration" id="function-is-alive-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_alive(
    <a href="../handles/instance-handle.html">instance_handle</a> instance) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the instance lives (every native call revalidates).</p>

#### `matches` {#function-matches}

<div class="function-declaration" id="function-matches-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">bool</span>&gt; matches(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash) <span class="k">const</span>;</code></pre></div>

<p>True when the live instance&#x27;s contract hash is <code>contractHash</code>. Fails with <code>INSTANCE_NOT_ALIVE</code>.</p>

#### `publish` {#function-publish}

<div class="function-declaration" id="function-publish-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> publish(
    <a href="../../core/types.html#symbol-u64">u64</a> frameIndex);</code></pre></div>

<p>Step 3: applies queued manager operations, then publishes every staged value; Changed occurrences are queued for members with a live subscription. Returns the number of changes.</p>

#### `register_instance` {#function-register-instance}

<div class="function-declaration" id="function-register-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_instance(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    std::string_view name,
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Registers an instance under a name in its context. Errors as <code>ui_context::register_instance</code>.</p>

#### `route_event` {#function-route-event}

<div class="function-declaration" id="function-route-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> route_event(
    <span class="k">const</span> <a href="../../platform/event.html#symbol-event">platform::event</a> &amp;event);</code></pre></div>

<p>Step 1: routes one pumped event to the <code>GAME</code> context, pointer positions in its surface pixels. A left press on a button of the shown screen arms it and returns <code>true</code>; the release over the same button is its click, which runs the button&#x27;s routes (emit queues the event for step 2) and returns <code>false</code>, as releases and level events always do. While the context&#x27;s surface is empty, every event but focus and cursor enter or leave is ignored, and an armed press is forgotten.</p>

#### `set_font_provider` {#function-set-font-provider}

<div class="function-declaration" id="function-set-font-provider-1"><pre><code><span class="k">void</span> set_font_provider(
    <span class="k">const</span> <a href="../providers/font-provider.html">font_provider</a> *provider) <span class="k">noexcept</span>;</code></pre></div>

<p>Installs the font provider layout and paint ask (<code>nullptr</code> removes it: every label draws as tofu); every measure is taken again. Main thread.</p>

#### `set_global_font_fallback` {#function-set-global-font-fallback}

<div class="function-declaration" id="function-set-global-font-fallback-1"><pre><code><span class="k">void</span> set_global_font_fallback(
    <span class="k">const</span> <a href="../../text/text-layout/font-family.html">text::font_family</a> &amp;family) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the family that ends every font&#x27;s fallback chain, for a character no family of the chain has; the tofu family for none. Shares the family&#x27;s payload, so it need not outlive the call; every measure is taken again. Main thread.</p>

#### `set_image_metrics_provider` {#function-set-image-metrics-provider}

<div class="function-declaration" id="function-set-image-metrics-provider-1"><pre><code><span class="k">void</span> set_image_metrics_provider(
    <span class="k">const</span> <a href="../providers/image-metrics-provider.html">image_metrics_provider</a> *provider) <span class="k">noexcept</span>;</code></pre></div>

<p>Installs the image metrics provider layout asks (<code>nullptr</code> removes it); every measure is taken again. Main thread.</p>

#### `set_surface` {#function-set-surface}

<div class="function-declaration" id="function-set-surface-1"><pre><code><span class="k">void</span> set_surface(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;surface) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets a context&#x27;s surface for this frame; the engine passes the <code>GAME</code> surface each frame, the window&#x27;s whole picture before a host maps one. Main thread.</p>

#### `set_value` {#function-set-value}

<div class="function-declaration" id="function-set-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_value(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash,
    <a href="../handles.html#symbol-member-index">member_index</a> member,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value,
    <a href="../../core/types.html#symbol-u32">u32</a> writerTag = <span class="mi">0</span>);</code></pre></div>

<p>Stages a backend value with origin <code>BACKEND</code>. <code>contractHash</code> is the C# facade&#x27;s: one <code><a href="../../core/types.html#symbol-u64">u64</a></code> compare with the instance&#x27;s, before the member index is read, fails with <code>CONTRACT_MISMATCH</code> and writes nothing, so a facade older than a reloaded document never writes the wrong slot. Every hash is checked; no value skips the check. Other errors as <code>ui_context::stage</code>.</p>

#### `show_screen` {#function-show-screen}

<div class="function-declaration" id="function-show-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; show_screen(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Queues ShowScreen: at the next step 3 the instance becomes its context&#x27;s base screen, instantly, and the screen shown before is hidden and kept; showing the base screen again changes nothing. Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code> and <code>QUEUE_FULL</code> (<code>MAX_MANAGER_OPERATIONS</code> queued in the context this frame).</p>

#### `subscribe` {#function-subscribe}

<div class="function-declaration" id="function-subscribe-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../handles/subscription-handle.html">subscription_handle</a>&gt; subscribe(
    <span class="k">const</span> <a href="subscription-desc.html">subscription_desc</a> &amp;desc);</code></pre></div>

<p>Subscribes a managed handler to an instance&#x27;s event. Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code> and <code>UNKNOWN_MEMBER</code> (no event of that index).</p>

#### `take_events` {#function-take-events}

<div class="function-declaration" id="function-take-events-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> take_events(
    std::vector&lt;<a href="event-delivery.html">event_delivery</a>&gt; &amp;records,
    std::vector&lt;std::byte&gt; &amp;payload);</code></pre></div>

<p>Step 2a: the released deliveries of subscriptions whose instance was destroyed since the last call, then every queued occurrence fanned out to the subscriptions live now, in delivery order, into <code>records</code> and <code>payload</code> (both cleared first, capacity kept); empties both queues. Returns the number of records.</p>

#### `unsubscribe` {#function-unsubscribe}

<div class="function-declaration" id="function-unsubscribe-1"><pre><code><a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unsubscribe(
    <a href="../handles/subscription-handle.html">subscription_handle</a> subscription);</code></pre></div>

<p>Ends a subscription (<code>UiSubscription.Dispose</code>); occurrences already taken are not recalled. A subscription that is already gone (ended, released with its instance, or cleared at a Game reload) succeeds and changes nothing, so Dispose never throws for it. Fails with <code>WRONG_THREAD</code> only.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../core/types.html#symbol-f32">f32</a> deltaSeconds);</code></pre></div>

<p>Step 4: 4.1 apply, 4.2 bind (only bindings whose sources changed), 4.7 layout and 4.8 paint of the contexts with work; a context with an empty surface keeps its layout, paints nothing and forgets an armed press.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
