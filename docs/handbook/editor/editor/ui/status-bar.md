---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# status_bar.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/status_bar.h` |
| C++ guides | [The editor](../guides/index.md), [The toolbar and the status bar](../guides/toolbar-and-status-bar.md), [The workspace UI](../guides/workspace-ui.md) |

<p>The status bar (drawn with the widget kit): a fixed bar along the bottom of the editor window, not a dock node. It is the mockup&#x27;s status strip (24 px on the theme&#x27;s status fill, no separators): the leading segment from the left, the trailing ones from the right, 16 px apart.</p>



## Classes

| File | Description |
|---|---|
| [`ui::status_bar`](status-bar/ui-status-bar.md) |  |

## Enumerations

### `ui::status_segment` {#symbol-ui-status-segment}

```cpp
enum class status_segment : u8 {
    AI_PORT = 0,        // "AI port 47820", then ", 1 client" or ", 3 clients" with agents; "AI stdio, 1 client" for
                        // a stdio agent without the TCP server; "" (no segment) with neither
    IMPORTS,            // "Importing 1220 of 3400", then ": city.fbx (240 MB)" before a large file; "" (no segment)
                        // when nothing is left to import
    BUILD,              // "Debug · D3D12 · <GPU adapter>", or "Debug · no GPU"
    FPS,                // "60 fps · 16.7 ms" over the last 60 frames, "-- fps" before the first frame was measured
    COUNT
};
```

One segment of the status bar, in drawing order.

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
