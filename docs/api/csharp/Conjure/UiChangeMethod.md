---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiChangeMethod
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Ui` |

<p>How a <code><a href="UI.html">UI</a></code> change or event came about, shared by Game code and <code><a href="UI.html">UI</a></code> scripts.</p>

## Syntax

```csharp
public enum UiChangeMethod : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-direct"><td><code>DIRECT</code></td><td><code>0</code></td><td><p>The player's input.</p></td></tr>
<tr id="member-script"><td><code>SCRIPT</code></td><td><code>1</code></td><td><p>A Game script's write or call.</p></td></tr>
<tr id="member-indirect"><td><code>INDIRECT</code></td><td><code>2</code></td><td><p>The <code><a href="UI.html">UI</a></code> reacting to a change elsewhere.</p></td></tr>
<tr id="member-tool"><td><code>TOOL</code></td><td><code>3</code></td><td><p>The editor or an agent.</p></td></tr>
<tr id="member-reset"><td><code>RESET</code></td><td><code>4</code></td><td><p>A reset to the document's default.</p></td></tr>
</tbody>
</table>
