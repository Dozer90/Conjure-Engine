---
kind: struct
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_database.h](../asset-database.md)

# asset_database::folder_lookup
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_database.h` |
| Source File Path | `engine/src/assets/asset_database.cpp` |
| C++ guides | [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md) |

## Syntax

```cpp
struct folder_lookup
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">byPath</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="k">const</span> <a href="asset-database-folder-records.html">folder_<wbr>records</a> *&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> *find(
    std::string_view path) <span class="k">const</span>;</code></pre></div>

#### `holder_of` {#function-holder-of}

<div class="function-declaration" id="function-holder-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> *holder_of(
    <span class="k">const</span> <a href="asset-record.html">asset_record</a> &amp;record) <span class="k">const</span>;</code></pre></div>

#### `holds` {#function-holds}

<div class="function-declaration" id="function-holds-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> holds(
    <span class="k">const</span> <a href="asset-record.html">asset_record</a> &amp;record) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
