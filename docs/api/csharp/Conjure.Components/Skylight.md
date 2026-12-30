---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# Skylight
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Lights the scene with the sun and sky. Rotate the object to aim its local down axis along the rays. Change a copy from GetComponent and pass it back with SetComponent. Use SetComponentEnabled to switch skies. Among active Skylights, the lowest saved object ID wins. Objects without one follow in entity order. Each setting stays within its range when you assign it. A number that is infinite or NaN takes its default value, separately for each colour channel.</p>

## Syntax

```csharp
public struct Skylight : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-air"><td><code class="signature"><span class="k">float</span> Air { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Amount of air, from 0 to 16. More air deepens the blue sky and reddens the sunset.</p></td></tr>
<tr id="property-colour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Colour { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Tint of the sunlight and sky in linear red, green and blue, each from 0 to 1.</p></td></tr>
<tr id="property-dayclock"><td><code class="signature"><span class="k">bool</span> DayClock { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Rotate about local X in game time, even when another <code><a href="Skylight.html">Skylight</a></code> lights the scene.</p></td></tr>
<tr id="property-daylength"><td><code class="signature"><span class="k">float</span> DayLength { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Game minutes per day, from 0.1 to 1440. The default is 10 minutes.</p></td></tr>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="Skylight.html">Skylight</a> Default { <span class="k">get</span>; }</code></td><td><p>Start here for the same settings as a new <code><a href="Skylight.html">Skylight</a></code> in the editor.</p></td></tr>
<tr id="property-glow"><td><code class="signature"><span class="k">float</span> Glow { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Sun halo from 0 (off) to 10. Leaves lighting and reflections alone.</p></td></tr>
<tr id="property-groundcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> GroundColour { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Tint below the horizon in linear red, green and blue, each from 0 to 1.</p></td></tr>
<tr id="property-haze"><td><code class="signature"><span class="k">float</span> Haze { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Haze around the sun, from 0 to 16. Raise it for a stronger glow.</p></td></tr>
<tr id="property-horizonoffset"><td><code class="signature"><span class="k">float</span> HorizonOffset { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Degrees to raise the horizon, from -90 to 90. A higher horizon brings sunset earlier.</p></td></tr>
<tr id="property-nightcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> NightColour { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Tint after twilight in linear red, green and blue, each from 0 to 1.</p></td></tr>
<tr id="property-nightstrength"><td><code class="signature"><span class="k">float</span> NightStrength { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Brightness of the night sky, from 0 to 1,000. Zero gives a black sky after twilight.</p></td></tr>
<tr id="property-ozone"><td><code class="signature"><span class="k">float</span> Ozone { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Amount of ozone, from 0 to 16. More ozone gives twilight a deeper blue.</p></td></tr>
<tr id="property-planetradius"><td><code class="signature"><span class="k">float</span> PlanetRadius { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Radius of the planet in kilometres, from 1 to 1,000,000.</p></td></tr>
<tr id="property-shadows"><td><code class="signature"><span class="k">bool</span> Shadows { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Let the sun cast shadows.</p></td></tr>
<tr id="property-strength"><td><code class="signature"><span class="k">float</span> Strength { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Brightness of the sun at noon in lux, from 0 to 100,000.</p></td></tr>
<tr id="property-sunsize"><td><code class="signature"><span class="k">float</span> SunSize { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Width of the sun in degrees, from 0.01 to 90.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `GetTimeOfDay` {#function-gettimeofday}

<div class="function-declaration" id="function-gettimeofday-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> GetTimeOfDay(
    <a href="../Conjure/Transform.html">Transform</a> sun)</code></pre></div>

<p>Read the hour from the object's rotation. Noon is the highest point of its circle, or the point towards world +Z if the axis is vertical. An invalid rotation reads as noon.</p>

#### `SetTimeOfDay` {#function-settimeofday}

<div class="function-declaration" id="function-settimeofday-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> SetTimeOfDay(
    <a href="../Conjure/Transform.html">Transform</a> sun,
    <span class="k">float</span> hour)</code></pre></div>

<p>Turn the object to an hour from 0 to 24. Both ends mean midnight. The clock continues from there. A non-finite hour or invalid rotation leaves the object alone.</p>
