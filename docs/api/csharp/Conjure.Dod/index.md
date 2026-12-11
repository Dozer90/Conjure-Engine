---
kind: csharp-namespace
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md)

# Conjure.Dod
<!-- doc-template:csharp-namespace -->

|---|---|
| Namespace | `Conjure.Dod` |
| Assembly | `Conjure.Managed` |

<!-- doc-content:purpose:start -->
Data-oriented access for scripts that work on many entities at once: queries that walk the matching entities chunk by chunk, with spans over each component's values.
<!-- doc-content:purpose:end -->

## Classes

| Class | Description |
|---|---|
| [`ComponentType<T>`](ComponentType-1.md) | The native component id of a mirror or [<code><a href="../Conjure/EcsComponentAttribute.html">EcsComponent</a></code>] struct, resolved once per type and per native handshake (NativeBridge.Generation: every start or shutdown of the script host may bring a registry with other ids). 0 means the mirror does not match the native layout: RequireId then throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code>, and 0 is never cached. |

## Structs

| Struct | Description |
|---|---|
| [`ChunkView`](ChunkView.md) | One chunk of a <code><a href="ComponentQuery.html">ComponentQuery</a></code>: spans over the native columns, valid only until the query's Dispose. |
| [`ComponentQuery`](ComponentQuery.md) | A structural-locked scope over every chunk holding the requested components and none of the excluded ones (the Begin overloads taking a <code><a href="QueryExclude.html">QueryExclude</a></code> or excluded ids). |
| [`QueryExclude`](QueryExclude.md) | The components a <code><a href="ComponentQuery.html">ComponentQuery</a></code> skips: an entity holding any of them is not visited (the <code>query_begin</code> exclusion list). |
| [`QueryReadOnly`](QueryReadOnly.md) | The components a <code><a href="ComponentQuery.html">ComponentQuery</a></code> only reads: their columns are not stamped as changed when the scope opens, so the change filters of the systems after it (transform propagation for <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code>) do not see a write that never happened, and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on them (<code><a href="ChunkView.html#function-getreadonly">ChunkView.GetReadOnly</a></code> reads them). |
