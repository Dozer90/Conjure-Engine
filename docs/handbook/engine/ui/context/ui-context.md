---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [context.h](../context.md)

# ui_context
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/context.h` |
| Source File Path | `engine/src/ui/context.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API ui_context
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ui_context(
    <a href="../handles.html#symbol-context-id">context_id</a> id,
    <span class="k">const</span> <a href="context-desc.html">context_desc</a> &amp;desc);</code></td><td>A context named <code>id</code>, owned by the calling thread. <code>id</code> <code>NONE</code> asserts. Its handles carry <code>id</code>, so another context&#x27;s handle is never alive here.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~ui_context();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mDesc</code></td><td><code class="signature"><a href="context-desc.html">context_desc</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dirty<wbr>Instances</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../handles/instance-handle.html">instance_<wbr>handle</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Has<wbr>Layout<wbr>Surface</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../handles.html#symbol-context-id">context_id</a></code></td><td><code class="signature">context_id::NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInstances</code></td><td><code class="signature"><a href="../../core/containers/slot-map/slot-map.html">core::<wbr>slot_<wbr>map</a>&lt;<wbr><a href="../instance/ui-instance.html">ui_<wbr>instance</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Layout<wbr>Surface</code></td><td><code class="signature"><a href="../../core/math/rect/rect.html">math::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOwnerThread</code></td><td><code class="signature">std::thread::id</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPublishing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Registrations</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-context-registration.html">registration</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `create_instance` {#function-create-instance}

<div class="function-declaration" id="function-create-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../handles/instance-handle.html">instance_handle</a>&gt; create_instance(
    <span class="k">const</span> <a href="../instance/instance-desc.html">instance_desc</a> &amp;desc);</code></pre></div>

<p>Creates an instance with every member at its default and returns its handle. Fails with <code>WRONG_THREAD</code>, <code>LIMIT_REACHED</code> (<code>MAX_INSTANCES_PER_CONTEXT</code> live instances) and <code>INVALID_STATE</code> (inside publish).</p>

#### `desc` {#function-desc}

<div class="function-declaration" id="function-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="context-desc.html">context_desc</a> &amp;desc() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The settings the context was created with; the surface, the safe area and the content scale are the ones last set.</p>

#### `destroy_all_instances` {#function-destroy-all-instances}

<div class="function-declaration" id="function-destroy-all-instances-1"><pre><code><span class="k">void</span> destroy_all_instances();</code></pre></div>

<p>Destroys every instance and registration (Play stopping, shutdown). Owner thread only, outside publish.</p>

#### `destroy_instance` {#function-destroy-instance}

<div class="function-declaration" id="function-destroy-instance-1"><pre><code><a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; destroy_instance(
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Destroys an instance at once (the handle is invalid from the call) and removes every registration naming it. Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code> and <code>INVALID_STATE</code> (inside publish).</p>

#### `dirty_instances` {#function-dirty-instances}

<div class="function-declaration" id="function-dirty-instances-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../handles/instance-handle.html">instance_handle</a>&gt; dirty_instances() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instances holding staged values, in the order of their first staged write this frame.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../instance/ui-instance.html">ui_instance</a> *find(
    <a href="../handles/instance-handle.html">instance_handle</a> instance) <span class="k">noexcept</span>;</code></pre></div>

<p>The instance, or <code>nullptr</code> for a stale or <code>null</code> handle. The pointer lives until the next create or destroy.</p>

<div class="function-declaration" id="function-find-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../instance/ui-instance.html">ui_instance</a> *find(
    <a href="../handles/instance-handle.html">instance_handle</a> instance) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instance, read-only, or <code>nullptr</code>.</p>

#### `find_registered` {#function-find-registered}

<div class="function-declaration" id="function-find-registered-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles/instance-handle.html">instance_handle</a> find_registered(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instance registered under <code>name</code>, or the <code>null</code> handle (an empty registration). The handle may be stale only if the caller kept it past a destroy; the context drops registrations of destroyed instances.</p>

#### `has_layout_surface` {#function-has-layout-surface}

<div class="function-declaration" id="function-has-layout-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_layout_surface() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The surface layout uses: the last non-empty one set. False before the first.</p>

#### `id` {#function-id}

<div class="function-declaration" id="function-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles.html#symbol-context-id">context_id</a> id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The context&#x27;s id.</p>

#### `instance_count` {#function-instance-count}

<div class="function-declaration" id="function-instance-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> instance_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The number of live instances.</p>

#### `is_alive` {#function-is-alive}

<div class="function-declaration" id="function-is-alive-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_alive(
    <a href="../handles/instance-handle.html">instance_handle</a> instance) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the handle&#x27;s instance lives in this context.</p>

#### `is_owner_thread` {#function-is-owner-thread}

<div class="function-declaration" id="function-is-owner-thread-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_owner_thread() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True on the thread that created the context.</p>

#### `layout_surface` {#function-layout-surface}

<div class="function-declaration" id="function-layout-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;layout_surface() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The last non-empty surface; empty before the first.</p>

#### `publish` {#function-publish}

<div class="function-declaration" id="function-publish-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> publish(
    <a href="../../core/types.html#symbol-u64">u64</a> frameIndex,
    <a href="../store/change-sink.html">change_sink</a> &amp;changes);</code></pre></div>

<p>Step 3: publishes the instances on the dirty-instance list, in the order of their first staged write, and empties it; an idle frame visits no instance. Returns the number of changes. While it runs, the sink&#x27;s calls to stage, <code>create_instance</code>, <code>destroy_instance</code>, <code>destroy_all_instances</code>, <code>register_instance</code> and publish assert and are refused (<code>INVALID_STATE</code>; publish returns 0).</p>

#### `read` {#function-read}

<div class="function-declaration" id="function-read-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../value/value-view.html">value_view</a>&gt; read(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span>;</code></pre></div>

<p>The value Game code reads (read-your-writes). Fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code> and <code>UNKNOWN_MEMBER</code>; like <code><a href="#function-stage-1">stage</a>()</code>, it checks no contract hash. A <code>STRING</code> views the store&#x27;s bytes until the member&#x27;s next write or publication.</p>

#### `register_instance` {#function-register-instance}

<div class="function-declaration" id="function-register-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_instance(
    std::string_view name,
    <a href="../handles/instance-handle.html">instance_handle</a> instance);</code></pre></div>

<p>Registers an instance under a name. Fails with <code>WRONG_THREAD</code>, <code>INVALID_ARGUMENT</code> (an empty name), <code>INSTANCE_NOT_ALIVE</code>, <code>ALREADY_REGISTERED</code> (the name is taken; the existing registration stays) and <code>INVALID_STATE</code> (inside publish). One instance may have several names.</p>

#### `reset` {#function-reset}

<div class="function-declaration" id="function-reset-1"><pre><code><span class="k">void</span> reset(
    <span class="k">const</span> <a href="context-desc.html">context_desc</a> &amp;desc);</code></pre></div>

<p>Starts over as a new context of the same id: every instance and registration is destroyed and no surface is known but the one <code>desc</code> names. A handle from before stays dead. Owner thread only, outside publish.</p>

#### `scale` {#function-scale}

<div class="function-declaration" id="function-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f32">f32</a> scale() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Surface pixels per reference unit under the context&#x27;s policy on the layout surface; 0 before the first non-empty surface.</p>

#### `scale_in` {#function-scale-in}

<div class="function-declaration" id="function-scale-in-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f32">f32</a> scale_in(
    <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;frame) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code><a href="#function-scale-1">scale</a>()</code> for a document that is laid out in <code>frame</code>, a part of the layout surface (its root&#x27;s aspect frame): <code>MATCH_MIN</code> and <code>MATCH_HEIGHT</code> measure the frame instead of the surface.</p>

#### `set_content_scale` {#function-set-content-scale}

<div class="function-declaration" id="function-set-content-scale-1"><pre><code><span class="k">void</span> set_content_scale(
    <a href="../../core/types.html#symbol-f32">f32</a> contentScale) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the OS scale of the window the context shows in, which <code>PHYSICAL</code> multiplies by. One that is not a finite number above 0 changes nothing.</p>

#### `set_safe_area` {#function-set-safe-area}

<div class="function-declaration" id="function-set-safe-area-1"><pre><code><span class="k">void</span> set_safe_area(
    <span class="k">const</span> <a href="insets.html">insets</a> &amp;safeArea) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets what a <code>safe_area</code> container keeps clear at each edge of the surface, in surface pixels: a television&#x27;s overscan, or a preview of it. A negative or unordered inset counts as 0.</p>

#### `set_scaling` {#function-set-scaling}

<div class="function-declaration" id="function-set-scaling-1"><pre><code><span class="k">void</span> set_scaling(
    <a href="../context.html#symbol-scale-policy">scale_policy</a> policy,
    <a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a> referenceSize) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets how a unit&#x27;s size follows from the surface. A reference size with a side that is not a finite number above 0 changes nothing.</p>

#### `set_surface` {#function-set-surface}

<div class="function-declaration" id="function-set-surface-1"><pre><code><span class="k">void</span> set_surface(
    <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;surface) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the surface for this frame. An empty surface keeps the last non-empty one for layout and hit testing.</p>

#### `stage` {#function-stage}

<div class="function-declaration" id="function-stage-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; stage(
    <a href="../handles/instance-handle.html">instance_handle</a> instance,
    <a href="../handles.html#symbol-member-index">member_index</a> member,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value,
    <a href="../value.html#symbol-change-origin">change_origin</a> origin,
    <span class="k">const</span> <a href="../value/change-cause.html">change_cause</a> &amp;cause,
    <a href="../../core/types.html#symbol-u32">u32</a> writerTag = <span class="mi">0</span>);</code></pre></div>

<p>Stages a value, as <code>presentation_store::stage</code>, after checking the thread and the handle: fails with <code>WRONG_THREAD</code>, <code>INSTANCE_NOT_ALIVE</code>, <code>INVALID_STATE</code> (inside publish) and the store&#x27;s errors. An instance&#x27;s first staged write in a frame puts it on the dirty-instance list. The context checks no contract hash: <code><a href="../ui-runtime/ui-runtime.html">ui_runtime</a></code> checks the C# facade&#x27;s hash before it stages (8.8), and editor and protocol writes name members by the instance&#x27;s own contract.</p>

#### `surface` {#function-surface}

<div class="function-declaration" id="function-surface-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../core/math/rect/rect.html">math::rect</a> &amp;surface() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The surface last set; may be empty.</p>

#### `surface_is_empty` {#function-surface-is-empty}

<div class="function-declaration" id="function-surface-is-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> surface_is_empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the surface last set has no area: layout, paint and pointer input skip the context.</p>

### Private

#### `apply_desc` {#function-apply-desc}

<div class="function-declaration" id="function-apply-desc-1"><pre><code><span class="k">void</span> apply_desc(
    <span class="k">const</span> <a href="context-desc.html">context_desc</a> &amp;desc) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
