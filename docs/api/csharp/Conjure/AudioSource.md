---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# AudioSource
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The audio source facade of an entity: playback commands land in <code><a href="../Conjure.Components/AudioSourceData.html#field-playbackrequest">AudioSourceData.PlaybackRequest</a></code> and the engine's audio sync system applies them at the end of the frame; <code><a href="AudioSource.html#property-isplaying">IsPlaying</a></code> is what the engine wrote back last frame and never throws. Volume, <code><a href="AudioSource.html#property-pitch">Pitch</a></code> and <code><a href="AudioSource.html#property-loop">Loop</a></code> edit the component through <code>component_get</code> / <code>component_set</code> (<code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> without one, <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity): one <code>component_get</code> and one <code>component_set</code> each, with no asset bind once the clip is bound; edit many sources through a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> span. On an entity <code><a href="Entity.html#function-create">Entity.Create</a></code> or <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the playback commands and the setters never throw: they are kept and made in call order once the scope closed and the entity exists (a failure then, such as no audio source, is logged at ERROR); the getters throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then (<code><a href="AudioSource.html#property-isplaying">IsPlaying</a></code> is <code>false</code>).</p>

## Syntax

```csharp
public readonly struct AudioSource
```

<!-- doc-content:notes:start -->
## Fade In A Sound

Assign a clip to an **Audio Source**, turn off **Play On Start**, and attach this script to the same
object. Start at zero volume, call `Play()`, then raise the volume over two seconds of playback.

```csharp
using Conjure;

namespace Game;

public sealed class FadeInMusic : ScriptBehaviour
{
    protected override void OnStart()
    {
        AudioSource music = new AudioSource(Entity);
        music.Volume = 0.0f;
        music.Play();
        music.FadeTo(1.0f, 2.0f);
    }
}
```

For **Play On Start**, omit the manual `Play()` and set the starting volume in the Inspector.
The fade then waits for the clip to load. Pausing holds the fade. A second fade starts at the current
volume. Stopping, replacing the playing sound, or changing `Volume` ends it.

`FadeTo` limits the target to 0–2. Use finite values and a non-negative duration. Zero seconds sets
the target immediately, as does playing with sound disabled.
Fading to zero keeps the sound running silently. Call `Stop()` to end it.
<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-audiosource-1"><td><code class="signature">AudioSource(
    <a href="Entity.html">Entity</a> entity)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-clip"><td><code class="signature"><a href="AssetRef-1.html">AssetRef</a>&lt;<a href="AudioClipAsset.html">AudioClipAsset</a>&gt; Clip { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The clip the source plays.</p></td></tr>
<tr id="property-data"><td><code class="signature"><a href="../Conjure.Components/AudioSourceData.html">AudioSourceData</a> Data { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The <code>audio_source</code> component itself; the setter writes it back through <code>component_set</code> (binding the clip). Both throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity has no audio source (<code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent).</p></td></tr>
<tr id="property-enabled"><td><code class="signature"><span class="k">bool</span> Enabled { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The audio source's own switch. Returns <code>false</code> if absent. Writes during a query take effect when its outermost scope closes. Setting it throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity or <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> if the component is missing.</p></td></tr>
<tr id="property-exists"><td><code class="signature"><span class="k">bool</span> Exists { <span class="k">get</span>; }</code></td><td><p>True when the entity carries an audio source; <code>false</code> in a world without the audio components (a build without the audio subsystem), where <code><a href="Entity.html#function-hascomponent">Entity.HasComponent</a></code>&lt;<code><a href="../Conjure.Components/AudioSourceData.html">AudioSourceData</a></code>&gt; throws.</p></td></tr>
<tr id="property-isplaying"><td><code class="signature"><span class="k">bool</span> IsPlaying { <span class="k">get</span>; }</code></td><td><p>True when the voice was playing at the end of the last frame; <code>false</code> for a dead entity or one without a source.</p></td></tr>
<tr id="property-loop"><td><code class="signature"><span class="k">bool</span> Loop { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
<tr id="property-pitch"><td><code class="signature"><span class="k">float</span> Pitch { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
<tr id="property-volume"><td><code class="signature"><span class="k">float</span> Volume { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `FadeTo` {#function-fadeto}

<div class="function-declaration" id="function-fadeto-1"><pre><code><span class="k">public</span> <span class="k">void</span> FadeTo(
    <span class="k">float</span> volume,
    <span class="k">float</span> seconds)</code></pre></div>

<p>Fades a playing sound linearly to a volume clamped to 0–2 over seconds of playback. Call after <code><a href="AudioSource.html#function-play">Play</a></code> to fade a new voice. Play On Start waits for the clip to load. With sound disabled or zero seconds, the target volume is set immediately. Pausing holds the fade and zero volume keeps playback running. Another fade starts at the current level. Stopping, replacing the voice, or changing <code><a href="AudioSource.html#property-volume">Volume</a></code> ends the fade. Nonfinite values or negative seconds throw <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>.</p>

#### `Pause` {#function-pause}

<div class="function-declaration" id="function-pause-1"><pre><code><span class="k">public</span> <span class="k">void</span> Pause()</code></pre></div>

#### `Play` {#function-play}

<div class="function-declaration" id="function-play-1"><pre><code><span class="k">public</span> <span class="k">void</span> Play()</code></pre></div>

#### `Resume` {#function-resume}

<div class="function-declaration" id="function-resume-1"><pre><code><span class="k">public</span> <span class="k">void</span> Resume()</code></pre></div>

#### `Stop` {#function-stop}

<div class="function-declaration" id="function-stop-1"><pre><code><span class="k">public</span> <span class="k">void</span> Stop()</code></pre></div>
