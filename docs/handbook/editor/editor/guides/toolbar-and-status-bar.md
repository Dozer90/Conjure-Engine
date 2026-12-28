[Editor](../../../editor.md) → [Editor Architecture](../../editor.md) → [The editor](index.md)

# The toolbar and the status bar
<!-- doc-template:guide -->

|---|---|
| Name | The toolbar and the status bar |
| Module | Editor |
| `#include` | `conjure/editor/protocol/protocol_server.h`, `conjure/editor/ui/panels/toolbar_panel.h`, `conjure/editor/ui/status_bar.h` |
| Overview | [User Interface](../../user-interface.md) |

<!-- doc-content:purpose:start -->
The two fixed bars of the editor window, around the docked panels: the toolbar under the menu bar
(`conjure/editor/ui/panels/toolbar_panel.h`) and the status bar along the bottom (`conjure/editor/ui/status_bar.h`).
Both are drawn with the [widget kit](widget-kit.md) alone. The status bar counts the agents connected to the AI
protocol through `protocol_server::agent_count()` (`conjure/editor/protocol/protocol_server.h`).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
What the status bar says about the AI protocol, read without drawing the bar, and how a test reads a toolbar control
from the kit's frame record. Adapted from `tests/editor/ui/test_status_bar.cpp`, which refreshes a bar and reads its
segments, and `tests/editor/ui/panels/test_toolbar_panel.cpp`, which finds the controls by their keys.

```cpp
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/ui/panels/toolbar_panel.h"
#include "conjure/editor/ui/status_bar.h"

#include <string>

using namespace conjure::editor;
using namespace conjure::editor::ui;

std::string describe_ai_port(editor_context &context) {
    status_bar bar = {};
    bar.refresh(context);                                   // rebuilds every segment's text; paints nothing
    if (!bar.online()) {
        return "No agent can reach the editor";             // the bar shows no AI segment at all
    }
    return std::string(bar.segment(status_segment::AI_PORT));  // "AI port 47820, 1 client"
}

// After a frame that drew the toolbar: is the Play/Pause toggle lit, as it is while the game is paused?
bool play_toggle_lit() {
    const kit::kit_context *current = kit::current();
    const kit::record_item *toggle = current != nullptr ? current->record().find(toolbar_panel::PLAY_KEY) : nullptr;
    return toggle != nullptr && toggle->fill == kit::colour_token::PLAY_SOFT;
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| If you want to... | Then use... |
|---|---|
| draw the bars | `toolbar_panel::draw(context, gizmo)` and `status_bar::draw(context)` inside a kit frame; the workspace does it every frame |
| do what a control does from a protocol client | send the command it sends: `play.start`, `play.pause`, `play.resume`, `play.step`, `play.stop`, `editor.layout.reset` |
| step a paused game by more than one fixed update | `play.step {"fixedSteps": n}` from a client; Step advances one |
| read what the status bar shows | `status_bar::segment(status_segment::AI_PORT)`, `listening()`, `agents()`, `online()` |
| find a control in a test | the kit's frame record, by the key constants (`toolbar_panel::PLAY_KEY`) |
| know how much of the window the bars take | `toolbar_panel::height()`, `status_bar::height()`; 0 without a kit context |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
| Name | Access | Purpose |
|---|---|---|
| `const char *toolbar_panel::WINDOW_NAME` | constant | the toolbar's ImGui window name, `"##conjure_toolbar"` |
| `std::string_view toolbar_panel::STRIP_KEY` | constant | the toolbar strip's key in the frame record, `"toolbar"` |
| `std::array<std::string_view, 4> toolbar_panel::TOOL_KEYS` | constant | the keys of Select, Move, Rotate, and Scale in the frame record (`"tool.select"`, `"tool.move"`, `"tool.rotate"`, `"tool.scale"`) |
| `std::string_view toolbar_panel::SPACE_KEY`, `SNAP_KEY`, `SNAP_STEP_KEY`, `PLAY_KEY`, `STEP_KEY`, `STOP_KEY`, `LAYOUT_KEY` | constant | the keys of the toolbar's other controls in the frame record; the step field is recorded under its hidden label, `"##snap.step"` |
| `std::string_view toolbar_panel::LAYOUT_MENU_KEY`, `LAYOUT_RESET_ITEM` | constant | the layouts menu and its Reset Layout row |
| `std::string_view toolbar_panel::CURRENT_LAYOUT` | constant | `"Default"`, the name of the editor's own layout, which Reset Layout brings back |
| `const char *status_bar::WINDOW_NAME` | constant | the status bar's ImGui window name, `"##conjure_status"` |
| `std::string_view status_bar::STRIP_KEY` | constant | the status strip's key in the frame record, `"status"` |
| `usize status_bar::FPS_FRAMES` | constant | how many of the latest frames the frame rate averages: 60 |
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## How the bars are drawn

Each bar is a `kit::viewport_bar`: a fixed window across the main viewport, not a dock node, so it cannot be
closed, undocked, or lost. It reserves its strip of the window, so the docked panels keep clear of it. The toolbar is
a `TOP` bar under the menu bar holding a `MAIN` `kit::toolbar_strip`, 41 px at 100 % with its line. The status bar
is a `BOTTOM` bar, 24 px at 100 %, holding a `kit::status_strip`, and keyboard navigation does not enter it. Both
draw inside a `kit::stock_canary_scope`, so a stock ImGui widget in them would show at once.

The workspace draws both bars every frame while a project is open, after the menu bar. The start screen, shown while
no project is open, has the menu bar alone. Both bars need a current kit context, which the editor's UI
layer provides: without one the toolbar draws nothing and the status bar only refreshes its texts. Once their texts
have their capacity, drawing the bars allocates nothing.

Every control has a tooltip, an accessible name, and a key in the kit's frame record, where tests find it. No
protocol command reads the frame record: a client does what a control does by sending the same command.

> [!WARNING]
> The toolbar centres its play group with two equal spacers, which use the last frame's widths. The group lands one
> frame after a width change and is hidden in the strip's first frame ([Containers](widget-kit.md#containers)).

## The toolbar

`toolbar_panel` lays out its controls left to right, with the play group centred between Snap and Layout:

```text
[Select Move Rotate Scale] [space] [Snap|step]      [Play/Pause Stop Step]      [Layout: Default]
```

| Control (key) | What it does |
|---|---|
| Select, Move, Rotate, Scale (`TOOL_KEYS`) | the Scene panel's gizmo tool, a segmented group of icons. Select draws no handles: a click in the Scene view still picks entities, and a drag draws a [box that selects several](workspace-ui.md#selecting-with-a-box). Move, the default, Rotate, and Scale show their gizmo. Q, W, E, and R choose them in the Scene panel |
| the space toggle (`SPACE_KEY`) | one icon, the globe in global space and the cube in local space. A click switches the gizmo between the world axes and the entity's own, and the tooltip names the space. It is never lit: neither space is an "on" state |
| Snap (`SNAP_KEY`) and its step (`SNAP_STEP_KEY`) | the magnet icon turns snapping on (lit in the accent) and off. The field joined to it edits the step of the gizmo's current tool: 0.01 to 100 for Select and Move, 1 to 180 degrees for Rotate, 0.01 to 10 for Scale. It is disabled while snapping is off |
| Play/Pause (`PLAY_KEY`) | one toggle. While editing it is Play, in the play colour, and starts the scene (`play.start`), as F5 does. While playing it is Pause and pauses the game (`play.pause`), as F5 does unless the game holds the mouse. While paused it is lit and resumes the game (`play.resume`), as F5 does |
| Stop (`STOP_KEY`) | ends play (`play.stop`) and returns to the edited scene, as Shift+F5 does; [pinned](../../../project-reference/glossary.md) values are kept |
| Step (`STEP_KEY`) | advances the game by one fixed update (`play.step {}`), as Play > Step does. A running game is paused first (`play.pause`, then `play.step`) |
| Layout (`LAYOUT_KEY`) | shows the layout in use: Default, one of the person's own by its name, or Custom after its own was removed. It opens the layouts menu: Default and Reset Layout send `editor.layout.reset`, so a reset always takes two clicks. Between them stand the person's own layouts, each with Update to Current, Rename..., and Remove, and Save Current Layout... ([The default layout and the menus](workspace-ui.md#the-default-layout-and-the-menus)) |

The lit controls show the play state, so no text beside them repeats it:

| Play state | Live controls |
|---|---|
| editing a scene | Play, in the play colour |
| editing, no scene | none of the three |
| playing | Pause, Stop, and Step |
| paused | Pause (lit), Stop, and Step |

- **The gizmo controls.** The tools, the space toggle, and Snap drive the gizmo of the Scene panel, which the
  workspace passes to `draw()`. While that panel does not exist they show their defaults, disabled.
- **Commands.** The play controls and both resets send a command from the UI client, so it is validated and announced
  like a protocol request. The tools, Snap, and a person's own layouts are UI state and send none. The keyboard
  shortcuts (Ctrl+Z, Ctrl+Y, Ctrl+S, Ctrl+D, F, F5, Shift+F5, and Shift+F1) belong to the workspace, so they work
  whatever the toolbar shows. Undo and Redo live in the Edit menu, not on the toolbar.
- **Pins.** No toolbar control shows the pins of a play session: the Persist panel lists them and its tab counts
  them ([Persist in the workspace](workspace-ui.md#persist-in-the-workspace)).

## The status bar

`status_bar` is a 24 px strip on the theme's status fill, its segments 16 px apart without separators. It shows no
state text: the toolbar's lit controls show the play state, the dot beside the scene's name in the Hierarchy marks
unsaved changes ([Unsaved changes](workspace-ui.md#the-title-area-and-unsaved-changes)), and the Persist panel lists the
pins.

| Segment (`status_segment`) | Shows |
|---|---|
| `AI_PORT` | leads from the left, after the green dot, only while an AI transport is open: `AI port 47820` while the TCP port listens, then `, 1 client` or `, 3 clients` with agents; `AI stdio, 1 client` for a stdio agent while the TCP port is off. Empty, and not drawn, while no agent can reach the editor |
| `IMPORTS` | after the AI port, only while files wait for the import that the project's start put off: `Importing 1220 of 3400`, and `Importing 1220 of 3400: city.fbx (240 MB)` before a file of 16 MB or more, whose import holds the window up |
| `BUILD` | from the right: the build configuration, the graphics backend when one is known, and the GPU: `Debug · D3D12 · <adapter>`, or `Debug · no GPU` without an adapter |
| `FPS` | at the right edge: the frame rate and time over the last 60 frames (`60 fps · 16.7 ms`) in the code font; `-- fps` before the first frame was measured |

`refresh(context)` rebuilds every text into the same strings, and `draw(context)` refreshes and paints.

### Agents

An agent is a client of the AI protocol (see the [glossary](../../../project-reference/glossary.md)). The status bar
counts them with `protocol_server::agent_count()`, by these rules:

- **TCP clients** always present a token in their `session.hello`: the full-control token (the one the editor
  generated, or the one `--ai-token` set) or the inspect-only one
  ([Access tokens and the audit log](access-and-audit.md)). A TCP client counts only once its `session.hello`
  carried a valid token.
- **A stdio client** needs a token only when one was set (`--ai-token` or `--ai-inspect-token`). Then it counts
  only after a valid `session.hello` too; otherwise it counts from the poll that accepts it.
- **In-process clients**, such as the editor's own AI Session panel, never count.
- A client the server is disconnecting no longer counts.

So a connection that never says hello, such as a port scanner or a health probe, leaves the bar at the bare
`AI port 47820`. A stdio agent while the TCP port is off (`--ai-stdio --ai-port 0`) shows as `AI stdio, 1 client`,
with the dot. With neither a listening port nor an agent, the bar shows no AI segment at all: nothing can reach the
editor, so there is nothing to report. The same count is the `agents` member of `editor.state`
([The AI control protocol](ai-protocol.md)).
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
| Signature | Purpose |
|---|---|
| `void toolbar_panel::draw(editor_context &, gizmo_controller *)` | draw the toolbar; `gizmo` is the Scene panel's, or nullptr |
| `static f32 toolbar_panel::height()` | the toolbar's height at the kit's scale, its line included |
| `void status_bar::draw(editor_context &context)` | refreshes the texts and paints the bar |
| `void status_bar::refresh(editor_context &context)` | rebuilds the texts only |
| `std::string_view status_bar::segment(status_segment which) const` | what a segment shows: `AI_PORT`, `IMPORTS`, `BUILD`, or `FPS` |
| `bool status_bar::listening() const` | the TCP port listens |
| `usize status_bar::agents() const` | the agents connected |
| `bool status_bar::online() const` | an AI transport is open, so the AI port segment and its dot show |
| `static f32 status_bar::height()` | the status bar's height at the kit's scale |
| `usize protocol_server::agent_count() const` | the connected agents, by the rules above |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [The widget kit](widget-kit.md), [Themes](themes.md), [The workspace UI](workspace-ui.md)
- C++ guide: [The AI control protocol](ai-protocol.md), [Access tokens and the audit log](access-and-audit.md), [Glossary](../../../project-reference/glossary.md)
- 🛠 Handbook: [User Interface](../../user-interface.md), [Editor Architecture](../../editor.md)
<!-- doc-content:related:end -->
