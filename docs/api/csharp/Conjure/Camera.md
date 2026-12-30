---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Camera
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>The facade of an entity's camera (<code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code>) and screen picking through the <code>camera_*</code> entries. Screen positions are game screen pixels (<code><a href="Screen.html">Screen</a></code>, <code><a href="Input.html#property-mousescreenposition">Input.MouseScreenPosition</a></code>): origin top-left, y down. Depth is metres along the camera's forward axis. Picking uses the camera's current pose at the call, so a turn in OnUpdate affects the next pick immediately. <code><a href="Camera.html#function-screenpointtodrawnray">ScreenPointToDrawnRay</a></code> also follows physics interpolation, which can draw the camera up to one fixed step behind. A camera without a <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> uses its render world transform.</p><p>Failures: <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity (<code><a href="Camera.html#property-main">Main</a></code> when there is no camera); <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity has no <code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code>, has no transform at all, or (<code><a href="Camera.html#function-screentoworld">ScreenToWorld</a></code>, <code><a href="Camera.html#function-screentoworld2d">ScreenToWorld2D</a></code>) when the screen has zero area; <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for non-finite input or camera data the projection refuses (a near plane at or below 0, a far plane at or before it, a field of view outside 0..pi, an orthographic height at or below 0). In a build without the renderer <code><a href="Camera.html#property-main">Main</a></code> is a camera that does not exist (<code><a href="Camera.html#property-exists">Exists</a></code> <code>false</code>), <code><a href="Camera.html#property-settings">Settings</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> (<code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code> is not registered) and the picking methods throw <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code>.</p>

## Syntax

```csharp
public readonly struct Camera : IEquatable<Camera>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-camera-1"><td><code class="signature">Camera(
    <a href="Entity.html">Entity</a> entity)</code></td><td><p>The camera facade of <code>entity</code> (nothing is checked until a call).</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-enabled"><td><code class="signature"><span class="k">bool</span> Enabled { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The camera's own switch. Returns <code>false</code> if absent. Writes during a query take effect when its outermost scope closes. Setting it throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity or <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> if the component is missing.</p></td></tr>
<tr id="property-entity"><td><code class="signature"><a href="Entity.html">Entity</a> Entity { <span class="k">get</span>; }</code></td><td><p>The camera entity.</p></td></tr>
<tr id="property-exists"><td><code class="signature"><span class="k">bool</span> Exists { <span class="k">get</span>; }</code></td><td><p>True when the entity is alive and carries <code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code> (<code>false</code> in a build without the renderer).</p></td></tr>
<tr id="property-main"><td><code class="signature"><span class="k">static</span> <a href="Camera.html">Camera</a> Main { <span class="k">get</span>; }</code></td><td><p>The camera the game view shows. Among the cameras that are enabled, not under a disabled ancestor and have a render world transform: IsMain cameras before the others, then the highest Priority, then the first in world order. <code><a href="Camera.html#property-main">Main.Exists</a></code> is <code>false</code> when there is none, and its picking methods then throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code>.</p></td></tr>
<tr id="property-settings"><td><code class="signature"><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a> Settings { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The camera component. <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity, <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when it has none.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="Camera.html">Camera</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `ScreenPointToDrawnRay` {#function-screenpointtodrawnray}

<div class="function-declaration" id="function-screenpointtodrawnray-1"><pre><code><span class="k">public</span> <span class="k">bool</span> ScreenPointToDrawnRay(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> screenPixels,
    <span class="k">out</span> <a href="Ray.html">Ray</a> ray,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a>? viewport = <span class="k">null</span>)</code></pre></div>

<p>Aim through a pixel of this frame's picture. Call after moving the camera in OnUpdate or OnLateUpdate. The ray starts on the near plane and follows the camera's drawn pose, including its parents. In OnFixedUpdate or with interpolation off it uses current transforms. <code><a href="Physics.html#function-raycast">Physics.Raycast</a></code> still checks moving targets at their latest physics positions. For a split view, give its left, top, width and height in game pixels. Keep screenPixels relative to the whole picture. A negative width or height throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>. With no screen or view area this returns <code>false</code> and gives the ray from the camera position along its forward axis.</p>

#### `ScreenPointToRay` {#function-screenpointtoray}

<div class="function-declaration" id="function-screenpointtoray-1"><pre><code><span class="k">public</span> <span class="k">bool</span> ScreenPointToRay(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> screenPixels,
    <span class="k">out</span> <a href="Ray.html">Ray</a> ray)</code></pre></div>

<p>The world ray through a screen pixel: it starts on the near plane and, for a perspective camera, passes through the eye; an orthographic ray runs along the forward axis. False, with the ray from the camera position along its forward axis, when the screen has zero area. Use <code><a href="Camera.html#function-screenpointtodrawnray">ScreenPointToDrawnRay</a></code> to aim a crosshair when physics smooths the camera or one of its parents.</p>

#### `ScreenToPlane` {#function-screentoplane}

<div class="function-declaration" id="function-screentoplane-1"><pre><code><span class="k">public</span> <span class="k">bool</span> ScreenToPlane(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> screenPixels,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.plane">Plane</a> plane,
    <span class="k">out</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> point)</code></pre></div>

<p>Where the ray through a screen pixel meets <code>plane</code> (Normal . p + D = 0) ahead of the ray origin. False, with <code>point</code> zero, when the screen has zero area or the ray is parallel to the plane or points away from it.</p>

#### `ScreenToWorld` {#function-screentoworld}

<div class="function-declaration" id="function-screentoworld-1"><pre><code><span class="k">public</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> ScreenToWorld(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> screenPixels,
    <span class="k">float</span> depth)</code></pre></div>

<p>The world point under a screen pixel at <code>depth</code> metres along the forward axis. <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the screen has zero area.</p>

#### `ScreenToWorld2D` {#function-screentoworld2d}

<div class="function-declaration" id="function-screentoworld2d-1"><pre><code><span class="k">public</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> ScreenToWorld2D(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> screenPixels)</code></pre></div>

<p>The x and y of the point where the ray through a screen pixel meets the z = 0 plane: the picking of a 2D game (a grid cell under the mouse is <code><a href="Camera.html#property-main">Camera.Main.ScreenToWorld2D</a></code>(<code><a href="Input.html#property-mousescreenposition">Input.MouseScreenPosition</a></code>)). <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when <code><a href="Camera.html#function-screentoplane">ScreenToPlane</a></code> finds no point (a zero screen, or a camera that does not look at the plane through that pixel).</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

#### `WorldToScreen` {#function-worldtoscreen}

<div class="function-declaration" id="function-worldtoscreen-1"><pre><code><span class="k">public</span> <span class="k">bool</span> WorldToScreen(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> world,
    <span class="k">out</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> screenPixelsAndDepth)</code></pre></div>

<p>The screen pixel (x, y) of a world point and its depth (z, metres along the forward axis). True when the point is in front of the camera (depth &gt; 0), even outside the screen; <code>false</code> when it is behind or on the camera plane (the pixel of a perspective camera is then mirrored, or the screen centre on the plane, which for a perspective camera is any depth within 1e-6 m of 0) or when the screen has zero area (pixel 0, 0).</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="Camera.html">Camera</a> left,
    <a href="Camera.html">Camera</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="Camera.html">Camera</a> left,
    <a href="Camera.html">Camera</a> right)</code></pre></div>
