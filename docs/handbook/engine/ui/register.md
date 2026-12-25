---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# register.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/register.h` |
| C++ guides | [Documents and registries](guides/documents-and-registries.md), [UI](guides/index.md) |

<p>What the UI module registers with the asset system.</p>

## Structs

| File | Description |
|---|---|
| [`registry_asset`](register/registry-asset.md) | A loaded UI registry: its registrations in file order, each document resolved to its asset id. |
| [`registry_instance`](register/registry-instance.md) | One registration of a loaded registry: its name, its document and when it is created. |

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
| <a id="variable-UI_CONTRACTS_EXTENSION"></a><code>UI_CONTRACTS_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".contracts.json"</span></code> |  |
| <a id="variable-UI_CONTRACTS_IMPORTER_ID"></a><code>UI_CONTRACTS_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui.contracts_<wbr>manifest_<wbr>importer"</span></code> |  |
| <a id="variable-UI_CONTRACTS_TYPE_NAME"></a><code>UI_CONTRACTS_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui.contracts_<wbr>manifest"</span></code> |  |
| <a id="variable-UI_DOCUMENT_IMPORTER_ID"></a><code>UI_DOCUMENT_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui.document_<wbr>importer"</span></code> | The importers&#x27; ids: .<code>ui.json</code> documents, .<code>uiregistry.json</code> registries and .<code>contracts.json</code> manifests. |
| <a id="variable-UI_DOCUMENT_TYPE_NAME"></a><code>UI_DOCUMENT_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui.document"</span></code> | The asset types the module registers. |
| <a id="variable-UI_REGISTRY_EXTENSION"></a><code>UI_REGISTRY_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".uiregistry.json"</span></code> | The registry file&#x27;s extension, and the contracts manifest&#x27;s. |
| <a id="variable-UI_REGISTRY_IMPORTER_ID"></a><code>UI_REGISTRY_IMPORTER_ID</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui.registry_<wbr>importer"</span></code> |  |
| <a id="variable-UI_REGISTRY_TYPE_NAME"></a><code>UI_REGISTRY_TYPE_NAME</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui.registry"</span></code> |  |

## Macros

### `CONJURE_DECLARE_ASSET_TYPE` {#symbol-conjure-declare-asset-type}

```cpp
CONJURE_DECLARE_ASSET_TYPE(conjure::ui::registry_asset, "conjure.ui.registry")
```

## Functions

### Public

#### `register_asset_types` {#function-register-asset-types}

<div class="function-declaration" id="function-register-asset-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_asset_types(
    <a href="../assets/asset-type-registry/asset-type-registry.html">assets::asset_type_registry</a> &amp;types,
    <a href="../assets/asset-importer/importer-registry.html">assets::importer_registry</a> &amp;importers);</code></pre></div>

<p>Registers the three types and their importers. Main thread, from the UI subsystem&#x27;s startup. Errors are those of the two registries (<code>TYPE_DUPLICATE</code>, <code>ALREADY_EXISTS</code>, ...).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
