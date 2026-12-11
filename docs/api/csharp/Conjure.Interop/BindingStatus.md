---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# BindingStatus
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Why an engine call failed: a failing call returns the negative of its code. New codes are only added at the end, so a code keeps its meaning across versions.</p>

## Syntax

```csharp
public enum BindingStatus : ushort
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-notsupported"><td><code>NotSupported</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-entitynotalive"><td><code>EntityNotAlive</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-componentmissing"><td><code>ComponentMissing</code></td><td><code>3</code></td><td></td></tr>
<tr id="member-invalidargument"><td><code>InvalidArgument</code></td><td><code>4</code></td><td></td></tr>
<tr id="member-notfound"><td><code>NotFound</code></td><td><code>5</code></td><td></td></tr>
<tr id="member-buffertoosmall"><td><code>BufferTooSmall</code></td><td><code>6</code></td><td></td></tr>
<tr id="member-wrongthread"><td><code>WrongThread</code></td><td><code>7</code></td><td></td></tr>
<tr id="member-notinphase"><td><code>NotInPhase</code></td><td><code>8</code></td><td></td></tr>
<tr id="member-structurelocked"><td><code>StructureLocked</code></td><td><code>9</code></td><td></td></tr>
<tr id="member-assetnotloaded"><td><code>AssetNotLoaded</code></td><td><code>10</code></td><td></td></tr>
<tr id="member-assettypemismatch"><td><code>AssetTypeMismatch</code></td><td><code>11</code></td><td></td></tr>
<tr id="member-scenenotfound"><td><code>SceneNotFound</code></td><td><code>12</code></td><td></td></tr>
<tr id="member-prefabinvalid"><td><code>PrefabInvalid</code></td><td><code>13</code></td><td></td></tr>
<tr id="member-tableincomplete"><td><code>TableIncomplete</code></td><td><code>14</code></td><td></td></tr>
<tr id="member-internal"><td><code>Internal</code></td><td><code>15</code></td><td></td></tr>
</tbody>
</table>
