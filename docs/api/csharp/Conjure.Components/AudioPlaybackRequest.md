---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# AudioPlaybackRequest
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A playback command a script gives an audio source: Play, <code><a href="AudioPlaybackRequest.html#member-stop">Stop</a></code>, <code><a href="AudioPlaybackRequest.html#member-pause">Pause</a></code> or <code><a href="AudioPlaybackRequest.html#member-resume">Resume</a></code>. The <code>engine.audio_sync</code> system carries it out and resets it to <code><a href="AudioPlaybackRequest.html#member-none">None</a></code>.</p>

## Syntax

```csharp
public enum AudioPlaybackRequest : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-play"><td><code>Play</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-stop"><td><code>Stop</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-pause"><td><code>Pause</code></td><td><code>3</code></td><td></td></tr>
<tr id="member-resume"><td><code>Resume</code></td><td><code>4</code></td><td></td></tr>
</tbody>
</table>
