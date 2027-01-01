---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# CharacterControllerData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A character controller: the capsule a character moves as, with its slope and step limits, and the ground report of the last physics step. The <code><a href="../Conjure/CharacterController.html">CharacterController</a></code> facade moves it.</p>

## Syntax

```csharp
public struct CharacterControllerData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-counterslide"><td><code class="signature"><span class="k">float</span> CounterSlide</code></td><td><p>How much walking works against a slide: 0 leaves the slide alone, 1 stops it at once.</p></td></tr>
<tr id="field-flags"><td><code class="signature"><a href="CharacterFlags.html">CharacterFlags</a> Flags</code></td><td></td></tr>
<tr id="field-ground"><td><code class="signature"><a href="GroundState.html">GroundState</a> Ground</code></td><td></td></tr>
<tr id="field-groundentity"><td><code class="signature"><a href="EntityHandle.html">EntityHandle</a> GroundEntity</code></td><td></td></tr>
<tr id="field-groundnormal"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> GroundNormal</code></td><td></td></tr>
<tr id="field-height"><td><code class="signature"><span class="k">float</span> Height</code></td><td></td></tr>
<tr id="field-layer"><td><code class="signature"><span class="k">byte</span> Layer</code></td><td></td></tr>
<tr id="field-mass"><td><code class="signature"><span class="k">float</span> Mass</code></td><td></td></tr>
<tr id="field-maxslopeangleradians"><td><code class="signature"><span class="k">float</span> MaxSlopeAngleRadians</code></td><td><p>The steepest walkable ground, in radians (the editor shows it in degrees).</p></td></tr>
<tr id="field-maxstrength"><td><code class="signature"><span class="k">float</span> MaxStrength</code></td><td></td></tr>
<tr id="field-pad3"><td><code class="signature"><span class="k">byte</span> Pad3</code></td><td></td></tr>
<tr id="field-pad4"><td><code class="signature"><span class="k">byte</span> Pad4</code></td><td></td></tr>
<tr id="field-padding"><td><code class="signature"><span class="k">float</span> Padding</code></td><td></td></tr>
<tr id="field-radius"><td><code class="signature"><span class="k">float</span> Radius</code></td><td></td></tr>
<tr id="field-ridemovingground"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> RideMovingGround</code></td><td><p>Follow the ground under the character. On by default.</p></td></tr>
<tr id="field-slideonmovingground"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> SlideOnMovingGround</code></td><td><p>Let friction limit how fast the character picks up or loses the ground's sideways speed.</p></td></tr>
<tr id="field-stepheight"><td><code class="signature"><span class="k">float</span> StepHeight</code></td><td></td></tr>
<tr id="field-velocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Velocity</code></td><td></td></tr>
<tr id="field-whenleavingaplatform"><td><code class="signature"><a href="PlatformLeave.html">PlatformLeave</a> WhenLeavingAPlatform</code></td><td><p>Choose how much of the platform's speed to keep when leaving it.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="CharacterControllerData.html">CharacterControllerData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="field-pad0"></a>
<a id="field-pad1"></a>
<a id="field-pad2"></a>
<!-- doc-legacy-anchors:end -->
