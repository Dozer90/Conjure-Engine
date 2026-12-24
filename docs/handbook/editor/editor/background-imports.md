---
kind: header
---

[Editor](../../editor.md) → [Applications](../applications.md)

# background_imports.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/background_imports.h` |
| C++ guides | N/A |

<p>The imports a windowed editor puts off at its start. The engine imports the startup scene and what it uses, lists every other new or changed source in the asset database and never touches the list again; this object imports the rest between the editor&#x27;s frames, a few milliseconds a frame, on the main thread. One slow file still holds its frame up for as long as its import takes, so a large one is named on screen first.</p>

## Structs

| File | Description |
|---|---|
| [`background_imports::waiting_action`](background-imports/background-imports-waiting-action.md) |  |
| [`import_wait_status`](background-imports/import-wait-status.md) | An action that waits for listed imports, as its dialog shows it. |

## Classes

| File | Description |
|---|---|
| [`background_imports`](background-imports/background-imports.md) |  |

## Forward Declarations

### `clock` {#symbol-clock}

```cpp
class clock;
```

### `event_broadcaster` {#symbol-event-broadcaster}

```cpp
class event_broadcaster;
```

### `jobs::job_system` {#symbol-jobs-job-system}

```cpp
class job_system;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
