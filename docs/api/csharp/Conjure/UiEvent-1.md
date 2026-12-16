---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiEvent&lt;TArgs&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One event of one <code><a href="UI.html">UI</a></code> instance, as a generated facade exposes it (hud.PauseClicked). A subscribed handler runs for each occurrence in the next UPDATE, before the scripts' OnUpdate.</p>

## Syntax

```csharp
public readonly struct UiEvent<TArgs>
    where TArgs : struct, IUiEventArgs<TArgs>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-uievent-1"><td><code class="signature">UiEvent(
    <a href="UiInstance.html">UiInstance</a> instance,
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></td><td><p>The event at index <code>member</code> of the contract <code>contractHash</code> on <code>instance</code>.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Subscribe` {#function-subscribe}

<div class="function-declaration" id="function-subscribe-1"><pre><code><span class="k">public</span> <a href="UiSubscription.html">UiSubscription</a> Subscribe(
    <a href="ScriptBehaviour.html">ScriptBehaviour</a> owner,
    <a href="UiHandler-1.html">UiHandler</a>&lt;TArgs&gt; handler)</code></pre></div>

<p>Runs <code>handler</code> for each occurrence until the subscription is disposed, its owner is destroyed or the instance goes; the handler runs whether the subscribing script is active or not. A handler that throws three times in a row is disabled for this subscription only. A hot reload drops every subscription, so scripts subscribe again in OnReload. Throws <code><a href="UiInstanceNotAliveException.html">UiInstanceNotAliveException</a></code> for a gone instance, <code><a href="UiContractMismatchException.html">UiContractMismatchException</a></code> for a facade older than its document and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> for an owner that is destroyed. Main thread only.</p>
