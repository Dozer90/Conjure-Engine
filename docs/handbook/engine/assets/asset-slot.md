---
kind: header
---

[Engine](../../engine.md) → [Assets](../assets.md)

# asset_slot.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/assets/asset_slot.h` |
| C++ guides | [Referencing and loading assets](guides/referencing-and-loading.md) |

<p>Lock-free view of one asset&#x27;s residency. Read-only outside the assets module. Only the main thread can read raw type and object together. Use <code><a href="asset-ref/asset-ref.html">asset_ref</a>&lt;T&gt;</code>::<code>get()</code> for a typed read that can race a change of importer.</p>

## Structs

| File | Description |
|---|---|
| [`asset_slot`](asset-slot/asset-slot.md) | Lock-free view of one asset&#x27;s residency. Read-only outside the assets module. Only the main thread can read raw type and object together. Use <code><a href="asset-ref/asset-ref.html">asset_ref</a>&lt;T&gt;</code>::<code>get()</code> for a typed read that can race a change of importer. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="asset_slot"></a>
<a id="asset_slotid"></a>
<a id="asset_slotindex"></a>
<a id="asset_slotobject"></a>
<a id="asset_slotstate"></a>
<a id="asset_slotstrongrefs"></a>
<a id="asset_slottype"></a>
<a id="asset_slotversion"></a>
<a id="classes"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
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
