---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiInstances
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The registered instances of the game's <code><a href="UI.html">UI</a></code>, reached as <code><a href="UI.html#property-instances">UI.Instances</a></code>. The editor generates one property per registration of the project's <code><a href="UI.html">UI</a></code> registry (<code><a href="UI.html#property-instances">UI.Instances.Hud</a></code>), each a call of <code><a href="UiInstances.html#function-get">Get</a></code> with the registration's name.</p>

## Syntax

```csharp
public readonly struct UiInstances
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Get` {#function-get}

<div class="function-declaration" id="function-get-1"><pre><code><span class="k">public</span> T Get&lt;T&gt;(
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;<span class="k">byte</span>&gt; name)
    <span class="k">where</span> T : <span class="k">struct</span>, <a href="IUiContract-1.html">IUiContract</a>&lt;T&gt;</code></pre></div>

<p>The instance registered under the UTF-8 <code>name</code>, wrapped in the facade T. Never throws for an unknown name: the facade's IsValid is then <code>false</code> and its members throw <code><a href="UiInstanceNotAliveException.html">UiInstanceNotAliveException</a></code>. One native call.</p>
