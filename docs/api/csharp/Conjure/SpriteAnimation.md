---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# SpriteAnimation
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Plays the named clips on an entity's sprite sheet. Each object has its own playback position. Calls on an object created inside a component query take effect in order when the query closes. To start an effect again, use <code>Play(clip, restart: true)</code>. Removing and adding the component in the same query can keep its playback position.</p>

## Syntax

```csharp
public readonly struct SpriteAnimation
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-spriteanimation-1"><td><code class="signature">SpriteAnimation(
    <a href="Entity.html">Entity</a> entity)</code></td><td><p>Controls the animation on the given object.</p></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td><p>The object with the <code><a href="../Conjure.Components/Sprite.html">Sprite</a></code> and <code><a href="../Conjure.Components/Sprite.html">Sprite</a></code> Animation components.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isplaying"><td><code class="signature"><span class="k">bool</span> IsPlaying { <span class="k">get</span>; }</code></td><td><p>True while a clip is playing, paused, or waiting for its first update or picture. Returns <code>false</code> after a missing clip or picture is detected, or for a missing object or animation.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Play` {#function-play}

<div class="function-declaration" id="function-play-1"><pre><code><span class="k">public</span> <span class="k">void</span> Play(
    <span class="k">string</span> name,
    <span class="k">bool</span> restart = <span class="k">false</span>)</code></pre></div>

<p>Plays the named clip. An active clip continues unless restart is <code>true</code>. An empty name or a clip missing from a loaded sheet throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> without switching clips. If the texture is still loading, the name is checked when it arrives.</p>

#### `ReadFrame` {#function-readframe}

<div class="function-declaration" id="function-readframe-1"><pre><code><span class="k">public</span> <span class="k">void</span> ReadFrame(
    <span class="k">ref</span> <a href="SpriteFrame.html">SpriteFrame</a> frame)</code></pre></div>

<p>Reads the last completed picture's pose. All fixed steps, Update and LateUpdate see the same pose. The next picture is chosen after LateUpdate. Read once each OnUpdate to catch every clip change. A fresh listener gets the latest advance. Reading again into the same field reports no new entries.</p>

#### `Stop` {#function-stop}

<div class="function-declaration" id="function-stop-1"><pre><code><span class="k">public</span> <span class="k">void</span> Stop()</code></pre></div>

<p>Returns to the still frame. A call during OnUpdate takes effect in the same frame, after scripts run. A later <code><a href="SpriteAnimation.html#function-play">Play</a></code> starts the clip from the beginning.</p>
