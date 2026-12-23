---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# scene_assets.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/scene_assets.h` |
| C++ guides | N/A |

<p>The assets the scene being edited refers to (#390). A reference in a component is weak, and binding it never loads: what a scene file names is loaded and held by the scene&#x27;s load batch, but what an edit adds afterwards nobody asks for. The scene says which assets it bound (<code>scene::on_assets_bound</code>), and this object requests the load of each and holds a handle on it. Nothing waits for a load: the asset shows once it has landed.</p>

## Structs

| File | Description |
|---|---|
| [`scene_assets::held_asset`](scene-assets/scene-assets-held-asset.md) |  |

## Classes

| File | Description |
|---|---|
| [`scene_assets`](scene-assets/scene-assets.md) |  |

## Forward Declarations

### `asset_database` {#symbol-asset-database}

```cpp
class asset_database;
```

### `asset_manager` {#symbol-asset-manager}

```cpp
class asset_manager;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
