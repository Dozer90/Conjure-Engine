---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# IUiEventArgs&lt;T&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Interface |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The arguments of one <code><a href="UI.html">UI</a></code> event, generated nested in the facade that declares the event.</p>

## Syntax

```csharp
public interface IUiEventArgs<T>
    where T : struct, IUiEventArgs<T>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Read` {#function-read}

<div class="function-declaration" id="function-read-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">abstract</span> T Read(
    <a href="UiEventInfo.html">UiEventInfo</a> info,
    <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;<span class="k">byte</span>&gt; payload)</code></pre></div>

<p>The arguments of one occurrence from its <code>info</code> and its payload bytes.</p>
