---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Application
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Control the running game from the main thread.</p>

## Syntax

```csharp
public static class Application
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Quit` {#function-quit}

<div class="function-declaration" id="function-quit-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Quit()</code></pre></div>

<p>End the game normally after returning from the script. OnDestroy still runs. In the editor, <code><a href="Application.html#function-quit">Application.Quit()</a></code> stops Play and keeps the editor open.</p>
