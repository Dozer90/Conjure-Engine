---
kind: header
---

[Editor](../../../editor.md) → [Widget Kit](../../widget-kit.md)

# tokens.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/kit/tokens.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md) |

<p>The widget kit&#x27;s tokens: the names widgets draw with instead of values. A colour token is a colour role of the theme, one of the derived states (never authored: a hovered fill moves towards the side its content lies on and a held fill away from it, each as far as everything drawn on it stays readable and visibly apart from the others, the disabled content and edge are dimmed towards the panel, and the accent fill is accent darkened or lightened until <code>accentText</code> reads on it, hovered included) or a fixed constant (the axis colours, which no theme changes). A metric is one of the mockup&#x27;s sizes in pixels at 100 % (bar heights, control sizes, paddings, gaps and the radii, which scale with the theme&#x27;s <code>metrics.rounding</code>), a type role one of the twelve text styles and a fill token one of the chrome fills. <code>make_token_set()</code> resolves all of them for one theme at one scale; nothing here includes ImGui.</p>

## Structs

| File | Description |
|---|---|
| [`kit::accent_fill_colours`](tokens/kit-accent-fill-colours.md) | The accent fill family (<code>ACCENT_FILL_TEXT</code>, <code>ACCENT_FILL</code>, <code>ACCENT_HOVERED</code>, <code>ACCENT_HELD</code>). |
| [`kit::content_contrast`](tokens/kit-content-contrast.md) | A colour a widget draws on a fill family (a label, a detail, an icon) and the contrast it keeps on each of the family&#x27;s fills: <code>MIN_TEXT_CONTRAST</code> for text, <code>MIN_ICON_CONTRAST</code> for an icon. |
| [`kit::state_steps`](tokens/kit-state-steps.md) | The hovered and held fills of a fill family. |
| [`kit::token_set`](tokens/kit-token-set.md) | Every token of one theme at one scale. |
| [`kit::tone_colours`](tokens/kit-tone-colours.md) | The three colours of a tone. |
| [`kit::type_spec`](tokens/kit-type-spec.md) | A type role&#x27;s face, weight, size and line height at 100 % with <code>fonts.size</code> 13 (<code>lineHeight</code> 0: the font&#x27;s own). |

## Enumerations

### `kit::colour_token` {#symbol-kit-colour-token}

```cpp
enum class colour_token : u8 {
    PANEL = 0,
    HEAD,
    SUNKEN,
    TABBAR,
    MENU,
    LINE,
    LINE2,
    CONTROL,
    CONTROL_LINE,
    BODY_TEXT,              // the role "text"
    STRONG,
    MUTED,
    FAINT,
    ACCENT,
    ACCENT_SOFT,
    ACCENT_TEXT,
    PLAY,
    PLAY_SOFT,
    PLAY_TEXT,
    PERSIST,
    PERSIST_SOFT,
    PREFAB,
    PREFAB_SOFT,
    PREFAB_LINE,
    SCRIPT,
    WARNING,
    ERR,                    // the role "error"
    OVERLAY,
    FRAME,
    STATUS_TEXT,            // chrome.status.text
    STATUS_DIM,
    CONTROL_HOVERED,        // derived: control towards accentSoft
    CONTROL_HELD,           // derived: control away from its text (between rest and hovered at that pole)
    GHOST_HOVERED,          // derived: a borderless control under the pointer
    ROW_HOVERED,            // derived: panel towards accentSoft
    SELECTED_HOVERED,       // derived: accentSoft towards accent
    FOCUS_RING,             // derived: accent
    SELECTED_HELD,          // derived: accentSoft away from accentText
    ACCENT_HOVERED,         // derived: ACCENT_FILL back towards its ink (a primary button, a ticked checkbox)
    ACCENT_HELD,            // derived: ACCENT_FILL further from its ink
    PLAY_HOVERED,           // derived: playSoft towards play (a play-toned control that is on)
    PLAY_HELD,
    PERSIST_HOVERED,        // derived: persistSoft towards persist (the entity pin, a pin that is on)
    PERSIST_HELD,
    DISABLED_TEXT,          // derived: faint dimmed towards panel (a disabled widget's content)
    DISABLED_LINE,          // derived: controlLine dimmed towards panel (a disabled widget's edge)
    ACCENT_FILL_TEXT,       // derived: the accent fill's ink, accentText (white or black where it cannot read)
    ACCENT_FILL,            // derived: accent with the lightness its ink reads on (a primary button, a tick box)
    GHOST_HELD,             // derived: a borderless control held, away from its text (between at that pole)
    ALERT_HOVERED,          // derived: a warning or error toned control under the pointer
    ALERT_HELD,             // derived: a warning or error toned control held
    ERROR_SOFT,             // derived: error dimmed (a framed error button at rest: Remove, Delete)
    ERROR_HOVERED,          // derived: errorSoft towards error
    ERROR_HELD,             // derived: errorSoft away from error
    POPUP,                  // derived: a popup's surface (menus, lists, tooltips), panel lifted towards its text
    POPUP_LINE,             // derived: a popup's edge and a menu's separators, line2 where it shows on both sides
    SHADE,                  // derived: black at the opacity that dims panel visibly (a modal's dim, a shadow)
    DIMMED_TEXT,            // derived: faint stepped away from text (a disabled entity's row, an undone entry)
    DROP_LINE,              // derived: accent where it shows on a row (a tree's drop marker off a selected row)
    SUNKEN_HELD,            // derived: a sunken box pressed (a clear checkbox's box, a FIELD dropdown), away from
                            // its text (the ghost's press at that pole)
    BAND_SCENE,             // derived: the bands of the asset tiles, one colour for each file type
    BAND_PREFAB,
    BAND_MODEL,
    BAND_TEXTURE,
    BAND_MATERIAL,
    BAND_ENVIRONMENT,
    BAND_SOUND,
    BAND_FONT,
    BAND_UI,
    BAND_SCRIPT,
    BAND_FILE,
    AXIS_X,                 // fixed constants
    AXIS_Y,
    AXIS_Z,
    AXIS_TEXT,
    AXIS_WIDGET_TEXT,
    ONLINE,
    CLEAR,                  // fully transparent
    COUNT
};
```

Every colour a kit widget may name: the theme&#x27;s roles, the derived states and the fixed constants.

### `kit::fill_token` {#symbol-kit-fill-token}

```cpp
enum class fill_token : u8 {
    TITLE = 0,
    TOOLBAR,
    STATUS,
    VIEWPORT,               // chrome.viewportBackdrop
    COUNT
};
```

The chrome areas a theme may fill with a gradient.

### `kit::metric` {#symbol-kit-metric}

```cpp
enum class metric : u8 {
    MENU_BAR = 0,           // 26: the menu bar
    TOOLBAR,                // 40: toolbar_strip MAIN
    SUB_STRIP,              // 32: toolbar_strip SUB, the view-options strip
    TOOL_ROW,               // 30: toolbar_strip TOOL, panel tool rows
    TAB_BAR,                // 28: dock tab bars
    HEADER,                 // 28: panel and section headers
    FOOTER,                 // 24: panel footers
    STATUS_BAR,             // 24
    TABLE_HEADER,           // 24
    TABLE_ROW,              // 30
    ROW,                    // 22: tree rows, property rows
    LOG_ROW,                // 19: console lines
    CONTROL_HEIGHT,         // 26: value buttons, the search field
    CONTROL_SMALL,          // 24: the small value buttons
    CONTROL_TINY,           // 22: fields, menu items, tool-row buttons
    ICON_BUTTON_WIDTH,      // 28
    ICON_BUTTON_HEIGHT,     // 26
    PLAY_BUTTON_WIDTH,      // 34
    HEADER_ACTION,          // 22: a header's square action button
    SEGMENT_HEIGHT,         // 30: a segmented group
    CHECKBOX,               // 14
    PIN,                    // 20: the pin toggle
    AXIS_TAG_WIDTH,         // 15: a vector component's tag
    THUMBNAIL,              // 72
    CAPTION_WIDTH,          // 76
    BADGE_HEIGHT,           // 15
    DOT,                    // 6: the change dot
    STATUS_DOT,             // 7: the connected dot
    SEPARATOR_HEIGHT,       // 20
    SCROLLBAR,              // 6
    ICON_XLARGE,            // 18: the toolbar's space toggle, the owner's icons
    ICON_LARGE,             // 16: tool and history icons
    ICON,                   // 14: tree and component icons
    ICON_SMALL,             // 12: tab, search and action icons
    ICON_TINY,              // 10: chevrons
    ICON_STATUS,            // 11: property row status column, tree row pin, status/overlay span icons
    PIN_ICON,               // 13
    PAD_CONTROL,            // 10: value buttons, menu items, bars
    PAD_FIELD,              // 6: fields, badges
    PAD_SEARCH,             // 8: the search field
    PAD_SEGMENT,            // 2: inside a segmented group
    PAD_TAB,                // 12: a dock tab's padding
    GAP_SEGMENT,            // 2: between a segmented group's buttons
    GAP_ROW,                // 6: property rows, tree rows, tabs, a button's parts
    GAP_TOOLBAR,            // 10
    GAP_STATUS,             // 16: between status bar segments
    GAP_SECTION_ROW,        // 5: between a section's rows
    GAP_HEADER,             // 8: inside headers and tool rows
    GAP_LOG,                // 10: between console columns
    GAP_CHECK,              // 5: a checkbox and its label, the status dot and its text
    GAP_VECTOR,             // 4: between a vector field's components (owner 2026-12-27)
    GAP_ICON_TEXT,          // 4: a status segment's icon and its text
    TREE_INDENT,            // 16: per depth
    TREE_INDENT_BASE,       // 6
    LABEL_WIDTH,            // 78: a property row's label slot
    LINE_WIDTH,             // 1: structural lines, borders, the focus ring
    OVERLINE,               // 2: the tab overline, the selection outline, the play border
    DASH,                   // 3: the dashes and gaps of a dashed outline (Add component, the camera frame)
    RADIUS_CHECKBOX,        // 3 (0.6 x metrics.rounding)
    RADIUS_FIELD,           // 4 (0.8 x): fields, rows, pins, axis tags, swatches
    RADIUS_CONTROL,         // 5 (1 x): buttons, the search field, chips, banners
    RADIUS_GROUP,           // 6 (1.2 x): segmented groups, the stats chip, thumbnails
    RADIUS_BADGE,           // 8 (1.6 x)
    RADIUS_PILL,            // 9 (1.8 x)
    COUNT
};
```

The mockup&#x27;s sizes, in pixels at 100 %. <code>metric_base_value()</code> gives each one&#x27;s base value.

### `kit::tone` {#symbol-kit-tone}

```cpp
enum class tone : u8 {
    NONE = 0,       // control, controlLine, text
    ACCENT,         // accentSoft, accent, accentText
    PLAY,           // playSoft, play, playText
    PERSIST,        // persistSoft, persist, persist (the inspector's entity pin)
    PREFAB,         // prefabSoft, prefabLine, strong (the prefab banner)
    WARNING,        // clear, warning, warning
    ERR             // clear, error, error
};
```

The emphasis of a widget: which family of roles its fill, edge and text come from.

### `kit::type_face` {#symbol-kit-type-face}

```cpp
enum class type_face : u8 {
    UI = 0,
    MONO
};
```

Which family a type role is set in: the theme&#x27;s <code>fonts.ui</code> or <code>fonts.mono</code>.

### `kit::type_role` {#symbol-kit-type-role}

```cpp
enum class type_role : u8 {
    CAPTION = 0,            // UI 400, 11 px (16): status bar, footers, captions, overlay text
    BODY,                   // UI 400, 12 px: rows, tabs, labels, text-valued fields
    CONTROL,                // UI 500, 12 px: buttons, menu items
    HEADING,                // UI 600, 12 px: panel and section headers
    TITLE,                  // UI 400, 13 px: the inspector's entity name
    BADGE,                  // UI 400, 10 px (15): tab badges
    AXIS,                   // UI 600, 10 px: axis tags, view-axes letters
    MONO,                   // code 400, 12 px: values, paths
    MONO_SMALL,             // code 400, 11 px (16): guid, stats and cursor chips, Persist paths
    LOG,                    // code 400, 11.5 px (19): console lines
    PAGE_TITLE,             // UI 600, 15 px (20): the title of a settings window's page
    GROUP_CAPTION,          // UI 600, 11 px (16): the caption over a group of pages
    COUNT
};
```

The twelve text styles. Colour is always a separate token.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-kit::ACCENT_FILL_CONTRAST_MARGIN"></a><code>kit::ACCENT_FILL_CONTRAST_MARGIN</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">0.1</span></code> | The accent fill: a primary button&#x27;s fill and a ticked checkbox&#x27;s box keep the theme&#x27;s own <code>accentText</code> as their ink, as a toggle that is on does, and the fill moves instead, along accent&#x27;s lightness line: its CIELAB lightness moved towards the pole away from the ink (0 under a light ink, 100 under a dark one) with its hue and chroma kept, the chroma lowered only as far as sRGB needs, so the fill keeps the accent&#x27;s colour where a mix towards black greyed it (accent&#x27;s other side of that line, towards the ink&#x27;s pole, counts as moving back). The hovered fill lies <code>ACCENT_HOVERED_STEP</code> nearer the ink than <code>ACCENT_FILL</code>, so <code>ACCENT_FILL</code> is the least of <code>ACCENT_FILL_STEPS</code> even steps of the lightness&#x27;s way to the pole at which <code>accentText</code> reaches <code>MIN_TEXT_CONTRAST</code> plus <code>ACCENT_FILL_CONTRAST_MARGIN</code> on the fill and on its hovered step (the margin keeps a level&#x27;s rounding of either colour on its way to the screen from dropping it below the minimum), or, where no step keeps the margin, the least at which both reach <code>MIN_TEXT_CONTRAST</code>: accent itself where <code>accentText</code> reads on it with the hover step taken (High contrast&#x27;s black on yellow). A hovered fill moved past <code>MAX_ACCENT_FILL_SHIFT</code> of the way to the pole reads as a dark or pale colour of its own, no longer as the accent: where <code>accentText</code> needs that much to reach <code>MIN_TEXT_CONTRAST</code> (a user theme&#x27;s mid grey), the ink is the better of white and black on accent instead. |
| <a id="variable-kit::ACCENT_FILL_STEPS"></a><code>kit::ACCENT_FILL_STEPS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">255</span></code> |  |
| <a id="variable-kit::ACCENT_HELD_STEP"></a><code>kit::ACCENT_HELD_STEP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">6.0</span></code> |  |
| <a id="variable-kit::ACCENT_HOVERED_STEP"></a><code>kit::ACCENT_HOVERED_STEP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">5.0</span></code> |  |
| <a id="variable-kit::AXIS_TEXT_COLOUR"></a><code>kit::AXIS_TEXT_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>x11, <span class="mi">0</span>x13, <span class="mi">0</span>x18, <span class="mi">0</span>xff}</code> |  |
| <a id="variable-kit::AXIS_WIDGET_TEXT_COLOUR"></a><code>kit::AXIS_WIDGET_TEXT_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>x1a, <span class="mi">0</span>x1c, <span class="mi">0</span>x21, <span class="mi">0</span>xff}</code> |  |
| <a id="variable-kit::AXIS_X_COLOUR"></a><code>kit::AXIS_X_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>xef, <span class="mi">0</span>x5b, <span class="mi">0</span>x4f, <span class="mi">0</span>xff}</code> | The fixed constants, the same in every theme: the axis colours, the text on an axis tag, the letters of the view-axes widget and the connected dot. |
| <a id="variable-kit::AXIS_Y_COLOUR"></a><code>kit::AXIS_Y_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>x4f, <span class="mi">0</span>xcf, <span class="mi">0</span>x6a, <span class="mi">0</span>xff}</code> |  |
| <a id="variable-kit::AXIS_Z_COLOUR"></a><code>kit::AXIS_Z_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>x4c, <span class="mi">0</span>x8d, <span class="mi">0</span>xff, <span class="mi">0</span>xff}</code> |  |
| <a id="variable-kit::BAND_COLOURS"></a><code>kit::BAND_COLOURS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>theme_<wbr>colour,<wbr> <span class="mi">11</span>&gt;</code> | <code class="signature">{{ {<span class="mi">0</span>xdc,<wbr> <span class="mi">0</span>x18,<wbr> <span class="mi">0</span>x16,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>x29,<wbr> <span class="mi">0</span>xdc,<wbr> <span class="mi">0</span>xfd,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>xf2,<wbr> <span class="mi">0</span>x88,<wbr> <span class="mi">0</span>x29,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>x71,<wbr> <span class="mi">0</span>xda,<wbr> <span class="mi">0</span>x80,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>xe5,<wbr> <span class="mi">0</span>x49,<wbr> <span class="mi">0</span>xdc,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>xf9,<wbr> <span class="mi">0</span>xdb,<wbr> <span class="mi">0</span>x2b,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>x8d,<wbr> <span class="mi">0</span>x53,<wbr> <span class="mi">0</span>xb1,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>x80,<wbr> <span class="mi">0</span>x66,<wbr> <span class="mi">0</span>x51,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>xec,<wbr> <span class="mi">0</span>xb2,<wbr> <span class="mi">0</span>xcb,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>xbe,<wbr> <span class="mi">0</span>xff,<wbr> <span class="mi">0</span>xdc,<wbr> <span class="mi">0</span>xff},<wbr> {<span class="mi">0</span>x94,<wbr> <span class="mi">0</span>x99,<wbr> <span class="mi">0</span>x9d,<wbr> <span class="mi">0</span>xff},<wbr> }}</code> | The bands of the asset tiles (#183), in the order of the <code>BAND_</code> tokens: scene, prefab, model, texture, material, environment, sound, font, UI document, script, any other file. A type has the same colour in every theme, so it is learnt once. They were searched for distance: any two of them, and any one and Midnight&#x27;s accent, lie at least 0.15 apart in OKLab, and 0.08 as someone with red or green blindness sees them. Beside the other ten and the accent only pale colours keep that, so the script&#x27;s is a pale green. A theme&#x27;s token is the colour itself where it keeps <code>MIN_ICON_CONTRAST</code> on panel and sunken, else moved towards the pole further from sunken until it does. |
| <a id="variable-kit::COLOUR_TOKEN_COUNT"></a><code>kit::COLOUR_TOKEN_COUNT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature">static_<wbr>cast&lt;<wbr><a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt;(colour_<wbr>token::<wbr>COUNT)</code> |  |
| <a id="variable-kit::CONTROL_HELD_MIX"></a><code>kit::CONTROL_HELD_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.35</span>f</code> |  |
| <a id="variable-kit::CONTROL_HOVERED_MIX"></a><code>kit::CONTROL_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.5</span>f</code> | The state rule every fill family follows (the one state rule): under the pointer a fill moves towards the side its content lies on, its ink (lighter under a light text, darker under a dark one), and held it moves the other way, away from the ink, so a press reads as pressed and the content&#x27;s contrast rises. Each step goes only as far as everything drawn on the fill keeps its contrast (the content guarantee): a control&#x27;s text, its muted detail and the Play button&#x27;s icon on <code>GHOST_HOVERED</code>, <code>CONTROL_HOVERED</code> and <code>CONTROL_HELD</code>, text on <code>ROW_HOVERED</code>, <code>accentText</code> on the selected steps. The hovered mixes go towards a partner that lies on the ink&#x27;s side: control towards accentSoft, a control that is on (accentSoft) towards accent. <code>GHOST_HOVERED</code> (control a quarter as far) and <code>ROW_HOVERED</code> (panel towards accentSoft) take their mix as far as their content reads, without the rule&#x27;s check of direction and step, which only the built-in themes&#x27; tests hold. The held mix is how far towards the pole away from the ink a fill goes: black under a light ink. <code>CONTROL_HELD</code> then goes on that way until it lies <code>MIN_HELD_STEP</code> from panel and head, the surfaces a framed control sits on, so a pressed button does not take the panel&#x27;s colour; a control at that pole (white under black text) goes past its hovered fill towards the ink instead. Only where no fill either way keeps its contents&#x27; contrast that far does it keep its held step. A ghost, clear at rest, takes <code>GHOST_HELD</code>, one fill for every surface it sits on (panel, head, sunken and <code>POPUP</code>): the least press there, the fill nearest the ink of the first ones on each surface&#x27;s line to that pole which lie <code>MIN_STATE_STEP</code> further from the ink than <code>GHOST_HOVERED</code> and than every surface (a surface at the pole: <code>MIN_STATE_STEP</code> from it), and <code>MIN_HELD_STEP</code> from panel, where most ghosts are pressed. Where none does (High contrast&#x27;s black surfaces), it is the first of the surfaces&#x27; held steps (<code>CONTROL_HELD_MIX</code>, the surface nearest that pole first), then of their steps between them and <code>GHOST_HOVERED</code>, that lies further from the ink than <code>GHOST_HOVERED</code> and, on each surface, either away from the ink or between it and <code>GHOST_HOVERED</code>, <code>MIN_STATE_STEP</code> from both: a surface at the pole takes the between step. Where none does (a user theme&#x27;s hover under 2 x <code>MIN_STATE_STEP</code> from a surface at the pole), it is the one whose smallest such step is largest, which falls short. The warning and error tones take steps of their own, <code>ALERT_HOVERED</code> and <code>ALERT_HELD</code>: the ghost&#x27;s, derived under warning and error. |
| <a id="variable-kit::DISABLED_LINE_MIX"></a><code>kit::DISABLED_LINE_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.5</span>f</code> |  |
| <a id="variable-kit::DISABLED_TEXT_MIX"></a><code>kit::DISABLED_TEXT_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.3</span>f</code> | The disabled look. <code>DISABLED_TEXT</code>, a disabled widget&#x27;s content, is faint moved this far towards panel, as far as it keeps, on every surface such content is drawn on (panel, head, sunken, control and <code>POPUP</code>), the contrast class faint is in there: <code>MIN_TEXT_CONTRAST</code> where faint reaches it (High contrast, whose faint #c4c4c4 is nearly its white text, gets #898989 at 6:1), else <code>MIN_FAINT_CONTRAST</code>, and never below faint where faint is below both (Midnight&#x27;s faint is 2.98:1 on control, so its disabled text stays faint). <code>DISABLED_LINE</code>, a disabled widget&#x27;s edge, is controlLine moved this far towards panel as far as it stays <code>MIN_STATE_STEP</code> from controlLine and from the fills it is drawn on and beside (control, panel, head and sunken): High contrast&#x27;s goes from #d9d9d9 to #6d6d6d, Midnight&#x27;s to #30343d (half way it was Midnight&#x27;s control colour, so a framed button lost its edge). A disabled widget&#x27;s text-coloured content and its edge are then visibly dimmer than at rest in every theme, and no rest look changes. |
| <a id="variable-kit::ERROR_SOFT_MIX"></a><code>kit::ERROR_SOFT_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.24</span>f</code> | <code>ERROR_SOFT</code>, the fill of a framed error button: this much of <code>error</code> over the pole away from it (black under a light red), pulled back until <code>error</code> keeps <code>MIN_TEXT_CONTRAST</code> on it. Without a fill the button looked disabled. Its hovered and held steps are the tones&#x27; (<code>TONE_HOVERED_MIX</code>, <code>TONE_HELD_MIX</code>). A ghost in the error tone stays clear at rest, as every ghost does. |
| <a id="variable-kit::FILL_TOKEN_COUNT"></a><code>kit::FILL_TOKEN_COUNT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature">static_<wbr>cast&lt;<wbr><a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt;(fill_<wbr>token::<wbr>COUNT)</code> |  |
| <a id="variable-kit::GHOST_HOVERED_MIX"></a><code>kit::GHOST_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.25</span>f</code> |  |
| <a id="variable-kit::HELD_BETWEEN_LEAST_MIX"></a><code>kit::HELD_BETWEEN_LEAST_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.5</span>f</code> |  |
| <a id="variable-kit::HELD_BETWEEN_MIX"></a><code>kit::HELD_BETWEEN_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.7</span>f</code> | The second fallback, for a held step that cannot move away from its ink: the fill already lies at that pole (High contrast&#x27;s black control and the black surfaces its ghosts sit on, under white text) or a content on that side keeps no room. Held then lies this far from rest towards hovered, so it differs from both and shows as a press on black (half way, #201c00, barely did, the v11 images): High contrast&#x27;s plain control goes from #000000 to #6c6000 hovered and #4c4300 held, a ghost there to #403800 and #2d2700. Where that lies under <code>MIN_STATE_STEP</code> from hovered (a hover near rest: white under black text), the mix comes back towards <code>HELD_BETWEEN_LEAST_MIX</code>, half way, in steps of 1 / <code>READABLE_MIX_STEPS</code> until it does. |
| <a id="variable-kit::INK_HOVERED_MIX"></a><code>kit::INK_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.12</span>f</code> | The hovered step of a fill whose partner does not lie on its ink&#x27;s side or shows no step from it (High contrast&#x27;s accent and accentSoft are one yellow): this far towards the ink&#x27;s pole instead, as far as every content keeps its contrast: High contrast&#x27;s controls that are on darken under the black text, #ffe100 to #e0c600 (its primary button, the same yellow at rest, to #e8cc00, <code>ACCENT_HOVERED_STEP</code> along its line). |
| <a id="variable-kit::KIT_BASE_FONT_SIZE"></a><code>kit::KIT_BASE_FONT_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">13.0</span>f</code> | The base font size the mockup&#x27;s sizes belong to: the kit&#x27;s scale is <code>fonts.size</code> over this times the UI scale. |
| <a id="variable-kit::LIFT_HELD_MIX"></a><code>kit::LIFT_HELD_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.6</span>f</code> |  |
| <a id="variable-kit::LIFT_HOVERED_MIX"></a><code>kit::LIFT_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.4</span>f</code> | The first fallback, for a fill whose hovered step cannot move towards its ink at all: the content nearest its minimum keeps no room that way (a user theme&#x27;s text at its minimum on its fill). Hovered and held both step away from that content instead, this far: towards white under a darker content and towards black under a lighter one (towards the other pole when the fill already lies at that one), still as far as every content keeps its contrast. No built-in theme takes it. |
| <a id="variable-kit::MAX_ACCENT_FILL_SHIFT"></a><code>kit::MAX_ACCENT_FILL_SHIFT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.5</span>f</code> |  |
| <a id="variable-kit::MAX_KIT_SCALE"></a><code>kit::MAX_KIT_SCALE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">6.0</span>f</code> |  |
| <a id="variable-kit::METRIC_COUNT"></a><code>kit::METRIC_COUNT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature">static_<wbr>cast&lt;<wbr><a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt;(metric::<wbr>COUNT)</code> |  |
| <a id="variable-kit::MIN_DIM_CONTRAST"></a><code>kit::MIN_DIM_CONTRAST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">2.5</span></code> | The dimmed look of content that is there but out of play: a disabled entity&#x27;s row in a tree, its name and its type icon alike, and an undone history entry. <code>DIMMED_TEXT</code> is faint where faint lies <code>MIN_DIM_CONTRAST</code> from text, so a dimmed row reads apart from its neighbours at a glance; else faint moved towards panel (away from text) in steps of 1 / <code>ACCENT_FILL_STEPS</code> until it does, as far as it keeps <code>MIN_FAINT_CONTRAST</code>, faint&#x27;s own floor and <code>MIN_ICON_CONTRAST</code> (a dimmed icon still reads), on panel, head and sunken. The five dark built-ins keep faint (2.90:1 to 3.58:1 from text); High contrast&#x27;s faint #c4c4c4, 1.74:1 from its white text, dims to #a3a3a3 (8.3:1 on its black panel). Derived, so a user theme gets it. |
| <a id="variable-kit::MIN_DROP_LINE_CONTRAST"></a><code>kit::MIN_DROP_LINE_CONTRAST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature">MIN_ICON_CONTRAST</code> | <code>DROP_LINE</code>, a tree&#x27;s drop marker where it lies over a row that is not selected: accent where it keeps <code>MIN_ICON_CONTRAST</code> on every fill such a row has (panel, under a clear row, <code>GHOST_HOVERED</code> and <code>GHOST_HELD</code>); else accent moved towards the pole further from panel in steps of 1 / <code>ACCENT_FILL_STEPS</code> until it does, or the step that comes nearest. Over a selected row the marker takes <code>ACCENT_TEXT</code>, the selected family&#x27;s one ink, which reads on <code>ACCENT_SOFT</code> and its steps (High contrast&#x27;s accent and accentSoft are one yellow). |
| <a id="variable-kit::MIN_HELD_STEP"></a><code>kit::MIN_HELD_STEP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">4.0</span></code> | The smallest CIEDE2000 difference a held fill keeps from its rest fill wherever it can move away from its ink: twice <code>MIN_STATE_STEP</code>, so a press reads at a glance where the held mix moves a fill near that pole only a little. The held step moves on towards the pole, in steps of 1 / <code>ACCENT_FILL_STEPS</code> of the way, until it lies this far from rest, or as far as the pole and the contents let it. A framed control&#x27;s held fill also lies this far from panel and head (<code>CONTROL_HELD</code>), and a ghost&#x27;s least press this far from panel (<code>GHOST_HELD</code>). |
| <a id="variable-kit::MIN_ICON_CONTRAST"></a><code>kit::MIN_ICON_CONTRAST</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">3.0</span></code> | The contrast an icon keeps on the fill it is drawn on (WCAG 2.1&#x27;s non-text contrast); text keeps <code>MIN_TEXT_CONTRAST</code>. A tick, a pin and the Play button&#x27;s triangle are icons. |
| <a id="variable-kit::MIN_KIT_SCALE"></a><code>kit::MIN_KIT_SCALE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.25</span>f</code> | The smallest and largest kit scale (<code>kit_scale</code> clamps to them). The tokens and the typography share the clamp, so the kit&#x27;s text never parts from the sizes measured around it. The font atlas grows with the kit scale times the display&#x27;s rasterizer density, and the typography keeps it within the GPU&#x27;s texture limit (<code>typography.h</code>). |
| <a id="variable-kit::MIN_STATE_STEP"></a><code>kit::MIN_STATE_STEP</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code> | <code class="signature"><span class="mi">2.0</span></code> | The smallest CIEDE2000 difference (<code>theme_colour_difference</code>) between two states of a fill family that has a hovered and a held step (control, ghost, selected, accent, play, persist): rest and hovered, hovered and held, rest and held. Two colours start to differ side by side at about 1, and the difference is seen at a glance from 2. Where the steps above cannot make a step that large, the family takes one of the two fallbacks below. |
| <a id="variable-kit::MOCKUP_ROUNDING"></a><code>kit::MOCKUP_ROUNDING</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">5.0</span>f</code> | The <code>metrics.rounding</code> the mockup&#x27;s radii were drawn with: a radius is its base value times the theme&#x27;s rounding over this, so rounding 0 squares every corner. |
| <a id="variable-kit::ONLINE_COLOUR"></a><code>kit::ONLINE_COLOUR</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../theme/theme-colour.html">theme_<wbr>colour</a></code> | <code class="signature">{<span class="mi">0</span>x4f, <span class="mi">0</span>xcf, <span class="mi">0</span>x6a, <span class="mi">0</span>xff}</code> |  |
| <a id="variable-kit::ROW_HOVERED_MIX"></a><code>kit::ROW_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.4</span>f</code> |  |
| <a id="variable-kit::SELECTED_HELD_MIX"></a><code>kit::SELECTED_HELD_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.3</span>f</code> | The held step of a control that is on (<code>SELECTED_HELD</code>), and the two steps of the tones&#x27; soft fills and of the accent fill (every state a widget draws is derived), by the same rule. Each soft fill moves towards its strong colour under the pointer (<code>PLAY_HOVERED</code>: playSoft towards play), keeping its text readable (playText, persist), and away from that text held. The accent fill&#x27;s steps lie on its lightness line (<code>derive_accent_fill</code>), on which <code>ACCENT_FILL</code> sits: hovered the first step back towards the ink that lies <code>ACCENT_HOVERED_STEP</code> from rest, held the first step on towards the pole that lies <code>ACCENT_HELD_STEP</code> from it (in CIEDE2000). Midnight&#x27;s #0066cc goes to #1773e0 hovered and #0056af held under white. |
| <a id="variable-kit::SELECTED_HOVERED_MIX"></a><code>kit::SELECTED_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.25</span>f</code> |  |
| <a id="variable-kit::SHADE_MAX_OPACITY"></a><code>kit::SHADE_MAX_OPACITY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.7</span>f</code> |  |
| <a id="variable-kit::SHADE_MIN_OPACITY"></a><code>kit::SHADE_MIN_OPACITY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.35</span>f</code> | The popups&#x27; tokens (a popup stands apart from the panels behind it in every theme). <code>POPUP</code>, the surface of menus, popup lists and tooltips, is the theme&#x27;s menu where that lies on the side of panel its text lies on, at least <code>MIN_STATE_STEP</code> from it, with every text drawn on it keeping the contrast class it has on panel (text, muted, faint, warning and error); otherwise panel moved towards its ink&#x27;s pole in steps of 1 / <code>ACCENT_FILL_STEPS</code> until it lies <code>MIN_STATE_STEP</code> from panel, as far as those texts keep their class (Midnight&#x27;s #1d2026 to #24272d, High contrast&#x27;s black to #0d0d0d), and where no such step shows (a text at its minimum on panel), the same steps away from the ink. A popup is raised, as a hovered fill is, so its darker shadow and edge set it off. <code>POPUP_LINE</code>, its edge and a menu&#x27;s separators, is line2 where that lies <code>MIN_STATE_STEP</code> from both <code>POPUP</code> and panel (every built-in theme), else line2 moved towards the pole away from the ink, then towards the ink&#x27;s, until it does. <code>SHADE</code>, a modal&#x27;s dim and a popup&#x27;s shadow, is black, so it never lightens what it covers, at the least opacity from <code>SHADE_MIN_OPACITY</code> to <code>SHADE_MAX_OPACITY</code> (in steps of 1/255) at which panel under it lies <code>MIN_HELD_STEP</code> from panel, the step a press shows by; <code>SHADE_MAX_OPACITY</code> where none does (High contrast&#x27;s black panel, which nothing darkens). |
| <a id="variable-kit::SUNKEN_HELD_MIX"></a><code>kit::SUNKEN_HELD_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.0</span>f</code> | <code>SUNKEN_HELD</code>, the press of a sunken box pressed as a button (a clear checkbox&#x27;s box, a <code>FIELD</code> dropdown), whose hover leaves the box as it is and shows in its edge, as a field&#x27;s does: sunken moved away from its ink, towards the pole on the other side, in steps of 1 / <code>ACCENT_FILL_STEPS</code>, to the first fill that lies <code>MIN_HELD_STEP</code> from sunken, as far as the pole and its contents (strong, a <code>FIELD</code> dropdown&#x27;s value; muted, its placeholder, chevron and a mixed dash pressed) allow: the pole itself where it lies nearer (Aurora&#x27;s #0f1115 sunken presses to black, 3.85 from it). Where sunken lies at that pole (no step that way shows: High contrast&#x27;s black), <code>GHOST_HELD</code>, which lies between it and the ghost&#x27;s hover there. The ghost&#x27;s least press, which these boxes took before, lay only 2.3 to 2.8 from a dark theme&#x27;s sunken (the v12 images). |
| <a id="variable-kit::TONE_HELD_MIX"></a><code>kit::TONE_HELD_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.3</span>f</code> |  |
| <a id="variable-kit::TONE_HOVERED_MIX"></a><code>kit::TONE_HOVERED_MIX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">0.12</span>f</code> |  |
| <a id="variable-kit::TYPE_ROLE_COUNT"></a><code>kit::TYPE_ROLE_COUNT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code> | <code class="signature">static_<wbr>cast&lt;<wbr><a href="../../../engine/core/types.html#symbol-usize">usize</a>&gt;(type_<wbr>role::<wbr>COUNT)</code> |  |

## Functions

### Public

#### `kit::accent_line_colour` {#function-kit-accent-line-colour}

<div class="function-declaration" id="function-kit-accent-line-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../theme/theme-colour.html">theme_colour</a> accent_line_colour( <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;accent, <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;ink, <a href="../../../engine/core/types.html#symbol-f64">f64</a> amount ) <span class="k">noexcept</span>;</code></pre></div>

<p>The colour <code>amount</code> along the lightness line <code>derive_accent_fill</code> moves <code>accent</code> on under <code>ink</code>: its CIELAB lightness moved that much of the way to the pole away from the ink (0 for black under a light ink, 100 for white under a dark one; a negative amount as far towards the ink&#x27;s pole, at most the whole way), its hue and chroma kept, the chroma lowered only as far as sRGB needs. <code>accent</code> itself at 0. Alpha is not read (opaque).</p>

#### `kit::colours_of` {#function-kit-colours-of}

<div class="function-declaration" id="function-kit-colours-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="tokens/kit-tone-colours.html">tone_colours</a> colours_of(<a href="tokens.html#symbol-kit-tone">tone</a> emphasis) <span class="k">noexcept</span>;</code></pre></div>

<p>The fill, edge and text tokens of a tone (<code>NONE</code> for values outside the enumeration).</p>

#### `kit::derive_accent_fill` {#function-kit-derive-accent-fill}

<div class="function-declaration" id="function-kit-derive-accent-fill-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="tokens/kit-accent-fill-colours.html">accent_fill_colours</a> derive_accent_fill( <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;accent, <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;accentText ) <span class="k">noexcept</span>;</code></pre></div>

<p>The accent fill of a theme&#x27;s <code>accent</code> under its <code>accentText</code>, by the one state rule: the ink is <code>accentText</code>; the fill at rest is <code>accent</code> moved along its lightness line (hue and chroma kept) towards the pole away from the ink as little as keeps the ink readable on it and on its hovered step (<code>ACCENT_FILL_CONTRAST_MARGIN</code> and its neighbours say how), the headroom the hover needs; hovered lies <code>ACCENT_HOVERED_STEP</code> back along the line towards the ink, so the ink keeps its contrast there, and held <code>ACCENT_HELD_STEP</code> on towards the pole (the pole itself where it lies at least <code>MIN_HELD_STEP</code> from rest), so the ink&#x27;s contrast rises with a press. Where held cannot move on (a fill at the pole: white under a black ink), it goes between rest and hovered (<code>HELD_BETWEEN_MIX</code>). Where no hovered fill of the accent&#x27;s hue within <code>MAX_ACCENT_FILL_SHIFT</code> lets <code>accentText</code> reach <code>MIN_TEXT_CONTRAST</code>, the ink is white or black, whichever has the more contrast on <code>accent</code>, and the fill moves under it the same way. Alpha is not read.</p>

#### `kit::derive_state_steps` {#function-kit-derive-state-steps}

<div class="function-declaration" id="function-kit-derive-state-steps-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="tokens/kit-state-steps.html">state_steps</a> derive_state_steps( <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;rest, <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;partner, <a href="../../../engine/core/types.html#symbol-f32">f32</a> hoveredMix, <a href="../../../engine/core/types.html#symbol-f32">f32</a> heldMix, std::span&lt;<span class="k">const</span> <a href="tokens/kit-content-contrast.html">content_contrast</a>&gt; contents ) <span class="k">noexcept</span>;</code></pre></div>

<p>The hovered and held states of a fill at rest in <code>rest</code> under its <code>contents</code> (the control, selected, play and persist families of <code>make_token_set</code>, the theme applier&#x27;s stock selection look and the stock rows; the accent fill has <code>derive_accent_fill</code>), by the one state rule. The ink&#x27;s side is the side of <code>rest</code> the content nearest its minimum lies on (lighter or darker; without contents, the pole further from <code>rest</code>). Hovered is <code>rest</code> moved <code>hoveredMix</code> towards <code>partner</code> where that moves it towards the ink&#x27;s side and shows (at least <code>MIN_STATE_STEP</code>), else <code>INK_HOVERED_MIX</code> towards the ink&#x27;s pole; held is <code>rest</code> moved <code>heldMix</code> towards the other pole, on in steps of 1 / <code>ACCENT_FILL_STEPS</code> until it lies <code>MIN_HELD_STEP</code> from rest where the pole allows. Every step goes only as far as each content keeps its minimum (<code>readable_mix</code>&#x27;s pull-back, with the content nearest its minimum as the measure). Where no hovered step towards the ink shows, both states step away from that content instead (<code>LIFT_HOVERED_MIX</code>, <code>LIFT_HELD_MIX</code>); where held cannot move away from the ink (the fill lies at that pole), it goes between rest and hovered (<code>HELD_BETWEEN_MIX</code>). In a user theme the steps can still fall short: a fill near a pole or under a content at its minimum takes the lift, whose steps are not compared with rest, and a between held step from a hovered step under twice <code>MIN_STATE_STEP</code> lies under <code>MIN_STATE_STEP</code> from one of them. Every built-in theme clears them.</p>

<div class="function-declaration" id="function-kit-derive-state-steps-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="tokens/kit-state-steps.html">state_steps</a> derive_state_steps( <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;rest, <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;partner, <a href="../../../engine/core/types.html#symbol-f32">f32</a> hoveredMix, <a href="../../../engine/core/types.html#symbol-f32">f32</a> heldMix, <span class="k">const</span> <a href="../theme/theme-colour.html">theme_colour</a> &amp;text ) <span class="k">noexcept</span>;</code></pre></div>

<p><code>derive_state_steps</code> under one text that keeps <code>MIN_TEXT_CONTRAST</code>.</p>

#### `kit::find_colour_token` {#function-kit-find-colour-token}

<div class="function-declaration" id="function-kit-find-colour-token-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="tokens.html#symbol-kit-colour-token">colour_token</a>&gt; find_colour_token(std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>The token of a name <code>to_string</code> gives (exact spelling); nullopt for anything else. Icon files name their colours this way (&quot;<code>var(--accent)</code>&quot;).</p>

#### `kit::is_radius` {#function-kit-is-radius}

<div class="function-declaration" id="function-kit-is-radius-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_radius(<a href="tokens.html#symbol-kit-metric">metric</a> size) <span class="k">noexcept</span>;</code></pre></div>

<p>True for the radii (<code>RADIUS_CHECKBOX</code> to <code>RADIUS_PILL</code>), which follow <code>metrics.rounding</code> and are not rounded to whole pixels.</p>

#### `kit::kit_font_size` {#function-kit-kit-font-size}

<div class="function-declaration" id="function-kit-kit-font-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> kit_font_size(<a href="../../../engine/core/types.html#symbol-f32">f32</a> fontSize) <span class="k">noexcept</span>;</code></pre></div>

<p>The size the kit takes a theme&#x27;s <code>fonts.size</code> as: the size itself, or <code>KIT_BASE_FONT_SIZE</code> when it is not a positive finite number (a theme that skipped <code>validate_theme</code>), so such a theme draws at the mockup&#x27;s sizes.</p>

#### `kit::kit_scale` {#function-kit-kit-scale}

<div class="function-declaration" id="function-kit-kit-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> kit_scale(<a href="../../../engine/core/types.html#symbol-f32">f32</a> fontSize, <a href="../../../engine/core/types.html#symbol-f32">f32</a> uiScale) <span class="k">noexcept</span>;</code></pre></div>

<p>The kit&#x27;s scale, the one <code>make_token_set</code> and the typography both use: <code>kit_font_size(fontSize)</code> / <code>KIT_BASE_FONT_SIZE</code> times <code>uiScale</code> (1 when it is not a positive finite number), clamped to <code>MIN_KIT_SCALE</code> to <code>MAX_KIT_SCALE</code>.</p>

#### `kit::make_token_set` {#function-kit-make-token-set}

<div class="function-declaration" id="function-kit-make-token-set-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="tokens/kit-token-set.html">token_set</a> make_token_set(<span class="k">const</span> <a href="../theme/theme.html">theme</a> &amp;value, <a href="../../../engine/core/types.html#symbol-f32">f32</a> uiScale = <span class="mi">1.0</span>f);</code></pre></div>

<p>Resolves every token of a theme. The scale is <code>kit_scale(fonts.size, &#x27;uiScale&#x27;)</code>, clamped as the typography&#x27;s is, so a theme with an unusable <code>fonts.size</code> gets scale 1 at <code>uiScale</code> 1. Sizes are the base values times the scale rounded to whole pixels (<code>LINE_WIDTH</code> and <code>OVERLINE</code> at least 1 pixel), radii the base values times <code>metrics.rounding</code> / <code>MOCKUP_ROUNDING</code> times the scale, unrounded. The roles are copied from the theme (the five optional roles hold their file or derived values), the status text from <code>chrome.status.text</code>, the derived states mixed with the amounts above as far as what the kit draws on them keeps its contrast (a family with a hovered and a held step goes through <code>derive_state_steps</code>: the plain controls under text, muted and the Play icon, a toggle that is on under <code>accentText</code>, the tones under playText and persist; a ghost&#x27;s held fill, <code>GHOST_HELD</code>, is one fill that shows as a press on every surface a ghost sits on, also under strong, a section header&#x27;s title, and <code>ALERT_HOVERED</code> and <code>ALERT_HELD</code> are the ghost&#x27;s steps under warning and error; <code>SUNKEN_HELD</code> as <code>SUNKEN_HELD_MIX</code> says), the accent fill family from <code>derive_accent_fill</code>, the disabled text and edge dimmed towards panel as far as they stay legible and visible, the popup surface, its edge and the shade as <code>SHADE_MIN_OPACITY</code> says, the dimmed text and the drop line as <code>MIN_DIM_CONTRAST</code> and <code>MIN_DROP_LINE_CONTRAST</code> say, the tiles&#x27; bands as <code>BAND_COLOURS</code> says, <code>FOCUS_RING</code> is accent and the constants are fixed. A ghost and disabled content sit on the popup surface, not on the theme&#x27;s menu.</p>

#### `kit::metric_base_value` {#function-kit-metric-base-value}

<div class="function-declaration" id="function-kit-metric-base-value-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> metric_base_value(<a href="tokens.html#symbol-kit-metric">metric</a> size) <span class="k">noexcept</span>;</code></pre></div>

<p>A metric&#x27;s value in pixels at 100 % and the mockup&#x27;s rounding (the numbers in the enumeration&#x27;s comments); 0 for <code>COUNT</code> and values outside the enumeration.</p>

#### `kit::spec_of` {#function-kit-spec-of}

<div class="function-declaration" id="function-kit-spec-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="tokens/kit-type-spec.html">type_spec</a> spec_of(<a href="tokens.html#symbol-kit-type-role">type_role</a> role) <span class="k">noexcept</span>;</code></pre></div>

<p>The spec of a type role (<code>BODY</code>&#x27;s for values outside the enumeration).</p>

#### `kit::to_string` {#function-kit-to-string}

<div class="function-declaration" id="function-kit-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="tokens.html#symbol-kit-colour-token">colour_token</a> token) <span class="k">noexcept</span>;</code></pre></div>

<p>A token&#x27;s name: the theme&#x27;s spelling for a role (&quot;accentSoft&quot;, &quot;text&quot;, &quot;error&quot;), camel case for the others (&quot;controlHovered&quot;, &quot;axisX&quot;, &quot;clear&quot;); &quot;&quot; for <code>COUNT</code> and values outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="tokens.html#symbol-kit-tone">tone</a> emphasis) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;none&quot;, &quot;accent&quot;, &quot;play&quot;, &quot;persist&quot;, &quot;prefab&quot;, &quot;warning&quot;, &quot;error&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="tokens.html#symbol-kit-metric">metric</a> size) <span class="k">noexcept</span>;</code></pre></div>

<p>A metric&#x27;s name in snake case (&quot;<code><a href="popups/kit-menu-bar.html">menu_bar</a></code>&quot;, &quot;<code>radius_pill</code>&quot;); &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="tokens.html#symbol-kit-type-role">type_role</a> role) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;caption&quot;, &quot;body&quot;, &quot;control&quot;, &quot;heading&quot;, &quot;title&quot;, &quot;badge&quot;, &quot;axis&quot;, &quot;mono&quot;, &quot;<code>mono_small</code>&quot;, &quot;log&quot;; &quot;&quot; outside the enumeration.</p>

<div class="function-declaration" id="function-kit-to-string-5"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(<a href="tokens.html#symbol-kit-fill-token">fill_token</a> fill) <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;title&quot;, &quot;toolbar&quot;, &quot;status&quot;, &quot;viewport&quot;; &quot;&quot; outside the enumeration.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
