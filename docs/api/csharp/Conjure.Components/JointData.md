---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# JointData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A joint between two bodies, or between a body and the world. Set <code><a href="JointData.html#field-toworld">ToWorld</a></code> to <code>false</code> when choosing another body. A missing partner leaves the joint inactive. Angles use radians, travel uses metres. Speeds use the same units per second. Zero <code><a href="JointData.html#field-maxforce">MaxForce</a></code> leaves the motor uncapped.</p>

## Syntax

```csharp
public struct JointData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-anchor"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Anchor</code></td><td><p>The pivot, in metres in the entity's own space, before its scale.</p></td></tr>
<tr id="field-angularspeed"><td><code class="signature"><span class="k">float</span> AngularSpeed</code></td><td><p>The speed of a driven Hinge, in radians per second about <code><a href="JointData.html#field-axis">Axis</a></code>. A negative speed turns the other way.</p></td></tr>
<tr id="field-axis"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Axis</code></td><td><p>The direction a Hinge turns about or a Slider moves along, in the entity's own space. Not zero.</p></td></tr>
<tr id="field-body"><td><code class="signature"><a href="JointBody.html">JointBody</a> Body</code></td><td><p>Which body the joint belongs to: this entity's, or its parent's.</p></td></tr>
<tr id="field-collideconnected"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> CollideConnected</code></td><td><p>Lets the two bodies touch each other while they are connected.</p></td></tr>
<tr id="field-damping"><td><code class="signature"><span class="k">float</span> Damping</code></td><td><p>How soon a spring comes to rest: 1 stops it without a swing, 0 lets it swing on.</p></td></tr>
<tr id="field-drive"><td><code class="signature"><a href="JointDrive.html">JointDrive</a> Drive</code></td><td><p>What moves a Hinge or a Slider: nothing, a spring, or a set speed.</p></td></tr>
<tr id="field-frequency"><td><code class="signature"><span class="k">float</span> Frequency</code></td><td><p>How fast a spring swings, in hertz: higher is stiffer.</p></td></tr>
<tr id="field-kind"><td><code class="signature"><a href="JointKind.html">JointKind</a> Kind</code></td><td><p>The motion the joint allows.</p></td></tr>
<tr id="field-limits"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Limits</code></td><td><p>Stops a Hinge at its two angles, or a Slider at its two travel distances.</p></td></tr>
<tr id="field-maxforce"><td><code class="signature"><span class="k">float</span> MaxForce</code></td><td><p>The most a drive may push: a torque in N m for a Hinge, a force in N for a Slider. Zero means no limit.</p></td></tr>
<tr id="field-maximumangle"><td><code class="signature"><span class="k">float</span> MaximumAngle</code></td><td><p>The upper stop of a Hinge, in radians from the starting angle: zero or more.</p></td></tr>
<tr id="field-maximumlength"><td><code class="signature"><span class="k">float</span> MaximumLength</code></td><td><p>The longest length of a Distance joint, in metres. More than zero.</p></td></tr>
<tr id="field-maximumtravel"><td><code class="signature"><span class="k">float</span> MaximumTravel</code></td><td><p>The upper stop of a Slider, in metres from the starting point.</p></td></tr>
<tr id="field-minimumangle"><td><code class="signature"><span class="k">float</span> MinimumAngle</code></td><td><p>The lower stop of a Hinge, in radians from the starting angle: zero or less.</p></td></tr>
<tr id="field-minimumlength"><td><code class="signature"><span class="k">float</span> MinimumLength</code></td><td><p>The shortest length of a Distance joint in metres: zero for a rope, <code><a href="JointData.html#field-maximumlength">MaximumLength</a></code> for a rod or a spring.</p></td></tr>
<tr id="field-minimumtravel"><td><code class="signature"><span class="k">float</span> MinimumTravel</code></td><td><p>The lower stop of a Slider, in metres from the starting point.</p></td></tr>
<tr id="field-other"><td><code class="signature"><a href="EntityHandle.html">EntityHandle</a> Other</code></td><td><p>The other body. Without one, and with <code><a href="JointData.html#field-toworld">ToWorld</a></code> set, the joint holds the body to the world.</p></td></tr>
<tr id="field-otheranchor"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> OtherAnchor</code></td><td><p>The end of a Distance joint on <code><a href="JointData.html#field-other">Other</a></code>, in metres in that entity's own space, before its scale.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td><p>Unused: keeps the layout equal to the engine's.</p></td></tr>
<tr id="field-speed"><td><code class="signature"><span class="k">float</span> Speed</code></td><td><p>The speed of a driven Slider, in metres per second along <code><a href="JointData.html#field-axis">Axis</a></code>. A negative speed moves the other way.</p></td></tr>
<tr id="field-spring"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Spring</code></td><td><p>Lets a Distance joint of one length stretch and compress, with <code><a href="JointData.html#field-frequency">Frequency</a></code> and <code><a href="JointData.html#field-damping">Damping</a></code>.</p></td></tr>
<tr id="field-toworld"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> ToWorld</code></td><td><p>Holds the body to the world while <code><a href="JointData.html#field-other">Other</a></code> is empty. False with an empty <code><a href="JointData.html#field-other">Other</a></code> leaves the joint inactive.</p></td></tr>
<tr id="field-worldoffset"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> WorldOffset</code></td><td><p>The end of a Distance joint held to the world, in metres from where the pivot started.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="JointData.html">JointData</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: a free Hinge to the world about the entity's own up.</p></td></tr>
</tbody>
</table>
