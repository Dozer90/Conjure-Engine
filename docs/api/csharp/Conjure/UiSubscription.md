---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiSubscription
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IDisposable`](https://learn.microsoft.com/dotnet/api/system.idisposable) |

<p>The token of one <code><a href="UI.html">UI</a></code> event subscription. Dispose ends it; disposing it again, or after its instance or owner went, does nothing.</p>

## Syntax

```csharp
public readonly struct UiSubscription : IDisposable
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isactive"><td><code class="signature"><span class="k">bool</span> IsActive { <span class="k">get</span>; }</code></td><td><p>True while the handler runs for new occurrences: not disposed, not released with its instance or owner and not disabled after three faults in a row.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Dispose` {#function-dispose}

<div class="function-declaration" id="function-dispose-1"><pre><code><span class="k">public</span> <span class="k">void</span> Dispose()</code></pre></div>

<p>Ends the subscription: no later occurrence reaches the handler, and one already taken this frame is skipped.</p>
