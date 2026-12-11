---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# RenderSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The rendering settings the renderer applies, resolved now through <code>render_resolve_settings</code>: the project defaults, then per group the scene's winning <code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code> (the highest Priority among the enabled ones that override the group, a tie going to the lowest scene guid), then for <code><a href="RenderSettings.html#function-resolve">Resolve</a></code>(camera) the camera's <code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code> groups and its <code><a href="../Conjure.Components/CameraSettings.html#field-postprocess">CameraSettings.PostProcess</a></code> switch. The anti-aliasing group has no camera layer, and a value set through <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code> replaces it in the picture (not in this report). Changes made by SetComponent earlier in the frame are included. An AddComponent made inside an open <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope, and a SetComponent on an entity created in it, are applied when the scope ends and are seen by <code><a href="RenderSettings.html#function-resolve">Resolve</a></code> only after that. Seed a new override from it, so ticking an override flag does not change the picture:</p><p><code><a href="ResolvedRenderSettings.html">ResolvedRenderSettings</a></code> now = <code><a href="RenderSettings.html#function-resolve">RenderSettings.Resolve</a></code>(camera); <code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code> pp = new <code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code> { PostProcess = now.PostProcess, Ssao = now.Ssao }; pp.OverridePostProcess = <code>true</code>; pp.PostProcess.ExposureCompensation = 2.0f; camera.AddComponent(pp);</p><p>Failures: <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead or <code>null</code> camera; <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the camera entity has no <code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code>, or off the main thread; <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> in a build without the renderer or when the engine publishes no project rendering defaults.</p>

## Syntax

```csharp
public static class RenderSettings
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Resolve` {#function-resolve}

<div class="function-declaration" id="function-resolve-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ResolvedRenderSettings.html">ResolvedRenderSettings</a> Resolve()</code></pre></div>

<p>The project and scene layers: what every view renders before its camera's overrides.</p>

<div class="function-declaration" id="function-resolve-2"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ResolvedRenderSettings.html">ResolvedRenderSettings</a> Resolve(
    <a href="Entity.html">Entity</a> camera)</code></pre></div>

<p>The settings of the view of <code>camera</code> (an entity carrying <code><a href="../Conjure.Components/CameraSettings.html">CameraSettings</a></code>): the scene layer with the camera's <code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code> groups applied (source <code><a href="Camera.html">Camera</a></code>) and PostProcessDisabled set when the camera turns post-processing off.</p>
