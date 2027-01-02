---
kind: header
---

[Engine](../../engine.md) → [Scene](../scene.md)

# entity_label.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/scene/entity_label.h` |
| C++ guides | N/A |

<p>Declarations for <code>entity_label.h</code>.</p>

## Forward Declarations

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

#### `label_of` {#function-label-of}

<div class="function-declaration" id="function-label-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/log/log-label.html">core::log_label</a> label_of(
    <span class="k">const</span> <a href="../ecs/world/world.html">ecs::world</a> &amp;world,
    <a href="../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p>How a message names an entity: its number and its name, &quot;2:1 (Sphere)&quot;. An entity without a name, and one that is not alive, has its number alone. Meant for the arguments of <code>CONJURE_LOG_WARN</code> and its siblings, which evaluate them only for a message that is shown. The label carries the entity&#x27;s scene id, so the editor&#x27;s Console can lead from the message to the entity.</p>

#### `name_label_of` {#function-name-label-of}

<div class="function-declaration" id="function-name-label-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/log/log-label.html">core::log_label</a> name_label_of(
    <span class="k">const</span> <a href="../ecs/world/world.html">ecs::world</a> &amp;world,
    <a href="../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p>How a sentence names an entity: its name, or &quot;entity 12&quot; (its index) without one. Carries its scene id too.</p>

#### `stored_label_of` {#function-stored-label-of}

<div class="function-declaration" id="function-stored-label-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/log/log-label.html">core::log_label</a> stored_label_of(
    <a href="../core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="../core/json/value/json-value.html">core::json::value</a> &amp;components);</code></pre></div>

<p>How a message names an entity of a file that is being read: its place in the file and its name, &quot;74 (Sphere)&quot;.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
