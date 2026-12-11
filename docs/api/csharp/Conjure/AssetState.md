---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# AssetState
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Lifecycle state of an asset slot: what <code><a href="AssetRef-1.html">AssetRef</a></code>&lt;T&gt;.State reports.</p>

## Syntax

```csharp
public enum AssetState : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-unloaded"><td><code>Unloaded</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-queued"><td><code>Queued</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-loading"><td><code>Loading</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-finalising"><td><code>Finalising</code></td><td><code>3</code></td><td></td></tr>
<tr id="member-loaded"><td><code>Loaded</code></td><td><code>4</code></td><td></td></tr>
<tr id="member-reloading"><td><code>Reloading</code></td><td><code>5</code></td><td></td></tr>
<tr id="member-failed"><td><code>Failed</code></td><td><code>6</code></td><td></td></tr>
</tbody>
</table>
