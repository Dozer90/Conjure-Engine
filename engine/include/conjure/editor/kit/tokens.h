#pragma once

#include "conjure/editor/theme.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <span>
#include <string_view>

// The widget kit's tokens (docs/design/04b_editor_widget_kit.md 3.16.2): the names widgets draw with instead of
// values. A colour token is a colour role of the theme, one of the derived states (never authored: a hovered fill
// moves towards the side its content lies on and a held fill away from it, each as far as everything drawn on it
// stays readable and visibly apart from the others, the disabled content and edge are dimmed towards the panel, and
// the accent fill is accent darkened or lightened until accentText reads on it, hovered included) or a fixed
// constant (the axis colours, which no theme changes).
// A metric is one of the mockup's sizes in pixels at 100 % (bar heights, control sizes, paddings, gaps and the radii,
// which scale with the theme's metrics.rounding), a type role one of the twelve text styles and a fill token one of the
// chrome fills. make_token_set() resolves all of them for one theme at one scale; nothing here includes ImGui.
//
// TEXT, ERROR and TRANSPARENT are Windows macros, so the text, error and transparent tokens are spelt BODY_TEXT, ERR
// and CLEAR (docs/CONVENTIONS.md 3).

namespace conjure::editor::kit {

    /*-----------------------------------------------------------------------*/
    // Colour tokens

    /// <summary>
    /// Every colour a kit widget may name: the theme's roles, the derived states and the fixed constants.
    /// </summary>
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

    inline constexpr usize COLOUR_TOKEN_COUNT = static_cast<usize>(colour_token::COUNT);

    /// <summary>
    /// The fixed constants (3.16.2), the same in every theme: the axis colours, the text on an axis tag, the letters of
    /// the view-axes widget and the connected dot.
    /// </summary>
    inline constexpr theme_colour AXIS_X_COLOUR = {0xef, 0x5b, 0x4f, 0xff};
    inline constexpr theme_colour AXIS_Y_COLOUR = {0x4f, 0xcf, 0x6a, 0xff};
    inline constexpr theme_colour AXIS_Z_COLOUR = {0x4c, 0x8d, 0xff, 0xff};
    inline constexpr theme_colour AXIS_TEXT_COLOUR = {0x11, 0x13, 0x18, 0xff};
    inline constexpr theme_colour AXIS_WIDGET_TEXT_COLOUR = {0x1a, 0x1c, 0x21, 0xff};
    inline constexpr theme_colour ONLINE_COLOUR = {0x4f, 0xcf, 0x6a, 0xff};

    /// <summary>
    /// The bands of the asset tiles (#183), in the order of the BAND_ tokens: scene, prefab, model, texture, material,
    /// environment, sound, font, UI document, script, any other file. A type has the same colour in every theme, so
    /// it is learnt once. They were searched for distance: any two of them, and any one and Midnight's accent, lie at
    /// least 0.15 apart in OKLab, and 0.08 as someone with red or green blindness sees them. Beside the other ten and
    /// the accent only pale colours keep that, so the script's is a pale green. A theme's token is the colour itself
    /// where it keeps MIN_ICON_CONTRAST on panel and sunken, else moved towards the pole further from sunken until it
    /// does.
    /// </summary>
    inline constexpr std::array<theme_colour, 11> BAND_COLOURS = {{
        {0xdc, 0x18, 0x16, 0xff},
        {0x29, 0xdc, 0xfd, 0xff},
        {0xf2, 0x88, 0x29, 0xff},
        {0x71, 0xda, 0x80, 0xff},
        {0xe5, 0x49, 0xdc, 0xff},
        {0xf9, 0xdb, 0x2b, 0xff},
        {0x8d, 0x53, 0xb1, 0xff},
        {0x80, 0x66, 0x51, 0xff},
        {0xec, 0xb2, 0xcb, 0xff},
        {0xbe, 0xff, 0xdc, 0xff},
        {0x94, 0x99, 0x9d, 0xff},
    }};

    /// <summary>
    /// The contrast an icon keeps on the fill it is drawn on (WCAG 2.1's non-text contrast); text keeps
    /// MIN_TEXT_CONTRAST. A tick, a pin and the Play button's triangle are icons.
    /// </summary>
    inline constexpr f64 MIN_ICON_CONTRAST = 3.0;

    /// <summary>
    /// The state rule every fill family follows (3.16.12, the one state rule): under the pointer a fill moves towards
    /// the side its content lies on, its ink (lighter under a light text, darker under a dark one), and held it moves
    /// the other way, away from the ink, so a press reads as pressed and the content's contrast rises. Each step goes
    /// only as far as everything drawn on the fill keeps its contrast (the content guarantee): a control's text, its
    /// muted detail and the Play button's icon on GHOST_HOVERED, CONTROL_HOVERED and CONTROL_HELD, text on ROW_HOVERED,
    /// accentText on the selected steps. The hovered mixes go towards a partner that lies on the ink's side: control
    /// towards accentSoft, a control that is on (accentSoft) towards accent. GHOST_HOVERED (control a quarter as far)
    /// and ROW_HOVERED (panel towards accentSoft) take their mix as far as their content reads, without the rule's
    /// check of direction and step, which only the built-in themes' tests hold. The held mix is how far towards the
    /// pole away from the ink a fill goes: black under a light ink. CONTROL_HELD then goes on that way until it lies
    /// MIN_HELD_STEP from panel and head, the surfaces a framed control sits on, so a pressed button does not take the
    /// panel's colour; a control at that pole (white under black text) goes past its hovered fill towards the ink
    /// instead. Only where no fill either way keeps its contents' contrast that far does it keep its held step. A
    /// ghost, clear at rest, takes GHOST_HELD, one fill for every surface it sits on (panel, head, sunken and POPUP):
    /// the least press there, the fill nearest the ink of the first ones on each surface's line to
    /// that pole which lie MIN_STATE_STEP further from the ink than GHOST_HOVERED and than every surface (a surface at
    /// the pole: MIN_STATE_STEP from it), and MIN_HELD_STEP from panel, where most ghosts are pressed. Where none does
    /// (High contrast's black surfaces), it is the first of the surfaces' held steps (CONTROL_HELD_MIX, the surface
    /// nearest that pole first), then of their steps between them and GHOST_HOVERED, that lies further from the ink
    /// than GHOST_HOVERED and, on each surface, either away from the ink or between it and GHOST_HOVERED,
    /// MIN_STATE_STEP from both: a surface at the pole takes the between step. Where none does (a user theme's hover
    /// under 2 x MIN_STATE_STEP from a surface at the pole), it is the one whose smallest such step is largest, which
    /// falls short. The warning and error tones take steps of their own, ALERT_HOVERED and ALERT_HELD: the ghost's,
    /// derived under warning and error.
    /// </summary>
    inline constexpr f32 CONTROL_HOVERED_MIX = 0.5f;
    inline constexpr f32 CONTROL_HELD_MIX = 0.35f;
    inline constexpr f32 GHOST_HOVERED_MIX = 0.25f;
    inline constexpr f32 ROW_HOVERED_MIX = 0.4f;
    inline constexpr f32 SELECTED_HOVERED_MIX = 0.25f;

    /// <summary>
    /// The held step of a control that is on (SELECTED_HELD), and the two steps of the tones' soft fills and of the
    /// accent fill (phase 1 as built: every state a widget draws is derived, 3.16.2), by the same rule. Each soft fill
    /// moves towards its strong colour under the pointer (PLAY_HOVERED: playSoft towards play), keeping its text
    /// readable (playText, persist), and away from that text held. The accent fill's steps lie on its lightness line
    /// (derive_accent_fill), on which ACCENT_FILL sits: hovered the first step back towards the ink that lies
    /// ACCENT_HOVERED_STEP from rest, held the first step on towards the pole that lies ACCENT_HELD_STEP from it (in
    /// CIEDE2000). Midnight's #0066cc goes to #1773e0 hovered and #0056af held under white.
    /// </summary>
    inline constexpr f32 SELECTED_HELD_MIX = 0.3f;
    inline constexpr f64 ACCENT_HOVERED_STEP = 5.0;
    inline constexpr f64 ACCENT_HELD_STEP = 6.0;
    inline constexpr f32 TONE_HOVERED_MIX = 0.12f;
    inline constexpr f32 TONE_HELD_MIX = 0.3f;

    /// <summary>
    /// ERROR_SOFT, the fill of a framed error button: this much of 'error' over the pole away from it (black under a
    /// light red), pulled back until 'error' keeps MIN_TEXT_CONTRAST on it. Without a fill the button looked disabled.
    /// Its hovered and held steps are the tones' (TONE_HOVERED_MIX, TONE_HELD_MIX). A ghost in the error tone stays
    /// clear at rest, as every ghost does.
    /// </summary>
    inline constexpr f32 ERROR_SOFT_MIX = 0.24f;

    /// <summary>
    /// The hovered step of a fill whose partner does not lie on its ink's side or shows no step from it (High
    /// contrast's accent and accentSoft are one yellow): this far towards the ink's pole instead, as far as every
    /// content keeps its contrast: High contrast's controls that are on darken under the black text, #ffe100 to
    /// #e0c600 (its primary button, the same yellow at rest, to #e8cc00, ACCENT_HOVERED_STEP along its line).
    /// </summary>
    inline constexpr f32 INK_HOVERED_MIX = 0.12f;

    /// <summary>
    /// The accent fill (3.16.12): a primary button's fill and a ticked checkbox's box keep the theme's own accentText
    /// as their ink, as a toggle that is on does, and the fill moves instead, along accent's lightness line: its
    /// CIELAB lightness moved towards the pole away from the ink (0 under a light ink, 100 under a dark one) with its
    /// hue and chroma kept, the chroma lowered only as far as sRGB needs, so the fill keeps the accent's colour where a
    /// mix towards black greyed it (accent's other side of that line, towards the ink's pole, counts as moving back).
    /// The hovered fill lies ACCENT_HOVERED_STEP nearer the ink than ACCENT_FILL, so ACCENT_FILL is the least of
    /// ACCENT_FILL_STEPS even steps of the lightness's way to the pole at which accentText reaches MIN_TEXT_CONTRAST
    /// plus ACCENT_FILL_CONTRAST_MARGIN on the fill and on its hovered step (the margin keeps a level's rounding of
    /// either colour on its way to the screen from dropping it below the minimum), or, where no step keeps the margin,
    /// the least at which both reach MIN_TEXT_CONTRAST: accent itself where accentText reads on it with the hover step
    /// taken (High contrast's black on yellow). A hovered fill moved past MAX_ACCENT_FILL_SHIFT of the way to the pole
    /// reads as a dark or pale colour of its own, no longer as the accent: where accentText needs that much to reach
    /// MIN_TEXT_CONTRAST (a user theme's mid grey), the ink is the better of white and black on accent instead.
    /// </summary>
    inline constexpr f64 ACCENT_FILL_CONTRAST_MARGIN = 0.1;
    inline constexpr f32 MAX_ACCENT_FILL_SHIFT = 0.5f;
    inline constexpr u32 ACCENT_FILL_STEPS = 255;

    /// <summary>
    /// The smallest CIEDE2000 difference (theme_colour_difference) between two states of a fill family that has a
    /// hovered and a held step (control, ghost, selected, accent, play, persist): rest and hovered, hovered and held,
    /// rest and held. Two colours start to differ side by side at about 1, and the difference is seen at a glance from
    /// 2. Where the steps above cannot make a step that large, the family takes one of the two fallbacks below.
    /// </summary>
    inline constexpr f64 MIN_STATE_STEP = 2.0;

    /// <summary>
    /// The smallest CIEDE2000 difference a held fill keeps from its rest fill wherever it can move away from its ink:
    /// twice MIN_STATE_STEP, so a press reads at a glance where the held mix moves a fill near that pole only a little.
    /// The held step moves on towards the pole, in steps of 1 / ACCENT_FILL_STEPS of the way, until it lies this far
    /// from rest, or as far as the pole and the contents let it. A framed control's held fill also lies this far from
    /// panel and head (CONTROL_HELD), and a ghost's least press this far from panel (GHOST_HELD).
    /// </summary>
    inline constexpr f64 MIN_HELD_STEP = 4.0;

    /// <summary>
    /// The first fallback, for a fill whose hovered step cannot move towards its ink at all: the content nearest its
    /// minimum keeps no room that way (a user theme's text at its minimum on its fill). Hovered and held both step
    /// away from that content instead, this far: towards white under a darker content and towards black under a
    /// lighter one (towards the other pole when the fill already lies at that one), still as far as every content keeps
    /// its contrast. No built-in theme takes it.
    /// </summary>
    inline constexpr f32 LIFT_HOVERED_MIX = 0.4f;
    inline constexpr f32 LIFT_HELD_MIX = 0.6f;

    /// <summary>
    /// The second fallback, for a held step that cannot move away from its ink: the fill already lies at that pole
    /// (High contrast's black control and the black surfaces its ghosts sit on, under white text) or a content on that
    /// side keeps no room. Held then lies this far from rest towards hovered, so it differs from both and shows as a
    /// press on black (half way, #201c00, barely did, the v11 images): High contrast's plain control goes from #000000
    /// to #6c6000 hovered and #4c4300 held, a ghost there to #403800 and #2d2700. Where that lies under MIN_STATE_STEP
    /// from hovered (a hover near rest: white under black text), the mix comes back towards HELD_BETWEEN_LEAST_MIX,
    /// half way, in steps of 1 / READABLE_MIX_STEPS until it does.
    /// </summary>
    inline constexpr f32 HELD_BETWEEN_MIX = 0.7f;
    inline constexpr f32 HELD_BETWEEN_LEAST_MIX = 0.5f;

    /// <summary>
    /// The disabled look (3.16.4). DISABLED_TEXT, a disabled widget's content, is faint moved this far towards panel,
    /// as far as it keeps, on every surface such content is drawn on (panel, head, sunken, control and POPUP), the
    /// contrast class faint is in there: MIN_TEXT_CONTRAST where faint reaches it (High contrast, whose faint #c4c4c4
    /// is nearly its white text, gets #898989 at 6:1), else MIN_FAINT_CONTRAST, and never below faint where faint is
    /// below both (Midnight's faint is 2.98:1 on control, so its disabled text stays faint). DISABLED_LINE, a disabled
    /// widget's edge, is controlLine moved this far towards panel as far as it stays MIN_STATE_STEP from controlLine
    /// and from the fills it is drawn on and beside (control, panel, head and sunken): High contrast's goes from
    /// #d9d9d9 to #6d6d6d, Midnight's to #30343d (half way it was Midnight's control colour, so a framed button lost
    /// its edge). A disabled widget's text-coloured content and its edge are then visibly dimmer than at rest in every
    /// theme, and no rest look changes.
    /// </summary>
    inline constexpr f32 DISABLED_TEXT_MIX = 0.3f;
    inline constexpr f32 DISABLED_LINE_MIX = 0.5f;

    /// <summary>
    /// The popups' tokens (3.16.12: a popup stands apart from the panels behind it in every theme). POPUP, the surface
    /// of menus, popup lists and tooltips, is the theme's menu where that lies on the side of panel its text lies on,
    /// at least MIN_STATE_STEP from it, with every text drawn on it keeping the contrast class it has on panel (text,
    /// muted, faint, warning and error); otherwise panel moved towards its ink's pole in steps of 1 /
    /// ACCENT_FILL_STEPS until it lies MIN_STATE_STEP from panel, as far as those texts keep their class (Midnight's
    /// #1d2026 to #24272d, High contrast's black to #0d0d0d), and where no such step shows (a text at its minimum on
    /// panel), the same steps away from the ink. A popup is raised, as a hovered fill is, so its darker shadow and edge
    /// set it off. POPUP_LINE, its edge and a menu's separators, is line2 where that lies MIN_STATE_STEP from both
    /// POPUP and panel (every built-in theme), else line2 moved towards the pole away from the ink, then towards the
    /// ink's, until it does. SHADE, a modal's dim and a popup's shadow, is black, so it never lightens what it covers,
    /// at the least opacity from SHADE_MIN_OPACITY to SHADE_MAX_OPACITY (in steps of 1/255) at which panel under it
    /// lies MIN_HELD_STEP from panel, the step a press shows by; SHADE_MAX_OPACITY where none does (High contrast's
    /// black panel, which nothing darkens).
    /// </summary>
    inline constexpr f32 SHADE_MIN_OPACITY = 0.35f;
    inline constexpr f32 SHADE_MAX_OPACITY = 0.7f;

    /// <summary>
    /// The dimmed look of content that is there but out of play (3.16.12): a disabled entity's row in a tree, its name
    /// and its type icon alike, and an undone history entry. DIMMED_TEXT is faint where faint lies MIN_DIM_CONTRAST
    /// from text, so a dimmed row reads apart from its neighbours at a glance; else faint moved towards panel (away
    /// from text) in steps of 1 / ACCENT_FILL_STEPS until it does, as far as it keeps MIN_FAINT_CONTRAST, faint's own
    /// floor and MIN_ICON_CONTRAST (a dimmed icon still reads), on panel, head and sunken. The five dark built-ins keep
    /// faint (2.90:1 to 3.58:1 from text); High contrast's faint #c4c4c4, 1.74:1 from its white text, dims to #a3a3a3
    /// (8.3:1 on its black panel). Derived, so a user theme gets it.
    /// </summary>
    inline constexpr f64 MIN_DIM_CONTRAST = 2.5;

    /// <summary>
    /// DROP_LINE, a tree's drop marker where it lies over a row that is not selected (3.16.12): accent where it keeps
    /// MIN_ICON_CONTRAST on every fill such a row has (panel, under a clear row, GHOST_HOVERED and GHOST_HELD); else
    /// accent moved towards the pole further from panel in steps of 1 / ACCENT_FILL_STEPS until it does, or the step
    /// that comes nearest. Over a selected row the marker takes ACCENT_TEXT, the selected family's one ink, which
    /// reads on ACCENT_SOFT and its steps (High contrast's accent and accentSoft are one yellow).
    /// </summary>
    inline constexpr f64 MIN_DROP_LINE_CONTRAST = MIN_ICON_CONTRAST;

    /// <summary>
    /// SUNKEN_HELD, the press of a sunken box pressed as a button (a clear checkbox's box, a FIELD dropdown), whose
    /// hover leaves the box as it is and shows in its edge, as a field's does (3.16.12, S1): sunken moved away from its
    /// ink, towards the pole on the other side, in steps of 1 / ACCENT_FILL_STEPS, to the first fill that lies
    /// MIN_HELD_STEP from sunken, as far as the pole and its contents (strong, a FIELD dropdown's value; muted, its
    /// placeholder, chevron and a mixed dash pressed) allow: the pole itself where it lies nearer (Aurora's #0f1115
    /// sunken presses to black, 3.85 from it). Where sunken lies at that pole (no step that way shows: High contrast's
    /// black), GHOST_HELD, which lies between it and the ghost's hover there. The ghost's least press, which these
    /// boxes took before, lay only 2.3 to 2.8 from a dark theme's sunken (the v12 images).
    /// </summary>
    inline constexpr f32 SUNKEN_HELD_MIX = 0.0f;

    /// <summary>
    /// A token's name: the theme's spelling for a role ("accentSoft", "text", "error"), camel case for the others
    /// ("controlHovered", "axisX", "clear"); "" for COUNT and values outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(colour_token token) noexcept;

    /// <summary>
    /// The token of a name to_string gives (exact spelling); nullopt for anything else. Icon files name their colours
    /// this way ("var(--accent)").
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<colour_token> find_colour_token(std::string_view name) noexcept;

    /*-----------------------------------------------------------------------*/
    // Tones

    /// <summary>
    /// The emphasis of a widget: which family of roles its fill, edge and text come from.
    /// </summary>
    enum class tone : u8 {
        NONE = 0,       // control, controlLine, text
        ACCENT,         // accentSoft, accent, accentText
        PLAY,           // playSoft, play, playText
        PERSIST,        // persistSoft, persist, persist (the inspector's entity pin)
        PREFAB,         // prefabSoft, prefabLine, strong (the prefab banner)
        WARNING,        // clear, warning, warning
        ERR             // clear, error, error
    };

    /// <summary>
    /// The three colours of a tone.
    /// </summary>
    struct tone_colours {
        colour_token fill = colour_token::CONTROL;
        colour_token line = colour_token::CONTROL_LINE;
        colour_token text = colour_token::BODY_TEXT;

        [[nodiscard]] bool operator==(const tone_colours &) const = default;
    };

    /// <summary>
    /// The fill, edge and text tokens of a tone (NONE for values outside the enumeration).
    /// </summary>
    [[nodiscard]] CONJURE_API tone_colours colours_of(tone emphasis) noexcept;

    /// <summary>
    /// "none", "accent", "play", "persist", "prefab", "warning", "error"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(tone emphasis) noexcept;

    /*-----------------------------------------------------------------------*/
    // Metrics

    /// <summary>
    /// The mockup's sizes (3.16.3), in pixels at 100 %. metric_base_value() gives each one's base value.
    /// </summary>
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
        AXIS_TAG_WIDTH,         // 15: a vector component's tag (the owner's render, 3.16.12)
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

    inline constexpr usize METRIC_COUNT = static_cast<usize>(metric::COUNT);

    /// <summary>
    /// The metrics.rounding the mockup's radii were drawn with: a radius is its base value times the theme's rounding
    /// over this, so rounding 0 squares every corner.
    /// </summary>
    inline constexpr f32 MOCKUP_ROUNDING = 5.0f;

    /// <summary>
    /// A metric's value in pixels at 100 % and the mockup's rounding (the numbers in the enumeration's comments); 0 for
    /// COUNT and values outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 metric_base_value(metric size) noexcept;

    /// <summary>
    /// True for the radii (RADIUS_CHECKBOX to RADIUS_PILL), which follow metrics.rounding and are not rounded to whole
    /// pixels.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_radius(metric size) noexcept;

    /// <summary>
    /// A metric's name in snake case ("menu_bar", "radius_pill"); "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(metric size) noexcept;

    /*-----------------------------------------------------------------------*/
    // Type roles

    /// <summary>
    /// The twelve text styles (3.16.2). Colour is always a separate token.
    /// </summary>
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

    inline constexpr usize TYPE_ROLE_COUNT = static_cast<usize>(type_role::COUNT);

    /// <summary>
    /// Which family a type role is set in: the theme's fonts.ui or fonts.mono.
    /// </summary>
    enum class type_face : u8 {
        UI = 0,
        MONO
    };

    /// <summary>
    /// A type role's face, weight, size and line height at 100 % with fonts.size 13 (lineHeight 0: the font's own).
    /// </summary>
    struct type_spec {
        type_face face = type_face::UI;
        u16 weight = 400;
        f32 size = 12.0f;
        f32 lineHeight = 0.0f;

        [[nodiscard]] bool operator==(const type_spec &) const = default;
    };

    /// <summary>
    /// The spec of a type role (BODY's for values outside the enumeration).
    /// </summary>
    [[nodiscard]] CONJURE_API type_spec spec_of(type_role role) noexcept;

    /// <summary>
    /// "caption", "body", "control", "heading", "title", "badge", "axis", "mono", "mono_small", "log"; "" outside the
    /// enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(type_role role) noexcept;

    /*-----------------------------------------------------------------------*/
    // Fill tokens

    /// <summary>
    /// The chrome areas a theme may fill with a gradient (3.15).
    /// </summary>
    enum class fill_token : u8 {
        TITLE = 0,
        TOOLBAR,
        STATUS,
        VIEWPORT,               // chrome.viewportBackdrop
        COUNT
    };

    inline constexpr usize FILL_TOKEN_COUNT = static_cast<usize>(fill_token::COUNT);

    /// <summary>
    /// "title", "toolbar", "status", "viewport"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(fill_token fill) noexcept;

    /*-----------------------------------------------------------------------*/
    // The token set

    /// <summary>
    /// The base font size the mockup's sizes belong to: the kit's scale is fonts.size over this times the UI scale.
    /// </summary>
    inline constexpr f32 KIT_BASE_FONT_SIZE = 13.0f;

    /// <summary>
    /// The smallest and largest kit scale (kit_scale clamps to them). The tokens and the typography share the clamp,
    /// so the kit's text never parts from the sizes measured around it. The font atlas grows with the kit scale times
    /// the display's rasterizer density, and the typography keeps it within the GPU's texture limit (typography.h).
    /// </summary>
    inline constexpr f32 MIN_KIT_SCALE = 0.25f;
    inline constexpr f32 MAX_KIT_SCALE = 6.0f;

    /// <summary>
    /// The size the kit takes a theme's fonts.size as: the size itself, or KIT_BASE_FONT_SIZE when it is not a
    /// positive finite number (a theme that skipped validate_theme), so such a theme draws at the mockup's sizes.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 kit_font_size(f32 fontSize) noexcept;

    /// <summary>
    /// The kit's scale, the one make_token_set and the typography both use: kit_font_size(fontSize) /
    /// KIT_BASE_FONT_SIZE times 'uiScale' (1 when it is not a positive finite number), clamped to MIN_KIT_SCALE to
    /// MAX_KIT_SCALE.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 kit_scale(f32 fontSize, f32 uiScale) noexcept;

    /// <summary>
    /// Every token of one theme at one scale.
    /// </summary>
    struct CONJURE_API token_set {
        std::array<theme_colour, COLOUR_TOKEN_COUNT> colours = {};
        std::array<f32, METRIC_COUNT> metrics = {};
        std::array<theme_fill, FILL_TOKEN_COUNT> fills = {};
        theme_fonts fonts = {};
        f32 scale = 1.0f;       // kit_scale(fonts.size, the UI scale)

        /// <summary>
        /// The colour of a token (CLEAR for values outside the enumeration).
        /// </summary>
        [[nodiscard]] const theme_colour &colour(colour_token token) const noexcept;

        /// <summary>
        /// A metric in pixels at this scale (0 for values outside the enumeration).
        /// </summary>
        [[nodiscard]] f32 px(metric size) const noexcept;

        /// <summary>
        /// A chrome fill (the title fill for values outside the enumeration).
        /// </summary>
        [[nodiscard]] const theme_fill &fill(fill_token token) const noexcept;

        [[nodiscard]] bool operator==(const token_set &) const = default;
    };

    /// <summary>
    /// The hovered and held fills of a fill family.
    /// </summary>
    struct state_steps {
        theme_colour hovered = {};
        theme_colour held = {};
    };

    /// <summary>
    /// A colour a widget draws on a fill family (a label, a detail, an icon) and the contrast it keeps on each of the
    /// family's fills: MIN_TEXT_CONTRAST for text, MIN_ICON_CONTRAST for an icon.
    /// </summary>
    struct content_contrast {
        theme_colour colour = {};
        f64 minimum = MIN_TEXT_CONTRAST;
    };

    /// <summary>
    /// The hovered and held states of a fill at rest in 'rest' under its 'contents' (the control, selected, play and
    /// persist families of make_token_set, the theme applier's stock selection look and the stock rows; the accent fill
    /// has derive_accent_fill), by the one state rule. The ink's side is the side of 'rest' the content nearest its
    /// minimum lies on (lighter or darker; without contents, the pole further from 'rest'). Hovered is 'rest' moved
    /// 'hoveredMix' towards 'partner' where that moves it towards the ink's side and shows (at least MIN_STATE_STEP),
    /// else INK_HOVERED_MIX towards the ink's pole; held is 'rest' moved 'heldMix' towards the other pole, on in steps
    /// of 1 / ACCENT_FILL_STEPS until it lies MIN_HELD_STEP from rest where the pole allows. Every step goes only as
    /// far as each content keeps its minimum (readable_mix's pull-back, with the content nearest its minimum as the
    /// measure). Where no hovered step towards the ink shows, both states step away from that content instead
    /// (LIFT_HOVERED_MIX, LIFT_HELD_MIX); where held cannot move away from the ink (the fill lies at that pole), it
    /// goes between rest and hovered (HELD_BETWEEN_MIX). In a user theme the steps can still fall short: a fill near a
    /// pole or under a content at its minimum takes the lift, whose steps are not compared with rest, and a between
    /// held step from a hovered step under twice MIN_STATE_STEP lies under MIN_STATE_STEP from one of them. Every
    /// built-in theme clears them.
    /// </summary>
    [[nodiscard]] CONJURE_API state_steps derive_state_steps(
      const theme_colour &rest,
      const theme_colour &partner,
      f32 hoveredMix,
      f32 heldMix,
      std::span<const content_contrast> contents
    ) noexcept;

    /// <summary>
    /// derive_state_steps under one text that keeps MIN_TEXT_CONTRAST.
    /// </summary>
    [[nodiscard]] CONJURE_API state_steps derive_state_steps(
      const theme_colour &rest,
      const theme_colour &partner,
      f32 hoveredMix,
      f32 heldMix,
      const theme_colour &text
    ) noexcept;

    /// <summary>
    /// The accent fill family (ACCENT_FILL_TEXT, ACCENT_FILL, ACCENT_HOVERED, ACCENT_HELD).
    /// </summary>
    struct accent_fill_colours {
        theme_colour ink = {};
        theme_colour rest = {};
        theme_colour hovered = {};
        theme_colour held = {};
    };

    /// <summary>
    /// The accent fill of a theme's 'accent' under its 'accentText' (3.16.12), by the one state rule: the ink is
    /// 'accentText'; the fill at rest is 'accent' moved along its lightness line (hue and chroma kept) towards the pole
    /// away from the ink as little as keeps the ink readable on it and on its hovered step
    /// (ACCENT_FILL_CONTRAST_MARGIN and its neighbours say how), the headroom the hover needs; hovered lies
    /// ACCENT_HOVERED_STEP back along the line towards the ink, so the ink keeps its contrast there, and held
    /// ACCENT_HELD_STEP on towards the pole (the pole itself where it lies at least MIN_HELD_STEP from rest), so the
    /// ink's contrast rises with a press. Where held cannot move on (a fill at the pole: white under a black ink), it
    /// goes between rest and hovered (HELD_BETWEEN_MIX). Where no hovered fill of the accent's hue within
    /// MAX_ACCENT_FILL_SHIFT lets 'accentText' reach MIN_TEXT_CONTRAST, the ink is white or black, whichever has the
    /// more contrast on 'accent', and the fill moves under it the same way. Alpha is not read.
    /// </summary>
    [[nodiscard]] CONJURE_API accent_fill_colours derive_accent_fill(
      const theme_colour &accent,
      const theme_colour &accentText
    ) noexcept;

    /// <summary>
    /// The colour 'amount' along the lightness line derive_accent_fill moves 'accent' on under 'ink': its CIELAB
    /// lightness moved that much of the way to the pole away from the ink (0 for black under a light ink, 100 for
    /// white under a dark one; a negative amount as far towards the ink's pole, at most the whole way), its hue and
    /// chroma kept, the chroma lowered only as far as sRGB needs. 'accent' itself at 0. Alpha is not read (opaque).
    /// </summary>
    [[nodiscard]] CONJURE_API theme_colour accent_line_colour(
      const theme_colour &accent,
      const theme_colour &ink,
      f64 amount
    ) noexcept;

    /// <summary>
    /// Resolves every token of a theme. The scale is kit_scale(fonts.size, 'uiScale'), clamped as the typography's
    /// is, so a theme with an unusable fonts.size gets scale 1 at 'uiScale' 1. Sizes are the base values times the
    /// scale rounded to whole pixels (LINE_WIDTH and OVERLINE at least 1 pixel), radii the base values times
    /// metrics.rounding / MOCKUP_ROUNDING times the scale, unrounded. The roles are copied from the theme (the five
    /// optional roles hold their file or derived values, 04b 3.16.2), the status text from chrome.status.text, the
    /// derived states mixed with the amounts above as far as what the kit draws on them keeps its contrast (a family
    /// with a hovered and a held step goes through derive_state_steps: the plain controls under text, muted and the
    /// Play icon, a toggle that is on under accentText, the tones under playText and persist; a ghost's held fill,
    /// GHOST_HELD, is one fill that shows as a press on every surface a ghost sits on, also under strong, a section
    /// header's title, and ALERT_HOVERED and ALERT_HELD are the ghost's steps under warning and error; SUNKEN_HELD as
    /// SUNKEN_HELD_MIX says), the accent
    /// fill family from derive_accent_fill, the disabled text and edge dimmed towards panel as far as they stay
    /// legible and visible, the popup surface, its edge and the shade as SHADE_MIN_OPACITY says, the dimmed text and
    /// the drop line as MIN_DIM_CONTRAST and MIN_DROP_LINE_CONTRAST say, the tiles' bands as BAND_COLOURS says,
    /// FOCUS_RING is accent and the constants are fixed. A ghost and disabled content sit on the popup surface, not on
    /// the theme's menu.
    /// </summary>
    [[nodiscard]] CONJURE_API token_set make_token_set(const theme &value, f32 uiScale = 1.0f);
}
