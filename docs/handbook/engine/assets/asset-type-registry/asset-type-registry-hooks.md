---
kind: struct
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_type_registry.h](../asset-type-registry.md)

# asset_type_registry_hooks
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_type_registry.h` |
| Source File Path | `engine/src/assets/asset_type_registry.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md), [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md), [Referencing and loading assets](../guides/referencing-and-loading.md) |

## Syntax

```cpp
struct asset_type_registry_hooks
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">isInUse</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(asset_<wbr>type_<wbr>id)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">onRegistered</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(<span class="k">const</span> <a href="asset-type-desc.html">asset_<wbr>type_<wbr>desc</a> &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">on<wbr>Unregistered</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(asset_<wbr>type_<wbr>id)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">on<wbr>Unregistering</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(asset_<wbr>type_<wbr>id)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Implementation Notes

<!-- doc-content:notes:start -->
The four members are callbacks, not functions. The registry calls each one on the main thread and outside its
lock, so a hook may look types up.

| Member | Called | What `asset_manager` installs |
|---|---|---|
| `isInUse` | by `unregister_type` before anything changes, and by `asset_type_registry::is_in_use` | true while a slot of the type is `LOADED` or in flight, or a running job could be decoding the type (the type it was scheduled with, a type waiting for it to end, or an untyped job's type); retired payloads do not count |
| `onRegistered` | after `register_type` has added the description | creates the fallback of a `PINNED_FALLBACK` type |
| `onUnregistering` | by `unregister_type` once `isInUse` has said no, with the description still registered | `release_retired(type)`: frees the type's retired payloads at once instead of after `RETIRE_FRAMES`, while the module whose code destroys them is still loaded |
| `onUnregistered` | after the description has been removed and destroyed | drops the type's fallback |

A removal that `isInUse` refuses calls neither `onUnregistering` nor `onUnregistered`. Why retired payloads are
freed early is explained in [Publish, retire and collect](../../assets.md#publish-retire-and-collect).
<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<a id="function-bool"></a>
<a id="function-bool-1"></a>
<a id="function-void"></a>
<a id="function-void-1"></a>
<a id="function-void-2"></a>
<a id="function-void-3"></a>
<a id="functions"></a>
<a id="public"></a>
<!-- doc-legacy-anchors:end -->
