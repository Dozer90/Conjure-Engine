---
kind: struct
---

[Engine](../../../engine.md) → [Core](../../core.md) → [log.h](../log.md)

# std::formatter<conjure::core::log_label>
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `std` |
| Include File Path | `engine/include/conjure/core/log.h` |
| Source File Path | `engine/src/core/foundation/log.cpp` |
| C++ guides | [Errors and results](../guides/errors-and-results.md), [Logging and assertions](../guides/logging-and-assertions.md) |

## Syntax

```cpp
template <> struct std::formatter<conjure::core::log_label> : std::formatter<std::string_view>
```

## Inheritance Hierarchy


`std::formatter<std::string_view>` → `std::formatter<conjure::core::log_label>`







## Functions

### Public

#### `format` {#function-format}

<div class="function-declaration" id="function-format-1"><pre><code><span class="k">auto</span> format(
    <span class="k">const</span> <a href="log-label.html">conjure::core::log_label</a> &amp;label,
    std::format_context &amp;context) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
