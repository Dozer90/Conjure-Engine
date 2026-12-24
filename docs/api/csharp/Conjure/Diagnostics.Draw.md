---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md) → [Diagnostics](Diagnostics.md)

# Diagnostics.Draw
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Declared in | [`Diagnostics`](Diagnostics.md) |

<p>Draws in world space for this frame when <code>seconds</code> is zero or for the given number of seconds when positive. Every number, including each colour channel, must be finite. A negative duration or another invalid argument throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> naming the argument, even without a renderer. Valid calls draw in Debug and Development builds, including the editor, when a renderer runs. A timed shape that would exceed 1,048,576 queued vertices in its depth mode is dropped whole, with one warning in the log when drops begin.</p>

## Syntax

```csharp
public static class Draw
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Box` {#function-box}

<div class="function-declaration" id="function-box-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Box(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>The twelve edges of a box around center with the given halfExtents, hidden behind geometry. Both vectors must be finite. As for <code><a href="Transform.html">Transform</a></code>, a rotation with non-finite components or length at most 0.000001 throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>. A usable rotation outside unit tolerance is normalised before drawing. Use Quaternion.Identity for an axis-aligned box. Silent no-op in Distribution and without a renderer.</p>

#### `Line` {#function-line}

<div class="function-declaration" id="function-line-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Line(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> a,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> b,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>A line between finite endpoints a and b, hidden behind geometry. Silent no-op in Distribution and without a renderer.</p>

#### `Pack` {#function-pack}

<div class="function-declaration" id="function-pack-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">uint</span> Pack(
    <a href="Color.html">Color</a> color)</code></pre></div>

<p>Packs color as RGBA8 with red in the top byte. Each channel is clamped to the range 0 to 1. A non-finite channel throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>.</p>

#### `Sphere` {#function-sphere}

<div class="function-declaration" id="function-sphere-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Sphere(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <span class="k">float</span> radius,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>Three great circles of a sphere, hidden behind geometry. The center and radius must be finite and the radius at least zero. Silent no-op in Distribution and without a renderer.</p>

#### `Text` {#function-text}

<div class="function-declaration" id="function-text-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Text(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> position,
    <span class="k">string</span> text,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>Debug text at a finite position, drawn in a small stroke font facing the main camera on top of the scene: each line centred horizontally on position with the first baseline through it, a new line below for each '\n'. It is 14 pixels high times the monitor's UI scale (21 at 150 %) at any distance, measured against the window's height: a picture smaller than the window, such as the editor's Game panel, shows it smaller in proportion, and the editor's <code><a href="Scene.html">Scene</a></code> view shows it facing the main camera, not the <code><a href="Scene.html">Scene</a></code> view's own. Printable ASCII only: lowercase is drawn as uppercase and any other character as '?'. Text over 1024 UTF-8 bytes is cut. Text at or behind the main camera is not drawn; this-frame text while no enabled camera exists, and text beyond 64 KiB of queued text, is dropped. Silent no-op in Distribution and without a renderer.</p>
