---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# QueryFlags
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>What a physics query hits besides the default (<code>conjure_query_flags</code>): without a flag a query skips trigger volumes and includes static bodies.</p>

## Syntax

```csharp
[Flags]
public enum QueryFlags : uint
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td><p>Triggers skipped, static bodies hit.</p></td></tr>
<tr id="member-includetriggers"><td><code>IncludeTriggers</code></td><td><code>1</code></td><td><p>Trigger volumes are hit too (<code><a href="RaycastHit.html#property-istrigger">RaycastHit.IsTrigger</a></code> tells them apart).</p></td></tr>
<tr id="member-excludestatic"><td><code>ExcludeStatic</code></td><td><code>2</code></td><td><p>Static bodies are skipped.</p></td></tr>
</tbody>
</table>
