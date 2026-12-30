---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# SceneLoad
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The answer to one <code><a href="Scene.html#function-load">Scene.Load</a></code> call, even when reloading the current level. Keep the answer in a script that survives the change or share it with a script in the new level. Read it on the main thread.</p>

## Syntax

```csharp
public sealed class SceneLoad
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-error"><td><code class="signature"><span class="k">string</span>? Error { <span class="k">get</span>; }</code></td><td><p>A short explanation and next step if the level failed to open or the request ended early. Null while waiting and on success. Check the log for technical details.</p></td></tr>
<tr id="property-isdone"><td><code class="signature"><span class="k">bool</span> IsDone { <span class="k">get</span>; }</code></td><td><p>True on success, failure, or cancellation. A successful load has created its objects and given the active scripts waiting to start their first OnStart opportunity. Inactive scripts and streaming assets can still be waiting. The answer stays the same if the level is later unloaded.</p></td></tr>
</tbody>
</table>
