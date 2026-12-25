---
kind: struct
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_database.h](../asset-database.md)

# asset_mount
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_database.h` |
| Source File Path | `engine/src/assets/asset_database.cpp` |
| C++ guides | [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md) |

## Syntax

```cpp
struct asset_mount
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">fileSystem</code></td><td><code class="signature"><a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">pathAccess</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><a href="../asset-database.html#symbol-meta-access">meta_<wbr>access</a>(std::<wbr>string_<wbr>view)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">readOnly</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rootPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `access_for` {#function-access-for}

<div class="function-declaration" id="function-access-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-database.html#symbol-meta-access">meta_access</a> access_for(
    std::string_view relativePath) <span class="k">const</span>;</code></pre></div>

<p>Access for a source relative to this mount. A read-only mount always reserves its ids.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="destructors"></a>
<!-- doc-legacy-anchors:end -->
