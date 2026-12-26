---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Ease
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Shape progress from 0 to 1, or take one step toward a goal. Keep the result for the next frame.</p>

## Syntax

```csharp
public static class Ease
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `In` {#function-in}

<div class="function-declaration" id="function-in-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> In(
    <span class="k">float</span> t)</code></pre></div>

<p>Start slowly. For example, float height = <code><a href="Ease.html#function-in">Ease.In</a></code>(progress) * 5f.</p>

#### `InOut` {#function-inout}

<div class="function-declaration" id="function-inout-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> InOut(
    <span class="k">float</span> t)</code></pre></div>

<p>Start and finish slowly, reaching halfway at 0.5.</p>

#### `MoveTowards` {#function-movetowards}

<div class="function-declaration" id="function-movetowards-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> MoveTowards(
    <span class="k">float</span> from,
    <span class="k">float</span> to,
    <span class="k">float</span> maxDelta)</code></pre></div>

<p>Move up to maxDelta. For example, x = <code><a href="Ease.html#function-movetowards">Ease.MoveTowards</a></code>(x, goal, speed * <code><a href="Time.html#property-deltatime">Time.DeltaTime</a></code>).</p>

<div class="function-declaration" id="function-movetowards-2"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> MoveTowards(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> from,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> to,
    <span class="k">float</span> maxDelta)</code></pre></div>

<p>Move up to maxDelta units along the line from one point to another.</p>

<div class="function-declaration" id="function-movetowards-3"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> MoveTowards(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> from,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> to,
    <span class="k">float</span> maxDelta)</code></pre></div>

<p>Move up to maxDelta units toward a point in space.</p>

<div class="function-declaration" id="function-movetowards-4"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> MoveTowards(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> from,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> to,
    <span class="k">float</span> maxRadians)</code></pre></div>

<p>Rotate along the shorter arc by at most maxRadians radians. A zero quaternion means identity. On arrival the result equals the supplied unit rotation, including its sign.</p>

<div class="function-declaration" id="function-movetowards-5"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="Color.html">Color</a> MoveTowards(
    <a href="Color.html">Color</a> from,
    <a href="Color.html">Color</a> to,
    <span class="k">float</span> maxDelta)</code></pre></div>

<p>Move up to maxDelta along the line between two colours, including alpha.</p>

#### `Out` {#function-out}

<div class="function-declaration" id="function-out-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> Out(
    <span class="k">float</span> t)</code></pre></div>

<p>Finish slowly. Values outside the interval are clamped.</p>

#### `SmoothDamp` {#function-smoothdamp}

<div class="function-declaration" id="function-smoothdamp-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> SmoothDamp(
    <span class="k">float</span> from,
    <span class="k">float</span> to,
    <span class="k">ref</span> <span class="k">float</span> velocity,
    <span class="k">float</span> smoothTime,
    <span class="k">float</span>? deltaTime = <span class="k">null</span>)</code></pre></div>

<p>Ease toward a goal without passing it. Keep velocity between calls, starting at zero. For example, x = <code><a href="Ease.html#function-smoothdamp">Ease.SmoothDamp</a></code>(x, goal, ref speed, 0.2f). The last argument defaults to <code><a href="Time.html#property-deltatime">Time.DeltaTime</a></code>, the fixed step inside OnFixedUpdate. A shorter smoothTime moves faster.</p>

<div class="function-declaration" id="function-smoothdamp-2"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> SmoothDamp(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> from,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> to,
    <span class="k">ref</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> velocity,
    <span class="k">float</span> smoothTime,
    <span class="k">float</span>? deltaTime = <span class="k">null</span>)</code></pre></div>

<p>Smooth each axis using one persistent velocity. The step defaults to <code><a href="Time.html#property-deltatime">Time.DeltaTime</a></code>.</p>

<div class="function-declaration" id="function-smoothdamp-3"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> SmoothDamp(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> from,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> to,
    <span class="k">ref</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> velocity,
    <span class="k">float</span> smoothTime,
    <span class="k">float</span>? deltaTime = <span class="k">null</span>)</code></pre></div>

<p>Smooth a point in space. Keep velocity between frames. The step defaults to <code><a href="Time.html#property-deltatime">Time.DeltaTime</a></code>.</p>
