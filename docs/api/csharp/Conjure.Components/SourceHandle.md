---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# SourceHandle
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The link between an audio source and its voice, owned by the engine (16 bytes).</p>

## Syntax

```csharp
public struct SourceHandle
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-clipversion"><td><code class="signature"><span class="k">uint</span> ClipVersion</code></td><td></td></tr>
<tr id="field-flags"><td><code class="signature"><span class="k">byte</span> Flags</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
<tr id="field-voice"><td><code class="signature"><a href="VoiceId.html">VoiceId</a> Voice</code></td><td></td></tr>
</tbody>
</table>
