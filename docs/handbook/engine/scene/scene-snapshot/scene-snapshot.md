---
kind: struct
---

[Engine](../../../engine.md) → [Scene](../../scene.md) → [scene_snapshot.h](../scene-snapshot.md)

# scene_snapshot
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::scene` |
| Include File Path | `engine/include/conjure/scene/scene_snapshot.h` |
| Source File Path | `engine/src/scene/scene_snapshot.cpp` |
| C++ guides | [Scenes, hierarchy and prefabs](../guides/index.md), [Scene files, prefabs and snapshots](../guides/scene-files-and-prefabs.md) |

## Syntax

```cpp
struct CONJURE_API scene_snapshot
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> scene_snapshot(
    <span class="k">const</span> <a href="../../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry) <span class="k">noexcept</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scene_snapshot(
    <a href="scene-snapshot.html">scene_snapshot</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~scene_snapshot();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">archive</code></td><td><code class="signature"><a href="../../ecs/entity-archive/entity-archive.html">ecs::entity_archive</a></code></td><td>—</td><td></td></tr>
<tr><td>public</td><td><code class="signature">guidIndex</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="snapshot-guid-entry.html">snapshot_<wbr>guid_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">originals</code></td><td><code class="signature">std::vector&lt;<a href="../../ecs/entity/entity.html">ecs::entity</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rootEntries</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rootOwners</code></td><td><code class="signature">std::vector&lt;<a href="../scene/scene-id.html">scene_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">settings</code></td><td><code class="signature"><a href="../../core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">core::<wbr>json::<wbr>document::<wbr>object()</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">structure<wbr>Version</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `component_json` {#function-component-json}

<div class="function-declaration" id="function-component-json-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/json/document/json-document.html">core::json::document</a>&gt; component_json(
    <span class="k">const</span> <a href="../../core/uuid/uuid.html">core::uuid</a> &amp;guid,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id,
    <span class="k">const</span> <a href="../scene/scene.html">scene</a> &amp;live) <span class="k">const</span>;</code></pre></div>

<p>The component of the entry carrying the guid as JSON, in the form the editor reads the live component of <code>live</code> (<code>component_to_json</code> plus the protocol&#x27;s entity references), so a component the play session did not change reads equal to its live JSON, with two exceptions. What a serializer writes from outside the component&#x27;s bytes is not in the copy: a running script&#x27;s live JSON comes from its instance (its &quot;started&quot; and &quot;created&quot; flags, which the script component&#x27;s copy drops, and every field of its class), the snapshot&#x27;s from the component (the fields set before play). And a reflected reference to an entity destroyed since the capture reads as the entry&#x27;s guid here and as <code>null</code> live. A reflected entity field that names a snapshot entry becomes that entry&#x27;s guid string (<code>null</code> for a <code>null</code> reference or an entry without a guid); a reference outside the archive (a hand-built snapshot) becomes the guid of that entity in <code>live</code>, or <code>null</code>. A component whose serializer owns its JSON form (no reflection, a remapEntities hook: the script component) is copied, its references remapped through the hook to the entities of <code>live</code> that carry the referenced entries&#x27; guids (<code>NULL_ENTITY</code> when none does), written with its serializer and destroyed again; that costs one guid lookup per snapshot entry. A tag is {}. <code>GUID_NOT_FOUND</code> for a guid the snapshot does not hold, <code>UNKNOWN_COMPONENT</code> for an id the registry does not know, <code>COMPONENT_NOT_PRESENT</code> when the entry lacks the component; the serializer&#x27;s error otherwise.</p>

#### `contains` {#function-contains}

<div class="function-declaration" id="function-contains-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> contains(
    <span class="k">const</span> <a href="../../core/uuid/uuid.html">core::uuid</a> &amp;guid) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when an entry of the snapshot carries the guid: the entity existed when the snapshot was taken. <code>O(log n)</code> through <code>guidIndex</code>.</p>

#### `entity_count` {#function-entity-count}

<div class="function-declaration" id="function-entity-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> entity_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Entities held by the snapshot.</p>

#### `entry_guid` {#function-entry-guid}

<div class="function-declaration" id="function-entry-guid-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/uuid/uuid.html">core::uuid</a>&gt; entry_guid(
    <a href="../../core/types.html#symbol-u32">u32</a> entry) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The guid of an archive entry, or nullopt when the entry has none (or is out of range).</p>

#### `find_entry` {#function-find-entry}

<div class="function-declaration" id="function-find-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; find_entry(
    <span class="k">const</span> <a href="../../core/uuid/uuid.html">core::uuid</a> &amp;guid) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The archive index of the entry carrying the guid, or nullopt. <code>O(log n)</code> through <code>guidIndex</code>.</p>

#### `has_component` {#function-has-component}

<div class="function-declaration" id="function-has-component-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_component(
    <span class="k">const</span> <a href="../../core/uuid/uuid.html">core::uuid</a> &amp;guid,
    <a href="../../ecs/component/component-id.html">ecs::component_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the entry carrying the guid held the component when the snapshot was taken (a tag counts). False for an unknown guid and for <code>TRANSIENT</code> components, which a snapshot never holds.</p>

#### `index_guids` {#function-index-guids}

<div class="function-declaration" id="function-index-guids-1"><pre><code><span class="k">void</span> index_guids();</code></pre></div>

<p>Rebuilds <code>guidIndex</code> from the archive (one pass plus a sort). Entries without a guid, or with the <code>null</code> guid, are not indexed; when two entries share a guid the first in archive order wins.</p>

#### `subtree_guids` {#function-subtree-guids}

<div class="function-declaration" id="function-subtree-guids-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../../core/uuid/uuid.html">core::uuid</a>&gt; subtree_guids(
    <span class="k">const</span> <a href="../../core/uuid/uuid.html">core::uuid</a> &amp;guid) <span class="k">const</span>;</code></pre></div>

<p>The guids of the subtree the entry carrying the guid had in the snapshot: the entry first, then its descendants in archive order (entries without a guid left out). Empty for an unknown guid. <code>O(n)</code> over the archive&#x27;s parent links.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="scene-snapshot.html">scene_snapshot</a> &amp;<span class="k">operator</span>=(
    <a href="scene-snapshot.html">scene_snapshot</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
