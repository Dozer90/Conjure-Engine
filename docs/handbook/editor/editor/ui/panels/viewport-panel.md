---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# viewport_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/viewport_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The Scene panel (registry name &quot;viewport&quot;, so a saved layout keeps it), drawn with the widget kit alone (the &quot;View-options strip&quot; and &quot;Scene overlays&quot; rows): the 32 px options strip, then the scene through the editor camera, drawn into an off-screen target the size of the picture and shown with <code>kit::picture</code>, with the input surface over it: the gizmo for the selection, click picking through <code>view.pick</code>, right-drag look, middle-drag pan and wheel zoom of the editor camera. The picture, the pick ray and the gizmo all use the editor camera and the picture&#x27;s rectangle, so what is clicked is what is seen. The gizmo&#x27;s tools (operation, space, snapping) are driven from the workspace&#x27;s toolbar through <code>gizmo()</code>; Q, W, E and R pick the operation (Select, Move, Rotate, Scale) while the panel is focused or hovered, no text field has the keyboard and no gizmo drag is open. A click picks in every tool, Select included (it draws no handles). With Select a press picks nothing yet: let go where it was, it is a click; moved past ImGui&#x27;s drag threshold it draws a box from where it began, also over an object, and letting go selects what the box takes in the user&#x27;s style (<code>editor_user_settings::boxSelection</code>, editor/core/box_select.h; #381). Shift adds to the selection, Ctrl switches each entity taken, both as held on letting go. While the box is drawn, the outlines are those of the selection it would make. It stops at the picture&#x27;s edge and goes on when the pointer leaves the panel; Escape, another application taking the keyboard, another scene or the panel being hidden give it up with the selection as it was. Over a gizmo handle the left button is the gizmo&#x27;s, while the wheel, F and a right or middle drag still move the camera. In 3D, Alt with left or right drag orbits the last visible focus or the current target. Without Alt, right turns in place, WASD and E/Q fly, Shift boosts and the wheel sets speed. A drag continues outside the picture. A right click without navigation opens the shared object menu on release, or offers creation at the asset drop point on a miss.</p>

## Structs

| File | Description |
|---|---|
| [`ui::viewport_panel::right_press`](viewport-panel/ui-viewport-panel-right-press.md) | The right button&#x27;s press that may still turn out to be a click, which opens the menu. |

## Classes

| File | Description |
|---|---|
| [`ui::viewport_panel`](viewport-panel/ui-viewport-panel.md) |  |

## Enumerations

### `ui::viewport_panel::camera_drag` {#symbol-ui-viewport-panel-camera-drag}

```cpp
enum class camera_drag : u8 {
    NONE = 0,
    RIGHT_BUTTON,
    ORBIT,
    MIDDLE_BUTTON
};
```

Right flies (pans in 2D), middle pans, Alt with left or right orbits.

## Forward Declarations

### `convex_hull_cache` {#symbol-convex-hull-cache}

```cpp
class convex_hull_cache;
```

### `render_view` {#symbol-render-view}

```cpp
struct render_view;
```

### `scene_view_items` {#symbol-scene-view-items}

```cpp
class scene_view_items;
```

### `ui::box_drag` {#symbol-ui-box-drag}

```cpp
struct box_drag;
```

### `ui::light_handles` {#symbol-ui-light-handles}

```cpp
class light_handles;
```

### `ui::scene_navigation` {#symbol-ui-scene-navigation}

```cpp
struct scene_navigation;
```

### `ui::scene_picture` {#symbol-ui-scene-picture}

```cpp
class scene_picture;
```

### `ui::viewport_outlines` {#symbol-ui-viewport-outlines}

```cpp
class viewport_outlines;
```

### `ui::viewport_particles` {#symbol-ui-viewport-particles}

```cpp
class viewport_particles;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="scene_view"></a>
<a id="structs-and-types"></a>
<a id="symbol-scene-view"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiviewport_panel"></a>
<a id="uiviewport_paneldraw_contents"></a>
<a id="uiviewport_paneldraw_scene_picture"></a>
<a id="uiviewport_paneldraw_snap_controls"></a>
<a id="uiviewport_paneldraw_toolbar"></a>
<a id="uiviewport_panelgizmo"></a>
<a id="uiviewport_panelhandle_camera_input"></a>
<a id="uiviewport_panelmgizmo"></a>
<a id="uiviewport_panelmpicks"></a>
<a id="uiviewport_panelmpicturesdrawn"></a>
<a id="uiviewport_panelmrectmin"></a>
<a id="uiviewport_panelmrectsize"></a>
<a id="uiviewport_panelmscenetexture"></a>
<a id="uiviewport_panelmsceneview"></a>
<a id="uiviewport_panelmtargetfailurelogged"></a>
<a id="uiviewport_panelmtextureowner"></a>
<a id="uiviewport_panelpick_at"></a>
<a id="uiviewport_panelpick_count"></a>
<a id="uiviewport_panelpictures_drawn"></a>
<a id="uiviewport_panelrect_min"></a>
<a id="uiviewport_panelrect_size"></a>
<a id="uiviewport_panelviewport_panel"></a>
<a id="uiviewport_panelviewport_panel_1"></a>
<a id="variables-and-properties"></a>
<a id="viewport_panel"></a>
<a id="viewport_paneldraw_contents"></a>
<a id="viewport_paneldraw_scene_picture"></a>
<a id="viewport_paneldraw_snap_controls"></a>
<a id="viewport_paneldraw_toolbar"></a>
<a id="viewport_panelgizmo"></a>
<a id="viewport_panelhandle_camera_input"></a>
<a id="viewport_panelmgizmo"></a>
<a id="viewport_panelmpicks"></a>
<a id="viewport_panelmpicturesdrawn"></a>
<a id="viewport_panelmrectmin"></a>
<a id="viewport_panelmrectsize"></a>
<a id="viewport_panelmscenetexture"></a>
<a id="viewport_panelmsceneview"></a>
<a id="viewport_panelmtargetfailurelogged"></a>
<a id="viewport_panelmtextureowner"></a>
<a id="viewport_panelpick_at"></a>
<a id="viewport_panelpick_count"></a>
<a id="viewport_panelpictures_drawn"></a>
<a id="viewport_panelrect_min"></a>
<a id="viewport_panelrect_size"></a>
<a id="viewport_panelviewport_panel"></a>
<a id="viewport_panelviewport_panel_1"></a>
<!-- doc-legacy-anchors:end -->
