---
kind: csharp-reference
---

[Create with Conjure](../index.md)

# C# API Reference
<!-- doc-template:csharp-reference -->

<!-- doc-content:purpose:start -->
Every type your C# scripts can use, with its members and what each one does. The pages are generated from the C# SDK itself: each declaration is the one your IDE shows, and each description is the documentation comment behind its tooltip.
<!-- doc-content:purpose:end -->

## Namespaces

| Namespace | Types | Description |
|---|---|---|
| [`Conjure`](Conjure/index.md) | 72 | The core of scripting: entities and the scripts on them, the scene, input, time, physics, audio, cameras, rendering settings, assets, prefabs, modules and diagnostics. |
| [`Conjure.Components`](Conjure.Components/index.md) | 51 | The engine's components as C# structs with the engine's own layout, so a script reads and writes them directly through an entity or a component query. |
| [`Conjure.Dod`](Conjure.Dod/index.md) | 5 | Data-oriented access for scripts that work on many entities at once: queries that walk the matching entities chunk by chunk, with spans over each component's values. |
| [`Conjure.Interop`](Conjure.Interop/index.md) | 7 | The few types of the scripting host that the rest of the API hands to scripts: asset ids, the script phases, the table of engine entries and the exceptions an engine call throws. |
