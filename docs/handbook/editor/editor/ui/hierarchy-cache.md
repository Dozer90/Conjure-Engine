---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# hierarchy_cache.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/hierarchy_cache.h` |
| API ↗ | [The editor](../../../../api/editor/index.md), [The workspace UI](../../../../api/editor/workspace-ui.md) |

<p>The hierarchy panel&#x27;s flat row list: one pre-order walk per structural change, expansion state (by scene guid) and name filter, drawn with a list clipper so 10,000 entities cost <code>O(visible rows)</code>. Each row knows its parent&#x27;s row (where the tree&#x27;s Left key goes) and its entity&#x27;s child count. Names, enabled state, prefab-instance state and the selection, which change without a structural change, are refreshed for the visible rows only (<code>refresh_labels</code>), so no frame&#x27;s work grows with the rows outside the view (the hierarchy under 0.15 ms at any entity count). During play the rows also carry the play-mode markers: <code>PINNED</code> for an entity a pin names (with how many <code>FIELD</code> and <code>COMPONENT</code> pins, and whether an <code>ENTITY</code> pin keeps it whole), <code>TOUCHED</code> for one an editor command changed, and <code>UNPINNED_CHANGE</code> for a touched one with a logged change no pin keeps (<code>persist_covers</code>; an ancestor&#x27;s children pin keeps its whole subtree). The rows are rebuilt when <code>play_controller::marker_version()</code> or the edit log&#x27;s <code>places_version()</code> moves, never for a repeat of a place already logged, and the hierarchy never diffs the scene for them: a change the game made without a command marks nothing.</p>

## Structs

| File | Description |
|---|---|
| [`ui::hierarchy_row`](hierarchy-cache/ui-hierarchy-row.md) |  |

## Classes

| File | Description |
|---|---|
| [`ui::hierarchy_cache`](hierarchy-cache/ui-hierarchy-cache.md) |  |

## Enumerations

### `ui::hierarchy_row_flags` {#symbol-ui-hierarchy-row-flags}

```cpp
enum class hierarchy_row_flags : u16 {
    NONE = 0,
    HAS_CHILDREN = 1 << 0,
    EXPANDED = 1 << 1,
    SELECTED = 1 << 2,
    PREFAB_INSTANCE = 1 << 3,
    DISABLED = 1 << 4,
    PINNED = 1 << 5,                // a pin of the play session names the entity
    TOUCHED = 1 << 6,               // an editor command changed the entity during the play session
    PINNED_WHOLE = 1 << 7,          // an ENTITY pin names the entity: it is kept whole
    PINNED_WITH_CHILDREN = 1 << 8,  // an ENTITY pin keeps its children too
    UNPINNED_CHANGE = 1 << 9        // TOUCHED, and some logged change of the entity is kept by no pin (the dot)
};
```

## Forward Declarations

### `play_controller` {#symbol-play-controller}

```cpp
class play_controller;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-ui::NO_HIERARCHY_PARENT"></a><code>ui::NO_HIERARCHY_PARENT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature">~static_cast&lt;<a href="../../../engine/core/types.html#symbol-u32">u32</a>&gt;(<span class="mi">0</span>)</code> | The parent row of a row at the top of the tree: none. |

## Macros

### `ui::CONJURE_ENUM_FLAGS` {#symbol-ui-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(hierarchy_row_flags)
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
<a id="conjure_enum_flags"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="hierarchy_cache"></a>
<a id="hierarchy_cachecompute_matches"></a>
<a id="hierarchy_cachefilter"></a>
<a id="hierarchy_cachehierarchy_cache"></a>
<a id="hierarchy_cachehierarchy_cache_1"></a>
<a id="hierarchy_cacheinvalidate"></a>
<a id="hierarchy_cacheis_expanded"></a>
<a id="hierarchy_cachemdirty"></a>
<a id="hierarchy_cachemexpanded"></a>
<a id="hierarchy_cachemfilter"></a>
<a id="hierarchy_cachemmatches"></a>
<a id="hierarchy_cachemrebuilds"></a>
<a id="hierarchy_cachemrows"></a>
<a id="hierarchy_cachemstructureversion"></a>
<a id="hierarchy_cacheoperator"></a>
<a id="hierarchy_cacherebuild"></a>
<a id="hierarchy_cacherebuild_count"></a>
<a id="hierarchy_cacherefresh_if_dirty"></a>
<a id="hierarchy_cacherefresh_labels"></a>
<a id="hierarchy_cachereveal"></a>
<a id="hierarchy_cacherows"></a>
<a id="hierarchy_cacheset_expanded"></a>
<a id="hierarchy_cacheset_filter"></a>
<a id="hierarchy_cachestructure_version"></a>
<a id="hierarchy_cachesubtree_matches"></a>
<a id="hierarchy_row"></a>
<a id="hierarchy_row_flags"></a>
<a id="hierarchy_row_flagsdisabled"></a>
<a id="hierarchy_row_flagsexpanded"></a>
<a id="hierarchy_row_flagshas_children"></a>
<a id="hierarchy_row_flagsnone"></a>
<a id="hierarchy_row_flagsprefab_instance"></a>
<a id="hierarchy_row_flagsselected"></a>
<a id="hierarchy_rowdepth"></a>
<a id="hierarchy_rowentity"></a>
<a id="hierarchy_rowflags"></a>
<a id="hierarchy_rownameid"></a>
<a id="hierarchy_rowpadding"></a>
<a id="internals-and-algorithms"></a>
<a id="other-declarations"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiconjure_enum_flags"></a>
<a id="uihierarchy_cache"></a>
<a id="uihierarchy_cachecompute_matches"></a>
<a id="uihierarchy_cachefilter"></a>
<a id="uihierarchy_cachehierarchy_cache"></a>
<a id="uihierarchy_cachehierarchy_cache_1"></a>
<a id="uihierarchy_cacheinvalidate"></a>
<a id="uihierarchy_cacheis_expanded"></a>
<a id="uihierarchy_cachemdirty"></a>
<a id="uihierarchy_cachemexpanded"></a>
<a id="uihierarchy_cachemfilter"></a>
<a id="uihierarchy_cachemmatches"></a>
<a id="uihierarchy_cachemrebuilds"></a>
<a id="uihierarchy_cachemrows"></a>
<a id="uihierarchy_cachemstructureversion"></a>
<a id="uihierarchy_cacheoperator"></a>
<a id="uihierarchy_cacherebuild"></a>
<a id="uihierarchy_cacherebuild_count"></a>
<a id="uihierarchy_cacherefresh_if_dirty"></a>
<a id="uihierarchy_cacherefresh_labels"></a>
<a id="uihierarchy_cachereveal"></a>
<a id="uihierarchy_cacherows"></a>
<a id="uihierarchy_cacheset_expanded"></a>
<a id="uihierarchy_cacheset_filter"></a>
<a id="uihierarchy_cachestructure_version"></a>
<a id="uihierarchy_cachesubtree_matches"></a>
<a id="uihierarchy_row"></a>
<a id="uihierarchy_row_flags"></a>
<a id="uihierarchy_row_flagsdisabled"></a>
<a id="uihierarchy_row_flagsexpanded"></a>
<a id="uihierarchy_row_flagshas_children"></a>
<a id="uihierarchy_row_flagsnone"></a>
<a id="uihierarchy_row_flagsprefab_instance"></a>
<a id="uihierarchy_row_flagsselected"></a>
<a id="uihierarchy_rowdepth"></a>
<a id="uihierarchy_rowentity"></a>
<a id="uihierarchy_rowflags"></a>
<a id="uihierarchy_rownameid"></a>
<a id="uihierarchy_rowpadding"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
