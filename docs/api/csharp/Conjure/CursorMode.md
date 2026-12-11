---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# CursorMode
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The cursor mode of the main window (<code><a href="Input.html#property-cursormode">Input.CursorMode</a></code>): Normal shows the cursor, <code><a href="CursorMode.html#member-hidden">Hidden</a></code> hides it over the window, <code><a href="../Conjure.Components/Disabled.html">Disabled</a></code> hides and locks it for mouse look, <code><a href="CursorMode.html#member-captured">Captured</a></code> keeps it visible but confined to the window.</p>

## Syntax

```csharp
public enum CursorMode : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-normal"><td><code>Normal</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-hidden"><td><code>Hidden</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-disabled"><td><code>Disabled</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-captured"><td><code>Captured</code></td><td><code>3</code></td><td></td></tr>
</tbody>
</table>
