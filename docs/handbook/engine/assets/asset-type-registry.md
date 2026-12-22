---
kind: header
---

[Engine](../../engine.md) → [Assets](../assets.md)

# asset_type_registry.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/assets/asset_type_registry.h` |
| C++ guides | [Cooking, caches and packs](guides/cooking-and-packs.md), [Database, importers and hot reload](guides/database-and-import.md), [Assets](guides/index.md), [Referencing and loading assets](guides/referencing-and-loading.md) |

<p>The set of registered asset types. Registration and removal happen on the main thread (at startup or at module attach/detach); <code>find()</code>, <code>find_loader()</code>, <code>find_loader_and_version()</code> and <code>size()</code> are safe from any thread at any time, also while the main thread registers or removes a type (load jobs call them on workers): the tables are guarded by a shared mutex, taken shared by the lookups and exclusively by the changes. Every description lives in its own heap block, so a pointer returned by <code>find()</code> stays valid until that type is unregistered; unregistering one type never moves another description, and a type with loads in flight cannot be unregistered.</p>

## Structs

| File | Description |
|---|---|
| [`asset_export_inspection`](asset-type-registry/asset-export-inspection.md) | What an export inspector says about one member an export cooks: notices for the export&#x27;s notes (a licence to credit), a refusal when the member must not ship, and the ids of the runtime-loaded components the member needs at run time (&quot;freetype&quot;). An empty result says nothing. |
| [`asset_loader_lookup`](asset-type-registry/asset-loader-lookup.md) | What a load needs of its type, read under one lock: the loader and the version blobs must be cooked with. loader is <code>null</code> (and version 0) when the type is not registered. |
| [`asset_type_desc`](asset-type-registry/asset-type-desc.md) | One registered type: identity, version, flags, the loader that produces its payloads and, optionally, the export inspector <code><a href="asset-cooker/asset-cooker.html">asset_cooker</a></code> calls for every member of the type before it writes a pack. |
| [`asset_type_registry_hooks`](asset-type-registry/asset-type-registry-hooks.md) | Callbacks the owning <code><a href="asset-manager/asset-manager.html">asset_manager</a></code> installs so the registry can refuse to unregister a type that is in use, can free what the manager still holds of a type before it goes and can prepare pinned fallbacks at registration. |

## Classes

| File | Description |
|---|---|
| [`asset_type_registry`](asset-type-registry/asset-type-registry.md) | The set of registered asset types. Registration and removal happen on the main thread (at startup or at module attach/detach); <code>find()</code>, <code>find_loader()</code>, <code>find_loader_and_version()</code> and <code>size()</code> are safe from any thread at any time, also while the main thread registers or removes a type (load jobs call them on workers): the tables are guarded by a shared mutex, taken shared by the lookups and exclusively by the changes. Every description lives in its own heap block, so a pointer returned by <code>find()</code> stays valid until that type is unregistered; unregistering one type never moves another description, and a type with loads in flight cannot be unregistered. |

## Type Aliases

### `asset_export_inspector` {#symbol-asset-export-inspector}

```cpp
using asset_export_inspector = std::function<asset_export_inspection(const cooked_blob &blob, std::string_view assetPath)>;
```

A type&#x27;s export inspector: reads the cooked blob of a member (the payload as the pack will hold it) and the member&#x27;s asset path, and answers on the cooking (main) thread. It reads cooked data only, so its answer is deterministic.

## Functions

### Public

#### `make_asset_type_desc` {#function-make-asset-type-desc}

<div class="function-declaration" id="function-make-asset-type-desc-1"><pre><code><span class="k">template</span> &lt;<a href="asset-types.html#symbol-declared-asset-type">declared_asset_type</a> AssetType&gt; [[<span class="na">nodiscard</span>]] <a href="asset-type-registry/asset-type-desc.html">asset_type_desc</a> make_asset_type_desc(
    std::unique_ptr&lt;<a href="asset-loader/asset-loader.html">asset_loader</a>&gt; loader,
    <a href="../core/types.html#symbol-u32">u32</a> version = <span class="mi">1</span>,
    <a href="asset-types.html#symbol-asset-type-flags">asset_type_flags</a> flags = asset_type_flags::NONE);</code></pre></div>

<p>Builds a description from the loader&#x27;s type and the traits name; the id comes from the name.</p>

## Implementation Notes

<!-- doc-content:notes:start -->
`unregister_type` runs in a fixed order. It refuses with `INVALID_STATE` while the `isInUse` hook reports a loaded or
in-flight asset of the type, or a running load that could be decoding it, the same answer `is_in_use(id)` gives the
engine's assets module consumer, which refuses a module unload with `IN_USE` before it unregisters anything. Then
`onUnregistering` runs with the description still registered: the manager frees the type's retired payloads there, the
one exception to `RETIRE_FRAMES`, because their deleter is code of the module that registered the type and that module
may close its binary right after the call. Only then is the description removed under the lock and destroyed outside it,
and `onUnregistered` runs. The sequence is described in [Type identity](../assets.md#22-type-identity) and the hooks in
[`asset_type_registry_hooks`](asset-type-registry/asset-type-registry-hooks.md).
<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->
Lookups anywhere, changes on the main thread. One `std::shared_mutex` guards the description list, the `types()`
view and the id index: `find`, `find_loader`, `find_loader_and_version` and `size()` take it shared and are safe
from any thread at any time, and `register_type` and `unregister_type` (main thread only, asserted) take it
exclusively around the change. A load reads its loader and version through `find_loader_and_version`, under one
lock, so the pair always comes from one registration. `types()` is main thread only (asserted), because no lock
can cover a span after it is returned; `set_hooks` and `is_in_use` are main thread only too. The hooks run outside
the lock. Loads start only on the main thread, so none can start between the in-use check and the removal.
<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="asset_type_desc"></a>
<a id="asset_type_descflags"></a>
<a id="asset_type_descid"></a>
<a id="asset_type_descloader"></a>
<a id="asset_type_descname"></a>
<a id="asset_type_descversion"></a>
<a id="asset_type_registry"></a>
<a id="asset_type_registry_hooks"></a>
<a id="asset_type_registry_hooksbool"></a>
<a id="asset_type_registry_hooksvoid"></a>
<a id="asset_type_registryasset_type_registry"></a>
<a id="asset_type_registryasset_type_registry_1"></a>
<a id="asset_type_registryfind"></a>
<a id="asset_type_registryfind_loader"></a>
<a id="asset_type_registrymhooks"></a>
<a id="asset_type_registrymindexbyid"></a>
<a id="asset_type_registrymtypes"></a>
<a id="asset_type_registrymview"></a>
<a id="asset_type_registryoperator"></a>
<a id="asset_type_registryrebuild_index"></a>
<a id="asset_type_registryregister_type"></a>
<a id="asset_type_registryset_hooks"></a>
<a id="asset_type_registrysize"></a>
<a id="asset_type_registrytypes"></a>
<a id="asset_type_registryunregister_type"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="make_asset_type_desc"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
