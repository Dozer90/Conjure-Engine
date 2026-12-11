---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# ModuleState
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Where a module is in its life. Discovered: its manifest was accepted. Skipped: the manifest excludes this platform, so it never loads (not an error). Resolved: in the load order, about to load. Loaded: running. Failed: the last load attempt failed; it may be tried again. Unloaded: it was loaded and may load again. Faulted: an unload went wrong half-way; the module stays in memory and nothing else works.</p>

## Syntax

```csharp
public enum ModuleState : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-discovered"><td><code>Discovered</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-skipped"><td><code>Skipped</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-resolved"><td><code>Resolved</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-loaded"><td><code>Loaded</code></td><td><code>3</code></td><td></td></tr>
<tr id="member-failed"><td><code>Failed</code></td><td><code>4</code></td><td></td></tr>
<tr id="member-unloaded"><td><code>Unloaded</code></td><td><code>5</code></td><td></td></tr>
<tr id="member-faulted"><td><code>Faulted</code></td><td><code>6</code></td><td></td></tr>
</tbody>
</table>
