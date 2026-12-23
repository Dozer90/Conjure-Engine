---
kind: struct
---

[Engine](../../../engine.md) → [Platform](../../platform.md) → [file_picker.h](../file-picker.md)

# file_picker_request
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::platform` |
| Include File Path | `engine/include/conjure/platform/file_picker.h` |
| Source File Path | `engine/src/platform/file_picker.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
struct file_picker_request
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">filters</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="file-picker-filter.html">file_<wbr>picker_<wbr>filter</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">folder</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">kind</code></td><td><code class="signature"><a href="../file-picker.html#symbol-file-picker-kind">file_picker_kind</a></code></td><td><code class="signature">file_<wbr>picker_<wbr>kind::<wbr>OPEN_<wbr>FILE</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
