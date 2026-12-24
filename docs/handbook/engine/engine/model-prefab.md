---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# model_prefab.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/model_prefab.h` |
| C++ guides | [Running the engine](guides/running-the-engine.md) |

<p>Declarations for <code>model_prefab.h</code>.</p>

## Structs

| File | Description |
|---|---|
| [`model_prefab_options`](model-prefab/model-prefab-options.md) | Controls which optional components a model contributes to a prefab. |

## Forward Declarations

### `component_registry` {#symbol-component-registry}

```cpp
class component_registry;
```

### `model_asset` {#symbol-model-asset}

```cpp
class model_asset;
```

## Functions

### Public

#### `convert_model_to_prefab` {#function-convert-model-to-prefab}

<div class="function-declaration" id="function-convert-model-to-prefab-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="../scene/scene-serializer/prefab-document.html">scene::prefab_document</a>&gt; convert_model_to_prefab(
    <span class="k">const</span> <a href="../ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;registry,
    <span class="k">const</span> <a href="../renderer/model-asset/model-asset.html">renderer::model_asset</a> &amp;model,
    std::string_view name = {},
    <a href="model-prefab/model-prefab-options.html">model_prefab_options</a> options = {});</code></pre></div>

<p>Builds a prefab from the model&#x27;s hierarchy, local transforms, mesh and material references and lights. An empty name uses the model&#x27;s name. An unnamed single root takes this name, several roots share an extra identity root and an empty model yields a single placeholder. The returned archive borrows the registry, which must outlive it. Missing scene or required renderer components give <code>UNKNOWN_COMPONENT</code>. Invalid indices and cycles give <code>BUILDER_INVALID</code>. A hierarchy beyond the scene depth limit gives <code>HIERARCHY_TOO_DEEP</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
