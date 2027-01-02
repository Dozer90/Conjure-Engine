---
kind: header
---

[Engine](../../engine.md) → [ECS](../ecs.md)

# entity_archive.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ecs/entity_archive.h` |
| C++ guides | [Archives and serialisation](guides/archives-and-serialization.md) |

<p>A typed copy of a set of entities, bound to the registry whose ids it uses. Move-only; the destructor destroys non-trivial component payloads.</p>

## Structs

| File | Description |
|---|---|
| [`archive_component`](entity-archive/archive-component.md) | One component of one archived entity. The bytes are an object image produced by <code>ops.copy</code> (or memcpy) and destroyed by the archive; tags have no bytes. A runtime-described (C#) type may be redefined while the archive exists, so its component keeps the description the bytes were written with (<code>current_bytes</code>). |
| [`archive_entry`](entity-archive/archive-entry.md) | One archived entity. |
| [`archive_options`](entity-archive/archive-options.md) | Capture options. |

## Classes

| File | Description |
|---|---|
| [`component_payload`](entity-archive/component-payload.md) | The bytes of one archived component. A small plain value lies in the payload itself, so an archive of many entities has no allocation of its own for each of their components. Any other object has storage at an address that never changes, also when its payload is moved: it may hold pointers into itself. The payload never runs the object&#x27;s destructor; whoever owns it does (<code><a href="entity-archive/entity-archive.html">entity_archive</a></code>). |
| [`entity_archive`](entity-archive/entity-archive.md) | A typed copy of a set of entities, bound to the registry whose ids it uses. Move-only; the destructor destroys non-trivial component payloads. |

## Forward Declarations

### `component_registry` {#symbol-component-registry}

```cpp
class component_registry;
```

### `world` {#symbol-world}

```cpp
class world;
```

## Functions

### Public

#### `current_bytes` {#function-current-bytes}

<div class="function-declaration" id="function-current-bytes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::span&lt;<span class="k">const</span> std::byte&gt;&gt; current_bytes(
    <span class="k">const</span> <a href="component/component-info.html">component_info</a> &amp;info,
    <span class="k">const</span> <a href="entity-archive/archive-component.html">archive_component</a> &amp;component,
    std::vector&lt;std::byte&gt; &amp;converted);</code></pre></div>

<p>The component as its type <code>info</code> is laid out now: its own bytes or, when the type was redefined since they were written, <code>converted</code>, filled by <code>convert_component</code>. <code>ARCHIVE_CORRUPT</code> when the bytes have another size than their description says.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="archive_component"></a>
<a id="archive_componentbytes"></a>
<a id="archive_componentid"></a>
<a id="archive_entry"></a>
<a id="archive_entrycomponents"></a>
<a id="archive_entrymask"></a>
<a id="archive_options"></a>
<a id="archive_optionskeepexternalreferences"></a>
<a id="component_registry"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="entity_archive"></a>
<a id="entity_archivecapture"></a>
<a id="entity_archivecomponent_bytes"></a>
<a id="entity_archivedestroy_payloads"></a>
<a id="entity_archiveentity_archive"></a>
<a id="entity_archiveentity_archive_1"></a>
<a id="entity_archiveentity_count"></a>
<a id="entity_archiveentries"></a>
<a id="entity_archivementries"></a>
<a id="entity_archivemregistry"></a>
<a id="entity_archiveoperator"></a>
<a id="entity_archivepush_entry"></a>
<a id="entity_archiveregistry"></a>
<a id="entity_archivevalidate"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<a id="world"></a>
<!-- doc-legacy-anchors:end -->
