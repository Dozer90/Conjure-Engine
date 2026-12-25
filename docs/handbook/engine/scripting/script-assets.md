---
kind: header
---

[Engine](../../engine.md) → [Scripting](../scripting.md)

# script_assets.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/scripting/script_assets.h` |
| C++ guides | [Scripting](guides/index.md) |

<p>A project&#x27;s C# files as assets (#424).</p>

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
| <a id="variable-SCRIPT_SOURCE_EXTENSION"></a><code>SCRIPT_SOURCE_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".cs"</span></code> | The extension of a script, matched in any letter case. |
| <a id="variable-SCRIPT_SOURCE_IMPORTER_ID"></a><code>SCRIPT_SOURCE_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.scripting.script_<wbr>source_<wbr>importer"</span></code> |  |
| <a id="variable-SCRIPT_SOURCE_TYPE_NAME"></a><code>SCRIPT_SOURCE_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.scripting.script_<wbr>source"</span></code> | The asset type of a .cs file, and its importer&#x27;s id. |

## Functions

### Public

#### `register_asset_types` {#function-register-asset-types}

<div class="function-declaration" id="function-register-asset-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_asset_types(
    <a href="../assets/asset-type-registry/asset-type-registry.html">assets::asset_type_registry</a> &amp;types,
    <a href="../assets/asset-importer/importer-registry.html">assets::importer_registry</a> &amp;importers);</code></pre></div>

<p>Registers the type and its importer. Main thread, from the scripting subsystem&#x27;s startup, also when it starts no runtime. Errors are those of the two registries (<code>TYPE_DUPLICATE</code>, <code>ALREADY_EXISTS</code>, ...).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
