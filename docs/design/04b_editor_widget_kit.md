# 04b - Editor widget kit (04_editor.md section 3.16)

Status: **binding** for the MVP (owner: lead architect). This is section 3.16 of [`04_editor.md`](04_editor.md), kept in
a file of its own for length. It carries decision D28 of that document, and its section numbers (3.16.1 to 3.16.15)
continue 04's, so a reference such as "3.16.8" means the same thing from either file.

Added 2026-11-17 from the owner's requirements for the editor's look:

- **MVP:** clean, reusable widget containers, and no default ImGui interface style.
- **Future:** the kit is extendable, and module authors make their own widgets. The authoring concept is
  [`18_editor_ui_authoring.md`](18_editor_ui_authoring.md); it is not scheduled.

The visual target was first the owner-approved mockup: one 1600 x 900 artboard (`Main.dc.html`), drawn in Midnight
while playing and paused, whose five other themes are token swaps of the same layout. The owner's renders of all six
are in [`docs/assets/editor_mockup/`](../assets/editor_mockup/README.md), kept as the starting design. Since 2026-12-09
the reference is the approved editor itself: its goldens and structural references are captured from the build whose
render the owner approved, never from the mockup (the owner's ruling and the approval flow are in
[3.16.12](#31612-mockup-rulings-the-owner-may-overrule), "The approved editor is the reference"; 3.16.10 item 5).
Where the mockup and this document disagree, this document wins. Two kinds of point stay open on purpose and are
marked where they occur: the docking path, which the phase 0 spike decides (3.16.8), and the mockup rulings of
3.16.12, which the owner may overrule.

How this design was chosen: two architecture proposals were scored against the owner's criteria (fidelity to the
mockup, the no-stock guarantee, containers, extensibility, frame cost, risk, testability). An immediate-mode kit on
top of ImGui scored 62 of 75 and a declarative widget tree 59. The immediate kit is the MVP, with five ideas grafted
from the tree (3.16.1). Owner decisions since then: the fonts are pinned build-time downloads, Fira Code is the
default code font with its ligatures (3.16.2), and the operating system's title bar stays for the MVP.

## Contents

- [3.16.1 Shape](#3161-shape)
- [3.16.2 Tokens](#3162-tokens): colours, typography, bundled fonts, code ligatures, metrics, radii
- [3.16.3 Mockup geometry](#3163-mockup-geometry)
- [3.16.4 Widgets](#3164-widgets)
- [3.16.5 Containers](#3165-containers)
- [3.16.6 Icons](#3166-icons)
- [3.16.7 Enforcement: no stock ImGui style](#3167-enforcement-no-stock-imgui-style)
- [3.16.8 Docking and tabs](#3168-docking-and-tabs)
- [3.16.9 Module access](#3169-module-access)
- [3.16.10 Testing](#31610-testing)
- [3.16.11 Migration order and phases](#31611-migration-order-and-phases), with
  [the Persist pill's pinned list](#the-persist-pills-pinned-list-phases-2-and-3) (the Persist panel's rows since
  2026-12-09)
- [3.16.12 Mockup rulings (the owner may overrule)](#31612-mockup-rulings-the-owner-may-overrule)
- [3.16.13 Risks](#31613-risks)
- [3.16.14 Future goal: text shaping and other languages](#31614-future-goal-text-shaping-and-other-languages)
- [3.16.15 Out of scope for the MVP](#31615-out-of-scope-for-the-mvp)

## 3.16.1 Shape

**Library.** `conjure_editor_kit`, namespace `conjure::editor::kit`, added with `conjure_add_module(editor_kit ...)` in
`engine/src/editor/CMakeLists.txt`.

- It depends on `conjure_editor_core` (for `theme.h`) and privately on `conjure::thirdparty::imgui`.
  `conjure_editor_ui` depends on it. Like every engine library it is whole-archived into `conjure_shared`, so the
  editor and every module share one copy (3.16.9).
- It has no dependency on `editor_context`: it takes a theme, a scale and data. Tests drive it with a bare ImGui frame.
- `editor_layer` owns the `kit_context`, as it owns `theme_applier` today.
- D1 still holds: `conjure_editor_core` builds without ImGui.

**Public headers** in `engine/include/conjure/editor/kit/`, all `CONJURE_API`, none including ImGui (ImGui types are
forward-declared where a signature needs one):

| Header | Content |
|---|---|
| `kit.h` | umbrella header for modules |
| `kit_context.h` | `kit_context` (tokens, fonts, icons, frame record, canary audit), `current()`, `set_current()`, `stock_style`, `width_store` (amended 2026-12-23, #352) |
| `tokens.h` | `colour_token`, `metric`, `type_role`, `tone`, `token_set`, `make_token_set()`, token names |
| `icons.h` | `icon_registry`, `parse_icon_svg()`, `icon_problem`, the built-in icon names |
| `paint.h` | `rect`, `painter`, `text_metrics`, `measure_text()` |
| `widget.h` | the authoring API: `widget_scope`, `widget_kind`, `widget_options`, `id_scope`, `disabled_scope` |
| `layout.h` | the pure measure-and-arrange core: `row_layout`, slots, spacers, gaps |
| `controls.h`, `fields.h` | the widgets of 3.16.4; `edit_result` |
| `containers.h`, `popups.h` | the containers of 3.16.5 |
| `record.h` | `frame_record`, `record_item` (tests, later AI inspection and an accessibility bridge) |
| `catalogue.h` | one description per widget, as data (3.16.9) |

`engine/include/conjure/editor/kit_panel_desc.h` (in `conjure_editor_core`, no kit include) holds the module records.
Everything else is private under `engine/src/editor/kit/`: the dock chrome (tab decoration, window classes, header
drag), the SVG icon parser and mesh cache, the code-ligature pass (3.16.2), the stock colour table, and
`icons/*.svg` with `icons/embed_builtin_icons.cmake`, which embeds them at build time as
`core/themes/embed_builtin_themes.cmake` embeds the built-in themes.

**Division of work.**

| Who | Does |
|---|---|
| ImGui | input, ids, focus and keyboard navigation, text editing (`TempInputText`, `TempInputScalar`), docking with its ini layout (D17), the popup stack, scrolling, clipping, `ImGuiListClipper`, drag and drop |
| The kit | draws everything visible through `ImDrawList` from tokens; lays out its widgets and containers; draws menus, popups, tooltips and tab decoration |
| `theme_applier` | keeps the preview, revisions, context hooks and font scheduling of 3.15, and hands styling to `kit_context::apply_theme(theme, scale)` |

**The widget pattern.** Every widget is a props struct, a pure `measure()` over an injectable `text_metrics`, a
`draw()` into a `widget_scope`, and a free function that ties them together:

```cpp
namespace conjure::editor::kit {

    struct button_props {
        std::string_view label = {};
        core::string_id icon = {};
        std::string_view detail = {};       // muted text after the label (mono where it is a number)
        button_look look = button_look::FRAMED;
        tone emphasis = tone::NONE;         // PERSIST: the entity pin (the Persist pill until 2026-12-09)
        bool dropdown = false;              // trailing chevron.down
    };

    [[nodiscard]] math::vec2 measure(const button_props &props, const text_metrics &metrics) noexcept;  // pure
    [[nodiscard]] button_reply draw(widget_scope &scope, const button_props &props);                    // paints
    [[nodiscard]] bool button(std::string_view key, const button_props &props);  // measure, slot, scope, draw
}
```

- Panels keep the shape `if (kit::button("regenerate", {...}))`.
- Kit keys hash like ImGui labels, and the kit hands every text it draws to ImGui's log (`LogRenderedText`) and to the
  frame record. The 334 existing UI tests therefore port panel by panel without new id or text plumbing.
- In Debug builds an assert requires an explicit key on every interactive widget.

**What the kit takes from the declarative design (the five grafts):**

1. Tab decoration without patching ImGui is tried first; the patch is the fallback (3.16.8).
2. A dock node with a single panel keeps its tab bar, painted as a header (3.16.8).
3. Every widget is measure plus draw, and layout is pure: `row_layout`, `property_row`, `table_view` columns and
   `status_strip` are arranged by an ImGui-free core that tests run without ImGui. A previous-frame width cache
   remains only for the toolbar's centred cluster.
4. Text fields are painted by the kit until activated; only then does `TempInputText` or `TempInputScalar` run, with
   one reused edit buffer.
5. Three more enforcement checks (3.16.7), and derived values for colour roles a user theme lacks (3.16.2).

Rejected from the declarative design: an action enum plus `handle()` event model for C++ panels (more ceremony in
every panel), ImGui's own menus (they would still look like ImGui), colours derived instead of stored for the built-in
themes, and drawing the flame logo as a concave polygon (it has a hole; 3.16.6).

**As built (phase 1, kit core).** The handbook page
[Editor: the widget kit](../handbook/editor/widget-kit.md) has the details; the C++ guide to its public API is
`docs/handbook/editor/editor/guides/widget-kit.md`.

- **Library.** `conjure_editor_kit` as specified (`PUBLIC` `conjure::editor_core`, `PRIVATE` ImGui, whole-archived);
  `conjure_editor_ui` depends on it publicly. `editor_layer` owns the `kit_context` (before its `theme_applier`),
  attaches it to the applier (`theme_applier::attach_kit`, and its typography for font loading), makes it current
  while the workspace draws and brackets the draw with `begin_frame` / `end_frame`.
- **Headers built in phase 1:** `kit.h`, `kit_context.h`, `tokens.h`, `icons.h`, `paint.h`, `widget.h`, `layout.h`,
  `record.h`, then `controls.h`, `fields.h` and `containers.h` with the widgets (3.16.4, 3.16.5), and `popups.h`
  with its first popup, the tooltip, which the migrated toolbar needed. `catalogue.h` comes with the widgets that fill
  it. Three placements differ from the table above: `rect` is in `layout.h` (the most basic header, which `paint.h`
  includes), `widget_kind` and `edit_result` are in `record.h` and `widget.h` (the frame record needs the kind and
  `widget.h` includes `record.h`), and `type_role` is in `tokens.h` as specified, which the private `typography.h`
  includes instead of declaring it again (the painter and `text_metrics`, which modules use, take it).
- **The pattern.** `submit(key, props, options)` is the generic free function: it measures with the current
  context's `text_metrics`, opens the `widget_scope` and calls `draw`, both found by argument-dependent lookup. Tests
  inject `fixed_text_metrics`.
- **Moved to `theme.h`:** `mix_theme_colours`, `readable_mix` and `theme_contrast_ratio`, because `editor_core`
  derives the optional roles with them. The chrome-fill gradients moved from `theme_applier` into the kit
  (`paint_theme_fill`, which `fill_theme_rect` calls).
- **The interactive-key assert** fires in Debug and Development (`CONJURE_ASSERT`), not in Debug alone.

## 3.16.2 Tokens

### Colours

The kit draws with the roles of 3.15, plus three groups.

**Five new optional roles.** All five are members of `colours`. `schema_version` stays 1: missing roles already have
a fallback (below). The built-in theme files carry the mockup's values:

| Role (mockup token) | Midnight | Autumn | Deep Ocean | Aurora | Synthwave | High contrast | Used for |
|---|---|---|---|---|---|---|---|
| `prefabSoft` (`--prefabSoft`) | `#1f2a3d` | `#3a2416` | `#0d2a40` | `#1a2338` | `#1d1f45` | `#000000` | prefab banner fill |
| `prefabLine` (`--prefabLine`) | `#2b3f63` | `#6a3e20` | `#185072` | `#2c3c63` | `#33397a` | `#7cc4ff` | prefab banner border |
| `overlay` (`--ovl`) | `#121418d1` | `#1c120dd9` | `#041018d9` | `#0c0d11d9` | `#10081ed9` | `#000000e6` | viewport chips, view-axes disc |
| `statusDim` (`--statusDim`) | `#c4d5f5` | `#ffd9b5` | `#bfeef5` | `#e6e0ff` | `#ffd6ec` | `#ffffff` | secondary status-bar text |
| `frame` (`--frame`) | `#9aa1ad` | `#c9a48a` | `#7fc7dc` | `#a9b2c3` | `#d7a6ff` | `#ffffff` | camera-frame outline in the Scene view |

The `overlay` alphas are the mockup's `rgba` opacities (0.82, 0.85, 0.9) rounded to 8 bits.

- **Rules,** added to 3.15's validation: `strong` on `prefabSoft` reaches 4.5:1; `statusDim` is opaque and reaches 3:1
  on every status stop (the rule `faint` has on panels); `overlay` may be translucent and, like `grid`, has no
  contrast rule; `prefabLine` and `frame` have none. The built-in values pass with margin: `strong` on `prefabSoft` is
  at least 12.06:1, and `statusDim` at least 3.61:1 against the engine's adjusted status stops.
- **A theme that does not give them.** These five are derived from the theme's own colours, not copied from its base:
  a user theme written before they existed has its own panel and prefab colours. The amounts are fitted to the five
  mockup palettes other than High contrast:
  - `prefabSoft` = `panel` mixed 10 % toward `prefab`; `prefabLine` = 30 % (sRGB, as `mix_theme_colours` mixes);
  - `overlay` = `sunken` at 85 % opacity;
  - `statusDim` = the status text mixed 16 % toward the mean of the status stops;
  - `frame` = `muted`.

  A derived value that would break its rule is pulled back with `readable_mix` until it passes. `serialise_theme`
  writes the derived values, so a saved file holds them.
- The engine's theme files stay authoritative for the play and persist values they adjusted (3.15 as built).

**Derived states,** never authored:

- control hovered and held, ghost hovered and held, row hovered, selected hovered: hovered `readable_mix` toward
  `accentSoft`, the rule the applier already uses, and held away from the content (the one state rule, 3.16.12, as
  built below);
- focus ring: 1 px `accent` just outside the control;
- disabled: dimmed content and edge (as built: `DISABLED_TEXT` and `DISABLED_LINE`, below), with ImGui's
  `DisabledAlpha` set to 1 so the kit alone draws the disabled look.

**Fixed constants,** which no theme changes: axis X `#ef5b4f`, Y `#4fcf6a`, Z `#4c8dff`, axis-tag text `#111318`,
view-axes letters `#1a1c21`, and `ONLINE` `#4fcf6a` (the connected dot). `apply_gizmo_style` feeds the three axis
colours to ImGuizmo. This replaces ImGuizmo's own axis colours, which 3.15 as built kept.

`colour_token` lists the roles, the five new ones, the derived states and the constants, so widgets name colours by
token and never by value. `TEXT`, `ERROR` and `TRANSPARENT` are Windows macros that `tools/check_style.py` refuses as
enumerator names, so those three are spelt `BODY_TEXT`, `ERR` (as `core::log_level` spells it) and `CLEAR`. As built,
the derived states phase 1 added (below) follow `FOCUS_RING`:

```cpp
enum class colour_token : u8 {
    PANEL = 0, HEAD, SUNKEN, TABBAR, MENU, LINE, LINE2, CONTROL, CONTROL_LINE, BODY_TEXT, STRONG, MUTED, FAINT,
    ACCENT, ACCENT_SOFT, ACCENT_TEXT, PLAY, PLAY_SOFT, PLAY_TEXT, PERSIST, PERSIST_SOFT,
    PREFAB, PREFAB_SOFT, PREFAB_LINE, SCRIPT, WARNING, ERR, OVERLAY, FRAME, STATUS_TEXT, STATUS_DIM,
    CONTROL_HOVERED, CONTROL_HELD, GHOST_HOVERED, ROW_HOVERED, SELECTED_HOVERED, FOCUS_RING,
    SELECTED_HELD, ACCENT_HOVERED, ACCENT_HELD, PLAY_HOVERED, PLAY_HELD, PERSIST_HOVERED, PERSIST_HELD,
    DISABLED_TEXT, DISABLED_LINE, ACCENT_FILL_TEXT, ACCENT_FILL, GHOST_HELD, ALERT_HOVERED, ALERT_HELD,
    ERROR_SOFT, ERROR_HOVERED, ERROR_HELD,
    AXIS_X, AXIS_Y, AXIS_Z, AXIS_TEXT, AXIS_WIDGET_TEXT, ONLINE, CLEAR,
    COUNT
};
```

**As built (phase 1).**

- **The five roles** are members of `theme_colours`, marked `theme_colour_role::optional`, with the table's values in
  the six built-in files (which, being complete files, must list them; the nine built-ins of 2026-12-09 list theirs,
  3.16.12). `derive_theme_roles(theme)` computes the derivations (`PREFAB_SOFT_MIX`, `PREFAB_LINE_MIX`,
  `OVERLAY_OPACITY`, `STATUS_DIM_MIX`); the pull-back is `readable_mix`'s step-down search with the rule's own measure
  (strong on `prefabSoft` at 4.5:1, the weakest contrast of `statusDim` against every status colour at 3:1). The derived
  values are used whenever a file leaves a role out, a file that names a built-in base included. `validate_theme` checks
  the two new rules; the Theme editor offers alpha for `prefabLine`, `overlay` and `frame`.
- **Derived states:** `CONTROL_HOVERED` is `control` up to 50 % towards `accentSoft` (the old applier's button mix),
  `GHOST_HOVERED` `control` up to 25 %, `ROW_HOVERED` `panel` up to 40 %, `SELECTED_HOVERED` `accentSoft` up to 25 %
  towards `accent` (with `accentText`), each through `readable_mix`, and `FOCUS_RING` is `accent`. `CONTROL_HELD`, 75 %
  towards `accentSoft` before the one state rule (3.16.12), is `control` 35 % towards the pole away from its text
  (`CONTROL_HELD_MIX`, below). The amounts are constants in `tokens.h`, to be approved in the Widget gallery. Since the
  content guarantee (3.16.12) the plain four (`CONTROL_HOVERED`, `CONTROL_HELD`, `GHOST_HOVERED` and `GHOST_HELD`,
  below, which also keeps `strong`) stop where `text` or `muted` would fall under 4.5:1 or the Play icon under 3:1,
  not `text` alone.
- **Derived states added with the controls** (the states the widgets draw that the list above lacks), the same way:
  `SELECTED_HELD` (`accentSoft` 30 % towards the pole away from `accentText`, the held step of a control that is on;
  40 % towards `accent` before the one state rule), `ACCENT_HOVERED` and `ACCENT_HELD` (`ACCENT_FILL`'s steps along its
  line, 12 % back towards its ink `ACCENT_FILL_TEXT` and 20 % on to the pole away from it, below: a primary button, a
  ticked checkbox; `accent` 25 % and 40 % towards `accentSoft` before the accent fill's revision), `PLAY_HOVERED` /
  `PLAY_HELD` and `PERSIST_HOVERED` / `PERSIST_HELD` (`playSoft` and `persistSoft` 12 % towards `play` and `persist`
  hovered and 30 % towards the pole away from their text held, keeping `playText` and `persist`). The tones' hovered
  step is small because the text on a persist surface is `persist` itself: at 25 % it fell below 4.5:1 in five
  built-ins and at 40 % in all six, and `readable_mix` would have made hovered and held one colour. The disabled look
  is one for every tone (3.16.4 as built). Metrics added:
  `ICON_STATUS` 11 (the status bar's and a tree row's pin), `GAP_CHECK` 5 (a checkbox and its label, the status dot
  and its text), `GAP_ICON_TEXT` 4 (a status icon and its text) and `DASH` 3 (a dashed outline's dashes and gaps).
  Since 2026-12-09 `ICON_STATUS` is a tree row's pin and a property row's status column (the status bar shows no pin),
  and `ICON_XLARGE` 18 (the toolbar's space toggle) joins the icon sizes.
- **Visible steps and dimmed disabled looks (the owner's ruling of 2026-11-18 and the one state rule, 3.16.12).** The
  families with a hovered and a held step (control, ghost, selected, accent, play, persist, and the warning and error
  tones) follow one rule. Four go through `kit::derive_state_steps` in `tokens.h`, which the theme applier's stock
  selection look (`selection_colours_of`) takes too (review fix: it mixed `accentSoft` towards `accent` on its own, so
  High contrast's stock selected rows showed no hover); the accent fill goes through `derive_accent_fill`, which shares
  its held step and both fallbacks, and a ghost's held fill through `GHOST_HELD` (below), which shares the held step and
  the between fallback but not the lift. A ghost's hover, `GHOST_HOVERED` (and the tones' `ALERT_HOVERED`), is `control`
  mixed `GHOST_HOVERED_MIX` towards `accentSoft` as far as its contents read, as `ROW_HOVERED` is `panel` mixed towards
  it, without `derive_state_steps`: their direction and step hold in the built-in themes, by the tests, not by the rule
  (a light user theme's ghost hover can lie lighter than its panel, away from a dark text). Every step is pulled back as
  far as every content the family draws keeps its minimum (the content guarantee of 3.16.12: a `content_contrast` is a
  colour and its minimum, `MIN_TEXT_CONTRAST` 4.5 for text and `MIN_ICON_CONTRAST` 3 for an icon; the plain family's
  contents are `text`, `muted` and the Play icon's `play`, the warning and error tones' both colours, every other
  family's its one text, through the span overload of `derive_state_steps`; the overload taking one text is that span of
  one at 4.5). The ink's side is the side of rest, lighter or darker in WCAG luminance, that the content nearest its
  minimum lies on (`poles_of`; without contents, the pole further from rest). **Hovered** is the hovered mix above
  towards the partner where that moves the fill towards the ink's side and differs from rest by at least
  `MIN_STATE_STEP` (2 in CIEDE2000, `theme_colour_difference`, the DISTINCTION rule's measure), else `INK_HOVERED_MIX`
  (0.12) towards the ink's pole: High contrast's selected family, whose `accent` and `accentSoft` are one yellow, goes
  from `#ffe100` to `#e0c600` under its black text. **Held** is rest moved its held mix towards the other pole
  (`held_step`: `CONTROL_HELD_MIX` 0.35, `SELECTED_HELD_MIX` 0.3, `TONE_HELD_MIX` 0.3, `ACCENT_HELD_MIX` 0.2), then on
  in steps of 1/255 of the way until it lies `MIN_HELD_STEP` (4, twice `MIN_STATE_STEP`) from rest, as far as the pole
  and the contents allow: High contrast's yellow 20 % of the way to white lies only 2.24 from it, so its accent fill's
  held step goes on to `#ffea4d` (4.00). Moving away from the ink raises the ink's contrast, so a press reads as
  pressed. Two fallbacks remain, each pulled back the same way: where no hovered step towards the ink shows (a user
  theme's text at its minimum on its fill), both steps go away from that content instead (`LIFT_HOVERED_MIX` 0.4 and
  `LIFT_HELD_MIX` 0.6, towards white under a darker content, black under a lighter one, the other pole for a fill at
  that one), which no built-in takes; where held cannot move away from the ink because the fill already lies at that
  pole, held lies halfway between rest and hovered (`HELD_BETWEEN_MIX` 0.5), which among the built-ins only High
  contrast's black takes: its plain control (`#000000`, `#6c6000` hovered, `#363000` held) and a ghost on its black
  surfaces (`#403800`, `#201c00`). So in the five dark themes every family lightens under the pointer and darkens
  pressed, and High contrast's yellow families darken hovered and pale held under their black ink. The smallest step of
  the five filled families is High contrast's accent and selected, rest to held, 4.00; a ghost's smallest is its hover
  on Deep Ocean's `head`, 3.38 (`GHOST_HOVERED` is unchanged), and its held fill lies at least 3.85 from every surface
  it sits on (Aurora's `sunken`, where it reaches black). The steps are guaranteed for the built-in themes
  (`test_tokens.cpp`, which pins all thirteen state tokens in the six themes, and the tones' two): in a user theme a
  fill near a pole or under a content at its minimum (the lift, whose steps are compared with neither rest nor each
  other), a ghost's hover, or a between held step from a hovered step under 2 x `MIN_STATE_STEP` can still fall short.
  Eleven derived tokens are the bands of the asset tiles (since 2026-12-23, #183): `BAND_SCENE`, `BAND_PREFAB`,
  `BAND_MODEL`, `BAND_TEXTURE`, `BAND_MATERIAL`, `BAND_ENVIRONMENT`, `BAND_SOUND`, `BAND_FONT`, `BAND_UI`,
  `BAND_SCRIPT` (since 2026-12-26, #424) and `BAND_FILE`. Their colours (`BAND_COLOURS`) are the same in every theme,
  so a type's colour is learnt once; a token moves towards the pole further from `sunken` only until it has 3:1
  (`MIN_ICON_CONTRAST`) on `sunken` and `panel`. Any two of them, and any one and Midnight's accent, lie at least 0.15
  apart in OKLab, and 0.08 as someone with red or green blindness sees them. Beside the other ten and the accent only
  pale colours keep that. `BAND_SCRIPT` is `#beffdc`, a pale green: 0.166 from its nearest neighbours, `BAND_PREFAB`,
  `BAND_TEXTURE` and `BAND_ENVIRONMENT`, and 0.124 from `BAND_UI` as someone with green blindness sees them.
  Seven derived tokens follow `PERSIST_HELD`. The first two are pulled back from their mix with
  `colour_math::pull_back_mix` (the rule behind `readable_mix`, moved from `theme.cpp` into `theme_colour_math.h` so
  the kit shares it):
  - `DISABLED_TEXT` is `faint` 30 % towards `panel` (`DISABLED_TEXT_MIX`) as far as it keeps, on every surface
    disabled content is drawn on (`panel`, `head`, `sunken`, `control` and `menu`), the contrast class `faint` has
    there: 4.5:1 where `faint` reaches it, else 3:1, and `faint`'s own contrast where `faint` is below 3:1 already
    (`readable_mix` takes a minimum contrast as a new last parameter). The first build held the class on `panel`
    alone, so a disabled framed button's label fell to 2.51 to 2.79:1 on its `control` fill and to 2.61 to 2.79:1 on
    `head`, where the theme rules hold `faint` to 3:1 (review fix).
  - `DISABLED_LINE` is `controlLine` 50 % towards `panel` (`DISABLED_LINE_MIX`) as far as it differs by
    `MIN_STATE_STEP` from `controlLine` (the edge at rest) and from the fills it is drawn on and beside (`control`,
    `panel`, `head`, `sunken`). The first build's plain mix was exactly Midnight's `control` (`#2a2e36`), so a
    disabled framed button, ticked checkbox or toggle that is on had no edge there, and Aurora's was 1.65 from its
    fill (review fix).

  | Theme | `DISABLED_TEXT` | `DISABLED_LINE` |
  |---|---|---|
  | Midnight | `#6f7682`, `faint` itself (2.98:1 on `control`, under the hint class already) | `#30343d` |
  | Autumn | `#7e6959` | `#362820` |
  | Deep Ocean | `#527485` | `#152e3e` |
  | Aurora | `#646c7b` | `#252832` |
  | Synthwave | `#766293` | `#2e1d4f` |
  | High contrast | `#898989` (was `faint`, `#c4c4c4`; 6:1 on `panel`) | `#6d6d6d` (was `#d9d9d9`) |

  A disabled widget's text-coloured content and its edge are visibly dimmer than at rest in every built-in. Content
  that is `faint` at rest (a hint, a pin that is off) dims visibly in four themes, slightly in Synthwave (1.59 in
  CIEDE2000) and not at all in Midnight, where a disabled pin that is off therefore looks as one at rest (accepted,
  3.16.12). No rest look and no theme file changed.

  The third and fourth, `ACCENT_FILL_TEXT` (`accentFillText`) and `ACCENT_FILL` (`accentFill`), are the accent fill's
  ink and its fill at rest (a primary button's label, detail, shortcut, icon and chevron; a ticked checkbox's box and
  tick). `derive_accent_fill(accent, accentText)` gives them with the fill's steps, `ACCENT_HOVERED` and `ACCENT_HELD`
  (`accent_fill_colours {ink, rest, hovered, held}`), and `make_token_set` copies all four:
  - **The ink** is the theme's `accentText`, the ink of every accent surface (a toggle that is on, a segmented group's
    on cell, a selected tab draw it on `accentSoft`, where the theme rules hold it to 4.5:1). `accentText` need not
    read on `accent`, so the fill moves instead of the ink.
  - **The fill** lies on the line from `accent` to the pole away from the ink (black under a light ink, white under a
    dark one: the pole the ink has the more contrast with), which keeps the hue and moves only the lightness. Its
    hovered step lies `ACCENT_HOVERED_MIX` (12 %) of that line back towards the ink (the one state rule, 3.16.12), so
    the fill at rest is the least of `ACCENT_FILL_STEPS` (255) even steps along it at which `accentText` reaches
    `MIN_TEXT_CONTRAST` plus `ACCENT_FILL_CONTRAST_MARGIN` (0.1, so 4.6:1; the margin keeps a rounding of either colour
    on its way to the screen from dropping it under 4.5:1) both on the fill and on its hovered step: the headroom the
    hover needs. That is `accent` itself where `accentText` reads on it with the hover step taken (High contrast's
    black on yellow, `#e0c600` hovered). The hovered fill lies no further than `MAX_ACCENT_FILL_SHIFT` (0.5) of the way
    to the pole, since a fill moved further reads as a dark or pale colour of its own, no longer as the accent, so the
    fill at rest may lie up to 0.62 of the way (Deep Ocean's `#166269`, 135 of the 255 steps). Where no step within
    that shift keeps the margin, the fill is the least step at which `accentText` reaches 4.5:1 on both (review fix:
    the first build gave the ink up for black there, though a fill of the accent's hue let it read; a light grey
    `#b7b7b7` on `#4c8dff` rests on `#1d3662` with its hovered step on `#264781`, 4.55:1, and reaches at most 4.56:1
    within the shift). The five dark built-ins rest 31 to 53 % of the way to black, and their hovered fills lie 19 to
    41 %, where the fill rested before the one state rule.
  - **The fallback.** Where no hovered fill within that shift lets `accentText` reach 4.5:1 (a user theme with a
    mid-grey `accentText`), the ink is white or black, whichever has the more contrast on `accent` (one of them reaches
    4.58:1 on any colour), and the fill moves under it the same way, at most the hover step from `accent`: `#707070` on
    a navy `#304070` gives way to white (10.03:1; black would have 2.09:1) on the navy itself.
  - **The steps.** Hovered lies the hover step back along the line, where the ink keeps its margin, so the ink's
    contrast falls a little under the pointer (Midnight's white from 6.03:1 to 4.65:1); held moves `ACCENT_HELD_MIX`
    (20 %) on towards the pole, and on until it lies `MIN_HELD_STEP` from rest (`held_step`, as for every family), so a
    press darkens under a light ink and its contrast rises (8.16:1). A fill already at the pole (white under black)
    cannot move on: its held step goes between rest and hovered, as for every family. Elsewhere hovered and held lie on
    opposite sides of rest, so a press no longer lies back between (review fix: a navy `#304070` under white went
    `#2a3863` hovered, then back to `#2d3c6a` held, a pressed button lighter than a hovered one; it now goes `#495781`
    hovered and `#26335a` held).

  `accentText` keeps its token (`ACCENT_TEXT`), and no theme file changed; 3.16.12 has each built-in's values. The
  first build of the accent fill (`readable_text` and `READABLE_TEXT_STEPS` in `theme.h`, removed) kept `accent` as
  the fill and moved the ink instead, dark in five built-ins (3.16.12).

  The fifth, `GHOST_HELD` (`ghostHeld`), is a borderless control's held fill: a ghost button, an icon button or toggle
  that is off, and a sunken box pressed as a button (`SUNKEN_FILLS`: a clear checkbox's box, a `FIELD` dropdown), all
  `CONTROL_HOVERED` before the one state rule, lighter than a ghost's hover, or, for the dropdown, `sunken`. A ghost has
  no fill at rest, so one token serves every surface it sits on (`panel`, `head`, `sunken` and `menu`), under the plain
  contents and `strong` (the dropdown's value). `derive_ghost_held` tries each surface's held step (`CONTROL_HELD_MIX`
  towards the pole away from the ink), the surface nearest that pole first, then each one's step between it and
  `GHOST_HOVERED`, and takes the first that shows as a press on all four (`ghost_held_margin`): further from the ink
  than the hover, at least `MIN_STATE_STEP` from it, and on each surface either away from the ink or, on a surface at
  the pole, between it and the hover, at least `MIN_STATE_STEP` from both. Where none does, it takes the one whose
  smallest such step is largest. In the five dark themes that is the darkest surface's held step, so a press darkens on
  every surface (Midnight's `#0d0e10`, Aurora's black); in High contrast the step between black and the hover,
  `#201c00`, which its `#0d0d0d` head takes too: the only fill `MIN_STATE_STEP` darker than that head is black, the
  colour of the other three. Review fix: the first build stepped the surface nearest the pole alone and, where that one
  could not move, went between it and the hover with no check on the other three, so a user theme's OLED-black `sunken`
  (`#08090b` in Midnight) pressed to `#1a1f2a`, lighter than its `#181a1f` menu; it now presses to `#121417`, between
  that `sunken` and the hover and darker than the rest. In a user theme whose hover lies under 2 x `MIN_STATE_STEP` from
  a surface at the pole (dark text on white `sunken` and `menu` and a pale grey panel), no fill shows on all four, and
  the press falls short there (`#fbfcff`, 1.63 from white), on the side the rule puts it.

  The sixth and seventh, `ALERT_HOVERED` and `ALERT_HELD` (`alertHovered`, `alertHeld`), are the `WARNING` and `ERR`
  tones' steps, framed or ghost: the ghost's, derived under `warning` and `error` at 4.5:1 (review fix: they took the
  ghost's, on whose hover `error` had 4.44:1 in Midnight and 4.24:1 in High contrast). They equal the ghost's in four
  built-ins; Midnight's hover is `#2b3445`, High contrast's `#393300` hovered and `#1d1a00` held.
  Since 2026-12-26 a framed button in the `ERR` tone takes `ERROR_SOFT`, `ERROR_HOVERED` and `ERROR_HELD` instead
  (`errorSoft`, `errorHovered`, `errorHeld`), so it is filled at rest (3.16.12, "A framed red button is filled").
- **Metrics and radii.** `metric` lists the mockup's sizes (3.16.3): bars, controls, icon sizes, paddings, gaps, the
  label slot, line widths and six radii (3, 4, 5, 6, 8, 9). A single `metrics.rounding` cannot express the radii, so
  each radius is its mockup value times `rounding / 5`: Midnight draws the mockup's corners, High contrast (rounding 2)
  sharper ones, rounding 0 none. Sizes scale by the kit's scale and snap to whole pixels; lines stay at least 1 px.
  The kit's metrics do not follow `metrics.density` yet: only the COMPAT style's paddings do.
- **The kit's scale (review fix).** `kit_scale(fonts.size, uiScale)` in `tokens.h` is `fonts.size / 13 x uiScale`
  clamped to `MIN_KIT_SCALE` 0.25 to `MAX_KIT_SCALE` 6, and both `make_token_set` and the typography use it, so text
  and the boxes measured around it never part (before, only the typography clamped: a valid theme of `fonts.size` 32
  at `uiScale` 300 gave tokens at 7.38 and text at 6). A `fonts.size` that is not a positive finite number (a theme
  that skipped `validate_theme`) counts as 13 (`kit_font_size`, `KIT_BASE_FONT_SIZE`), and a `uiScale` that is not
  one as 1, so such a theme draws at the mockup's sizes.
- **Fixed constants** are `AXIS_X_COLOUR` and its siblings in `tokens.h`; `apply_gizmo_style` gives ImGuizmo the three
  axis colours for the axes and their planes (planes at ImGuizmo's own opacity).

### Typography

Twelve type roles. Colour is always a separate token.

| Role | Face, weight, size (line height) | Uses |
|---|---|---|
| `CAPTION` | Inter 400, 11 px (16) | status bar, footers, captions, overlay text |
| `BODY` | Inter 400, 12 px | rows, tabs, labels, text-valued fields |
| `CONTROL` | Inter 500, 12 px | buttons, menu items |
| `HEADING` | Inter 600, 12 px | panel and section headers, a tree's root row |
| `TITLE` | Inter 400, 13 px | the inspector's entity name |
| `BADGE` | Inter 400, 10 px (15) | tab badges |
| `AXIS` | Inter 600, 10 px | axis tags, view-axes letters |
| `MONO` | Fira Code 400, 12 px | values, paths |
| `MONO_SMALL` | Fira Code 400, 11 px (16) | guid, stats and cursor chips, Persist paths |
| `LOG` | Fira Code 400, 11.5 px (19) | console lines |
| `PAGE_TITLE` | Inter 600, 15 px (20) | the title of a settings window's page |
| `GROUP_CAPTION` | Inter 600, 11 px (16) | the caption over a group of pages |

- **Families.** The theme's `fonts.ui` names the UI family (Inter by default) and `fonts.mono` the code family. Fira
  Code is the default code font because the owner wants its ligatures; JetBrains Mono stays shipped and selectable,
  and any family the font cache can load may be named (3.15's rule). The built-in theme files change `"mono"` from
  `"JetBrains Mono"` to `"Fira Code"`, and the shipped default that `resolve_theme_fonts` falls back to becomes Fira
  Code.
- **Baking.** Twelve roles are twelve baked `ImFont`s in ImGui 1.91.9b, rebuilt when the scale changes, outside a frame
  (theme_applier's rule). Glyph ranges: U+0020 to U+00FF, plus U+2026 (…) and U+2192 (→), plus the private glyphs of
  the code ligatures in the three mono roles. (Amended 2026-12-26, #412: the other Latin letters, signs and shapes are
  added when a text first uses them, see "Characters added on demand" below.)
- **Scale** = `fonts.size / 13 × uiScale × content_scale()`. `platform::window::content_scale()` exists; `uiScale` is
  a new member of `editor_settings.json` (percent, default 100). At `fonts.size` 13 the kit draws the mockup's sizes, so
  body text becomes 12 px instead of today's 13; `docs/handbook/editor/editor/guides/fonts.md` must say so.
  (Corrected as built: see "Correction to Scale" below. `content_scale()` is the framebuffer to window ratio, not the
  OS UI scale, so the OS scale comes from the monitor under the window.)
- **Weights.** `font_loader` looks for `<Family>-Medium` and `<Family>-SemiBold` next to `<Family>-Regular`. A missing
  weight falls back to Regular with one WARN, and the headers then lose their weight.
- **Mono columns** are measured from the font's own advance, never hard-coded to the mockup's 6.9 px per character, so
  the console's time column is "12 cells" whichever code font is chosen.
- Text origins are snapped to whole pixels.

**As built (phase 1).** The typography is `engine/src/editor/kit/typography.{h,cpp}` with `text/`; the handbook page
[Editor: the widget kit, typography](../handbook/editor/widget-kit.md#typography) has the details. Where the
phase 0 memos or the build corrected this section, the build follows them:

- **Sizes are CSS pixels per em,** as the mockup gives them. ImGui's size is the height from ascender to descender
  (`stbtt_ScaleForPixelHeight`), so a role is baked at em x (hhea ascender - descender) / unitsPerEm and its font's
  `FontSize` is the face's natural line height (Inter 12 px is about 14.5). ImGui 1.91.9b truncates a font's size to
  whole pixels when it is added; the kit writes the exact size back before the atlas builds, so the em is exact.
- **Line box.** `typography::measure` gives the advance width and the role's line height (16, 15, 16 and 19 at 100 %
  for CAPTION, BADGE, MONO_SMALL and LOG, the font's own for the others); `draw` takes the top-left corner of the
  line box and centres the glyphs in it with half the leading above, as CSS does, then rounds the origin.
- **Correction to Scale.** ImGui works in window coordinates and the renderer multiplies by the framebuffer scale, so
  the OS UI scale alone would double the size on a display whose framebuffer is larger than its window (macOS
  Retina, Wayland). And `platform::window::content_scale()` is not the OS UI scale: since code sweep F015 it is the
  framebuffer to window ratio (1 on Windows and X11). The OS UI scale is the `contentScale` of the monitor under the
  window's centre (`engine::monitor_ui_scale` over `window::monitors()`, `platform::monitor_info::contentScale`; the
  primary monitor's when none contains the point). The UI scale is therefore
  `editor_ui_scale = uiScale / 100 x monitor OS scale / editor_rasterizer_density`, computed by the pure
  `ui::editor_ui_scale_for(uiScale, monitorScale, density)` (`theme_applier.h`; a scale or density that is not a
  positive finite number counts as 1; headless both are 1). A Windows or X11 display at 150 % gives 1.5 (OS scale 1.5,
  density 1); a Retina display gives 1 (OS scale 2, density 2), served by a finer raster instead of larger sizes. The
  kit takes `fonts.size / 13 x editor_ui_scale`, clamped to 0.25 to 6 (`kit_scale`, shared by the tokens and the
  typography), and the framebuffer scale becomes ImGui's `RasterizerDensity` (`editor_rasterizer_density`), so glyphs
  are rasterised finer. `uiScale` is an integer percentage from 50 to 300 (`MIN_UI_SCALE`, `MAX_UI_SCALE`). The scale
  is read again every frame (`editor_layer` calls `theme_applier::apply_style` in each ImGui frame and `load_fonts` at
  each frame end), because Windows raises no event when a window moves to a monitor with another DPI: the next frame
  follows the new monitor.
- **A scale change re-applies the tokens (review fix).** `theme_applier::apply_style` keeps the `editor_ui_scale` it
  last applied and applies the theme again when it differs, so the `uiScale` setting and a window moved to a display
  with another content scale change the kit's tokens as well as its fonts. Before, only `load_fonts` noticed: the
  typography rebaked while the tokens kept the old scale (18 px labels in a 41 px toolbar). The typography follows at
  that frame's end, as for a theme's `fonts.size`, so one frame draws the new metrics with the old text.
- **The atlas** holds, in order, the editor's UI font at `fonts.size` (ImGui's default font) and the font tagged
  `conjure-mono` (`ui::support::mono_font()`), both as before the kit and without the UI scale, for the panels not
  migrated yet, then the twelve roles in `type_role` order. The mono roles are baked with `OversampleH` 1 and
  `PixelSnapH`. ProggyClean is added only for a face without any usable file. An unusable `fonts.size` bakes the
  first two at 13 px (`kit_font_size`; ImGui asserts on a size that is not positive).
- **The atlas always fits the GPU (2026-11-18, the owner's order of degradation; 3.16.12).** The atlas is one texture,
  and a texture larger than the GPU's `maxTextureDimension2d` is never uploaded, so the editor would show no text.
  `editor_max_texture_size(context)` (`theme_applier.h`) reads that limit from the RHI device the editor renders with,
  16384 (`kit::DEFAULT_MAX_TEXTURE_SIZE`) without one; `theme_applier::set_font_texture_cap` can only lower it
  (`font_texture_limit`), and `fonts_due` also reloads when it changes. `try_rebuild` takes it as its last parameter
  (0 counts as the default) and foresees each attempt's texture before building it (`predict_packing`: its width, and
  its rows rounded up to a power of two, one row more with `NoPowerOfTwoHeight`), then checks the built texture too.
  Past the limit it gives way, in this order, with one WARN per step and typography:
  1. the code ligatures' alternates are refused, role by role (MONO, then MONO_SMALL, then LOG; the refusal WARN names
     the texture size), and are not tried again at a lower density;
  2. the rasterizer density drops a whole step at a time (4, 3, 2, then 1): the text keeps its layout and is less
     sharp;
  3. the raster scale drops below the type's size (1/2, then 1/4, `MIN_RASTERIZER_DENSITY`): ImGui rasterises the
     glyphs smaller and draws them at their size, so the text keeps its size and place and draws coarser (the
     implementation's reading of the owner's "then the type scale", to be confirmed: shrinking the laid-out text would
     part it from the sizes measured around it);
  4. when nothing fits, ImGui's built-in font serves every role (`report().fellBack`).

  The report gains `requestedDensity`, `maxTextureSize` and `textureSize`, and `rasterizerDensity` is the density
  used (below the requested one, and below 1, only for the limit). With the bundled fonts at kit scale 6:

  | GPU limit | Requested density | Result |
  |---|---|---|
  | 32768 | 4 | 4096 x 32768, every alternate kept, no WARN |
  | 16384 | 4 | 4096 x 16384 (64 MB as alpha); MONO keeps its alternates, MONO_SMALL and LOG lose theirs (one WARN) |
  | 4096 | 4, 3 or 2.5 | density 2, 4096 x 4096, no alternates |
  | 1024 | 1 | raster scale 1/4, 1024 x 1024 |
  | 512 | 1 | the built-in font, 512 x 256 |

  The default theme at kit scale 1 needs 512 x 1024. A 16384 GPU only ever reaches step 1, and steps 3 and 4 need a GPU
  below the 4096 Vulkan guarantees. A limit below 512 cannot be met: ImGui's narrowest atlas is 512 wide.
- **Characters added on demand (2026-12-26, #412).** A name such as "Łódź" or "Việt" drew as question marks. The editor
  now draws all everyday Latin letters, numbers, punctuation and symbols; a font for every other script comes with other
  languages (#413).
  - **Which.** `text/latin_characters.h` takes whole Unicode blocks: Latin and its phonetic letters, accents,
    punctuation, superscripts, currencies, letter-like signs, arrows, mathematics, keys, table lines, shapes and other
    signs, and five Greek letters used as signs. Whole blocks cost nothing, since a glyph is made only when a text holds
    it. Invisible characters (zero-width, direction marks) keep the `?`: drawn as nothing, they could make a name read
    as another one.
  - **From where.** The role's own file, else Inter in the role's weight, else Fira Code. A glyph of the own file equals
    the one ImGui's build makes, texel for texel. In the mono roles one from another file is centred in the cell or
    narrowed to it. A space no file has keeps its width without ink, and U+2011 draws as the normal hyphen.
  - **When.** Before the text is measured, in the frame that shows it, so no frame shows a placeholder and no layout
    moves afterwards. A rebuild drops the added glyphs until a text asks for them again.
  - **Room and upload.** The glyphs go into free rows of the atlas. Between frames the texture doubles in height when
    fewer than 500 average glyphs fit or half of the free room is used, never past the GPU's limit; full there, it draws
    new characters as `?` with one WARN. ImGui 1.91.9b has no texture protocol, so `typography::texture_revision()`
    counts the changes and `theme_applier::upload_glyphs` has the backend upload the whole texture at the end of a frame
    that changed it.
  - **Accents stored apart** (`text/accents.h`; macOS stores file names so). A letter and its accents draw as the one
    character Unicode has for them, in whatever order they were typed. An accent without such a character is placed on
    its letter by hand and takes the place of an i's or a j's dot, because ImGui reads no placement rules from a font.
    Only the drawing composes: the text keeps its characters. The edit session draws such a text itself, as it does the
    code ligatures.
  - **The stock widgets' two fonts** draw through ImGui alone, so nothing can add their characters in time. They get all
    of them at once while a module's legacy panel is registered, and stay as baked without one.
  - **Kerning.** The editor never kerns, so it reads a font for this without its kerning tables
    (`text::kerning_tables::SKIP`): one whose kerning is damaged still gives its letters.
- **The panels not migrated ignore the UI scale (review ruling).** `kit_context::apply_theme` writes ImGui's global
  style (the COMPAT look those panels draw with) at the theme's own scale, `fonts.size / 13`, never times `uiScale`
  (`apply_stock_style` with a UI scale of 1), while the tokens take the UI scale. The first build wrote the global
  style at the UI scale, so a Windows display at 150 % gave the old panels 1.5 times their paddings, spacing and
  scrollbar around their 13 px text. Their fonts and their metrics now agree, and both follow `uiScale` once a panel
  draws with the kit. `set_stock_style` (COMPAT or CANARY) changes only colours. ImGui-drawn parts inside kit
  surfaces (a child window's padding and scrollbar) also take the global style, so they ignore the UI scale too (open).
- **Weights** come from the folder of the file the loader chose for the family, so a user's `Inter-Regular.ttf`
  without its Medium file falls back to Regular rather than mixing with the bundled Medium. The WARN is logged once
  per typography and file, not at every rebake.
- **JetBrains Mono 2.304** fits the subset and keeps its cells (its `calt` passes the advance check), so it shapes
  too when a theme names it.

### Bundled fonts

Owner decision of 2026-11-17: the fonts are pinned build-time downloads from the official GitHub releases. All three
are under the SIL Open Font Licence 1.1.

| Family | Version | Archive | Size | Files the editor ships |
|---|---|---|---|---|
| Inter | 4.1 | <https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip> | 32.15 MB | `Inter-Regular.ttf`, `-Medium`, `-SemiBold` (the static TrueType files) |
| Fira Code | 6.2 | <https://github.com/tonsky/FiraCode/releases/download/6.2/Fira_Code_v6.2.zip> | 2.35 MB | `FiraCode-Regular.ttf`, `-Medium`, `-SemiBold` |
| JetBrains Mono | 2.304 | <https://github.com/JetBrains/JetBrainsMono/releases/download/v2.304/JetBrainsMono-2.304.zip> | 5.36 MB | `JetBrainsMono-Regular.ttf`, `-Medium`, `-SemiBold` |

- Each archive is declared in `third_party/CMakeLists.txt` with its URL and SHA-256 and fetched when an editor is
  configured (`CONJURE_BUILD_EDITOR`), never for a Distribution build. A failed download or a hash mismatch fails the
  configure, as for any pinned dependency. Only the files above are copied; variable fonts and collections never are.
- The build copies them, under their release names, into `<executable>/fonts`, the folder `font_loader` searches after
  `<user config>/fonts` (a user's file of the same family therefore replaces the bundled one). An export never copies
  `fonts/`.
- Each family's licence goes beside the fonts as `LICENSE-<Family>.txt`, taken from its archive. The Fira Code
  archive carries none, so Fira Code's own `LICENSE` is fetched from the repository's 6.2 tag
  (`https://raw.githubusercontent.com/tonsky/FiraCode/6.2/LICENSE`, SHA-256
  `1d41e10031ab125302780a05ec4c91d218e47db0c7e37cf315cce5e608cdc25c`, not extracted) as one more pinned download;
  it replaced the reconstructed `third_party/licenses/FiraCode-OFL.txt` (owner approval of the 6.2 release, phase 1).
  The licences join the third-party notices of code sweep F200.
- Fonts are data, not code: this adds no code dependency, and the pinning of AGENTS.md rule 9 applies all the same.
- A test loads every bundled file through `font_loader`'s checks (TrueType outlines, tables, character map), so a
  file the loader would refuse fails the build's tests instead of surprising a user.
- With the bundled fonts present, ProggyClean must be absent from the atlas (3.16.7).

### Code ligatures (Fira Code)

ImGui 1.91.9b has no text shaping: it draws one glyph per character from the font's character map. The kit therefore
replays Fira Code's contextual alternates itself, in its own text drawing.

**Why this is tractable.** Fira Code builds its ligatures from contextual alternates (the OpenType `calt` feature)
that keep every character one cell wide. In a sequence such as `->`, `==`, `===`, `!=`, `!==` or `<=>`, all but one
character become an empty spacer glyph of one cell, and the remaining one (the last, in Fira Code) becomes a ligature
glyph of one cell advance whose outline reaches across the whole sequence. Carets, selections, column alignment and
`measure_text` are therefore unchanged by ligatures; only which glyph is drawn in each cell changes. Phase 0 confirms
this on the pinned 6.2 file.

**Reading the rules.** At font load, the kit reads the `GSUB` table of each mono font: the `calt` feature of the
`DFLT` script (`latn` when `DFLT` has none), default language system, and the lookups that feature lists.

- Only the subset the pinned Fira Code uses is implemented, and phase 0 lists it from the file. Expected: chained
  contextual substitution (lookup type 6, formats 1 to 3) whose actions are single substitutions (type 1, formats 1
  and 2), with extension lookups (type 7) followed when they wrap a supported type.
- A font whose `calt` needs anything else gets no ligatures, with one INFO naming the font and the lookup type, and
  draws plainly.
- Every offset is bounds-checked, as `font_loader` already checks the tables it reads. A malformed `GSUB` turns
  ligatures off for that font with one WARN; it never asserts.
- A rule is kept only when every glyph it tests or produces is reachable from the baked character ranges (glyphs
  produced by earlier rules count). The kept rules compile into a table keyed by the first input glyph.
- Stylistic sets and character variants (`ss01`, `cv01`, ...) are not applied; Fira Code's defaults show.

**Getting the alternate glyphs into the atlas.** ImGui bakes glyphs by character through the character map, and the
alternates have none.

- The kit gives each kept alternate a codepoint in the Private Use Area (from U+E000, per font) and reserves it with
  `ImFontAtlas::AddCustomRectFontGlyph`: advance one cell, offset from the glyph's bearing (which may be negative).
- After `Build()`, the kit rasterises each one into its rectangle by glyph index, at the font's oversampling, with the
  stb_truetype copy that ImGui compiles from its own source tree (`imstb_truetype.h`, already pinned: no new
  dependency), after `font_loader`'s checks have been extended to every glyph id the rules name.
- Spacer glyphs need no pixels: they map to an empty custom glyph.

**Drawing.** `painter::text` and `painter::text_in`, for a role whose font has rules, run one pass: UTF-8 to glyphs
through the character map (a table for the baked range), the rules applied left to right with their backtrack, input
and look-ahead contexts, then one codepoint per cell (the original character or its private alternate), drawn with
`ImDrawList::AddText` from a scratch buffer that `kit_context` reuses, so steady frames allocate nothing.

- Ellipsis cuts the text at a cell boundary before the pass runs. A sequence cut in two simply loses its ligature; half
  a ligature glyph is never drawn.
- ImGui's log and the frame record receive the source text, so tests, copy and paste never see private codepoints.
- **Setting.** `editor_settings.json` gains `"codeLigatures"` (default `true`, Edit > Preferences); off draws the plain
  glyphs. JetBrains Mono also ships `calt` ligatures and gets them when its rules fit the subset (checked in phase 0).

**Read-only text first, edit fields later.**

1. **Phase 1:** every mono text the kit paints: console lines, paths, the status bar's numbers, the guid line, the
   Persist table's before and after values, the stats chip, and the values of fields that are not being edited
   (graft 4 paints them). While a field is being edited, ImGui draws its buffer through its own text path, so that text
   shows without ligatures; nothing moves when editing starts, because the cells are the same.
2. **Phase 4:** the active edit buffer. The kit draws the buffer itself at ImGui's origin and scroll, with ImGui's
   text colour pushed transparent around `TempInputText`; caret and selection stay ImGui's. A sequence that holds the
   caret is drawn as plain characters, so typing `!`, `=`, `=` shows each step before it joins.

**Cost.** The pass runs on mono text only: per character, one table lookup on the first glyph plus the context checks
of the few candidate rules. `bench_editor` gains a console scenario that holds it inside the kit's frame budget
(3.16.10).

**As built (phase 1),** with the corrections of the phase 0 memo (`text/glyph_substitution`, `text/code_ligatures`,
`text/ligature_atlas`, `text/shaped_run_cache`):

- **The subset Fira Code 6.2 needs:** chained contexts in all three formats (format 1: 72 subtables, format 2: 10,
  format 3: 181, 575 rules of which 262 ignore rules), single substitutions in both formats (185 nested lookups) and
  extensions. Its `calt` also holds one multiple substitution (type 2, U+2E3A and U+2E3B, outside the baked ranges).
  **Correction:** a lookup outside the subset (types 2, 3, 4, 5, 8, an undefined subtable format, mark filtering sets
  or mark attachment classes) is skipped and leaves its glyphs unshaped, while the rest of the feature still applies;
  one INFO names the skipped lookups. A font is turned off only by a damaged table (one WARN) or the advance check.
- **Compiled form.** Instead of a table of kept rules keyed by the first glyph, the kit keeps a checked copy of the
  `GSUB` table and of GDEF's glyph classes, with one start-glyph bitset per replayed lookup (the memo's measurement:
  this took a 43-character line from 4.2 ms to 110 microseconds in Debug, 30 in Development). `load()` checks every
  structure a replayed lookup reads before anything runs: the lists, each subtable, coverage table (sorted, as the
  binary searches need), class definition, rule set, rule and lookup record, every substitute against the glyph count
  and every record's sequence index against its rule's input. The lookups the records call are followed with a work
  list, not recursion; replay nests at most 8 deep and a rule matches at most 32 input glyphs.
- **Work budgets (review fix).** Offsets may alias one structure many times over (a rule set listing one rule
  thousands of times, a lookup list naming one lookup), so neither the table's size nor its structure bounds the work,
  and both stages count it. `load()` spends at most `MAX_LOAD_WORK` (4 Mi units: one per lookup, subtable, coverage
  entry and walked glyph, class range, rule-set entry, rule sequence and record, feature lookup index and bitset word)
  and refuses a table that needs more as damaged (one WARN; Fira Code 6.2 needs about 13 Ki). Pending lookups are
  queued once each, a feature or lookup index named twice is walked once, the lookups a lookup's records call are
  queued only once that lookup is known to be replayed (a lookup skipped for a later subtable's format brings in
  none), and each start-glyph bitset spans only the glyphs its coverages list. `apply()` spends at most
  `replay_work_budget(n)` on a run of n glyphs (4096 per glyph, at least 64 Ki; the bundled fonts spend about 350 per
  glyph at most, even on a line of operators) and returns false when the budget runs out; `shape()` then draws that
  run plainly, never a half-replayed one.
- **The closure** is the set of glyphs the replayed single substitutions reach from the glyphs of the baked
  characters, found by one walk over the substitutions indexed by input glyph, which stops (`TOO_MANY_GLYPHS`) as soon
  as more alternates appear than the 6400 private codepoints hold (review fix: the first build's fixpoint did not
  finish within a minute on a chain of 65518 substitutions). **The advance check** requires every substitution in it
  to keep its input's advance (it covers a proportional font named as the code font). Fira Code's arrows turned out
  to be `.seq` pieces of one cell each, not spacer plus ligature; nothing depends on which.
- **The character map** of the code font is read by the same functions as `check_font_data` reads it
  (`format4_glyph`, `format12_glyph`: stb_truetype's own format 4 binary search with the file's search fields, its
  format 12 group search), so the shaper maps every character to the glyph ImGui bakes (review fix: a separate
  binary search plus delta disagreed with stb_truetype on a `glyphIdArray` entry).
- **The reader and the check live in `conjure_text`** (`19_ui_system.md` 3.1, 3.2), so the game UI reads and checks
  its fonts with the same code. The OpenType reader (`conjure/text/opentype_font.h`: `opentype_font`, `format4_glyph`,
  `format12_glyph`, `read_face_metrics`), the bounds-checked big-endian reads (`byte_reader.h`) and the font check
  (`font_check.h`: `check_font_data(data, characters)`, the characters now a parameter) moved out of the kit's `text/`
  into that engine module, ImGui-free and public; `conjure_editor_kit` depends on `conjure::text`. The kit keeps its
  `GSUB` reader, code ligatures, ligature atlas, shaped-run cache and typography, and `font_loader`'s
  `check_font_data(data)` is a thin wrapper that passes the kit's baked characters (`BAKED_CHARACTERS`). The refusal
  messages moved unchanged, so they still speak of the editor, because the kit's tests compare them. The hand-built
  test fonts moved with the reader, to `conjure/testing/truetype_builder.h` in the test support library (amended
  2026-12-11).
- **The atlas.** The private codepoints are assigned once per face, in glyph order, so MONO, MONO_SMALL and LOG share
  them. `AddCustomRectFontGlyph` refuses an empty rectangle, so an alternate without ink is added with
  `ImFont::AddGlyph` after `Build()` (then `BuildLookupTable()`). Rasterising uses ImGui's own `imstb_truetype.h`,
  compiled as static functions in `ligature_atlas.cpp` with ImGui's configuration (the memo's spike used the pinned
  stb repository instead), so the alternates come from the same rasteriser as every other glyph. Advances and
  offsets are computed as ImGui's builder computes them, and at a rasterizer density above 1 the quads are scaled
  back.
- **Atlas bounds (review fix, redone in review round 2).** The glyph boxes come from the font and ImGui asserts on a
  custom rectangle over 0xFFFF on a side and on one its builder could not place, so `ligature_glyphs::reserve()` takes a
  font's alternates only when every glyph box is at most `MAX_ALTERNATE_EMS` (4) ems on a side (read in font units
  against `unitsPerEm`, so the bound does not depend on the size), every raster box at most `MAX_ALTERNATE_PIXELS`
  (4096, the widest texture ImGui chooses for itself) on a side, and `predict_packing` says the build places every
  custom rectangle and every glyph. `predict_packing` replays steps 1 to 6 of ImGui 1.91.9b's stb_truetype builder with
  ImGui's own code and inputs: each source's glyph list (deduplicated per font as ImGui does), the boxes at their
  oversampling, the texture width from the surface (or `TexDesiredWidth`), then stb_rect_pack (compiled in
  `ligature_atlas.cpp` as `imgui_draw.cpp` compiles it) over the custom rectangles and each source's glyphs, so its
  places are the ones `Build()` gives (tests compare the width and every place exactly, for test fonts from 8 to 100 px
  and for the bundled fonts from kit scale 1 to 6 at densities up to 4). Requiring every glyph to land also keeps
  alternates from pushing ImGui's own glyphs out of the texture. The first build's check (a 256 px box limit, and
  `rectangles_fit`, a proved bound with a 512 px width floor) refused the bundled Fira Code at valid settings: its
  widest alternate is 2.31 em, so a Retina display at `fonts.size` 24 and 300 % lost every mono role's ligatures, and at
  kit scale times density 8 the third role lost them too. The typography reserves the alternates in a pass of their own
  after every role font is added (MONO, then MONO_SMALL, then LOG), so the last `reserve()` that succeeds has foreseen
  the atlas `Build()` packs. Since 2026-11-18 `reserve(..., maxTextureSize)` also refuses alternates that would make
  the texture ImGui allocates larger than the GPU takes ("its N alternate glyphs would make the font texture W x H,
  past the GPU's limit of L a side"): `atlas_packing::textureHeight` is that allocation (the rows rounded up to a power
  of two, one more with `NoPowerOfTwoHeight`) and `fits(limit)` checks it and the width; `ATLAS_MAX_HEIGHT` (32768,
  ImGui's own) moved into `ligature_atlas.h`. The order is greedy: when only some roles fit, the earlier ones keep
  theirs, and an earlier one can even be refused while a later, smaller one is baked (seen with a hostile font or a
  forced narrow `TexDesiredWidth`; the GPU's limit can cut the same way; open). Only some roles fit with the bundled
  Fira Code too, at kit scale 6 and density 4 on a 16384 GPU: MONO keeps its alternates, MONO_SMALL and LOG lose theirs
  (3.16.2, typography as built). A refused role draws plain glyphs.
  `reserve()` logs nothing: `refusal()` gives the reason, and the typography logs one WARN per typography and font file
  naming the refused roles (`log_once` with the key `code ligatures refused: <path>`), however the refused roles change
  between rebakes. An atlas built with another builder (FreeType) silently gets no alternates. `draw()` writes only
  inside the rectangle ImGui placed.
- **Font checks extended (review fix).** The design asked for `font_loader`'s checks to cover every glyph id the
  rules name. As built they cover every glyph's location (inside the glyph table, in order) and the 10-byte header the
  rasteriser reads of any glyph that is not empty, and refuse an em outside 16 to 16384 units (`MIN_UNITS_PER_EM`,
  `MAX_UNITS_PER_EM`, in `check_font_data` and in the shaper's own reading). Outlines (contours, points, composite
  components) are not checked: the same risk as for the glyphs ImGui bakes itself.
- **Drawing.** A least-recently-used cache of 1024 shaped runs, keyed by role and the FNV-1a hash of the text and
  holding the text itself (a collision is a miss), keeps steady frames from shaping or allocating. `measure()` never
  shapes. Text that is not valid UTF-8 is not shaped and draws plainly (its masked characters still masked, below);
  characters outside the baked ranges keep their bytes and match no rule. `typography::draw` takes the ellipsis itself
  (`clipWidth`): it cuts at a character boundary before the pass and ends in U+2026, or three dots in a font without it.
- **Private-use characters in the text (review fix).** The alternates are baked under private codepoints of the role
  fonts, so a literal U+E000 + k in a text would draw alternate k. `code_ligatures::masked()` names those codepoints,
  and the mono roles draw each one in a text as U+FFFD (ImGui's fallback glyph): `shape()` writes it when ligatures
  are on, and `typography::cells()` when they are off (those runs are cached under keys of their own, and a text
  without the bytes 0xEE or 0xEF returns at once). Other private-use characters keep their bytes. **Review round 2:**
  `shape()` refuses text that is not valid UTF-8, yet ImGui's decoder still draws the valid characters in it, so with
  the ligatures on a U+E000 beside a stray byte drew alternate 0; `cells()` now masks such a run as with the
  ligatures off. That masking decodes with ImGui's own decoder (`ImTextCharFromUtf8`), so it finds exactly the
  characters ImGui would draw, and every other character still decodes as before: U+FFFD takes the three bytes of the
  character it replaces, all six non-zero (ImGui counts the non-zero bytes past a damaged character to decide how
  many that character takes).
- **Correction (memo 6): logging.** `ImDrawList::AddText` never calls `LogRenderedText`, so `typography::draw` hands
  the source text of every role to ImGui's log itself (whole, as ImGui's own ellipsis does); the painter only adds it
  to the frame record.
- **The setting** is `codeLigatures` in `editor_settings.json`. The Code Font page in Preferences sends
  `editor.preferences.set {codeLigatures}` from the UI client. The dispatcher saves the change at once.
  `theme_applier` passes it to the typography every frame. The fonts need no rebake.
  `editor.preferences.get` reports this choice among the user settings (04_editor.md 3.15). Both preference
  commands work headless with flags NONE and leave Undo and the revision alone.
  `set` answers `persisted` false without a user configuration folder,
  or with one WARN when the file cannot be written (the change then lasts for the session), as `editor.theme.set`
  does.

## 3.16.3 Mockup geometry

These are the mockup's numbers, worked out from its CSS at 1:1 (the browser runtime it needs, `support.js`, is not in
the artifact, so it cannot be rendered locally). Version 1 of the conformance references (3.16.10) was written by hand
from these tables. Since 2026-12-09 the approved editor is the reference (3.16.12): version 2 is captured from its
frame record, and the rows below that editor UX round 2 changed (the menu bar's title area, the toolbar, the Persist
pill, the view-options strip, the Scene overlays, tree rows, the entity block, property rows and the status bar)
describe the approved editor, with the mockup's part kept where it still holds.

**Frame.** The editor keeps the operating system's caption, so the mockup's 32 px title area and its 1 px bottom line
are not drawn. The editor's client area is therefore **1600 x 867**, and every region keeps the mockup's size:

| Region | x | y (editor) | y (mockup) | Width | Height | Edge |
|---|---|---|---|---|---|---|
| Menu bar | 0 | 0 | 33 | 1600 | 26 | 1 px `line2` below |
| Toolbar | 0 | 27 | 60 | 1600 | 40 | 1 px `line2` below |
| Hierarchy column | 0 | 68 | 101 | 262 | 538 | 1 px `line2` at x 262 |
| Centre: tab strip | 263 | 68 | 101 | 996 | 28 | `line2` below |
| Centre: view-options strip | 263 | 97 | 130 | 996 | 32 | `line2` below |
| Centre: Scene picture | 263 | 130 | 163 | 996 | 476 | |
| Inspector column | 1260 | 68 | 101 | 340 | 538 | 1 px `line2` at x 1259 |
| Bottom dock, left (Assets, Persist, Profiler, History) | 0 | 607 | 640 | 946.3 | 236 | `line2` above and to the right |
| Bottom dock, right (Console, AI Session) | 947.3 | 607 | 640 | 652.7 | 236 | |
| Status bar | 0 | 843 | 876 | 1600 | 24 | |

The default layout constants of 3.14 (262, 340, 236, a 0.59 bottom-left share) already match.

**Elements** (px at 100 %; widths include padding; `.xx` names the mockup's CSS class):

| Element | Geometry and anatomy | Tokens |
|---|---|---|
| Menu bar | padding 0 6, gap 2; items are borderless ghost buttons 22 tall, padding 0 10. Since 2026-12-09 the title area follows the menus (the mockup's title row, 3.16.12): the project's name (`muted`), "/" (`faint`) and the scene's file name (`strong`), 8 apart, then, only while the scene has unsaved changes, a 7 px `play` dot 6 after it with the tooltip "Unsaved changes" | `menu`; items `CONTROL` in `text` |
| Toolbar | padding 0 10, gap 10. Order since 2026-12-09: tools group (Select, Move, Rotate, Scale), the space toggle in a group of its own, Snap and its step, spacer, play group, spacer, Layout. The two spacers are equal, so the play group centres between Snap's step and Layout. The mockup's state text, Undo, Redo and separator are left out (3.16.12); Pivot and the Persist pill are gone (2026-12-09) | `chrome.toolbar` |
| Segmented group | `sunken`, radius 6, padding 2, gap 2, 30 tall. Tools: four 28 px toggles (122 wide; the mockup's five, 152); space: one 28 px icon button (32 wide); play: three 34 px buttons (110 wide; the mockup's four, 146) | `sunken` |
| Icon button `.ib` | 28 x 26, radius 5, transparent, 16 px icon 6 in and 5 down. On: `accentSoft` fill, `accentText` icon. Variants: play 34 x 26, header action 22 x 22, small 24 x 24 (the view-options strip, 14 px icon); the space toggle's icon is 18 px (`ICON_XLARGE`) | `text` |
| Value button `.tb` | 26 tall including its border, padding 0 10, gap 6, 1 px `controlLine` border, radius 5, `control` fill; optional muted detail, leading 12 to 14 px icon, trailing 10 px chevron. Small variants 24 and 22. Snap is one with its 16 px `snap.magnet` icon and no label | `CONTROL` in `text` |
| Play controls | Since 2026-12-09: Play/Pause, one toggle (the Play icon in `play` while editing; the Pause icon in `text` while playing; the Pause icon on, `playSoft` fill and `playText`, while paused), then Stop and Step in `text`. The lit controls show the play state; the mockup's state text after them is left out (3.16.12) | |
| Persist pill | gone since 2026-12-09: the Persist panel's rows list the pins and go to them, and its tab counts them (3.16.11). It was a `.tb` with `persist` border and text on `persistSoft`; filled 13 px pin plus "Persist 4"; pressed, it opened the pinned list (3.16.11, phase 2) | |
| Separator `.sep` | 1 x 20 | `controlLine` |
| Tab strip and tab | strip 28 plus a 1 px `line2` bottom line that runs under the active tab; tab padding 0 12, gap 6, 1 px `line2` right edge, no close or menu button. Width 12 + [12 icon + 6] + text + [6 + badge] + 12 + 1. Active: `panel` fill, `strong` text, 2 px `accent` bar along the top | `tabbar`; `BODY` `muted` |
| Tab badge, status dot | badge 15 tall, padding 0 6, radius 8 (Persist: `persist` on `persistSoft`; Console: `playText` on `playSoft`); dot 7 px `ONLINE` | `BADGE` |
| Panel header `.ph` | single-panel node (Hierarchy): 28 plus 1 px `line2`, padding 0 10, gap 8, title flex, 22 px action | `head`; `HEADING` `strong` |
| Search field | 26 tall plus 1 px border, padding 0 8, gap 6, radius 5, 12 px search icon; console filter 22 tall, no icon | `sunken`, `controlLine`; placeholder `faint` |
| Tree row `.hr` | 22 tall, gap 6, indent 6 + 16 per depth; chevron 10 (or a spacer), type icon 14, name, trailing child count. In play (since 2026-12-09; the mockup's pin + "entity" and pin count are gone) two fixed marker columns end every row: from the right, the 6 px change dot (`play`), 5, the 11 px pin (filled, `persist`), 4, then the count; the dot shows only while a change of the entity is kept by no pin. Selected: `accentSoft` fill, radius 4, x 4 to 258, name `accentText` | `BODY` `text`; root `HEADING` `strong` |
| Panel footer | 24 plus 1 px `line2` above, padding 0 10, start and end text | `CAPTION` `faint` |
| View-options strip | 32 plus 1 px `line2`, padding 0 8, gap 8. Since 2026-12-09 icons, each control's name in its tooltip; since 2026-12-23 (#350) the first toggle says 2D or 3D in text instead, on a 24 x 24 button: the 2D and Orthographic toggles, Shaded (a 24 px button of `view.shading`, `view.shading.occlusion` while Ambient occlusion, with a chevron), spacer, the Grid, Bounds, Physics, Gizmos and Info toggles, separator, Focus ("Focus (F)"); the toggles and Focus are 24 x 24 with a 14 px icon, on in the accent tone. The mockup's checkboxes (gap 5) and text are gone | `panel` |
| Checkbox `.chk` | 14 x 14, radius 3, 1 px `controlLine`, `sunken`; on: `accent` fill and border (as built the accent fill, `ACCENT_FILL`), plus a tick in `accentText` (3.16.12) | |
| Scene overlays | stats chip at 12, 12 (padding 8 10, radius 6, gap 3, four lines `MONO_SMALL`) and cursor chip bottom left 12 / 10 (padding 4 8, radius 5), both only with Info on (off by default since 2026-12-09); view-axes disc 64 px at top right 12; selection outline 2 px `accent`, radius 7, 4 px outside the bounds; camera frame dashed 1 px `frame`, labelled with the camera's name alone; play border 2 px `play` inside the picture, drawn last, over the marks, the gizmo and every overlay. The mockup's play banner (bottom right 12 / 10, padding 4 10, radius 5, `playSoft` / `playText`) is gone (2026-12-09) | `overlay` |
| Entity block | padding 10 10 8, gap 6, 1 px `line2` below. Row 1: checkbox, 26 px name field (`TITLE`), the entity pin (an icon alone since 2026-12-09, play only), then the settings button (`action.more`, "Inspector settings", whose menu holds Advanced). The mockup's row 2, guid (`MONO_SMALL`, elided) and Layer, is gone since 2026-12-09: Layer is the Entity section's row, the guid its Guid row in Advanced. Prefab banner: padding 5 8, radius 5, gap 6. Open / Revert / Apply: 24 tall, flex 1, gap 6. Below them, while an Apply is refused, its reason in `BODY`, wrapped to the block's width, after the block's gap (amended 2026-12-24, #379) | banner `prefabSoft`, `prefabLine`; the reason `ERR` |
| Entity section | since 2026-12-09, a component section titled "Entity" between the entity block and the components, open by default: the Layer row (an enum field of the project's layer names), and in Advanced the Guid row (`MONO`) and the entity's own components as groups; its header pin persists the entity's settings (3.16.12) | as a component section |
| Component section | 1 px `line2` above; header 28, `head`, padding 0 10, gap 8: chevron at x 10, icon at 28, title at 50, trailing pin, checkbox or mono tag; since 2026-12-27 (#427) the checkbox, a component's switch, stands between the icon and the title. Body padding 8 10 10, row gap 5 | `HEADING` `strong` |
| Property row | 22 tall. Slots in a 340 px inspector since 2026-12-26 (#419, 3.16.12): status 10 to 21 (11: the row's pin, else its change dot), label 27 to 105 (78), the divider's line 108 to 109, values 119 to 330 (211; since 2026-12-09 they were 111 to 330); no pin slot at the end, a row is pinned by Alt + left click, or since 2026-12-26 (#420) by the pin its status column offers under the pointer. The mockup's were change dot 10 to 16, label 22 to 100, values 106 to 304 (198), pin 310 to 330 (20) | label `BODY` `muted`; `persist` while the row is pinned |
| Value field `.fld` | 22 tall, 1 px `controlLine`, radius 4, `sunken`, padding 0 6, `MONO` `strong` (`BODY` for text values) | |
| Axis tag `.ax` | 14 x 22, radius 4 on the outer side, joined to its field (3.16.12) | axis colours, `AXIS` |
| Colour swatch, asset slot | swatch flex, 22 tall, radius 4, filled with the value; asset slot: 22 px thumbnail then a text field; without a picture the thumbnail holds a 16 px icon of the kind of asset since 2026-12-26 (#417). A colour's row is its numbers, then a square swatch, since 2026-12-27 (#481); a slot for a picture is 44 tall, with a picker and a Clear, since 2026-12-28 (#487) (3.16.12) | icon `strong`, `faint` in an empty slot |
| Pin `.pin` | 20 x 20, radius 4, transparent, 13 px outline pin in `faint`; on: `persistSoft` fill, filled pin in `persist`. Since 2026-12-09 a property row shows its pin in its status column as an 11 px icon alone in `persist` (filled, or the outline for a partial pin), no square; the pin an unpinned row offers under the pointer is the outline in `faint`, `muted` when pointed at | |
| Change dot, persisted field | dot 6 px `play` in the status column (the change slot until 2026-12-09); persisted field: `persist` border plus a 1 px `persistSoft` ring outside, on one vector component alone where only that component is pinned | |
| Add component | full width, 28 tall, dashed 1 px `controlLine`, 12 px add icon; wrapper padding 12 10 | |
| Thumbnail | 72 x 72, radius 6, `sunken`, 1 px `line`; caption 76 wide, `CAPTION`, one line with ellipsis | |
| Panel tool row | 30 plus 1 px `line2`, padding 0 10, gap 8 (Persist: info text, spacer, Clear all; Console: All levels, filter, Auto-scroll, Clear) | |
| Persist table | columns `150 170 1fr 150 26`, gap 10; header 24 `CAPTION` `faint` with a `line` rule; rows 30 with `line` rules; edit column `LOG`: before `faint`, arrow `text`, after `persist`. Since 2026-12-09 the rows are selectable, the primary selection's pins drawn selected (3.16.11). Since 2026-12-22 (3.16.12, #327) Entity, Value and Changed by resize, Changed by (after the `1fr` column) by its leading edge, and the skipped table's Entity and Value; one unbroken 1 px `line2` line per resizable column from the header's top through every row | |
| Console line `.log` | `LOG`, 19 tall, gap 10: time (12 cells) `faint`, level (40) INFO `accent` / WARN `play`, category (64) `muted`, message `text` (WARN rows `playText`), ellipsis. Since 2026-12-22 (3.16.12, #327) the Console and AI Session logs resize the time, level and category columns (the AI Session's level and kind: it has no time column), one unbroken 1 px `line2` line down the gap after each through the lines shown | `sunken` |
| Status bar | 24, padding 0 10, gap 16, no separators. Since 2026-12-09: the `ONLINE` dot + AI port and clients, leading, only while an AI transport is open (the TCP port listens or a stdio agent is connected), spacer, build and GPU, fps and ms (`MONO_SMALL`). The mockup's AI state ("Ready"), scene and unsaved (`statusDim`) and pin + persist count are gone (3.16.12); the title area's dot marks unsaved changes | `chrome.status`; `CAPTION` status text |

Structural lines are `line2`, data rules are `line`, control edges are `controlLine`; there are no rules inside content
and splitters are 1 px. The one exception is a resizable column boundary, a 1 px `line2` line at rest in a property
section, a table and a log (amended 2026-12-22, #327; 3.16.12).

## 3.16.4 Widgets

Each widget has props, `measure`, `draw` and a free function (3.16.1).

- **Buttons:** `button` in looks FRAMED (`.tb`), GHOST (menu bar), DASHED (Add component) and PRIMARY, with the PERSIST
  tone for the Persist pill (the inspector's entity pin since 2026-12-09, when the pill went). Options: detail text in
  `muted` (mono where it is a number), icon, trailing chevron, shortcut hint in `faint`, width auto or fill.
- **Small controls:** `icon_button`; `toggle` (on is `accentSoft` with `accentText`, with a tone option such as the play
  group's `playSoft`); `segmented`; `checkbox` with a tick (as built in `ACCENT_FILL_TEXT`, the theme's `accentText`,
  on the accent fill `ACCENT_FILL`, 3.16.12); `pin_toggle`; `badge`; `dot`; `text`; `separator`; `dropdown`.
- **Fields.** Each returns `edit_result {started, changed, committed}`, which feeds the undo stack's coalescing.
  - `text_field`; `search_field` (with icon); `number_field` (`DragBehavior` plus `TempInputScalar`, with the `inf`,
    `-inf` and `nan` spellings of 10_core.md C15);
  - `vector_field`, with axis tags joined to their fields;
  - `colour_swatch`, which opens the kit's colour picker; `asset_slot` (thumbnail plus name);
  - field marks: PERSISTED (`persist` border plus a `persistSoft` ring), INVALID, READ_ONLY.
- **Phase 4 widgets:** `progress`, `sparkline` (replaces `PlotLines`), the colour picker, the gradient-stop editor.
- **The authoring API,** used by the kit's own widgets and by modules alike:
  - `widget_scope`: takes a rectangle from the current layout slot, registers the id (`ItemSize`, `ItemAdd`) as the
    kit's own submission, runs `ButtonBehavior` when interactive, records the widget, and reports hovered, held,
    pressed, focused, disabled and visible. It draws nothing itself.
  - `painter`, tokens only: fill and gradient fill, stroke, dashed, ring (outside: focus, persisted), line, dot, text,
    `text_in` with ellipsis, icon, shadow (popups and menus). Shapes are pixel-snapped and borders drawn inside.
  - `id_scope` and `disabled_scope` (ImGui's id and disabled stacks).


**As built (phase 1, the authoring API).** The kit reads the current window with `GetCurrentWindowRead`, never
`GetCurrentWindow` or `GetWindowDrawList` (which calls it): those mark the window written, and `IsItemHovered()` then
says no for the title bar or tab that `Begin()` submitted while it is still the last item. ImGui's own calls inside a
`widget_scope` still mark it (the review's points below say where, and why that is harmless). A passive widget
(`interactive = false`) uses `ItemHoverable` without behaviour. `ButtonBehavior` hovers an item only once its window
existed in the previous frame, so tests run one frame before they press. The painter draws strokes inside and rings
outside a rectangle, fills straight lines as rectangles, and leaves logging to the typography. The edit session
(`edit_session.h`, owned by `kit_context`) is in place for the fields; the phase 0 memo corrected the field design,
and the build follows it:

- **`number_field` uses `TempInputText` and `from_chars`,** not `TempInputScalar`, which applies every keystroke and
  loses precision on Escape (1.23456 became 1.235).
- **A field's id is its hidden label's** (`"##key"`, `field_id`): `InputTextEx` rehashes the label, so a field with
  another id never activates. While ImGui edits, its own frame is made invisible (`FrameBg` clear, no border).
- **One reused buffer of 1 KiB** with a one-slot pending commit: a field drawn earlier in a frame can take the edit
  from one drawn later, whose final text then waits until that field is drawn. `TempInputText` takes no resize
  callback; longer or multi-line texts need their own `InputTextEx` call.

The review of phase 1 settled these points of the authoring API (each with a test that fails without it):

- **The painter's edges are exact.** A stroke of width w is drawn through `AddRect`, whose path runs half a pixel
  inside the corners it is given, so the painter insets it by `w / 2 - 0.5` (radius `radius - w / 2`) and a ring by
  `offset + w / 2 + 0.5` outward (radius `radius + offset + w / 2`): a 1 px stroke covers exactly the edge pixel and
  a 1 px ring exactly the pixel just outside (a `soft_raster` test checks 1 and 2 px at offsets 0 and 1).
  `painter::window()`, `widget_scope::paint()` and the toolbar strip's layers (review round 2: a `SEGMENTED` group
  splits the draw list when it opens and paints its track when it closes) read the draw list through
  `GetCurrentWindowRead` too, so painting never marks the window written (a test clears `WriteAccessed` around a
  segmented group). A `widget_scope` still marks it, through ImGui's `SetCursorScreenPos` and `ButtonBehavior`, which
  is harmless: both run inside the scope's constructor around its `ItemAdd`, which makes the widget the last item
  before any caller can test the hover.
- **`dashed`** makes each dash at least 1 px, caps the dash and the gap at the rectangle's longer side, counts dashes by
  index (a start far from the origin, where adding a pixel changes nothing, still ends) and writes only the dashes
  inside the clip rectangle its draw commands take, at most 32768 per edge. That is the command header's
  (`_CmdHeader.ClipRect`), which a draw list has even with no clip rectangle pushed (review round 2: the clip stack,
  read first, is empty on a module's own list after a push and a pop, and ImGui asserts on it); a list that never had
  one has an empty rectangle and gets no dash.
- **`text_in`** treats a text as fitting when it is at most 1/16 px wider than its rectangle (`TEXT_FIT_TOLERANCE` in
  `paint.cpp`): a rectangle measured for a text (a fitted button, a strip slot, a status segment) comes out a few ulps
  narrower at a UI scale that is not a power of two, and the first build cut such labels with an ellipsis at 110 %. A
  rectangle without width shows nothing of the text, ellipsis included, and the text is still logged and recorded.
  `rect::empty()` is also true for a rectangle with an edge that is not finite, so it draws nothing.
- **Ids.** `widget_id("")` is 0, as a scope of an empty key has none; an empty `id_scope` key asserts (a build
  without asserts pushes ImGui's empty label, the current seed), and `id_scope(index)` hashes the index's eight bytes
  as data (`ImHashData`), so two indices whose bytes hold `###` (0x23232301 and 0x23232302) no longer share an id.
- **A disabled widget never acts.** `ButtonBehavior` presses on a navigation activation (Space, Enter,
  `ActivateItemByID`) whatever the disabled flag, so a disabled interactive widget runs only `ItemHoverable` (it keeps
  ImGui's hovered id, as any disabled ImGui item does, and reports no hover) and lets go of the active id if it was
  held. `widget_options::allowOverlap` is an item flag, so it works for passive widgets too.
- **A header that drags its panel** (phase 2) sits below the tab bar (`InnerRect`); `StartMouseMovingWindowOrNode`
  carries every tab of a node, and undocking one window takes ImGui's internal tab-drag sequence.

**As built (phase 1, controls and fields).** `controls.h` and `fields.h`; the handbook page has the details.

- **The pattern, refined:** `measure(props, text_metrics, token_set)` (the token set gives the sizes at the kit's
  scale; still pure), `draw(widget_scope &, props)`, and a free function taking an optional rectangle (a `row_layout`
  slot), without which the widget goes at the cursor or where the current `layout_host` puts it. Props hold the state
  the model owns (`on`, `checked`, `selected`, `open`); controls return the press, fields an `edit_result`. Icon names
  are strings of the registry (`std::string_view`), not `core::string_id`.
- **Buttons:** the four looks, the `tone` emphasis, detail (`monoDetail`), shortcut (a hint in `faint` on the plain look
  at rest; hovered, held and on a tone in the detail's colour, 3.16.12), icon (`iconSize`), chevron, `control_height`
  26, 24, 22 and 28, `compact` padding 8, `fill`. `icon_button` (28 x 26, `PLAY` 34 x 26, `HEADER` 22 x 22, and since
  2026-12-09 `SMALL` 24 x 24 for the Scene view's options strip), `toggle` (`on` takes the tone's soft fill and text,
  `ACCENT` by default, `PLAY` for Pause, Play/Pause since 2026-12-09), `segmented` (a sunken track of toggles: the tools
  group is 152 x 30, the play group 146 x 30, as the mockup; 122 x 30 and 110 x 30 since 2026-12-09, 3.16.3), `checkbox`
  (14 px; ticked, the accent fill `ACCENT_FILL` and its steps as fill and edge with a `check.tick` in its ink
  `ACCENT_FILL_TEXT`, the theme's `accentText`; a `PRIMARY` button has the same fill, its label, detail, shortcut, icon
  and chevron in the same ink, 3.16.2 and 3.16.12), `pin_toggle`, `badge`, `dot`, `label` (the spec's `text`: the
  function cannot be named `text`, the typography's `kit::text` namespace has that name), `separator` and `dropdown`
  (`BUTTON` or `FIELD` look; while `open` it has a look of its own, never held's: the `BUTTON` look's hovered fill and
  the `FIELD` look's `sunken`, each inside an edge in `FOCUS_RING`, the accent, 3.16.12; pressed, open or not, it takes
  its held fill, `CONTROL_HELD` or, for the `FIELD` look, `GHOST_HELD`, as a clear checkbox's box does; a disabled one
  is drawn disabled, open or not; the menu it opens is the caller's until the phase 2 popups).
- **Accessible names:** an icon button, toggle or pin records its `label` as its text, never drawn, so tests find
  "Stop (Shift+F5)" in the frame record (and the AI protocol's inspection of the record, once it exists; no command
  reads it in phase 1).
- **States:** a widget draws from `widget_scope::look()`, its state plus a `state_preview_scope`'s (hovered, held,
  focused; the Widget gallery's columns), and acts on the real state. The focus ring is 1 px of `FOCUS_RING` just
  outside. **Disabled** is one look for every tone and look: the control fill with the dimmed edge `DISABLED_LINE`
  (neither for a ghost) and the dimmed content `DISABLED_TEXT` (3.16.2 as built), also for a field's text,
  placeholder, search icon and chevron, a checkbox's box and tick, a vector field's axis tags, the swatch and the
  asset slot's square. A disabled colour swatch's value, and a disabled asset slot's thumbnail, is drawn moved half way
  towards `panel` (`DISABLED_SWATCH_MIX` 0.5 in `fields.h`, as `DISABLED_LINE_MIX` moves the edge) inside the
  `DISABLED_LINE` edge, so it recedes with the rest of a disabled column and stays recognisable (3.16.12; the first
  build drew the value unchanged). Only the colour moves: the alpha is the value's, so a transparent value stays
  undrawn and a translucent one keeps its opacity (review fix: mixing the alpha towards the opaque panel showed a
  transparent value as a half-opaque square of its hidden colour). A toggle or pin that is on keeps a plain control
  fill and gains a `DISABLED_LINE` edge (`disabled_line(on)`): in High contrast `control`, `sunken` and `panel` are one
  black, and the edge is what still shows it is on. The spec's "content in faint" over the tone's own fill was
  unreadable on High contrast's yellow accent, and the first build's faint content (High contrast's `#c4c4c4`, nearly
  its white text) and plain edge made a disabled control there look almost enabled (the owner's ruling of 2026-11-18,
  3.16.12). Every state's content reads on its fill (the content guarantee, 3.16.12): text at 4.5:1 and icons at 3:1
  on the rest, hovered and held fills of every family, the disabled look and a shortcut hint at rest at the contrast
  class `faint` has there; `test_controls.cpp` measures it on the drawn vertices of 16 widgets, and a button's
  shortcut on its rest, hovered and held fills (framed, ghost, and the accent, play and persist tones), in every
  built-in theme.
- **Fields:** `text_field`, `search_field`, `number_field` (over `f64`, `f32`, `i64`, `i32`), `vector_field` (2 to 4
  floats), `colour_swatch`, `asset_slot`, with `field_mark_flags` `PERSISTED`, `INVALID`, `READ_ONLY` (renamed from
  `field_marks` in review round 2: a flag set's name ends in `_flags`, `docs/CONVENTIONS.md`) and `field_height` 22
  and 26. `edit_result` is `{started, changed, committed, cancelled}`: the memo's `cancelled` is the fourth member, so
  the undo stack sees an edit that ended without a value. `submitted` (an Enter that left the value as it was) and
  `refused` (2026-12-25: a number field's edit that ended on a text that is no number of the field's type, so that the
  old value stands) let a dialog answer the key or click that ended the edit. A field's edge is accent while edited (or
  held), then error, persist, faint under the pointer, `controlLine`. Fields are passive scopes that test the click and
  the navigation activation themselves (`ButtonBehavior` would clear the active id on release and end the edit); the
  edit's text is pushed in the field's colour and font, and `TempInputText` is bracketed as the kit's own item for the
  stock-item counter.
- **The edit covers the whole field (review fix).** `TempInputText` edits over the field's whole rectangle, with
  ImGui's `FramePadding.x` set to the kit's left inset (the padding, plus the icon and its gap in a search field) and
  only the draw list clipped, from where the text starts to the inside of the edge. The first build gave ImGui the
  text area alone, so a click on a field's padding or icon started an edit ImGui never took (an assert). Now ImGui
  takes every click the field does: one on the padding or the icon puts the caret at the nearer end, and one on a
  field being edited moves the caret. A click must also land inside the frame ImGui computes (its corner plus its
  size, which a rounding can put an ulp inside the field's edge); one on that sliver starts nothing.
- **Narrow fields.** A field narrower than its padding has no text area: it shows no text and starts no text edit (a
  number field can still be dragged), and an edit whose field loses its text area ends there, committed.
  `edit_session::run` never hands `TempInputText` a frame without area, and an asset slot clamps its thumbnail and
  name field so neither is inverted.
- **The edit session, reviewed.** The pending slot keeps the displaced field's starting text, so `collect` compares the
  final text with the text the edit started from, not with the value as drawn later. A text longer than the buffer is
  cut at a UTF-8 boundary and edited read-only with one WARN, and a cut text is never committed. The session belongs to
  the ImGui context it began in and follows it through that context's shutdown hook, as `theme_applier` does (review
  round 2: the first build compared context pointers, so an edit open when its context was destroyed, the engine's ImGui
  layer detaching, could commit its stale text into a context created later at the same address). A context destroyed
  with an edit open forgets it (`reset()`), so no later context, at the same address or not, receives it; the first call
  in another live context also forgets it, and the session then follows that context (the hook moves with it; `reset()`
  itself keeps the context). A field lets go of an edit ImGui still holds that the session forgot. `has_ended(id)` lets
  a field format its value for `collect` only when an edit ended, and `run()` leaves the final text in `buffer()`, so
  the frames of an edit allocate nothing (a test checks it). A second displacement before the first is collected still
  overwrites the one pending slot (open).
- **Number fields (memo correction 1):** `DragBehavior` while idle (live values, `started` on the first change,
  `committed` at the release, `cancelled` when the value ends where it started or on Escape, which writes the start
  value back), and `TempInputText` with `from_chars` for the text, never `TempInputScalar`. The text edit starts on
  Ctrl+click, a double click, Enter (navigation with `PreferInput`) or a click released without a drag (ImGui's
  `ConfigDragClickToInputText`, always on). The text is the shortest that reads back exactly (a `f32` as a float:
  "0.9"), `inf`, `-inf` and `nan` (C15), and negative zero shows as 0; it is parsed with `from_chars` (spaces and a
  leading `+` allowed), held within the limits, a NaN refused when there are limits, and an integer field refuses a
  fraction or a value its type cannot hold.
- **Number fields, reviewed.** Every text edit starts through a navigation request with `PreferInput`, as
  `DragScalar` does, so ImGui takes it wherever the click landed, with the whole text selected. Integer fields keep
  their values in `i64` throughout, never in a double (review fix: a value above 2^53 was silently changed and
  `INT64_MAX` refused): digits are read exactly, so every value of the type is reached; the limits are the whole
  numbers within them (`ceil` of the minimum, `floor` of the maximum, saturated to the type; a maximum of 9.5 gives
  9, by text and by drag), and the drag start is kept exactly (`begin_drag(id, i64)`). A number written with a point
  or an exponent must be whole and below 2^53, where a double still names one integer. One leading `+` is accepted,
  and only before a digit (`++5`, `+ 5`, `+-5` and `-+5` are refused). Enter during a keyboard tweak (Space, then the
  arrows) opens the text edit as the same transaction, one `started` and one end, and Escape there puts the tweak's
  start value back. Dragging a NaN changes nothing and reports nothing (NaN-aware comparisons).
- **Number fields, review round 2.** A double becomes a single by rounding to nearest exactly as IEEE 754 does
  (`from_f64<f32>`, which never casts a value beyond the single's range): below FLT_MAX plus half an ulp (2^128 - 2^103)
  it gives FLT_MAX, so FLT_MAX's own shortest text "3.4028235e+38", typed into an `f32` field, reads back as FLT_MAX
  (the first build's guard sent every value above FLT_MAX to infinity, against "the shortest text that reads back
  exactly"); from there on, the infinity, so a fixed-decimals `f32` beyond its range shows as "inf". A fixed-decimals
  text longer than its buffer (fixed notation spells out up to 309 digits before the point) falls back to scientific
  notation with the same decimals ("1.00e+300"), so every value's text fits 25 bytes and an `f64` field holding 1e300
  shows, and starts its edit from, "1.00e+300" instead of an empty text; `format_number` returns an empty text only when
  not even that fits its buffer (one under 25 bytes).
- **Vector fields:** each component is a number field joined to its 14 px axis tag (3.16.12), components `GAP_ROW`
  apart: 198 px gives three 48 px fields (`arrange_vector`). W takes `muted`. Since 2026-12-09 the components abut
  (`GAP_VECTOR` 0; the tags are 15 px since phase 4b): 189 px gives three 48 px fields. Since 2026-12-27 (#481) they
  lie 4 px apart (`GAP_VECTOR` 4): 197 px gives three 48 px fields, the inspector's 211 px three of about 52 (3.16.12).
- **The colour swatch** opens a placeholder popup on ImGui's popup stack, drawn with kit labels, which shows the value
  and says the picker arrives with phase 4; until then it never edits. The swatch clears the layout host around the
  popup's body, so its labels are laid out in the popup window, never by a strip or group the swatch sits in.
- **The asset slot** is a 22 px thumbnail (a preview colour, else a sunken square, with the icon of the asset's kind
  in it since 2026-12-26, #417: 3.16.12) and a text field with the asset's name. Since 2026-12-09 the field shows
  `asset_slot_props::display` at rest (the value itself when it is empty), and an edit edits the value, never the
  display: the inspector passes the asset's name outside Advanced and its guid in it. Since 2026-12-28 (#487)
  `asset_slot_props::actions` adds a picture, a picker, and a Clear (3.16.12).
- **Composites** (segmented, vector field, asset slot) open a frame scope that is passive, not hoverable and not
  focusable (`widget_options::hoverable`), place their parts at explicit rectangles under `id_scope(key)`, and put
  ImGui's layout cursor back with `layout_guard` (`save_layout_state`, `restore_layout_state`: the cursor fields
  themselves, since `SetCursorScreenPos` past the validated content asserts at `End()` under
  `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`).
- **Joined buttons** (added with the toolbar's migration): `button_props::corners` names the corners a button rounds,
  so a button joins the field after it as an axis tag joins its field. The toolbar's Snap rounds `LEFT` and its step
  field `RIGHT`, overlapping by the 1 px edge so the two share one line. A `DASHED` button always rounds all four.
  The control on the left draws the shared edge (3.16.12): a number field with `number_field_props::joinedLeft`
  clips its fill, edge and persisted ring to the right of that column (`shared_edge_clip` in `fields.cpp`, popped
  before the focus ring, which stays whole), so the edge keeps the control's colour in every state of the field. Snap's
  is `controlLine` while snapping is off (the step's own three sides are `DISABLED_LINE` then), its accent while on (so
  the lit outline is whole; the step's other sides are `controlLine`), and `DISABLED_LINE` without the Scene panel,
  when both halves are disabled. The first build drew the disabled step's dimmed edge over a live Snap's. A field is
  joined only after a control that is enabled whenever the field is.

## 3.16.5 Containers

All containers are RAII scope objects and cannot be copied.

| Container | Spec |
|---|---|
| `panel_shell` | the body of every panel. Publishes the tab decoration (icon, badge, status dot, unsaved), adds header actions, wraps the content below its strips in a scrolling child, and offers `footer(start, end)`: 24 px, `CAPTION` in `faint` |
| `toolbar_strip`, `toolbar_group` | strip sizes MAIN 40, SUB 32, TOOL 30. Groups are PLAIN or SEGMENTED (`sunken`, padding 2, gap 2, radius 1.2r). `spacer()` is flexible; `separator()` |
| `property_grid`, `property_section`, `property_row` | section header 28: chevron, icon, title, then a trailing pin or mono tag, a checkbox before the title since 2026-12-27 (#427); the header's pin shows only while pins can exist (`property_grid_props::pinColumn`, play; since 2026-12-09 it reserves no row slot). Body padding 8 10 10, row gap 5. Row slots `[status 11][label 78][values...]`, 6 px after the status and, since 2026-12-26 (#419), 14 px after the label (3, the divider's line, 10), since 2026-12-09 (`property_row_slots {status, label, values}`; they were `[change 6][label 78][values...][pin 20]`): the status column shows the row's pin while anything in it is pinned, else its play change dot, or in the dot's place an outline pin while the pointer is on a pinnable row (since 2026-12-26, #420), so a label starts at the same x on every row; a pinnable row is pinned by that pin or by an Alt + left click, which its values never see (the Inspector's row menu does the same), and its label then takes `persist`. `row_marks {changedByPlay, persisted, pinnable, pinned}` replaces `property_field_hooks`; `note()` adds an inline `CAPTION` note. As built, `property_row_props` holds `label`, `hint` (the row's tooltip), `valuesHint` (another one over the values), `marks`, `pinLabel`, `changeLabel`, `lines`, `readOnly`, `mixed` and `valueClicks`. A right click on a row or a group, right of its status column, answers `menu_requested()` (since 2026-12-25, #328, 3.16.12). A row's or a group's label is always one line: one its slot cuts ends after the last character that fits (after its last whole word until 2026-12-27, #488), and shows whole in place while the pointer rests on it (since 2026-12-25, #399, 3.16.12; Project settings wrapped it before, with `wrapLabel`, which is gone). Since 2026-12-22 (#327) each open section of a resizable grid has its own label width, kept by `property_section_props::widthKey`, and its own `line2` divider (3.16.12) |
| `tree_view` | `ImGuiListClipper`, 22 px rows, indent 6 + 16 per depth, chevron, type icon, name, trailing badge, count or dot (since 2026-12-09 a pin and a dot in marker columns of their own, `tree_row::pinned` and `tree_row::markers`, placed at `tree_row_parts::pin` and `dot`); selected row `accentSoft` with radius 4; drag and drop with an insert line; inline rename |
| `list_view` | log rows (time, level, category, message columns) and history rows. Since 2026-12-22 (#327) a `LOG` list with `list_view_props::resizable` drags its time, level and category columns, one unbroken 1 px `line2` line down each gap (3.16.12). Since 2026-12-27 (#276) a line can stand for repeats: `log_line::occurrences` shows an arrow and their count, the caller adds a row for each while it is `expanded`, and `list_view_props::rowShift` keeps the reader's row in place as rows come and go |
| `split_view` | since 2026-12-23 (code sweep F531): two panes and the divider between them. A drag resizes the first pane, a double click gives it its width back, and the width is kept per user; when both do not fit, the first gives way, down to nothing. The Assets panel's tree and table |
| `table_view` | column template such as `150 170 1fr 150 26` with gap 10; header 24 in `faint`; rows 30; `line` rules; ImGui's resize and sort kept under kit header cells (as built the kit resizes and sorts, 3.16.12). Since 2026-12-22 (#327) a resizable column shows one unbroken 1 px `line2` line from the header's top through every row, and one after the `1fr` column is dragged by its leading edge. Since 2026-12-23 (code sweep F531) `table_row::icon_text` puts an icon before a cell's text, and `table_view_props::toTop` scrolls the list to its top |
| `grid_view` | 72 px thumbnails with 76 px captions. Since 2026-12-23 (#183) `grid_view_props::bands` stands each thumbnail square on a 4 px band in the tile's `band` colour that follows its rounded corners, with a 58 px filled icon and a 16 px `mark` in the top right corner; a tile without a band reaches down over the strip. `notes` adds a second caption line, whose path loses its first folders when it is too long; `toTop` and `reveal` scroll. Enter activates once however long it is held, and the right button moves the keyboard to its tile |
| `status_strip` | 24 px; segments measured in the same frame; gap 16; no separators; gradient fill |
| `overlay_card`, `banner` | overlay card: corner-anchored, `overlay` fill, radius 5 or 6. Banner: prefab tone (`prefabSoft`, `prefabLine`) or play tone (`playSoft`, `playText`) |
| `menu_bar`, `menu`, `menu_item`, `context_menu`, `modal_dialog`, `tooltip` | re-implemented on ImGui's popup stack, keeping navigation, hover-open submenus, shortcuts, checks and the error tone. `context_menu`'s target is the last item, the window, or none (opened by `open_popup()` alone, since 2026-12-25). Since 2026-12-27 (#452) a popup list can have a search field above its rows (`popup_list_props::search`). Since 2026-12-28 (#483) every question and message of the editor is a `ui::prompt` drawn on a `modal_dialog` (3.16.12, "One plain prompt"). Since 2027-01-02 a dialog with a way out (a cancel button, or a single button) has a cross at the right end of its title that answers CANCEL; one that needs a decision has none. The export window has the same cross through `prompt_heading` |
| `empty_state`, `picture` | `picture` replaces `ImGui::Image` for the Scene and Game views |

`editor_panel` changes with phase 2: `draw_contents(editor_context &, kit::panel_shell &)` and a new `icon()`.

**As built (phase 1, the first containers).** `containers.h`: `toolbar_strip`, `toolbar_group`, `status_strip`.

- **Layout hosts.** A container becomes the kit context's `layout_host` while it is open: a `widget_scope` of a
  measured size asks it for its rectangle (`place`), so the free functions of the widgets work unchanged inside a
  strip. A widget given a rectangle never asks.
- **`toolbar_strip`** spans the width left on the line with a 1 px `line2` below it: `MAIN` 40 (the toolbar's chrome
  fill, padding 10, gap 10), `SUB` 32 (padding 8, gap 8) and `TOOL` 30 (padding 10, gap 8) show the panel behind them.
  Items are placed left to right, centred vertically, a gap apart, spacers included (CSS flex gaps). `spacer(weight)`
  returns its rectangle, so a filling widget (the console's filter) can go in it; `slot(width)` is a fixed column;
  `separator()` the 1 x 20 `.sep`.
- **The centred cluster** (graft 3's one previous-frame cache): a spacer's width is the free space the last frame's
  items left, by weight; the strip stores its totals in the window's `ImGuiStorage` under ids hashed from its own. In
  a strip's first frame the items after its first spacer are laid out and measured under an empty clip rectangle,
  so they never show out of place (3.16.13's one hidden first frame).
- **`toolbar_group`:** `PLAIN`, or `SEGMENTED` on a sunken track (padding 2, gap 2, 30 tall, `RADIUS_GROUP`). The
  track is painted when the group closes and its width is known, into the lower layer of an `ImDrawListSplitter` the
  strip opens for its groups (the kit context keeps one splitter per nesting depth and reuses them, so steady frames
  allocate nothing).
- **`status_strip`** is declarative: up to 16 `status_segment`s (text, role, colour, a `dot` or `icon` lead,
  `trailing`), arranged when it closes by the pure `arrange_status` (a `row_layout`: padding 10, gap 16, the leading
  segments, a fill, the trailing ones), painted on the status fill, one `LABEL` per segment.
- **`viewport_bar`** (added with the migration): the window a fixed bar lives in. It wraps ImGui's viewport side
  bar (`TOP` under the bars submitted before it, or `BOTTOM`; no move, resize, docking, scrolling or saved settings),
  pushes no window padding and no border around the `Begin` (the strips draw their own edges; a scoped push, as the
  tabs memo's correction 3 asks of every chrome metric), copies its name into a NUL-terminated buffer of 64 bytes, and
  takes `navigable` (false keeps keyboard navigation out: the status bar). The status bar and the toolbar are each a
  `viewport_bar` holding a strip, so they include no ImGui (3.16.7).
- **The tooltip** (`popups.h`, added with the migration, ahead of the other popups of phase 2): `tooltip(text)` shows
  a kit label (`CAPTION`, text) in ImGui's tooltip window while the pointer rests on the widget submitted last, also a
  disabled one (`IsItemHovered(ForTooltip | AllowWhenDisabled)`: ImGui's delay and stationary rule), never while a
  mouse button is down or the item is held (ImGui's active item, by the pointer or by Space or Enter), nor where a
  press left the pointer resting until it moves (`kit::tooltip_due`, `kit_context::tooltip_allowed`; the tooltip
  ruling of 3.16.12); the window takes
  the popup fill (`head`), a `line2` border, `RADIUS_CONTROL` and padding `PAD_SEARCH` by 4 (`tooltip_size`).
  `show_tooltip(text)` shows one now. Since 2027-01-02, `tooltip(text)` shows nothing when the widget submitted last
  shows that very text, whole and in view: a tooltip adds something, and a cut text is the one exception. An icon
  button's name counts as not shown. The record says which texts are whole (`record_item::textWhole`).
  The old toolbar's hints survive the migration this way; every control of the
  toolbar has one, also while disabled.
- **The migration of the status bar and the toolbar** to these strips is done (3.16.11 as built).

## 3.16.6 Icons

- **Source:** a strict SVG subset.
  - Elements: `path` (all commands; arcs are turned into cubics), `rect` with `rx`, `circle`, `ellipse`, `line`,
    `polyline`, `polygon`, and `g` with translate and scale only.
  - Stroke and fill attributes: width, caps, joins, dash array, opacities.
  - Colours: `currentColor`, `var(--role)`, or a literal hex for conventions only (the axes).
  - Anything else is refused and reported by member path, as the theme parser reports problems.
- **Built-ins** are embedded at build time like the themes. The set is the mockup's icons under these names:
  `window.*`, `tool.*` (select, move, rotate, scale, rect), `snap.grid`, `play.*` (play, pause, step, stop),
  `persist.pin` and `persist.pin.outline`, `history.undo` and `history.redo`, `chevron.down` (rotated -90 degrees when
  collapsed), `action.add`, `action.remove`, `search`, `entity.*` (scene, camera, script, group, prefab) and
  `component.*` (transform, sprite, script); `tab.*` (scene, game) and `view.2d` went on 2026-12-23: the two tabs show no
  icon, and the 2D button says 2D or 3D. New glyphs drawn in the same style, such as the console levels, are shown to
  the owner in the Widget gallery before they are used. Since 2026-12-09 (editor UX round 2) the set also holds the
  owner's own `space.global` and `space.local` (the toolbar's space toggle) and `snap.magnet` (Snap; `snap.grid` stays
  for the gallery), and house icons in the same style: `view.orthographic`, `view.shading`, `view.shading.occlusion`
  (Shaded while Ambient occlusion is on), `view.grid`, `view.bounds`, `view.physics`, `view.gizmos`, `view.info` and
  `view.focus` (the Scene view's options strip) and `action.more` (the inspector's settings button). Since 2026-12-26
  (#443) `entity.light.directional`, `entity.light.point` and `entity.light.spot` mark the lights in the Scene view, and
  `view.icons` is the switch for those marks. Since 2026-12-23
  (code sweep F531) `asset.folder`, `asset.folder.empty` (outlined: no asset in it or below it whose file is
  there, #382) and `asset.file` serve
  the Assets panel, and `asset.problem` (a missing or failed file) and the `tile.*` set its tiles (#183).
- **Rendering:** each icon is flattened once per (icon, pixel size) at 0.25 px tolerance and cached; the cache is
  dropped when the atlas or the scale changes. A draw copies the cached mesh with an offset and the token colour.
- **Fills (since 2026-12-09):** `fill-rule`, `nonzero` or `evenodd`, on any element, inherited as SVG inherits it. A
  filled shape's subpaths form one region under its rule, so holes work under either rule and either winding; rings
  that cross each other or themselves are drawn as the union of their subpaths instead. The hole work of one icon mesh
  (one icon at one pixel size, all its shapes together) is capped at 4,194,304 counted steps (a step is a segment pair
  the crossing check tests, a containment test or an edge its winding test walks, or a point a bridge or ear test
  tests); past the cap, or with a region no ear can be cut from, the icon is refused at that size: the crossed box in
  `error`, one WARN. v1 supported neither holes nor even-odd fills; the brand logo, whose third subpath is a hole in
  its first, still keeps the existing brand PNGs, and moving it off them is a later, separate item. A raster path can
  come later, or with ImGui 1.92's dynamic atlas.
- **Rules of the set (since 2026-12-23, #350, the owner's icon pass):**
  - One line weight: every line is 1.3 px wide at 100 % (1.95 px at 150 %). An icon is drawn on a canvas as large as
    the size it is shown at (10, 12, 13, 14, 16 or 18 px), so the weight is the same everywhere. The pin at 11 px and an
    empty state's larger icon scale it.
  - On the pixel grid: a horizontal or vertical line has its centre on half a pixel at 100 %, so it is one sharp pixel,
    not two dim ones.
  - Joined shapes: lines that meet share their end point, and every end and join is round (one named exception below).
    Parts touch, or stand about a line's width apart; nothing stops just short of another line.
  - A rounded corner has a radius of 1 px: frames, sheets and solid buttons (file, folder, camera body, window, Play,
    Pause, Stop, Step).
  - A corner stays sharp, with only the line's own round join, where it carries the meaning: the edges of a cube or of a
    flat face, the tip of an arrow or pointer, a crossing, a bracket. One corner has no round join at all: the point
    where the ball's path meets the floor in `view.physics`, the owner's own drawing, is a sharp miter, as a bounce is.
  - A filled part is a solid thing (a cube's front, the magnet, the Play controls), never a thicker line; shade is the
    same colour at 60 %. Arrowheads are open, at 45 degrees, the same in every icon.
  - The asset tiles (`tile.*`, #183) have a set of their own: filled, large, on a canvas of 48 units.
- **Not icons:** the view-axes widget and the gizmo are drawn by code.
- **Modules** register icons with `kit_icon_desc`; the module owns them and they are removed on detach. A missing icon
  draws a crossed box in `error` and warns once.

**As built (phase 1).** The parser (`icon_svg.cpp`) and the registry (`icons.cpp`) follow this section; the built-ins
are the 31 icons of the list above in `kit/icons/<name>.svg`, embedded by `embed_builtin_icons.cmake`, and `check.tick`,
the checkbox's tick (3.16.12), drawn in the same style and shown to the owner in the Widget gallery ([Editor: the widget
kit, icons](../handbook/editor/widget-kit.md#icons) has the details). Since 2026-12-09 the built-ins are 46: those 32
and the fourteen of editor UX round 2 above, each listed in `CONJURE_EDITOR_ICON_FILES`
(`engine/src/editor/CMakeLists.txt`). A mesh is what ImGui's own anti-aliased tessellation (`AddConcavePolyFilled`,
`AddPolyline`) produces for the flattened icon in a scratch draw list, so a cached icon has ImGui's fringes. Since
2026-12-09 a filled shape with holes is the one exception: the private `kit/icon_fill` bridges each outer ring's holes
to it and ear-clips the result, and the mesher writes those triangles in ImGui's own layout, fringe included; a shape of
one ring, or of several without a hole, is filled as before, so every earlier built-in's mesh is unchanged (a test pins
their vertex and index counts, and under MSVC a digest of their vertices). The cache is checked against the draw list's
atlas coordinates (the white pixel and the baked line texture; a rebuilt atlas rebuilds the meshes in place) and
dropped by `kit_context` when the scale changes. Paints are `currentColor` (the caller's token), a token
(`var(--accent)`: snap.grid, search, entity.script, entity.prefab and component.script carry theirs) or a literal.
`kit_icon_desc` arrives with the module records (phase 4); until then modules call `icon_registry::add`.

The review of phase 1 made the subset safe against a hostile file and the mesh faithful to SVG:

- **Limits** (constants in `icons.h`, far above any real icon): `g` nested at most `ICON_MAX_GROUP_DEPTH` 32 deep (a
  deeper group is reported and skipped without recursion), `ICON_MAX_ELEMENTS` 1024 elements, `ICON_MAX_ATTRIBUTES` 64
  per tag and `ICON_MAX_COMMANDS` 4096 path commands per icon (going over a count is reported and stops the scan); a
  viewBox from `ICON_VIEW_BOX_MIN_SIZE` 0.001 to `ICON_VIEW_BOX_MAX_EXTENT` 1e6 units with its corner within 1e6 of the
  origin; every point inside the viewBox grown by its longer side on each side; on a shape with a stroke, no stroke
  wider than that side and no dash that is not finite (review round 2: a fill-only shape is not bounded by the width and
  dashes it inherits, since SVG's initial width of 1, scaled with its groups, refused every fill-only icon with a
  viewBox under one unit); no arc with radii, centre or angles that are not finite. A file beyond a limit is refused
  like any other problem. An icon drawn larger than `ICON_MAX_PIXEL_SIZE` 1024 px, or at a size that is not positive,
  draws nothing; a mesh beyond `ICON_MAX_MESH_POINTS` 4096 points or `ICON_MAX_MESH_VERTICES` 32768 vertices (half of
  what 16-bit indices reach) at its size is refused, cached as refused and drawn as the crossed box, with one WARN each
  time it is built.
- **Fills** are normalised to clockwise before `AddConcavePolyFilled` (ImGui's anti-aliased fill expects clockwise
  points), so a counter-clockwise subpath draws the same edges as a clockwise one (a shape with holes takes the hole
  mesher's path instead since 2026-12-09, above). A drawing command after `z` starts a new subpath at the closed one's
  start, and points within 1e-3 px of the previous one are dropped.
- **Strokes.** Joins follow SVG with its initial miter limit of 4 (a sharper miter becomes a bevel); a bevel is a real
  bevel, and a round join a bevel plus a disc only where the corner differs from the miter by more than the flattening
  tolerance; a stroke that turns back on itself ends and starts again. Round caps are discs and square caps extend
  the ends. `stroke-miterlimit` itself stays unsupported. Dashes are walked by distance along the flattened polyline;
  a subpath that would need more than `ICON_MAX_DASHES` 1024 dashes is stroked solid. Discs over a translucent stroke
  still blend twice (open).
- **Zero-length subpaths and lone movetos (review round 2).** A moveto followed by segments or a closepath that go
  nowhere (`M5 5z`, `M5 5 L5 5`) shows its caps alone (a dot, a square, nothing for butt), open or closed, dashed or
  not: dashed, it is one zero-length dash, as SVG 2's dash positions give it the dash from 0 to 0. A subpath that is
  only a moveto draws nothing, neither filled nor stroked, as browsers draw it (the first build made every moveto a
  one-point subpath, so `M0 0 M5 5 L9 9` with round caps showed a stray dot, and drew nothing for `M5 5z`).
- **Discs (review round 2).** Round caps and joins are regular polygons whose sides stay within the flattening
  tolerance (0.25 px) of their circle, with at least 12 sides, a multiple of 4 (symmetric about both axes, reaching
  the radius on them), and a radius of at least 0.5 px, because ImGui drops a smaller circle and draws a thinner line
  1 px wide. ImGui's own segment count gave a disc of one or two pixels four to six sides, and the caps and joins of
  a stroke under 1 px vanished. The square cap of a zero-length subpath has no anti-aliased fringe, and square caps
  on a stroke under 1 px extend by the true half width while ImGui draws the line 1 px wide (open).
- **Opacity** is approximated: `opacity` multiplies into the fill and stroke opacity of the element and its
  descendants instead of compositing the group, so overlapping shapes show darker where they overlap.
- **Flattening** cuts a cubic into at most 64 chords, which holds the 0.25 px tolerance for control points inside the
  viewBox up to about 480 px.
- **Disabled icons.** `icon_registry::draw` takes an `icon_tint`: `OWN` (currentColor takes the caller's colour,
  tokens and literals keep theirs) or `CALLER` (every paint takes it). `painter::icon` passes `CALLER` inside a disabled
  scope, so every paint of the icon, its token and literal ones included, takes the token the caller passes; it does
  not substitute one. The kit's widgets pass `DISABLED_TEXT` there, so their disabled icons are wholly in it; a module's
  own widget does the same.

## 3.16.7 Enforcement: no stock ImGui style

1. **Include rule.** A `kit-only` rule in `tools/check_style.py` rejects `<imgui.h>`, `<imgui_internal.h>` and
   `ImGui::` under `engine/src/editor/ui/**`.
   - Listed exceptions: `imgui_frame_scope`, `editor_layer`, the DockBuilder code, `gizmo_controller`, and
     `theme_applier` until it is reduced.
   - During migration the rule covers the migrated files, so they cannot slide back. After phase 4 it denies by
     default.
2. **Stock colour table.** It names every `ImGuiCol` once (a `static_assert` against `ImGuiCol_COUNT`) and puts each in
   one of three groups. It replaces `theme_style_colours()` and its table in
   `docs/handbook/editor/editor/guides/themes.md`.
   - PRIMITIVE, coloured by a token: text, windows and popups, borders, separators and splitters, the 6 px scrollbars,
     the docking preview and empty background, tab backgrounds, overlines, text selection, the nav cursor, the modal
     dim, the drag-and-drop target.
   - HIDDEN, always transparent: child backgrounds, resize grips, table row backgrounds, border shadow.
   - STOCK_WIDGET, read only by stock widgets: `FrameBg*`, `Button*`, `Header*`, `CheckMark`, `SliderGrab*`,
     `TitleBg*`, `MenuBarBg`, `Plot*`, `TableHeaderBg`, `TextLink`.
3. **Canary.** Every STOCK_WIDGET colour is magenta `{255, 0, 255, 254}` in every test and, by default, in Debug builds.
   `kit_context::end_frame` counts magenta vertices and warns once per window.
4. **Stock-item counter.** Through the `IMGUI_ENABLE_TEST_ENGINE` hooks (`ImGuiTestEngineHook_ItemAdd`), any labelled
   item submitted outside a kit widget counts as stock. It catches stock text widgets that the canary cannot see.
5. **Sweep tests.**
   - Every panel, menu, popup and dialog, in every built-in theme (six, and fifteen since 2026-12-09) at 100 % and
     150 %: zero canary vertices and zero stock items.
   - Reverse pass: each PRIMITIVE colour, set to magenta in turn, must show up somewhere, so the table cannot rot.
   - ProggyClean is absent from the atlas whenever the bundled fonts exist.
6. **Review checklist line:** "no ImGui widget outside the kit; tokens, not literal colours or pixels".


**As built (phase 1), with the phase 0 corrections.**

- **The stock table** (`stock_colours()`, `stock_style.cpp`) follows the memos where they differ from item 2:
  `TitleBg`, `TitleBgActive` and `TitleBgCollapsed` are PRIMITIVE (`tabbar`: dock tab bars are filled with them,
  floating ones during `NewFrame`); dock splitters read `Border` at rest (`line2`) and `ResizeGripHovered` /
  `ResizeGripActive` while hovered and held, which are PRIMITIVE `accent`, so only `ResizeGrip` is HIDDEN; the dock
  preview's drop-box outlines read `NavWindowingHighlight` (PRIMITIVE `accent`); `DockingPreview` is `accent` at
  0.625, because ImGui multiplies it by 0.4 for the target area (25 %), 0.7 for the drop boxes and 1 for the hovered
  one. Both table rows are checked by `static_assert`s against `ImGuiCol_COUNT`, and a test against ImGui's names.
- **The canary during the migration.** A magenta canary in every unmigrated panel would make the Debug editor
  unusable, so until phase 4 the global style is `stock_style::COMPAT` (the old applier's look for the stock-widget
  colours) and the canary is scoped: migrated surfaces draw inside `stock_canary_scope`, which pushes it on every
  STOCK_WIDGET colour when `kit_context::canary_enabled()` (default on in Debug; tests turn it on). `end_frame()`
  counts canary vertices (magenta with an alpha other than 0 and 255, so ImGui's fading still counts) in the draw
  lists the frame drew, every window begun in it and the foreground and background lists used in it, and warns once
  per window. (Review fix: a window drawn in an earlier frame and not begun since, or a list not used since, still
  holds its old vertices, and the first build counted them again.) Phase 4 makes the canary the global default in
  tests and Debug.
- **The stock widgets of the panels not yet migrated (3.16.12, 2026-11-18)** dim and step as the kit's do.
  `TextDisabled`, which ImGui draws every hint in whether the widget is enabled or not (each menu item's shortcut, a
  field's placeholder, the `TextDisabled` lines), stays `faint`, the kit's hint colour. A disabled menu item, in the
  main menus and the panels' popups, goes through `support::enabled_menu_item`, which draws its label and shortcut in
  the kit's `DISABLED_TEXT` at full opacity (`DisabledAlpha` 1 around it) where ImGui alone faded `Text` and `faint` by
  `DisabledAlpha` 0.6. A disabled submenu or menu-bar title (File > Recent Projects; the Assets, Entity and Window
  menus without a project or scene) goes through `support::enabled_menu`, which draws its label and a submenu's arrow
  the same way and ends at once the menu ImGui opens for a frame on an activation by id, before any item is drawn in
  it (review fix: they called `ImGui::BeginMenu(label, false)` and kept the fade, so one File menu showed two
  disabled greys). (Review fix: the first build made `TextDisabled` `DISABLED_TEXT`, which drew High contrast's
  enabled shortcuts in `#898989`, darker than a disabled label beside them, and faded a disabled shortcut to 2.7:1.)
  Every disabled stock control outside the menus keeps ImGui's `DisabledAlpha` fade until its surface migrates: the
  Open Scene dialog's Open, the Asset Browser's Close and Delete, the Export dialog's button and field, the History
  panel's Undo, Redo and Clear, the Viewport's Focus, the Persist panel's control, the Theme editor's (nine places),
  the start screen's (four) and the property drawers' read-only fields (review fix: the first list named only the
  first three surfaces). A stock row's look outside a `selection_scope` is `Header`, `head`
  up to 40 % towards `accentSoft` as before, and its hovered and held looks (`HeaderHovered`, `HeaderActive`, which
  also light a row, a tree node or a menu item under the pointer) step from it through `kit::derive_state_steps`
  (`stock_row_steps`) by the one state rule (3.16.12): hovered by the rest of the way to 60 % (was 55 %), towards the
  text's side, and held the selected family's held step, `SELECTED_HELD_MIX` towards the pole away from the text, so
  they lie `MIN_STATE_STEP` from it and from each other in every built-in theme and darken pressed as a kit control
  does; a `static_assert` (`stock_rows_step_from_rest`) keeps the three rows on one token, partner and readability,
  `HeaderHovered`'s mix past `Header`'s and `HeaderActive`'s row holding `Header`'s own.
- **The stock-item counter** (memo, section 3): `IMGUI_ENABLE_TEST_ENGINE` is `PUBLIC` on the ImGui target. Test-only
  is impossible, since ImGui is whole-archived into `conjure_shared`; the define changes no struct layout and costs
  nothing measurable. Every link that holds ImGui must define the four hooks, and the engine and renderer tests link
  ImGui without the editor, so the hooks are compiled into the small archive `conjure_editor_kit_hooks` (sources in
  `kit/`), which the ImGui target links as an interface dependency. They forward to a probe tests install
  (`kit_probe_scope`); `widget_scope` marks its registration as the kit's. The counter skips window registrations,
  which come through the same hooks, and cannot see `Text`, `TextUnformatted`, `LabelText` or `BulletText`, which
  have no id: only the include rule guards stock text. Dock tabs report their spacer label and are whitelisted with
  the dock chrome (phase 2).
- **Scoped chrome metrics:** the frame padding, inner spacing and border size the dock tab bars need are pushed by the
  dock chrome only, never set globally (tabs memo, correction 3); the global style keeps the density-scaled ImGui
  defaults for unmigrated panels at the theme's own scale (`fonts.size / 13`, never the UI scale: 3.16.2 as built),
  plus square tabs, the 6 px scrollbar and 1 px splitters.
- **The include rule (item 1), as built with the first migrated surfaces.** `tools/check_style.py` rule `kit-only`
  checks the files listed under `kit_only` in `tools/style_exceptions.json` (path and reason; during the migration the
  list is the coverage, after phase 4 the rule denies by default with listed exceptions). A listed file may not
  include an ImGui header (any `imgui*.h`, `imconfig.h`, `imstb_*.h`, `ImGuizmo.h`), may not include anything
  through a macro (`#include SOME_HEADER` cannot be followed, so it is reported), may not include a repository header
  that reaches one through its own includes, and may not name ImGui's API in its code (`ImGui::`, an `Im` type or
  function, an `IM_` macro, an `IMGUI_` macro; comments, string literals and the text of raw string literals
  excluded). The transitive check goes beyond the item's wording because the counter cannot see stock text (memo
  correction 4): the rule is the only guard against `ImGui::Text`, and `ui_support.h`, which every panel included,
  includes `<imgui.h>`. The panels' ImGui-free helpers therefore moved into `engine/src/editor/ui/ui_common.h`, which
  `ui_support.h` includes. Listed now: the toolbar and the status bar (with their public headers), the Widget gallery
  and `ui_common.h`. The self-test covers each case.
- **The include rule, reviewed.** Includes are looked up as the compiler does, quoted ones next to the including file
  first, then both kinds under `engine/include` and `engine/src`, so an angle-bracket include of a repository header
  (`<editor/ui/ui_support.h>`) is followed like a quoted one (the first build followed quoted includes only). The
  chain is a breadth-first search from each header, so the finding names the shortest chain and the answer does not
  depend on which file was checked first; only a search that finds nothing caches its headers as not reaching (the
  first build cached "does not reach" for a header met inside an include cycle that did reach ImGui, and passed a
  later file through it). In a followed header an include through a macro is skipped, since what it names is unknown
  there. A `kit_only` entry must be a normalised repository-relative path of a C++ source (`./`, a backslash, `..`, a
  leading or doubled `/` or another suffix is a usage error, exit 2), and a whole-repository run reports every entry
  that matches no checked file: one that is gone, differs in letter case, or lies in a folder the checker skips.
- **The other include rules (review round 2).** `include-order`, `third-party-include` and `doctest-include` read
  includes through `include_directives()` too, as the kit-only rule does, and `include-order` reads `#if` and `#endif`
  on the copy with literals blanked: the text of a raw string literal (a test's embedded source, say) is no directive
  for any of them. The checker's output over the whole repository did not change.
- **Sweep tests (item 5), first surfaces.** The toolbar and the status bar are drawn in every built-in theme (all
  fifteen since 2026-12-09) at 100 and 150 %, in every play state, Editing, Playing and Paused (the toolbar with and
  without the Scene panel's gizmo; the status bar's sweep stepped through Paused only after the review, and since
  2026-11-18 also covers the AI port off, with no AI segment, and an agent connected, with its dot): zero canary
  vertices, zero stock items, no canary warning. The reverse pass and the ProggyClean check come with the global canary
  (phase 4).

## 3.16.8 Docking and tabs

**Style, whichever path is chosen:**

- The tab bar is 28 px: the kit sets `FramePadding.y = (28 - chrome font size) / 2`. Kit widgets never read
  `FramePadding`.
- `ItemSpacing` 0, `TabRounding` 0, `TabBorderSize` 0, `TabBarOverlineSize` 2.
- `Tab` and `TabDimmed` = `tabbar`; `TabSelected` and `TabDimmedSelected` = `panel`; both overlines = `accent` (the
  mockup shows the overline on the selected tab of every node).
- `DockingSeparatorSize` 1: `line2` at rest, `accent` when hovered or held. `DockingEmptyBg` = `panel`;
  `DockingPreview` = `accent` at 25 %.

**Decorations:**

- Every panel window is `Begin(name, nullptr)`. A tab's close button comes from the `p_open` argument, not from a dock
  flag (`editor_panel.cpp` passes `&mOpen` today, which gives every tab a stock close button), so the kit passes
  `nullptr`. `NoWindowMenuButton | NoCloseButton` are set through `ImGuiWindowClass::DockNodeFlagsOverrideSet`.
- Closing goes through a kit tab context menu (Close, Close others, Undock, Reset layout) or the Window menu.
- Ctrl+Tab window switching is turned off (`ConfigNavWindowingKey*` = 0) on the no-patch path.

**Path 1, the default if the phase 0 spike passes.**

- Window names are spacer glyphs (advances 1 to 128 px) from a zero-ink "chrome label" font, then `###<registry>`, so
  D17's layout ids survive. That font's `EllipsisChar` is zero-ink too: dock tab bars shrink tabs (the ResizeDown
  fitting policy), and ImGui would otherwise draw the UI font's visible ellipsis over them.
- A decoration pass at the end of the workspace draw paints into each dock host's draw list, clipped to
  `DockTabItemRect`: the 12 px icon; the label in `BODY`, `muted` (`strong` when selected), ellipsised by the kit; the
  badge pill and the status dot; 1 px `line2` tab dividers and the strip's bottom line.
- Header actions are added through `DockNodeBeginAmendTabBar` plus `TabItemButton`.
- Decoration published by `panel_shell` shows one frame late, ImGui's usual docking lag.

**Single-panel nodes.** They keep their tab bar, painted `head`, with the title in `HEADING` `strong` and the
`header_action`s as trailing `TabItemButton`s painted by the kit: the mockup's Hierarchy header. Floating panels use
the `DockingAlwaysTabBar` window class for fixed-size panels only (ImGui marks the flag BETA, with an auto-sizing
regression); `NoTitleBar` plus a kit header remains the fallback.

**Spike pass criteria for path 1:**

- the tab bar is exactly 28 px in docked and floating nodes;
- no ImGui ink in tab bars in the sentinel sweep, including when a narrow column shrinks the tabs;
- saved layouts restore by `###` id, and window names do not churn `editor_layout.ini` on every badge change;
- reorder, drag-to-undock and the dock preview work (a blank preview tab label is acceptable);
- floating nodes, which ImGui updates at `NewFrame`, get the chrome font.

**Path 2, the fallback: a patch to ImGui.** Three hooks, about 60 lines (tab size, tab render, the unhide triangle),
applied idempotently through FetchContent's `PATCH_COMMAND`. It would be the repository's first patch to a third-party
library, so it needs the owner's approval.

**Path 3, the last resort:** tab strips drawn entirely by the kit over `NoTabBar` nodes, using ImGui's undock calls;
about 1.5k more lines.


**Phase 0 decision and corrections (tab spike).** Path 1 passed every criterion (14 headless tests, one windowed run),
so no ImGui patch is needed. Phase 2 carries these corrections to this section:

1. `TitleBg*` are the bar's colours (3.16.7 as built) and must be in the style before `NewFrame`.
2. The gap between tabs is `ItemInnerSpacing.x`, not `ItemSpacing`; the bar's left inset is `WindowBorderSize` plus
   `FramePadding.x`. The chrome sets `FramePadding = (0, (28 - chrome size) / 2)`, `ItemInnerSpacing.x = 0` and
   `WindowBorderSize = 0` in a scope and during `NewFrame` only.
3. **Header actions are not `TabItemButton`s:** a Trailing section follows the last tab and a lone tab is capped at 20
   times the font size. They are plain `ItemAdd` plus `ButtonBehavior` at the bar's trailing edge inside
   `DockNodeBeginAmendTabBar` / `EndAmendTabBar`, winning the hover by ImGui's overlap rule.
4. **Clipped tabs** show their (spacer) label as a tooltip: `TabItemFlagsOverrideSet = ImGuiTabItemFlags_NoTooltip`.
5. `GetCurrentWindow()` breaks the tab's hover test; use `GetCurrentWindowRead()`.
6. A panel being undocked is loose for one frame: panels take `ImGuiWindowFlags_NoCollapse` and the kit paints a
   header over `TitleBarRect()`.
7. ImGui's 2 px overline is anti-aliased at y + 0.5 and blurry: `TabBarOverlineSize` and `TabBarBorderSize` are 0 and
   the kit paints a crisp 2 px bar. `DockingAlwaysTabBar` is set on every panel (a lone floating panel would get a
   title bar otherwise). The chrome glyphs are re-added in the `NewFramePre` hook, because any atlas rebuild drops
   glyphs added by hand; the chrome font is built from the bundled Inter, not ProggyClean. The kit logs the real
   title, since ImGui logs the spacer bytes.
8. Known limits: a tab is at most 20 times the chrome font size wide (240 px at 100 %; longer titles are ellipsised);
   a width change shows one frame late.

## 3.16.9 Module access

- **One shared kit.** Modules include `conjure/editor/kit/kit.h` and link `conjure::shared`: one kit copy and one
  `kit_context`, under the ABI identity check of 07_modules.md D1 and D2.
- **Front-door records,** trivially copyable and checked with `static_assert`, in `kit_panel_desc.h`:
  - `kit_panel_desc {name, title, icon, draw(kit::panel_shell *, void *), userData, openByDefault}`;
  - `kit_icon_desc {name, svg}`;
  - `kit_drawer_desc {typeName, draw(kit::property_row *, json *, void *)}`.
- **Reload safety:** every record is copied at attach, removed on detach and made again on reload (the code sweep F116
  pattern). Callbacks run only during that module's draw.
- **Module widgets** use `widget_scope`, `painter` and tokens only. They never receive the raw ImGui context, which
  would let them bypass the kit. A module cannot restyle a kit widget (3.15's rule).
- **Legacy `panel_desc`** (the raw `imguiContext` callback):
  - drawn inside a kit `panel_shell` with the COMPAT stock style, where the stock colours take the nearest kit look and
    the fonts are the kit's;
  - one INFO per module, and the stock-item count shown in the Modules panel;
  - marked deprecated in the docs.
- **Authoring readiness (phase 5):** `catalogue.h` gives one description per widget (name, version, props with kind,
  default, enum values, bindable and two-way flags, events, children, summary, example), with a test that checks it
  against the widgets in both directions. The Widget gallery is drawn from it, and both authoring concepts of
  [`18_editor_ui_authoring.md`](18_editor_ui_authoring.md) need it.

## 3.16.10 Testing

Tests live in `tests/editor/kit/test_<header>.cpp`, one per public header, with support code in
`tests/editor/kit/support/` (`kit_test_frame`, `draw_probe`, `draw_data_rasteriser`).

1. **Pure, no ImGui:**
   - tokens for every theme at 100, 125, 150 and 200 %, including the five roles, their rules and their derivations;
   - layout fixtures from the mockup: the inspector row at 340 px gives 6 | 78 | 198 | 20 (11 | 78 | 211 since
     2026-12-26, 3.16.5); the Persist columns; joined vector fields; the toolbar's centred cluster;
   - the icon parser's problems; the catalogue's two-way check; a dump to `docs/generated/kit_tokens.json`;
   - the `GSUB` reader over hand-built tables (types 1, 6 and 7, a bad offset, an unsupported type that turns
     ligatures off).
2. **Headless, through `imgui_frame_scope`:**
   - widgets and containers through the frame record and a draw probe (colours and glyph widths in a rectangle);
   - behaviour through `ActivateItemByID` and `set_mouse`, including `edit_result` sequences, the disabled stack and
     tree clipping at 10k rows;
   - tab decoration and header actions;
   - ligatures with the bundled Fira Code: each of `==`, `===`, `!=`, `!==`, `->` and `<=>` changes glyphs, cell
     positions equal the plain run's, `measure_text` is equal with and without rules, an ellipsis never draws part of a
     ligature, the log receives the source text, and `codeLigatures` off draws the plain glyphs.
3. **Enforcement sweep** as in 3.16.7, plus a test that loads every bundled font file.
4. **Budgets:**
   - `CONJURE_CHECK_NO_ALLOCATIONS` on steady frames of the toolbar, status bar, hierarchy and console;
   - `bench_editor` with the default layout under 1 ms of CPU (kit plus ImGui, Development build) and no more than 1.3
     times today's vertices; the hierarchy under 0.15 ms at any entity count.
5. **Mockup comparison** (the approved editor's since 2026-12-09: the owner's ruling and the approval flow are in
   3.16.12, "The approved editor is the reference").
   - **Structural, every CI run.** References in `tests/editor/data/kit_layout/layout_<theme>.json` for the six
     original themes, version 2, captured from the editor's own frame record of the approved build: run with
     `--conjure-update-golden`, the structural case rewrites the rectangle and token keys each entry already gives, and
     adds none. The entries, their selectors and notes are written by people; an entry whose selector finds nothing
     fails in both modes. The test builds the Grid Sweeper fixture (Cell (19) selected, play paused, four pins, Info
     off) and compares frame-record rectangles within 1 px at 1600 x 867, so the tolerance now catches a regression
     against the approved editor. Fills and borders are compared as token names (which absorbs the adjusted palettes)
     and fonts as type roles; text is not compared. Version 1, in `tests/editor/data/kit_mockup/` until 2026-12-09, was
     written by hand from 3.16.3; the export from a headless render of the mockup that it left for later was never
     built, and is dropped.
   - **Visual, on every pull request and at each owner checkpoint.** A CPU rasteriser of `ImDrawData` writes
     deterministic images per theme at 100 % and 150 %, kept as lossless JPEG XL goldens in an ordinary folder outside
     LFS (`tests/editor/data/kit_golden/`) under the kit's own limits (3.16.12, "Phase 5 goldens and conformance";
     the plan named PNG in LFS under the tolerances of 08_testing.md). Every run leaves each default-layout render
     twice in the test output (`kit_golden/layout/<theme>_<percent>/`): `render.png`, masked as compared, and
     `review.png`, the same capture unmasked, which is what the owner approves. Until 2026-12-09 a review triptych per
     theme put the owner's mockup render ([`docs/assets/editor_mockup/`](../assets/editor_mockup/README.md),
     2000 x 1125, scaled to the artboard and cropped below the title row), the kit's render and a difference image
     with text regions masked side by side; it went to the owner at each checkpoint and was never a gate, and it is
     retired with its tool and its text mask. A real-backend screenshot through `screenshot_service` serves as a
     smoke check.
6. **The existing 334 UI tests** are ported with each panel's migration. `test_theme_applier.cpp` splits into
   `test_stock_style.cpp` and `test_tokens.cpp`.


**As built (phase 1, kit core).** `tests/editor/kit/test_<header>.cpp` for each public header of the kit, in
`conjure_editor_tests`; the kit's test support is `tests/editor/kit/support/kit_test_support.h` (`kit_test_frame`,
`kit_probe_scope`, draw probes). The CPU rasteriser is `conjure/testing/soft_raster.h` in the engine-level test
support (`tests/support/engine`), not `draw_data_rasteriser` in the kit's support, and it pairs with `golden_image`.
It has a core and an adapter. The core, `draw(const raster_draw_list &)`, draws a list of vertices, indices and
commands (`conjure/testing/raster_draw_list.h`) without ImGui, builds in every tree and also serves the game UI's CPU
goldens (`19_ui_system.md` 13.5). The ImGui entry, `draw(const ImDrawData &)` (`soft_raster_imgui.cpp`), flattens
any `ImDrawData` into one such list, mapping each vertex and clip rectangle through `DisplayPos` and
`FramebufferScale` in f32 as the rasteriser did before the split, so the kit's goldens kept their bytes; it is built
and declared only where ImGui exists (`CONJURE_TESTING_SOFT_RASTER_IMGUI`), so a tree without ImGui refuses a call
to it at compile time (amended 2026-12-11). It is the phase 0 prototype in the engine's types (integer pipeline, 8
sub-pixel bits, top-left rule, deterministic PNGs through `core::image`); no golden is committed yet.
`docs/generated/kit_tokens.json` is not written yet. The review made it exact where it could drift:

- **The scissor** is computed as the renderer's ImGui backend (`imgui_renderer.cpp`) computes it: the clip rectangle
  minus `DisplayPos`, times `FramebufferScale`, clamped to the target in floating point, then the minimum truncated
  and the maximum rounded up to whole pixels (the first build truncated both, losing the pixel a fractional edge
  keeps). It copies that arithmetic rather than sharing a helper with `engine/src/renderer`.
- **A bounded fixed-point range.** A triangle with a position 2^21 px or more from the origin, a texture coordinate
  of 2^21 texels or more, or a value that is not finite is not drawn and is counted
  (`raster_stats::outOfRangeTriangles`), so no edge function can overflow. Inside the range a giant triangle (an
  image zoomed to thousands of pixels) drops low bits of its weights until every product fits in 64 bits; its texture
  coordinate then stays within a thousandth of a texel of the exact one up to 2^16 texels, and every triangle of an
  ordinary frame interpolates exactly.
- **Pinned bytes.** A test draws hand-built draw data (fractional positions, coordinates and clip edges, a
  `DisplayPos` offset at scale 1.5, a gradient, translucency, a 4 x 4 texture) and pins its `pixel_hash()`, so a
  change on any compiler or platform shows; others check exact boundary pixels of the scissor and bilinear samples at
  texel centres, between them and past the edges.
- **A moved-from raster** is an empty 0 x 0 target without textures that draws nothing.
- **Materials and refusals of the core.** SOLID is the vertex colour, TEXTURE multiplies it by an RGBA8 texel,
  COVERAGE multiplies its alpha by an R8 texel, and SDF multiplies its alpha by the coverage of `19_ui_system.md` 13.3
  (the fill only). A command whose indices leave the list or name a vertex it does not hold, or an SDF command whose
  edge gain is not finite, is negative or is 2^20 or more, is not drawn and is counted
  (`raster_stats::rejectedCommands`). The pinned hash holds through both entries, and a test requires the ImGui entry
  to give the core's bytes for the same triangles of a real ImGui frame (amended 2026-12-11).

**As built (phase 1, the migrated bars).** The UI tests that draw kit surfaces without an `editor_layer` use
`editor_test::ui_kit` (`tests/editor/ui/draw_test_support.h`: a current kit context, Midnight, the canary on,
`fixed_text_metrics` until `load_fonts()` bakes the test fonts) and `editor_test::kit_frame` (one kit frame, the shown
theme applied when it changed), so the workspace tests draw as the layer does. Controls are found and activated
through the frame record's ids. The owner checkpoint's pictures were made with `soft_raster` from a throwaway probe
(not committed): the Widget gallery in six themes at 100 %, and the toolbar and status bar at 125 % under the matching
crops of the owner's renders (decoded with Windows' imaging codecs), plus one capture of the windowed editor.

**As built (phase 1, review round 2).** Every behavioural fix of the second review round has a test that fails
without it, shown by reverting the fix where the fix lies in the fixing lane's own files (the one exception, F5 while
playing, is reasoned: its fix is in `editor_workspace_menus.cpp`). Checks that could not fail on their own were made
able to: F5 while playing and a click on the disabled Undo and Redo now also require zero WARNs (a command the UI
client sends and the editor refuses logs one; since the toolbar lost Undo and Redo on 2026-11-18, the check covers
Edit > Undo and Edit > Redo activated by id, Ctrl+Z and Ctrl+Y while play freezes the stack). An activation by id
presses a disabled `MenuItem`, so every menu item gated on a state, in the main menus and in the panels' popups (the
Inspector's entity pin and component menus, the Asset Browser's Instantiate), now acts only while enabled
(`support::enabled_menu_item`; the first build re-checked Play alone, and Edit > Undo by id during play sent a refused
`history.undo`, review fix; the next covered the main menus only, and the transform's disabled Remove by id sent a
refused `component.remove`), and tests activate the disabled Play, Entity, Edit and File items, the transform's Remove
and a scene-less Instantiate by id with zero WARNs. An activation by id also opens a disabled `BeginMenu` for a
frame, so a gated submenu or menu-bar title goes through `support::enabled_menu`, which ends that menu before any
item is drawn in it (a test activates the Assets title without a project and finds the menu empty). The
controls-fields-12 tests assert
the exact rounding at the edge of the single's range, which the first round's helper fails (no test can tell the
guard against undefined behaviour from a plain cast, which MSVC rounds the same way). Each round runs the whole
editor suite, one case per CTest entry and all cases in one process (`bin/conjure_editor_tests -ts="editor/*"`),
never only the changed files' cases: in the first round a fix in one file broke a case in another.

## 3.16.11 Migration order and phases

Each surface migrates whole, in its own commit with its tests updated, and then joins the include rule.

| Phase | Content | Size (code + tests) |
|---|---|---|
| 0. Spike (half a round) | Tab paths 1 and 2 against the pass criteria. Verify `TempInputText` inside a kit frame, `StartMouseMovingWindowOrNode` from a header, the test-engine hook signatures and which colours the docking preview reads. Fonts: download the three pinned archives (fonts lane), load every weight through `font_loader`, list the `calt` lookup types of Fira Code 6.2 (and JetBrains Mono 2.304), and prove the private-glyph atlas path with a negative bearing. Prototype the CPU rasteriser. Time a 10k-row hierarchy. Output: a one-page decision memo | throwaway, about 600 kept |
| 1. Foundation | Kit module, tokens and the five roles, the bundled fonts with their notices (F200) and ten roles, read-only code ligatures, icons, painter, `widget_scope` with the measure and draw split, pure layout, base controls and fields, frame record, canary and stock table, test support, Widget gallery. **Migrate:** status bar, toolbar. **Owner checkpoint:** the gallery shows every widget with its derived hover, focus and disabled states in six themes (the mockup draws none) | 4.5k + 3k, plus about 1k + 0.7k for fonts and ligatures |
| 2. Shell | Dock chrome (the path phase 0 chose), `panel_shell` and the `editor_panel` signature, menus, popups, modals, tooltips, the sweep test turned on. **Migrate:** workspace menus and dialogs, start screen. **Deliver:** the Persist pill's pinned list, a row selecting its entity and showing the Inspector (below; the Persist panel's rows since 2026-12-09) | 2.5k kit + 1.5k migrated + 2k |
| 3. Default layout | Tree, property containers, all fields, table, list, overlay card, banner, picture. **Migrate:** hierarchy; inspector with property drawers (`row_marks` replace the hooks); Scene view (32 px options strip, stats and cursor chips, view-axes widget, play banner (gone since 2026-12-09), selection outline, gizmo axis colours); Persist; console. **Deliver:** a pinned list row scrolling the inspector to its field and highlighting it (below; a Persist panel row since 2026-12-09). **Owner checkpoint:** triptychs of the default layout in six themes (since 2026-12-09 the review render of the default layout in Midnight, 3.16.10 item 5) | 3k kit + 3k migrated + 2.5k |
| 4. Remaining | Grid view, sparkline, progress, colour picker, gradient stops, ligatures in the active edit field. **Migrate:** Game, Project settings, assets (a table at first; tiles beside it since 2026-12-23, with the textures' own pictures since 2026-12-24, #183), History, Profiler, AI Session, Export, Theme editor (last). Module records and COMPAT; the include rule denies by default; the `support::` look helpers are deleted | 2k kit + 2k migrated + 2k |
| 5. Proof and docs | Goldens, conformance in CI, budgets, catalogue descriptions, `docs/handbook/editor/editor/guides/widget-kit.md`, the handbook page "Writing a kit widget", `docs/handbook/editor/editor/guides/themes.md` and `docs/handbook/editor/editor/guides/fonts.md` | 1k + data, 1k |
| Post-MVP platform track | The integrated 32 px caption bar: borderless window, native hit-testing, caption buttons; Windows first. Until then the breadcrumb and the unsaved dot go into the OS window title (since 2026-12-09 into the menu bar's title area instead, 3.16.3) | platform-sized |

- **Totals:** about 14k lines of kit code, about 6.5k lines of panels rewritten (expected to end about 25 % shorter),
  about 11k lines of tests. Six agent rounds plus reviews.
- **As built (phase 1): the Widget gallery.** `widget_gallery_panel` (`conjure/editor/ui/panels/widget_gallery_panel.h`,
  registry name `widget_gallery`): Window > Widget gallery, closed by default, floating when opened, drawn with the kit
  alone inside a `stock_canary_scope`. A theme row switches between the built-ins (`editor.theme.set`; since 2026-12-09
  a dropdown of all fifteen, 3.16.12); each section is a table of state columns (rest, hovered, held, focused, disabled)
  for the buttons in their looks and tones, the icon buttons, toggles (play tone), pins, checkboxes, segmented controls,
  dropdowns and fields; a marks table (persisted, invalid, read only, all three); the passive widgets and the twelve
  type roles; every built-in icon; and a toolbar strip of each size with the status strip. The Rest column is live, the
  hovered, held and focused columns are previews (`state_preview_scope`). Tests hold it to zero canary vertices and zero
  stock items in every built-in theme at 100 and 150 %. Each section is an id scope of its own for its whole body
  (review fix: the first build's scope ended with the section's header, so two sections' widgets shared ImGui ids and
  hovering one cell drew ImGui's id-conflict tooltip); a test requires every id of the window to be unique.
- **As built (phase 1): the status bar and the toolbar** are drawn with the kit alone and joined the include rule
  (3.16.7). The toolbar is a `viewport_bar` with a MAIN strip: a SEGMENTED group of toggles for the gizmo's tools, the
  Pivot button, Snap joined to its step field, a spacer, a SEGMENTED group for Play, Pause (a play-toned toggle), Step
  and Stop, the Persist pill, a spacer and the Layout dropdown; every control has a key, an accessible name and a
  tooltip. The lit controls show the play state: while editing a scene Play is live in the play colour and the others
  are disabled (without a scene all four are); while playing Pause and Stop are live; while paused Pause is on
  (`playSoft`) and Play (resume), Step and Stop are live. Step sends `play.step {}`, one fixed update, as Play > Step
  does. The status bar is a `viewport_bar` with a `status_strip`: the AI state (`status_segment::AI_STATE`: "Connected"
  while an agent is connected, "Ready" while the AI port listens without one, no segment otherwise), scene and its
  unsaved changes in `statusDim`, the pin segment while playing or paused; the AI port with the online dot and the
  agents ("AI port 47820, 1 client"; like the AI state, no segment while the port is off and no agent is connected,
  3.16.12), build with backend and GPU, fps and ms in `MONO_SMALL`. The agents are
  `protocol_server::agent_count()`: TCP and stdio clients from the poll that accepted them to the poll that reports them
  closed, less those being disconnected, and with `--ai-token` only from their valid `session.hello` (review fix: a
  connection that never says hello, such as a port scanner, turned the bar to "Connected"), never an in-process loopback
  client (the AI Session panel, tests); `client_count()` still counts every connection. `editor.state` reports both
  (`clients`, `agents`), and the AI Session panel names them apart ("1 agent(s), 2 connection(s)": before, it counted
  itself among "2 client(s)" while the bar said "1 client"). Heights come from the tokens (41 and 24 at 100 %). The snap
  step field is as wide as "00.00" or as its step's text when that is longer, so a longer step widens it. Phase 1 first
  built a step count field (as wide as "100000"), the state text in a fixed slot, Undo, Redo and a separator before
  Layout, and led the status bar with the play state; the owner's rulings of 2026-11-18 removed them (3.16.12), and the
  Widget gallery's toolbar and status previews follow. Editor UX round 2 (2026-12-09, #249) rebuilt both bars: Select
  joined the tools, Pivot became the space toggle, Play and Pause became one toggle, and the Persist pill, the AI state,
  the scene, the unsaved changes and the pin segment left them (3.16.12, "Toolbar" and "Status bar"; the unsaved
  changes moved to the menu bar's title area, 3.16.3).
- **Data gaps:** console timestamps, before values, "changed by" attribution, the prefab override count, GPU
  milliseconds and draw calls are small backend tasks, scheduled with the panel that shows each one. Until then the
  slot is left out, never faked. (The AI client count was one until 2026-11-18, and the layer until 2026-12-09, when
  the Entity section's Layer row came, 3.16.12.)

### The Persist pill's pinned list (phases 2 and 3)

The owner's request of 2026-11-18: a click on the pill lists the pinned references, and a click on one goes straight to
it ("That way you can quickly change the values or unpin them if need be"). It is a deliverable of phases 2 and 3, and
this section records it as built. Since editor UX round 2 (2026-12-09, #249) the pill and its list are gone: the Persist
panel's rows do the list's job. A row is selectable; its click or activation (a double click, or Enter) selects the
pin's entity, brings the Inspector forward and reveals the pin there (`inspector_panel::reveal_pin`, as below), a row of
a destroyed entity sends nothing, the rows of the primary selection's pins draw selected, and a row's unpin button keeps
its own click. The panel's tab counts the pins, and each pin added in play brings the panel forward
(`play_controller::pins_added`). Reveal targets gained the Entity section: a pin of the entity's layer goes to its Layer
row, a pin of its parent, prefab instance or prefab link to that group in Advanced (the Entity section's header while
Advanced is off), and a pin of the entity whole or of its name, enabled flag or guid to the entity block.

- **Phase 2, with the kit's popups.** Pressing the pill opens a popup under it listing every pin of the play session
  (`play_controller::persisted()`), one row per pin in pin order, so there are as many rows as the pill counts.
  - A row reads the reference as "Entity > Component > Field" (`BODY`): a component pin ends at the component, an
    entity pin at the entity (noting a pin that keeps its children), and its value as it is now in short, as the
    Persist panel shows it (`value_summary`, `MONO`; none for an entity pin). A row too long for the popup ends in an
    ellipsis.
  - The popup is keyboard navigable: it takes the focus when it opens, Up and Down move between rows, Enter goes to the
    focused row, and Escape closes it and gives the focus back to the pill.
  - Empty state: without pins the popup says so in one line and how to make one (the pin toggles of the Inspector).
    The pill is enabled while playing or paused, whatever the selection, since pins exist only then (3.13).
  - A row's click (or Enter) closes the popup, selects the pin's entity (`selection.set` from the UI client) and brings
    the Inspector forward: its tab is shown in its dock node, and the panel is opened when it was closed.
  - A pin whose entity was destroyed in play stays in `persisted()` until Stop, which skips it (the Persist panel's
    "destroyed in play: skipped at Stop"). Its row reads the entity as its guid, as the Persist panel's label does,
    then the component and field, with that note in `FAINT` instead of a value. Its click (or Enter) only closes the
    popup: it sends nothing (a `selection.set` of the guid would be refused with `ENTITY_NOT_FOUND`, a WARN under
    3.16.10's rule), the selection stays as it was and the Inspector is not brought forward.
  - A row has no control of its own (no Unpin, no value field): the value is changed and the pin removed in the
    Inspector, where the pin lives. A per-row control is added only with a named use case (3.16.12).
- **Phase 3, with the migrated inspector.** A row's click also scrolls the inspector to the pinned field (a component
  pin to its section, an entity pin to the entity block), expands a collapsed section on the way, and briefly
  highlights the row in the persist tone, so its value can be changed or its pin taken off there. A gone entity's row
  has nothing to scroll to.
- **What the pill's press did.** Until phase 2 the pill pins every selected entity whole (`persist_selection`,
  `play.persist` with ENTITY scope, which a client still sends). The list replaces that action; the Inspector's entity
  pin pins one entity whole. Pinning a multiple selection at once gets no place of its own until someone names a use
  case for it (decided 2026-11-18, 3.16.12); an agent or a test pins several entities with one `play.persist` request
  each.
- **Tests,** with each phase: the rows follow `persisted()` in order and number (the pill's count) for each scope, the
  empty state, keyboard navigation and Escape, a row selecting its entity and showing the Inspector (also when it was
  closed), a pin on an entity destroyed in play listed with its note and its click logging no WARN and leaving the
  selection as it was, then the scroll and the highlight; and the sweep (no canary vertex or stock item in six themes
  at 100 and 150 %).

## 3.16.12 Mockup rulings (the owner may overrule)

Each ruling below departs from the mockup on purpose and stands until the owner overrules it. "Owner" marks the owner's
own rulings; the others were made in the build under the owner's standing guidance (the two principles below, and to ask
the owner only when truly necessary). "Decided" marks the integrator's decisions of 2026-11-18 under that guidance:
nine, which settled every ruling the build had left to confirm but the two of the font atlas, still marked "to confirm"
for the owner's word, then, after the phase 1 checkpoint's images, a revision of the accent fill and the content
guarantee, and, after the fifth set of them, one state rule for every family and an open dropdown's own look (S1 and S2,
below). The owner's rulings of 2026-11-18 replaced four of phase 1's: the play state as the first status segment, the
Step count field, Undo and Redo buttons disabled during play, and the AI client count left out as a data gap. Editor UX
round 2 (2026-12-09, #249), the owner's review of the Midnight build, changed the toolbar, the status bar, the Scene
view's strip and overlays, the hierarchy's rows, the inspector and the Persist panel; the rulings it changed carry its
date below, and since then the approved editor, not the mockup, is the reference (the next ruling).

- **Two principles (owner, 2026-11-18):**
  - every control earns its space: a control, a field or a text is added only for a named use case, and no text
    repeats what a lit control already shows;
  - the mockup's colours are a target, not a contract: a colour that does not work in practice is changed as a code
    issue would be ("You don't need to stick to the exact colours of the mock-up"), and the change is recorded here.
- **The approved editor is the reference (owner, 2026-12-09):** "I don't want a strict 1:1 pixel and colour match with
  the design, the 'golden' images should be based on the final, approved design from the actual editor." The mockup
  and the owner's renders of it ([`docs/assets/editor_mockup/`](../assets/editor_mockup/README.md)) stay as the
  starting design and are no test input: the structural references are captured from the editor's frame record, the
  pixel goldens are the editor's renders, and the triptych is retired (3.16.10 item 5). The approval flow:
  - each round's build renders the default layout, and every run of the layout golden leaves its review render,
    `review.png`, unmasked, beside the masked `render.png` it compares;
  - the owner approves the Midnight render at 100 % alone; the other themes are approved automatically from the same
    build (owner: "the theme colours can just be automatically approved as they are");
  - the goldens and the structural references are regenerated (`--conjure-update-golden`) only from a build the owner
    approved, never to make a failing check pass. The first capture is of build 196cc68c, approved on 2026-12-10: the
    goldens in the six original themes at 100 and 150 %, the structural references in the same six at 100 %.
- **Resizable columns (in practice; the Inspector's built in U1-H, 2026-12-17; every panel's rebuilt 2026-12-22,
  #327).** A resizable property grid (the Inspector, Project settings, the Theme editor and the Profiler) gives each
  open section of rows or groups its own label width and its own divider: one 1 px `line2` line down the gap between
  labels and values, from just below the section's header to the section's bottom (its last line and the body's 10 px
  bottom padding, where it meets the next section's `line2` rule in a T). The line is `line2` at rest, under the
  pointer and while dragged; the horizontal resize pointer alone shows that it moves. It never enters a header, and a
  collapsed section, a section with no row or group (a note alone) and the Inspector's entity block draw none. A
  full-width note or widget across the gap (`property_section::note`, `property_section::place()`, the Profiler's
  Frame sparkline) covers it: the line stops at the note's top and goes on below it, so no text is crossed, and a
  section whose first line is such a note starts its line under it. Past `MAX_DIVIDER_PIECES` (16) covers, the rest of
  the section draws no line. The drag strip is the gap alone, so labels, values and row buttons keep their clicks and
  an Alt+press in the gap still pins the row. **The room beside the line (amended 2026-12-26, #419).** The gap is
  3 px, the line, then `PAD_CONTROL`, 10 px at 100 %, which is also what the values have at the panel's edge; it was
  6 px with the line in its middle, which left 2 px before the values. All 14 px of it are the drag strip, so a press
  there on a group's row resizes and does not open the group. A grid without a line has the same slots.
  A drag from any part of the line resizes that section's rows alone, a
  double click puts the section back on the grid's width, and a press on a header at the gap's x opens or closes the
  section like any press on it and drags nothing. `property_section_props::widthKey` names what keeps the width (the
  section's key when empty): the Inspector keys a component by its type and a script by its class (`script:<class>`),
  so a type or class keeps its width whichever entity or slot shows it, and sections of one width key drag together.
  Undragged sections share the grid's default (the Inspector's 78 px; the other three the panel's widest label,
  capped by `property_label_room`), so at rest every line and value sits at one x, as in the mock-up. The width lives
  in the panel window's state storage: it survives other selections, closing and reopening the panel, Play and Stop
  and scene changes. A grid given `property_grid_props::persistScope` also keeps each dragged width beyond the
  session, as `<scope>:<width key>` in the kit's width store (below); the four grids have one (`inspector`,
  `project_settings`, `themes`, `profiler`) (amended 2026-12-23, #352).
  At 100 % the label can shrink to 48 px and the values keep 165 px, for three 15 px axis tags and three 40 px
  fields, giving labels a range of 48 to 124 px in a 340 px panel (132 before #419). Below 294 px (286) the widest
  label is the default 78 px, and there the values give up the 8 px: 157 px of them in a 286 px panel, where they had
  165. A stored width over the panel's most is shown narrower and kept. A panel narrowed after a drag squeezes the
  dragged width and gives it back when it grows.
  Tables and logs resize the same way, with one unbroken 1 px `line2` line per resizable column in every state: the
  Assets table's Type and Status, the Persist pins table's Entity, Value and Changed by and its skipped table's Entity
  and Value, from the header's top through every row, selected rows included; and the Console and AI Session logs'
  time, level and category (the AI Session's level and kind: it has no time column), down every line shown. A
  resizable column after the `FILL` column is dragged by its leading edge (Assets Type and Status, Pins Changed by).
  No column goes under `TABLE_MIN_COLUMN`, and a drag never widens one past what leaves the `FILL` column its least;
  there the line stops and the pointer runs on. A narrowed panel squeezes the dragged columns and gives the widths
  back when it grows. The build-errors dialog's log list stays fixed: the dialog sizes itself from its lines' natural
  widths, which dragged widths would fight.
  A table given `table_view_props::persistScope` keeps a column's dragged width as `<scope>/<header>`, so a renamed
  header loses its width, and a column whose header is blank or repeated, or that is not resizable, is not kept. A log
  list given `list_view_props::persistScope` keeps `<scope>/time`, `<scope>/level` and `<scope>/category`, one key per
  resizable column. The Assets table (`table:assets`), the two Persist tables (`table:persist`,
  `table:persist_skipped`) and the Console and AI Session logs (`log:console`, `log:ai_session`) have one (amended
  2026-12-23, #352).
  **The width store (amended 2026-12-23, #352).** `kit::width_store` is two hooks that the owner of the kit sets with
  `kit_context::set_widths`. `find(key)` is asked once per key and window, the first frame the width is needed, and
  its answer seeds the window's state; `remember(key, width)` hears once when a drag that moved a width is released,
  and `remember(key, nullopt)` when a double click resets the column, never during a drag. The kit knows no file: the
  editor's store keeps the widths in the user settings' `columnWidths`, in pixels at 100 % ([04_editor.md
  3.15](04_editor.md#315-themes)). An editor run without a person (headless, `--exec`, `--export`) sets no store, so
  there, as for an empty scope and in every kit test that sets none, widths last the session.
  Everywhere, a click stores nothing: nothing is stored until the pointer moves 3 px sideways (half ImGui's drag
  threshold, shared with a number field's scrub), so a press that slips up or down stays a click; a drag in a narrowed
  panel starts from the widths shown, and a press whose pointer position is unknown writes nothing. Differences from the
  mock-up: the line shows at rest; it meets the next section's rule in a T; a section whose first line is a note starts
  its line under the note (Project settings' Project, the Theme editor's sections, the Profiler's Frame); and collapsed
  or row-less sections and the entity block have none.
  **The rulings.** Built first (U1-H, 2026-12-17) for the Inspector alone: one width for the whole grid, its divider
  shown only under the pointer and while dragged, the gap clear at rest. **Overruled by the owner (2026-12-17,
  check-in 17c; recorded 2026-12-21, #327).** His check of the columns failed on that ruling, though the Inspector's
  drag passed: "Works in inspector according to test, but does not appear to be adjustable on Project Settings,
  Console, or any other panel with columns. These should also have a vertical dividing line that shows where the user
  can click and drag to resize." So a quiet rule marks every adjustable boundary at rest, in every panel with columns.
  The next build drew one line through every row and header of a grid, lit under the pointer and while dragged. The
  owner's answer to that look (2026-12-22, #327): "Keep the line using the dark accent colour, I don't like the
  changing hovered or clicked. I think width should be per component, a single line running from the header bar to
  the bottom of it's panel, so you can then resize individual components rather than the whole inspector. It must
  not cross headings like the mock-up shows." "The dark accent colour" is read as the dark resting line, `line2`, so
  no boundary is highlighted when hovered or dragged; the paragraphs above describe the result.
- **Fields and controls:**
  - axis tags join their fields, so vector fields are 48 px wide (the mockup's 6 px gap left 42 px, too narrow for
    "-1.25"). Since 2026-12-09 (owner) the components abut as well (`GAP_VECTOR` 0, was 5), so a 340 px inspector's
    vector fields are 55 px wide in the row's 211 px of values (58 in 219 before #419), and a colour picker is 252 px
    wide (was 267). Since 2026-12-27 (owner, #481) they lie 4 px apart, because neighbours ran together: about 52 px
    in those 211, and a picker 264 px wide;
  - the checkbox shows a tick, which High contrast needs (meaning must not rest on fill colour alone);
  - the enum field and the "All levels" dropdown get chevrons, as Layout and Shaded have;
  - field heights are 26 and 22 outer, dropping the mockup's extra pixels from its unset box sizing;
  - the name field's row is 26 tall.
- **Layout:**
  - the inspector scrolls, with a 6 px token-coloured scrollbar (the mockup clips its last rows and draws none);
  - change-dot insets are unified at 8 px.
- **Toolbar:**
  - the tools group held the editor's tools, Move, Rotate, Scale and All (the universal gizmo, shown as its label: the
    mockup has no glyph for it); the mockup's Select and Rect tools did not exist in the editor, so their slots were
    left out, never faked. Since 2026-12-09 (owner) the group is Select, Move, Rotate and Scale: Select is a real tool
    (`gizmo_operation::SELECT`, Q in the Scene panel), under which the Scene view picks entities by click and draws no
    handles; All left the toolbar (the universal gizmo stays reachable from code) and Rect stays out;
  - the space toggle (owner, 2026-12-09) replaces the Pivot button's text: one 28 x 26 icon button alone in its
    group, the owner's globe (`space.global`) in global space and cube (`space.local`) in local space at 18 px, its
    tooltip naming the mode. It is never lit, since neither space is an "on" state; a click switches to the other;
  - Snap is a toggle (accent look while on) joined to a field that edits the current tool's step (the mockup draws
    the step as muted text inside the button); the field is disabled while snapping is off. Since 2026-12-09 (owner)
    its face is the owner's magnet icon (`snap.magnet`, 16 px) without the word. Ctrl held during a
    drag turns snapping round for that long (#547), and the tooltip says so beside the state: "Snap is on (hold Ctrl
    during a drag to switch it off)";
  - Snap draws the edge it shares with its step, in the colour of the enabled half, never a disabled overdraw
    (decided): `controlLine` while snapping is off, its accent while on, and `DISABLED_LINE` only when both halves are
    disabled (no Scene panel); the step's own three other sides dim while it is disabled (`joinedLeft`, 3.16.4 as
    built). The first build drew the disabled step's dimmed edge over the live Snap's;
  - Step advances one fixed update and has no count field (owner: "Provide a use case where that would be required
    otherwise do not include it"; none was named). The toolbar's Step and Play > Step send `play.step {}`; the command
    keeps its `fixedSteps` argument for agents and tests. Since 2026-12-09 Step is also live while the game runs: it
    pauses the game first, then steps;
  - no Undo and Redo buttons (owner: the keyboard shortcuts are universally understood and need not take the space).
    Edit > Undo and Redo and Ctrl+Z / Ctrl+Y stay, and do nothing while play freezes the undo stack; the separator the
    mockup draws before Layout goes with the buttons;
  - no play-state text beside the play group (owner: it repeats the lit buttons and adds visual clutter). The controls
    show the state. Since 2026-12-09 (owner) the group is Play/Pause, Stop and Step, Play and Pause one toggle that
    shows Play while editing and Pause in play: while editing a scene it is Play, live in the play colour, and Stop and
    Step are disabled (without a scene all three are); while playing it is Pause, and all three are live; while paused
    Pause is on (`playSoft`) and a press resumes. Until then the group was four buttons, Play, Pause, Step and Stop:
    Play live while editing, Pause and Stop while playing, and while paused Pause on with Play, Step and Stop live;
  - the play group centres between Snap's step and Layout, as the two equal spacers give (the mockup's own flex
    construction), not on the window's centre (decided; with the Persist pill beside it until 2026-12-09);
  - Play also resumes a paused game (the mockup draws Play live while paused), and so do F5 and Play > Play: one rule
    (`play_action` in `editor_workspace_menus.cpp`) gives `play.start` while editing with a scene, `play.resume`
    while paused and nothing while playing, for the shortcut, the menu item and the toolbar's tooltip ("Resume the
    game (F5)"; the first build's F5 did nothing while paused);
  - Layout opens a kit popup menu with Reset layout (`editor.layout.reset`) alone, the dropdown naming the current
    layout: a reset takes two deliberate clicks (the v12 images: one click reset, with no undo; a Default row did
    nothing);
  - pressing the Persist pill lists the pins, and a row goes to its pin (owner; phases 2 and 3, 3.16.11). The press
    then no longer pins the selection (`persist_selection`, `play.persist` with ENTITY scope for every selected
    entity, the only way to pin several at once): the Inspector's entity pin pins one entity whole, and pinning a
    multiple selection at once gets no place of its own until someone names a use case for it (decided, 3.16.11).
    Since 2026-12-09 (owner) the pill is gone: the Persist panel lists the pins, its rows go to them, and its tab
    counts them (3.16.11).
- **Status bar:**
  - the first segment was the AI state, which is what the mockup's "Ready" means (owner): "Ready" while the AI port
    listened and no agent was connected, "Connected" while at least one was, and no segment while neither. The play
    state is not repeated there: the toolbar's lit controls show it. Since 2026-12-09 (owner) the bar shows no state
    text: no AI state, scene, unsaved changes or pins. The AI port segment, with its online dot, leads; build and GPU,
    then the frame rate, trail. The unsaved changes are the title area's dot (3.16.3), the pins the Persist panel's;
  - the AI port segment counts the agents, as the mockup's client count does ("AI port 47820, 1 client", then
    "3 clients"). Agents are TCP and stdio clients, with `--ai-token` only once their `session.hello` carried the
    token; in-process loopback clients (the AI Session panel, tests) are not (decided);
  - the AI segments exist only while an agent can reach the editor (decided; the owner: "If that was not active, it
    would not appear, and when an agent is connected, it changes to 'Connected'"): with the TCP port off and no agent
    connected the status bar shows no AI segment at all, where the first build said "AI off"; a stdio agent with the TCP
    port off (`--ai-stdio --ai-port 0`) shows "AI stdio, 1 client" with the online dot (until 2026-12-09 with
    "Connected" before it);
  - the scene showed as its path under `assets://` rather than its file name, and the pin segment only while playing
    or paused, until 2026-12-09 removed both; the backend's name shows only with a renderer.
- **Inspector (owner, 2026-12-09):**
  - the entity block's first row ends in the entity pin, an icon alone shown in play, and the settings button
    (`action.more`, "Inspector settings"), whose menu holds Advanced: a check item, off at every launch, never saved
    and not on the protocol. Advanced shows what a user seldom needs: the Guid row, the entity's parent link, prefab
    instance and prefab link, and an asset reference's guid where its name shows otherwise;
  - the Entity section, a component section open by default, holds the Layer row (an enum field of the project's
    layer names) and, in Advanced, the rows above; its header pin persists the entity's own settings, a component pin
    each for its name, layer, prefab instance and prefab link (its name and tooltip "Persist the entity's settings
    (name, layer)" list what it covers); the guid, the parent link and the disabled tag are the entity's, which the
    entity pin keeps;
  - a property row leads with its status column (3.16.5), the label taking `persist` while the column shows the
    row's pin; the trailing pin slot is gone, and an Alt + left click pins the whole value, or one component of a
    plain vector ("transform.position.y"), or unpins it. Since 2026-12-26 (#420) the row under the pointer offers its
    pin in that column too, as a component's header does: the outline in `faint`, `muted` under the pointer or on a
    reveal's band, in the change dot's place (its tooltip says what the dot's does, and the header does not take the
    dot over meanwhile). A click on it pins the whole value. It shows for the pointer alone, never as a stop of the
    keyboard's, and not while something else is held or dragged, under a popup or on a disabled row.
- **Built-in themes (owner, 2026-12-09):** nine colour themes join the six, fifteen in all, which the owner does not
  review: Emerald, Citrine, Amethyst, Ruby, Tangerine, Teal, Rose, Sky and Graphite, after High contrast, so the six
  keep their places. Each is a simple dark variation of Midnight (base dark, Midnight's fonts and metrics, the panel
  family tinted towards its hue, the accent family in it, flat chrome), passes `validate_theme`, and meets every rule
  the per-theme checks hold, which run on all fifteen. A failure only in a new theme is fixed in that theme's file,
  never by narrowing a check: Emerald, Teal, Rose and Graphite raised `controlLine` 3 in each channel so the derived
  disabled edge keeps `MIN_STATE_STEP` (2.0) from it and from `control` (Emerald's `#343e37` became `#37413a`). The
  goldens, the structural references and the per-theme figures of this section stay the six original themes'.
- **High contrast's state looks (owner: disabled controls looked almost like enabled ones; the colour principle
  above).** Made general token rules, so every theme gets them and no rest look or theme file changes (3.16.2 and
  3.16.4 as built):
  - a disabled widget dims its content (`DISABLED_TEXT`) as far as it keeps the contrast class `faint` has on each
    surface, and its edge (`DISABLED_LINE`) as far as it still shows on the control fill and around it, in every
    theme. High contrast's disabled content is `#898989` (it was `faint`, `#c4c4c4`, nearly the white text) and its
    disabled edge `#6d6d6d` (was `#d9d9d9`); a disabled toggle or pin that is on keeps an edge, since its fill is the
    panel's black there. Midnight's disabled content stays `faint` (its `faint` is 2.98:1 on `control`, under the hint
    class already, so it cannot dim further and stay legible), so there a disabled widget whose content is `faint` at
    rest (a hint, a pin that is off) looks as it does at rest; its labels and edges still dim (decided: accepted);
  - a disabled colour swatch, and a disabled asset slot's thumbnail, dims like the rest of the disabled column, its
    value still recognisable, inside the disabled edge (decided): the value's colour moved half way towards `panel`
    (`DISABLED_SWATCH_MIX` 0.5) with its alpha kept, which the tests hold at least `MIN_STATE_STEP` from both the value
    and `panel` for three sample values in every built-in theme (3.16.4 as built);
  - hovered and held differ visibly from rest and from each other (`MIN_STATE_STEP`, 2 in CIEDE2000) in every family
    that has them, in every built-in theme (in a user theme a fill near a pole or under a content at its minimum, a
    ghost's hover, or a held step that goes between, from a hovered step under 2 x `MIN_STATE_STEP`, can still fall
    short, 3.16.2 as built). High contrast's primary button, toggles that are on and ticked checkboxes, and the stock
    selected rows, collapsing headers and toggles the editor draws through `support::selection_scope`
    (`selection_colours_of` takes the kit's selected steps), one yellow in every state before, darken to `#e0c600`
    hovered and pale to `#ffea4d` held under their black ink (S1, below). They first brightened to `#ffed66` and
    `#fff399`, approved by the owner, but that hover moved away from the ink, against S1.
- **Contrast on every fill, and the stock widgets (decided, 2026-11-18; the colour principle).** These change looks
  of the built-in themes, though no theme file:
  - **the accent fill keeps the theme's ink and moves its own lightness (revised after the checkpoint's images).** A
    primary button's label, detail, shortcut, icon and chevron and a ticked checkbox's tick take `ACCENT_FILL_TEXT`,
    which is the theme's own `accentText`, the ink every accent surface uses (a toggle that is on, a segmented group's
    on cell and a selected tab draw it on `accentSoft`). Their fill, `ACCENT_FILL`, changes instead: `accent` with its
    hue kept and its lightness moved away from the ink (darker under a light ink, lighter under a dark one) by the
    least amount that makes `accentText` reach 4.5:1, plus a small margin (to 4.6:1; the least that reaches 4.5:1
    where no fill within the shift below keeps the margin), on the fill and on its hovered step, which lies back
    towards the ink (S1, below), and `accent` itself where `accentText` already reaches it there with the hover step
    taken (High contrast's black on yellow). Its held step moves further away from the ink, so a press reads as
    pressed, darker under a light ink, never pastel, and the ink's contrast rises (S1). Only where no fill of the
    accent's hue lets `accentText` reach 4.5:1 (as built: no hovered fill within half the way to the pole,
    `MAX_ACCENT_FILL_SHIFT`; a user theme with a mid-grey `accentText`) does the ink fall back to the better of black
    and white, on `accent` or at most the hover step from it (3.16.2 as built). Correcting the theme files instead
    would break the text on `accentSoft`: Midnight's white fails on its `#4c8dff` accent, and no dark text reads on its
    `#2f4b7f` `accentSoft`.

    The first build of this ruling kept `accent` as the fill and moved the ink (`readable_text`): dark in the five dark
    themes (Midnight's `#292929`, Deep Ocean's muddy grey `#464e4f`), on fills that lightened under the pointer and the
    press. The checkpoint's images showed a primary button and a tick in the opposite ink to the toggles beside them
    (the strip's dark-ticked Grid and Gizmos next to the white Move tool), and a held primary button pastel rather than
    pressed (Midnight's `#b7d1ff`, Autumn's near-cream `#f9d0b0`; Midnight's hovered and held fills had 1.65:1 and
    2.07:1 luminance contrast with its rest fill, where the steps before had about 1.25:1). Fill, ink and steps per
    built-in (the rest fill's and the steps' differences in CIEDE2000; steps rest to hovered, hovered to held, rest to
    held):

    | Theme | `accentText` on `accent` | First build: ink on `accent`; hovered, held fills | Now: `ACCENT_FILL`, hovered, held under `accentText` | `ACCENT_FILL` from `accent` (the revision's rest before S1) | Steps now |
    |---|---|---|---|---|---|
    | Midnight | `#ffffff` on `#4c8dff`, 3.20:1 | `#292929`, 4.55:1; `#94bbff`, `#b7d1ff` (7.49, 9.41:1) | `#3461b0`, `#3e72cf`, `#2a4e8d` (6.03, 4.65, 8.16:1) | 18.36 (`#3e72cf`, 10.63) | 7.01, 14.35, 7.40 |
    | Autumn | `#ffe3cc` on `#ef8a3a`, 2.05:1 | `#403933`, 4.52:1; `#f5b989`, `#f9d0b0` (6.58, 7.93:1) | `#7b471e`, `#975725`, `#623918` (6.19, 4.62, 8.08:1) | 32.43 (`#975725`, 23.01) | 7.36, 13.63, 6.33 |
    | Deep Ocean | `#e3fcff` on `#2fd0e0`, 1.75:1 | `#464e4f`, 4.56:1; `#82e3ec`, `#acecf3` (5.74, 6.51:1) | `#166269`, `#1c7b84`, `#124e54` (6.58, 4.66, 8.75:1) | 36.47 (`#1c7b85`, 25.93) | 8.78, 15.32, 6.63 |
    | Aurora | `#f1ecff` on `#9b7bff`, 2.73:1 | `#2b2a2d`, 4.53:1; `#c3b0ff`, `#d7caff` (7.46, 9.36:1) | `#5f4c9d`, `#725abc`, `#4c3d7e` (6.05, 4.66, 7.99:1) | 23.14 (`#725bbc`, 15.26) | 6.80, 13.46, 6.70 |
    | Synthwave | `#ffe6f3` on `#ff4fa3`, 2.59:1 | `#312c2f`, 4.50:1; `#ff95c8`, `#ffb9da` (6.78, 8.62:1) | `#992f62`, `#b83975`, `#7a264e` (6.08, 4.60, 8.07:1) | 24.76 (`#b73975`, 16.78) | 7.08, 13.79, 6.78 |
    | High contrast | `#000000` on `#ffe100`, 16.02:1 | kept; `#ffed66`, `#fff399` | `#ffe100`, `#e0c600`, `#ffea4d` (16.02, 12.25, 17.13:1) | 0 (`#ffe100`, 0) | 6.63, 8.31, 4.00 |

    In the five dark themes a primary button and a ticked checkbox now carry the theme's light ink on a darker accent,
    as the mockup's white on blue does. The revision first rested the fill on the least amount that reads, 19 to 41 %
    of the way to black, and darkened it further under the pointer and the press. S1 turned the hover towards the ink,
    so that amount is now the hovered fill (one code value off in three themes, through rounding), and the fill rests
    the hover step further on, 31 to 53 % of the way, the least headroom that keeps the hover readable; it keeps the
    accent's hue, though Autumn's and Deep Ocean's move furthest from their accent (32.43 and 36.47). High contrast's
    yellow already reads with the hover step taken towards its black ink, so its fill is the accent, darker hovered and
    paler held (S1). `test_tokens.cpp` pins the table, the least amount and the contrast falling hovered and rising
    held, and `test_controls.cpp` finds only the fill and `accentText` drawn inside a primary button and a ticked box in
    every state of every built-in theme;
  - **what every family draws reads on every fill (the content guarantee).** For each emphasis family the kit draws
    (plain: a framed or ghost button, an icon button or toggle that is off, a pin that is off, the Play button; the
    primary button and the ticked checkbox; a toggle that is on, a segmented group's on cell, an accent-toned button, a
    selected row or tab; the play tone; the persist tone; the warning and error tones; a `FIELD` dropdown, whose value
    is `strong`; and their disabled look), the content keeps at least 4.5:1 as text and 3:1 as an icon
    (`MIN_ICON_CONTRAST`: a tick, a pin, the Play button's triangle) on its rest, hovered and held fills in every
    built-in theme. A ghost has no fill at rest: its content keeps it on `panel`, `head`, `sunken` and `menu`. Where a
    derived step would break it, the step is pulled back, within the one state rule (S1, below; `derive_state_steps`
    under `content_contrast`, 3.16.2 as built). The selected, play and persist families and the accent fill already held
    it (lowest then Autumn's selected held, 4.55:1). The plain family's steps kept only `text`; they now keep `muted` (a
    detail, a dropdown's value, a pin under the pointer) and the Play icon too, with S1's held step:

    | Theme | `CONTROL_HOVERED`, `CONTROL_HELD` before | Fell short before | Now | `muted` on them now | Steps now |
    |---|---|---|---|---|---|
    | Midnight | `#2d3d5b`, `#2e446d` | `muted` 4.18, 3.73:1 | `#2c3850`, `#1b1e23` | 4.51, 6.43:1 | 7.91, 12.06, 5.30 |
    | Autumn | `#4c2b18`, `#5b2f17` | `muted` held 4.22:1 | `#4c2b18`, `#1e1511` | 4.72, 6.72:1 | 10.19, 14.49, 4.85 |
    | Deep Ocean | `#0f3949`, `#0e4253` | `muted` held 4.32:1 | `#0f3949`, `#0a1923` | 4.88, 7.06:1 | 7.39, 11.12, 4.81 |
    | Aurora | `#29254a`, `#2e265a` | none | `#29254a`, `#14161b` | 5.66, 7.11:1 | 13.40, 15.85, 4.13 |
    | Synthwave | `#401944`, `#4d1a44` | none | `#401944`, `#180f2b` | 5.35, 6.75:1 | 7.44, 10.49, 5.81 |
    | High contrast | `#807100`, `#867600` | `muted` 3.72, 3.45:1; the Play icon held 2.33:1 | `#6c6000`, `#363000` (held between: its control is black, the pole) | 4.80, 10.07:1 | 36.34, 17.75, 21.18 |

    This fixed High contrast's held Play button: a ghost's held fill was then `CONTROL_HOVERED`, and its orange icon
    (`#fd9c2c`) had 2.33:1 on `#807100` and only 3.01:1 on `#6c6000`; since S1 a ghost has its own held fill,
    `GHOST_HELD`, `#201c00` there, where the icon has 8.12:1 (hovered, on `GHOST_HOVERED` `#403800`, 5.59:1).
    `GHOST_HOVERED` is unchanged in every built-in. Its scope, as built:
    - the disabled look keeps the contrast class `faint` has on each surface (4.5:1 where `faint` reaches it, else 3:1,
      else `faint`'s own), not 4.5:1 and 3:1: read literally, the guarantee would undo the accepted disabled look of
      Midnight, whose `faint` is 2.98:1 on `control` (above);
    - a button's shortcut hint is `faint` only on the plain look at rest, a hint held to the class `faint` has there,
      not to 4.5:1 (Midnight's is 2.98:1 on `control`). Hovered, held and on a tone it takes the button's detail colour
      (`muted`, or the tone's text), which those fills keep at 4.5:1 (review fix: `faint` was held on no fill, and fell
      to 2.57:1 on Midnight's `CONTROL_HOVERED`, 3.64:1 on High contrast's, against 12.04:1 at rest, and to 1.33:1 on
      High contrast's `accentSoft` under an accent-toned button; holding `faint` on the plain steps instead would have
      pulled every theme's control steps back further);
    - the stock `ButtonHovered` and `ButtonActive` keep their mixes under `Text` alone (a stock button draws only
      `Text`: `control` up to 50 % and 75 % towards `accentSoft`), so they differ from the kit's control steps until
      their surfaces migrate: hovered in Midnight and High contrast, held in all six, where a stock press lightens
      towards `accentSoft` while a kit press darkens (in High contrast, whose control is black, the kit's press lies
      between rest and hovered).

    The `WARNING` and `ERR` tones, which no editor surface draws yet, were outside it at first: on the ghost's hovered
    step they took, `error` fell under 4.5:1 in Midnight (4.44) and High contrast (4.24). They have steps of their own
    now, `ALERT_HOVERED` and `ALERT_HELD` (3.16.2 as built), framed or ghost (review fix).

    `test_tokens.cpp` measures every family's content on each of its fills in every built-in theme, and
    `test_controls.cpp` the drawn vertices of 16 widgets in rest, hovered, held and disabled: inside each, every opaque
    colour is its fill, its edge or its content, and the content reads on the fill under it;
  - **the stock widgets of the panels not yet migrated dim and step as the kit's do (decided; 3.16.7 as built).** A
    disabled stock menu item draws its label and shortcut in `DISABLED_TEXT` at full opacity, as a disabled kit
    widget's content (High contrast's `#898989`, 5.6:1 on the popup's `head`, beside an enabled item's `#c4c4c4`
    shortcut), through `support::enabled_menu_item`, and so does a disabled submenu or menu-bar title, with a submenu's
    arrow, through `support::enabled_menu` (review fix: File > Recent Projects and the Assets, Entity and Window titles
    kept ImGui's fade, about `#9e9e9e` in High contrast, beside the kit's `#898989`), while `TextDisabled`, ImGui's hint
    colour on enabled widgets too, stays `faint`, the kit's hint colour. The first build made `TextDisabled`
    `DISABLED_TEXT`, which drew enabled shortcuts darker than a disabled label beside them, while ImGui's
    `DisabledAlpha` 0.6 faded a disabled shortcut to 2.7:1. A stock row's hovered and held looks outside a selection
    scope (`HeaderHovered`, `HeaderActive`, also a tree node or a menu item under the pointer) step from its look at
    rest (`Header`) through `derive_state_steps`, so High contrast's rows show their hover and press, and move as the
    kit's families do (S1). `HeaderHovered`'s mix rose from 55 % to 60 % (at 55 % Deep Ocean's hovered step was 1.82,
    and the lift would have put its hover only 2.8 from the panel). `HeaderActive`, first 70 % and then 80 % towards
    `accentSoft` (High contrast's then lay between rest and hovered, `#7a6d08`), is the selected family's held step
    since S1, `SELECTED_HELD_MIX` towards black, away from the text, in every built-in:

    | Theme | `Header` | `HeaderHovered` | `HeaderActive` (at 80 %) | Steps: rest-hovered, hovered-held, rest-held |
    |---|---|---|---|---|
    | Midnight | `#2a3750` | `#2c3e60` | `#1d2738` (`#2d446f`) | 3.68, 9.41, 5.93 |
    | Autumn | `#452717` | `#512b17` | `#301b10` (`#5e3016`) | 3.36, 9.01, 5.75 |
    | Deep Ocean | `#0f3648` | `#0f3d4f` | `#0b2632` (`#0e4455`) | 2.54, 7.62, 5.47 |
    | Aurora | `#252241` | `#2a244f` | `#1a182e` (`#2e255c`) | 3.91, 8.34, 4.71 |
    | Synthwave | `#3b1848` | `#451947` | `#291132` (`#501a46`) | 2.97, 6.79, 5.51 |
    | High contrast | `#6e6208` | `#867707` | `#4d4506` (`#7a6d08`) | 8.48, 19.19, 10.83 |

    Every disabled stock control outside the menus keeps ImGui's `DisabledAlpha` fade until its surface migrates
    (decided): the Open Scene dialog, the Asset Browser's delete dialog, the Export dialog, the History panel, the
    Viewport's toolbar, the Persist panel, the Theme editor, the start screen and the read-only property drawers, about
    25 places (3.16.7 as built; the first record named only three buttons and a field of the first three). The kit's
    menus replace the stock ones in phase 2;
  - still open, as code work under the colour principle: High contrast's stock frames (`FrameBg`, `FrameBgHovered`
    and `FrameBgActive`: `sunken`, `sunken` 60 % towards `control`, `control`) are all `#000000`, its panel's black,
    and the stock frame has no border, so an unmigrated stock input field there shows neither a frame nor a hover. A
    stepped family like the rows', or an edge, would fix it until the kit's fields replace them panel by panel.
- **One state rule, and an open dropdown's look (decided, after the checkpoint's fifth images; the colour
  principle).** These change looks of the built-in themes, though no theme file. The fifth images showed a pressed
  framed button reading as "less hovered" in four themes (the between fallback the content guarantee had left its
  plain family), a pressed ghost brightening past its hover (its held fill was `CONTROL_HOVERED`) while a pressed
  framed button dimmed, primary buttons and ticks darkening under the pointer while toggles that are on lightened, and
  an open dropdown, drawn held, barely differing from a closed one:
  - **S1, one state rule for every filled family the kit draws** (plain and framed, ghost, the accent fill of a primary
    button and a tick, toggles that are on and a segmented group's on cells, selected rows and tabs, the play tone and
    the persist tone). Hovered moves the rest fill towards its content's side, the ink, by a visible step (at least
    `MIN_STATE_STEP` in CIEDE2000, and visibly different at a glance), never letting any content fall under its floor
    (text 4.5:1, icons 3:1); held moves the rest fill away from the ink by a visible step, so pressing reads as pressing
    and contrast rises. Where a rest fill sat at its floor, so that the hover could not move towards the ink (the accent
    fill's primary button and tick at 4.6:1), it gets the least headroom that keeps the hovered step above the floor:
    each theme's new rest and its CIEDE2000 from `accent` are in the accent fill's table above. Where held cannot move
    away from the ink because the fill already lies at that pole, held keeps the between fallback: among the built-ins
    only High contrast, whose plain control and the surfaces its ghosts sit on are black (its `head` nearly) under white
    text (its plain family above; a ghost `#403800` hovered and `#201c00` held; a clear checkbox's box on its black
    `sunken`). Every family in the other five themes moves held away from the ink, and High contrast's yellow families
    move held away towards white. Every family in every built-in theme so moves the same way under the pointer: in the
    five dark themes hover lightens and press darkens. As built (3.16.2): `INK_HOVERED_MIX` 0.12 where the partner gives
    no hover towards the ink (High contrast's yellow, which darkens to `#e0c600`, where it brightened to the approved
    `#ffed66`); `MIN_HELD_STEP` 4, so a held step near a pole still shows (High contrast's yellow 20 % towards white
    would be `#ffe733`, 2.24 from rest; it goes on to `#ffea4d`); the held mixes now go towards the pole away from the
    ink (`CONTROL_HELD_MIX` 0.75 to 0.35, `SELECTED_HELD_MIX` 0.4 to 0.3, `TONE_HELD_MIX` 0.2 to 0.3, `ACCENT_HELD_MIX`
    0.2); a new token, `GHOST_HELD`, a ghost's press (near-black wells: Aurora's is black), one fill that shows as a
    press on all four surfaces a ghost sits on, a user theme's near-black `sunken` included (review fix), which a clear
    checkbox's press and a `FIELD` dropdown's take too (their hover stays a `faint` edge on an unchanged box, as a
    field's does); the warning and error tones' own steps, `ALERT_HOVERED` and `ALERT_HELD` (review fix); the lift
    fallback only where no hovered step towards the ink shows, which no built-in takes. The plain family's and the
    accent fill's values are in the two tables above, the stock rows' in the table before this ruling; the other
    families' (rest, hovered, held, then the steps rest to hovered, hovered to held, rest to held; hovered unchanged but
    High contrast's selected, which was `#ffed66`, and every held fill new):

    | Theme | Ghost, on `panel` | Selected (on) | Play | Persist |
    |---|---|---|---|---|
    | Midnight | `#1d2026`, `#2b3548`, `#0d0e10` (9.10, 14.85, 5.91) | `#2f4b7f`, `#365c9f`, `#213559` (6.70, 14.81, 8.19) | `#4a3714`, `#5d4419`, `#34270e` (5.28, 11.68, 6.44) | `#123b35`, `#194e45`, `#0d2925` (6.20, 12.17, 6.02) |
    | Autumn | `#211814`, `#3d2619`, `#080604` (9.25, 15.93, 6.98) | `#6a3416`, `#8b4a1f`, `#4a240f` (8.97, 16.48, 7.77) | `#4f3a10`, `#644b19`, `#37290b` (6.16, 12.97, 6.99) | `#2a3a17`, `#374b20`, `#1d2910` (5.58, 11.41, 5.90) |
    | Deep Ocean | `#0b1a24`, `#0f2f40`, `#03080b` (7.38, 14.13, 7.23) | `#0e4b5c`, `#166c7d`, `#0a3540` (11.20, 18.07, 7.24) | `#4a2618`, `#5e3220`, `#341b11` (5.00, 10.65, 5.77) | `#21401a`, `#315524`, `#172d12` (6.92, 13.19, 6.42) |
    | Aurora | `#14161b`, `#24233a`, `#000000` (11.10, 15.75, 5.57) | `#33276a`, `#4d3c8f`, `#241b4a` (8.12, 14.19, 6.41) | `#4a3414`, `#60431a`, `#34240e` (6.06, 12.47, 6.49) | `#123a2c`, `#1a503c`, `#0d291f` (7.17, 12.82, 5.73) |
    | Synthwave | `#1a1030`, `#321843`, `#0c0716` (6.22, 15.76, 10.85) | `#5a1b45`, `#83285d`, `#3f1330` (8.83, 14.90, 6.33) | `#4a3a14`, `#604c1e`, `#34290e` (6.50, 13.00, 6.62) | `#123d3b`, `#134f4b`, `#0d2b29` (6.05, 11.86, 5.87) |
    | High contrast | `#000000`, `#403800`, `#201c00`, held between (23.96, 12.22, 12.97) | `#ffe100`, `#e0c600`, `#ffea4d` (6.63, 8.31, 4.00) | `#3d2400`, `#543205`, `#2b1900` (6.21, 12.09, 6.08) | `#00383b`, `#014c50`, `#002729` (6.35, 11.74, 5.42) |

    Every content keeps its floor in every family, state and theme: the lowest hovered ink is the accent fill's, 4.60
    to 4.66:1 (High contrast's yellow 12.25:1). On its other surfaces a ghost's states lie at least 3.38 apart (its
    hover on Deep Ocean's `head`), and its held fill at least 3.85 from each surface. `test_tokens.cpp` checks the
    direction, the steps and every content's floor for every family (the ghost and the tones on their four surfaces)
    in every built-in theme, and pins the thirteen state tokens and the tones' two in the six original ones;
    `test_controls.cpp` checks the same on the drawn vertices of 15 widgets at rest, hovered and held in every built-in;
  - **S2, an open dropdown has a look of its own** instead of held's: the hovered fill plus the accent edge of the
    focus style (`FOCUS_RING`), so open differs clearly from closed at rest, and from closed hovered by its edge. The
    `BUTTON` look draws `CONTROL_HOVERED` inside the accent edge, the `FIELD` look stays `sunken` with the accent edge;
    pressed, open or not, each takes its held fill, `CONTROL_HELD` or, for the `FIELD` look, `GHOST_HELD`, as a clear
    checkbox's box (review fix: the field stayed `sunken` pressed, so an open field looked as a pressed one and a press
    on an open one showed nothing); a disabled dropdown is drawn disabled, open or not. Held lay between rest and
    hovered, so an open dropdown lay 4.30 from a closed one in Midnight (`#2b3343` against `#2a2e36`), 5.60 in Autumn
    and 4.07 in Deep Ocean, with the same edge, and an open one under the pointer was darker than a closed one hovered.
    As built, the open button's fill lies 7.91, 10.19, 7.39, 13.40, 7.44 and 36.34 from the closed one (Midnight,
    Autumn, Deep Ocean, Aurora, Synthwave, High contrast): under 8 in Midnight, Deep Ocean and Synthwave, which pass on
    the edge, which shows in all six (the accent has 3.67, 5.02, 6.59, 4.58, 4.79 and 4.84:1 on the open fill, at least
    5.10:1 on `panel`, and lies 29.7 to 52.5 from the closed `controlLine` edge). The field's accent edge has at least
    5.33:1 on `sunken` and lies 20 to 30 from the `faint` edge of a hovered field. The toolbar's Layout button takes
    the look once its menu exists. `test_controls.cpp` checks both looks against closed at rest and hovered, the held
    fill against open and closed, and the button's fill differences above, on the drawn vertices, in all six themes.
- **The font atlas within the GPU's texture limit (owner: the order of degradation).** The atlas never exceeds the
  largest texture the GPU takes (`maxTextureDimension2d`, 16384 without a device). Past it the code ligatures give way
  first, then the raster density, then the raster scale, and last ImGui's built-in font serves, with one warning a
  step (3.16.2 as built has the steps and the sizes). This answers the atlas risk of 3.16.13. To confirm:
  - the owner's third step, "the type scale", is read as the raster scale: the text keeps its laid-out size and draws
    coarser, since shrinking it would part it from the sizes measured around it;
  - once refused, the ligatures are not tried again at a lower density, so a 4096 GPU asked for density 4 ends at
    density 2 without them, where asking for 2 directly keeps MONO's.
- **Undrawn states** (hover, pressed, focus, disabled, collapsed, menus, tooltips, scrollbars) are derived by rule and
  approved in the Widget gallery at the phase 1 checkpoint.
- **Caption:** while the OS title bar stays, the title row's breadcrumb and unsaved dot go into the window title. Since
  2026-12-09 they go into the kit menu bar's title area instead, after the menus (3.16.3): the project, "/" and the
  scene's file name, and the dot, the editor's one mark of unsaved changes.
- **Code ligatures** (with the font decision): on by default with a per-user switch, and a ligature that holds the
  caret is drawn as plain characters while editing.
- **Dock chrome (phase 2, decided):**
  - a panel publishes its tab's badge and dots in `editor_panel::decorate()`, beside `icon()`, before its window begins
    and every frame whether or not its tab is shown, so a tab behind another stays current (the AI Session's dot) and
    sizes itself one frame later; a setter called once the window has begun asserts and is ignored, since the window
    name that spells the tab's width is spelt by then (review fix: one set in `draw_contents()` was painted in a tab
    never sized for it);
  - a panel alone in its node shows its icon, badge and dots in its header too, after the title;
  - a header action shows its label in a tooltip, also while disabled, as every icon of the toolbar does; a tab that
    runs under the actions ends in an ellipsis before them (review fixes);
  - a panel hidden after its window began (the tab's menu) has its tab taken out of its node's bar as the frame ends
    (`dock_chrome::close`), and the Window menu hides a panel once the panels drew, so no frame shows an undecorated
    tab over an empty node (review fix: ImGui keeps such a tab one frame more);
  - header actions show for the panel its node shows, in a node of several tabs too, from the bar's trailing edge
    inwards (the first outermost), with no tab label under them; without the chrome font they are header icon buttons
    in the panel's body;
  - the unsaved dot is the 6 px change dot in `play`; the tab's 12 px padding is the metric `PAD_TAB`;
  - a layout whose node hid its tab bar (the stock window menu could) gets the bar back;
  - the Console's badge counts the warnings and errors since the last clear (`console_buffer::warning_count`, which
    the ring's overwriting does not lower), in the play tone, and is gone at zero.
- **Menus, popups and dialogs (phase 2, decided):**
  - a popup that scrolls shows its scrollbar's grab, painted over its fill (the track); ImGui draws its scrollbars
    transparent in `Begin`, under the kit's chrome (review fix: the list's grab lay hidden under the fill); an
    auto-sized popup narrows again with its content, its rows sizing it by their natural width as ImGui's
    `Selectable` does; a popup list opens at its first row, whatever it was scrolled to (review fixes);
  - a popup is the `menu` surface (a dialog `panel`) with a line2 edge, `RADIUS_GROUP` corners and a soft shadow, its
    rows `POPUP_PADDING` (4) in; ImGui's own popup fill and border are transparent;
  - a row is `CONTROL_TINY` with `PAD_CONTROL` and `RADIUS_FIELD`, a ghost on the menu surface (S1): `GHOST_HOVERED`
    under the pointer or the keyboard, `GHOST_HELD` pressed, the alert steps in the error tone; an open title or
    submenu row keeps the hovered fill;
  - a menu item reads icon, label, the shortcut right-aligned 16 px after it, and a mark column for a check
    (`check.tick` in the row's text colour) or a submenu (`chevron.down` turned to point right, `muted`); every row of a
    menu shares the icon and mark columns its rows had the frame before, as ImGui's menu columns do; the shortcut is a
    `faint` hint at rest and `muted` (the error tone's colour) on a stepped fill;
  - a separator is line2 with 4 px above and below; a submenu overlaps its parent by the padding; a bar's menu opens
    under the bar's edge from its title's left edge;
  - the popup list: `ROW` rows in `BODY`, the detail right-aligned (`MONO` `muted`, or a note) keeping at least half
    the row when both do not fit, a `faint` note turning `muted` on a stepped fill; at most 480 px wide (an ellipsis
    beyond), at least its opener's width, 12 rows before it scrolls; Enter chooses the focused row also while ImGui's
    keyboard cursor is hidden (ImGui alone activates only with it showing);
  - a dialog's title row is a panel header (`HEADER`, `head`, `HEADING` `strong`, a line2 rule), its padding 12 px and
    least width 360 px (a dialog sized from its content grows to at most `DIALOG_MAX_SHARE`, three quarters, of the
    work area, padding included: `dialog_body_span_of`), its buttons right-aligned, the default (`PRIMARY`) first and Cancel last (the
    Windows order);
    it opens centred and cannot be moved (no named use case); Enter and Escape are its own only while it holds the
    keyboard itself and nothing was open above it as the frame began; its title row is ImGui's title bar, in which
    ImGui draws nothing and the kit paints the header, so a dialog taller than the work area (ImGui's cap for a popup)
    scrolls its body and buttons under it (review fix: the body was laid out from the window's top and did not scroll);
  - Right or Left in an open menu closes it and moves the keyboard to the title beside, which Down opens, as ImGui's own
    bar does;
  - the frame record names them: a bar's title and a row that opens a submenu are `MENU`, an item `MENU_ITEM`, a
    list's row `LIST_ROW`, and a dialog is recorded as its title row, a `DIALOG`.
- **The tab's context menu (phase 2, decided):**
  - the right button must go down where it is released, with no item active, as ImGui's context menus: a drag that
    began elsewhere (the Scene view's orbit) opens nothing (review fix);
  - it opens where the right button is released over a tab, a header or a loose panel's title bar, at the pointer (a
    kit popup menu anchored there), and reads Close, Close others, Undock, a separator, Reset layout; ImGui's own tabs
    and title bars open it too when the chrome font is missing, so every panel can still be closed;
  - Close others closes the other panels of the panel's dock node; it is disabled for a panel alone in its node, Undock
    for a panel alone in a floating node (or loose), and Reset layout without a project (the start screen's Themes
    panel), where a reset would rebuild the next project's layout;
  - **Undock (amended 2026-12-29).** An offset from a corner could obscure the tab left behind. On the next
    frame centre the panel in the work area and request focus without overriding a modal. Keep each docked
    dimension up to the scaled floating limit (480 × 560 at 100%) and apply the usual work area margins.
  - no key opens it (ImGui 1.91.9b has none for context menus); the Window menu shows and hides panels from the
    keyboard.
- **The default layout (phase 2, decided):** its regions (262, 340, 236) scale with the kit's scale (`fonts.size` / 13
  x `uiScale`), as the tabs, headers and bars drawn in them do, and the work area they split leaves the kit's menu bar
  (`menu_bar_height`, 27 at 100 %) above.
- **The Hierarchy's Add (phase 2, decided):** its stock body button became the header action of the mockup
  (`action.add`, "Add an entity"), disabled without a scene; the filter takes the whole row.
  The menu remembers the primary selection when it opens. If that entity still exists, the new entity
  becomes its child. Otherwise it becomes a root, even if another selected entity survives in Play.
- **The Widget gallery's popups (phase 2, decided):** a menu row's states show inside a sample popup menu, at the
  popup's width (a table cell cannot give a row its menu's width), beside the pinned list with rows and without (kept as
  the popup list's sample of pins since the pill went on 2026-12-09), a dialog, each opened from a button of the
  section, and a context menu with a panel tab's rows, which a right click on its button opens. Since 2026-12-03 the
  section also has the row "Enum, a name disabled" (key `choices`): an enum field over Off, 2x, 4x and 8x with 8x greyed
  (`enum_field_props::enabled`), as the Project settings MSAA row shows on a GPU without 8x. Its opened list, the field
  and its list cropped together, is the golden `gallery_open/choices` (the section goldens never show a popup open).
- **The workspace's dialogs, the start screen and the pinned list (phase 2, decided).** Since 2026-12-28 the questions
  and messages among them are prompts ("One plain prompt", below), which place their fields and texts themselves:
  - a dialog's field sits under its label (`BODY` `muted`), `REGULAR` tall across the dialog (paths in `MONO`); hints
    are `BODY` `muted` and a problem `BODY` in `error` under the fields, wrapped at the dialog's width (a word wider
    than it ends in an ellipsis), so the dialog keeps its 420 px; a dialog that only informs (About, a message) has one
    default button, Close or OK, which Enter and Escape answer too;
  - Open Scene chooses its scene in a `FIELD` dropdown whose list is a popup list (the list box needs `list_view`,
    phase 3); Enter opens the scene chosen, where a double click on a row did;
  - the Window menu's items are keyed by the registry name (unique where a module panel's title may not be);
  - the start screen is one column (a `kit::screen`), at most 560 px, centred in the work area: Open, New, then the
    recent projects; Enter in Open's path opens and Enter in New's Folder field creates, as their buttons do
    (`edit_result::submitted`);
  - a dialog's first field has the keyboard as the dialog appears, its text selected (`text_field_props::takeFocus`),
    so the user types at once; an Escape that ends an edit with nothing to put back is the dialog's, so one Escape
    still closes a dialog just opened, while an Escape that puts a changed text back is the edit's alone;
  - the pinned list closes when play stops while it is open (Shift+F5, an agent's `play.stop`): no pin can exist then
    (`kit::close_popup`, review fix);
  - a pinned list row reads "Entity > component > field" with the field's path after its component ("position",
    "scripts[0].fields.x"), an entity pin "Entity" or "Entity + children"; the toolbar asks for the Inspector
    (`toolbar_panel::take_panel_request`) and the workspace shows it right after the toolbar draws, in the same frame.
    The list and these two rulings went with the pill on 2026-12-09 (3.16.11);
  - **the question before a change too large to undo (2026-12-25, code sweep F756, 04_editor.md D30; approved by the
    owner):** "Continue without undo?" names the change and why it is too large, says that nothing has been changed yet
    and that continuing clears the undo history, and names the least Size that would keep it undoable. **Continue
    without undo** is `destructive`, so Enter does not press it; **Cancel** and Escape leave no trace. The checkbox
    "Don't show this again" counts only when the person continues; a delete has none and says "Deleting something this
    large always asks." It waits for the trust question, for a drop's import and for a held action's own question,
    because two dialogs at one level close each other. Since 2026-12-28 it is a prompt, "Continue Without Undo" or
    "Permanently Delete": it says that the change can't be undone and also clears the undo history, and shows the size
    it needs beside the limit where that is known. **Continue** (or **Delete**) still never takes Enter. **Change
    Limit...** appears when a larger Size would fit the change. It opens Undo History in Preferences with a note
    giving the size needed. The checkbox reads "Don't Ask Again" and its tooltip says that deleting still asks.
  - **Edit > Preferences...** opens a separate window. Themes and Code Font have their own pages. Undo History
    holds Steps, Size in GB, and Warn when Undo isn't possible. Committing a number sends only that setting, since
    another editor may have changed the other one. A refused edit (`edit_result::refused`) shows the range and
    leaves the earlier value in place (F756).
  - the Export dialog's progress is a bar the dialog paints (`sunken`, filled in `accent`, a `controlLine` edge) until
    the kit's `progress` (phase 4).
- **The kit's input and screen, and the swatch's placeholder (phase 2, decided):**
  - keyboard shortcuts are the kit's (`kit::shortcut` in `widget.h`: the engine's `platform::key` and
    `key_modifier_flags`, and a `shortcut_route`, FOCUSED or GLOBAL, over ImGui's routing; the key is the ImGui key
    the engine's ImGui layer forwards it as, `engine::imgui_key_of`), and the workspace's global shortcuts use it;
  - a `kit::screen` shows its 6 px scrollbar when its column runs past the work area (the start screen with ten recent
    projects), where the first build hid it and the column ran on below the edge (review fix);
  - a window over the work area behind every other one is a `kit::screen` (`containers.h`), whose column its padding
    centres; with these, the workspace's menus and the start screen include no ImGui and join the include rule
    (3.16.7) with the start screen's header, `project_flow`, `ui_forms.h` and the Export dialog;
  - the colour swatch's placeholder popup is a kit `popup_menu` under the swatch (the menu chrome), keyed in the
    swatch's own id scope.
- **After the phase 2 checkpoint's images (phase 3a, decided):**
  - every popup (menus, lists, tooltips, stock popups) is `POPUP`, panel raised towards its text by the least 1/255
    step that lies `MIN_STATE_STEP` from it (`menu` where already raised that far), edged and ruled in `POPUP_LINE`;
  - the modal dim and a popup's shadow are `SHADE`, black at the least opacity (0.35 to 0.7) dimming panel by
    `MIN_HELD_STEP`; ghosts and disabled content sit on `POPUP`, not `menu` (Midnight's `GHOST_HELD` now `#0e1012`);
  - names and short values come from `ui/display_text.h` ("Cell > Transform > Position", "(-1.25, -0.5, 0)",
    "#ffe2b8", none for a component); a destroyed or unnamed entity reads as its guid's first group and an ellipsis;
  - a menu grows at most `MENU_MAX_WIDTH` (480); a recent folder keeps its end, its start giving way to an ellipsis;
  - the kit originally drew every label in sentence case ("Save scene as...", "Unsaved changes", "AI session"). Since
    2026-12-27 (owner) names and titles are in Title Case ("Save Scene As", "Unsaved Changes", "Show As"); older labels
    such as "Copy value" follow later;
  - the default layout's regions are whole pixels split by the style's 1 px splitter, the bottom row 1.45fr 1fr;
  - a menu whose items are all disabled shows its title disabled (Play without a scene).
- **Property containers, fields and overlays (phase 3a, decided):**
  - the property containers, overlay cards, banners and `picture` are in `containers.h`, as 3.16.1's table puts the
    containers of 3.16.5; `field_mark_flags` moved to `widget.h` (dropdowns take the marks too);
  - `row_marks` carries a `pin_state` (off, pinned, covered, partial) for the inspector's pins: covered is the outline
    pin in persist on `persistSoft`, never pressed; partial the outline pin in persist;
  - a section header and a group row are ghosts on `head` and `panel` (hovered or focused `GHOST_HOVERED`, pressed
    `GHOST_HELD`); a header's trailing parts from its edge: pin (in the rows' pin column), change dot, checkbox, tag;
  - rows keep the pin slot only while pins can exist (`property_grid_props::pinColumn`); a group's rows indent their
    labels 14 px per depth, under the group's label after its chevron. Since 2026-12-09 no row has a pin slot (the
    status column shows a row's pin, 3.16.5), and `pinColumn` says only that pins exist, so headers show their pins;
  - a revealed row is lit by a `persistSoft` band 4 px across and 2 px down past it, 1 s, then fading over 0.6 s; a
    request waits 3 frames of its grid for the target;
  - MIXED shows a faint dash (`ICON_TINY` by 1 px; the baked fonts have no em dash), and an edit of mixed values
    starts empty. Amended 2026-12-30 (#461): the edit of a mixed number starts with `—` (`detail::OWN_VALUE`) in it, all
    selected, so typing replaces it and End lets a person type behind it. Texts still start empty. A text field that is
    both MIXED and READ_ONLY (lists that differ in the Inspector) has no text to select or to copy, so it starts no edit
    and keeps the arrow pointer;
  - a number field works a sum out (2026-12-30, owner, #461): `+ - * /` and brackets, left to right, with `*` and `/`
    first, at most one sign before a number or a bracket, and the field's unit after a number. Only what stands in the
    field counts, so `+200` alone sets 200, and `*2` alone is refused. `—` stands for the value the field holds,
    anywhere in the text. A plain number takes the path it always took, `parse_number`, and never reaches
    `number_math.h`. Limits hold the result, an integer field rounds it (halves away from zero), and a text that cannot
    be read, a division by zero, or a size of 2^53 and more in an integer field leaves the value alone;
  - for several objects the row asks `detail::typed_number` for each of them: the same text gives each what its own row
    would. If one is refused, none is written;
  - an angle field shows ° after each value where value and unit both fit (the mockup's Rotation shows bare numbers);
  - the colour swatch's popup edits the value until the phase 4 picker: hex and 0 to 255 channels for an 8-bit colour,
    unclamped float channels for a vec3 or vec4 colour (the inspector edits colours today);
  - overlay cards and banners are whole pixels wide and tall and never take the pointer from the picture under them;
    the Game view's black backdrop is data, not a token;
  - the start screen (`kit::screen`) has no window border: the global 1 px border drew a frame and a second rule under
    the menu bar (the phase 2 checkpoint's images).
- **Data views (phase 3a, decided):**
  - the tree, list and table views and the empty state are in `views.h`, not `containers.h`; each opens a scrolling
    child of its own and submits only the rows it shows (the clipper, plus the keyboard's, renamed and dragged rows);
  - a view reports clicks, keys, drops and renames as events the caller applies: the selection, expansion and filter
    stay the panel's;
  - a view's row is a ghost (`GHOST_HOVERED`, `GHOST_HELD`) filled 4 px in from the view's sides, radius 4; a selected
    row draws all it holds in `ACCENT_TEXT`, icons included (the mockup's persist and play inks fail on High contrast);
  - while it has the keyboard, the tree claims the arrows, Home, End, Page Up and Down (Shift for a range) and Enter
    from ImGui's navigation; Space stays ImGui's activation, and Left goes to the parent the caller names;
  - a drop goes before or after a row in its top or bottom quarter (halves for a row that takes no children), inside
    in between, and to the end below the rows; the marker is a 2 px accent line at the target's depth or an outline;
  - `table_view` lays out, sorts (ascending, then descending) and resizes its columns itself (padding 10, gap 10), not
    through ImGui's tables, whose draw channels and header the kit would paint around; both apply from the next frame.
    Amended 2026-12-22 (#327): a resizable column has one unbroken 1 px `line2` line from the header's top through
    every row shown, selected rows included, in every state, and a drag from the header or from any row's part of the
    gap resizes it. A `FILL` column takes what the others leave, so a resizable column after it is dragged by its
    leading edge: the boundary that moves follows the pointer and the column's trailing edge stays;
  - a `LOG` list with `list_view_props::resizable` drags the widths of its time, level and category columns
    (`LOG_RESIZABLE_COLUMNS`): one unbroken 1 px `line2` line down the gap after each, through the lines shown, in
    every state. The widths live in the view's window state, and `arrange_log_line(..., widths)` takes them (in pixels
    at 100 %, an entry of 0 keeping the column's own width, never under `TABLE_MIN_COLUMN`) (amended 2026-12-22,
    #327);
  - a log line is one line, cut with an ellipsis and whole in a tooltip (wrapping would break the clipper's even rows);
    TRACE and DEBUG are muted, ERROR and FATAL in `error`;
  - a history entry is its label with a muted detail right-aligned in at most half the row; the current entry is
    selected, an undone one faint;
  - the empty state is a 24 px faint icon, one `BODY` muted line and a `FRAMED` small action, `GAP_HEADER` apart,
    centred.
- **Integration of phase 3a (decided):**
  - the frame record names a section's header `SECTION`, a property row `PROPERTY_ROW`, a group's row
    `PROPERTY_GROUP`, an overlay card or banner `OVERLAY` and a picture `PICTURE`;
  - the Persist pill is drawn open (S2's look in the persist tone, `button_props::open`) while its pinned list is up
    (until the pill went, 2026-12-09);
  - `tree_view::preview_drop` shows a drop's marker without a drag, as `state_preview_scope` shows a state, and
    `property_grid_props::width` gives a grid its own width: the Widget gallery's drop line and 340 px inspector;
  - the Widget gallery shows the phase 3 widgets in their states, the data views, and a sample inspector beside a
    picture with the Scene view's overlays, for the phase 3 owner checkpoint.
- **Review fixes of phase 3a (decided):**
  - a keyed tree (`tree_view_props::keyed`) keys its rows by the caller's id, so a drag, the keyboard's row and a rename
    follow their row when rows above it come or go; a drop names the frame's indices, or nothing if its row went;
  - `tree_row::drops` (before, after, inside) and `draggable` replace the two drop flags: the scene's root takes drops
    inside only and is never dragged; a disabled tree takes no key, drag or drop;
  - a drop after an expanded row, and Right, go to its first child only when the next row names it as parent (a filter
    may hide every child) and the row takes children; otherwise the drop goes after it;
  - a log message of several lines shows its first with an ellipsis; a tooltip wraps at `TOOLTIP_MAX_WIDTH` (480, at
    most the display) and at line breaks;
  - a popup list given its current value (`popup_list_props::selected`, an enum field's) opens on that row, drawn
    selected, the keyboard on it; a mixed enum field commits any choice. Since 2026-12-03 a row can be disabled
    (`list_row::enabled`; an enum field's names through `enum_field_props::enabled`, a name past its end enabled): it
    is drawn disabled (`DISABLED_TEXT`, its detail too), takes no hover or focus, keyboard navigation passes over it,
    and a click, Enter or ImGui's activation never chooses it. A disabled current row opens without the selected look,
    the keyboard on the enabled row nearest it (the one before it when two are as near), and is scrolled into view
    beside that row only while the two are less than half `visibleRows` apart, so Enter right after opening chooses a
    row the list shows. The enum field still shows a disabled current name as its value, in its normal look;
  - a checkbox takes the field marks (a mixed one a faint dash) and an accessible name; since 2026-12-29 one that
    stands for a group of which some is chosen (`partly`, a starter pack) is filled as a ticked one, with a dash; a
    row's hint shows over its values too, never over its marks; a header shows its pin only with the pin column;
  - the stock UI and code fonts bake the roles' characters (the ellipsis); a string value escapes its control
    characters as JSON does; the Persist panel names an entity as the pinned list does.

- **The hierarchy, the Persist panel and the console on the kit (phase 3b, decided):**
  - the tree heads with the scene's own row (`HEADING`, `entity.scene`, the scene's name or "Untitled"): it collapses
    the scene, takes drops inside only (the last root), is never dragged, clears the selection when clicked, and its
    menu holds Create child (a root);
  - a drop before or after an entity's row makes it that row's sibling there (`entity.set_parent` with an index),
    inside one its last child; a drop where the entity already is sends nothing;
  - an entity's type icon is its prefab instance's, camera's, script's or group's (it has children), in that order; one
    of no type has none and keeps the icon's column (`tree_row::iconSpace`); an unnamed one reads as its short guid;
  - in play a pin and "entity" (or "entity + children") mark an entity pinned whole, "N pinned" its value and component
    pins, the change dot an edit's change, each explained in a tooltip over the row's trailing parts (`tree_row::hint`).
    Since 2026-12-09 (owner) the words and counts are gone: every row in play has two marker columns
    (`tree_row::markers`), the filled pin while any pin keeps something of the entity (`tree_row::pinned`) and the dot
    while a change of it is kept by no pin, with the hints "Pinned: kept when play stops", "Changed in play, not
    pinned" and "Changed in play, every change pinned" (3.16.3);
  - the hierarchy's footer counts the scene's entities and the selection ("67 entities", "1 selected", none at 0);
  - the hierarchy and the console begin flush (`panel_shell::set_flush`), the Persist panel in play only: its sentences
    while editing keep the window's padding;
  - the filter field ("Search entities") narrows the rows as it is typed (`search_field_props::live`); a filter matching
    nothing shows an empty state whose Clear filter brings the rows back;
  - a live field's Escape puts back the text from before the edit, as the stock fields did (the hierarchy's and Add
    component's filters, the console's category); the keyboard never lands on the scene's row (`firstKeyRow`);
  - the hierarchy reads the selection of the rows it draws as it draws them, so no frame walks every row (3.16.10);
  - the Persist table's Value column names what a pin keeps by the pinned list's titles in `BODY` ("Transform >
    Position", "Whole entity": the inspector's names, so the registered ones lose nothing a user reads); headers
    Entity, Value and Now; the Now column holds the value now and what Stop does otherwise; not selectable (mockup),
    until 2026-12-09 (owner), when its rows took the pinned list's job and became selectable (3.16.11);
  - left out as data gaps (3.16.11): the Persist table's "Changed by" column and before values, the console's time
    column; the console's lines drop the stock panel's frame number with it;
  - the Persist unpin is the persist pin toggle with `action.remove`; the tool row keeps "Unpin all" (the mockup's
    "Clear all" could read as clearing values); the last stop's skipped pins are a table (Entity, Value, Reason), a
    cut message whole in a tooltip (`table_row::hint`);
  - the console's level dropdown names the least level shown ("All levels", Debug, Info, Warning, Error, Fatal); its
    category filter finds a part of the name in any letter case, applied as it is typed (since 2026-12-23, code sweep
    F531; `console.read` still matches a whole name); the entry count ends the strip; every matching line the ring holds
    is listed (the stock panel's newest 5000), read by number (`console_buffer::match`, `read_one`);
  - a tree's drop marker takes the ink of the row it lies over: `ACCENT_TEXT` on a selected row's fill (High contrast's
    accent is its `accentSoft`), `DROP_LINE` (accent, lifted to 3:1 on a row's other fills) elsewhere, half in each;
  - one dim rule: a dimmed row's name and every paint of its icon take `DIMMED_TEXT` (faint stepped away from text to
    `MIN_DIM_CONTRAST` 2.5:1, keeping 3:1 on panel, head and sunken: High contrast's `#a3a3a3`), so do undone entries
    and the Persist table's entity destroyed in play;
  - the rename field starts `GAP_ICON_TEXT` after the icon's column, so its edge never touches the icon; its text sits
    4 px right of the name's;
  - `entity.group` is four squares on half-unit lines 1.8 units apart, whose gaps stay open at 12, 14 and 16 px.

- **The Scene view on the kit (phase 3b, decided):**
  - the options strip holds 2D and Orthographic (value buttons in the accent tone while on, as Snap; Orthographic is
    disabled in 2D, which is always orthographic), Grid, Bounds, Physics and Focus with its "F". Since 2026-12-09
    (owner) every control is an icon, its name in its tooltip, and Info joins the toggles (3.16.3); since 2026-12-23 the
    2D toggle is text again, 2D or 3D (#350);
  - left out, never faked at the time: the mockup's Shaded menu (the renderer drew one shading; it followed in wave 3
    layer 9, 3.16.12) and Gizmos checkbox (nothing hid the gizmo); Grid, Bounds and Physics keep the context's flags
    `view.debug_draw` reports (drawn since pre-landing);
  - the stats chip (and the cursor chip), shown only while Info is on since 2026-12-09, off by default (owner;
    `debug_draw_flags::info`): the play session's frame and time while playing or paused, the frames' CPU time (less the
    pacer's sleep, over 30 frames), the scene's sprites and entities (its guids, as the Hierarchy's footer counts them,
    not a script's raw entities); GPU milliseconds and draw calls are data gaps;
  - the cursor chip: the world point under the pointer on the 2D view's plane or the 3D view's ground, while the pointer
    is over the picture; the mockup's zoom is left out (the editor camera has no zoom level);
  - the view-axes disc: balls 14 px, 20 px out, an axis seen end on an 8 px dot, a 1 px `line` edge (High contrast's
    black on black). A ball turns the 3D camera along an axis. The topmost ball takes the click. The dot turns
    to the opposite side. View Options opens from the lower right triangle (9 px legs, corner 2 px inside the
    square, at least a 16 px target). Its overlay fill has a line edge, strong on hover and accent while open.
  - the camera frame is drawn for an orthographic game camera at the project's aspect ratio, or at its window's shape
    with `"fill"` (#329), labelled with its camera's name, "Camera, orthographic 10 units" (`resolve_camera`; its short
    guid when unnamed); a perspective camera's view is a frustum and is not drawn. Since
    2026-12-09 (owner) the label is the camera's name alone;
  - a frame the projection turns is labelled at the left end of its own top edge, a long name cut with an
    ellipsis; a camera whose planes or height make no box (far at or before near) draws no frame;
  - the outermost selected ancestor groups the drawable meshes and sprites in its subtree into one silhouette.
    A loading mesh or sprite can keep a fallback box. Never outline an icon's one-metre pick bounds.
    Instead ring the selected disc (30 px at the default 24 px icon size) just outside its edge in the accent
    at `OVERLINE` width. Keep the ring alone when Icons is off. The box preview uses the same rings.
    Each frame the editor visits up to 1024 selected entities for fallback boxes and draws up to 256 boxes.
  - the overlays claim the picture in order (play banner, disc, stats, cursor; disc, stats, cursor since the banner
    went on 2026-12-09); one that does not fit or meets an earlier one is left out that frame, so the panel never
    scrolls and the wheel stays the camera's;
  - the corner status line (mode, play state, camera, tool) gave way to the mockup's chips: the mode is the 2D button,
    the play state the toolbar and the banner (the play outline instead of the banner since 2026-12-09), the tool and
    space the toolbar; no scene is the picture's empty state;
  - in an edit a gizmo handle of an axis lights in its axis colour 45 % towards white (`gizmo_hover_colour`: Midnight's
    accent is Z's blue, so a hovered X read as Z); the centre handles, and every handle in play, keep the highlight;
  - the panel reads the pointer and keys through `kit/input.h`, so it and `scene_overlays` include no ImGui;
    `scene_picture` hands out its texture (`shown_texture`) for `kit::picture` and the Game view to draw.

- **The inspector on the kit (phase 3b, decided):**
  - the panel begins flush (`panel_shell::set_flush`, no window padding), so its sections fill across it; a row is keyed
    by its JSON pointer and a nested struct or list is a group of rows, a list closed at first ("2 items");
  - each script entry has a section of its own, titled by its class with the namespace as the tag, also while
    the class is not loaded. "Script" stands for an entry whose name is unknown. The class, hash and started flag
    are no rows. The states below say what the title and the note above the rows show;
  - a script section's pin keeps that script's values (`scripts[i].fields`) and its Remove that script alone
    (`component.set`, `component.remove` for the last), its Copy as JSON that script alone (a one-script component): the
    whole script component's pin has no place in the panel;
  - a script opens by a double click on its section's title, and by Open script and Show in folder, first in the
    section's menu; a class no build has loaded is found by its entry's hash, and one no file declares is refused in
    the Console. `property_section::open_requested()` is true only when both clicks were on that header; each folds or unfolds as one alone does, so the section ends as it was. When a
    click folds a section at the end of a scrolled grid, the grid keeps the room below it for ImGui's double-click time,
    so the second click meets the same header (2026-12-26, #422);
  - left out (3.16.11): the Layer slot, the prefab banner's Open and Revert (no command) and its override count, and
    the header checkbox (no component has an enabled state); the stock path and parent lines go (the Hierarchy's). The
    layer came on 2026-12-09 as the Entity section's Layer row (3.16.3);
  - section icons only where the kit has a glyph (transform, sprite, script, camera); the Entity pin is the mockup's
    Entity button, plain with the outline pin while nothing keeps the whole entity, persist-toned while something does.
    Since 2026-12-09 (owner) it is the pin icon alone, shown in play only;
  - a field's row shows its own change dot against the snapshot of play.start, and the persisted mark while a pin keeps
    the value (its own or a wider one); a partly pinned value shows on its pin alone;
  - Add component opens a kit popup menu, not a popup list: a live search field (`search_field_props::live`) narrows
    its rows (each type's title, in the titles' order) as typed, by title. Since 2026-12-27 (owner) no row shows the
    type's registered name, except where a game's own types share one title: there it is the row's muted detail;
  - a flags enumeration is a checkbox per flag on the row's value lines, a transform its position, rotation and scale
    on three lines, a matrix four; a typed infinity is never written (a bounded float takes its limit instead);
  - several selected: the note names the one shown, the primary ("showing the one selected last"; it said "the first");
  - an edit left open as another entity is selected never lands on it (code sweep F525): the fields' ids are the
    entity's own (`property_walk::valueScope`), and the name field renames the entity its edit began on;
  - a pin without a label is named "Persist <label>"; a read-only swatch shows its value as a chip
    `READ_ONLY_SWATCH_INSET` inside a clear frame; an open button in a tone (the Persist pill, until 2026-12-09) keeps
    the tone's own colour for its edge, doubled by a ring outside it, never the accent (the v8 images);
  - a pinned list row also hands its pin to the inspector (`toolbar_panel::take_reveal_request`,
    `inspector_panel::reveal_pin`): a script's values pin goes to its section's header, an agent's pin of a part of a
    value ("transform.position.x") to the row of that value. Since 2026-12-09 a Persist panel row hands it
    (`persist_panel::take_go_to_request`, which the workspace passes to `reveal_pin`), and a pin of the entity's
    settings goes to the Entity section (3.16.11).

**Script sections and Missing Script (amended 2026-12-26, #424).** The first matching row decides
(`engine::script_section_status`, 04_editor.md 3.2). Only a missing class has the icon `asset.problem`, the title
**Missing Script** and its full class name as the tag. A compilation error in the script's own file marks
the header and puts a full-width **Open Script** button underneath. Hover over the header for the reason.

| State, in priority order | Note or actions | Tooltip |
|---|---|---|
| Missing | **Locate** and **Remove** | No script in assets/ declares Game.Swing. |
| No .NET runtime | Scripts can't run: / no .NET found | Install the .NET 10 SDK and start Conjure again. |
| Compiling | Compiling scripts... | |
| Error in this file | **Open Script** | Script failed to compile. The tooltip includes the first error in this file. |
| Error elsewhere and the class is not loaded, or no script declares it | Not compiled: / Door.cs has an error, or The build failed. | The note and the first error |
| Source left out | Left out by Game.csproj, or In a bin or obj folder: / not compiled, or The name must end in .cs | File path |
| Compiled but unusable | Can't be used as a script | Swing.cs was compiled, but Game.Swing must derive from ScriptBehaviour, not be abstract or generic, and have a public constructor without parameters. |
| Not loaded for another reason | Not compiled yet | Use Assets > Compile scripts. |
| Loaded and its file changed | Changed since it / was compiled | Swing.cs changed. |
| Loaded, without an instance in Play | Not running. / Only its own values are listed. | The same text |
| Loaded | | |

`script_build::class_info` finds the fields in the registry, then in `classes.json`, so a class that is not loaded can
still list them, and its `[HideInInspector]` fields stay hidden. A missing section folds under a key of its own, so a
section that was folded before the loss opens with its buttons. The buttons share one row. The stored values follow
below them, disabled. Open script and Show in folder are disabled in its menu. During Play so are both buttons and the
menu's Remove, and the buttons say **Stop the game first**. On a prefab instance they say **Changes this scene. Use
Apply to change the prefab.** `property_section_props::keepTitle` cuts the tag before the title, which gets at least
half of their space, and `hint` is the tooltip of both.

- **Integration of phase 3b (decided):**
  - the inspector draws the components an entity was given first, then its own (name, guid, parent, disabled, prefab
    markers), which the entity block, the banner and the Hierarchy show: they keep their sections, edits and pins;
  - a flush body starts under the 1 px line the chrome paints below a tab bar or header, so the line never hides its
    first row; the Scene view is also fixed (`panel_shell::set_scrollable(false)`: no scrollbar, the wheel the camera's);
  - overlay cards (stats, cursor) carry a 1 px `line` edge: their fill alone lay 0 to 2.7 in CIEDE2000 from some
    backdrops (High contrast's black on black, the v8 images);
  - a recent project's folder is its menu row's detail (`menu_item_props::detail`, the shortcut's column), muted at rest
    and hovered, never a faint hint; the Widget gallery's cursor chip drops its zoom, as the Scene view does;
  - the fallback box reads `pick_bounds` for the selected entity;
  - the include rule follows a repository header named like ImGui's (`conjure/renderer/imgui_renderer.h`) as any other,
    so `scene_picture`, which includes no ImGui, joins it;
  - the structural references are `tests/editor/data/kit_mockup/layout_<theme>.json` (version 1, 68 entries from 3.16.3,
    the mockup's tabs open); a size 3.16.3 leaves to the text (a tab's width) is not compared. Since 2026-12-09 they
    are `tests/editor/data/kit_layout/layout_<theme>.json`, version 2, captured from the approved editor (3.16.10
    item 5).

- **The data gaps filled (phase 4a, decided):**
  - a console line carries the time it was logged: the time column shows it local (`core::format_log_time`), and
    `console.read` entries and the `log` event add `timeMs` (UTC milliseconds);
  - the console's log area is the panel, as the owner's render shows, not 3.16.3's `sunken` (the kit's LOG list fill);
  - the Persist table has the mockup's five columns: the edit reads before (faint), an arrow and now (persist), a whole
    component or entity, which has no short form, its note alone;
  - Changed by is the latest command's origin (inspector, gizmo drag, editor, AI client; `play_edit_log`) while the value
    holds what it left, else "game", not the task's "script": the running game's systems move values too;
  - the Layer slot is a compact ghost dropdown of all 32 layers (by name, else index), so the guid's line is 22 px, not
    16; it writes through `component.set` or `component.add`, so undo removes a layer component it added. Since
    2026-12-09 (owner) the guid's line is gone: the layer is the Entity section's Layer row, an enum field writing the
    same way, its unnamed layers "Layer N", and the guid its Guid row in Advanced (3.16.3);
  - the prefab banner's path is in `prefab`, not the accent, with the overrides `prefab.revert` drops (the root's name,
    transform and parent are not overrides) muted at its end; Revert and Apply share the row; no Open (no prefab mode);
  - the stats chip's gpu and draw calls are the Scene view's own (`render_stats::views`), gpu only where a GPU timed
    them (never the null device's zeros), and `profiler.frame_stats` reports `gpuMs` null there too;
  - the entity's own sections (name, guid, parent, disabled, layer, prefab markers) are collapsed until opened, and a
    component new in play dots its rows, since an open section's header leaves its dot to them. Since 2026-12-09 they
    are no sections: the entity block and the Entity section show them (the parent link, prefab instance and prefab
    link as groups in Advanced, without pins), and the Entity section's header pin keeps the entity's settings.

- **History, AI Session, Project settings, Game and Assets on the kit, and the layout follow-ups (phase 4a, decided):**
  - History: a row's click (or Enter) steps the stack to it, one `history.undo` or `history.redo` with a count; its
    detail is its client ("Editor", "Agent N", "Client N"); the footer counts entries and KiB, "Frozen while playing";
  - AI Session: the transcript is the console's LOG list, each line's kind in the category column and its level read
    from it (ERROR a failed response; WARN a warning event, a failed send; a log event's own); the server's state in
    the footer;
  - Project settings: a property grid, Project first, the file's keys as labels, read-only members as muted text, a
    refused edit's error under its row, a number's drag sent once at its end;
  - Game: flush and never scrolls; its messages are an empty state over the picture, which stays its input surface;
  - Assets: a table (Path 1fr in MONO, Type 180, Status 110 muted), live filter and import fields (Import disabled while
    empty), empty states for none and no match, "Copy UUID", Delete in the error tone, the dialog "Delete open scene";
  - the Hierarchy's filter field is 28 px, the mockup's 26 px box with its border (other fields keep 26 and 22), 8 below
    the header and 6 above the tree, with no rule; a pin's hint says what Stop keeps (whole, with children, N pinned;
    since 2026-12-09 the marker hints of phase 3b's hierarchy ruling, above);
  - a selection that exists when the Hierarchy first draws is scrolled to (the structural test compares the tree at its
    top), and Reset layout brings each region's first panel forward, the focus moving with it in its node.

- **The phase 4a widgets and the phase 3b images (decided):**
  - tree rows span the view (x 4 to 258 in the Hierarchy) under an overlay scrollbar (`view_scrollbar::OVERLAY`): no
    gutter, the grab painted over the rows;
  - a drop inside the selected row draws its outline inset by its own width, so it reads on the selected fill in every
    theme (High contrast's too);
  - the row or grid tile being dragged keeps its rest look while carried, never the held step's dark fill;
  - the dashed look (Add component) is unfilled: clear at rest, the ghost's steps under the pointer and pressed;
  - an open section's header shows no change dot and a PARTIAL pin plain (the mockup's): its rows show theirs (the dot
    stays when no row shows one, review fix); collapsed, the header repeats both; PINNED and COVERED show either way;
  - on a reveal's band the lit row's label takes `text` (7.8:1 or more; `muted` fell to 4.4:1) and its pin's outline
    `muted` (`pin_toggle_props::highlighted`; `faint` fell to 2.4:1, under a graphic's 3:1);
  - a prefab banner is at least 28 px at 100 % (`banner_height`), its spans centred; a play banner keeps its spans';
  - a rect as corner and size (the mockup's UV rect) takes `vector_tags::RECT`: X and Y on the axes' colours, W and H
    muted; a value stored as two corners (a sprite's `uvRect`) shows W and H only once converted to its size;
  - the colour picker (`colour_picker.h`) is four channel fields wide (266 px at 100 %): a 150 px area, 12 px hue and
    alpha strips, before and now chips beside the hex field, the channels under it; HDR keeps the intensity apart;
  - the swatch's popup is that picker: live writes, one undo step per edit, Escape puts back the colour it opened on, a
    click outside keeps the edit; the alpha checkerboard is fixed greys (#cccccc, #999999, 4 px), not tokens;
  - gradient stops: a click on the bar adds a stop sampled there, a handle drags between its neighbours (arrows 0.01,
    Shift 0.1), Delete removes down to two; the selected stop's swatch, position and remove sit under the bar;
  - a grid tile is 84 x 100 at 100 % (a 72 px thumbnail, else a 32 px type icon, over a 76 px caption); with bands it is
    4 px taller, with notes another caption line (since 2026-12-23, #183); the columns fit the width less the scrollbar,
    and a tile with a payload drags it (`GRID_DRAG_PAYLOAD`);
  - progress is a row: a sunken track, the accent part done and an optional muted label right; indeterminate, a 30 %
    segment sweeps it every 1.2 s;
  - the sparkline is an 80 px sunken box whose accent line is drawn segment by segment (ImGui's mitred joins drew a
    spike past its value), the hovered sample's value in a tooltip;
  - the field being edited keeps its code ligatures but the run holding the caret, drawn in its own characters; the kit
    draws the caret too, by ImGui's blink and geometry (ImGui draws it in the text colour, clear there).

- **Integration of phase 4a (decided):**
  - a selectable table row is activated by a double click or Enter on the keyboard's row, also after a click
    (`table_row::activated`), and with `dragSource` drags its payload out, at rest while carried;
  - `kit::leave_input_to_engine` gives the next frame's mouse and keyboard to the engine (the Game view while playing);
  - a log line's level and category hold at least 5 and 9 code cells ("ERROR", "scripting"): the font's snapped
    advance cut "scripting" at 125 % and 150 %;
  - the Profiler's plot is the kit's sparkline, the Export dialog's bar its progress, and the Theme editor's colours
    and gradients its swatch, picker and stop editor, until those panels migrate (phase 4b);
  - the inspector shows a sprite's `uvRect` (two corners) as its corner and size, X Y W H, and writes corners back;
  - a banner in the flow is as wide as its line, never its spans: spans past it are cut, the trailing ones kept whole
    first (the prefab banner's override count ran out of the banner at 150 %).

- **Review fixes of phase 4a (decided):**
  - a gradient handle's press only selects; a drag past ImGui's threshold moves the stop by the pointer's travel; stops
    at one place part towards the drag's side; the selected handle is drawn on top; Insert adds a stop halfway on;
  - a colour swatch drags its colour onto another and its menu copies and pastes the hex (the stock field's drag and
    drop and Copy as, which the Theme editor had); a translucent colour's checkerboard is cut to its rounded corners;
  - History leads with a Start row (no entry applied), and an entry's maker is told as it is pushed (`undo_source`);
  - the AI Session's request takes any length (`text_field_props::unbounded`), and a line's menu copies it whole;
  - Assets: Type and Status resize; a scene opens behind the workspace's unsaved-changes prompt; rows are not dragged
    (no drop target yet; dragged since 2026-12-25, below); "Close and delete" takes no Enter
    (`dialog_buttons::destructive`);
  - asset drags (2026-12-25, #275): the Assets table and grid both set `dragSource`, with the asset's uuid as payload
    and its name on the chip; a folder has no payload. `kit::dragged_tile` reads either. A target takes the drop in the
    frame of `kit::mouse_released`, when the payload is still there, and only where `kit::window_takes_drop` holds, so
    no popup or dialog is dropped through. The Scene view outlines its picture in `DROP_LINE`, `OVERLINE` wide and inset
    by as much. The Hierarchy shows the tree's own markers through `tree_view::preview_drop`: the outline of the row
    that becomes the parent, or the line at the end for a root; without rows it outlines the empty area. The feedback
    says where, not whether: an asset that cannot be placed gets its reason in the Console on release;
  - a drop into an asset slot (2026-12-26, #417): an asset dragged from the Assets panel lands anywhere on the slot,
    picture or name, as one edit and one undo step of its own, and the keyboard comes along, so Del never means the
    file that was dropped. Here the feedback says whether as well, because a field takes one type of asset and the
    caller knows it (`core::reflect::field_info::assetType`): over an asset it takes, the slot is outlined in
    `DROP_LINE` (`asset_slot_props::takesDrop`); over another there is no outline, and the dragged name says why not on
    a line below it ("Clip takes a sound file", `asset_slot_props::refusal`). The Scene view and the Hierarchy keep
    the rule above. A read-only or disabled slot takes nothing and says nothing;
  - a model on a mesh slot (2026-12-26, #431) was refused ("Mesh takes one mesh, not a whole model"), and a model's
    meshes have no tiles to drag. A model with one mesh now fills the slot with it. One with several opens a list of
    their names at the pointer (`popup_list`), and the one chosen is the edit, one undo step; Escape or a click
    elsewhere leaves the slot as it was. One without a mesh, or whose import failed, is refused: "No mesh was found in
    this model". The list shows the meshes as the file has them, in its order, a repeated name with a number
    ("Wheel (2)"); a piece an importer cuts from a mesh (a sub path below the mesh's own, "mesh/0/part/1", #373) is
    left out, since a person means the whole;
  - an asset slot's icon (2026-12-26, #417): its square was empty, since no preview colour was ever given. It holds the
    icon the asset's tile has, at `ASSET_SLOT_ICON` (16 px, a third of the 48 the icons are drawn on, so their edges
    stay sharp): `strong` for an asset, `faint` for the kind an empty slot takes. A clip shows the sound icon until it
    is known to be music, as its tile does. An asset that no record knows, whose file is gone, or whose path another
    asset's file has now shows `asset.problem` and its name in `warning` (`asset_slot_props::missing`), and the tooltip
    over the slot says "The file of this asset is gone or was replaced. Choose the asset again."
    (`property_row_props::valuesHint`; the label keeps the property's help);
  - an empty state's line wraps into centred lines in a narrow area (the Game view's hint at 300 px);
  - the prefab banner counts again once a revision held a frame, at most every 15 simulated frames in play, and for a
    new asset version; a view's GPU time is shown only when every one of its passes was timed.

- **The phase 4a images' panel follow-ups and two small features (phase 4b, decided; the owner may overrule):**
  - History opens scrolled to the entry the stack is at and follows the stack (an edit, an undo, Stop's entry), as the
    Hierarchy's reveal; while play freezes it the rows keep their rest look (4.5:1 or more), a click sends nothing, and
    the footer and the row's tooltip say "Frozen while playing" (4a drew every row disabled, 3.36 to 3.57:1);
  - a count reads as people read it, "1 agent, 2 connections", "1 undo command" (`display::noun_for`), never "(s)";
  - Project settings: rows and sections in sentence words (`display::field_title`: "Max fixed steps per frame"), the
    row's tooltip naming the member ("time.max_fixed_steps_per_frame in project.json", until #328, below); a unit symbol
    in a member's name keeps its case ("Fixed Hz": `display::UNIT_SYMBOLS`, Hz, kHz, MHz and GHz); a label its slot
    would cut wrapped between words onto lines of its own until 2026-12-25 (#399, below: one line, whole under the
    pointer), and the row's tooltip named the member alone until the same day (#328, below: what the setting does); the
    apply note and a refused edit's error wrap into whole lines; an empty section or list says "None" (Layers said
    "(none)", Extensions nothing);
  - Assets: Type and Status as names ("Material", "Audio clip", "Missing source"), not ids;
  - a colour swatch is HDR (no hex, unclamped) only where its field's limits reach past 0 to 1 or its value already does;
  - the 2D view's cursor chip ends in its zoom, muted ("zoom 100%"; none in 3D): 100 % is
    `editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT` (10), which `view.set_mode 2d` now sets (it kept the last height);
    `view.get_camera`, `view.mode` and `view.set_mode` report `zoom` in percent, null in 3D;
  - Gizmos is the options strip's fourth flag, after Physics: `view.debug_draw`'s `gizmos` (on by default); off, the
    transform gizmo (a drag in progress ends with its transaction) and the game camera's frame are not drawn, the
    selection outline is. The Shaded menu followed in wave 3 layer 9 (3.16.12). Since 2026-12-09 it is an icon toggle
    (`view.gizmos`), and Info, the fifth, follows it;

- **Module records, COMPAT and the include rule (phase 4b, decided):**
  - the kit-only rule covers every C++ source under `engine/include/conjure/editor/`, `engine/src/editor/` and
    `editor/`; `kit_only_exceptions` (a file, or a folder ending in '/', each with its reason) replaces the migration's
    `kit_only` list, and an exception whose files no longer reach ImGui is reported, so the list only shrinks;
  - a kit panel is registered as "<module>.<name>"; `kit_drawer_desc` also carries `userData`, and its draw returns
    whether the value changed, as the property drawers' do; one module at a time draws a type;
  - COMPAT's INFO is logged at each attach of a module with legacy panels; every module panel's stock items (kit ones
    too) are counted around its draw and reported by `module.list` (`panels[].stockItems`) until a Modules panel exists;
  - the editor layer adds the loaded modules' icons to its kit's registry, made again whenever a module comes or goes;
    a refused icon is left out with a WARN.

- **The Profiler, the Theme editor and the kit follow-ups (phase 4b, decided; the owner may overrule):**
  - the Profiler is a tool row (Pause) over a property grid: Frame (the sparkline, then Time, Average over 60 frames,
    Fixed steps, Jobs, Dropped time), Phases (each system phase in sentence case, Submit, Pacer sleep) and World;
  - the Theme editor is one column: the tool row (Set active, Edit for a user theme, Duplicate, Delete in the error
    tone; Save, the accent fill while unsaved, and Discard only while there is a copy), the list as a tree (built-in and
    active muted, "cannot be applied" in the error tone, its problems in the tooltip), then a property grid: Theme (the
    last action, the copy's state, the problems, Name, File), Files, Colours (the file's keys), Chrome (a group per
    fill), Fonts, Metrics;
  - a problem marks its field INVALID (it turned the label to `error`); a read-only entry's sections still open and
    close, only its fields are disabled; the path fields stay editable where their button is not; Delete asks in a kit
    dialog that is destructive (Enter does not delete);
  - vector components are a 15 px tag and a 48 px field, 5 apart (`AXIS_TAG_WIDTH` 15, `GAP_VECTOR`), as the owner's
    render; the picker's channels too, so it is 267 px wide (was 266). Since 2026-12-09 (owner) they abut
    (`GAP_VECTOR` 0) and the picker is 252 px wide, and since 2026-12-27 they lie 4 px apart and it is 264 px wide
    ("Fields and controls", above);
  - a flush panel's body scrolls under an overlay scrollbar, as the tree does: the inspector's rows keep 3.16.3's 198 px
    values slot while it scrolls (the gutter left 192, too narrow for "-1.25"); 219 px since the pin slot went,
    2026-12-09, and 211 since #419;
  - a float colour is HDR only where its field allows (`colour_swatch_props::hdr` false by default); an HDR colour's
    swatch, chips and alpha strip show it divided by its intensity (`shown_hdr_colour`), never each channel clamped;
  - the picker's area handle travels the area inset by its radius, so it stays inside at value 1; a grid's area below
    its tiles ends at the view's bottom (no blank tile row to scroll by); a drag's chip is opaque (ImGui drew it at 60 %).

- **Integration of phase 4b (decided):**
  - a property grid's label slot may be wider than 78 px (`property_grid_props::labelWidth`): Project settings' is its
    widest label, at most what leaves the values 190 px (`kit::property_label_room`; 198 before #419; review: 45 % of
    the panel cut gravity's "-9.81" at the 340 px dock), so its sentence-word labels show whole;
  - a text field's placeholder may take a role of its own (`text_field_props::placeholderRole`): the Assets import
    field's path is MONO, its placeholder a BODY sentence as the filter's;
  - the command labels History shows count as people read them too ("Set 1 value", "Create 1 entity");
  - a module's drawer draws a struct of its type (a member or a list's element) as one row; a read-only row's edits are
    dropped; the Widget gallery's cursor chip shows the 2D zoom, as the Scene view does;
  - the `support::` look helpers are gone (`ui_support.h`): `ui_common.h` and `ui_forms.h` hold the panels' ImGui-free
    helpers, and `frame_is_open` is the kit's (`kit/input.h`).

- **Phase 4b review fixes (decided; the owner may overrule):**
  - the global stock style is the canary in Debug builds and tests (`kit::DEFAULT_STOCK_STYLE`), COMPAT in Release; the
    reverse pass found five PRIMITIVE colours nothing reads, now HIDDEN: `TitleBgCollapsed`, both tab overlines,
    `DockingEmptyBg` (the central node passes through) and `NavWindowingDimBg` (Ctrl+Tab is off);
  - a property row's or group's label its slot cuts read whole in its tooltip when it had no hint (`kit::cuts_text`),
    until 2026-12-25 (#399, below); the Profiler's slot is its widest label up to `property_label_room`, as Project settings';
  - Theme editor: its list ends `PAD_CONTROL` short of the body's right edge, off the body's overlay scrollbar; its
    Theme section's lines wrap (`support::section_note`, a cut word whole in a tooltip, Project settings' notes too);
  - Theme editor: a typed number counts once it commits a new value; a problem marks the field it is about (the stop
    editor's bar edge in error, `gradient_stops_props::marks`), never the fill's kind;
  - a float swatch's picker keeps the HDR choice it opened with; an HDR colour's hex (drag chip, Copy hex) spells its
    hue, and a drop on a swatch that is not HDR divides it by its intensity rather than clamping each channel;
  - History: a frozen row's tooltip counts its entry, then says it is frozen; the list follows `undo_stack::revision`
    (an edit at the depth cap too);
  - an orthographic height is held to 0.01 to 10^7 (zoom, frame, `view.set_camera`), so the 2D zoom stays finite;
  - module records: a panel's registry name or an icon's name another attached module has is refused at load, and a kit
    panel name may not hold a line break, '=' or "##";
  - the workspace's ImGui calls (dockspace, focus, the layout's dirty flag) live in `editor_workspace_layout.cpp`, so
    `editor_workspace.cpp` and `.h` are covered by the kit-only rule; `selection_colours_of`, `fill_theme_rect` and
    `draw_play_border` are deleted (the kit's `paint_theme_fill` and `picture` draw fills and the play border).

- **Phase 5 budgets and catalogue (decided):**
  - the vertex budget's "today" is the kit's own default layout when the gate was set (14,930 vertices, Development):
    the stock UI it meant no longer exists, so `bench_editor` fails above 1.3 times that. The number follows the
    approved look, as the reference pictures do: 19,628 since the redrawn icons and the components' checkboxes;
  - the hierarchy's "under 0.15 ms at any entity count" is its steady frame; a frame that rebuilds the tree walks every
    entity and is reported as a phase (`REBUILD` of `editor.hierarchy_frame_100k`), not gated. A row's checks of what
    a frame drew hold for every measured frame, not the warm-up's (`bench_context::is_timing`);
  - the catalogue describes a container without a props struct by its constructor's arguments, and a record prop
    (`row_marks`, an anchor, a slot) as one RECORD value, not member by member;
  - an argument without a C++ default is REQUIRED (its default ""); the key, the optional placement rectangle and the
    parent a part is placed in are not props; `menu_separator` and `show_tooltip` are widgets of their own. The test
    reads the widget headers: every entry point is a description or a named helper, every list of names its
    enumeration's, every argument its signature's;
  - the Widget gallery is drawn from the catalogue: each section names the catalogued widgets it shows, every one in
    one section but the frames it is drawn in or around (`panel_shell`, `menu_bar`, `viewport_bar`, `screen`), and a
    section's title shows their names and summaries in its tooltip (no chrome at rest).

- **Phase 5 goldens and conformance (decided; the owner may overrule):**
  - kit goldens are lossless JPEG XL, the repository's image standard, tagged sRGB
    (`tests/editor/data/kit_golden/<name>/<variant>.jxl`), in an ordinary folder outside git LFS until the owner chooses
    LFS. They are read with the renderer's decoder and written by update mode at effort 7
    (`kit_test::REFERENCE_EFFORT`), so the cases that compare them compile with the renderer only, and
    `editor.kit_labels` is registered with it. (On the branch they were PNG, since it forked before main pinned libjxl;
    at the landing they became JPEG XL, and the compact PNG storage, `kit_triptych.py --compact-references` with its
    CTest entry `kit.goldens_compact`, was removed.) The failure images, `actual.png` and `diff.png`, stay PNG so any
    viewer opens them. They need no GPU, so pull-request CI runs them (label `kit_visual`, which the nightly GPU jobs'
    `-L golden` cannot match) on its Windows legs, since their references were made with MSVC; not nightly. A gallery
    section is cropped to its content;
  - their limits are the kit's, not D11's GPU limits: 3/255 a channel, at most 64 pixels past it, none in an
    8-connected cluster above 8 pixels, a mean error over the colour channels of 0.25 at most (soft_raster gives the
    same bytes each run; D11 passed four missing 16 px icons). Update mode rewrites a reference whose pixels differ at
    all (`bin/conjure_editor_tests -tc="*[kit_visual]*" --conjure-update-golden`, no other step), and a layout run
    leaves its render beside its text mask, the pair the triptych uses. The `[kit_visual]` mockup case also leaves the
    owner's six renders (`docs/assets/editor_mockup/<theme>.jxl`) decoded as `kit_golden/mockup/<theme>.png` in the
    test output, and `kit_triptych.py --build-dir` reads them from there: the tool reads PNG alone, no longer a
    committed reference, no longer decodes WebP through Windows Imaging Component, and no longer reports a render
    that differs from the committed reference (the golden run that left the render compared it). Since 2026-12-09 a
    layout run leaves its masked `render.png` and the unmasked `review.png` instead, and the text mask, the mockup case
    and `tools/kit_triptych.py` with its test are retired (3.16.10 item 5); update mode runs only on a build the owner
    approved (3.16.12);
  - the fixture's console holds its six lines alone: the .NET runtime's warnings on play.start depended on the build;
  - the conformance suite is tagged `[kit_conformance]` in its cases' names, not matched by a pattern;
  - a golden masks with a fixed hatch what differs between runs or builds: each console line's local time, the status
    bar right of its pins segment (the build's configuration, the frame rate) and the stats chip's CPU time. Since
    2026-12-09 the status bar's mask runs from its first trailing segment (build, backend and GPU) to its right end,
    and the stats chip's CPU line is masked only where the chip is drawn (Info is off in the fixture);
  - the layout golden shows the views at rest, as the mockup does: the Hierarchy's overlay scrollbar, which the
    fixture's scroll to the tree's top shows, lingers and fades out first.

- **Phase 5 v11 images and state polish (decided; the owner may overrule):**
  - a panel first opened floating takes a usable size, centred and held to the work area (`kit::first_floating_place`;
    `panel_shell::set_floating_size`: the Theme editor 560 by 700, the Widget gallery 1000 by 720); ImGui gave 234 x 67;
  - a floating dock node has a popup's frame, a 1 px `POPUP_LINE` edge over its windows and a `SHADE` shadow outside
    it, so it stands apart from the docked panels (High contrast's was black on black);
  - an overlay scrollbar keeps `WindowBorderHoverPadding` clear of its root window's right edge (a splitter or a
    floating border took the pointer there) and ends above a resize grip of its root or of its floating dock node (the
    grip took its lowest 8 px), and takes it over its whole strip; hidden at rest, it shows while the
    pointer is over its view or the view scrolls, then lingers and fades (`OVERLAY_SCROLLBAR_LINGER`, `_FADE`);
  - a swatch's picker popup takes the picker's width, not a wide swatch's (`popup_menu_props::openerWidth`, kept by a
    dropdown's menu); an HDR picker shows its intensity in the hex's place ("Intensity 1 → 2.4" while it reads
    otherwise);
  - a gradient stop's handle edge is `muted` (3:1 on the panel; `controlLine` lost a dark stop), the selected one's the
    accent, `OVERLINE` thick outside the handle around a ring of panel inside it, so a stop the accent's colour is still
    marked and keeps a handle's 8 x 8 px of colour (drawn inside, the mark left 4 x 4); it touches the bar's edge;
  - Theme editor: the label slot is its widest label, as the Profiler's; a fill's rows read Kind, Colour, Angle, Centre,
    Stops; one line says what is edited (an action's message no longer repeats it); "Built-in, read-only" and "Not
    saved yet" are BODY sentences, a file name MONO; the path fields' placeholders are BODY;
  - a number's unit follows it after a space ("4 px", "zoom 100 %"), a degree sign joined ("90°"): the house style;
  - a grid right under a rule (the Profiler's tool row) leaves out its first section's rule
    (`property_grid_props::firstRule`); an undone History row's detail dims with its label;
  - History's Clear is disabled while play freezes the undo stack, and `history.clear` is refused then
    (`WRONG_PLAY_STATE`), as undo and redo are: play.stop pushes what the session kept onto the stack it froze;
  - Project settings: a boolean reads Yes or No, a choice or id its display name ("Auto", "Null device"), and an empty
    section one row, the same way in every section;
  - a grid view's tile rows are `GAP_ROW` apart, the last too; an overlay chip (the cursor chip) is opaque, a card keeps
    the theme's overlay alpha, as the view-axes disc does;
  - state looks, S1 kept: a framed control's held fill goes on until it lies `MIN_HELD_STEP` from panel and head (a
    press landed on the panel's colour), past its hovered fill towards the ink where it lies at the pole away from it (a
    white control under black text); a ghost's is the least press `MIN_STATE_STEP` off every surface it sits on, so
    High contrast's shows; the accent fill moves along the accent's CIELAB lightness at its hue and chroma, hovered
    `ACCENT_HOVERED_STEP` (5) and held `ACCENT_HELD_STEP` (6) from rest (a mix towards black rested 18 to 36 from the
    accent: Autumn's brown, Deep Ocean's dull teal); a held step between rest and hovered mixes `HELD_BETWEEN_MIX` (0.7)
    of the way, down to 0.5 where 0.7 lies under `MIN_STATE_STEP` from hovered;
  - an open dropdown shows its chevron turned up, and an open FIELD dropdown takes `GHOST_HOVERED`, told from a closed
    one with the focus; on it and pressed, a placeholder and the mixed dash take `muted` (faint reads on sunken alone).

- **Integration of phase 5 (decided; the owner may overrule):**
  - a number field's text at rest may run into the inner half of its right padding before it is cut: the code font's
    advances, snapped to whole pixels at each raster size, cut the mockup's "-1.25" in a 48 px vector component at
    125, 150 and 200 % (the 150 % goldens read "-1.…").

- **Before landing: the v12 images and the real-window run (decided; the owner may overrule):**
  - the list, table and grid views scroll under the tree's overlay scrollbar, grabbable over its width at a panel's edge
    and hidden at rest (ImGui's own took the pointer in its middle 2 px, inside a splitter's hover padding), a following
    log's own scroll to its new lines no use of it;
  - a floating panel's shadow stays inside its viewport's work area (it darkened the status bar under a panel held to
    the work area's bottom);
  - a sunken box's press (a clear checkbox, a FIELD dropdown) is `SUNKEN_HELD`, sunken moved `MIN_HELD_STEP` from its
    ink (4.06 to 4.27), the pole where nearer (Aurora's black, 3.85), the ghost's press at it (High contrast);
  - Theme editor (the lead's call): colour roles and fills read as sentence words ("Accent soft", "Tab bar", "Line 2"),
    the file key in the row's tooltip ("colours.accentSoft in the theme file");
  - Project settings shows the speed of sound in m/s, the sample rate in Hz, the window's size in px and physics'
    distances in m; the Doppler factor has no unit;
  - a tooltip shows on the pointer, or for the keyboard's focus only after a navigation key put it there and 1 s
    (`KEYBOARD_TOOLTIP_DELAY`), never where a closing popup put the focus or left the pointer resting; a widget that
    shows its own asks `kit::tooltip_due`. Nor does one show while a mouse button is down or the item is held (ImGui's
    active item, by the pointer or by Space or Enter), nor where a press left the pointer resting until it moves (the
    real-window v13 run: a held checkbox showed its tooltip after ImGui's delay);
  - the status bar's pins segment shows only while something is pinned (gone since 2026-12-09); Save scene as's hint
    reads "A path under assets://, saved as a .scene.json file." (true with or without the suffix);
  - `kit_triptych.py` takes a mockup's top by its theme in both modes, and says why a render is too short for it
    (retired with the triptych on 2026-12-09);
  - Grid, Bounds and Physics are the Scene panel's own overlays, painted with the kit, never through the renderer's
    debug draw (F519): no Game view, screenshot (the editor camera's too) or game shows them. They stack in the options
    strip's order: the Grid under the scene, then the bounds, then the colliders over them, so a collider as large as
    its entity's bounds (a box collider on a sprite of its size) still shows where the two lines meet (the real-window
    v13 run: the bounds were drawn last and hid it);
  - the grid lies behind the scene (a scene that fills the picture covers it): 2D on the XY plane, its step the least
    power of ten 12 px across, faded in to 36 px, every tenth line `gridMajor`; 3D on the ground, fading from 1.25 to 4
    times the target's distance from the eye, the finer lines within 50 cells; an orthographic 3D view fades from the
    eye a 60 degree perspective one showing its height would have (its zoom never moves its own eye);
  - Bounds draws the bounds a click picks by, muted, a selected entity's in the accent; Physics draws each body as the
    physics world builds it (`physics::plan_collider_body`: its kept colliders, its scale only where they carry it, a
    trigger's dashed only when all are, a convex collider's hull) and a character as its capsule, in `script` (no role
    names physics), a trigger's dashes running on around its outline;
  - Bounds and Physics hand over only shapes their view may show, at most 16384 entities and 16384 lines a frame; while
    either leaves shapes out the stats chip says so ("some bounds left out"), never silently. Since 2026-12-09 it says
    so with Info off too, that line then alone on the chip;
  - the camera frame's label goes above the frame, else inside it, and right of or below an overlay it would meet (the
    real window's wider stats chip covered it), moved left at the picture's right edge; while playing, the marks end
    inside the play border;
  - the fixture frames the board at 100 % (`view.focus`, then `view.set_mode 2d`), as the mockup reads (it read 80 %).

- **Facts recorded after the real-window v13 run (no ruling):**
  - a click on an overlay scrollbar's track is ImGui's: the kit's overlay scrollbar is ImGui's `ScrollbarEx` on the
    kit's strip, and `io.ConfigScrollbarScrollByPage` keeps ImGui's default, true, so a click pages towards the
    pointer and Shift+click jumps to it. D28 leaves scrolling behaviour to ImGui and these rulings set nothing else
    for it; a jump on a plain click would be the owner's call.

- **The Shaded menu (2026-12-02, wave 3 layer 9).** The Scene panel's options strip holds the mockup's Shaded menu
  after Orthographic, a dropdown labelled with the view's shading mode, Lit or Ambient occlusion, the two the
  renderer has (`view.set_debug_view`); the label takes the accent tone while the mode is not Lit. The panel draws
  in that mode, and `view.screenshot` takes its own `debugView`. Since 2026-12-09 (owner) it is an icon with its
  chevron, `view.shading` while Lit and `view.shading.occlusion` while Ambient occlusion, in the accent tone then, its
  name ("Shading: Lit", "Shading: Ambient occlusion") its tooltip; the menu's items are unchanged.

- **Property labels are one line (2026-12-25, the owner's ruling, #399).** "text should not wrap. It should be shortened
  with `...` and, on hover, show the whole text". It replaces phase 4b's rule that Project settings wraps its labels, and
  the tooltip that repeated a cut label:
  - a label of a property row or group its slot cuts ends in the ellipsis after the last character that fits, as file
    names, tree rows, tabs and every other text do. Until 2026-12-27 (owner, #488) it ended after its last whole word
    (`kit::text_cut::WORDS`), which gave away room the label had. That cut is left for a revealed label wider than the
    display;
  - while the pointer rests on the slot the whole label shows in place, on the same baseline from the same x, over the
    values, on `POPUP` with a popup's edge and shadow: at once, and gone once the pointer leaves the slot. It never takes
    the pointer, so the field under it is one click away. It reaches past the panel where it needs to and moves left or
    up at the display's edges. Its ink is the label's where that reads on `POPUP` at 4.5:1, else `text`. It does not show
    while a mouse button is down, a popup is open or something is dragged, nor over the field being typed in;
  - where a slot is too narrow for even the ellipsis (deep groups in a narrow column), the pointer reads the label from
    anywhere in the row's label column, its indent and chevron included;
  - the row's own hint is the only tooltip. It shows after its delay, under the revealed label, or above it at the
    display's bottom;
  - sentences wrap as before: notes, errors, dialogs, empty states and tooltips.

- **A property's tooltip says what it does (2026-12-25, #328).** It replaces the tooltip that named the member in
  the project file, and the Inspector's many rows without one:
  - every built-in field, project setting and rendering default has one to three short sentences: what changing it does,
    then its unit, limits and default where they matter, then when it applies. No name of the code or the file. A
    rendering default adds the engine's default, as its row shows it, while the file has no key. A list the panel only
    shows adds how to change it;
  - the texts are one table in the editor (`editor/core/property_help_texts.h`), so no exported game carries them. A
    field of a game's own module shows its tooltip attribute. A script's fields have no text;
  - the exact name is in the row's context menu: "Copy field name" in the Inspector ("cameraData.nearPlane"), "Copy Name
    in Project File" in Project Settings ("window.width"). While the game runs the Inspector's menu also has "Pin
    value" or "Unpin value" with "Alt+click" beside it (#420, 2026-12-26), greyed where a wider pin keeps the value.
    Above them stand "Reset to default", "Copy value" and "Paste value" (#430, below);
  - a right click anywhere on a row or a group right of its status column opens the menu
    (`menu_requested()`), the indent of a nested row included, also while a text is typed, whose edit then ends as at a
    click elsewhere. A value with a menu of its own (a colour swatch) keeps the click, and a drag asks for none.

- **A framed red button is filled (owner, 2026-12-26):** "I'd fill the Remove button a slight red too, it is hard to
  tell if it is disabled or not". Remove on a missing script and Delete in the Theme editor were a red outline on the
  panel, as a disabled button is a dim one:
  - at rest the fill is `ERROR_SOFT`, 24 % of `error` over the pole away from it (`ERROR_SOFT_MIX`; black under a light
    red), pulled back as far as `error` keeps 4.5:1. Hovered and held it takes the tones' two steps. With the error
    colour of most built-ins that is `#3d1a1a`, `#542424` hovered and `#2b1212` held;
  - the edge and the text stay `error`, and the disabled look is the one of every button;
  - rows of a menu and ghost buttons in the tone stay clear at rest, as every row and ghost does, and so does a framed
    button in the warning tone, which the editor has none of.

- **A changed value's label lights up (2026-12-26, #430).** "the property label lights up white when the value changes
  from default". A row's label is `muted` while its value is the default and takes `text` when "Reset to default" would
  change it; a group's, when anything inside it would change. One rule for a component's fields, a script's and the
  Layer. A pinned label keeps `persist`, and a read-only row, one without a known default and the rows of Project
  settings stay `muted`. It is a mark of the row (`row_marks::differs`), so any property grid can use it.

- **A row resets, copies and pastes its value (2026-12-26, #430).** "keyboard/mouse shortcut: hold shift + left click:
  paste; hold shift + right click: copy". In the Inspector, on a row and on a group as a whole:
  - "Reset to default" writes what a new component starts with. A script's field drops the value the object holds, so
    the object follows the code again; while the game runs the code's value is written instead, as a running script
    holds every field. It is greyed while the value equals the default, one the object holds itself included;
  - "Copy value" puts the value on the clipboard as the JSON the commands use, a read-only row's too. "Paste value"
    takes JSON that `component.set` would take for the property, and is greyed otherwise. A script's field takes what
    a script reads as its kind, a whole number only within its range. The clipboard is read when the menu opens and
    when a value is pasted, never while a row is only drawn;
  - Shift + right click copies without the menu and Shift + click pastes, anywhere right of the status column
    (`property_row_props::valueClicks`, `copy_requested()`, `paste_requested()`). In the field being typed in both stay
    the text's. A Shift + drag on a number still scrubs ten times as fast: only a press released in place pastes;
  - each is one undo step, and an edit like a typed one while the game runs;
  - "Show As" on a rotation, Angles or Quaternion ("As angles" and "As quaternion" until 2026-12-27, #499), changes
    what its row shows and takes: degrees, or X Y Z W. A table in `property_drawer.cpp` (`forms_of`) lists the forms of
    a kind, so another kind needs a drawer and an entry. A typed quaternion is stored as its unit one and four zeros are
    refused; during a drag the numbers stand as dragged. The choice holds for that component's field on every entity and
    is kept in the user settings (`valueForms`), never in the scene.

- **A colour's row shows its numbers (owner, 2026-12-27, #481, #499).** A colour was one swatch, so its values could be
  read only in the picker:
  - the row holds a number for each channel, then a square swatch that opens the picker (`colour_field`). A colour
    without transparency has no alpha. A thin line in red, green, blue or grey stands before each number instead of a
    letter, because the order never changes (`vector_tags::CHANNELS`);
  - a number at rest shows at most three decimals and drops those that don't fit, before it drops its unit
    (`number_field_props::rounded`). An edit starts from the whole value;
  - "Show As" in the row's menu shows the colour as RGBA from 0 to 1, RGBA from 0 to 255, HSVA, hex or one integer.
    "Copy As" copies any of the five, and "Paste" reads them all. The choice is kept for the field as a rotation's is;
    Default Inspector Mode on the Inspector page in Preferences holds the one for every other colour (`colourForm`);
  - whatever the form, the value stays the float channels: Escape during a drag puts back the exact ones, and a text
    typed while something else changed the value is refused. Where a colour may be brighter than white, "Show As"
    greys hex and the integer with the reason; "Copy As" still copies both, at the colour's own hue;
  - the Inspector, the material properties and the Theme editor draw the same row (`kit/colour_forms.h`). There the row
    owns the one menu, for its numbers and its swatch; a swatch on its own keeps Copy hex and Paste hex.

- **An asset slot finds and clears its asset (2026-12-28, #487).** A slot took a drop or a typed guid, and nothing in it
  led to the assets that fit:
  - a slot opens a picker with the assets that fit it, found by name or path as they are typed: a list, or a grid of
    pictures for textures and skies. One picker serves the Inspector, the material properties, and Project settings
    (`ui/asset_picker.h`); the kit's slot only reports the press (`asset_slot_actions`);
  - the slot of a texture or a sky shows its picture twice as tall. A click on the name shows the file in the Assets
    panel, and the arrow opens the picker;
  - Clear stands at the end of a slot that holds something, a lost asset included. Choosing and clearing are one undo
    step each;
  - a drop lands anywhere on the slot as before. A guid or a path can still be typed, except where the name is the way
    to the file.

- **One plain prompt (owner, 2026-12-28, #483).** Every question and message had a dialog body of its own, and they
  neither looked nor read alike. Now all of them are one class, `ui::prompt` (`conjure/editor/ui/prompt.h`), above the
  kit in `conjure_editor_ui`:
  - a prompt is a title with an optional icon, then lines, content boxes and fields in the order they are added, then at
    most three buttons. Its caller says what it holds and never how it looks, so there is no special design for a case;
  - the prompts that come again are ready-made (`ui::prompts`): deleting, moving, recovering files, a broken reference,
    and a plain message. A second place that asks the same thing takes the ready-made one;
  - a file of the project is shown by its icon and name, never as a path in a sentence: the path is its tooltip, and a
    click shows it in the Assets panel;
  - Enter presses the main button, except where a step must be taken on purpose (trusting a project) and beside a
    button that destroys something. Such a button is red and never takes Enter. Escape presses the last plain button, or
    the main one where there is none;
  - `editor_workspace::show()` asks a finished question once, one after another. A question that changes while it is up
    is made again every frame by its owner. The [guide](../handbook/editor/editor/guides/widget-kit.md#prompts) has
    both;
  - what a prompt looks like, and the steps of an export, are not settled here: they wait for the owner's approval.

- **A range has a slider (owner, 2026-12-29).** A script value with `[Range]` was a plain number field that stopped at
  its limits, and nothing on it said that it had any:
  - the value stands at the left of its field, and a track beside it runs from the minimum to the maximum
    (`number_field_props::track`, for both limits finite and in order). At rest the knob is small and in accent, as the
    filled part is; hovered or held it is larger and in strong; a disabled one is grey;
  - a press on the track brings the knob there and drags it, and a press on the knob only takes hold of it. The pointer
    stays in sight. Left and Right step the value while the keyboard is on the field. All of it is one undo step per
    drag or key press, and Escape takes a drag back;
  - the rest of the field is what it was: a click on the value types, and a drag from it scrubs;
  - a drag writes no more digits than one pixel tells from the next, and the limits exactly. A value outside the range
    stays as it is until somebody changes it, with the knob at the nearer end;
  - fields of one width start their tracks at the same place, whatever their values. Only a range whose values need more
    than six characters moves its start (0.000382 in a range to 0.001, and 38200000 in one to 100,000,000), so that the
    text is never further than a hundredth of the range from the value. Where a column has no room for the value and
    40 px of track, the plain field stays.
- **A dialog that grows stays on the screen.** It opens centred and keeps its place while it grows, so that nothing moves
  from under the pointer. It is lifted only as far as its foot would leave the work area: the clips of a sprite sheet
  took Apply and Cancel off a screen of 1920 × 1080 pixels at 150 %.

## 3.16.13 Risks

| Risk | Impact | Mitigation |
|---|---|---|
| The tab path fails the spike | stock tab ink, or broken layout restore | path 2 (with the owner's approval), then path 3 (+1.5k lines); decided in phase 0, before phase 2 |
| Fonts missing | the ProggyClean look stays whatever the kit does | pinned downloads in phase 1; a failed fetch fails the configure; the ProggyClean check catches regressions |
| Fira Code's `GSUB` needs lookup types outside the subset | no ligatures | phase 0 lists the types first; the subset grows to what the pinned file uses, or plain text draws with one INFO |
| ImGui stays at 1.91.9b while 1.92 reworks fonts | font roles, private glyphs, spacer glyphs or the patch need rework | the kit isolates ImGui; a version `static_assert` and behaviour tests detect drift (`predict_packing` replays 1.91.9b's builder, and its tests compare it with `Build()`); 1.92 is a separate kit-only task |
| The font atlas at the largest settings | a texture past the GPU's limit is never uploaded and the editor shows no text; at kit scale 6 and rasterizer density 4 the atlas wanted 4096 x 32768 (128 MB as alpha), past the 16384 of D3D12 and many Vulkan GPUs | resolved on 2026-11-18 (3.16.2 as built, 3.16.12): the atlas fits the device's `maxTextureDimension2d`, giving up ligatures, then raster density, then raster scale; a 16384 GPU gets 4096 x 16384 (64 MB as alpha) with MONO's ligatures only |
| Visible deviations from the mockup | the owner sees a difference from what was approved | the rulings of 3.16.12; owner checkpoints in phases 1 and 3 with triptychs; since 2026-12-09 the approved editor is the reference, and the owner approves its Midnight review render (3.16.12) |
| No local render of the mockup | conformance has no oracle | hand-written references from 3.16.3; the owner's renders for review. Resolved on 2026-12-09: the references are captured from the approved editor (3.16.10 item 5) |
| Test churn (334 UI tests), the UI branch busy during migration | slow rounds, conflicts | keys hash like ImGui labels; text still logged; one surface per commit in the 3.16.11 order |
| Immediate-mode layout limits | one hidden first frame for the toolbar's centred cluster | pure layout for declared rows and strips |
| Native widgets bypass the kit | stock look in module panels | callbacks receive `widget_scope` and `painter` only; the stock-item counter reports per module |
| Scope growth | the kit turns into a general UI framework | authoring stays out of the MVP apart from the catalogue; a closed, versioned widget vocabulary |
| No screen-reader accessibility | excludes some users | the frame record is the hook for a later bridge; keyboard navigation is kept |

## 3.16.14 Future goal: text shaping and other languages

Recorded as a goal, not part of the MVP: full OpenType shaping through HarfBuzz, and text in languages beyond Latin-1
(right-to-left and complex scripts, font fallback chains for CJK and others), most likely together with ImGui 1.92's
dynamic atlas, which makes large glyph sets practical. HarfBuzz would be a new pinned dependency and needs the owner's
approval (AGENTS.md rule 9). The kit is built so it can swap in: every text goes through `painter::text`,
`painter::text_in` and `measure_text`, which take a role and a string, so replacing the `calt` replay with HarfBuzz's
glyph ids and advances changes no widget. The `calt` replay retires then.

## 3.16.15 Out of scope for the MVP

- The integrated caption bar (post-MVP platform track, 3.16.11).
- Designer-made widgets, Conjure UI markup and the Widget Designer
  ([`18_editor_ui_authoring.md`](18_editor_ui_authoring.md), a concept, not scheduled); the MVP builds only the
  catalogue they need.
- The move to ImGui 1.92.
- A screen-reader bridge.
- Fira Code's stylistic sets and character variants.
- Per-widget restyling by themes (excluded by 3.15 and 04 section 11).
