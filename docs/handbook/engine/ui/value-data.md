---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# value_data.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/value_data.h` |
| C++ guides | [Store and values](guides/store-and-values.md) |

<p>The bytes a <code>LOCALISED_TEXT</code>, a <code>RECORD</code> and a <code>LIST</code> value view: how Game code and the documents write them, how the frontend reads them, and the check that one fits its member&#x27;s type. Native <code><a href="../core/types.html#symbol-byte">byte</a></code> order, nothing aligned:</p>

## Structs

| File | Description |
|---|---|
| [`field_type`](value-data/field-type.md) | The type of one field of a record. |
| [`record_type`](value-data/record-type.md) | The type of a <code>RECORD</code> member and of a <code>LIST</code>&#x27;s rows: its fields in declaration order. |

## Classes

| File | Description |
|---|---|
| [`field_reader`](value-data/field-reader.md) | Reads the fields of a text or a record one after another. |
| [`list_view`](value-data/list-view.md) | The rows of a <code>LIST</code> value. |
| [`list_writer`](value-data/list-writer.md) | Writes a <code>LIST</code> value row by row. It keeps its room, so a list written every frame allocates nothing once warm. |

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-MAX_ENCODED_BYTES"></a><code>MAX_ENCODED_BYTES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">64</span>u * <span class="mi">1024</span>u * <span class="mi">1024</span>u</code> | The most bytes a <code>LOCALISED_TEXT</code>, a <code>RECORD</code> or a <code>LIST</code> value takes, 64 MiB. |
| <a id="variable-MAX_LIST_ROWS"></a><code>MAX_LIST_ROWS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">65536</span></code> | The most rows a <code>LIST</code> holds in every configuration. |

## Functions

### Public

#### `append_field` {#function-append-field}

<div class="function-declaration" id="function-append-field-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> append_field(
    std::string &amp;out,
    <span class="k">const</span> <a href="value/value-view.html">value_view</a> &amp;value);</code></pre></div>

<p>Appends a value as a field to a text or a record. An <code>ANCHOR</code>, a <code>RECORD</code> or a <code>LIST</code> is no field: it asserts and appends nothing.</p>

#### `check_value` {#function-check-value}

<div class="function-declaration" id="function-check-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_value(
    <span class="k">const</span> <a href="value/value-view.html">value_view</a> &amp;value,
    <a href="../core/types.html#symbol-u32">u32</a> enumValues,
    <span class="k">const</span> <a href="value-data/record-type.html">record_type</a> *record);</code></pre></div>

<p>Whether a value fits its type beyond its kind: a <code>STRING</code> its limit, an <code>ENUM</code> <code>enumValues</code>, a <code>DATETIME</code> the years 0001 to 9999, a <code>DURATION</code> what a C# TimeSpan holds, a <code>LOCALISED_TEXT</code> its key and its arguments (at most four, each named once, <code>INT</code>, <code>FLOAT</code>, <code>STRING</code>, <code>DATETIME</code> or <code>DURATION</code>), and a <code>RECORD</code> or each row of a <code>LIST</code> the fields of <code>record</code> (<code>nullptr</code> is a record with no fields). Fails with <code>INVALID_ARGUMENT</code> saying what is wrong.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
