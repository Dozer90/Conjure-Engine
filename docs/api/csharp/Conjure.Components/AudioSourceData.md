---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# AudioSourceData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>An audio source: the <code><a href="AudioSourceData.html#field-clip">Clip</a></code> it plays and how (volume, pitch, looping, spatial sound and its distance attenuation). <code><a href="AudioSourceData.html#field-playbackrequest">PlaybackRequest</a></code>, <code><a href="AudioSourceData.html#field-isplaying">IsPlaying</a></code> and <code><a href="AudioSourceData.html#field-handle">Handle</a></code> are runtime fields: write <code><a href="AudioSourceData.html#field-playbackrequest">PlaybackRequest</a></code> through <code><a href="../Conjure/AudioSource.html">AudioSource</a></code>, read <code><a href="AudioSourceData.html#field-isplaying">IsPlaying</a></code> (one frame old), leave <code><a href="AudioSourceData.html#field-handle">Handle</a></code> alone. <code><a href="../Conjure/Entity.html#function-setcomponent">Entity.SetComponent</a></code> (and <code><a href="../Conjure/AudioSource.html#property-data">AudioSource.Data</a></code>) keeps their live values, so writing the other fields never restarts or orphans the playing voice.</p>

## Syntax

```csharp
public struct AudioSourceData : IComponent
```

<!-- doc-content:notes:start -->
Since [`AudioSource.Data`](../Conjure/AudioSource.md#property-data) and
[`Entity.SetComponent`](../Conjure/Entity.md#function-setcomponent) keep the playing state and the voice, a value
built from [`AudioSourceData.Default`](#property-default) can go to a source that is playing. Only the authored
fields change (every field but `PlaybackRequest`, `IsPlaying` and `Handle`), and the sound plays on without
starting again.

Two writes replace the playing state and the voice as well:

- assigning a value you built to an element of a [`ComponentQuery`](../Conjure.Dod/ComponentQuery.md) span; change
  the fields you mean in place instead (`sources[i].Volume = 0.25f;`);
- [`Entity.AddComponent`](../Conjure/Entity.md#function-addcomponent) of an `AudioSourceData` inside a
  `ComponentQuery` scope on an entity that already has an audio source, which overwrites it when the scope closes.

After either, the engine takes the source for a new one at the end of the frame: the sound it was playing stops, and
with [`PlayOnStart`](#field-playonstart) set the clip starts again from the beginning.
<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-attenuation"><td><code class="signature"><a href="AttenuationModel.html">AttenuationModel</a> Attenuation</code></td><td></td></tr>
<tr id="field-clip"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/AudioClipAsset.html">AudioClipAsset</a>&gt; Clip</code></td><td></td></tr>
<tr id="field-group"><td><code class="signature"><a href="StringId.html">StringId</a> Group</code></td><td></td></tr>
<tr id="field-handle"><td><code class="signature"><a href="SourceHandle.html">SourceHandle</a> Handle</code></td><td></td></tr>
<tr id="field-isplaying"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsPlaying</code></td><td></td></tr>
<tr id="field-loop"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Loop</code></td><td></td></tr>
<tr id="field-maxdistance"><td><code class="signature"><span class="k">float</span> MaxDistance</code></td><td></td></tr>
<tr id="field-mindistance"><td><code class="signature"><span class="k">float</span> MinDistance</code></td><td></td></tr>
<tr id="field-oneshot"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OneShot</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
<tr id="field-pad3"><td><code class="signature"><span class="k">byte</span> Pad3</code></td><td></td></tr>
<tr id="field-pad4"><td><code class="signature"><span class="k">byte</span> Pad4</code></td><td></td></tr>
<tr id="field-pitch"><td><code class="signature"><span class="k">float</span> Pitch</code></td><td></td></tr>
<tr id="field-playbackrequest"><td><code class="signature"><a href="AudioPlaybackRequest.html">AudioPlaybackRequest</a> PlaybackRequest</code></td><td></td></tr>
<tr id="field-playonstart"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> PlayOnStart</code></td><td></td></tr>
<tr id="field-rolloff"><td><code class="signature"><span class="k">float</span> Rolloff</code></td><td></td></tr>
<tr id="field-spatial"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Spatial</code></td><td></td></tr>
<tr id="field-volume"><td><code class="signature"><span class="k">float</span> Volume</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="AudioSourceData.html">AudioSourceData</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: full volume, spatial, plays on start, inverse attenuation over 1..100 m.</p></td></tr>
</tbody>
</table>
