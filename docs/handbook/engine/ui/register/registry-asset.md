---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [register.h](../register.md)

# registry_asset
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/register.h` |
| Source File Path | `engine/src/ui/register.cpp` |
| C++ guides | [Documents and registries](../guides/documents-and-registries.md), [UI](../guides/index.md) |

## Syntax

```cpp
struct CONJURE_API registry_asset
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">instances</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="registry-instance.html">registry_<wbr>instance</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">startScreen</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="registry-instance.html">registry_instance</a> *find(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The registration of that name, or <code>nullptr</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
