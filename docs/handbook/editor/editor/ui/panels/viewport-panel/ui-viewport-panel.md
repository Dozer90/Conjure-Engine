---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [viewport_panel.h](../viewport-panel.md)

# ui::viewport_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/viewport_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/viewport_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API viewport_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::viewport_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">viewport_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~viewport_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">AMBIENT_<wbr>OCCLUSION_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Ambient occlusion"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">BOUNDS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"bounds"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CAMERA_<wbr>FRAME_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"camera_frame"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CAMERA_<wbr>LABEL_<wbr>CAPACITY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">64</span></code></td><td>The longest camera frame label kept between the frame&#x27;s drawing and its placement among the overlays, in bytes (the overlays&#x27; text capacity: <code>format_camera_label</code> cuts a longer name with an ellipsis).</td></tr>
<tr><td>public</td><td><code class="signature">CPU_FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">30</span></code></td><td>How many frames the stats chip&#x27;s CPU time averages over (half a second at 60 Hz), so it reads steadily.</td></tr>
<tr><td>public</td><td><code class="signature">CURSOR_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"cursor"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">GIZMOS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"gizmos"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">GRID_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"grid"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ICONS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"icons"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">INFO_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"info"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">LIT_ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Lit"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBoundsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Bounds<wbr>Partial</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBox</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">box_<wbr>drag</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBoxGathers</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCameraDrag</code></td><td><code class="signature"><a href="../viewport-panel.html#symbol-ui-viewport-panel-camera-drag">camera_drag</a></code></td><td><code class="signature">camera_<wbr>drag::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCameraFrame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Camera<wbr>Frame<wbr>Corners</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>math::<wbr>vec2,<wbr> <span class="mi">4</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCameraLabel</code></td><td><code class="signature">std::<wbr>array&lt;<wbr><span class="k">char</span>,<wbr> CAMERA_<wbr>LABEL_<wbr>CAPACITY&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Camera<wbr>Label<wbr>Length</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Colliders<wbr>Drawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Colliders<wbr>Partial</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorPoint</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../../../engine/core/math/glm-types.html#symbol-vec3">math::<wbr>vec3</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drawn<wbr>Since<wbr>Update</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropHit</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Exposure<wbr>Save<wbr>Warned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGameKeys</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGizmo</code></td><td><code class="signature"><a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGridLines</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHoldPicture</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHulls</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">convex_<wbr>hull_<wbr>cache</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIconScale</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mItems</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">scene_<wbr>view_<wbr>items</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Light<wbr>Handles</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">light_<wbr>handles</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuAnchor</code></td><td><code class="signature"><a href="../../../kit/layout/kit-rect.html">kit::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuMoment</code></td><td><code class="signature"><a href="../../../protocol/protocol-message/scene-moment.html">scene_moment</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Position</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Supported</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuTarget</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavigation</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">scene_<wbr>navigation</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Navigation<wbr>Keys</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Object<wbr>Shapes<wbr>Drawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Object<wbr>Shapes<wbr>Partial</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Options<wbr>Save<wbr>Warned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOutlines</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Outline<wbr>Visits</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mParticles</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">viewport_<wbr>particles</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPicks</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPicture</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">scene_<wbr>picture</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pictures<wbr>Drawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRectMin</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRectSize</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>(<span class="mi">1.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Request<wbr>Rename</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Request<wbr>Reveal</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRightPress</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="ui-viewport-panel-right-press.html">right_<wbr>press</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRinged</code></td><td><code class="signature">std::vector&lt;<a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneKeys</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selected<wbr>Marks</code></td><td><code class="signature">std::vector&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelection</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../viewport-panel.html">viewport_<wbr>outlines</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mShown</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Surface<wbr>Active</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Workspace<wbr>Shortcuts</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_SCENE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_scene"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ORTHOGRAPHIC_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"orthographic"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PHYSICS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"physics"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PICTURE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"picture"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SELECTION_<wbr>BOX_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"selection_box"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SHADED_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"shaded"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SHADED_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"shaded_menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SPEED_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"fly.speed"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STATS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"stats"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">STRIP_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"options"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SURFACE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"surface"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">TWO_D_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"2d"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">VIEW_<wbr>AXES_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"view_axes"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `bounds_drawn` {#function-bounds-drawn}

<div class="function-declaration" id="function-bounds-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> bounds_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The entities whose bounds the last frame drew whole (Bounds): 0 with the flag off.</p>

#### `box_gathers` {#function-box-gathers}

<div class="function-declaration" id="function-box-gathers-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> box_gathers() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Counts candidate gathers at the start of a drag, on preview refreshes, and on release. An ordinary preview reuses its candidates when only the pointer moves. A precise preview queries them again.</p>

#### `camera_frame_drawn` {#function-camera-frame-drawn}

<div class="function-declaration" id="function-camera-frame-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> camera_frame_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the last frame drew the game camera&#x27;s frame (an orthographic camera whose view lies in front of the editor camera).</p>

#### `colliders_drawn` {#function-colliders-drawn}

<div class="function-declaration" id="function-colliders-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> colliders_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The bodies and characters whose collision shapes the last frame drew whole (Physics): 0 with the flag off.</p>

#### `cursor_point` {#function-cursor-point}

<div class="function-declaration" id="function-cursor-point-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../../../../../engine/core/math/glm-types.html#symbol-vec3">math::vec3</a>&gt; &amp;cursor_point() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The world point the cursor chip showed in the last frame: where the pointer&#x27;s ray met the 2D view&#x27;s plane or the 3D view&#x27;s ground; nullopt while Info was off (no cursor chip), the pointer was off the picture or met neither.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Begins the window flush and fixed (<code>panel_shell::set_flush</code>, <code>set_scrollable(false)</code>): the options strip and the picture fill the panel to its edges, and the wheel is the camera&#x27;s, never a scroll.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `end_navigation` {#function-end-navigation}

<div class="function-declaration" id="function-end-navigation-1"><pre><code><span class="k">void</span> end_navigation(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Release a Scene pointer and finish any speed change before the workspace closes.</p>

#### `gizmo` {#function-gizmo}

<div class="function-declaration" id="function-gizmo-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a> &amp;gizmo() <span class="k">noexcept</span>;</code></pre></div>

<p>The gizmo of this panel: the workspace&#x27;s toolbar sets its operation, space and snapping.</p>

#### `grid_lines_drawn` {#function-grid-lines-drawn}

<div class="function-declaration" id="function-grid-lines-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> grid_lines_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The grid lines the last frame drew (Grid, with a scene): 0 with the flag off.</p>

#### `is_drawing_box` {#function-is-drawing-box}

<div class="function-declaration" id="function-is-drawing-box-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_drawing_box() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a box is drawn: a press with the Select tool that has moved, not yet let go.</p>

#### `is_shown` {#function-is-shown}

<div class="function-declaration" id="function-is-shown-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_shown() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the window was visible in the frame before the last <code><a href="#function-update-1">update</a>()</code> (an open panel whose tab is behind another one is not).</p>

#### `object_shapes_drawn` {#function-object-shapes-drawn}

<div class="function-declaration" id="function-object-shapes-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> object_shapes_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The lights and cameras whose shapes the last frame drew whole (Icons): 0 with the flag off.</p>

#### `outline_count` {#function-outline-count}

<div class="function-declaration" id="function-outline-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> outline_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The selection boxes drawn over the last picture, excluding silhouettes drawn into it.</p>

#### `outline_visits` {#function-outline-visits}

<div class="function-declaration" id="function-outline-visits-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> outline_visits() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The selected entities considered for boxes over the last picture, at most <code>MAX_SELECTION_VISITS</code> (<code>scene_overlays.h</code>). The silhouettes in the picture cover the whole selection.</p>

#### `pick_at` {#function-pick-at}

<div class="function-declaration" id="function-pick-at-1"><pre><code><span class="k">void</span> pick_at(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;viewportUv,
    <span class="k">bool</span> additive);</code></pre></div>

<p>Picks at a viewport position (0..1) and updates the selection; public so tests drive it.</p>

#### `pick_count` {#function-pick-count}

<div class="function-declaration" id="function-pick-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> pick_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `pictures_drawn` {#function-pictures-drawn}

<div class="function-declaration" id="function-pictures-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> pictures_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Frames in which the panel showed the scene through the editor camera; stays 0 where no ImGui renderer exists to show it (headless, the <code>null</code> device).</p>

#### `rect_min` {#function-rect-min}

<div class="function-declaration" id="function-rect-min-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rect_min() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The picture&#x27;s rectangle of the last frame (screen pixels): below the options strip, to the window&#x27;s bottom.</p>

#### `rect_size` {#function-rect-size}

<div class="function-declaration" id="function-rect-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;rect_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `shown_texture` {#function-shown-texture}

<div class="function-declaration" id="function-shown-texture-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> shown_texture() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui texture id the picture is shown with this frame (<code>scene_picture::shown_texture</code>): what <code>kit::picture</code> draws; 0 while there is none to draw (no ImGui renderer, no target yet).</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

<p>Runs every frame, open or not, before the panels draw. Ends a gizmo drag (and its undo transaction) when the window was not visible in the last frame: a docked tab switched away or a closed panel cannot finish the drag itself. Queues the editor camera&#x27;s picture for this frame, in the editor context&#x27;s shading mode (<code>current_shading_mode</code>), while the panel is open and has been laid out once.</p>

#### `views_submitted` {#function-views-submitted}

<div class="function-declaration" id="function-views-submitted-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u64">u64</a> views_submitted() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Frames for which the editor camera&#x27;s view was queued with the renderer; 0 without a renderer.</p>

### Private

#### `begin_orbit` {#function-begin-orbit}

<div class="function-declaration" id="function-begin-orbit-1"><pre><code><span class="k">void</span> begin_orbit(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> right);</code></pre></div>

#### `clear_picture_input` {#function-clear-picture-input}

<div class="function-declaration" id="function-clear-picture-input-1"><pre><code><span class="k">void</span> clear_picture_input(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `context_click` {#function-context-click}

<div class="function-declaration" id="function-context-click-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; context_click(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> hovered);</code></pre></div>

#### `draw_box` {#function-draw-box}

<div class="function-declaration" id="function-draw-box-1"><pre><code><span class="k">void</span> draw_box(
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_camera_frame` {#function-draw-camera-frame}

<div class="function-declaration" id="function-draw-camera-frame-1"><pre><code><span class="k">void</span> draw_camera_frame(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_camera_label` {#function-draw-camera-label}

<div class="function-declaration" id="function-draw-camera-label-1"><pre><code><span class="k">void</span> draw_camera_label(
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture,
    std::span&lt;<span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a>&gt; taken);</code></pre></div>

#### `draw_editor_overlays` {#function-draw-editor-overlays}

<div class="function-declaration" id="function-draw-editor-overlays-1"><pre><code><span class="k">void</span> draw_editor_overlays(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_gizmo` {#function-draw-gizmo}

<div class="function-declaration" id="function-draw-gizmo-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_gizmo(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_grid` {#function-draw-grid}

<div class="function-declaration" id="function-draw-grid-1"><pre><code><span class="k">void</span> draw_grid(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_light_handles` {#function-draw-light-handles}

<div class="function-declaration" id="function-draw-light-handles-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_light_handles(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture,
    <span class="k">bool</span> canPress);</code></pre></div>

#### `draw_object_shapes` {#function-draw-object-shapes}

<div class="function-declaration" id="function-draw-object-shapes-1"><pre><code><span class="k">void</span> draw_object_shapes(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

<p>What each light reaches and each camera sees, around its icon and in the icon&#x27;s colour: faint, and at full strength for a selected one. A point light&#x27;s shows only then.</p>

#### `draw_options_strip` {#function-draw-options-strip}

<div class="function-declaration" id="function-draw-options-strip-1"><pre><code><span class="k">void</span> draw_options_strip(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;strip);</code></pre></div>

#### `draw_overlays` {#function-draw-overlays}

<div class="function-declaration" id="function-draw-overlays-1"><pre><code><span class="k">void</span> draw_overlays(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture,
    <span class="k">bool</span> hovered);</code></pre></div>

#### `draw_scene_icon` {#function-draw-scene-icon}

<div class="function-declaration" id="function-draw-scene-icon-1"><pre><code><span class="k">void</span> draw_scene_icon(
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> mark,
    <span class="k">bool</span> selected,
    <span class="k">bool</span> show) <span class="k">const</span>;</code></pre></div>

#### `draw_scene_marks` {#function-draw-scene-marks}

<div class="function-declaration" id="function-draw-scene-marks-1"><pre><code><span class="k">void</span> draw_scene_marks(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_scene_tools` {#function-draw-scene-tools}

<div class="function-declaration" id="function-draw-scene-tools-1"><pre><code><span class="k">void</span> draw_scene_tools(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_selected_icons` {#function-draw-selected-icons}

<div class="function-declaration" id="function-draw-selected-icons-1"><pre><code><span class="k">void</span> draw_selected_icons(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_shading_menu` {#function-draw-shading-menu}

<div class="function-declaration" id="function-draw-shading-menu-1"><pre><code><span class="k">void</span> draw_shading_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_view_axes` {#function-draw-view-axes}

<div class="function-declaration" id="function-draw-view-axes-1"><pre><code><span class="k">void</span> draw_view_axes(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `draw_view_options` {#function-draw-view-options}

<div class="function-declaration" id="function-draw-view-options-1"><pre><code><span class="k">void</span> draw_view_options(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;disc,
    <span class="k">bool</span> twoD);</code></pre></div>

#### `find_drop_target` {#function-find-drop-target}

<div class="function-declaration" id="function-find-drop-target-1"><pre><code><span class="k">void</span> find_drop_target(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `finish_box` {#function-finish-box}

<div class="function-declaration" id="function-finish-box-1"><pre><code><span class="k">void</span> finish_box(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `handle_camera_input` {#function-handle-camera-input}

<div class="function-declaration" id="function-handle-camera-input-1"><pre><code><span class="k">void</span> handle_camera_input(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> hovered,
    <span class="k">bool</span> surfaceActive);</code></pre></div>

#### `handle_tool_shortcuts` {#function-handle-tool-shortcuts}

<div class="function-declaration" id="function-handle-tool-shortcuts-1"><pre><code><span class="k">void</span> handle_tool_shortcuts();</code></pre></div>

#### `pick_target` {#function-pick-target}

<div class="function-declaration" id="function-pick-target-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a>&gt; pick_target(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;uv,
    <span class="k">bool</span> projected = false);</code></pre></div>

#### `prepare_outline` {#function-prepare-outline}

<div class="function-declaration" id="function-prepare-outline-1"><pre><code><span class="k">void</span> prepare_outline(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/renderer/render-scene/render-view.html">renderer::render_view</a> &amp;view);</code></pre></div>

#### `project_marks` {#function-project-marks}

<div class="function-declaration" id="function-project-marks-1"><pre><code><span class="k">void</span> project_marks(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `shows_light_handles` {#function-shows-light-handles}

<div class="function-declaration" id="function-shows-light-handles-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> shows_light_handles(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

#### `shows_selected` {#function-shows-selected}

<div class="function-declaration" id="function-shows-selected-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> shows_selected(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a> &amp;guid) <span class="k">const</span>;</code></pre></div>

<p>True for a selected entity, or one the box being drawn would select.</p>

#### `slide_icon_size` {#function-slide-icon-size}

<div class="function-declaration" id="function-slide-icon-size-1"><pre><code><span class="k">bool</span> slide_icon_size(
    <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> &amp;size,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;track,
    <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> start,
    <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> end);</code></pre></div>

#### `update_box` {#function-update-box}

<div class="function-declaration" id="function-update-box-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a>&gt; update_box(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;picture);</code></pre></div>

#### `update_context_menu` {#function-update-context-menu}

<div class="function-declaration" id="function-update-context-menu-1"><pre><code><span class="k">void</span> update_context_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> hovered);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-draw-scene-picture"></a>
<a id="function-draw-scene-picture-1"></a>
<a id="function-draw-snap-controls"></a>
<a id="function-draw-snap-controls-1"></a>
<a id="function-draw-toolbar"></a>
<a id="function-draw-toolbar-1"></a>
<a id="function-find-script-target"></a>
<a id="function-find-script-target-1"></a>
<a id="function-icon"></a>
<a id="function-icon-1"></a>
<!-- doc-legacy-anchors:end -->
