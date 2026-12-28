---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# record.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/record.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The frame record: every kit widget submitted in a frame, in submission order, with its kind, ImGui id, key, rectangle, state, the tokens it was drawn with and the text it drew (the source text, never the private glyphs of a ligature). Tests compare it against the mockup&#x27;s geometry; later the AI protocol&#x27;s inspection and an accessibility bridge read it. <code><a href="kit-context/kit-kit-context.html">kit_context</a></code> keeps one and clears it at every <code>begin_frame</code>; clearing keeps the capacity, so steady frames record without allocating.</p>

## Structs

| File | Description |
|---|---|
| [`kit::record_item`](record/kit-record-item.md) | One recorded widget. The key and text live in the record (<code>key_of</code>, <code>text_of</code>). |

## Classes

| File | Description |
|---|---|
| [`kit::frame_record`](record/kit-frame-record.md) | The widgets of one frame. |

## Enumerations

### `kit::item_state_flags` {#symbol-kit-item-state-flags}

```cpp
enum class item_state_flags : u8 {
    NONE = 0,
    INTERACTIVE = 1 << 0,   // it ran ButtonBehavior
    VISIBLE = 1 << 1,       // ImGui did not clip it
    HOVERED = 1 << 2,
    HELD = 1 << 3,
    PRESSED = 1 << 4,
    FOCUSED = 1 << 5,       // the navigation focus is on it
    DISABLED = 1 << 6       // submitted inside a disabled_scope
};
```

What a recorded widget reported in its frame.

### `kit::widget_kind` {#symbol-kit-widget-kind}

```cpp
enum class widget_kind : u8 {
    CUSTOM = 0,
    BUTTON,
    ICON_BUTTON,
    TOGGLE,
    SEGMENTED,
    CHECKBOX,
    PIN_TOGGLE,
    BADGE,
    DOT,
    LABEL,                  // a text: TEXT is a Windows macro
    SEPARATOR,
    DROPDOWN,
    TEXT_FIELD,
    SEARCH_FIELD,
    NUMBER_FIELD,
    VECTOR_FIELD,
    COLOUR_SWATCH,
    ASSET_SLOT,
    CONTAINER,
    MENU,                   // a menu's title in a menu bar, or a row that opens a submenu
    MENU_ITEM,              // a menu item, in a popup or in a menu bar
    LIST_ROW,               // a row of a popup list
    DIALOG,                 // a modal dialog, recorded as its title row
    TREE_ROW,               // a row of a tree_view
    TABLE_HEADER,           // a header cell of a table_view (its resize handle too)
    TABLE_ROW,              // a row of a table_view
    LOG_ROW,                // a log line of a list_view
    HISTORY_ROW,            // a history entry of a list_view
    EMPTY_STATE,            // an empty_state, recorded with its line
    SECTION,                // a property_section, recorded as its header
    PROPERTY_ROW,           // a property_row, recorded with its label
    PROPERTY_GROUP,         // a property_group, recorded as its row
    OVERLAY,                // an overlay_card, a banner or a cut property label shown whole over its row
    PICTURE,                // a picture
    GRID_TILE,              // a tile of a grid_view
    PROGRESS,               // a progress bar, recorded with its label
    SPARKLINE,              // a sparkline, recorded with its label
    COLOUR_PICKER,          // a colour picker, recorded as its frame
    COLOUR_SLIDER,          // a picker's saturation and value area, a hue or alpha strip, a gradient's bar
    GRADIENT,               // a gradient stop editor, recorded as its frame
    GRADIENT_STOP,          // a stop's handle under a gradient's bar
    NAV_ROW,                // one page in the list at a settings window's left
    CHOICE_CARD,            // a choice shown as a card with a picture
    COUNT
};
```

The kind of a kit widget. Modules&#x27; own widgets are <code>CUSTOM</code>.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::NO_RECORD_ITEM"></a><code>kit::NO_RECORD_ITEM</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">0</span>xFFFFFFFFu</code> | The index <code>frame_record::add</code> returns when it records nothing. |

## Macros

### `kit::CONJURE_ENUM_FLAGS` {#symbol-kit-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(item_state_flags)
```

## Functions

### Public

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="record.html#symbol-kit-widget-kind">widget_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>The kind&#x27;s name in snake case (&quot;<code>icon_button</code>&quot;); &quot;&quot; outside the enumeration.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
