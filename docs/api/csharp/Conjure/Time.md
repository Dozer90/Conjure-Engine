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
<tr id="property-physicsseconds"><td><code class="signature"><span class="k">static</span> <span class="k">double</span> PhysicsSeconds { <span class="k">get</span>; }</code></td><td><p>Seconds of simulation since startup, measured at the end of the last completed physics step. Inside a trigger or collision callback this gives the end of the contact's own step, even if the callback arrives later. Two cars crossing the line in the same step tie.</p></td></tr>
<tr id="property-seconds"><td><code class="signature"><span class="k">static</span> <span class="k">double</span> Seconds { <span class="k">get</span>; }</code></td><td><p>Seconds since the engine started, scaled by <code><a href="Time.html#property-timescale">TimeScale</a></code>. The frame's time: it does not advance between the fixed steps of one frame.</p></td></tr>
<tr id="property-timescale"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> TimeScale { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>How fast game time runs: 1 is real time, 0.5 half speed, 0 stops it (a pause: <code><a href="Time.html#property-deltatime">DeltaTime</a></code> is 0 and no fixed step runs, while OnUpdate still runs and <code><a href="Time.html#property-unscaleddeltatime">UnscaledDeltaTime</a></code> keeps moving, so a pause menu still works). A set applies from the next frame on; the frame that sets it keeps its own scale, but reading <code><a href="Time.html#property-timescale">TimeScale</a></code> in that frame already gives the new value. In the editor, Play and Stop return to the project's time scale. Main thread only. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> for a negative value or one that is not a number or infinite; nothing changes then.</p></td></tr>
<tr id="property-unscaleddeltatime"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> UnscaledDeltaTime { <span class="k">get</span>; }</code></td><td><p>Real seconds of the current frame, before <code><a href="Time.html#property-timescale">TimeScale</a></code> (clamped like <code><a href="Time.html#property-deltatime">DeltaTime</a></code>). It keeps moving while <code><a href="Time.html#property-timescale">TimeScale</a></code> is 0, so menus, fades and timers of a paused game can run on it.</p></td></tr>
<tr id="property-unscaledseconds"><td><code class="signature"><span class="k">static</span> <span class="k">double</span> UnscaledSeconds { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
