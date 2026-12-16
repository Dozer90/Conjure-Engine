---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# register.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/register.h` |
| C++ guides | N/A |

<p>What the text module registers with the asset system.</p>

## Forward Declarations

### `asset_type_registry` {#symbol-asset-type-registry}

```cpp
class asset_type_registry;
```

### `importer_registry` {#symbol-importer-registry}

```cpp
class importer_registry;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-FONT_FILE_IMPORTER_ID"></a><code>FONT_FILE_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>file_<wbr>importer"</span></code> |  |
| <a id="variable-FONT_FILE_TYPE_NAME"></a><code>FONT_FILE_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_file"</span></code> |  |
| <a id="variable-FONT_IMPORTER_ID"></a><code>FONT_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>importer"</span></code> | The importers&#x27; ids: .<code>font.json</code> documents, and the .ttf files and licence texts they name. |
| <a id="variable-FONT_LICENCE_IMPORTER_ID"></a><code>FONT_LICENCE_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>licence_<wbr>importer"</span></code> |  |
| <a id="variable-FONT_LICENCE_TYPE_NAME"></a><code>FONT_LICENCE_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>licence"</span></code> |  |
| <a id="variable-FONT_TYPE_NAME"></a><code>FONT_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font"</span></code> | The asset types the module registers: the font document&#x27;s cooked family, the font files and the licence texts a document names. |
| <a id="variable-FREETYPE_COMPONENT"></a><code>FREETYPE_COMPONENT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"freetype"</span></code> | The runtime component a <code>DYNAMIC</code> font needs in an export (12.1.15). |

## Functions

### Public

#### `register_asset_types` {#function-register-asset-types}

<div class="function-declaration" id="function-register-asset-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_asset_types(
    <a href="../assets/asset-type-registry/asset-type-registry.html">assets::asset_type_registry</a> &amp;types,
    <a href="../assets/asset-importer/importer-registry.html">assets::importer_registry</a> &amp;importers);</code></pre></div>

<p>Registers the three types and their importers. Main thread, from the assets subsystem&#x27;s startup. Errors are those of the two registries (<code>TYPE_DUPLICATE</code>, <code>ALREADY_EXISTS</code>, ...).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
