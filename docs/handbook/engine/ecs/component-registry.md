---
kind: header
---

[Engine](../../engine.md) → [ECS](../ecs.md)

# component_registry.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ecs/component_registry.h` |
| C++ guides | [Entities and components](guides/entities-and-components.md), [Entities, components and systems](guides/index.md) |

<p>Owns the <code><a href="component/component-info.html">component_info</a></code> of every registered type. Thread-safe: every method takes the registry mutex except <code>info()</code>, <code>is_registered()</code>, <code>count()</code> and <code>types()</code>, which read the pre-reserved, append-only vector guarded by the atomic count. <code>redefine_dynamic</code>, <code>rebind_ops</code> and <code>detach_ops</code> are the exceptions to that lock-free read: they change a description in place, so they run only at a quiescent point (see <code>is_quiescent()</code>). Non-copyable and non-movable (worlds and caches hold its address).</p>

## Structs

| File | Description |
|---|---|
| [`dynamic_component_desc`](component-registry/dynamic-component-desc.md) | A runtime-described component type. <code>DYNAMIC</code> \| <code>TRIVIAL</code> are forced on; the alignment must be a power of two in [1, 16]. |
| [`dynamic_field_desc`](component-registry/dynamic-field-desc.md) | One field of a runtime-described (C#) component. |

## Classes

| File | Description |
|---|---|
| [`component_registry`](component-registry/component-registry.md) | Owns the <code><a href="component/component-info.html">component_info</a></code> of every registered type. Thread-safe: every method takes the registry mutex except <code>info()</code>, <code>is_registered()</code>, <code>count()</code> and <code>types()</code>, which read the pre-reserved, append-only vector guarded by the atomic count. <code>redefine_dynamic</code>, <code>rebind_ops</code> and <code>detach_ops</code> are the exceptions to that lock-free read: they change a description in place, so they run only at a quiescent point (see <code>is_quiescent()</code>). Non-copyable and non-movable (worlds and caches hold its address). |
| [`registry_read_scope`](component-registry/registry-read-scope.md) | RAII token for a reader of component descriptions that runs off the worlds&#x27; owner thread, such as an asset loader decoding scene or prefab JSON on a job thread. While one is alive the registry is not quiescent, so <code>redefine_dynamic</code> answers <code>REGISTRY_BUSY</code> instead of replacing a description under the reader. While another thread holds a <code><a href="component-registry/registry-redefinition-scope.html">registry_redefinition_scope</a></code>, the constructor waits for it to end. Hold it for as long as any <code><a href="component/component-info.html">component_info</a></code> read through the registry is used. Non-copyable and non-movable; the registry must outlive it. |
| [`registry_redefinition_scope`](component-registry/registry-redefinition-scope.md) | RAII token that keeps a registry quiescent across a hot reload made of several steps (scripting&#x27;s <code>remove_from_all</code> -&gt; <code>redefine_dynamic</code> -&gt; <code>add_raw</code>): new <code><a href="component-registry/registry-read-scope.html">registry_read_scope</a></code> readers on other threads wait until it is released, so a redefinition inside it cannot be refused halfway. Taken with <code>component_registry::hold_for_redefinition()</code>. Movable; the moved-from scope releases nothing. |

## Forward Declarations

### `component_type_desc` {#symbol-component-type-desc}

```cpp
struct component_type_desc;
```

### `world` {#symbol-world}

```cpp
class world;
```

## Functions

### Public

#### `convert_component` {#function-convert-component}

<div class="function-declaration" id="function-convert-component-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;std::byte&gt; convert_component(
    <span class="k">const</span> <a href="../core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> &amp;from,
    std::span&lt;<span class="k">const</span> std::byte&gt; bytes,
    <span class="k">const</span> <a href="component/component-info.html">component_info</a> &amp;to);</code></pre></div>

<p>A component written with <code>from</code>, as the redefined type <code>to</code> lays it out: each field with the same name and type keeps its value wherever it lies now, a dropped one is left out and a new one has its default value (<code>redefine_dynamic</code>).</p>

#### `dropped_fields` {#function-dropped-fields}

<div class="function-declaration" id="function-dropped-fields-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;std::string&gt; dropped_fields(
    <span class="k">const</span> <a href="../core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a> &amp;from,
    <span class="k">const</span> <a href="component/component-info.html">component_info</a> &amp;to);</code></pre></div>

<p>The fields of <code>from</code>, an earlier description of a runtime-described type, whose values the type as it is now cannot take: it has no field of that name with the same type.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="component_registry"></a>
<a id="component_registryattach_world"></a>
<a id="component_registrybuild_dynamic_type"></a>
<a id="component_registrycollect_field_offsets"></a>
<a id="component_registrycomponent_registry"></a>
<a id="component_registrycomponent_registry_1"></a>
<a id="component_registrycount"></a>
<a id="component_registrydetach_world"></a>
<a id="component_registryfind"></a>
<a id="component_registryhas_instances"></a>
<a id="component_registryid_of"></a>
<a id="component_registryinfo"></a>
<a id="component_registryis_registered"></a>
<a id="component_registrymbyname"></a>
<a id="component_registrymcount"></a>
<a id="component_registrymdynamicenums"></a>
<a id="component_registrymdynamictypes"></a>
<a id="component_registrymmutex"></a>
<a id="component_registrymonregistered"></a>
<a id="component_registrymserial"></a>
<a id="component_registrymtypes"></a>
<a id="component_registrymworlds"></a>
<a id="component_registryon_registered"></a>
<a id="component_registryoperator"></a>
<a id="component_registryredefine_dynamic"></a>
<a id="component_registryregister_component"></a>
<a id="component_registryregister_described"></a>
<a id="component_registryregister_dynamic"></a>
<a id="component_registryregister_info"></a>
<a id="component_registryserial"></a>
<a id="component_registrytypes"></a>
<a id="component_registryvalidate_layout"></a>
<a id="component_registryworld"></a>
<a id="component_type_desc"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="dynamic_component_desc"></a>
<a id="dynamic_component_descalignment"></a>
<a id="dynamic_component_descdefaultvalue"></a>
<a id="dynamic_component_descfields"></a>
<a id="dynamic_component_descflags"></a>
<a id="dynamic_component_descname"></a>
<a id="dynamic_component_descsize"></a>
<a id="dynamic_field_desc"></a>
<a id="dynamic_field_descname"></a>
<a id="dynamic_field_descoffset"></a>
<a id="dynamic_field_desctype"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<a id="world"></a>
<!-- doc-legacy-anchors:end -->
