---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Rng
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One random stream for the game. It starts fresh each Play and continues across script reloads. Calls are locked. For repeatable results, seed once and make the same calls in the same order.</p>

## Syntax

```csharp
public static class Rng
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-direction"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Direction { <span class="k">get</span>; }</code></td><td><p>A unit vector pointing in a random direction in 3D.</p></td></tr>
<tr id="property-insidecircle"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> InsideCircle { <span class="k">get</span>; }</code></td><td><p>A point spread uniformly through the unit disk around zero.</p></td></tr>
<tr id="property-insidesphere"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> InsideSphere { <span class="k">get</span>; }</code></td><td><p>A point spread uniformly through the unit ball around zero.</p></td></tr>
<tr id="property-value"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> Value { <span class="k">get</span>; }</code></td><td><p>A number from zero up to, but never including, one.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Chance` {#function-chance}

<div class="function-declaration" id="function-chance-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> Chance(
    <span class="k">float</span> probability)</code></pre></div>

<p>True with the given probability. <code>Rng.Chance(0.25f)</code> succeeds once in four on average.</p>

#### `Pick` {#function-pick}

<div class="function-declaration" id="function-pick-1"><pre><code><span class="k">public</span> <span class="k">static</span> T Pick&lt;T&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.ireadonlylist-1">IReadOnlyList</a>&lt;T&gt; items)</code></pre></div>

<p>Pick one element of a nonempty list. Example: <code>Rng.Pick(enemies)</code>.</p>

#### `Range` {#function-range}

<div class="function-declaration" id="function-range-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> Range(
    <span class="k">int</span> min,
    <span class="k">int</span> maxExclusive)</code></pre></div>

<p>Pick an integer from min up to, but excluding, maxExclusive. Roll a die with <code>Rng.Range(1, 7)</code>. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> if maxExclusive is less than or equal to min.</p>

<div class="function-declaration" id="function-range-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> Range(
    <span class="k">float</span> min,
    <span class="k">float</span> maxExclusive)</code></pre></div>

<p>Pick a number from min up to, but excluding, the larger maxExclusive. Equal bounds return min. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> for a non-finite bound or a maximum below the minimum.</p>

#### `Seed` {#function-seed}

<div class="function-declaration" id="function-seed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Seed(
    <span class="k">int</span> seed)</code></pre></div>

<p>Restart the game's stream with a known seed. Example: <code>Rng.Seed(42);</code></p>

#### `Shuffle` {#function-shuffle}

<div class="function-declaration" id="function-shuffle-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Shuffle&lt;T&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.ilist-1">IList</a>&lt;T&gt; items)</code></pre></div>

<p>Reorder the items of a writable list in place. Example: <code>Rng.Shuffle(cards);</code></p>
