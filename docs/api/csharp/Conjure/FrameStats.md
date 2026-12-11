---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# FrameStats
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One frame's timing sample.</p>

## Syntax

```csharp
public readonly struct FrameStats
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-phasecount"><td><code class="signature"><span class="k">const</span> <span class="k">int</span> PhaseCount = <span class="mi">10</span></code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-fixedsteps"><td><code class="signature"><span class="k">uint</span> FixedSteps { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-framememoryhighwater"><td><code class="signature"><span class="k">ulong</span> FrameMemoryHighWater { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-framems"><td><code class="signature"><span class="k">float</span> FrameMs { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-jobsexecuted"><td><code class="signature"><span class="k">uint</span> JobsExecuted { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-managedallocatedbytes"><td><code class="signature"><span class="k">ulong</span> ManagedAllocatedBytes { <span class="k">get</span>; }</code></td><td><p>Bytes the main thread allocated on the managed heap during the frame (GC.GetAllocatedBytesForCurrentThread on the main thread; threads that scripts start are not counted). 0 without a running script host.</p></td></tr>
<tr id="property-managedcollections"><td><code class="signature"><span class="k">uint</span> ManagedCollections { <span class="k">get</span>; }</code></td><td><p>Garbage collections of any generation during the frame.</p></td></tr>
<tr id="property-managedfullcollections"><td><code class="signature"><span class="k">uint</span> ManagedFullCollections { <span class="k">get</span>; }</code></td><td><p>Full (generation 2) garbage collections during the frame.</p></td></tr>
<tr id="property-managedheapbytes"><td><code class="signature"><span class="k">ulong</span> ManagedHeapBytes { <span class="k">get</span>; }</code></td><td><p>The managed heap size after the frame (GC.GetTotalMemory(<code>false</code>)). 0 without a running script host.</p></td></tr>
<tr id="property-submitms"><td><code class="signature"><span class="k">float</span> SubmitMs { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `PhaseMs` {#function-phasems}

<div class="function-declaration" id="function-phasems-1"><pre><code><span class="k">public</span> <span class="k">float</span> PhaseMs(
    <span class="k">int</span> phase)</code></pre></div>

<p>Milliseconds spent in engine phase index <code>phase</code> (0..9, see <code><a href="EnginePhase.html">EnginePhase</a></code>); <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> otherwise.</p>

<div class="function-declaration" id="function-phasems-2"><pre><code><span class="k">public</span> <span class="k">float</span> PhaseMs(
    <a href="EnginePhase.html">EnginePhase</a> phase)</code></pre></div>

<p>Milliseconds spent in the named engine phase.</p>
