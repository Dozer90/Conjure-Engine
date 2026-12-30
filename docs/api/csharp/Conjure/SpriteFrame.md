---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# SpriteFrame
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The pose last chosen for drawing and the clip frames entered since this listener last read it. Keep one field per animation and listener, and pass it back to <code><a href="SpriteAnimation.html#function-readframe">SpriteAnimation.ReadFrame</a></code>.</p>

## Syntax

```csharp
public struct SpriteFrame
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-index"><td><code class="signature"><span class="k">int</span> Index { <span class="k">readonly</span> <span class="k">get</span>; }</code></td><td><p>One for the first pose of the clip. Zero for a still or no pose.</p></td></tr>
<tr id="property-name"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;<span class="k">char</span>&gt; Name { <span class="k">readonly</span> <span class="k">get</span>; }</code></td><td><p>The cell name until the next read, empty before a picture or when no pose is available.</p></td></tr>
<tr id="property-position"><td><code class="signature"><span class="k">double</span> Position { <span class="k">readonly</span> <span class="k">get</span>; }</code></td><td><p>Seconds into the clip. Holds its full duration at the end. Zero for a still or no pose.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Entries` {#function-entries}

<div class="function-declaration" id="function-entries-1"><pre><code><span class="k">public</span> <span class="k">readonly</span> <span class="k">ulong</span> Entries(
    <span class="k">string</span> clip,
    <span class="k">int</span> index)</code></pre></div>

<p>How often the named clip entered this one-based pose, including skipped poses and complete loops. Returns zero for other clips, out-of-range indices and stills. Asking does not consume the answer.</p>
