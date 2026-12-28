---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# value.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/value.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>The values a UI document&#x27;s members hold and the record of how each change came about. A <code><a href="value/value-view.html">value_view</a></code> is a typed, non-owning view of one value: inline kinds are copied into it; a <code>STRING</code>, a <code>LOCALISED_TEXT</code>, a <code>RECORD</code> and a <code>LIST</code> view bytes someone else owns (the store&#x27;s buffers, the caller&#x27;s) for as long as they live. <code>value_data.h</code> writes and reads the bytes of the last three.</p>

## Structs

| File | Description |
|---|---|
| [`anchor_value`](value/anchor-value.md) | An <code>ANCHOR</code> value: an entity of the game and an offset from it in world units. |
| [`change_cause`](value/change-cause.md) | What started a change, and where. A caller with no place passes the default: <code>INDIRECT</code>, no instance, no node. 8 bytes. |

## Classes

| File | Description |
|---|---|
| [`value_view`](value/value-view.md) | One value of one kind. Inline kinds are copied into the view; the others view their bytes, which must outlive the view (a view the store returns lives until the member&#x27;s next publication or write). A default view is <code>BOOL</code> <code>false</code>. Reading a view as another kind asserts and returns that kind&#x27;s zero value. |

## Enumerations

### `change_cause_flags` {#symbol-change-cause-flags}

```cpp
enum class change_cause_flags : u8 {
    NONE = 0,
    FROM_HOST_BIND = 1 << 0     // written down by a host's TWO_WAY bind; never written back up (18.4)
};
```

Flags of a change&#x27;s cause.

### `change_method` {#symbol-change-method}

```cpp
enum class change_method : u8 {
    DIRECT,     // a player's input through the routing seam; input.inject, ui.invoke and replay included
    SCRIPT,     // Game C#: a write to an exposed member or element, or a call
    INDIRECT,   // the UI itself, because of a change elsewhere; timers, transition ends, lifecycle hooks
    TOOL,       // the editor and the protocol: inspector, sample sets, apply_state, ui.set_property, reload
    RESET       // a profile reset returning a member to its document default
};
```

How a change or an event came about: what events report to their handlers.

### `change_origin` {#symbol-change-origin}

```cpp
enum class change_origin : u8 {
    DEFAULT,        // the document's default, before any write
    BACKEND,        // Game code (C#), staged
    USER,           // a player's input in step 1, staged
    FRONTEND,       // a step-4 reaction, action or binding, written to the published value
    EDITOR,         // the inspector, staged
    AGENT,          // the protocol, staged
    PREVIEW,        // a preview sample set, staged
    APPLY_STATE,    // the protocol's apply_state, staged
    RELOAD,         // a document reload
    RESET           // a profile reset to the document default
};
```

Which writer staged or wrote a value, which decides when it publishes.

### `member_direction` {#symbol-member-direction}

```cpp
enum class member_direction : u8 {
    SHARED,
    INPUT,
    OUTPUT
};
```

Who may write a member. <code>SHARED</code>: backend and frontend; <code>INPUT</code>: the backend, the frontend reads; <code>OUTPUT</code>: the frontend, a backend write fails with <code>READ_ONLY</code>. <code>INPUT</code> and <code>OUTPUT</code> avoid the Windows macros IN and OUT.

### `value_kind` {#symbol-value-kind}

```cpp
enum class value_kind : u8 {
    BOOL,
    INT,                // i32
    FLOAT,              // f32
    ENUM,               // u32, the value's place among the names declared in the contract
    COLOUR,             // linear RGBA, 4 x f32
    STRING,             // UTF-8 bytes, at most MAX_STRING_BYTES
    LOCALISED_TEXT,     // a string-table key and up to four arguments
    ASSET,              // an asset id: image, UI document, audio clip or font
    ID,                 // an opaque u64
    DATETIME,           // i64 milliseconds since 1970-01-01T00:00:00Z
    ANCHOR,             // an entity and an offset
    RECORD,
    LIST,
    DURATION            // i64 milliseconds, signed; appended, so the values above stay what they were
};
```

The kind of a member. The values are stable: the contract hash, the C# facades and the native API name kinds by them.

## Type Aliases

### `inline_value` {#symbol-inline-value}

```cpp
using inline_value = std::array<std::byte, 24>;
```

The storage of an inline value, native <code><a href="../core/types.html#symbol-byte">byte</a></code> order; what the kind does not use is 0.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-DEFAULT_STRING_CAPACITY"></a><code>DEFAULT_STRING_CAPACITY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">256</span></code> | The <code><a href="../core/types.html#symbol-byte">byte</a></code> capacity a <code>STRING</code> member reserves when its contract names no maxBytes. |
| <a id="variable-MAX_STRING_BYTES"></a><code>MAX_STRING_BYTES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">64</span>u * <span class="mi">1024</span>u</code> | The hard ceiling of a <code>STRING</code> value in every configuration: a longer write fails with <code>INVALID_ARGUMENT</code> naming the member. |

## Macros

### `CONJURE_ENUM_FLAGS` {#symbol-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(change_cause_flags)
```

## Functions

### Public

#### `inline_size` {#function-inline-size}

<div class="function-declaration" id="function-inline-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-usize">usize</a> inline_size(
    <a href="value.html#symbol-value-kind">value_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>The bytes a value of an inline kind takes, from 1 (<code>BOOL</code>) to 20 (<code>ANCHOR</code>); 0 for a kind that views bytes.</p>

#### `method_of` {#function-method-of}

<div class="function-declaration" id="function-method-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="value.html#symbol-change-method">change_method</a> method_of(
    <a href="value.html#symbol-change-origin">change_origin</a> origin) <span class="k">noexcept</span>;</code></pre></div>

<p>The method a write of this origin starts with: <code>BACKEND</code> gives <code>SCRIPT</code>, <code>USER</code> gives <code>DIRECT</code>, <code>EDITOR</code>, <code>PREVIEW</code>, <code>APPLY_STATE</code> and <code>RELOAD</code> give <code>TOOL</code>, <code>RESET</code> gives <code>RESET</code>. <code>AGENT</code> gives <code>TOOL</code> (the protocol&#x27;s input commands enter as <code>USER</code>); <code>FRONTEND</code> and <code>DEFAULT</code> give <code>INDIRECT</code>, a <code>FRONTEND</code> writer passing on the cause of the change that triggered it instead.</p>

#### `value_kind_name` {#function-value-kind-name}

<div class="function-declaration" id="function-value-kind-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view value_kind_name(
    <a href="value.html#symbol-value-kind">value_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>The stable upper-case name of a kind (&quot;<code>STRING</code>&quot;), as documents spell it; &quot;&quot; for unknown values.</p>

#### `values_equal` {#function-values-equal}

<div class="function-declaration" id="function-values-equal-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> values_equal(
    <span class="k">const</span> <a href="value/value-view.html">value_view</a> &amp;left,
    <span class="k">const</span> <a href="value/value-view.html">value_view</a> &amp;right) <span class="k">noexcept</span>;</code></pre></div>

<p>Equality under the kinds&#x27; rules: <code>FLOAT</code>, <code>COLOUR</code> and an <code>ANCHOR</code>&#x27;s offset canonicalised bitwise (every NaN is one quiet NaN and -0 is +0 before comparing); <code>STRING</code> by bytes; <code>LOCALISED_TEXT</code> by its key and its arguments in their order, <code>RECORD</code> field by field and <code>LIST</code> row by row, each under its own kind&#x27;s rule; the others bitwise. Values of two kinds are never equal.</p>

#### `views_bytes` {#function-views-bytes}

<div class="function-declaration" id="function-views-bytes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> views_bytes(
    <a href="value.html#symbol-value-kind">value_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>True for the kinds whose views name bytes someone else owns: <code>STRING</code>, <code>LOCALISED_TEXT</code>, <code>RECORD</code>, <code>LIST</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-is-stored-kind"></a>
<a id="function-is-stored-kind-1"></a>
<!-- doc-legacy-anchors:end -->
