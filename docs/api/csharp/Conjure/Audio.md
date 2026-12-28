---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Audio
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Mixer-level audio through the <code>audio_*</code> entries: one-shots, the master and group gains and clip durations. <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> when the build or the configuration has no audio. Per-entity playback is <code><a href="AudioSource.html">AudioSource</a></code>.</p>

## Syntax

```csharp
public static class Audio
```

<!-- doc-content:notes:start -->
## Pause A Sound Group

To pause the action while menu music continues, put the action sounds in a sound group named
`Effects` and the music outside that group. Press P to pause the effects and R to resume them.

```csharp
using Conjure;

namespace Game;

public sealed class PauseEffects : ScriptBehaviour
{
    protected override void OnUpdate(float deltaTime)
    {
        if (Input.IsKeyPressed(Key.P))
        {
            Audio.SetGroupPaused("Effects", true);
        }
        if (Input.IsKeyPressed(Key.R))
        {
            Audio.SetGroupPaused("Effects", false);
        }
    }
}
```

Use an existing group name from [Project Settings](../../project-settings.md#sound-groups). An unknown name
throws `KeyNotFoundException`. If the project has no named groups, use `""` in both calls to pause
every sound, including the music.

Sounds that are playing fade out as the group pauses and fade in as it resumes.
Child groups and sounds started during the pause follow it.
Resuming a group leaves any other group or individual pauses in place.
<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-mastergain"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> MasterGain { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The master gain (0..2).</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `ClipDuration` {#function-clipduration}

<div class="function-declaration" id="function-clipduration-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> ClipDuration(
    <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="AudioClipAsset.html">AudioClipAsset</a>&gt; clip)</code></pre></div>

<p>The duration of a resident clip in seconds (<code><a href="../Conjure.Interop/AssetNotLoadedException.html">AssetNotLoadedException</a></code> otherwise).</p>

#### `GetGroupGain` {#function-getgroupgain}

<div class="function-declaration" id="function-getgroupgain-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> GetGroupGain(
    <span class="k">string</span> group)</code></pre></div>

<p>The gain of a named mix group (<code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> for an unknown one).</p>

#### `PlayOneShot` {#function-playoneshot}

<div class="function-declaration" id="function-playoneshot-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> PlayOneShot(
    <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="AudioClipAsset.html">AudioClipAsset</a>&gt; clip,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a>? position = <span class="k">null</span>,
    <span class="k">float</span> volume = <span class="mi">1f</span>,
    <span class="k">float</span> pitch = <span class="mi">1f</span>,
    <span class="k">string</span>? group = <span class="k">null</span>)</code></pre></div>

<p>Plays a resident clip once on a fire-and-forget voice (<code><a href="../Conjure.Interop/AssetNotLoadedException.html">AssetNotLoadedException</a></code> otherwise), spatial at <code>position</code> when given, on the named mix group (<code>null</code> = master; <code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> for an unknown group). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite position, volume or pitch; a refused call starts no voice.</p>

#### `SetGroupGain` {#function-setgroupgain}

<div class="function-declaration" id="function-setgroupgain-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> SetGroupGain(
    <span class="k">string</span> group,
    <span class="k">float</span> gain)</code></pre></div>

<p>Sets the gain of a named mix group (<code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> for an unknown one).</p>

#### `SetGroupPaused` {#function-setgrouppaused}

<div class="function-declaration" id="function-setgrouppaused-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> SetGroupPaused(
    <span class="k">string</span> group,
    <span class="k">bool</span> paused)</code></pre></div>

<p>Pauses or resumes this group and its children with a short fade, including sounds started during the pause. Resuming leaves other group and individual pauses in effect. An unknown name throws <code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code>.</p>
