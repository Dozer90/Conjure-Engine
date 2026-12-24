---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# game_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/game_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The Game panel (registry name &quot;game&quot;), drawn with the widget kit: what the player would see. Every frame the panel is visible it draws the camera the engine shows first (the camera <code>engine::find_main_camera</code> names: an enabled camera, a main one before any other, then the highest priority, then world order; <code>view.screenshot</code>&#x27;s camera &quot;game&quot;) into a render target of its own at the picture&#x27;s size (the panel&#x27;s without an aspect ratio), with that camera&#x27;s post-processing and the debug lines the game draws, as the runtime presents it, and shows it as a <code>kit::picture</code> over black, the colour of game pixels nothing was drawn into, from edge to edge of the panel, which never scrolls. With an aspect ratio in the project (<code>project.json</code> &quot;<code>window.<a href="../../../../engine/engine/aspect-ratio/aspect-ratio.html">aspect_ratio</a></code>&quot;, read every frame, so a change shows at once) the picture is the largest of that shape in the panel, centred between black bars, exactly as the exported game&#x27;s window shows it (<code>engine::framed_picture</code>). No gizmo, no picking, no editor overlays. Playing or paused, the panel has the play border at its edge. While neither a camera nor a running game&#x27;s UI draws, the panel shows an empty state that says why, on its own background.</p>



## Classes

| File | Description |
|---|---|
| [`ui::game_panel`](game-panel/ui-game-panel.md) |  |

## Enumerations

### `ui::game_view_status` {#symbol-ui-game-view-status}

```cpp
enum class game_view_status : u8 {
    NO_SCENE = 0,       // no scene is open
    NO_CAMERA,          // the scene has no enabled camera
    CAMERA              // the game camera resolved
};
```

What the Game panel found to show in its last frame.

## Forward Declarations

### `ui::scene_picture` {#symbol-ui-scene-picture}

```cpp
class scene_picture;
```

## Functions

### Public

#### `ui::to_string` {#function-ui-to-string}

<div class="function-declaration" id="function-ui-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="game-panel.html#symbol-ui-game-view-status">game_view_status</a> status) <span class="k">noexcept</span>;</code></pre></div>

<p>The wire name of a status (&quot;<code>no_scene</code>&quot;, &quot;<code>no_camera</code>&quot;, &quot;camera&quot;).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
