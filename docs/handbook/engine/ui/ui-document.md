---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# ui_document.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/ui_document.h` |
| C++ guides | [Documents and registries](guides/documents-and-registries.md), [UI](guides/index.md), [Running the game UI](guides/running-game-ui.md) |

<p>A compiled UI document: its contract, the store layout of its members and its text nodes.</p>

## Structs

| File | Description |
|---|---|
| [`text_node`](ui-document/text-node.md) | One text-drawing node of a document, for the font-use analysis of an export. |

## Classes

| File | Description |
|---|---|
| [`ui_document`](ui-document/ui-document.md) | A compiled UI document: its contract, the store layout of its members and its text nodes. |

## Enumerations

### `text_family_source` {#symbol-text-family-source}

```cpp
enum class text_family_source : u8 {
    NONE,
    LITERAL,
    BOUND
};
```

Where a text-drawing node&#x27;s font family comes from (12.8): none of its own (the context&#x27;s default family), a family it names, or a binding, whose value may name none, which draws in the default family.

## Type Aliases

### `ui_source_reader` {#symbol-ui-source-reader}

```cpp
using ui_source_reader = std::function<core::result<std::string>(std::string_view path)>;
```

Reads the source text of the document at an asset path, for a widget that extends it.

## Forward Declarations

### `detail::ui_program` {#symbol-detail-ui-program}

```cpp
struct ui_program;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-UI_DOCUMENT_EXTENSION"></a><code>UI_DOCUMENT_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".ui.json"</span></code> |  |
| <a id="variable-UI_DOCUMENT_FORMAT"></a><code>UI_DOCUMENT_FORMAT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui"</span></code> | The &quot;format&quot; a UI document declares, its schema version and its file extension. |
| <a id="variable-UI_DOCUMENT_VERSION"></a><code>UI_DOCUMENT_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> |  |

## Macros

### `CONJURE_DECLARE_ASSET_TYPE` {#symbol-conjure-declare-asset-type}

```cpp
CONJURE_DECLARE_ASSET_TYPE(conjure::ui::ui_document, "conjure.ui.document")
```

## Functions

### Public

#### `document_asset_pointers` {#function-document-asset-pointers}

<div class="function-declaration" id="function-document-asset-pointers-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;std::string&gt;&gt; document_asset_pointers(
    std::string_view text,
    std::string_view file,
    <span class="k">const</span> <a href="ui-document.html#symbol-ui-source-reader">ui_source_reader</a> &amp;bases = {},
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(std::string_view path, std::string_view source)&gt; &amp;inherited = {},
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(std::string_view pointer)&gt; &amp;required = {});</code></pre></div>

<p>JSON pointers to asset literals in this file, including bindings, defaults, and its direct base widget. The reader resolves inheritance so moves leave captions and other files alone. If supplied, inherited receives each inherited path and the source file that stores it. required receives the local pointers to widget paths that can be replaced but cannot be cleared.</p>

#### `parse_ui_contract` {#function-parse-ui-contract}

<div class="function-declaration" id="function-parse-ui-contract-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="contract/contract.html">contract</a>&gt; parse_ui_contract(
    std::string_view text,
    std::string_view file,
    std::vector&lt;<a href="ui-registry/ui-diagnostic.html">ui_diagnostic</a>&gt; &amp;diagnostics,
    <span class="k">const</span> <a href="../assets/asset-importer.html#symbol-asset-path-resolver">assets::asset_path_resolver</a> &amp;resolver = {},
    <span class="k">const</span> <a href="ui-document.html#symbol-ui-source-reader">ui_source_reader</a> &amp;bases = {});</code></pre></div>

<p>Reads only a document&#x27;s contract from its source text, for the C# facade generator. <code>diagnostics</code> is cleared, then gets every problem of the document, each naming <code>file</code>; any problem fails with <code>DOCUMENT_INVALID</code>, one line per problem. Supplying the project&#x27;s resolver also checks every asset path as at import. A widget that extends another has the whole contract, including inherited members. Its bases are read through <code>bases</code>, without which it is refused.</p>

#### `read_text_nodes` {#function-read-text-nodes}

<div class="function-declaration" id="function-read-text-nodes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="ui-document/text-node.html">text_node</a>&gt;&gt; read_text_nodes(
    std::span&lt;<span class="k">const</span> std::byte&gt; payload);</code></pre></div>

<p>The text nodes of a cooked document, without loading it (an export&#x27;s font-use analysis reads cooked blobs). Fails like <code>ui_document::from_payload</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
