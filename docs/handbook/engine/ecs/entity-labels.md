---
kind: header
---

[Engine](../../engine.md) → [ECS](../ecs.md)

# entity_labels.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ecs/entity_labels.h` |
| C++ guides | N/A |

<p>How the messages of a module that knows no scene name an entity. This module has no names of its own, so the one that brings them registers these with the components (<code>component_registry::set_labels</code>).</p>

## Structs

| File | Description |
|---|---|
| [`entity_labels`](entity-labels/entity-labels.md) | How the messages of a module that knows no scene name an entity. This module has no names of its own, so the one that brings them registers these with the components (<code>component_registry::set_labels</code>). |

## Forward Declarations

### `component_registry` {#symbol-component-registry}

```cpp
class component_registry;
```

### `json::value` {#symbol-json-value}

```cpp
class value;
```

### `world` {#symbol-world}

```cpp
class world;
```

## Functions

### Public

#### `message_label` {#function-message-label}

<div class="function-declaration" id="function-message-label-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/log/log-label.html">core::log_label</a> message_label(
    <span class="k">const</span> <a href="world/world.html">world</a> &amp;world,
    <a href="entity/entity.html">entity</a> target);</code></pre></div>

<p>How a message names an entity of the world: as the registered labels do, else by its number.</p>

<div class="function-declaration" id="function-message-label-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/log/log-label.html">core::log_label</a> message_label(
    <span class="k">const</span> <a href="component-registry/component-registry.html">component_registry</a> &amp;registry,
    <a href="../core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;components);</code></pre></div>

<p>How a message names an entity of a file that is being read: as the registered labels do, else by its place.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
