---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# store.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/store.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>The presentation store: every member of one instance, with the value the frontend sees (published), the value a writer staged this frame (pending) and the value published before the last change (previous). Backend, step-1, editor and protocol writes are staged and published together at step 3; step-4 frontend writes go straight to the published value. Sized once from the contract and never resized; a <code>STRING</code>, a <code>LOCALISED_TEXT</code>, a <code>RECORD</code> and a <code>LIST</code> member rotates three capacity-keeping buffers, so publishing copies nothing and a steady frame allocates nothing. A value is checked against its member&#x27;s type before it is kept (<code>check_value</code>), so what the store gives back always reads.</p>

## Structs

| File | Description |
|---|---|
| [`member_layout`](store/member-layout.md) | What the store needs of one member, in member-index order: its kind and type, its direction, the bytes a kind that views them reserves, and its default. A default&#x27;s bytes are the caller&#x27;s, only until the store is built. |
| [`presentation_store::byte_buffers`](store/presentation-store-byte-buffers.md) | The three buffers of a member whose kind views bytes, and its rows&#x27; type; publication rotates which one is pending, published and previous, so it copies nothing. |
| [`presentation_store::member_slot`](store/presentation-store-member-slot.md) |  |
| [`published_change`](store/published-change.md) | One member whose published value changed at a publication: the instance, the member, the origin, cause and writer of the value that won. The previous and current values are read from the store. |
| [`write_conflict`](store/write-conflict.md) | A step-1 user edit another writer replaced in the same frame (the entry naming both writers), seen at the publication that settles it, whether or not the final value changed the published one. |

## Classes

| File | Description |
|---|---|
| [`change_sink`](store/change-sink.md) | Receives what a publication settles, in member-index order within an instance (step 4.2 marks the dependents; the event queue raises a Changed occurrence for a member with a live subscription; the inspector&#x27;s value history records conflicts). For one member, <code>on_conflict</code> comes before <code>on_published</code>. A sink records what it is told and acts after the publication: it must not stage, create, destroy, register or publish on the context being published, nor stage into or publish the store (the context and the store assert on each). |
| [`presentation_store`](store/presentation-store.md) | The members of one instance and their staged and published values. Single-threaded: the owning context checks the calling thread before it reaches the store. |

## Enumerations

### `member_flags` {#symbol-member-flags}

```cpp
enum class member_flags : u8 {
    NONE = 0,
    PENDING = 1 << 0,       // a staged value waits for step 3
    CHANGED = 1 << 1,       // the published value changed in the frame that set it; read it only in that frame
    CONFLICT = 1 << 2       // a staged step-1 edit was replaced by another writer's value this frame (5.2)
};
```

The state bits of one member.

## Macros

### `CONJURE_ENUM_FLAGS` {#symbol-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(member_flags)
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
