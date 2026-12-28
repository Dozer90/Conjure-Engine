---
kind: header
---

[Engine](../../engine.md) → [Renderer](../renderer.md)

# particles.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/renderer/particles.h` |
| C++ guides | [Rendering a frame](guides/rendering-a-frame.md) |

<p>Declarations for <code>particles.h</code>.</p>

## Structs

| File | Description |
|---|---|
| [`particle_history::extra`](particles/particle-history-extra.md) |  |
| [`particle_request`](particles/particle-request.md) | One script burst, anchored where the game made the request. |
| [`particle_simulation::mote`](particles/particle-simulation-mote.md) |  |

## Classes

| File | Description |
|---|---|
| [`particle_history`](particles/particle-history.md) | Share one picture budget across the emitters in a world. Live particles go first. Expiring tails and missed Burst or Emit flashes fill any remaining places in order of birth. |
| [`particle_simulation`](particles/particle-simulation.md) | One transient spray, shared by game simulation and editor preview. Advance all emitters in a world before assigning the freed slots. Each admitted birth consumes four draws from its emitter alone. |

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-MAX_WORLD_PARTICLES"></a><code>MAX_WORLD_PARTICLES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16384</span></code> |  |

## Functions

### Public

#### `particle_reach` {#function-particle-reach}

<div class="function-declaration" id="function-particle-reach-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-f32">f32</a> particle_reach(
    <span class="k">const</span> <a href="components/particle-emitter-component.html">particle_emitter_component</a> &amp;settings) <span class="k">noexcept</span>;</code></pre></div>

<p>Maximum travel plus billboard extent from a stationary emitter, for automatic view fitting.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
