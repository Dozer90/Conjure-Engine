---
kind: class
---

[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [script_runtime.h](../script-runtime.md)

# entity_name_source
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::scripting` |
| Include File Path | `engine/include/conjure/scripting/script_runtime.h` |
| Source File Path | `engine/src/scripting/script_runtime.cpp` |
| API ↗ | [Scripting](../../../../api/scripting/index.md), [Scripts, components and the runtime](../../../../api/scripting/scripts-and-components.md) |

## Syntax

```cpp
class CONJURE_API entity_name_source
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">entity_name_source();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted. Move constructors have been deleted. Move assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~entity_name_source();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `assign` {#function-assign}

<div class="function-declaration" id="function-assign-1"><pre><code><span class="k">virtual</span> <span class="k">void</span> assign(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity,
    std::string_view name) = <span class="mi">0</span>;</code></pre></div>

<p>Names an entity (&quot;&quot; clears the name): a live one, or one the runtime reserved in an open query scope (<code>is_deferred_reserved</code>), whose name is recorded behind its create. Anything else is ignored.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../ecs/entity/entity.html">ecs::entity</a> find(
    std::string_view name) = <span class="mi">0</span>;</code></pre></div>

<p>A live entity carrying the name (which one when several do is the source&#x27;s documented order), or <code>NULL_ENTITY</code>; <code>NULL_ENTITY</code> for &quot;&quot;.</p>

#### `keeps_names_of` {#function-keeps-names-of}

<div class="function-declaration" id="function-keeps-names-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <span class="k">bool</span> keeps_names_of(
    <span class="k">const</span> <a href="../../ecs/world/world.html">ecs::world</a> &amp;world) <span class="k">const</span> <span class="k">noexcept</span> = <span class="mi">0</span>;</code></pre></div>

<p>True while this source keeps the names of the entities of <code>world</code>; <code>false</code> makes the runtime fall back to its own table (for example once the source&#x27;s owner has shut down).</p>

#### `name_of` {#function-name-of}

<div class="function-declaration" id="function-name-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> std::string_view name_of(
    <a href="../../ecs/entity/entity.html">ecs::entity</a> entity) <span class="k">const</span> <span class="k">noexcept</span> = <span class="mi">0</span>;</code></pre></div>

<p>The name of a live entity, &quot;&quot; when it has none or is not alive. The view stays valid for the lifetime of the process.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
