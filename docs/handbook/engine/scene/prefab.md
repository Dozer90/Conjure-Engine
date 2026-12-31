---
kind: header
---

[Engine](../../engine.md) → [Scene](../scene.md)

# prefab.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/scene/prefab.h` |
| C++ guides | [Scenes, hierarchy and prefabs](guides/index.md), [Scene files, prefabs and snapshots](guides/scene-files-and-prefabs.md) |

<p>Prefabs: fully materialised instances marked with <code><a href="components/prefab-instance.html">prefab_instance</a></code> on the root and <code><a href="components/prefab-link.html">prefab_link</a></code> on every entity. Overrides are computed by diff, not stored; apply, revert and unpack are archive operations. <code><a href="prefab/prefab-builder.html">prefab_builder</a></code> is the type-agnostic way the engine turns a model into a prefab document.</p>

## Structs

| File | Description |
|---|---|
| [`entity_diff`](prefab/entity-diff.md) | One difference between a prefab instance and its asset. |
| [`prefab_asset`](prefab/prefab-asset.md) | The published payload of the <code>conjure.scene.prefab</code> asset type (declared in <code>components.h</code>). |
| [`prefab_builder::node`](prefab/prefab-builder-node.md) |  |
| [`prefab_builder::node_component`](prefab/prefab-builder-node-component.md) |  |
| [`prefab_diff`](prefab/prefab-diff.md) | The differences of one instance. |

## Classes

| File | Description |
|---|---|
| [`prefab_builder`](prefab/prefab-builder.md) | Builds a prefab document node by node without naming any component type: the engine&#x27;s model converter adds renderer components by registered name. |

## Enumerations

### `entity_diff_kind` {#symbol-entity-diff-kind}

```cpp
enum class entity_diff_kind : u8 {
    ADDED,      // an instance entity without a matching prefab entry
    REMOVED,    // a prefab entry without a matching instance entity
    MODIFIED    // components differ (names listed)
};
```

How an instance entity differs from its prefab entry.

## Forward Declarations

### `joined_tree` {#symbol-joined-tree}

```cpp
struct joined_tree;
```

## Functions

### Public

#### `prefab::adopt_deferred` {#function-prefab-adopt-deferred}

<div class="function-declaration" id="function-prefab-adopt-deferred-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; adopt_deferred(<a href="scene/scene.html">scene</a> &amp;target, <a href="../ecs/entity/entity.html">ecs::entity</a> root);</code></pre></div>

<p>Adopts a copy of a prefab that a command buffer created (the bindings&#x27; instantiate inside a query scope): its entities were announced with <code>scene::expect_adoption</code> before the buffer was flushed. Every live entity of the copy that carries a guid gets a fresh one, indexed. The root and any descendants without a <code><a href="components/prefab-link.html">prefab_link</a></code> get links to their original entry guids, as in instantiate. This ends the announcement. The root&#x27;s <code><a href="components/prefab-instance.html">prefab_instance</a></code> and its place in the hierarchy are the caller&#x27;s (the deferred path records the marker beside the instantiation). <code>INVALID_ENTITY</code> when the root is not alive (the announcement is released) or was not announced.</p>

#### `prefab::apply` {#function-prefab-apply}

<div class="function-declaration" id="function-prefab-apply-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="scene-serializer/prefab-document.html">prefab_document</a>&gt; apply(<span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source, <a href="../ecs/entity/entity.html">ecs::entity</a> root);</code></pre></div>

<p>The instance as a new prefab document: <code><a href="components/prefab-link.html">prefab_link</a></code> guids become entry guids (fresh ones for new entities and for a link guid an earlier entity already used) and the root loses its <code><a href="components/prefab-instance.html">prefab_instance</a></code>. <code>NOT_A_PREFAB_INSTANCE</code>.</p>

#### `prefab::build_document` {#function-prefab-build-document}

<div class="function-declaration" id="function-prefab-build-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="scene-serializer/prefab-document.html">prefab_document</a>&gt; build_document( <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source, <a href="../ecs/entity/entity.html">ecs::entity</a> root, std::string_view name );</code></pre></div>

<p>Captures the subtree as a prefab document (external references become <code>null</code>, single root). Omits the root&#x27;s <code><a href="components/prefab-instance.html">prefab_instance</a></code> and keeps the markers of nested instances.</p>

#### `prefab::diff` {#function-prefab-diff}

<div class="function-declaration" id="function-prefab-diff-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="prefab/prefab-diff.html">prefab_diff</a>&gt; diff(<span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source, <a href="../ecs/entity/entity.html">ecs::entity</a> root);</code></pre></div>

<p>Compares the instance with its loaded asset entry by entry (matched through <code><a href="components/prefab-link.html">prefab_link</a></code>). <code>NOT_A_PREFAB_INSTANCE</code>, <code>PREFAB_NOT_LOADED</code>. A prefab stripped by a module change gives <code>PREFAB_NOT_LOADED</code>. The first comparison after a failed reread warns once for that copy.</p>

#### `prefab::instance_root_of` {#function-prefab-instance-root-of}

<div class="function-declaration" id="function-prefab-instance-root-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../ecs/entity/entity.html">ecs::entity</a> instance_root_of(<span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source, <a href="../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">noexcept</span>;</code></pre></div>

<p>The nearest ancestor (the entity included) carrying <code><a href="components/prefab-instance.html">prefab_instance</a></code>, or <code>NULL_ENTITY</code>.</p>

#### `prefab::instantiate` {#function-prefab-instantiate}

<div class="function-declaration" id="function-prefab-instantiate-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../ecs/entity/entity.html">ecs::entity</a>&gt; instantiate( <a href="scene/scene.html">scene</a> &amp;target, <span class="k">const</span> <a href="prefab/prefab-asset.html">prefab_asset</a> &amp;asset, <span class="k">const</span> <a href="scene/instantiate-options.html">instantiate_options</a> &amp;options = {} );</code></pre></div>

<p>Instantiates the prefab (every guid regenerated) and returns the root, which carries a <code><a href="components/prefab-instance.html">prefab_instance</a></code> bound to the asset and a link to its first entry, even for older files. Descendants without a <code><a href="components/prefab-link.html">prefab_link</a></code> receive their entry&#x27;s guid. <code>PREFAB_NOT_LOADED</code> if the archive is missing or lost component values during a module change.</p>

#### `prefab::instantiate_many` {#function-prefab-instantiate-many}

<div class="function-declaration" id="function-prefab-instantiate-many-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; instantiate_many( <a href="scene/scene.html">scene</a> &amp;target, <span class="k">const</span> <a href="prefab/prefab-asset.html">prefab_asset</a> &amp;asset, <a href="../core/types.html#symbol-u32">u32</a> count, <span class="k">const</span> <a href="scene/instantiate-options.html">instantiate_options</a> &amp;options, std::span&lt;<a href="../ecs/entity/entity.html">ecs::entity</a>&gt; outRoots );</code></pre></div>

<p><code>count</code> instances in one batch; <code>outRoots</code> receives the roots in order. As with instantiate, an incomplete prefab gives <code>PREFAB_NOT_LOADED</code> before placing any copy.</p>

#### `prefab::link_for_create` {#function-prefab-link-for-create}

<div class="function-declaration" id="function-prefab-link-for-create-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="components/prefab-link.html">prefab_link</a> link_for_create( <span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source, <a href="../ecs/entity/entity.html">ecs::entity</a> root, <a href="../ecs/entity/entity.html">ecs::entity</a> member, <span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a> &amp;id );</code></pre></div>

<p>The link Create gives a member. The root keeps a proven tie to a containing instance. Flat nested instances and their parts remain unassigned until matched against their own assets.</p>

#### `prefab::link_owner` {#function-prefab-link-owner}

<div class="function-declaration" id="function-prefab-link-owner-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../ecs/entity/entity.html">ecs::entity</a> link_owner(<span class="k">const</span> <a href="scene/scene.html">scene</a> &amp;source, <a href="../ecs/entity/entity.html">ecs::entity</a> member) <span class="k">noexcept</span>;</code></pre></div>

<p>The live instance above a linked member (including itself). Only an unset owner falls back to the nearest marker. A removed owner or a move out of the instance leaves no effective tie.</p>

#### `prefab::mark_instance` {#function-prefab-mark-instance}

<div class="function-declaration" id="function-prefab-mark-instance-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; mark_instance( <a href="scene/scene.html">scene</a> &amp;target, <a href="../ecs/entity/entity.html">ecs::entity</a> root, <a href="../assets/asset-ref/asset-ref.html">assets::asset_ref</a>&lt;<a href="prefab/prefab-asset.html">prefab_asset</a>&gt; asset );</code></pre></div>

<p>Marks a subtree as an instance of <code>asset</code> with links as in <code>link_for_create</code>. Generates missing guids.</p>

#### `prefab::place_copies` {#function-prefab-place-copies}

<div class="function-declaration" id="function-prefab-place-copies-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; place_copies( <a href="scene/scene.html">scene</a> &amp;target, <span class="k">const</span> <a href="prefab/prefab-asset.html">prefab_asset</a> &amp;asset, std::span&lt;<span class="k">const</span> <a href="../core/uuid/uuid.html">core::uuid</a>&gt; guids, <span class="k">const</span> <a href="scene/instantiate-options.html">instantiate_options</a> &amp;options, std::span&lt;<a href="../ecs/entity/entity.html">ecs::entity</a>&gt; outRoots );</code></pre></div>

<p>Places one copy per guid of <code>guids</code> as a file that names the prefab holds it: the copy&#x27;s root gets that guid, and every part below it the guid a scene&#x27;s text derives for it from there (<code>derived_member_guid</code>), so the same guid gives the same copy on every run. A part whose derived guid an entity of the scene carries takes the next free one of the same chain. Each part is tied to the copy it belongs to, a copy inside the prefab to the copy around it, and an entity that stands for a prefab nobody can read stands where the prefab has it: the scene&#x27;s text reads the copy as one entry. <code>outRoots</code> receives the roots in the order of <code>guids</code>. A root&#x27;s name and transform are the prefab&#x27;s unless <code>options</code> gives others, and <code>options.guids</code> is not asked. <code>PREFAB_NOT_LOADED</code> when the prefab has no table of its parts or lost component values, <code>DUPLICATE_GUID</code> when a guid of <code>guids</code> is in use, <code>PREFAB_TOO_LARGE</code> when all copies together would run out of entry indices, and the errors of <code>instantiate_archive</code>. Nothing is created then.</p>

#### `prefab::refresh_instances` {#function-prefab-refresh-instances}

<div class="function-declaration" id="function-prefab-refresh-instances-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-u32">u32</a> refresh_instances( <a href="scene/scene.html">scene</a> &amp;target, <span class="k">const</span> <a href="../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;prefab, <span class="k">bool</span> onlyUnmodified = true );</code></pre></div>

<p>Reverts every instance of the prefab (only the unmodified ones by default). Both modes skip instances of an incomplete prefab. Returns how many were reverted.</p>

#### `prefab::revert` {#function-prefab-revert}

<div class="function-declaration" id="function-prefab-revert-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; revert(<a href="scene/scene.html">scene</a> &amp;target, <a href="../ecs/entity/entity.html">ecs::entity</a> root);</code></pre></div>

<p>Replaces the instance with a fresh one at the same place, keeping the root&#x27;s guid, name and local transform. <code>NOT_A_PREFAB_INSTANCE</code>, <code>PREFAB_NOT_LOADED</code>, and <code>PREFAB_MULTIPLE_ROOTS</code> or <code>HIERARCHY_TOO_DEEP</code> when the current asset no longer fits at the instance&#x27;s place; the instance is left untouched on these errors. A prefab stripped by a module change gives <code>PREFAB_NOT_LOADED</code>.</p>

#### `prefab::unpack` {#function-prefab-unpack}

<div class="function-declaration" id="function-prefab-unpack-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unpack(<a href="scene/scene.html">scene</a> &amp;target, <a href="../ecs/entity/entity.html">ecs::entity</a> root, <span class="k">bool</span> recursive = false);</code></pre></div>

<p>Removes the prefab markers of the subtree, stopping at nested instance roots unless recursive. <code>NOT_A_PREFAB_INSTANCE</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="apply"></a>
<a id="build_document"></a>
<a id="conjure_declare_asset_type"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="diff"></a>
<a id="direct-header-dependencies"></a>
<a id="entity_diff"></a>
<a id="entity_diff_kind"></a>
<a id="entity_diff_kindadded"></a>
<a id="entity_diff_kindmodified"></a>
<a id="entity_diff_kindremoved"></a>
<a id="entity_diffassetguid"></a>
<a id="entity_diffcomponents"></a>
<a id="entity_diffinstanceentity"></a>
<a id="entity_diffkind"></a>
<a id="extension-points"></a>
<a id="instance_root_of"></a>
<a id="instantiate"></a>
<a id="instantiate_many"></a>
<a id="internals-and-algorithms"></a>
<a id="macros"></a>
<a id="mark_instance"></a>
<a id="other-declarations"></a>
<a id="prefab_asset"></a>
<a id="prefab_assetarchive"></a>
<a id="prefab_assetdependencies"></a>
<a id="prefab_assetid"></a>
<a id="prefab_assetname"></a>
<a id="prefab_assetrootguid"></a>
<a id="prefab_builder"></a>
<a id="prefab_builderadd_component_json"></a>
<a id="prefab_builderadd_component_raw"></a>
<a id="prefab_builderadd_node"></a>
<a id="prefab_builderadd_tag"></a>
<a id="prefab_builderbuild"></a>
<a id="prefab_builderdestroy_images"></a>
<a id="prefab_builderis_reserved"></a>
<a id="prefab_buildermids"></a>
<a id="prefab_buildermnodes"></a>
<a id="prefab_buildermregistry"></a>
<a id="prefab_builderno_parent"></a>
<a id="prefab_buildernode"></a>
<a id="prefab_buildernode_component"></a>
<a id="prefab_buildernode_componentbytes"></a>
<a id="prefab_buildernode_componentid"></a>
<a id="prefab_buildernode_count"></a>
<a id="prefab_buildernodecomponents"></a>
<a id="prefab_buildernodename"></a>
<a id="prefab_buildernodeparentindex"></a>
<a id="prefab_buildernodetags"></a>
<a id="prefab_buildernodetransform"></a>
<a id="prefab_builderoperator"></a>
<a id="prefab_builderprefab_builder"></a>
<a id="prefab_builderprefab_builder_1"></a>
<a id="prefab_diff"></a>
<a id="prefab_diffempty"></a>
<a id="prefab_diffentries"></a>
<a id="prefabapply"></a>
<a id="prefabbuild_document"></a>
<a id="prefabdiff"></a>
<a id="prefabinstance_root_of"></a>
<a id="prefabinstantiate"></a>
<a id="prefabinstantiate_many"></a>
<a id="prefabmark_instance"></a>
<a id="prefabrefresh_instances"></a>
<a id="prefabrevert"></a>
<a id="prefabunpack"></a>
<a id="refresh_instances"></a>
<a id="revert"></a>
<a id="structs-and-types"></a>
<a id="symbol-conjure-declare-asset-type"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="unpack"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
