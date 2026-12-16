---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# BindingStatus
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Ui` |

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
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td><p>Success.</p></td></tr>
<tr id="member-notsupported"><td><code>NotSupported</code></td><td><code>1</code></td><td><p>Subsystem compiled out, disabled or <code>null</code> backend.</p></td></tr>
<tr id="member-entitynotalive"><td><code>EntityNotAlive</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-componentmissing"><td><code>ComponentMissing</code></td><td><code>3</code></td><td><p>Entity lacks the component the entry operates on.</p></td></tr>
<tr id="member-invalidargument"><td><code>InvalidArgument</code></td><td><code>4</code></td><td><p>Null pointer with a length, bad capacity or enum value.</p></td></tr>
<tr id="member-notfound"><td><code>NotFound</code></td><td><code>5</code></td><td><p>No path, name, layer, module or guid matches.</p></td></tr>
<tr id="member-buffertoosmall"><td><code>BufferTooSmall</code></td><td><code>6</code></td><td><p>Record-array entries that cannot report a count.</p></td></tr>
<tr id="member-wrongthread"><td><code>WrongThread</code></td><td><code>7</code></td><td></td></tr>
<tr id="member-notinphase"><td><code>NotInPhase</code></td><td><code>8</code></td><td><p>Reserved, never returned: bindings check the thread only.</p></td></tr>
<tr id="member-structurelocked"><td><code>StructureLocked</code></td><td><code>9</code></td><td><p>Structural request inside a query scope that cannot be deferred.</p></td></tr>
<tr id="member-assetnotloaded"><td><code>AssetNotLoaded</code></td><td><code>10</code></td><td></td></tr>
<tr id="member-assettypemismatch"><td><code>AssetTypeMismatch</code></td><td><code>11</code></td><td></td></tr>
<tr id="member-scenenotfound"><td><code>SceneNotFound</code></td><td><code>12</code></td><td></td></tr>
<tr id="member-prefabinvalid"><td><code>PrefabInvalid</code></td><td><code>13</code></td><td><p>Asset loaded but the payload is not an entity archive.</p></td></tr>
<tr id="member-tableincomplete"><td><code>TableIncomplete</code></td><td><code>14</code></td><td><p>Startup: an owned slot could not be filled (tests only).</p></td></tr>
<tr id="member-internal"><td><code>Internal</code></td><td><code>15</code></td><td><p>Any other engine error; the message says which.</p></td></tr>
<tr id="member-readonly"><td><code>ReadOnly</code></td><td><code>16</code></td><td><p>A game script writes a <code><a href="../Conjure/UI.html">UI</a></code> member that is not its to write.</p></td></tr>
<tr id="member-instancenotalive"><td><code>InstanceNotAlive</code></td><td><code>17</code></td><td><p>The <code><a href="../Conjure/UI.html">UI</a></code> instance handle names no live instance.</p></td></tr>
<tr id="member-contractmismatch"><td><code>ContractMismatch</code></td><td><code>18</code></td><td><p>A <code><a href="../Conjure/UI.html">UI</a></code> facade's contract hash differs from its document's.</p></td></tr>
<tr id="member-kindmismatch"><td><code>KindMismatch</code></td><td><code>19</code></td><td><p>A <code><a href="../Conjure/UI.html">UI</a></code> value of another kind than the member's.</p></td></tr>
</tbody>
</table>
