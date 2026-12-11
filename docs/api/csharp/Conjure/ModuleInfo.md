---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# ModuleInfo
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One module of the registry as the <code>modules_*</code> entries report it.</p>

## Syntax

```csharp
public readonly struct ModuleInfo
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-moduleinfo-1"><td><code class="signature">ModuleInfo(
    <span class="k">string</span> name,
    <a href="https://learn.microsoft.com/dotnet/api/system.version">Version</a> version,
    <a href="ModuleState.html">ModuleState</a> state,
    <a href="ModuleKind.html">ModuleKind</a> kind,
    <span class="k">uint</span> featureFlags)</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-featureflags"><td><code class="signature"><span class="k">uint</span> FeatureFlags { <span class="k">get</span>; }</code></td><td><p>The manifest's required feature flags.</p></td></tr>
<tr id="property-isloaded"><td><code class="signature"><span class="k">bool</span> IsLoaded { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-kind"><td><code class="signature"><a href="ModuleKind.html">ModuleKind</a> Kind { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-name"><td><code class="signature"><span class="k">string</span> Name { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-state"><td><code class="signature"><a href="ModuleState.html">ModuleState</a> State { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-version"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.version">Version</a> Version { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>
