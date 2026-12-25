---
kind: struct
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_ref.h](../asset-ref.md)

# conjure::core::reflect::reflect_kind_override<conjure::assets::asset_ref<AssetType>>
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_ref.h` |
| Source File Path | `engine/src/assets/asset_ref.cpp` |
| C++ guides | [Assets](../guides/index.md), [Referencing and loading assets](../guides/referencing-and-loading.md) |

## Syntax

```cpp
template <typename AssetType> struct conjure::core::reflect::reflect_kind_override<conjure::assets::asset_ref<AssetType>>
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ASSET_TYPE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><a href="../asset-types.html">conjure::<wbr>assets::<wbr>asset_<wbr>type_<wbr>traits</a>&lt;<wbr>Asset<wbr>Type&gt;::<wbr>NAME</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">KIND</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/reflect/field-info.html#symbol-reflect-field-kind">conjure::<wbr>core::<wbr>reflect::<wbr>field_<wbr>kind</a></code></td><td><code class="signature">conjure::<wbr>core::<wbr>reflect::<wbr>field_<wbr>kind::<wbr>ASSET_<wbr>REF</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature">conjure::<wbr>assets::<wbr>ASSET_<wbr>REF_<wbr>TYPE_<wbr>NAME</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="functions"></a>
<!-- doc-legacy-anchors:end -->
