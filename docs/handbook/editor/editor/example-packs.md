---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# example_packs.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/example_packs.h` |
| C++ guides | N/A |

<p>The editor&#x27;s per-user examples, independent of the open project. Main thread. The editor context keeps this service over project changes and cancels and joins transfers when it closes.</p>

## Structs

| File | Description |
|---|---|
| [`example_pack`](example-packs/example-pack.md) | One game in the list shipped with the editor. Its picture and descriptions are local even before the user clicks Download. Only an installed example contributes a template and starter items. |

## Classes

| File | Description |
|---|---|
| [`example_packs`](example-packs/example-packs.md) | The editor&#x27;s per-user examples, independent of the open project. Main thread. The editor context keeps this service over project changes and cancels and joins transfers when it closes. |

## Enumerations

### `example_state` {#symbol-example-state}

```cpp
enum class example_state : u8 {
    AVAILABLE,
    DOWNLOADING,
    INSTALLED
};
```

Which action an Example Projects row offers: Download, Cancel, or New Project and Uninstall.

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
