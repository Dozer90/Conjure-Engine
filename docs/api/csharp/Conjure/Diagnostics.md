---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Diagnostics
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Scripted diagnostics through the <code>diagnostics_*</code> entries: checks that land in the engine's check registry (the feature tests read them), debug drawing (a silent no-op without a drawer), frame statistics and the native call counters.</p>

## Syntax

```csharp
public static class Diagnostics
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Nested Types

| Type | Description |
|---|---|
| [`Diagnostics.Draw`](Diagnostics.Draw.md) | Debug drawing in world space through the engine's debug lines; <code>seconds</code> of 0 means this frame only, a positive value keeps the shape for that long. |

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-stats"><td><code class="signature"><span class="k">static</span> <a href="FrameStats.html">FrameStats</a> Stats { <span class="k">get</span>; }</code></td><td><p>The latest frame sample (<code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> when the engine keeps no statistics).</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `CallCount` {#function-callcount}

<div class="function-declaration" id="function-callcount-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> CallCount(
    <a href="../Conjure.Interop/NativeFunction.html">NativeFunction</a> function)</code></pre></div>

<p>How many times the native entry has been called since the counters were last reset (<code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> in a Distribution build, which keeps no counters).</p>

#### `Check` {#function-check}

<div class="function-declaration" id="function-check-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Check(
    <span class="k">string</span> name,
    <span class="k">bool</span> passed,
    <span class="k">string</span> detail = <span class="s">""</span>)</code></pre></div>

<p>Records a named check with the current frame (<code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for an empty name).</p>

#### `LastError` {#function-lasterror}

<div class="function-declaration" id="function-lasterror-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">string</span> LastError(
    <span class="k">out</span> <span class="k">int</span> status)</code></pre></div>

<p>The main thread's last native error: the message ("" when none) and its status (0 when none).</p>
