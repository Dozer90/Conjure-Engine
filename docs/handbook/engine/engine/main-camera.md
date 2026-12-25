---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# main_camera.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/main_camera.h` |
| C++ guides | [Engine: the application and the frame](guides/index.md) |

<p>Runtime extraction, the C# <code>camera_main</code> entry and the editor&#x27;s game camera all use this choice. The editor shows it in the Game panel, the Scene panel&#x27;s camera frame and <code>view.screenshot</code> with camera &quot;game&quot;.</p>

## Forward Declarations

### `world` {#symbol-world}

```cpp
class world;
```

## Functions

### Public

#### `find_main_camera` {#function-find-main-camera}

<div class="function-declaration" id="function-find-main-camera-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../ecs/entity/entity.html">ecs::entity</a> find_main_camera(
    <span class="k">const</span> <a href="../ecs/world/world.html">ecs::world</a> &amp;world);</code></pre></div>

<p>The camera the game shows. Among the enabled entities (neither <code>scene.disabled</code> nor <code>scene.inactive</code>) holding a <code><a href="../renderer/components/camera-component.html">renderer::camera_component</a></code> that is on and <code><a href="../scene/components/render-world-transform.html">scene::render_world_transform</a></code>, a main camera (isMain) before any other, then the highest priority, then the first in world order (archetype creation order, then row). <code>NULL_ENTITY</code> when there is none, when the world has never registered those components, and always in a build without the renderer. Reads the world without changing it; the caller keeps it from changing structurally meanwhile (main thread, outside a world flush).</p>

<div class="function-declaration" id="function-find-main-camera-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../ecs/entity/entity.html">ecs::entity</a> find_main_camera(
    <span class="k">const</span> <a href="../ecs/world/world.html">ecs::world</a> &amp;world,
    <a href="../core/types.html#symbol-u32">u32</a> &amp;examined);</code></pre></div>

<p>The same choice as <code><a href="#function-find-main-camera-1">find_main_camera</a>(world)</code>, with <code>examined</code> set to the candidate entities it visited: the rows of the archetypes holding <code><a href="../renderer/components/camera-component.html">renderer::camera_component</a></code> switched on and <code><a href="../scene/components/render-world-transform.html">scene::render_world_transform</a></code> and neither <code>scene.disabled</code> nor <code>scene.inactive</code>, so the cost follows the cameras and not the size of the world. <code>examined</code> is 0 when there is no candidate, when the world has never registered those components, and always in a build without the renderer. Allocates nothing, except that a first call may intern a component name no one has interned yet (an unregistered scene tag&#x27;s); the same threading rule as <code><a href="#function-find-main-camera-1">find_main_camera</a>(world)</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
