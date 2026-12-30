---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Particles
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Triggers bursts on objects with a Particle Emitter.</p>

## Syntax

```csharp
public static class Particles
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Methods

### Public

#### `Emit` {#function-emit}

<div class="function-declaration" id="function-emit-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> Emit(
    <a href="Entity.html">Entity</a> emitter,
    <span class="k">int</span> count)</code></pre></div>

<p>Ask for 1 to 4096 particles at this object's current position and rotation. Each call keeps its own pose until the next fixed step, unless the emitter teleports. A full pool drops excess particles. On an object created inside a component query, bursts wait for the query to close and use the pose at their turn in the queue. An invalid count still throws immediately. A time scale of zero, a disabled emitter, or an object switched off directly or through a parent ignores the request.</p><p><strong>Exceptions</strong></p><ul><li><code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code>: The count is outside 1 to 4096.</li><li><code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code>: The object no longer exists.</li><li><code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>: The object has no Particle Emitter.</li><li><code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code>: Called outside the main thread or an allowed phase.</li><li><code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code>: Particle emission is unavailable.</li></ul>
