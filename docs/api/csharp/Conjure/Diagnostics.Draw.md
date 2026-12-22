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

<p>Debug drawing in world space through the engine's debug lines; <code>seconds</code> of 0 means this frame only, a positive value keeps the shape for that long. Colours are packed RGBA8. Every call is validated (an invalid argument throws) and then drawn in Debug and Development builds, the editor included, when a renderer runs; it is a silent no-op in Distribution and without a renderer (rendering disabled or compiled out). A timed shape that would exceed 1,048,576 queued vertices in its depth mode is dropped whole, with one warning in the log when drops begin.</p>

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

<p>The twelve edges of a box of halfExtents around center, rotated by rotation, hidden behind geometry. Silent no-op in Distribution and without a renderer.</p>

#### `Line` {#function-line}

<div class="function-declaration" id="function-line-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Line(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> a,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> b,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>A line from a to b, hidden behind geometry. Silent no-op in Distribution and without a renderer.</p>

#### `Pack` {#function-pack}

<div class="function-declaration" id="function-pack-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">uint</span> Pack(
    <a href="Color.html">Color</a> color)</code></pre></div>

<p>RGBA8 with red in the top byte.</p>

#### `Sphere` {#function-sphere}

<div class="function-declaration" id="function-sphere-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Sphere(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <span class="k">float</span> radius,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>Three great circles of a sphere (radius finite and at least 0), hidden behind geometry. Silent no-op in Distribution and without a renderer.</p>

#### `Text` {#function-text}

<div class="function-declaration" id="function-text-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Text(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> position,
    <span class="k">string</span> text,
    <a href="Color.html">Color</a> color,
    <span class="k">float</span> seconds = <span class="mi">0f</span>)</code></pre></div>

<p>Debug text drawn as lines of a small built-in stroke font, facing the main camera and drawn on top of the scene: each line centred horizontally on position with the first baseline through it, a new line below for each '\n'. It is 14 pixels high times the monitor's UI scale (21 at 150 %) at any distance, measured against the window's height: a picture smaller than the window, such as the editor's Game panel, shows it smaller in proportion, and the editor's <code><a href="Scene.html">Scene</a></code> view shows it facing the main camera, not the <code><a href="Scene.html">Scene</a></code> view's own. Printable ASCII only: lowercase is drawn as uppercase and any other character as '?'. Text over 1024 UTF-8 bytes is cut. Text at or behind the main camera is not drawn; this-frame text while no enabled camera exists, and text beyond 64 KiB of queued text, is dropped. Silent no-op in Distribution and without a renderer.</p>
