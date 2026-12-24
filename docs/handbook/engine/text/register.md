---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# register.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/register.h` |
| C++ guides | [Fonts and import](guides/fonts-and-import.md), [The FreeType rasteriser](guides/freetype-rasteriser.md), [Text](guides/index.md) |

<p>What the text module registers with the asset system.</p>

## Forward Declarations

### `asset_type_registry` {#symbol-asset-type-registry}

```cpp
class asset_type_registry;
```

### `dynamic_library` {#symbol-dynamic-library}

```cpp
class dynamic_library;
```

### `importer_registry` {#symbol-importer-registry}

```cpp
class importer_registry;
```

### `jobs::job_system` {#symbol-jobs-job-system}

```cpp
class job_system;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-FONT_FILE_IMPORTER_ID"></a><code>FONT_FILE_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>file_<wbr>importer"</span></code> |  |
| <a id="variable-FONT_FILE_TYPE_NAME"></a><code>FONT_FILE_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_file"</span></code> |  |
| <a id="variable-FONT_IMPORTER_ID"></a><code>FONT_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>importer"</span></code> | The importers&#x27; ids: .<code>font.json</code> documents, and the .ttf and .otf files and licence texts they name. |
| <a id="variable-FONT_LICENCE_IMPORTER_ID"></a><code>FONT_LICENCE_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>licence_<wbr>importer"</span></code> |  |
| <a id="variable-FONT_LICENCE_TYPE_NAME"></a><code>FONT_LICENCE_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font_<wbr>licence"</span></code> |  |
| <a id="variable-FONT_TYPE_NAME"></a><code>FONT_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.text.font"</span></code> | The asset types the module registers: the font document&#x27;s cooked family, the font files and the licence texts a document names. |
| <a id="variable-FREETYPE_COMPONENT"></a><code>FREETYPE_COMPONENT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"freetype"</span></code> | The runtime component a <code>DYNAMIC</code> font needs in an export. |

## Functions

### Public

#### `install_freetype_component` {#function-install-freetype-component}

<div class="function-declaration" id="function-install-freetype-component-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; install_freetype_component(
    <span class="k">const</span> <a href="../core/dynamic-library/dynamic-library.html">core::dynamic_library</a> &amp;library);</code></pre></div>

<p>Installs the <code>conjure_freetype</code> component as the process&#x27;s glyph rasteriser: reads its entry points, checks its identity and replaces any rasteriser installed before. A library whose interface version, interface hash or FreeType version differs from the engine&#x27;s, or that lacks the component&#x27;s entry points, is refused with <code>FONT_RASTERISER_MISMATCH</code>, the message naming both identities; an unloaded library is <code>INVALID_ARGUMENT</code>, and a matching component that cannot start its rasteriser is <code>OUT_OF_MEMORY</code>. A refusal leaves the installed rasteriser as it was. The library must stay loaded until <code><a href="#function-uninstall-glyph-rasteriser-1">uninstall_glyph_rasteriser</a>()</code>. Main thread, between frames; called by the engine&#x27;s startup when it loads the component.</p>

#### `register_asset_types` {#function-register-asset-types}

<div class="function-declaration" id="function-register-asset-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_asset_types(
    <a href="../assets/asset-type-registry/asset-type-registry.html">assets::asset_type_registry</a> &amp;types,
    <a href="../assets/asset-importer/importer-registry.html">assets::importer_registry</a> &amp;importers,
    <a href="../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs = nullptr);</code></pre></div>

<p>Registers the three types and their importers. Main thread, from the assets subsystem&#x27;s startup. A <code>RASTER</code> or <code>SDF</code> font is baked on <code>jobs</code>, which must outlive the importers; without it, on the importing thread alone. Errors are those of the two registries (<code>TYPE_DUPLICATE</code>, <code>ALREADY_EXISTS</code>, ...).</p>

#### `uninstall_glyph_rasteriser` {#function-uninstall-glyph-rasteriser}

<div class="function-declaration" id="function-uninstall-glyph-rasteriser-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> uninstall_glyph_rasteriser() <span class="k">noexcept</span>;</code></pre></div>

<p>Removes the installed rasteriser; <code>DYNAMIC</code> text then draws nothing until one is installed again. A glyph pool keeps the rasteriser it picked up, with its contexts and faces, until its next <code>begin_frame()</code> or its destruction, so the engine&#x27;s shutdown destroys the UI&#x27;s pool, then calls this, then unloads the component&#x27;s library: no rasteriser code outlives its library. Main thread.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
