---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# instance.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/instance.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>One instance of a UI document: its document, its contract hash and its presentation store. A context creates and owns its instances; Game code names one by its <code><a href="handles/instance-handle.html">instance_handle</a></code>, never by pointer, and every call revalidates the handle.</p>

## Structs

| File | Description |
|---|---|
| [`instance_desc`](instance/instance-desc.md) | What a context needs to create an instance: the document it shows, the hash of its contract (7.5) and the store layout of its members in member-index order. The store is built from the layout during the call and the layout is not kept, so its <code>STRING</code> defaults need live only for the call. |

## Classes

| File | Description |
|---|---|
| [`ui_instance`](instance/ui-instance.md) | A live instance. Its address is stable while it lives only until the next create or destroy in its context, so callers keep the handle, not the pointer. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
