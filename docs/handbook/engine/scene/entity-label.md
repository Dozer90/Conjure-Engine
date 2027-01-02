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

### `world` {#symbol-world}

```cpp
class world;
```

## Functions

### Public

#### `label_of` {#function-label-of}

<div class="function-declaration" id="function-label-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string label_of(
    <span class="k">const</span> <a href="../ecs/world/world.html">ecs::world</a> &amp;world,
    <a href="../ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p>How a message names an entity: its number and its name, &quot;2:1 (Sphere)&quot;. An entity without a name, and one that is not alive, has its number alone. Meant for the arguments of <code>CONJURE_LOG_WARN</code> and its siblings, which evaluate them only for a message that is shown.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
