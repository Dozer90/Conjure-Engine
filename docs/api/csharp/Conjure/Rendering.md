---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Rendering
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The renderer's run-time settings: one value for every view, which a game's options menu sets above the project's and the scene's. Main thread only: elsewhere every member asserts in Debug and Development builds and logs an error, then <code><a href="Rendering.html#property-antialiasing">AntiAliasing</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> and <code><a href="Rendering.html#property-supportedmsaasamplecounts">SupportedMsaaSampleCounts</a></code> answers 1.</p>

## Syntax

```csharp
public static class Rendering
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-antialiasing"><td><code class="signature"><span class="k">static</span> <a href="AntiAliasingSettings.html">AntiAliasingSettings</a> AntiAliasing { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The anti-aliasing in effect. Until it is set, that is the resolved anti-aliasing group of the last rendered frame: project.json "<code>rendering.defaults.anti_aliasing</code>", or the winning <code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code> that overrides the group (<code><a href="RenderSettings.html#function-resolve">RenderSettings.Resolve</a></code>). Setting it applies from the next frame and overrides both layers until it is set again (in the editor, also until the play session ends: play.stop clears it); loading a scene keeps it, and nothing saves it (a game keeps its own options). The value read is the one in effect, not lowered to what the GPU supports. Without a renderer (rendering disabled) it reads the defaults (<code><a href="AntiAliasingSettings.html#property-default">AntiAliasingSettings.Default</a></code>) and a set has no effect. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> for a sample count other than 1, 2, 4 or 8, a Post outside the enum or an FxaaSubpixel that is not a number in [0, 1]; nothing changes then.</p></td></tr>
<tr id="property-supportedmsaasamplecounts"><td><code class="signature"><span class="k">static</span> <span class="k">int</span> SupportedMsaaSampleCounts { <span class="k">get</span>; }</code></td><td><p>The MSAA sample counts the GPU supports, as a mask whose bit value is the count (4 = 4x): 1 | 2 | 4 | 8 when all are. Bit 1 is always set; without a renderer it is 1 alone.</p></td></tr>
</tbody>
</table>
