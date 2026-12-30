---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Line
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Controls the path of the <code><a href="Line.html">Line</a></code> on one object.</p>

## Syntax

```csharp
public readonly struct Line
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-line-1"><td><code class="signature">Line(
    <a href="Entity.html">Entity</a> entity)</code></td><td><p>Control the <code><a href="Line.html">Line</a></code> on this object.</p></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td><p>The object that owns the <code><a href="Line.html">Line</a></code>.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `SetPoints` {#function-setpoints}

<div class="function-declaration" id="function-setpoints-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetPoints(
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;<a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a>&gt; points)</code></pre></div>

<p>Replace the path with up to 1,024 local points. The call copies the points immediately. Pass an empty span to draw the saved points again. Switching the component off clears the override.</p><p><strong>Exceptions</strong></p><ul><li><code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code>: More than 1,024 points.</li></ul>
