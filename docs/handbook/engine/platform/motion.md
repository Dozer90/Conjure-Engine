---
kind: header
---

[Engine](../../engine.md) → [Platform](../platform.md)

# motion.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/platform/motion.h` |
| C++ guides | N/A |

<p>Whether the person asked the system for less motion: Windows&#x27; &quot;Animation effects&quot; switched off. A picture that only moves to explain something then shows its last moment, still. The other systems have no single place to ask, so there the answer is no.</p>

## Functions

### Public

#### `reduced_motion` {#function-reduced-motion}

<div class="function-declaration" id="function-reduced-motion-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> reduced_motion() <span class="k">noexcept</span>;</code></pre></div>

<p>The system&#x27;s setting at this moment; <code>false</code> where there is none or it can&#x27;t be read. Cheap, but not for every frame: ask when something starts to move.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
