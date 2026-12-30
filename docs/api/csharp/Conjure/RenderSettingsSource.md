---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# RenderSettingsSource
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The layer a resolved settings group came from.</p>

## Syntax

```csharp
public enum RenderSettingsSource : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-project"><td><code>Project</code></td><td><code>0</code></td><td><p>The project defaults (project.json "rendering.defaults", engine defaults for the keys it leaves out).</p></td></tr>
<tr id="member-scene"><td><code>Scene</code></td><td><code>1</code></td><td><p>The winning <code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code> of the scene for that group.</p></td></tr>
<tr id="member-camera"><td><code>Camera</code></td><td><code>2</code></td><td><p>The camera's <code><a href="../Conjure.Components/PostProcessData.html">PostProcessData</a></code>.</p></td></tr>
<tr id="member-volume"><td><code>Volume</code></td><td><code>3</code></td><td><p>Local Post Process Volumes changed this group at the camera's position.</p></td></tr>
</tbody>
</table>
