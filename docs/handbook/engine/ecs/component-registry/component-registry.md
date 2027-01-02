---
kind: class
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [component_registry.h](../component-registry.md)

# component_registry
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/component_registry.h` |
| Source File Path | `engine/src/ecs/component_registry.cpp` |
| C++ guides | [Entities and components](../guides/entities-and-components.md), [Entities, components and systems](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API component_registry
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">component_registry();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~component_registry();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mByName</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>core::<wbr>string_<wbr>id,<wbr> <a href="../component/component-id.html">component_<wbr>id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature">std::atomic&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dynamic<wbr>Enums</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../../core/reflect/field-info/reflect-enum-info.html">core::<wbr>reflect::<wbr>enum_<wbr>info</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dynamic<wbr>Types</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../../core/reflect/type-info/reflect-type-info.html">core::<wbr>reflect::<wbr>type_<wbr>info</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLabels</code></td><td><code class="signature"><a href="../entity-labels/entity-labels.html">entity_labels</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMutex</code></td><td><code class="signature"><span class="k">mutable</span> std::mutex</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOnRedefined</code></td><td><code class="signature"><a href="../../core/event/event.html">core::<wbr>event</a>&lt;<wbr><span class="k">const</span> <a href="../component/component-info.html">component_<wbr>info</a> &amp;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>On<wbr>Registered</code></td><td><code class="signature"><a href="../../core/event/event.html">core::<wbr>event</a>&lt;<wbr><span class="k">const</span> <a href="../component/component-info.html">component_<wbr>info</a> &amp;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReadScopes</code></td><td><code class="signature"><span class="k">mutable</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Redefinition<wbr>Ended</code></td><td><code class="signature"><span class="k">mutable</span> std::<wbr>condition_<wbr>variable</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Redefinition<wbr>Holder</code></td><td><code class="signature"><span class="k">mutable</span> std::thread::id</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSerial</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypes</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../component/component-info.html">component_<wbr>info</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUnavailable</code></td><td><code class="signature"><a href="../component/component-mask.html">component_mask</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unavailable<wbr>Count</code></td><td><code class="signature">std::atomic&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWorlds</code></td><td><code class="signature"><span class="k">mutable</span> std::<wbr>vector&lt;<wbr><a href="../world/world.html">world</a> *&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `active_mask` {#function-active-mask}

<div class="function-declaration" id="function-active-mask-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../component/component-mask.html">component_mask</a> active_mask(
    <span class="k">const</span> <a href="../component/component-mask.html">component_mask</a> &amp;mask) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The types of <code>mask</code> that are on: <code>mask</code> without every type whose off tag is in it. Lock-free.</p>

#### `count` {#function-count}

<div class="function-declaration" id="function-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of registered types, <code><a href="../serialization/unresolved-components.html">unresolved_components</a></code> included. Lock-free.</p>

#### `detach_ops` {#function-detach-ops}

<div class="function-declaration" id="function-detach-ops-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; detach_ops(
    <a href="../component/component-id.html">component_id</a> id);</code></pre></div>

<p>Takes the code of a module out of a type before the module&#x27;s binary closes: the lifecycle ops and the serializer hooks are cleared, so nothing calls into the unloaded library, and the type becomes unavailable until <code>rebind_ops</code> gives it code again. A world refuses to place an entity in an archetype that holds an unavailable type (<code>UNKNOWN_COMPONENT</code>), so no new instance is made, and <code>read_archive_json</code> keeps the type&#x27;s data as an unresolved component. The id, name, layout and reflection description stay. It writes the <code><a href="../component/component-info.html">component_info</a></code> in place, so it runs only at a quiescent point (<code>REGISTRY_BUSY</code>, and nothing changes, otherwise). <code>UNKNOWN_COMPONENT</code> for an id that is not registered, is <code><a href="../serialization/unresolved-components.html">unresolved_components</a></code> or is <code>DYNAMIC</code>; <code>COMPONENT_IN_USE</code> while a live world holds an instance of a type that is not <code>TRIVIAL</code> (strip them first: their destructor is the module&#x27;s). A type that is unavailable already is a success.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../component/component-id.html">component_id</a> find(
    <a href="../../core/string-id/string-id.html">core::string_id</a> name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The id registered under <code>name</code>, or <code>INVALID</code>.</p>

#### `first_unavailable` {#function-first-unavailable}

<div class="function-declaration" id="function-first-unavailable-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../component/component-id.html">component_id</a> first_unavailable(
    <span class="k">const</span> <a href="../component/component-mask.html">component_mask</a> &amp;mask) <span class="k">const</span>;</code></pre></div>

<p>The lowest id of <code>mask</code> whose type is unavailable (<code>detach_ops</code>), <code>INVALID</code> when there is none. Lock-free while no type is unavailable.</p>

#### `has_instances` {#function-has-instances}

<div class="function-declaration" id="function-has-instances-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_instances(
    <a href="../component/component-id.html">component_id</a> id) <span class="k">const</span>;</code></pre></div>

<p>True when any live world created on this registry holds an instance of <code>id</code>.</p>

#### `hold_for_redefinition` {#function-hold-for-redefinition}

<div class="function-declaration" id="function-hold-for-redefinition-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="registry-redefinition-scope.html">registry_redefinition_scope</a>&gt; hold_for_redefinition() <span class="k">const</span>;</code></pre></div>

<p>Holds the registry quiescent for the calling thread until the returned scope is released: new <code><a href="registry-read-scope.html">registry_read_scope</a></code> readers on other threads wait, so a multi-step hot reload (empty the type, <code>redefine_dynamic</code>, add the instances back) cannot be refused after it has emptied the type. <code>REGISTRY_BUSY</code>, and nothing is held, when the registry is not quiescent (<code><a href="#function-is-quiescent-1">is_quiescent</a>()</code>) or a redefinition is already held. Release it promptly: off-thread loaders wait on it.</p>

#### `holds_redefinition` {#function-holds-redefinition}

<div class="function-declaration" id="function-holds-redefinition-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> holds_redefinition() <span class="k">const</span>;</code></pre></div>

<p>True when the calling thread holds this registry&#x27;s redefinition (<code>hold_for_redefinition</code>). A step that can run inside a larger held operation, such as a managed component redefinition inside a module reload the application holds, checks it instead of asking for a second hold, which is refused.</p>

#### `id_of` {#function-id-of}

<div class="function-declaration" id="function-id-of-1"><pre><code><span class="k">template</span> &lt;<a href="../component.html#symbol-named-component">named_component</a> ComponentType&gt; [[<span class="na">nodiscard</span>]] <a href="../component/component-id.html">component_id</a> id_of() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The id of a C++ type, <code>INVALID</code> when it is not registered here. Cached per type and registry serial, so the lookup costs one atomic load after the first call.</p>

#### `info` {#function-info}

<div class="function-declaration" id="function-info-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;info(
    <a href="../component/component-id.html">component_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The description of a registered id. Asserts and returns the <code><a href="../serialization/unresolved-components.html">unresolved_components</a></code> description for an id that is not registered. Lock-free.</p>

#### `is_available` {#function-is-available}

<div class="function-declaration" id="function-is-available-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_available(
    <a href="../component/component-id.html">component_id</a> id) <span class="k">const</span>;</code></pre></div>

<p>True when <code>id</code> names a registered type that <code>detach_ops</code> did not make unavailable. Lock-free while no type is unavailable.</p>

#### `is_quiescent` {#function-is-quiescent}

<div class="function-declaration" id="function-is-quiescent-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_quiescent() <span class="k">const</span>;</code></pre></div>

<p>True when <code>redefine_dynamic</code> may run on the calling thread: every live world created on this registry is unlocked and owned by the calling thread, no <code><a href="registry-read-scope.html">registry_read_scope</a></code> is open, and no other thread holds a <code><a href="registry-redefinition-scope.html">registry_redefinition_scope</a></code>. A snapshot: an off-thread reader may open a scope right after it; <code><a href="#function-hold-for-redefinition-1">hold_for_redefinition</a>()</code> keeps the answer <code>true</code>.</p>

#### `is_registered` {#function-is-registered}

<div class="function-declaration" id="function-is-registered-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_registered(
    <a href="../component/component-id.html">component_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>id</code> names a registered type. Lock-free.</p>

#### `labels` {#function-labels}

<div class="function-declaration" id="function-labels-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../entity-labels/entity-labels.html">entity_labels</a> &amp;labels() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `on_redefined` {#function-on-redefined}

<div class="function-declaration" id="function-on-redefined-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/event/event.html">core::event</a>&lt;<span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;&gt; &amp;on_redefined() <span class="k">noexcept</span>;</code></pre></div>

<p>Fires once per successful <code>redefine_dynamic</code> or <code>rebind_ops</code>, on the calling thread, after the registry lock is released (and, for <code>redefine_dynamic</code>, after the worlds have re-laid out their archetypes), with the new description. Caches keyed by the type (editor inspectors, bindings) refresh here.</p>

#### `on_registered` {#function-on-registered}

<div class="function-declaration" id="function-on-registered-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/event/event.html">core::event</a>&lt;<span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;&gt; &amp;on_registered() <span class="k">noexcept</span>;</code></pre></div>

<p>Fires once per new registration, on the registering thread, after the registry lock is released.</p>

#### `rebind_ops` {#function-rebind-ops}

<div class="function-declaration" id="function-rebind-ops-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; rebind_ops(
    <a href="../component/component-id.html">component_id</a> id,
    <span class="k">const</span> <a href="../component-type-desc/component-type-desc.html">component_type_desc</a> &amp;desc);</code></pre></div>

<p>Gives a type registered from a module record (<code>register_described</code>) the code of another binary while keeping its id: the lifecycle ops, the serializer hooks, the reflection description and the starting values of <code>desc</code> replace the type&#x27;s own. The engine&#x27;s module consumer calls it when a module loads a type whose supplier has closed, so a module rebuilt with other member initialisers starts new components from the new values after its reload; components that exist keep the values they have. A module loaded again, by a hot reload or after an unload, brings that code at new addresses, and a re-registration of the name keeps the old ones. The description is deep-copied as <code>register_described</code> copies it; the superseded copy stays alive for the registry&#x27;s lifetime. A type <code>detach_ops</code> made unavailable is available again afterwards, then <code>on_redefined</code> fires with the new description. It overwrites the <code><a href="../component/component-info.html">component_info</a></code> in place, so it runs only at a quiescent point, as <code>redefine_dynamic</code> does: <code>REGISTRY_BUSY</code>, and nothing changes, otherwise. <code>UNKNOWN_COMPONENT</code> for an id that is not registered, is <code><a href="../serialization/unresolved-components.html">unresolved_components</a></code> or is <code>DYNAMIC</code>; <code>NAME_CONFLICT</code> when <code>desc</code> names another type or differs in size, alignment or flags; <code>COMPONENT_IN_USE</code> when the type is unavailable, is not <code>TRIVIAL</code> and a live world holds an instance (bytes no code made); the layout errors of <code>register_described</code> (<code>UNSUPPORTED_FIELD</code>, <code>BAD_ALIGNMENT</code>, <code>INVALID_ARGUMENT</code>) for <code>desc</code>. The caller vouches that the new code reads values the old code made: the layout is the same. <code>SWITCHABLE</code> may differ. A type that gains it gets its off tag (<code>COMPONENT_LIMIT_REACHED</code>, and nothing changes, when no id is left). A type that loses it is switched on again wherever it is off, in every world on this registry, so nothing stays off that nobody can switch on.</p>

#### `redefine_dynamic` {#function-redefine-dynamic}

<div class="function-declaration" id="function-redefine-dynamic-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; redefine_dynamic(
    <a href="../component/component-id.html">component_id</a> id,
    <span class="k">const</span> <a href="dynamic-component-desc.html">dynamic_component_desc</a> &amp;desc);</code></pre></div>

<p>Replaces the layout of a dynamic type while keeping its id (hot reload). It overwrites the type&#x27;s <code><a href="../component/component-info.html">component_info</a></code> in place, which <code><a href="#function-info-1">info</a>()</code> and <code><a href="#function-types-1">types</a>()</code> hand out lock-free, so it runs only at a quiescent point: on the owner thread of every world created on this registry, with each of them unlocked, and while no other thread holds or reads a <code><a href="../component/component-info.html">component_info</a></code> of the type. <code>REGISTRY_BUSY</code>, and nothing changes, when a live world is locked for iteration or owned by another thread, while a <code><a href="registry-read-scope.html">registry_read_scope</a></code> is open, or while another thread holds a <code><a href="registry-redefinition-scope.html">registry_redefinition_scope</a></code>. <code>COMPONENT_IN_USE</code> while any live world holds an instance (checked under the registry lock together with the quiescent check, right before the swap), <code>UNKNOWN_COMPONENT</code> for an id that is not dynamic, <code>NAME_CONFLICT</code> when the new description carries a different name. The worlds re-lay out their empty archetypes that contain the type, then <code>on_redefined</code> fires. The superseded reflection description is kept for the registry&#x27;s lifetime (archives, inspector caches and script mirrors may still point at it), so every redefinition keeps one description alive. A type that becomes <code>SWITCHABLE</code> gets its off tag here (<code>COMPONENT_LIMIT_REACHED</code>, and nothing changes, when no id is left for it), and one that stops being it keeps the tag&#x27;s id for a later return.</p>

#### `register_component` {#function-register-component}

<div class="function-declaration" id="function-register-component-1"><pre><code><span class="k">template</span> &lt;<a href="../component.html#symbol-named-component">named_component</a> ComponentType&gt; [[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../component/component-id.html">component_id</a>&gt; register_component(
    <a href="../component.html#symbol-component-flags">component_flags</a> flags = component_flags::NONE,
    std::string_view menuGroup = <span class="s">"Plugin"</span>,
    std::string_view menuTitle = {},
    std::optional&lt;<a href="../../core/types.html#symbol-usize">usize</a>&gt; archiveEntityOffset = std::nullopt);</code></pre></div>

<p>Registers a C++ type named with <code><a href="../../physics/character-controller.html#symbol-conjure-component">CONJURE_COMPONENT</a></code>. Size, alignment, <code>TAG</code>/TRIVIAL flags and the lifecycle hooks come from the type, the reflection description from <code>core::reflect::type_info_of</code> (required unless the type is <code>TRANSIENT</code> or a tag), the entity and asset-reference field offsets and the default serializer from the description. Re-registering a name with the same layout and flags returns the existing id; <code>NAME_CONFLICT</code> otherwise. The registered type keeps its default bytes: when the second registration would start a component from other values (other member initialisers), a <code>WARN</code> names the component, on every registration path. <code>COMPONENT_LIMIT_REACHED</code>, <code>COMPONENT_TOO_LARGE</code>, <code>BAD_ALIGNMENT</code> and <code>UNSUPPORTED_FIELD</code> as documented in. <code>INVALID_ARGUMENT</code> for a tag or a <code>TRANSIENT</code> type that is <code>SWITCHABLE</code> (a tag has no value to keep, and the state of a type that is never saved would be saved alone). <code>archiveEntityOffset</code> optionally names one unreflected entity in memory. Capture, spawn, and Play snapshots remap it, but file writers, readers, and property views never see it. <code>INVALID_ARGUMENT</code> if it lies outside the component, is misaligned, or overlaps a reflected field. The Add Component group and optional short title are presentation only. First registration wins.</p>

#### `register_described` {#function-register-described}

<div class="function-declaration" id="function-register-described-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../component/component-id.html">component_id</a>&gt; register_described(
    <span class="k">const</span> <a href="../component-type-desc/component-type-desc.html">component_type_desc</a> &amp;desc);</code></pre></div>

<p>Registers a type from a module extension record (<code><a href="../component-type-desc/component-type-desc.html">component_type_desc</a>.h</code>). The reflection description is deep-copied into the registry, nested struct and enum descriptions included, so the module may unload; so are the record&#x27;s starting values (<code>defaultValue</code>), which a new component of a type without a constructor hook is copied from. A record whose starting values have a pointer without a size, a size without a pointer, a size other than the component&#x27;s, or stand beside a constructDefault hook is <code>INVALID_ARGUMENT</code>. A name that is registered already keeps the starting values it has, like its code; when the record brings other ones, one <code>WARN</code> says so (<code>rebind_ops</code> is how a type takes those of another binary). The record&#x27;s serializer hooks are copied as given: <code>null</code> for a reflected type (<code>describe_component</code> leaves them <code>null</code> and the registry&#x27;s reflection walker serialises the deep copy, so nothing points into the module), while a type without reflection must supply writeJson and readJson (<code>UNSUPPORTED_FIELD</code> otherwise). A record whose size and <code>TAG</code> flag disagree (size 0 without <code>TAG</code>, or <code>TAG</code> with a non-zero size) is <code>INVALID_ARGUMENT</code>.</p>

<div class="function-declaration" id="function-register-described-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../component/component-id.html">component_id</a>&gt; register_described(
    <span class="k">const</span> <a href="../component-type-desc/component-type-desc.html">component_type_desc</a> &amp;desc,
    std::string_view menuGroup);</code></pre></div>

<p>Register with a named Add Component group without extending the module ABI record.</p>

#### `register_dynamic` {#function-register-dynamic}

<div class="function-declaration" id="function-register-dynamic-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../component/component-id.html">component_id</a>&gt; register_dynamic(
    <span class="k">const</span> <a href="dynamic-component-desc.html">dynamic_component_desc</a> &amp;desc);</code></pre></div>

<p>Registers a runtime-described type. Builds a reflection description from the fields, forces <code>DYNAMIC</code> | <code>TRIVIAL</code> and accepts an alignment in {1, 2, 4, 8, 16}. Same conflict and limit rules as <code>register_component</code>; for a dynamic type the fields are part of the layout, so re-registering a known name whose fields differ (order, name, type or offset) is <code>NAME_CONFLICT</code> even with the same size and alignment. <code>redefine_dynamic</code> replaces the description of such a type. A description without fields (size 0) is a tag and is never <code>SWITCHABLE</code>, whatever its flags say.</p>

#### `serial` {#function-serial}

<div class="function-declaration" id="function-serial-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> serial() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The process-unique serial of this registry (never 0).</p>

#### `set_labels` {#function-set-labels}

<div class="function-declaration" id="function-set-labels-1"><pre><code><span class="k">void</span> set_labels(
    <span class="k">const</span> <a href="../entity-labels/entity-labels.html">entity_labels</a> &amp;labels) <span class="k">noexcept</span>;</code></pre></div>

<p>How messages name the entities of the worlds with these components. Set while the components are registered, before a world uses them.</p>

#### `tidied` {#function-tidied}

<div class="function-declaration" id="function-tidied-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../component/component-mask.html">component_mask</a> tidied(
    <span class="k">const</span> <a href="../component/component-mask.html">component_mask</a> &amp;mask) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>mask</code> without the off tags that say nothing: those whose type is not in the mask, and those whose type is not <code>SWITCHABLE</code> any more. Worlds place entities only in archetypes of tidied masks. Lock-free.</p>

#### `types` {#function-types}

<div class="function-declaration" id="function-types-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../component/component-info.html">component_info</a>&gt; types() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Every registered type in id order (editor and test enumeration). The view stays valid for the registry&#x27;s lifetime; it grows with later registrations.</p>

### Private

#### `add_missing_off_tag` {#function-add-missing-off-tag}

<div class="function-declaration" id="function-add-missing-off-tag-1"><pre><code><a href="../component/component-id.html">component_id</a> add_missing_off_tag(
    <a href="../component/component-id.html">component_id</a> id);</code></pre></div>

#### `attach_world` {#function-attach-world}

<div class="function-declaration" id="function-attach-world-1"><pre><code><span class="k">void</span> attach_world(
    <a href="../world/world.html">world</a> *target) <span class="k">const</span>;</code></pre></div>

#### `build_dynamic_type` {#function-build-dynamic-type}

<div class="function-declaration" id="function-build-dynamic-type-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::unique_ptr&lt;<a href="../../core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a>&gt;&gt; build_dynamic_type(
    <span class="k">const</span> <a href="dynamic-component-desc.html">dynamic_component_desc</a> &amp;desc) <span class="k">const</span>;</code></pre></div>

#### `check_off_tag_room` {#function-check-off-tag-room}

<div class="function-declaration" id="function-check-off-tag-room-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_off_tag_room(
    <span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;info,
    <a href="../../core/types.html#symbol-u32">u32</a> firstFreeId) <span class="k">const</span>;</code></pre></div>

#### `close_read_scope` {#function-close-read-scope}

<div class="function-declaration" id="function-close-read-scope-1"><pre><code><span class="k">void</span> close_read_scope() <span class="k">const</span>;</code></pre></div>

#### `collect_field_offsets` {#function-collect-field-offsets}

<div class="function-declaration" id="function-collect-field-offsets-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; collect_field_offsets(
    <a href="../component/component-info.html">component_info</a> &amp;info) <span class="k">const</span>;</code></pre></div>

#### `detach_world` {#function-detach-world}

<div class="function-declaration" id="function-detach-world-1"><pre><code><span class="k">void</span> detach_world(
    <a href="../world/world.html">world</a> *target) <span class="k">const</span>;</code></pre></div>

#### `has_instances_locked` {#function-has-instances-locked}

<div class="function-declaration" id="function-has-instances-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_instances_locked(
    <a href="../component/component-id.html">component_id</a> id) <span class="k">const</span>;</code></pre></div>

#### `is_quiescent_locked` {#function-is-quiescent-locked}

<div class="function-declaration" id="function-is-quiescent-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_quiescent_locked() <span class="k">const</span>;</code></pre></div>

#### `open_read_scope` {#function-open-read-scope}

<div class="function-declaration" id="function-open-read-scope-1"><pre><code><span class="k">void</span> open_read_scope() <span class="k">const</span>;</code></pre></div>

#### `push_off_tag` {#function-push-off-tag}

<div class="function-declaration" id="function-push-off-tag-1"><pre><code><span class="k">void</span> push_off_tag(
    <a href="../component/component-info.html">component_info</a> &amp;type);</code></pre></div>

#### `register_info` {#function-register-info}

<div class="function-declaration" id="function-register-info-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../component/component-id.html">component_id</a>&gt; register_info(
    <a href="../component/component-info.html">component_info</a> info,
    std::optional&lt;<a href="../../core/types.html#symbol-usize">usize</a>&gt; archiveEntityOffset = std::nullopt);</code></pre></div>

#### `release_redefinition` {#function-release-redefinition}

<div class="function-declaration" id="function-release-redefinition-1"><pre><code><span class="k">void</span> release_redefinition() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `validate_layout` {#function-validate-layout}

<div class="function-declaration" id="function-validate-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; validate_layout(
    <span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;info) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
