---
kind: csharp-namespace
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md)

# Conjure.Interop
<!-- doc-template:csharp-namespace -->

|---|---|
| Namespace | `Conjure.Interop` |
| Assembly | `Conjure.Managed`, `Conjure.Ui` |

<!-- doc-content:purpose:start -->
The few types of the scripting host that the rest of the API hands to scripts: asset ids, the script phases, the table of engine entries and the exceptions an engine call throws.
<!-- doc-content:purpose:end -->

## Classes

| Class | Description |
|---|---|
| [`AssetNotLoadedException`](AssetNotLoadedException.md) | The asset the call needs is not resident (<code><a href="BindingStatus.html#member-assetnotloaded">BindingStatus.AssetNotLoaded</a></code>): load it first. |
| [`ConjureNativeException`](ConjureNativeException.md) | A bindings entry failed with a status that has no closer .NET exception. |
| [`EntityNotAliveException`](EntityNotAliveException.md) | The entity of the call is not alive (<code><a href="BindingStatus.html#member-entitynotalive">BindingStatus.EntityNotAlive</a></code>). |

## Structs

| Struct | Description |
|---|---|
| [`UuidData`](UuidData.md) | A 128-bit id as the engine passes it: its two halves, most significant first. |

## Enumerations

| Enumeration | Description |
|---|---|
| [`BindingStatus`](BindingStatus.md) | Why an engine call failed: a failing call returns the negative of its code. |
| [`NativeFunction`](NativeFunction.md) | Index of every entry in the table (and in NativeApi). |
| [`ScriptPhase`](ScriptPhase.md) | The script phases the engine runs each frame, in order; <code><a href="../Conjure/Time.html#property-currentphase">Time.CurrentPhase</a></code> names the one running (Count outside them). |
