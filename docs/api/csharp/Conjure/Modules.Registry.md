---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md) → [Modules](Modules.md)

# Modules.Registry
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Declared in | [`Modules`](Modules.md) |

## Syntax

```csharp
public static class Registry
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-count"><td><code class="signature"><span class="k">static</span> <span class="k">int</span> Count { <span class="k">get</span>; }</code></td><td><p>The number of registered modules.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ModuleInfo.html">ModuleInfo</a>? Find(
    <span class="k">string</span> name)</code></pre></div>

<p>The named module, or <code>null</code> when unknown.</p>

#### `Get` {#function-get}

<div class="function-declaration" id="function-get-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ModuleInfo.html">ModuleInfo</a> Get(
    <span class="k">int</span> index)</code></pre></div>

<p>The module at <code>index</code> (<code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> beyond <code><a href="Modules.Registry.html#property-count">Count</a></code>).</p>

#### `IndexOf` {#function-indexof}

<div class="function-declaration" id="function-indexof-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> IndexOf(
    <span class="k">string</span> name)</code></pre></div>

<p>The index of the named module, or -1.</p>

#### `IsLoaded` {#function-isloaded}

<div class="function-declaration" id="function-isloaded-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsLoaded(
    <span class="k">string</span> name)</code></pre></div>

<p>True when the named module is registered and LOADED.</p>
