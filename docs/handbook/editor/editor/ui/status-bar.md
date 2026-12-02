---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# status_bar.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/status_bar.h` |
| API ↗ | [The editor](../../../../api/editor/index.md), [The toolbar and the status bar](../../../../api/editor/toolbar-and-status-bar.md), [The workspace UI](../../../../api/editor/workspace-ui.md) |

<p>The status bar (drawn with the widget kit): a fixed bar along the bottom of the editor window, not a dock node. It is the mockup&#x27;s status strip (24 px on the theme&#x27;s status fill, no separators): the leading segments from the left, the trailing ones from the right, 16 px apart.</p>



## Classes

| File | Description |
|---|---|
| [`ui::status_bar`](status-bar/ui-status-bar.md) |  |

## Enumerations

### `ui::status_segment` {#symbol-ui-status-segment}

```cpp
enum class status_segment : u8 {
    AI_STATE = 0,       // "Connected" with an agent, "Ready" while the AI port listens without one; "" (no
                        // segment) while there is neither
    SCENE,              // "scenes/main.scene.json", then ", unsaved changes" while it has some; "No scene"
    PERSIST,            // "3 changes persist on Stop" while playing or paused with pins ("1 change persists ...");
                        // "" while editing or with nothing pinned
    AI_PORT,            // "AI port 47820", then ", 1 client" or ", 3 clients" with agents; "AI stdio, 1 client" for
                        // a stdio agent without the TCP server; "" (no segment) with neither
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
