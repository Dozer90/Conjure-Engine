---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Timer
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A call scheduled by a script with After or Every. Copies of the handle control the same call. Use it on the main thread. It ends with the script, Play or a script reload.</p>

## Syntax

```csharp
public readonly struct Timer
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isrunning"><td><code class="signature"><span class="k">bool</span> IsRunning { <span class="k">get</span>; }</code></td><td><p>Whether the call is still scheduled, including while its owner is inactive.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Stop` {#function-stop}

<div class="function-declaration" id="function-stop-1"><pre><code><span class="k">public</span> <span class="k">void</span> Stop()</code></pre></div>

<p>Cancel the call. Calling <code><a href="Timer.html#function-stop">Stop</a></code> again has no effect.</p>
