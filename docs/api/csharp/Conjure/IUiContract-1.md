---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# IUiContract&lt;T&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Interface |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A <code><a href="UI.html">UI</a></code> document's contract as Game code sees it: the facade the editor generates for each document (a readonly struct over one <code><a href="UiInstance.html">UiInstance</a></code>), so the generic <code><a href="UI.html">UI</a></code> calls take any facade without boxing.</p>

## Syntax

```csharp
public interface IUiContract<T>
    where T : struct, IUiContract<T>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-hash"><td><code class="signature"><span class="k">static</span> <span class="k">abstract</span> <span class="k">ulong</span> Hash { <span class="k">get</span>; }</code></td><td><p>The contract's hash, which every call passes so a facade older than its document fails instead of reaching the wrong member.</p></td></tr>
<tr id="property-instance"><td><code class="signature"><a href="UiInstance.html">UiInstance</a> Instance { <span class="k">get</span>; }</code></td><td><p>The instance the facade reads and writes.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Wrap` {#function-wrap}

<div class="function-declaration" id="function-wrap-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">abstract</span> T Wrap(
    <a href="UiInstance.html">UiInstance</a> instance)</code></pre></div>

<p>The facade over <code>instance</code>.</p>
