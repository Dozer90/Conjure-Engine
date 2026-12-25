---
kind: header
---

[Editor](../../editor.md) → [User Interface](../user-interface.md)

# kit_panel_desc.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit_panel_desc.h` |
| C++ guides | [Headless mode and the command model](guides/headless-and-commands.md), [The editor](guides/index.md), [The widget kit](guides/widget-kit.md) |

<p>A panel drawn with the widget kit. The editor registers it as &quot;&lt;module&gt;.&lt;name&gt;&quot;, the identity of its window and its key in the saved layout, so a new title keeps its place; the Window menu lists it by its title.</p>

## Structs

| File | Description |
|---|---|
| [`kit_drawer_desc`](kit-panel-desc/kit-drawer-desc.md) | A property drawer for the values of one reflected type, named as <code><a href="../../engine/core/reflect/type-info/reflect-type-info.html">core::reflect::type_info</a></code> names it. One module at a time may draw a type. |
| [`kit_icon_desc`](kit-panel-desc/kit-icon-desc.md) | An icon added to the kit&#x27;s registry while its module is loaded, under its name, for the module&#x27;s panels (their tab icon) and widgets. The SVG is the kit&#x27;s subset; a file the kit refuses, or a built-in icon&#x27;s name, is left out with a <code>WARN</code>, and a widget drawing it shows the crossed box. A name another attached module registers fails the attach with <code>REGISTRATION_CONFLICT</code>. |
| [`kit_panel_desc`](kit-panel-desc/kit-panel-desc.md) | A panel drawn with the widget kit. The editor registers it as &quot;&lt;module&gt;.&lt;name&gt;&quot;, the identity of its window and its key in the saved layout, so a new title keeps its place; the Window menu lists it by its title. |

## Type Aliases

### `kit_drawer_draw_fn` {#symbol-kit-drawer-draw-fn}

```cpp
using kit_drawer_draw_fn = bool (*)(kit::property_row *row, core::json::document *value, void *userData);
```

Draws one value of a drawer&#x27;s type with the kit in the property row the inspector opened for it (its values slot is the layout host while the row lives, <code>property_row::line</code> gives its value lines). <code>value</code> holds the value as reflection JSON; the callback edits it in place and returns <code>true</code> when it changed (a commit, or each frame of a drag), and the inspector writes it back through <code>component.set</code>. Each write is an undo step of its own, but for those of one drag: the kit&#x27;s fields report theirs, and a drawer that writes in several frames of a drag of its own calls <code>kit::report_drag</code> (kit/widget.h) in each of them. A text field writes on <code>committed</code>, never on <code>changed</code>. Main thread, inside an ImGui frame.

### `kit_panel_draw_fn` {#symbol-kit-panel-draw-fn}

```cpp
using kit_panel_draw_fn = void (*)(kit::panel_shell *shell, void *userData);
```

Draws a module panel&#x27;s body with the kit, every frame the panel&#x27;s window shows its contents. <code>shell</code> has begun the window, so the callback may add header actions, open the scrolling content (<code>begin_content</code>) and show a footer. Main thread, inside an ImGui frame, with the kit context current.

## Forward Declarations

### `json::document` {#symbol-json-document}

```cpp
class document;
```

### `kit::panel_shell` {#symbol-kit-panel-shell}

```cpp
class panel_shell;
```

### `kit::property_row` {#symbol-kit-property-row}

```cpp
class property_row;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
