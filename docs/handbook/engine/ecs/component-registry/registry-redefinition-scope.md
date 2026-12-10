---
kind: class
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [component_registry.h](../component-registry.md)

# registry_redefinition_scope
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/component_registry.h` |
| Source File Path | `engine/src/ecs/component_registry.cpp` |
| API ↗ | [Entities and components](../../../../api/ecs/entities-and-components.md), [Entities, components and systems](../../../../api/ecs/index.md) |

## Syntax

```cpp
class CONJURE_API registry_redefinition_scope
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature"><span class="k">explicit</span> registry_redefinition_scope(
    <span class="k">const</span> <a href="component-registry.html">component_registry</a> &amp;registry) <span class="k">noexcept</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">registry_redefinition_scope() <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td>A scope that holds nothing.</td></tr>
<tr><td>public</td><td><code class="signature">registry_redefinition_scope(
    <a href="registry-redefinition-scope.html">registry_redefinition_scope</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~registry_redefinition_scope();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mRegistry</code></td><td><code class="signature"><span class="k">const</span> <a href="component-registry.html">component_<wbr>registry</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `is_active` {#function-is-active}

<div class="function-declaration" id="function-is-active-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_active() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while this scope holds the registry.</p>

#### `release` {#function-release}

<div class="function-declaration" id="function-release-1"><pre><code><span class="k">void</span> release() <span class="k">noexcept</span>;</code></pre></div>

<p>Releases the hold now and wakes the waiting readers; later destruction does nothing.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="registry-redefinition-scope.html">registry_redefinition_scope</a> &amp;<span class="k">operator</span>=(
    <a href="registry-redefinition-scope.html">registry_redefinition_scope</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
