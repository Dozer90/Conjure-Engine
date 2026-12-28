---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# ParticleEmitter
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Sprays particles around the object's local up axis. Once born, they move in world space. Changing the seed or scheduled bursts restarts the spray. For an even trail, move the object in OnFixedUpdate or use physics. OnUpdate may span several fixed steps.</p>

## Syntax

```csharp
public struct ParticleEmitter : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-additive"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Additive</code></td><td><p>Add light where particles overlap. Turn off for ordinary alpha blending.</p></td></tr>
<tr id="field-burstcount"><td><code class="signature"><span class="k">uint</span> BurstCount</code></td><td><p>Particles to emit at the start and on each repeat. Zero turns scheduled bursts off.</p></td></tr>
<tr id="field-burstinterval"><td><code class="signature"><span class="k">float</span> BurstInterval</code></td><td><p>Seconds between bursts. Zero fires only at the start.</p></td></tr>
<tr id="field-endcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> EndColour</code></td><td><p>The tint particles fade towards. Zero alpha fades them out.</p></td></tr>
<tr id="field-endsize"><td><code class="signature"><span class="k">float</span> EndSize</code></td><td><p>Width and height in metres at the end of life. Zero shrinks particles to a point.</p></td></tr>
<tr id="field-gravity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Gravity</code></td><td><p>Accelerates living particles along world axes in metres per second squared.</p></td></tr>
<tr id="field-lifetime"><td><code class="signature"><span class="k">float</span> Lifetime</code></td><td><p>How many seconds a new particle lives, before variation.</p></td></tr>
<tr id="field-lifetimevariation"><td><code class="signature"><span class="k">float</span> LifetimeVariation</code></td><td><p>Randomises each lifetime. At 0.25 it can be up to 25% shorter or longer.</p></td></tr>
<tr id="field-maxparticles"><td><code class="signature"><span class="k">uint</span> MaxParticles</code></td><td><p>Maximum live particles here. New ones drop when this or the shared limit of 16,384 fills.</p></td></tr>
<tr id="field-rate"><td><code class="signature"><span class="k">float</span> Rate</code></td><td><p>Particles per second, in addition to bursts. Zero leaves only bursts and script calls.</p></td></tr>
<tr id="field-seed"><td><code class="signature"><span class="k">uint</span> Seed</code></td><td><p>Repeat the same spray with the same seed. Changing it restarts this emitter.</p></td></tr>
<tr id="field-speed"><td><code class="signature"><span class="k">float</span> Speed</code></td><td><p>Initial speed in metres per second, before variation.</p></td></tr>
<tr id="field-speedvariation"><td><code class="signature"><span class="k">float</span> SpeedVariation</code></td><td><p>Randomises each speed. At 0.25 it can be up to 25% slower or faster.</p></td></tr>
<tr id="field-spreadradians"><td><code class="signature"><span class="k">float</span> SpreadRadians</code></td><td><p>Cone half-angle in radians, from zero to pi.</p></td></tr>
<tr id="field-startcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> StartColour</code></td><td><p>Tints the image at birth. Lower the alpha to start transparent.</p></td></tr>
<tr id="field-startsize"><td><code class="signature"><span class="k">float</span> StartSize</code></td><td><p>Width and height in metres at birth.</p></td></tr>
<tr id="field-texture"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/TextureAsset.html">TextureAsset</a>&gt; Texture</code></td><td><p>Draws this whole image on each particle. Leave it empty for a white square.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="ParticleEmitter.html">ParticleEmitter</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults, a small upward spray of fading white squares.</p></td></tr>
</tbody>
</table>
