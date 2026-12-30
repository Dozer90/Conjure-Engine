---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Trail
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Controls the trail left by one moving object.</p>

## Syntax

```csharp
public readonly struct Trail
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-trail-1"><td><code class="signature">Trail(
    <a href="Entity.html">Entity</a> entity)</code></td><td><p>Control the <code><a href="Trail.html">Trail</a></code> on this object.</p></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td><p>The object that owns this trail.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-emitting"><td><code class="signature"><span class="k">bool</span> Emitting { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Stop adding points without clearing the fading trail. Resume with a separate strip.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">public</span> <span class="k">void</span> Clear()</code></pre></div>

<p>Remove every sample immediately. Use this when jumping to a new position by script.</p>
