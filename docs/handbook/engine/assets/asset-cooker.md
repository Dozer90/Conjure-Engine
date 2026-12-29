---
kind: header
---

[Engine](../../engine.md) → [Assets](../assets.md)

# asset_cooker.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/assets/asset_cooker.h` |
| C++ guides | [Cooking, caches and packs](guides/cooking-and-packs.md), [Assets](guides/index.md) |

<p>Produces the export pack from the database and the cache. Main thread.</p>

## Structs

| File | Description |
|---|---|
| [`cook_control`](asset-cooker/cook-control.md) | A host can drain the cook inline, or run a captured cook on a worker. progress returns <code>false</code> to stop. On a worker, main runs the indexed operations on the host thread before returning. It may spread them over frames. False means the host has stopped and no operation is still running. |
| [`cook_failure`](asset-cooker/cook-failure.md) |  |
| [`cook_report`](asset-cooker/cook-report.md) |  |
| [`cook_runtime_component`](asset-cooker/cook-runtime-component.md) | A runtime-loaded component a cooked member needs (its type&#x27;s export inspector named it), with the first member, in uuid order, that needed it. |
| [`cook_settings`](asset-cooker/cook-settings.md) |  |

## Classes

| File | Description |
|---|---|
| [`asset_cooker`](asset-cooker/asset-cooker.md) | Produces the export pack from the database and the cache. Main thread. |
| [`cook_snapshot`](asset-cooker/cook-snapshot.md) | A private database for a windowed export. Construct on main and keep the project open until destruction. A single worker can scan and cook it while the editor keeps using the live database. Only the scan&#x27;s still-current metadata additions reach the source tree, on main. |

## Enumerations

### `cook_part` {#symbol-cook-part}

```cpp
enum class cook_part : u8 {
    SCANNING,
    IMPORTING,
    FINDING,
    READING,
    INSPECTING,
    PACKING,
    WRITING,
    METADATA
};
```

The unit of a cook progress count. <code>WRITING</code> counts bytes, the others count files or members.

## Type Aliases

### `cook_extend_roots` {#symbol-cook-extend-roots}

```cpp
using cook_extend_roots = std::function<core::result<std::vector<asset_id>>(std::span<const asset_id> closure)>;
```

Called with a stable closure (nothing left to import, in uuid order); returns more roots, or none. The cook adds the new ones and computes the closure again until the callback returns nothing new. An error fails the cook with that error and writes nothing (an export refusing content it cannot ship). Main thread.

## Forward Declarations

### `cook_snapshot::state` {#symbol-cook-snapshot-state}

```cpp
struct state;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="asset_cooker"></a>
<a id="asset_cookerasset_cooker"></a>
<a id="asset_cookerasset_cooker_1"></a>
<a id="asset_cookercook"></a>
<a id="asset_cookerlast_report"></a>
<a id="asset_cookermcache"></a>
<a id="asset_cookermdatabase"></a>
<a id="asset_cookermfilesystem"></a>
<a id="asset_cookermjobs"></a>
<a id="asset_cookermlastreport"></a>
<a id="asset_cookeroperator"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="cook_failure"></a>
<a id="cook_failureassetpath"></a>
<a id="cook_failureid"></a>
<a id="cook_failuremessage"></a>
<a id="cook_report"></a>
<a id="cook_reportassetcount"></a>
<a id="cook_reportcontenthash"></a>
<a id="cook_reportduplicatesremoved"></a>
<a id="cook_reportfailures"></a>
<a id="cook_reportpackbytes"></a>
<a id="cook_reportwarnings"></a>
<a id="cook_settings"></a>
<a id="cook_settingsalwaysinclude"></a>
<a id="cook_settingsincludeall"></a>
<a id="cook_settingsoutputdirectory"></a>
<a id="cook_settingsplatform"></a>
<a id="cook_settingsroots"></a>
<a id="cook_settingswritemanifest"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
