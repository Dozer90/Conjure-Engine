---
kind: header
---

[Engine](../../engine.md) → [Platform](../platform.md)

# file_picker.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/platform/file_picker.h` |
| C++ guides | N/A |

<p>The system&#x27;s file and folder picker of one window (the window must outlive it): <code>pick()</code> shows a dialog and waits.</p>

## Structs

| File | Description |
|---|---|
| [`file_picker_filter`](file-picker/file-picker-filter.md) | One entry of the dialog&#x27;s file-type list: its name and its extensions, without dots and a space apart (&quot;png jpg&quot;); &quot;*&quot; takes any file. |
| [`file_picker_request`](file-picker/file-picker-request.md) | What a dialog asks for. An empty folder is the system&#x27;s choice (kdialog&#x27;s: the working folder), as is one that does not exist; a relative one is taken against the working folder. |

## Classes

| File | Description |
|---|---|
| [`file_picker`](file-picker/file-picker.md) | The system&#x27;s file and folder picker of one window (the window must outlive it): <code>pick()</code> shows a dialog and waits. |

## Enumerations

### `file_picker_kind` {#symbol-file-picker-kind}

```cpp
enum class file_picker_kind : u8 {
    OPEN_FILE = 0,      // an existing file
    PICK_FOLDER         // an existing folder
};
```

What a dialog picks: an existing file or an existing folder.

## Forward Declarations

### `window` {#symbol-window}

```cpp
class window;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
