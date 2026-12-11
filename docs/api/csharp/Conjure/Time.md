---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Time
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Frame timing, read from the shared frame block.</p>

## Syntax

```csharp
public static class Time
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-currentphase"><td><code class="signature"><span class="k">static</span> <a href="../Conjure.Interop/ScriptPhase.html">ScriptPhase</a> CurrentPhase { <span class="k">get</span>; }</code></td><td><p>The phase being run (<code><a href="../Conjure.Interop/ScriptPhase.html#member-count">ScriptPhase.Count</a></code> outside a script phase).</p></td></tr>
<tr id="property-deltatime"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> DeltaTime { <span class="k">get</span>; }</code></td><td><p>Seconds of the current frame (or of the fixed step inside OnFixedUpdate).</p></td></tr>
<tr id="property-fixeddeltatime"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> FixedDeltaTime { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-fixedstepindex"><td><code class="signature"><span class="k">static</span> <span class="k">uint</span> FixedStepIndex { <span class="k">get</span>; }</code></td><td><p>Fixed steps run since startup. Inside OnFixedUpdate and the collision callbacks it is the running step's index (the steps completed before it), so it differs between the fixed steps of one frame; from Update on it counts every step of the frame.</p></td></tr>
<tr id="property-frameindex"><td><code class="signature"><span class="k">static</span> <span class="k">ulong</span> FrameIndex { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-inplaymode"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> InPlayMode { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-seconds"><td><code class="signature"><span class="k">static</span> <span class="k">double</span> Seconds { <span class="k">get</span>; }</code></td><td><p>Seconds since the engine started, scaled by <code><a href="Time.html#property-timescale">TimeScale</a></code>. The frame's time: it does not advance between the fixed steps of one frame.</p></td></tr>
<tr id="property-timescale"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> TimeScale { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-unscaledseconds"><td><code class="signature"><span class="k">static</span> <span class="k">double</span> UnscaledSeconds { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
