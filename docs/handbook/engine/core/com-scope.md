---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# com_scope.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/com_scope.h` |
| C++ guides | [Processes, libraries and images](guides/system.md) |

<p>Sets up COM on the calling thread, multithreaded, and takes it back when the scope ends. A thread that already has COM keeps the mode it has: with the same mode the scope nests, with the other one it does nothing. Destroy it on the thread that made it, before any scope made earlier on that thread. Does nothing outside Windows.</p>



## Classes

| File | Description |
|---|---|
| [`com_scope`](com-scope/com-scope.md) | Sets up COM on the calling thread, multithreaded, and takes it back when the scope ends. A thread that already has COM keeps the mode it has: with the same mode the scope nests, with the other one it does nothing. Destroy it on the thread that made it, before any scope made earlier on that thread. Does nothing outside Windows. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
