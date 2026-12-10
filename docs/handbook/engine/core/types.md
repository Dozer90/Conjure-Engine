---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# types.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/types.h` |
| API ↗ | [Data types](../../../api/core/data-types.md) |

<p>Fundamental type aliases. They live directly in the conjure namespace so every nested module namespace (<code>conjure::ecs</code>, <code><a href="../renderer/renderer/renderer.html">conjure::renderer</a></code>, ...) can use them unqualified.</p>

## Type Aliases

### `byte` {#symbol-byte}

```cpp
using byte = std::byte;
```

### `f32` {#symbol-f32}

```cpp
using f32 = float;
```

### `f64` {#symbol-f64}

```cpp
using f64 = double;
```

### `i16` {#symbol-i16}

```cpp
using i16 = std::int16_t;
```

### `i32` {#symbol-i32}

```cpp
using i32 = std::int32_t;
```

### `i64` {#symbol-i64}

```cpp
using i64 = std::int64_t;
```

### `i8` {#symbol-i8}

```cpp
using i8 = std::int8_t;
```

### `isize` {#symbol-isize}

```cpp
using isize = std::ptrdiff_t;
```

### `u16` {#symbol-u16}

```cpp
using u16 = std::uint16_t;
```

### `u32` {#symbol-u32}

```cpp
using u32 = std::uint32_t;
```

### `u64` {#symbol-u64}

```cpp
using u64 = std::uint64_t;
```

### `u8` {#symbol-u8}

```cpp
using u8 = std::uint8_t;
```

### `usize` {#symbol-usize}

```cpp
using usize = std::size_t;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-CACHE_LINE_SIZE"></a><code>CACHE_LINE_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">64</span></code> |  |
| <a id="variable-GIB"></a><code>GIB</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">1024</span> * MIB</code> |  |
| <a id="variable-KIB"></a><code>KIB</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">1024</span></code> |  |
| <a id="variable-MIB"></a><code>MIB</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">1024</span> * KIB</code> |  |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="byte"></a>
<a id="cache_line_size"></a>
<a id="classes"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="f32"></a>
<a id="f64"></a>
<a id="functions"></a>
<a id="gib"></a>
<a id="i16"></a>
<a id="i32"></a>
<a id="i64"></a>
<a id="i8"></a>
<a id="internals-and-algorithms"></a>
<a id="isize"></a>
<a id="kib"></a>
<a id="mib"></a>
<a id="other-declarations"></a>
<a id="structs"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="u16"></a>
<a id="u32"></a>
<a id="u64"></a>
<a id="u8"></a>
<a id="usize"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
