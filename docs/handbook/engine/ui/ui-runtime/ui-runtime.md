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
    <span class="k">const</span> <a href="runtime-desc.html">runtime_desc</a> &amp;desc);</code></td><td>A runtime with its <code>GAME</code> context. A game context that is not of kind <code>GAME</code>, or that <code>create_context</code> would refuse, asserts and is created as the default.</td></tr>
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

#### `captures_navigation` {#function-captures-navigation}

<div class="function-declaration" id="function-captures-navigation-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> captures_navigation() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the game has a menu which takes navigation. Stick levels still reach gameplay.</p>

#### `captures_pointer` {#function-captures-pointer}

<div class="function-declaration" id="function-captures-pointer-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> captures_pointer() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the pointer is over an interactive element of a context <code>route_event</code> asks (<code>UI.CapturesPointer</code>).</p>

#### `clear_subscriptions` {#function-clear-subscriptions}

<div class="function-declaration" id="function-clear-subscriptions-1"><pre><code><span class="k">void</span> clear_subscriptions();</code></pre></div>

<p>Drops every subscription of every context, appending no released deliveries and dropping the ones not yet taken (the Game assembly reloads, and managed has dropped every delegate and the slot table they name). Instances, stores and queued occurrences are untouched, so an occurrence queued before the reload reaches the subscriptions made after it at the next <code>take_events</code>, exactly once. Main thread.</p>

#### `contexts` {#function-contexts}

<div class="function-declaration" id="function-contexts-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../handles.html#symbol-context-id">context_id</a>&gt; contexts() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ids of the live contexts, the <code>GAME</code> context&#x27;s first, in the order they are drawn. Valid until a context is created or destroyed.</p>

#### `counters` {#function-counters}

<div class="function-declaration" id="function-counters-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="runtime-counters.html">runtime_counters</a> &amp;counters() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The work counters.</p>

#### `create_context` {#function-create-context}

<div class="function-declaration" id="function-create-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../handles.html#symbol-context-id">context_id</a>&gt; create_context(
    <span class="k">const</span> <a href="../context/context-desc.html">context_desc</a> &amp;desc);</code></pre></div>

<p>Adds a context: one of kind <code>GAME</code> for a player of a split screen, whose surface is that player&#x27;s part of the game picture, or a <code>PREVIEW</code> with a target of its own. Contexts are drawn, and asked for the pointer from the last one on, in the order of their ids. Fails with <code>WRONG_THREAD</code>, <code>NOT_YET_SUPPORTED</code> (a <code>PANEL</code>), <code>INVALID_ARGUMENT</code> (a player that is neither below <code>MAX_PLAYERS</code> nor <code>PLAYER_ANY</code>, a reference size that is not finite and above 0) and <code>LIMIT_REACHED</code> (<code>MAX_CONTEXTS</code>).</p>

#### `create_instance` {#function-create-instance}

<div class="function-declaration" id="function-create-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../handles/instance-handle.html">instance_handle</a>&gt; create_instance(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <span class="k">const</span> <a href="../ui-document/ui-document.html">ui_document</a> &amp;document);</code></pre></div>

<p>Creates a hidden instance of an imported document in a context (<code>STARTUP</code> entries are created <code>LOADED</code> and hidden). Fails with <code>WRONG_THREAD</code>, <code>CONTEXT_NOT_FOUND</code>, <code>INVALID_ARGUMENT</code> (a document that holds no program), <code>LIMIT_REACHED</code> and the context&#x27;s errors.</p>

#### `destroy_all_instances` {#function-destroy-all-instances}

<div class="function-declaration" id="function-destroy-all-instances-1"><pre><code><span class="k">void</span> destroy_all_instances();</code></pre></div>

<p>Destroys the instances of the <code>GAME</code> context, and every other context but the previews, with their subscriptions and queued occurrences (Play stopping). No released deliveries are appended: the managed side is torn down with it. The editor&#x27;s previews stay as they are.</p>

#### `destroy_context` {#function-destroy-context}

<div class="function-declaration" id="function-destroy-context-1"><pre><code><a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; destroy_context(
    <a href="../handles.html#symbol-context-id">context_id</a> context);</code></pre></div>

<p>Destroys a context and its instances, each as <code>destroy_instance</code> does. Its id may be given out again; handles from before stay dead. Fails with <code>WRONG_THREAD</code>, <code>CONTEXT_NOT_FOUND</code> and <code>INVALID_ARGUMENT</code> (the <code>GAME</code> context, which lives as long as the runtime).</p>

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

#### `find_element` {#function-find-element}

<div class="function-declaration" id="function-find-element-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="element-lookup.html">element_lookup</a> find_element(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    std::string_view path) <span class="k">const</span>;</code></pre></div>

<p>The exposed element at <code>path</code>: its name, or names with &#x27;/&#x27; between them where the earlier ones are scopes of their own, which no element of this version is. The statuses are <code>find_param</code>&#x27;s.</p>

#### `find_elements` {#function-find-elements}

<div class="function-declaration" id="function-find-elements-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> find_elements(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    std::string_view path,
    std::span&lt;<a href="../handles/element-handle.html">element_handle</a>&gt; elements) <span class="k">const</span>;</code></pre></div>

<p>Every exposed element at <code>path</code>, those of a repeat&#x27;s rows each, into <code>elements</code> as far as it reaches. Returns how many there are.</p>

#### `find_instances` {#function-find-instances}

<div class="function-declaration" id="function-find-instances-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> find_instances(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash,
    std::span&lt;<a href="../handles/instance-handle.html">instance_handle</a>&gt; instances) <span class="k">const</span>;</code></pre></div>

<p>The instances of a context whose contract matches (matches), shown or not, into <code>instances</code> as far as it reaches. Returns how many there are.</p>

#### `find_param` {#function-find-param}

<div class="function-declaration" id="function-find-param-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="param-lookup.html">param_lookup</a> find_param(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    std::string_view name) <span class="k">const</span>;</code></pre></div>

<p>The exposed property of that name; <code>KIND_MISMATCH</code> for an exposed event or element, <code>NOT_EXPOSED</code> for a node the contract does not list. Main thread, as the finders below.</p>

#### `find_registered` {#function-find-registered}

<div class="function-declaration" id="function-find-registered-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles/instance-handle.html">instance_handle</a> find_registered(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instance registered under <code>name</code> in the context, or the <code>null</code> handle.</p>

#### `game_context` {#function-game-context}

<div class="function-declaration" id="function-game-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../context/ui-context.html">ui_context</a> &amp;game_context() <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>GAME</code> context.</p>

#### `get_element` {#function-get-element}

<div class="function-declaration" id="function-get-element-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../value/value-view.html">value_view</a>&gt; get_element(
    <a href="../handles/element-handle.html">element_handle</a> element,
    <a href="../ui-runtime.html#symbol-element-property">element_property</a> property) <span class="k">const</span>;</code></pre></div>

<p>The value of an exposed element&#x27;s property: the one written this frame, if any, else the one it shows. A <code>STRING</code> views bytes that live until the property&#x27;s next write or the next frame step. Fails as <code>set_element</code> does for the handle and the property.</p>

#### `get_value` {#function-get-value}

<div class="function-declaration" id="function-get-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../value/value-view.html">value_view</a>&gt; get_value(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash,
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span>;</code></pre></div>

<p>The value Game code reads (read-your-writes); for a member of an exposed element that a binding writes, what the binding last gave it. Fails with <code>CONTRACT_MISMATCH</code> as <code>set_value</code>, then as <code>ui_context::read</code>.</p>

#### `glyph_pool` {#function-glyph-pool}

<div class="function-declaration" id="function-glyph-pool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../text/glyph-pool/glyph-pool.html">text::glyph_pool</a> &amp;glyph_pool() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>DYNAMIC</code> glyph pool every context draws its text from: after step 4 the renderer uploads its <code>dirty_pages()</code>, and a draw command&#x27;s <code><a href="../draw-data/glyph-page-ref.html">glyph_page_ref</a></code> names one of its pages.</p>

#### `hide` {#function-hide}

<div class="function-declaration" id="function-hide-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; hide(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Hides an instance at publication. A hidden modal takes its descendants with it. Values are kept.</p>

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

<p>True when <code>contractHash</code> is the live instance&#x27;s contract or one that it extends (18.9): a facade of a base works on every widget derived from it, its member indices with it. Fails with <code>INSTANCE_NOT_ALIVE</code>.</p>

#### `paint_surface` {#function-paint-surface}

<div class="function-declaration" id="function-paint-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="surface-paint.html">surface_paint</a>&gt; paint_surface(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <a href="../../core/math/rect/rect.html">math::rect</a> surface) <span class="k">const</span>;</code></pre></div>

<p>After update, lay out the presented screens for another display in its own pixels. Keeps the current values and control states without advancing the UI or changing input or the live layout. Call on the owner thread. An empty surface, unknown context, or empty stack returns no picture.</p>

#### `pop_modal` {#function-pop-modal}

<div class="function-declaration" id="function-pop-modal-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">bool</span>&gt; pop_modal(
    <a href="../handles/instance-handle.html">instance_handle</a> expected = {});</code></pre></div>

<p>Queues closing the top modal in the game&#x27;s context, or the named modal in its own context if it still tops the projected stack. Returns <code>false</code> when there is no matching modal.</p>

#### `publish` {#function-publish}

<div class="function-declaration" id="function-publish-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> publish(
    <a href="../../core/types.html#symbol-u64">u64</a> frameIndex);</code></pre></div>

<p>Step 3: applies queued manager operations, then publishes every staged value; Changed occurrences are queued for members with a live subscription. Returns the number of changes.</p>

#### `push_modal` {#function-push-modal}

<div class="function-declaration" id="function-push-modal-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; push_modal(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Queues a modal over this context&#x27;s screen. Duplicates and a seventeenth modal are refused.</p>

#### `refit_surface` {#function-refit-surface}

<div class="function-declaration" id="function-refit-surface-1"><pre><code><span class="k">void</span> refit_surface(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;surface);</code></pre></div>

<p>Fit the screens already presented to a host&#x27;s new surface between update and extraction. Reuses the controls and glyph pages of this frame without advancing input, bindings or the glyph pool. Only between two non-empty surfaces of different sizes. Owner thread.</p>

#### `register_instance` {#function-register-instance}

<div class="function-declaration" id="function-register-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_instance(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    std::string_view name,
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Registers an instance under a name in its context. Errors as <code>ui_context::register_instance</code>.</p>

#### `route_event` {#function-route-event}

<div class="function-declaration" id="function-route-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> route_event(
    <span class="k">const</span> <a href="../../platform/event.html#symbol-event">platform::event</a> &amp;event);</code></pre></div>

<p>Step 1: routes one pumped event to the game&#x27;s contexts the mouse belongs to, those of player 0 and of any player; positions are pixels of the game picture, which their surfaces are parts of. A left press on a button of a shown screen arms it and returns <code>true</code>; where contexts lie over one another, the one drawn last is asked first and a press it takes goes no further. The release over the same button is its click, which runs the button&#x27;s routes (emit queues the event for step 2, with the context and acting player). Releases and level events always reach the game. Keyboard and mouse act as player 0. A pad navigates its player&#x27;s menu or a shared one, with its own focus and repeat. An empty surface takes no press and forgets an armed one. When shown it knows the last pointer.</p>

#### `route_tick` {#function-route-tick}

<div class="function-declaration" id="function-route-tick-1"><pre><code><span class="k">void</span> route_tick(
    <a href="../../core/types.html#symbol-f32">f32</a> seconds);</code></pre></div>

<p>Advances held directions after the pump, on the unscaled UI clock.</p>

#### `set_content_scale` {#function-set-content-scale}

<div class="function-declaration" id="function-set-content-scale-1"><pre><code><span class="k">void</span> set_content_scale(
    <a href="../../core/types.html#symbol-f32">f32</a> contentScale) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the OS scale of the window the contexts show in, by which one that scales <code>PHYSICAL</code> multiplies; the engine passes it each frame. Main thread.</p>

#### `set_cursor_mode` {#function-set-cursor-mode}

<div class="function-declaration" id="function-set-cursor-mode-1"><pre><code><span class="k">void</span> set_cursor_mode(
    <a href="../../platform/window.html#symbol-cursor-mode">platform::cursor_mode</a> mode) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the window cursor mode before routing its events. A change resets the movement baseline. A disabled cursor reports virtual positions which cannot target controls.</p>

#### `set_element` {#function-set-element}

<div class="function-declaration" id="function-set-element-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_element(
    <a href="../handles/element-handle.html">element_handle</a> element,
    <a href="../ui-runtime.html#symbol-element-property">element_property</a> property,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value,
    <a href="../../core/types.html#symbol-u32">u32</a> writerTag = <span class="mi">0</span>);</code></pre></div>

<p>Writes a property of an exposed element. One the contract lists is that member: it is staged as <code>set_value</code> stages it. Another waits in the instance&#x27;s queue for the next step 4.1; the last write of a frame stands. Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code>, <code>ELEMENT_NOT_ALIVE</code>, <code>NOT_EXPOSED</code>, <code>UNKNOWN_MEMBER</code> (a property its type lacks), <code>KIND_MISMATCH</code>, <code>INVALID_ARGUMENT</code> (a <code>STRING</code> over <code>MAX_STRING_BYTES</code>), <code>BINDING_OWNED</code> and <code>QUEUE_FULL</code> (<code>MAX_ELEMENT_WRITES</code>).</p>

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

#### `set_safe_area` {#function-set-safe-area}

<div class="function-declaration" id="function-set-safe-area-1"><pre><code><span class="k">void</span> set_safe_area(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <span class="k">const</span> <a href="../context/insets.html">insets</a> &amp;safeArea) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets what a context&#x27;s <code>safe_area</code> containers keep clear at each edge of its surface, in pixels. Main thread.</p>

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

<p>Stages a backend value with origin <code>BACKEND</code>. <code>contractHash</code> is the C# facade&#x27;s, whose index <code>member</code> is: one that does not match (matches) fails with <code>CONTRACT_MISMATCH</code> and writes nothing, so a facade older than a reloaded document never writes the wrong slot. Every hash is checked; no value skips the check. A member of an exposed element that a binding writes fails with <code>BINDING_OWNED</code>. Other errors as <code>ui_context::stage</code>.</p>

#### `show_screen` {#function-show-screen}

<div class="function-declaration" id="function-show-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; show_screen(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Queues ShowScreen: at the next step 3 the instance becomes its context&#x27;s base screen, instantly, and the screen shown before is hidden and kept; showing the base screen again changes nothing. Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code> and <code>QUEUE_FULL</code> (<code>MAX_MANAGER_OPERATIONS</code> queued in the context this frame).</p>

#### `show_start_screen` {#function-show-start-screen}

<div class="function-declaration" id="function-show-start-screen-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; show_start_screen(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Presents the registry&#x27;s initial <code>SCREEN</code> immediately, before the first OnCreate. The context must be empty of screens, modals, and queued operations. Use <code>show_screen</code> for subsequent changes.</p>

#### `subscribe` {#function-subscribe}

<div class="function-declaration" id="function-subscribe-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../handles/subscription-handle.html">subscription_handle</a>&gt; subscribe(
    <span class="k">const</span> <a href="subscription-desc.html">subscription_desc</a> &amp;desc);</code></pre></div>

<p>Subscribes a managed handler to an instance&#x27;s event, an event of the contract or the Changed event of a property. Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code> and <code>UNKNOWN_MEMBER</code> (no event of that index; an exposed element&#x27;s member has none).</p>

#### `take_events` {#function-take-events}

<div class="function-declaration" id="function-take-events-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> take_events(
    std::vector&lt;<a href="event-delivery.html">event_delivery</a>&gt; &amp;records,
    std::vector&lt;std::byte&gt; &amp;payload);</code></pre></div>

<p>Step 2a: the released deliveries of subscriptions whose instance was destroyed since the last call, then every queued occurrence fanned out to the subscriptions live now, in delivery order, into <code>records</code> and <code>payload</code> (both cleared first, capacity kept); empties both queues. Returns the number of records.</p>

#### `top_modal` {#function-top-modal}

<div class="function-declaration" id="function-top-modal-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles/instance-handle.html">instance_handle</a> top_modal(
    <a href="../handles.html#symbol-context-id">context_id</a> context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The highest published modal, or the <code>null</code> handle.</p>

#### `unsubscribe` {#function-unsubscribe}

<div class="function-declaration" id="function-unsubscribe-1"><pre><code><a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unsubscribe(
    <a href="../handles/subscription-handle.html">subscription_handle</a> subscription);</code></pre></div>

<p>Ends a subscription (<code>UiSubscription.Dispose</code>); occurrences already taken are not recalled. A subscription that is already gone (ended, released with its instance, or cleared at a Game reload) succeeds and changes nothing, so Dispose never throws for it. Fails with <code>WRONG_THREAD</code> only.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../core/types.html#symbol-f32">f32</a> deltaSeconds);</code></pre></div>

<p>Step 4: 4.1 apply (what Game code wrote of exposed elements), 4.2 bind (only bindings whose sources changed), 4.7 layout and 4.8 paint of the contexts with work; a context with an empty surface keeps its layout, paints nothing and forgets an armed press.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
