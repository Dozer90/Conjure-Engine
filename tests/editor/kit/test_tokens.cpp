#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/types.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/user_settings.h"
#include "editor/core/theme_colour_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// tokens.h (docs/design/04b_editor_widget_kit.md 3.16.2): names, tones, metrics, type roles, fill tokens and the token
// set of every built-in theme at the scales the kit supports. Pure: no ImGui.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    [[nodiscard]] const theme &builtin(std::string_view name) {
        const theme *found = find_builtin_theme(name);
        REQUIRE(found != nullptr);
        return *found;
    }

    constexpr theme_colour WHITE = {255, 255, 255, 255};
    constexpr theme_colour BLACK = {0, 0, 0, 255};

    [[nodiscard]] theme_colour colour(std::string_view text) {
        const std::optional<theme_colour> parsed = parse_theme_colour(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }

    /// <summary>
    /// The pole a fill moves to away from its ink: black under a light ink, white under a dark one.
    /// </summary>
    [[nodiscard]] theme_colour away_from(const theme_colour &ink) {
        return theme_contrast_ratio(ink, BLACK) >= theme_contrast_ratio(ink, WHITE) ? BLACK : WHITE;
    }

    /// <summary>
    /// A fill family derive_state_steps steps: its three tokens, the partner its hovered step mixes towards, the two
    /// amounts and what the kit draws on it, each with the contrast it keeps there: a plain control's text, muted
    /// detail and the Play button's icon; a toggle that is on's accentText; a tone's text. The accent fill has
    /// derive_accent_fill, the ghost GHOST_HELD.
    /// </summary>
    struct state_family {
        std::string_view name = {};
        colour_token rest = colour_token::CONTROL;
        colour_token hovered = colour_token::CONTROL_HOVERED;
        colour_token held = colour_token::CONTROL_HELD;
        theme_colour partner = {};
        f32 hoveredMix = 0.0f;
        f32 heldMix = 0.0f;
        std::array<content_contrast, 3> contents = {};
        usize contentCount = 1;

        [[nodiscard]] std::span<const content_contrast> drawn() const noexcept {
            return std::span<const content_contrast>(contents.data(), contentCount);
        }
    };

    [[nodiscard]] std::array<content_contrast, 3> plain_contents(const theme_colours &roles) {
        return {{{roles.text, MIN_TEXT_CONTRAST}, {roles.muted, MIN_TEXT_CONTRAST}, {roles.play, MIN_ICON_CONTRAST}}};
    }

    /// <summary>
    /// What a ghost's held fill carries: a plain control's contents and a FIELD dropdown's value in strong.
    /// </summary>
    [[nodiscard]] std::array<content_contrast, 4> ghost_held_contents(const theme_colours &roles) {
        return {{
            {roles.text, MIN_TEXT_CONTRAST},
            {roles.muted, MIN_TEXT_CONTRAST},
            {roles.play, MIN_ICON_CONTRAST},
            {roles.strong, MIN_TEXT_CONTRAST},
        }};
    }

    /// <summary>
    /// What the warning and error tones draw on their steps: their own colours as text.
    /// </summary>
    [[nodiscard]] std::array<content_contrast, 2> alert_contents(const theme_colours &roles) {
        return {{{roles.warning, MIN_TEXT_CONTRAST}, {roles.error, MIN_TEXT_CONTRAST}}};
    }

    [[nodiscard]] std::array<state_family, 5> families_of(const theme_colours &roles) {
        return {{
            {
              "control", colour_token::CONTROL, colour_token::CONTROL_HOVERED, colour_token::CONTROL_HELD,
              roles.accentSoft, CONTROL_HOVERED_MIX, CONTROL_HELD_MIX, plain_contents(roles), 3,
            },
            {
              "selected", colour_token::ACCENT_SOFT, colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD,
              roles.accent, SELECTED_HOVERED_MIX, SELECTED_HELD_MIX, {{{roles.accentText, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "play", colour_token::PLAY_SOFT, colour_token::PLAY_HOVERED, colour_token::PLAY_HELD,
              roles.play, TONE_HOVERED_MIX, TONE_HELD_MIX, {{{roles.playText, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "persist", colour_token::PERSIST_SOFT, colour_token::PERSIST_HOVERED, colour_token::PERSIST_HELD,
              roles.persist, TONE_HOVERED_MIX, TONE_HELD_MIX, {{{roles.persist, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "error", colour_token::ERROR_SOFT, colour_token::ERROR_HOVERED, colour_token::ERROR_HELD,
              roles.error, TONE_HOVERED_MIX, TONE_HELD_MIX, {{{roles.error, MIN_TEXT_CONTRAST}}}, 1,
            },
        }};
    }

    /// <summary>
    /// True when every content keeps its minimum on 'fill'.
    /// </summary>
    [[nodiscard]] bool keeps_all(const theme_colour &fill, std::span<const content_contrast> contents) {
        return std::all_of(contents.begin(), contents.end(), [&fill](const content_contrast &content) {
            return theme_contrast_ratio(content.colour, fill) >= content.minimum;
        });
    }

    /// <summary>
    /// The oracle of a family's step: 'from' moved towards 'to' by the largest of amount * k / READABLE_MIX_STEPS
    /// (k from READABLE_MIX_STEPS down) at which every content keeps its minimum; 'from' when none does (every
    /// built-in's contents keep theirs at rest).
    /// </summary>
    [[nodiscard]] theme_colour kept_mix(
      const theme_colour &from,
      const theme_colour &to,
      f32 amount,
      std::span<const content_contrast> contents
    ) {
        for (u32 step = READABLE_MIX_STEPS; step > 0; --step) {
            const f32 tried = amount * static_cast<f32>(step) / static_cast<f32>(READABLE_MIX_STEPS);
            const theme_colour mixed = mix_theme_colours(from, to, tried);
            if (keeps_all(mixed, contents)) {
                return mixed;
            }
        }
        return from;
    }

    /// <summary>
    /// The oracle of a held step between rest and hovered (a fill at the pole away from its ink): kept_mix towards
    /// 'hovered' by the largest of HELD_BETWEEN_MIX down to HELD_BETWEEN_LEAST_MIX (k / READABLE_MIX_STEPS) that lies
    /// MIN_STATE_STEP from hovered, else by HELD_BETWEEN_LEAST_MIX.
    /// </summary>
    [[nodiscard]] theme_colour between_oracle(
      const theme_colour &rest,
      const theme_colour &hovered,
      std::span<const content_contrast> contents
    ) {
        const f32 steps = static_cast<f32>(READABLE_MIX_STEPS);
        for (i32 step = static_cast<i32>(std::lround(HELD_BETWEEN_MIX * steps));
             step > static_cast<i32>(std::lround(HELD_BETWEEN_LEAST_MIX * steps));
             --step) {
            const theme_colour held = kept_mix(rest, hovered, static_cast<f32>(step) / steps, contents);
            if (theme_colour_difference(hovered, held) >= MIN_STATE_STEP) {
                return held;
            }
        }
        return kept_mix(rest, hovered, HELD_BETWEEN_LEAST_MIX, contents);
    }

    /// <summary>
    /// The oracle of a held step: kept_mix towards 'away', then, while it lies under MIN_HELD_STEP from 'rest', the
    /// least amount k / ACCENT_FILL_STEPS past 'heldMix' that lies that far, each kept only while every content keeps
    /// its minimum.
    /// </summary>
    [[nodiscard]] theme_colour held_oracle(
      const theme_colour &rest,
      const theme_colour &away,
      f32 heldMix,
      std::span<const content_contrast> contents
    ) {
        theme_colour held = kept_mix(rest, away, heldMix, contents);
        for (u32 step = 1; step <= ACCENT_FILL_STEPS && theme_colour_difference(rest, held) < MIN_HELD_STEP; ++step) {
            const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
            if (amount <= heldMix) {
                continue;
            }
            const theme_colour moved = mix_theme_colours(rest, away, amount);
            if (!keeps_all(moved, contents)) {
                break;
            }
            held = moved;
        }
        return held;
    }

    /// <summary>
    /// True when 'first' is lighter than 'second' (more contrast against black: WCAG luminance orders both alike).
    /// </summary>
    [[nodiscard]] bool lighter(const theme_colour &first, const theme_colour &second) {
        return theme_contrast_ratio(first, BLACK) > theme_contrast_ratio(second, BLACK);
    }

    /// <summary>
    /// The oracle of a plain control's held fill (3.16.12, phase 5): 'held' where it lies MIN_HELD_STEP from panel
    /// and head; else, where 'held' lies further from the ink than 'rest', the first fill k / ACCENT_FILL_STEPS of the
    /// way from 'rest' to the pole away from the ink, at least as far from rest as 'held', that does; else the first
    /// fill k / ACCENT_FILL_STEPS of the way from 'hovered' to the ink that does and lies MIN_STATE_STEP from
    /// 'hovered'; each kept only while every content keeps its minimum. 'lightInk': the contents are light (white is
    /// the ink's pole, black the one away from it).
    /// </summary>
    [[nodiscard]] theme_colour held_apart_oracle(
      const theme_colour &rest,
      const theme_colour &hovered,
      const theme_colour &held,
      const theme_colours &roles,
      std::span<const content_contrast> contents,
      bool lightInk = true
    ) {
        const theme_colour inkPole = lightInk ? WHITE : BLACK;
        const theme_colour awayPole = lightInk ? BLACK : WHITE;
        const auto apart = [&roles](const theme_colour &fill) {
            return theme_colour_difference(fill, roles.panel) >= MIN_HELD_STEP &&
              theme_colour_difference(fill, roles.head) >= MIN_HELD_STEP;
        };
        if (apart(held)) {
            return held;
        }
        if (lighter(rest, held) == lightInk && rest != held) {
            for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                const theme_colour moved =
                  mix_theme_colours(rest, awayPole, static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS));
                if (!keeps_all(moved, contents)) {
                    break;
                }
                if (theme_colour_difference(rest, moved) >= theme_colour_difference(rest, held) && apart(moved)) {
                    return moved;
                }
            }
        }
        for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
            const theme_colour moved =
              mix_theme_colours(hovered, inkPole, static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS));
            if (!keeps_all(moved, contents)) {
                break;
            }
            if (theme_colour_difference(hovered, moved) >= MIN_STATE_STEP && apart(moved)) {
                return moved;
            }
        }
        return held;
    }

    /// <summary>
    /// The oracle of a ghost's least press under a light ink where no surface lies at black (the five dark
    /// built-ins): on each surface's line to black the first fill, kept while every content keeps its minimum, that
    /// lies MIN_STATE_STEP darker than the hover and than every surface, and MIN_HELD_STEP from panel; of those the
    /// lightest.
    /// </summary>
    [[nodiscard]] std::optional<theme_colour> least_press_oracle(
      const theme_colours &roles,
      const theme_colour &popup,
      const theme_colour &hovered,
      std::span<const content_contrast> contents
    ) {
        const std::array<theme_colour, 4> surfaces = {roles.panel, roles.head, roles.sunken, popup};
        const auto serves = [&](const theme_colour &fill) {
            if (!lighter(hovered, fill) || theme_colour_difference(hovered, fill) < MIN_STATE_STEP) {
                return false;
            }
            for (const theme_colour &surface : surfaces) {
                if (!lighter(surface, fill) || theme_colour_difference(surface, fill) < MIN_STATE_STEP) {
                    return false;
                }
            }
            return theme_colour_difference(roles.panel, fill) >= MIN_HELD_STEP;
        };
        std::optional<theme_colour> least = std::nullopt;
        for (const theme_colour &surface : surfaces) {
            for (u32 step = 0; step <= ACCENT_FILL_STEPS; ++step) {
                const theme_colour fill =
                  mix_theme_colours(surface, BLACK, static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS));
                if (!keeps_all(fill, contents)) {
                    break;
                }
                if (serves(fill)) {
                    if (!least.has_value() || lighter(fill, *least)) {
                        least = fill;
                    }
                    break;
                }
            }
        }
        return least;
    }

    /// <summary>
    /// The CIELAB hue angle of a colour in degrees, 0 to 360, and its chroma.
    /// </summary>
    [[nodiscard]] f64 hue_of(const theme_colour &colour) {
        const colour_math::cielab lab = colour_math::to_cielab(colour);
        const f64 hue = std::atan2(lab.b, lab.a) * 180.0 / std::numbers::pi;
        return hue < 0.0 ? hue + 360.0 : hue;
    }

    [[nodiscard]] f64 chroma_of(const theme_colour &colour) {
        const colour_math::cielab lab = colour_math::to_cielab(colour);
        return std::hypot(lab.a, lab.b);
    }

    [[nodiscard]] f64 lightness_of(const theme_colour &colour) {
        return colour_math::to_cielab(colour).lightness;
    }

    /// <summary>
    /// The step k of the accent's lightness line (accent_line_colour, k / ACCENT_FILL_STEPS) at which 'fill' lies;
    /// nullopt when none (k from -ACCENT_FILL_STEPS to ACCENT_FILL_STEPS).
    /// </summary>
    [[nodiscard]] std::optional<i32> line_step_of(
      const theme_colour &accent,
      const theme_colour &ink,
      const theme_colour &fill
    ) {
        const i32 steps = static_cast<i32>(ACCENT_FILL_STEPS);
        for (i32 step = -steps; step <= steps; ++step) {
            if (accent_line_colour(accent, ink, static_cast<f64>(step) / steps) == fill) {
                return step;
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// The oracle of the accent fill's hovered step from line step 'step': the first step back towards the ink that
    /// lies ACCENT_HOVERED_STEP from the fill at 'step'.
    /// </summary>
    [[nodiscard]] theme_colour hovered_on_line(const theme_colour &accent, const theme_colour &ink, i32 step) {
        const i32 steps = static_cast<i32>(ACCENT_FILL_STEPS);
        const theme_colour rest = accent_line_colour(accent, ink, static_cast<f64>(step) / steps);
        for (i32 back = step - 1; back >= -steps; --back) {
            const theme_colour moved = accent_line_colour(accent, ink, static_cast<f64>(back) / steps);
            if (theme_colour_difference(rest, moved) >= ACCENT_HOVERED_STEP) {
                return moved;
            }
        }
        return rest;
    }

    /// <summary>
    /// The oracle of the accent fill's held step from line step 'step': the first step on towards the pole that lies
    /// ACCENT_HELD_STEP from the fill at 'step', else the pole where it lies MIN_HELD_STEP away.
    /// </summary>
    [[nodiscard]] std::optional<theme_colour> held_on_line(
      const theme_colour &accent,
      const theme_colour &ink,
      i32 step
    ) {
        const i32 steps = static_cast<i32>(ACCENT_FILL_STEPS);
        const theme_colour rest = accent_line_colour(accent, ink, static_cast<f64>(step) / steps);
        for (i32 further = step + 1; further <= steps; ++further) {
            const theme_colour moved = accent_line_colour(accent, ink, static_cast<f64>(further) / steps);
            if (theme_colour_difference(rest, moved) >= ACCENT_HELD_STEP) {
                return moved;
            }
        }
        const theme_colour pole = accent_line_colour(accent, ink, 1.0);
        if (theme_colour_difference(rest, pole) >= MIN_HELD_STEP) {
            return pole;
        }
        return std::nullopt;
    }

    /// <summary>
    /// One family's fills as the kit draws them in a theme, the ink a hovered fill moves towards (its main text: the
    /// label, the tick, the tone's text) and everything drawn on it with the contrast it keeps. A ghost has one per
    /// surface it sits on, which is its fill at rest.
    /// </summary>
    struct state_look {
        std::string name = {};
        theme_colour rest = {};
        theme_colour hovered = {};
        theme_colour held = {};
        theme_colour ink = {};
        std::array<content_contrast, 3> contents = {};
        usize contentCount = 1;

        [[nodiscard]] std::span<const content_contrast> drawn() const noexcept {
            return std::span<const content_contrast>(contents.data(), contentCount);
        }
    };

    [[nodiscard]] std::vector<state_look> state_looks(const theme_colours &roles, const token_set &tokens) {
        const auto colour_of = [&tokens](colour_token token) {
            return tokens.colour(token);
        };
        const std::array<content_contrast, 3> plain = plain_contents(roles);
        const theme_colour &accentInk = colour_of(colour_token::ACCENT_FILL_TEXT);
        std::vector<state_look> looks = {
            {
              "plain", roles.control, colour_of(colour_token::CONTROL_HOVERED), colour_of(colour_token::CONTROL_HELD),
              roles.text, plain, 3,
            },
            {
              "accent", colour_of(colour_token::ACCENT_FILL), colour_of(colour_token::ACCENT_HOVERED),
              colour_of(colour_token::ACCENT_HELD), accentInk, {{{accentInk, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "selected", roles.accentSoft, colour_of(colour_token::SELECTED_HOVERED),
              colour_of(colour_token::SELECTED_HELD), roles.accentText, {{{roles.accentText, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "play", roles.playSoft, colour_of(colour_token::PLAY_HOVERED), colour_of(colour_token::PLAY_HELD),
              roles.playText, {{{roles.playText, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "persist", roles.persistSoft, colour_of(colour_token::PERSIST_HOVERED),
              colour_of(colour_token::PERSIST_HELD), roles.persist, {{{roles.persist, MIN_TEXT_CONTRAST}}}, 1,
            },
            {
              "error", colour_of(colour_token::ERROR_SOFT), colour_of(colour_token::ERROR_HOVERED),
              colour_of(colour_token::ERROR_HELD), roles.error, {{{roles.error, MIN_TEXT_CONTRAST}}}, 1,
            },
        };
        const std::array<std::pair<std::string_view, theme_colour>, 4> surfaces = {{
            {"panel", roles.panel}, {"head", roles.head}, {"sunken", roles.sunken},
            {"popup", colour_of(colour_token::POPUP)},
        }};
        for (const auto &[surface, colour] : surfaces) {
            looks.push_back({
              "ghost on " + std::string(surface), colour, colour_of(colour_token::GHOST_HOVERED),
              colour_of(colour_token::GHOST_HELD), roles.text, plain, 3,
            });
            // The warning and error tones: ghosts in their own colours, error the one nearer its minimum.
            looks.push_back({
              "alert on " + std::string(surface), colour, colour_of(colour_token::ALERT_HOVERED),
              colour_of(colour_token::ALERT_HELD), roles.error,
              {{{roles.warning, MIN_TEXT_CONTRAST}, {roles.error, MIN_TEXT_CONTRAST}}}, 2,
            });
        }
        return looks;
    }

    /// <summary>
    /// The surfaces a ghost sits on: panel, head, sunken and the popup surface (a menu's rows).
    /// </summary>
    [[nodiscard]] std::array<std::pair<std::string_view, theme_colour>, 4> ghost_surfaces(
      const theme_colours &roles,
      const theme_colour &popup
    ) {
        return {{{"panel", roles.panel}, {"head", roles.head}, {"sunken", roles.sunken}, {"popup", popup}}};
    }

    /// <summary>
    /// Checks a ghost's held fill against the one state rule on each surface it sits on, as a fill would be held from
    /// that surface alone: a surface whose own held step (held_oracle, towards the pole away from the ink) shows has
    /// it lie on that side, MIN_STATE_STEP away; a surface at that pole, whose own step does not show, has it lie
    /// between the surface and the hovered fill, MIN_STATE_STEP from both. Every content keeps its minimum on it.
    /// </summary>
    void check_ghost_held_on_every_surface(
      const theme_colours &roles,
      const theme_colour &popup,
      const theme_colour &hovered,
      const theme_colour &held,
      std::span<const content_contrast> contents,
      bool lightInk
    ) {
        const theme_colour awayPole = lightInk ? BLACK : WHITE;
        // Further from the ink than the hovered fill: darker under a light ink, lighter under a dark one.
        CHECK(lighter(hovered, held) == lightInk);
        CHECK(theme_colour_difference(hovered, held) >= MIN_STATE_STEP);
        for (const auto &[name, surface] : ghost_surfaces(roles, popup)) {
            CAPTURE(name);
            CAPTURE(to_string(surface));
            const theme_colour own = held_oracle(surface, awayPole, CONTROL_HELD_MIX, contents);
            CHECK(theme_colour_difference(surface, held) >= MIN_STATE_STEP);
            if (theme_colour_difference(surface, own) >= MIN_STATE_STEP) {
                CHECK(lighter(surface, held) == lightInk);
            } else {
                CHECK(lighter(held, surface) == lightInk);
                CHECK(lighter(hovered, held) == lightInk);
            }
        }
        CHECK(keeps_all(held, contents));
    }

    /// <summary>
    /// How far apart in luminance (a WCAG ratio) High contrast's disabled text and edge keep from the text and edge at
    /// rest: its faint, the disabled content before, was 1.74:1 from its white text.
    /// </summary>
    constexpr f64 DIMMED_FROM_TEXT = 3.0;

    /// <summary>
    /// The contrast the disabled text keeps on a surface: the class faint is in there, or faint's own below the hints'.
    /// </summary>
    [[nodiscard]] f64 class_floor(const theme_colour &faint, const theme_colour &surface) {
        const f64 contrast = theme_contrast_ratio(faint, surface);
        if (contrast >= MIN_TEXT_CONTRAST) {
            return MIN_TEXT_CONTRAST;
        }
        return contrast >= MIN_FAINT_CONTRAST ? MIN_FAINT_CONTRAST : contrast;
    }

    /// <summary>
    /// What a popup draws on its surface, each with the contrast class it has on panel: a row's text, a muted detail
    /// or chevron, a faint shortcut or note, and the warning and error tones' rows.
    /// </summary>
    [[nodiscard]] std::array<content_contrast, 5> popup_contents(const theme_colours &roles) {
        std::array<content_contrast, 5> contents = {{
            {roles.text, 0.0}, {roles.muted, 0.0}, {roles.faint, 0.0}, {roles.warning, 0.0}, {roles.error, 0.0},
        }};
        for (content_contrast &content : contents) {
            content.minimum = class_floor(content.colour, roles.panel);
        }
        return contents;
    }

    /// <summary>
    /// Every colour of a theme a modal's dim or a popup's shadow can lie over: its roles and every colour of its
    /// chrome fills (a gradient's stops).
    /// </summary>
    [[nodiscard]] std::vector<theme_colour> covered_colours(const theme &value) {
        std::vector<theme_colour> colours = {};
        for (const theme_colour_role &role : theme_colour_roles()) {
            colours.push_back(value.colours.*(role.member));
        }
        for (const theme_fill *fill : {&value.chrome.title, &value.chrome.toolbar, &value.chrome.status,
                                       &value.chrome.viewportBackdrop}) {
            colours.push_back(fill->colour);
            for (const theme_gradient_stop &stop : fill->stops) {
                colours.push_back(stop.colour);
            }
        }
        return colours;
    }

    /// <summary>
    /// 'colour' under a translucent 'shade' (src-over, as the renderer blends).
    /// </summary>
    [[nodiscard]] theme_colour under(const theme_colour &colour, const theme_colour &shade) {
        const f32 alpha = static_cast<f32>(shade.a) / 255.0f;
        const auto blend = [alpha](u8 below, u8 above) {
            const f32 mixed = static_cast<f32>(below) * (1.0f - alpha) + static_cast<f32>(above) * alpha;
            return static_cast<u8>(std::lround(mixed));
        };
        return {blend(colour.r, shade.r), blend(colour.g, shade.g), blend(colour.b, shade.b), 255};
    }

    /// <summary>
    /// The surfaces a disabled widget's content is drawn on (a disabled menu row's on the popup surface).
    /// </summary>
    [[nodiscard]] std::array<theme_colour, 5> content_surfaces(const theme_colours &roles, const theme_colour &popup) {
        return {roles.panel, roles.head, roles.sunken, roles.control, popup};
    }
}

TEST_SUITE("editor/kit/tokens") {
    TEST_CASE("colour_token - every token has a unique name that finds it again") {
        std::set<std::string_view> names = {};
        for (usize index = 0; index < COLOUR_TOKEN_COUNT; ++index) {
            const colour_token token = static_cast<colour_token>(index);
            CAPTURE(index);
            const std::string_view name = to_string(token);
            REQUIRE_FALSE(name.empty());
            names.insert(name);
            const std::optional<colour_token> found = find_colour_token(name);
            REQUIRE(found.has_value());
            CHECK(*found == token);
        }
        CHECK(names.size() == COLOUR_TOKEN_COUNT);
        // The roles keep the theme file's spelling; the Windows-macro names are spelt otherwise in C++ only.
        CHECK(to_string(colour_token::BODY_TEXT) == "text");
        CHECK(to_string(colour_token::ERR) == "error");
        CHECK(to_string(colour_token::CLEAR) == "clear");
        CHECK(to_string(colour_token::PREFAB_SOFT) == "prefabSoft");
        CHECK(to_string(colour_token::DISABLED_TEXT) == "disabledText");
        CHECK(to_string(colour_token::DISABLED_LINE) == "disabledLine");
        CHECK(to_string(colour_token::ACCENT_FILL_TEXT) == "accentFillText");
        CHECK(to_string(colour_token::ACCENT_FILL) == "accentFill");
        CHECK(to_string(colour_token::GHOST_HELD) == "ghostHeld");
        CHECK(to_string(colour_token::ALERT_HOVERED) == "alertHovered");
        CHECK(to_string(colour_token::ALERT_HELD) == "alertHeld");
        CHECK(to_string(colour_token::ERROR_SOFT) == "errorSoft");
        CHECK(to_string(colour_token::ERROR_HOVERED) == "errorHovered");
        CHECK(to_string(colour_token::ERROR_HELD) == "errorHeld");
        CHECK(to_string(colour_token::POPUP) == "popup");
        CHECK(to_string(colour_token::POPUP_LINE) == "popupLine");
        CHECK(to_string(colour_token::SHADE) == "shade");
        CHECK(to_string(colour_token::DIMMED_TEXT) == "dimmedText");
        CHECK(to_string(colour_token::DROP_LINE) == "dropLine");
        CHECK(to_string(colour_token::SUNKEN_HELD) == "sunkenHeld");
        CHECK(to_string(colour_token::BAND_SCENE) == "bandScene");
        CHECK(to_string(colour_token::BAND_SCRIPT) == "bandScript");
        CHECK(to_string(colour_token::BAND_FILE) == "bandFile");
        CHECK(to_string(colour_token::COUNT).empty());
        CHECK(to_string(static_cast<colour_token>(200)).empty());
        CHECK_FALSE(find_colour_token("Text").has_value());
        CHECK_FALSE(find_colour_token("").has_value());
    }

    TEST_CASE("colour_token - every theme role has a token of the same name") {
        for (const theme_colour_role &role : theme_colour_roles()) {
            CAPTURE(role.name);
            CHECK(find_colour_token(role.name).has_value());
        }
    }

    TEST_CASE("tone - each tone names its fill, edge and text") {
        CHECK(colours_of(tone::NONE) == tone_colours{colour_token::CONTROL, colour_token::CONTROL_LINE,
          colour_token::BODY_TEXT});
        CHECK(colours_of(tone::ACCENT) == tone_colours{colour_token::ACCENT_SOFT, colour_token::ACCENT,
          colour_token::ACCENT_TEXT});
        CHECK(colours_of(tone::PLAY) == tone_colours{colour_token::PLAY_SOFT, colour_token::PLAY,
          colour_token::PLAY_TEXT});
        CHECK(colours_of(tone::PERSIST) == tone_colours{colour_token::PERSIST_SOFT, colour_token::PERSIST,
          colour_token::PERSIST});
        CHECK(colours_of(tone::PREFAB) == tone_colours{colour_token::PREFAB_SOFT, colour_token::PREFAB_LINE,
          colour_token::STRONG});
        CHECK(colours_of(tone::WARNING).line == colour_token::WARNING);
        CHECK(colours_of(tone::ERR).text == colour_token::ERR);
        CHECK(colours_of(static_cast<tone>(99)) == colours_of(tone::NONE));
        CHECK(to_string(tone::PERSIST) == "persist");
        CHECK(to_string(tone::ERR) == "error");
        CHECK(to_string(static_cast<tone>(99)).empty());
    }

    TEST_CASE("metric - the mockup's sizes as base values, every one named") {
        // 3.16.3: bars, controls, slots and radii in pixels at 100 %.
        CHECK(metric_base_value(metric::MENU_BAR) == 26.0f);
        CHECK(metric_base_value(metric::TOOLBAR) == 40.0f);
        CHECK(metric_base_value(metric::SUB_STRIP) == 32.0f);
        CHECK(metric_base_value(metric::TOOL_ROW) == 30.0f);
        CHECK(metric_base_value(metric::TAB_BAR) == 28.0f);
        CHECK(metric_base_value(metric::STATUS_BAR) == 24.0f);
        CHECK(metric_base_value(metric::ROW) == 22.0f);
        CHECK(metric_base_value(metric::LOG_ROW) == 19.0f);
        CHECK(metric_base_value(metric::ICON_BUTTON_WIDTH) == 28.0f);
        CHECK(metric_base_value(metric::ICON_BUTTON_HEIGHT) == 26.0f);
        CHECK(metric_base_value(metric::LABEL_WIDTH) == 78.0f);
        CHECK(metric_base_value(metric::RADIUS_CHECKBOX) == 3.0f);
        CHECK(metric_base_value(metric::RADIUS_PILL) == 9.0f);
        // The sizes the controls and strips of phase 1 added: the status pin, the label and icon gaps, the dash.
        CHECK(metric_base_value(metric::ICON_STATUS) == 11.0f);
        CHECK(metric_base_value(metric::GAP_CHECK) == 5.0f);
        CHECK(metric_base_value(metric::GAP_ICON_TEXT) == 4.0f);
        CHECK(metric_base_value(metric::DASH) == 3.0f);
        CHECK(to_string(metric::ICON_STATUS) == "icon_status");
        CHECK(to_string(metric::DASH) == "dash");
        CHECK_FALSE(is_radius(metric::DASH));
        // The dock chrome's tab padding (phase 2, 3.16.3: a tab is padded 0 12).
        CHECK(metric_base_value(metric::PAD_TAB) == 12.0f);
        CHECK(to_string(metric::PAD_TAB) == "pad_tab");
        const token_set large = make_token_set(builtin("Midnight"), 1.5f);
        CHECK(large.px(metric::PAD_TAB) == std::round(12.0f * large.scale));
        CHECK(metric_base_value(metric::COUNT) == 0.0f);
        std::set<std::string_view> names = {};
        for (usize index = 0; index < METRIC_COUNT; ++index) {
            const metric size = static_cast<metric>(index);
            CAPTURE(index);
            if (size == metric::GAP_VECTOR) {
                // editor UX round 2, item 14g: a vector's components abut, so its gap is the one metric of 0.
                CHECK(metric_base_value(size) == 0.0f);
            } else {
                CHECK(metric_base_value(size) > 0.0f);
            }
            names.insert(to_string(size));
        }
        CHECK(names.size() == METRIC_COUNT);
        CHECK(to_string(metric::RADIUS_PILL) == "radius_pill");
        CHECK(to_string(metric::COUNT).empty());
        CHECK(is_radius(metric::RADIUS_FIELD));
        CHECK_FALSE(is_radius(metric::OVERLINE));
        CHECK_FALSE(is_radius(metric::COUNT));
    }

    TEST_CASE("metric - ICON_XLARGE is 18 px") {
        // editor UX round 2, items 2 and 3: the toolbar's space toggle draws the owner's icons at 18 px.
        CHECK(metric_base_value(metric::ICON_XLARGE) == 18.0f);
        CHECK(to_string(metric::ICON_XLARGE) == "icon_xlarge");
        CHECK_FALSE(is_radius(metric::ICON_XLARGE));
        CHECK(make_token_set(builtin("Midnight")).px(metric::ICON_XLARGE) == 18.0f);
        CHECK(make_token_set(builtin("Midnight"), 1.5f).px(metric::ICON_XLARGE) == 27.0f);
        // The icon sizes from the largest down.
        CHECK(metric_base_value(metric::ICON_XLARGE) > metric_base_value(metric::ICON_LARGE));
    }

    TEST_CASE("metric - GAP_VECTOR is 0: a vector's components abut") {
        // editor UX round 2, item 14g (owner 2026-12-09): no gap between a vector's components, at any scale.
        CHECK(metric_base_value(metric::GAP_VECTOR) == 0.0f);
        CHECK(to_string(metric::GAP_VECTOR) == "gap_vector");
        for (const f32 scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            CAPTURE(scale);
            CHECK(make_token_set(builtin("Midnight"), scale).px(metric::GAP_VECTOR) == 0.0f);
        }
    }

    TEST_CASE("type_role - ten roles with the faces, weights and sizes of 3.16.2") {
        CHECK(TYPE_ROLE_COUNT == 10);
        CHECK(spec_of(type_role::CAPTION) == type_spec{type_face::UI, 400, 11.0f, 16.0f});
        CHECK(spec_of(type_role::CONTROL) == type_spec{type_face::UI, 500, 12.0f, 0.0f});
        CHECK(spec_of(type_role::HEADING) == type_spec{type_face::UI, 600, 12.0f, 0.0f});
        CHECK(spec_of(type_role::TITLE).size == 13.0f);
        CHECK(spec_of(type_role::BADGE) == type_spec{type_face::UI, 400, 10.0f, 15.0f});
        CHECK(spec_of(type_role::AXIS).weight == 600);
        CHECK(spec_of(type_role::MONO).face == type_face::MONO);
        CHECK(spec_of(type_role::MONO_SMALL) == type_spec{type_face::MONO, 400, 11.0f, 16.0f});
        CHECK(spec_of(type_role::LOG) == type_spec{type_face::MONO, 400, 11.5f, 19.0f});
        CHECK(spec_of(static_cast<type_role>(50)) == spec_of(type_role::BODY));
        CHECK(to_string(type_role::MONO_SMALL) == "mono_small");
        CHECK(to_string(type_role::COUNT).empty());
        CHECK(to_string(fill_token::VIEWPORT) == "viewport");
        CHECK(to_string(fill_token::COUNT).empty());
    }

    TEST_CASE("make_token_set - Scene selection uses each theme's opaque accent") {
        CHECK_FALSE(find_colour_token("selectionOutline").has_value());
        for (const theme &value : builtin_themes()) {
            CAPTURE(value.name);
            const token_set tokens = make_token_set(value);
            CHECK(tokens.colour(colour_token::ACCENT) == value.colours.accent);
            CHECK(tokens.colour(colour_token::ACCENT).is_opaque());
        }
        CHECK(make_token_set(builtin("Midnight")).colour(colour_token::ACCENT) == colour("#4c8dff"));
    }

    TEST_CASE("make_token_set - copies every role and the status text from each built-in") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            for (const theme_colour_role &role : theme_colour_roles()) {
                CAPTURE(role.name);
                const std::optional<colour_token> token = find_colour_token(role.name);
                REQUIRE(token.has_value());
                CHECK(tokens.colour(*token) == value.colours.*(role.member));
            }
            CHECK(tokens.colour(colour_token::STATUS_TEXT) == value.chrome.statusText);
            CHECK(tokens.colour(colour_token::FOCUS_RING) == value.colours.accent);
            CHECK(tokens.colour(colour_token::CLEAR).a == 0);
            CHECK(tokens.fill(fill_token::STATUS) == value.chrome.status);
            CHECK(tokens.fill(fill_token::VIEWPORT) == value.chrome.viewportBackdrop);
            CHECK(tokens.fonts == value.fonts);
        }
    }

    TEST_CASE("make_token_set - the five new roles hold the mockup's values in the built-in themes") {
        const token_set midnight = make_token_set(builtin("Midnight"));
        CHECK(to_string(midnight.colour(colour_token::PREFAB_SOFT)) == "#1f2a3d");
        CHECK(to_string(midnight.colour(colour_token::PREFAB_LINE)) == "#2b3f63");
        CHECK(to_string(midnight.colour(colour_token::OVERLAY)) == "#121418d1");
        CHECK(to_string(midnight.colour(colour_token::STATUS_DIM)) == "#c4d5f5");
        CHECK(to_string(midnight.colour(colour_token::FRAME)) == "#9aa1ad");
        const token_set autumn = make_token_set(builtin("Autumn"));
        CHECK(to_string(autumn.colour(colour_token::FRAME)) == "#c9a48a");
        const token_set contrast = make_token_set(builtin("High contrast"));
        CHECK(to_string(contrast.colour(colour_token::OVERLAY)) == "#000000e6");
        CHECK(to_string(contrast.colour(colour_token::PREFAB_LINE)) == "#7cc4ff");
    }

    TEST_CASE("make_token_set - the derived states keep their text readable and the constants never change") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            const theme_colours &roles = value.colours;
            // A ghost under the pointer carries what a plain control does: its text, a muted detail, the Play icon.
            const state_family plain = families_of(roles)[0];
            CHECK(tokens.colour(colour_token::GHOST_HOVERED) ==
              kept_mix(roles.control, roles.accentSoft, GHOST_HOVERED_MIX, plain.drawn()));
            CHECK(tokens.colour(colour_token::ROW_HOVERED) ==
              readable_mix(roles.panel, roles.accentSoft, ROW_HOVERED_MIX, roles.text));
            // The text on each state reaches the body-text contrast wherever its base colour already did.
            const std::array<std::pair<colour_token, theme_colour>, 2> states = {{
                {colour_token::CONTROL_HOVERED, roles.control},
                {colour_token::ROW_HOVERED, roles.panel},
            }};
            for (const auto &[state, base] : states) {
                CAPTURE(to_string(state));
                if (theme_contrast_ratio(roles.text, base) >= MIN_TEXT_CONTRAST) {
                    CHECK(theme_contrast_ratio(roles.text, tokens.colour(state)) >= MIN_TEXT_CONTRAST);
                }
            }
            CHECK(tokens.colour(colour_token::AXIS_X) == AXIS_X_COLOUR);
            CHECK(tokens.colour(colour_token::AXIS_Y) == AXIS_Y_COLOUR);
            CHECK(tokens.colour(colour_token::AXIS_Z) == AXIS_Z_COLOUR);
            CHECK(tokens.colour(colour_token::AXIS_TEXT) == AXIS_TEXT_COLOUR);
            CHECK(tokens.colour(colour_token::AXIS_WIDGET_TEXT) == AXIS_WIDGET_TEXT_COLOUR);
            CHECK(tokens.colour(colour_token::ONLINE) == ONLINE_COLOUR);
        }
        CHECK(to_string(AXIS_X_COLOUR) == "#ef5b4f");
        CHECK(to_string(AXIS_Y_COLOUR) == "#4fcf6a");
        CHECK(to_string(AXIS_Z_COLOUR) == "#4c8dff");
    }

    TEST_CASE("make_token_set - every family moves towards its ink hovered and away from it held, in every built-in") {
        // 3.16.12, the one state rule, for every family the kit draws: a plain control, a ghost and the warning and
        // error tones on each surface they sit on, the accent fill, a toggle that is on (and a selected row), the play
        // and persist tones. Under the pointer the fill moves towards its content's side and the ink's contrast falls,
        // held it moves away and the contrast rises, each step visible and every content kept at its floor. In every
        // dark theme (each built-in but High contrast) every family lightens hovered and darkens held. Only a fill at
        // the pole away from its ink cannot move away: High contrast's black control and the black surfaces its ghosts
        // sit on, whose held step lies between rest and hovered. Before, a pressed framed button lay between rest and
        // hovered in four themes, a pressed ghost lightened past its hover (CONTROL_HOVERED), and the accent fill
        // darkened under the pointer while a toggle that is on lightened.
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            const bool highContrast = name == "High contrast";
            for (const state_look &look : state_looks(value.colours, tokens)) {
                CAPTURE(look.name);
                CAPTURE(to_string(look.rest));
                CAPTURE(to_string(look.hovered));
                CAPTURE(to_string(look.held));
                const f64 restInk = theme_contrast_ratio(look.ink, look.rest);
                const f64 hoveredInk = theme_contrast_ratio(look.ink, look.hovered);
                const f64 heldInk = theme_contrast_ratio(look.ink, look.held);
                CHECK(theme_colour_difference(look.rest, look.hovered) >= MIN_STATE_STEP);
                CHECK(theme_colour_difference(look.hovered, look.held) >= MIN_STATE_STEP);
                CHECK(theme_colour_difference(look.rest, look.held) >= MIN_STATE_STEP);
                CHECK(hoveredInk < restInk);
                const bool clearAtRest = look.name.starts_with("ghost") || look.name.starts_with("alert");
                const bool between = highContrast && (look.name == "plain" || clearAtRest);
                if (between) {
                    CHECK(heldInk < restInk);
                    CHECK(heldInk > hoveredInk);
                } else {
                    // At least MIN_HELD_STEP from rest, or as far as there is; a ghost's least press (one fill for
                    // every surface it sits on) MIN_HELD_STEP from panel, where most ghosts are pressed, and
                    // MIN_STATE_STEP from the others (phase 5: its presses were near-black pills).
                    CHECK(heldInk > restInk);
                    const bool atPole = look.held == BLACK || look.held == WHITE;
                    const bool offPanel = clearAtRest && !look.name.ends_with("panel");
                    const f64 least = offPanel ? MIN_STATE_STEP : MIN_HELD_STEP;
                    CHECK((theme_colour_difference(look.rest, look.held) >= least || atPole));
                }
                if (look.name == "plain") {
                    // A pressed framed button never takes the panel's or a header's colour (phase 5: it lay 0 to 1.7
                    // from the panel in the five dark themes, so its fill seemed to vanish).
                    CHECK(theme_colour_difference(look.held, value.colours.panel) >= MIN_HELD_STEP);
                    CHECK(theme_colour_difference(look.held, value.colours.head) >= MIN_HELD_STEP);
                }
                if (!highContrast) {
                    CHECK(lighter(look.hovered, look.rest));
                    CHECK(lighter(look.rest, look.held));
                }
                for (const content_contrast &content : look.drawn()) {
                    CAPTURE(to_string(content.colour));
                    CHECK(theme_contrast_ratio(content.colour, look.rest) >= content.minimum);
                    CHECK(theme_contrast_ratio(content.colour, look.hovered) >= content.minimum);
                    CHECK(theme_contrast_ratio(content.colour, look.held) >= content.minimum);
                }
            }
        }
    }

    TEST_CASE("make_token_set - each family's rest, hovered and held fills in every built-in (the one state rule)") {
        // The fills 3.16.12 records, as an independent model of the rule (outside the engine) computed them, in the
        // order CONTROL_HOVERED, CONTROL_HELD, GHOST_HOVERED, GHOST_HELD, ACCENT_FILL, ACCENT_HOVERED, ACCENT_HELD,
        // SELECTED_HOVERED, SELECTED_HELD, PLAY_HOVERED, PLAY_HELD, PERSIST_HOVERED, PERSIST_HELD. Phase 5's polish
        // changed CONTROL_HELD (kept MIN_HELD_STEP from panel and head), GHOST_HELD (the least press), the accent
        // fill's three (its lightness line, the hover ACCENT_HOVERED_STEP) and High contrast's between steps (0.7).
        constexpr std::array<colour_token, 13> TOKENS = {
            colour_token::CONTROL_HOVERED, colour_token::CONTROL_HELD, colour_token::GHOST_HOVERED,
            colour_token::GHOST_HELD, colour_token::ACCENT_FILL, colour_token::ACCENT_HOVERED,
            colour_token::ACCENT_HELD, colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD,
            colour_token::PLAY_HOVERED, colour_token::PLAY_HELD, colour_token::PERSIST_HOVERED,
            colour_token::PERSIST_HELD,
        };
        struct expected_looks {
            std::string_view name = {};
            std::array<std::string_view, 13> fills = {};
        };
        constexpr std::array<expected_looks, 6> EXPECTED = {{
            {"Midnight", {"#2c3850", "#121417", "#2b3548", "#131417", "#0066cc", "#1773e0", "#0056af", "#365c9f",
              "#213559", "#5d4419", "#34270e", "#194e45", "#0d2925"}},
            {"Autumn", {"#4c2b18", "#140f0c", "#3d2619", "#130f0d", "#8e4500", "#a35000", "#753800", "#8b4a1f",
              "#4a240f", "#644b19", "#37290b", "#374b20", "#1d2910"}},
            {"Deep Ocean", {"#0f3949", "#061016", "#0f2f40", "#091014", "#006e77", "#007c87", "#005c64", "#166c7d",
              "#0a3540", "#5e3220", "#341b11", "#315524", "#172d12"}},
            {"Aurora", {"#29254a", "#08080a", "#24233a", "#0a0b0c", "#5f47c3", "#6f55d3", "#4936af", "#4d3c8f",
              "#241b4a", "#60431a", "#34240e", "#1a503c", "#0d291f"}},
            {"Synthwave", {"#401944", "#150d25", "#321843", "#100c1c", "#b5006a", "#cc0578", "#970057", "#83285d",
              "#3f1330", "#604c1e", "#34290e", "#134f4b", "#0d2b29"}},
            {"High contrast", {"#6c6000", "#4c4300", "#403800", "#2d2700", "#ffe100", "#e8cc00", "#ffe468",
              "#e0c600", "#ffea4d", "#543205", "#2b1900", "#014c50", "#002729"}},
        }};
        for (const expected_looks &expected : EXPECTED) {
            CAPTURE(expected.name);
            const token_set tokens = make_token_set(builtin(expected.name));
            for (usize index = 0; index < TOKENS.size(); ++index) {
                CAPTURE(to_string(TOKENS[index]));
                CHECK(to_string(tokens.colour(TOKENS[index])) == expected.fills[index]);
            }
        }
    }

    TEST_CASE("make_token_set - hovered goes towards a partner on the ink's side or the ink's pole, held away") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const bool highContrast = name == "High contrast";
            for (const state_family &family : families_of(roles)) {
                CAPTURE(family.name);
                const theme_colour &rest = tokens.colour(family.rest);
                const theme_colour &hovered = tokens.colour(family.hovered);
                const theme_colour mixedHovered = kept_mix(rest, family.partner, family.hoveredMix, family.drawn());
                // High contrast's selected family mixes one yellow into itself, which shows nothing: it steps towards
                // the pole of its black text instead, and held towards white. Every other family has a light text.
                const bool darkInk = highContrast && family.name == "selected";
                const theme_colour inkPole = darkInk ? BLACK : WHITE;
                const theme_colour awayPole = darkInk ? WHITE : BLACK;
                if (darkInk) {
                    CHECK(theme_colour_difference(rest, mixedHovered) < MIN_STATE_STEP);
                    CHECK(hovered == kept_mix(rest, inkPole, INK_HOVERED_MIX, family.drawn()));
                } else {
                    CHECK(hovered == mixedHovered);
                }
                // High contrast's control is black, the pole away from its white text: held lies between.
                if (highContrast && family.name == "control") {
                    CHECK(rest == BLACK);
                    CHECK(tokens.colour(family.held) == between_oracle(rest, hovered, family.drawn()));
                } else if (family.name == "control") {
                    // Kept MIN_HELD_STEP from panel and head, moving on towards black.
                    const theme_colour held = held_oracle(rest, awayPole, family.heldMix, family.drawn());
                    CHECK(tokens.colour(family.held) == held_apart_oracle(rest, hovered, held, roles, family.drawn()));
                    CHECK(theme_colour_difference(held, roles.panel) < MIN_HELD_STEP);
                } else {
                    CHECK(tokens.colour(family.held) == held_oracle(rest, awayPole, family.heldMix, family.drawn()));
                }
            }
            // A ghost's held fill: its least press, which shows as a press on all four surfaces, or, at black, the step
            // between it and the ghost's hover.
            const std::array<content_contrast, 4> contents = ghost_held_contents(roles);
            const theme_colour &popup = tokens.colour(colour_token::POPUP);
            theme_colour darkest = roles.panel;
            for (const theme_colour &surface : {roles.head, roles.sunken, popup}) {
                if (lighter(darkest, surface)) {
                    darkest = surface;
                }
            }
            const theme_colour &ghostHovered = tokens.colour(colour_token::GHOST_HOVERED);
            const theme_colour &ghostHeld = tokens.colour(colour_token::GHOST_HELD);
            if (highContrast) {
                CHECK(darkest == BLACK);
                CHECK_FALSE(least_press_oracle(roles, popup, ghostHovered, contents).has_value());
                CHECK(ghostHeld == between_oracle(darkest, ghostHovered, contents));
            } else {
                const std::optional<theme_colour> least = least_press_oracle(roles, popup, ghostHovered, contents);
                REQUIRE(least.has_value());
                CHECK(ghostHeld == *least);
                // Lighter than the darkest surface's own held step, the press before (near-black pills).
                CHECK(lighter(ghostHeld, held_oracle(darkest, BLACK, CONTROL_HELD_MIX, contents)));
                check_ghost_held_on_every_surface(roles, popup, ghostHovered, ghostHeld, contents, true);
            }
        }
        CHECK(to_string(colour_token::SELECTED_HELD) == "selectedHeld");
        CHECK(to_string(colour_token::PERSIST_HOVERED) == "persistHovered");
        CHECK(find_colour_token("accentHeld") == std::optional<colour_token>(colour_token::ACCENT_HELD));
        CHECK(find_colour_token("ghostHeld") == std::optional<colour_token>(colour_token::GHOST_HELD));
    }

    TEST_CASE("make_token_set - High contrast's primary fill and controls that are on darken hovered and pale held") {
        const theme &value = builtin("High contrast");
        const token_set tokens = make_token_set(value);
        const theme_colours &roles = value.colours;
        REQUIRE(roles.accent == roles.accentSoft);
        // Black reads on the yellow accent (16:1), so the accent fill is accent itself under the black accentText.
        CHECK(tokens.colour(colour_token::ACCENT_FILL) == roles.accent);
        CHECK(tokens.colour(colour_token::ACCENT_FILL_TEXT) == roles.accentText);
        // The selected family's mix shows nothing (its partner is the same yellow), so it steps INK_HOVERED_MIX
        // towards the black ink and SELECTED_HELD_MIX towards white. The accent fill steps along its lightness line:
        // ACCENT_HOVERED_STEP darker, ACCENT_HELD_STEP paler. Before the one state rule both brightened in both states
        // (#ffed66 hovered, #fff399 held), the hover away from the ink.
        CHECK(readable_mix(roles.accentSoft, roles.accent, SELECTED_HOVERED_MIX, roles.accentText) == roles.accent);
        CHECK(to_string(tokens.colour(colour_token::SELECTED_HOVERED)) == "#e0c600");
        CHECK(to_string(tokens.colour(colour_token::SELECTED_HELD)) == "#ffea4d");
        CHECK(tokens.colour(colour_token::SELECTED_HOVERED) == mix_theme_colours(roles.accent, BLACK, INK_HOVERED_MIX));
        CHECK(tokens.colour(colour_token::SELECTED_HELD) == mix_theme_colours(roles.accent, WHITE, SELECTED_HELD_MIX));
        CHECK(to_string(tokens.colour(colour_token::ACCENT_HOVERED)) == "#e8cc00");
        CHECK(to_string(tokens.colour(colour_token::ACCENT_HELD)) == "#ffe468");
        CHECK(tokens.colour(colour_token::ACCENT_HOVERED) == hovered_on_line(roles.accent, roles.accentText, 0));
        CHECK(tokens.colour(colour_token::ACCENT_HELD) == held_on_line(roles.accent, roles.accentText, 0));
        const std::array<std::array<colour_token, 3>, 2> families = {{
            {colour_token::ACCENT_FILL, colour_token::ACCENT_HOVERED, colour_token::ACCENT_HELD},
            {colour_token::ACCENT_SOFT, colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD},
        }};
        for (const std::array<colour_token, 3> &family : families) {
            CAPTURE(to_string(family[0]));
            CHECK(to_string(tokens.colour(family[0])) == "#ffe100");
            // Darker under the black text hovered, its contrast falling but far above 4.5:1; paler held, rising.
            const f64 rest = theme_contrast_ratio(roles.accentText, tokens.colour(family[0]));
            const f64 hovered = theme_contrast_ratio(roles.accentText, tokens.colour(family[1]));
            const f64 held = theme_contrast_ratio(roles.accentText, tokens.colour(family[2]));
            CHECK(hovered < rest);
            CHECK(hovered >= MIN_TEXT_CONTRAST + ACCENT_FILL_CONTRAST_MARGIN);
            CHECK(held > rest);
            CHECK(theme_colour_difference(tokens.colour(family[0]), tokens.colour(family[1])) >= ACCENT_HOVERED_STEP);
            CHECK(theme_colour_difference(tokens.colour(family[1]), tokens.colour(family[2])) >= 6.0);
            CHECK(theme_colour_difference(tokens.colour(family[0]), tokens.colour(family[2])) >= MIN_HELD_STEP);
        }
    }

    TEST_CASE("make_token_set - the accent fill keeps accentText as its ink, with the headroom its hover step needs") {
        // Per built-in (3.16.12): accentText's contrast on accent, and the accent fill at rest, hovered and held, on
        // accent's lightness line (accent_line_colour: hue and chroma kept). The hovered fill lies ACCENT_HOVERED_STEP
        // back towards the ink, at least 4.6:1, the fill at rest the least step that leaves it there, and held
        // ACCENT_HELD_STEP on towards the pole. Phase 5 also lists the fill of the mix towards black before it: the
        // fill now lies nearer the accent, and keeps its colour (Autumn's was brown, Deep Ocean's a dull teal).
        struct expected_accent_fill {
            std::string_view name = {};
            f64 before = 0.0;
            std::string_view rest = {};
            std::string_view hovered = {};
            std::string_view held = {};
            std::string_view mixed = {};
        };
        constexpr std::array<expected_accent_fill, 6> EXPECTED = {{
            {"Midnight", 3.20, "#0066cc", "#1773e0", "#0056af", "#3461b0"},
            {"Autumn", 2.05, "#8e4500", "#a35000", "#753800", "#7b471e"},
            {"Deep Ocean", 1.75, "#006e77", "#007c87", "#005c64", "#166269"},
            {"Aurora", 2.73, "#5f47c3", "#6f55d3", "#4936af", "#5f4c9d"},
            {"Synthwave", 2.59, "#b5006a", "#cc0578", "#970057", "#992f62"},
            {"High contrast", 16.02, "#ffe100", "#e8cc00", "#ffe468", "#ffe100"},
        }};
        for (const expected_accent_fill &expected : EXPECTED) {
            CAPTURE(expected.name);
            const theme &value = builtin(expected.name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const theme_colour &ink = tokens.colour(colour_token::ACCENT_FILL_TEXT);
            const theme_colour &rest = tokens.colour(colour_token::ACCENT_FILL);
            const theme_colour &hovered = tokens.colour(colour_token::ACCENT_HOVERED);
            const theme_colour &held = tokens.colour(colour_token::ACCENT_HELD);
            // The theme's own ink, as a toggle that is on has on accentSoft, and accentText stays the token of the
            // text on accentSoft.
            CHECK(ink == roles.accentText);
            CHECK(tokens.colour(colour_token::ACCENT_TEXT) == roles.accentText);
            const f64 before = theme_contrast_ratio(roles.accentText, roles.accent);
            CHECK(before == doctest::Approx(expected.before).epsilon(0.002));
            CHECK(to_string(rest) == expected.rest);
            CHECK(to_string(hovered) == expected.hovered);
            CHECK(to_string(held) == expected.held);
            const accent_fill_colours derived = derive_accent_fill(roles.accent, roles.accentText);
            CHECK(derived.ink == ink);
            CHECK(derived.rest == rest);
            CHECK(derived.hovered == hovered);
            CHECK(derived.held == held);
            // The focus ring and the other accent edges keep accent itself.
            CHECK(tokens.colour(colour_token::FOCUS_RING) == roles.accent);

            const bool lightInk = away_from(ink) == BLACK;
            CHECK(lightInk == (expected.name != "High contrast"));
            const f64 target = MIN_TEXT_CONTRAST + ACCENT_FILL_CONTRAST_MARGIN;
            // On the line, the least step whose hovered step reads with the margin, that hovered step within
            // MAX_ACCENT_FILL_SHIFT; one step less falls short there.
            const std::optional<i32> step = line_step_of(roles.accent, ink, rest);
            REQUIRE(step.has_value());
            CHECK(*step >= 0);
            CHECK(hovered == hovered_on_line(roles.accent, ink, *step));
            CHECK(held == held_on_line(roles.accent, ink, *step));
            CHECK(theme_contrast_ratio(ink, hovered) >= target);
            CHECK(theme_contrast_ratio(ink, rest) >= target);
            if (*step > 0) {
                const theme_colour shorter = accent_line_colour(roles.accent, ink, (*step - 1) / 255.0);
                const theme_colour shorterHovered = hovered_on_line(roles.accent, ink, *step - 1);
                const bool reads = theme_contrast_ratio(ink, shorter) >= target &&
                  theme_contrast_ratio(ink, shorterHovered) >= target;
                CHECK_FALSE(reads);
            }
            // The fill keeps the accent's hue, and its chroma at least as well as the mix towards black did.
            if (lightInk) {
                CHECK(std::abs(hue_of(rest) - hue_of(roles.accent)) < 4.0);
                CHECK(chroma_of(rest) > chroma_of(colour(expected.mixed)));
                CHECK(theme_colour_difference(rest, roles.accent) <
                  theme_colour_difference(colour(expected.mixed), roles.accent));
                CHECK(lighter(hovered, rest));
                CHECK(lighter(rest, held));
            } else {
                // Black reads on the yellow with its hover step taken towards black: the fill is accent itself.
                CHECK(rest == roles.accent);
                CHECK(lighter(rest, hovered));
                CHECK(lighter(held, rest));
            }
            // The ink reads on every state: least hovered, most held. The steps show.
            CHECK(theme_contrast_ratio(ink, hovered) < theme_contrast_ratio(ink, rest));
            CHECK(theme_contrast_ratio(ink, held) > theme_contrast_ratio(ink, rest));
            CHECK(theme_colour_difference(rest, hovered) >= ACCENT_HOVERED_STEP);
            CHECK(theme_colour_difference(hovered, held) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(rest, held) >= ACCENT_HELD_STEP);
        }
    }

    TEST_CASE("regression - phase5 polish a primary button's fill keeps the accent's hue and chroma, nearer to it") {
        // The v11 images: the accent fill, mixed towards black in sRGB, rested 18 to 36 in CIEDE2000 from the accent
        // and greyed it (Autumn's #7b471e read brown, Deep Ocean's #166269 a dull teal). It moves along the accent's
        // CIELAB lightness now, and its hover step is ACCENT_HOVERED_STEP, so it rests nearer: closer to the accent and
        // more chromatic in each dark built-in, its hue within a few degrees: the five the images showed and the nine
        // added with their own accents (editor UX round 2, OWNER ADDENDUM: more built-in themes). High contrast is
        // not one of them.
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            if (name == "High contrast") {
                continue;
            }
            CAPTURE(name);
            const theme_colours &roles = builtin(name).colours;
            const accent_fill_colours fill = derive_accent_fill(roles.accent, roles.accentText);
            const theme_colour mixed = mix_theme_colours(roles.accent, BLACK, 0.5f);
            CAPTURE(to_string(fill.rest));
            CHECK(std::abs(hue_of(fill.rest) - hue_of(roles.accent)) < 4.0);
            CHECK(lightness_of(fill.rest) < lightness_of(roles.accent));
            // Every point of the line keeps the accent's hue where sRGB holds its chroma.
            for (const f64 amount : {0.1, 0.25, 0.4}) {
                CAPTURE(amount);
                CHECK(std::abs(hue_of(accent_line_colour(roles.accent, roles.accentText, amount)) -
                  hue_of(roles.accent)) < 4.0);
            }
            CHECK(chroma_of(accent_line_colour(roles.accent, roles.accentText, 0.5)) > chroma_of(mixed));
        }
        // Autumn's and Deep Ocean's, the two the images named.
        CHECK(chroma_of(derive_accent_fill(colour("#ef8a3a"), colour("#ffe3cc")).rest) > chroma_of(colour("#7b471e")));
        CHECK(chroma_of(derive_accent_fill(colour("#2fd0e0"), colour("#e3fcff")).rest) > chroma_of(colour("#166269")));
        // accent_line_colour: accent itself at 0, the poles at 1 and -1 (black and white under a light ink).
        CHECK(accent_line_colour(colour("#4c8dff"), WHITE, 0.0) == colour("#4c8dff"));
        CHECK(accent_line_colour(colour("#4c8dff"), WHITE, 1.0) == BLACK);
        CHECK(accent_line_colour(colour("#4c8dff"), WHITE, -1.0) == WHITE);
        CHECK(accent_line_colour(colour("#4c8dff"), BLACK, 1.0) == WHITE);
        CHECK(accent_line_colour(colour("#4c8dff"), WHITE, std::numeric_limits<f64>::quiet_NaN()) ==
          colour("#4c8dff"));
    }

    TEST_CASE("make_token_set - a user theme's accent fill: a dark ink lightens it, a grey ink gives way to black") {
        theme value = builtin("Midnight");
        // A dark violet ink on a violet accent (1.56:1): the fill lightens, towards white and away from the ink, with
        // the headroom its hover step back towards the ink needs; held goes further towards white.
        value.colours.accent = colour("#3a2a80");
        value.colours.accentText = colour("#1a1040");
        const token_set violet = make_token_set(value);
        CHECK(theme_contrast_ratio(value.colours.accentText, value.colours.accent) < MIN_TEXT_CONTRAST);
        CHECK(violet.colour(colour_token::ACCENT_FILL_TEXT) == value.colours.accentText);
        const theme_colour &lighter = violet.colour(colour_token::ACCENT_FILL);
        CHECK(to_string(lighter) == "#9c81e3");
        CHECK(to_string(violet.colour(colour_token::ACCENT_HOVERED)) == "#8d73d3");
        CHECK(to_string(violet.colour(colour_token::ACCENT_HELD)) == "#b194f8");
        const std::optional<i32> onTheLine = line_step_of(value.colours.accent, value.colours.accentText, lighter);
        REQUIRE(onTheLine.has_value());
        CHECK(*onTheLine > 0);
        const theme_colour &ink = value.colours.accentText;
        const f64 restContrast = theme_contrast_ratio(ink, lighter);
        const f64 hoveredContrast = theme_contrast_ratio(ink, violet.colour(colour_token::ACCENT_HOVERED));
        CHECK(hoveredContrast >= MIN_TEXT_CONTRAST + ACCENT_FILL_CONTRAST_MARGIN);
        CHECK(hoveredContrast < restContrast);
        CHECK(theme_contrast_ratio(ink, violet.colour(colour_token::ACCENT_HELD)) > restContrast);

        // A mid-grey ink reads on no hovered fill of the accent's hue: within MAX_ACCENT_FILL_SHIFT of the way to
        // either pole it stays under 4.5:1. The ink gives way to black, which reads on accent itself (6.56:1, white
        // 3.20:1) with its hover step taken towards black, and held lightens, away from it.
        value.colours.accent = colour("#4c8dff");
        value.colours.accentText = colour("#808080");
        bool anyReads = false;
        for (const theme_colour &pole : {BLACK, WHITE}) {
            for (u32 step = 0; step <= ACCENT_FILL_STEPS; ++step) {
                const f64 amount = static_cast<f64>(step) / static_cast<f64>(ACCENT_FILL_STEPS);
                const theme_colour moved = accent_line_colour(value.colours.accent, pole, amount);
                anyReads = anyReads || (amount <= static_cast<f64>(MAX_ACCENT_FILL_SHIFT) &&
                  theme_contrast_ratio(value.colours.accentText, moved) >= MIN_TEXT_CONTRAST);
            }
        }
        CHECK_FALSE(anyReads);
        const token_set grey = make_token_set(value);
        CHECK(grey.colour(colour_token::ACCENT_FILL_TEXT) == BLACK);
        CHECK(grey.colour(colour_token::ACCENT_FILL) == value.colours.accent);
        CHECK(grey.colour(colour_token::ACCENT_TEXT) == value.colours.accentText);
        CHECK(to_string(grey.colour(colour_token::ACCENT_HOVERED)) == "#367fef");
        CHECK(to_string(grey.colour(colour_token::ACCENT_HELD)) == "#769eff");
        const f64 blackOnAccent = theme_contrast_ratio(BLACK, value.colours.accent);
        CHECK(blackOnAccent >= MIN_TEXT_CONTRAST);
        CHECK(blackOnAccent > theme_contrast_ratio(WHITE, value.colours.accent));
        CHECK(theme_contrast_ratio(BLACK, grey.colour(colour_token::ACCENT_HOVERED)) < blackOnAccent);
        CHECK(theme_contrast_ratio(BLACK, grey.colour(colour_token::ACCENT_HOVERED)) >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(BLACK, grey.colour(colour_token::ACCENT_HELD)) > blackOnAccent);
        const accent_fill_colours derived = derive_accent_fill(value.colours.accent, value.colours.accentText);
        CHECK(derived.ink == BLACK);
        CHECK(derived.held == grey.colour(colour_token::ACCENT_HELD));

        // A white ink that reads on its dark accent (7.7:1), also with the hover step towards white, keeps both:
        // hovered lightens and held darkens, along the accent's lightness line.
        value.colours.accent = colour("#2050a0");
        value.colours.accentText = WHITE;
        const token_set blue = make_token_set(value);
        CHECK(blue.colour(colour_token::ACCENT_FILL_TEXT) == WHITE);
        CHECK(blue.colour(colour_token::ACCENT_FILL) == value.colours.accent);
        const theme_colour &blueHovered = blue.colour(colour_token::ACCENT_HOVERED);
        const theme_colour &blueHeld = blue.colour(colour_token::ACCENT_HELD);
        CHECK(blueHovered == hovered_on_line(value.colours.accent, WHITE, 0));
        CHECK(blueHeld == held_on_line(value.colours.accent, WHITE, 0));
        CHECK(to_string(blueHovered) == "#365eb0");
        CHECK(to_string(blueHeld) == "#003f87");
        CHECK(theme_colour_difference(blueHovered, blueHeld) >= MIN_STATE_STEP);
    }

    TEST_CASE("regression - accent-1 a dark accent's held fill steps on from hovered, never back towards rest") {
        // A navy accent under white (10.03:1) is its own fill. The first accent fill's steps both went towards black,
        // and its fallback put held between rest and hovered (#2d3c6a): a pressed primary button lighter than a hovered
        // one. Under the one state rule they lie on opposite sides of rest: hovered lighter, towards the white ink,
        // held darker, so a press can never lie back between them.
        const theme_colour navy = colour("#304070");
        const accent_fill_colours fill = derive_accent_fill(navy, WHITE);
        CHECK(fill.ink == WHITE);
        CHECK(fill.rest == navy);
        CHECK(fill.hovered == hovered_on_line(navy, WHITE, 0));
        CHECK(to_string(fill.hovered) == "#414f81");
        CHECK(fill.held == held_on_line(navy, WHITE, 0));
        CHECK(to_string(fill.held) == "#192d5b");
        CHECK(fill.held != colour("#2d3c6a"));
        theme value = builtin("Midnight");
        value.colours.accent = navy;
        value.colours.accentText = WHITE;
        CHECK(make_token_set(value).colour(colour_token::ACCENT_HELD) == fill.held);

        // Other dark accents a user theme might take under white: the ink's contrast falls hovered and rises held,
        // each state lies MIN_STATE_STEP from the others (held MIN_HELD_STEP from rest), hovered is lighter than rest
        // and held darker.
        for (const std::string_view accent : {"#304070", "#1a237e", "#4a148c", "#333366", "#1e3a5f", "#2050a0"}) {
            CAPTURE(accent);
            const accent_fill_colours steps = derive_accent_fill(colour(accent), WHITE);
            CAPTURE(to_string(steps.hovered));
            CAPTURE(to_string(steps.held));
            CHECK(steps.rest == colour(accent));
            CHECK(theme_contrast_ratio(WHITE, steps.hovered) < theme_contrast_ratio(WHITE, steps.rest));
            CHECK(theme_contrast_ratio(WHITE, steps.hovered) >= MIN_TEXT_CONTRAST + ACCENT_FILL_CONTRAST_MARGIN);
            CHECK(theme_contrast_ratio(WHITE, steps.held) > theme_contrast_ratio(WHITE, steps.rest));
            CHECK(theme_colour_difference(steps.rest, steps.hovered) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(steps.hovered, steps.held) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(steps.rest, steps.held) >= MIN_HELD_STEP);
            CHECK(lighter(steps.hovered, steps.rest));
            CHECK(lighter(steps.rest, steps.held));
        }
    }

    TEST_CASE("make_token_set - an accentText that reaches 4.5:1 only without the margin keeps its ink") {
        // A light grey ink on Midnight's blue accent reaches 4.5:1 a little short of half the way to black, but never
        // MIN_TEXT_CONTRAST plus the margin within MAX_ACCENT_FILL_SHIFT. It keeps the theme's ink, as the toggles
        // that are on draw it: the fill rests on the least step whose hovered step reaches 4.5:1. The first build gave
        // the ink up for black.
        theme value = builtin("Midnight");
        const theme_colour accent = colour("#4c8dff");
        for (const std::string_view grey : {"#b6b6b6", "#b5b5b5"}) {
            CAPTURE(grey);
            const theme_colour ink = colour(grey);
            REQUIRE(away_from(ink) == BLACK);
            const f64 target = MIN_TEXT_CONTRAST + ACCENT_FILL_CONTRAST_MARGIN;
            // No step of the line, its hovered step within MAX_ACCENT_FILL_SHIFT, lets the ink keep the margin on both.
            bool keepsMargin = false;
            for (i32 step = 0; step <= static_cast<i32>(ACCENT_FILL_STEPS); ++step) {
                const theme_colour hovered = hovered_on_line(accent, ink, step);
                const std::optional<i32> at = line_step_of(accent, ink, hovered);
                REQUIRE(at.has_value());
                const f64 shift = static_cast<f64>(*at) / static_cast<f64>(ACCENT_FILL_STEPS);
                if (shift > static_cast<f64>(MAX_ACCENT_FILL_SHIFT)) {
                    break;
                }
                const theme_colour rest = accent_line_colour(accent, ink, static_cast<f64>(step) / ACCENT_FILL_STEPS);
                keepsMargin = keepsMargin ||
                  (theme_contrast_ratio(ink, hovered) >= target && theme_contrast_ratio(ink, rest) >= target);
            }
            CHECK_FALSE(keepsMargin);

            value.colours.accent = accent;
            value.colours.accentText = ink;
            const token_set tokens = make_token_set(value);
            const theme_colour &rest = tokens.colour(colour_token::ACCENT_FILL);
            const theme_colour &hovered = tokens.colour(colour_token::ACCENT_HOVERED);
            const theme_colour &held = tokens.colour(colour_token::ACCENT_HELD);
            CHECK(tokens.colour(colour_token::ACCENT_FILL_TEXT) == ink);
            const std::optional<i32> step = line_step_of(accent, ink, rest);
            REQUIRE(step.has_value());
            CHECK(hovered == hovered_on_line(accent, ink, *step));
            CHECK(to_string(rest) == "#003876");
            CHECK(to_string(hovered) == "#00468f");
            CHECK(to_string(held) == "#002857");
            const f64 contrast = theme_contrast_ratio(ink, hovered);
            CHECK(contrast >= MIN_TEXT_CONTRAST);
            CHECK(contrast < target);
            // One step less: the hovered fill falls under 4.5:1.
            CHECK(theme_contrast_ratio(ink, hovered_on_line(accent, ink, *step - 1)) < MIN_TEXT_CONTRAST);
            // Rest and held lie on towards black, the ink's contrast rising with each.
            CHECK(theme_contrast_ratio(ink, rest) > contrast);
            CHECK(theme_contrast_ratio(ink, held) > theme_contrast_ratio(ink, rest));
            CHECK(theme_colour_difference(rest, hovered) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(rest, held) >= MIN_HELD_STEP);
        }
    }

    TEST_CASE("make_token_set - a grey accentText no fill of a dark accent's hue reads under gives way to white") {
        // #707070 on a navy accent has 2.03:1, and within MAX_ACCENT_FILL_SHIFT of the way to either pole no fill
        // lets it reach 4.5:1. White, with the more contrast on the navy (10.03:1, black 2.09:1), takes its place on
        // the accent itself; black would leave the label and the tick unreadable.
        theme value = builtin("Midnight");
        value.colours.accent = colour("#304070");
        value.colours.accentText = colour("#707070");
        for (const theme_colour &pole : {BLACK, WHITE}) {
            for (u32 step = 0; step <= ACCENT_FILL_STEPS; ++step) {
                const f64 amount = static_cast<f64>(step) / static_cast<f64>(ACCENT_FILL_STEPS);
                if (amount > static_cast<f64>(MAX_ACCENT_FILL_SHIFT)) {
                    break;
                }
                const theme_colour moved = accent_line_colour(value.colours.accent, pole, amount);
                CHECK(theme_contrast_ratio(value.colours.accentText, moved) < MIN_TEXT_CONTRAST);
            }
        }
        CHECK(theme_contrast_ratio(BLACK, value.colours.accent) < MIN_TEXT_CONTRAST);
        const token_set tokens = make_token_set(value);
        CHECK(tokens.colour(colour_token::ACCENT_FILL_TEXT) == WHITE);
        CHECK(tokens.colour(colour_token::ACCENT_FILL) == value.colours.accent);
        CHECK(tokens.colour(colour_token::ACCENT_TEXT) == value.colours.accentText);
        // The steps are white's on the navy: hovered towards white, held towards black.
        const accent_fill_colours white = derive_accent_fill(value.colours.accent, WHITE);
        CHECK(tokens.colour(colour_token::ACCENT_HOVERED) == white.hovered);
        CHECK(tokens.colour(colour_token::ACCENT_HELD) == white.held);
        const f64 rest = theme_contrast_ratio(WHITE, value.colours.accent);
        CHECK(rest >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(WHITE, white.hovered) < rest);
        CHECK(theme_contrast_ratio(WHITE, white.hovered) >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(WHITE, white.held) > rest);
    }

    TEST_CASE("make_token_set - a fill partnered with itself hovers towards its ink, one at a pole holds between") {
        theme value = builtin("Midnight");
        // One dark blue for accent and accentSoft under white text: a toggle that is on mixes towards itself, which
        // shows nothing, so it lightens towards the white text instead and darkens held, as the accent fill does.
        value.colours.accent = colour("#2050a0");
        value.colours.accentSoft = value.colours.accent;
        value.colours.accentText = WHITE;
        const token_set dark = make_token_set(value);
        const theme_colour towardsWhite = mix_theme_colours(value.colours.accentSoft, WHITE, INK_HOVERED_MIX);
        CHECK(dark.colour(colour_token::SELECTED_HOVERED) == towardsWhite);
        CHECK(to_string(dark.colour(colour_token::SELECTED_HOVERED)) == "#3b65ab");
        CHECK(to_string(dark.colour(colour_token::SELECTED_HELD)) == "#163870");
        CHECK(lighter(dark.colour(colour_token::ACCENT_HOVERED), value.colours.accent));
        CHECK(theme_contrast_ratio(WHITE, dark.colour(colour_token::SELECTED_HELD)) >
          theme_contrast_ratio(WHITE, value.colours.accentSoft));
        CHECK(theme_contrast_ratio(WHITE, dark.colour(colour_token::ACCENT_HELD)) >
          theme_contrast_ratio(WHITE, value.colours.accent));

        // A white fill under black text cannot move further from it: held lies between rest and hovered, the black
        // text reading on both.
        value.colours.accent = WHITE;
        value.colours.accentSoft = WHITE;
        value.colours.accentText = BLACK;
        const token_set white = make_token_set(value);
        CHECK(white.colour(colour_token::ACCENT_FILL) == WHITE);
        constexpr std::array<std::array<colour_token, 2>, 2> FAMILIES = {{
            {colour_token::ACCENT_HOVERED, colour_token::ACCENT_HELD},
            {colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD},
        }};
        for (const std::array<colour_token, 2> &steps : FAMILIES) {
            CAPTURE(to_string(steps[0]));
            const theme_colour &hovered = white.colour(steps[0]);
            const theme_colour &held = white.colour(steps[1]);
            const bool accent = steps[0] == colour_token::ACCENT_HOVERED;
            CHECK(to_string(hovered) == (accent ? std::string("#e6e6e6") : std::string("#e0e0e0")));
            CHECK(to_string(held) == (accent ? std::string("#f0f0f0") : std::string("#ebebeb")));
            const std::array<content_contrast, 1> black = {{{BLACK, MIN_TEXT_CONTRAST}}};
            CHECK(held == between_oracle(WHITE, hovered, black));
            CHECK(theme_contrast_ratio(BLACK, held) >= MIN_TEXT_CONTRAST);
            CHECK(theme_colour_difference(WHITE, hovered) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(hovered, held) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(WHITE, held) >= MIN_STATE_STEP);
        }
    }

    TEST_CASE("derive_state_steps - a text at its minimum leaves no hover towards it: both steps lift away") {
        // White text on a grey it reads on at 4.54:1: neither the lighter partner nor white itself leaves it 4.5:1, so
        // no hovered step towards the ink shows. Both states step away from it instead (the first fallback, which no
        // built-in theme takes), as far as LIFT_HOVERED_MIX and LIFT_HELD_MIX, the text reading better on each.
        const theme_colour grey = colour("#767676");
        REQUIRE(theme_contrast_ratio(WHITE, grey) >= MIN_TEXT_CONTRAST);
        const theme_colour partner = colour("#a0a0a0");
        CHECK(readable_mix(grey, partner, SELECTED_HOVERED_MIX, WHITE) == grey);
        CHECK(readable_mix(grey, WHITE, INK_HOVERED_MIX, WHITE) == grey);
        const state_steps lifted = derive_state_steps(grey, partner, SELECTED_HOVERED_MIX, SELECTED_HELD_MIX, WHITE);
        CHECK(lifted.hovered == mix_theme_colours(grey, BLACK, LIFT_HOVERED_MIX));
        CHECK(lifted.held == mix_theme_colours(grey, BLACK, LIFT_HELD_MIX));
        CHECK(to_string(lifted.hovered) == "#474747");
        CHECK(to_string(lifted.held) == "#2f2f2f");
        CHECK(theme_contrast_ratio(WHITE, lifted.hovered) > theme_contrast_ratio(WHITE, grey));
        CHECK(theme_colour_difference(lifted.hovered, lifted.held) >= MIN_STATE_STEP);
    }

    TEST_CASE("make_token_set - what each family draws keeps 4.5:1 as text, 3:1 as an icon, in every state") {
        // 3.16.12: the content of every emphasis family the kit draws, on each of its fills, in every built-in. A
        // ghost control has no fill at rest: its content then sits on the surfaces a ghost is drawn on. The warning
        // and error tones were outside it: on the ghost's hovered fill error had 4.44:1 in Midnight and 4.24:1 in High
        // contrast; they take steps of their own now.
        struct drawn_content {
            colour_token colour = colour_token::BODY_TEXT;
            f64 minimum = MIN_TEXT_CONTRAST;
        };
        struct family_look {
            std::string_view name = {};
            std::array<colour_token, 3> fills = {};
            std::array<drawn_content, 3> contents = {};
            usize contentCount = 0;
        };
        constexpr drawn_content LABEL = {colour_token::BODY_TEXT, MIN_TEXT_CONTRAST};
        constexpr drawn_content DETAIL = {colour_token::MUTED, MIN_TEXT_CONTRAST};
        constexpr std::array<family_look, 9> FAMILIES = {{
            // A framed button's label, icon and chevron, and its muted detail (a dropdown's value).
            {
              "plain framed",
              {colour_token::CONTROL, colour_token::CONTROL_HOVERED, colour_token::CONTROL_HELD},
              {{LABEL, DETAIL}},
              2,
            },
            // A menu-bar button, an icon button or a toggle that is off, a pin under the pointer, the Play button.
            {
              "plain ghost",
              {colour_token::CLEAR, colour_token::GHOST_HOVERED, colour_token::GHOST_HELD},
              {{LABEL, DETAIL, {colour_token::PLAY, MIN_ICON_CONTRAST}}},
              3,
            },
            // A primary button's label, detail, shortcut and icons, a ticked checkbox's tick.
            {
              "primary",
              {colour_token::ACCENT_FILL, colour_token::ACCENT_HOVERED, colour_token::ACCENT_HELD},
              {{{colour_token::ACCENT_FILL_TEXT, MIN_TEXT_CONTRAST}}},
              1,
            },
            // A toggle that is on, a segmented group's on cell, an accent-toned button, a selected row or tab.
            {
              "on and selected",
              {colour_token::ACCENT_SOFT, colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD},
              {{{colour_token::ACCENT_TEXT, MIN_TEXT_CONTRAST}}},
              1,
            },
            // Pause while paused, a play-toned button.
            {
              "play",
              {colour_token::PLAY_SOFT, colour_token::PLAY_HOVERED, colour_token::PLAY_HELD},
              {{{colour_token::PLAY_TEXT, MIN_TEXT_CONTRAST}}},
              1,
            },
            // The entity pin, a pin that is on.
            {
              "persist",
              {colour_token::PERSIST_SOFT, colour_token::PERSIST_HOVERED, colour_token::PERSIST_HELD},
              {{{colour_token::PERSIST, MIN_TEXT_CONTRAST}}},
              1,
            },
            // A framed error button (Remove, Delete), filled at rest.
            {
              "error framed",
              {colour_token::ERROR_SOFT, colour_token::ERROR_HOVERED, colour_token::ERROR_HELD},
              {{{colour_token::ERR, MIN_TEXT_CONTRAST}}},
              1,
            },
            // A framed warning button and a ghost in either tone, clear at rest: its label, detail and icons in the
            // tone's colour.
            {
              "warning and error",
              {colour_token::CLEAR, colour_token::ALERT_HOVERED, colour_token::ALERT_HELD},
              {{{colour_token::WARNING, MIN_TEXT_CONTRAST}, {colour_token::ERR, MIN_TEXT_CONTRAST}}},
              2,
            },
            // A FIELD dropdown, a sunken box pressed as a button: its value in strong and its muted chevron.
            {
              "field dropdown",
              {colour_token::SUNKEN, colour_token::SUNKEN, colour_token::SUNKEN_HELD},
              {{{colour_token::STRONG, MIN_TEXT_CONTRAST}, DETAIL}},
              2,
            },
        }};
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const theme_colour &popup = tokens.colour(colour_token::POPUP);
            const std::array<theme_colour, 4> ghostSurfaces = {roles.panel, roles.head, roles.sunken, popup};
            for (const family_look &family : FAMILIES) {
                CAPTURE(family.name);
                for (const colour_token fill : family.fills) {
                    CAPTURE(to_string(fill));
                    for (usize index = 0; index < family.contentCount; ++index) {
                        const drawn_content &content = family.contents[index];
                        CAPTURE(to_string(content.colour));
                        const theme_colour &colour = tokens.colour(content.colour);
                        if (fill != colour_token::CLEAR) {
                            CHECK(theme_contrast_ratio(colour, tokens.colour(fill)) >= content.minimum);
                            continue;
                        }
                        for (const theme_colour &surface : ghostSurfaces) {
                            CAPTURE(to_string(surface));
                            CHECK(theme_contrast_ratio(colour, surface) >= content.minimum);
                        }
                    }
                }
            }
            // The disabled look: one plain fill (none for a ghost, a toggle or a pin that is off) under DISABLED_TEXT,
            // which keeps the contrast class faint has there (Midnight's faint, 2.98:1 on control, is its own floor).
            const theme_colour &disabled = tokens.colour(colour_token::DISABLED_TEXT);
            for (const theme_colour &surface : {roles.control, roles.panel, roles.head, roles.sunken, popup}) {
                CAPTURE(to_string(surface));
                CHECK(theme_contrast_ratio(disabled, surface) >= class_floor(roles.faint, surface));
            }
        }
    }

    TEST_CASE("regression - a plain control's hovered and held fills keep the Play icon at 3:1 and a detail at 4.5:1") {
        // High contrast's held Play button drew its orange icon on #807100 at 2.33:1, and Midnight's held framed
        // button its muted detail (a dropdown's value) on #2e446d at 3.73:1: the steps kept only the text readable.
        // Since the one state rule a press moves away from the light contents, so their contrast only rises held.
        const theme_colours &contrast = builtin("High contrast").colours;
        CHECK(theme_contrast_ratio(contrast.play, colour("#807100")) < MIN_ICON_CONTRAST);
        const theme_colours &midnight = builtin("Midnight").colours;
        CHECK(theme_contrast_ratio(midnight.muted, colour("#2e446d")) < MIN_TEXT_CONTRAST);
        // Per built-in: CONTROL_HOVERED, CONTROL_HELD, GHOST_HOVERED and GHOST_HELD (the hovered two unchanged; the
        // held two phase 5's: the framed press kept from panel and head, the ghost's least press).
        constexpr std::array<std::array<std::string_view, 5>, 6> EXPECTED = {{
            {"Midnight", "#2c3850", "#121417", "#2b3548", "#131417"},
            {"Autumn", "#4c2b18", "#140f0c", "#3d2619", "#130f0d"},
            {"Deep Ocean", "#0f3949", "#061016", "#0f2f40", "#091014"},
            {"Aurora", "#29254a", "#08080a", "#24233a", "#0a0b0c"},
            {"Synthwave", "#401944", "#150d25", "#321843", "#100c1c"},
            {"High contrast", "#6c6000", "#4c4300", "#403800", "#2d2700"},
        }};
        for (const std::array<std::string_view, 5> &expected : EXPECTED) {
            CAPTURE(expected[0]);
            const theme &value = builtin(expected[0]);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            CHECK(to_string(tokens.colour(colour_token::CONTROL_HOVERED)) == expected[1]);
            CHECK(to_string(tokens.colour(colour_token::CONTROL_HELD)) == expected[2]);
            CHECK(to_string(tokens.colour(colour_token::GHOST_HOVERED)) == expected[3]);
            CHECK(to_string(tokens.colour(colour_token::GHOST_HELD)) == expected[4]);
            CHECK(tokens.colour(colour_token::GHOST_HOVERED) ==
              readable_mix(roles.control, roles.accentSoft, GHOST_HOVERED_MIX, roles.text));
            constexpr std::array<colour_token, 4> FILLS = {
                colour_token::CONTROL_HOVERED, colour_token::CONTROL_HELD, colour_token::GHOST_HOVERED,
                colour_token::GHOST_HELD,
            };
            for (const colour_token fill : FILLS) {
                CAPTURE(to_string(fill));
                CHECK(theme_contrast_ratio(roles.play, tokens.colour(fill)) >= MIN_ICON_CONTRAST);
                CHECK(theme_contrast_ratio(roles.muted, tokens.colour(fill)) >= MIN_TEXT_CONTRAST);
                CHECK(theme_contrast_ratio(roles.text, tokens.colour(fill)) >= MIN_TEXT_CONTRAST);
            }
        }
    }

    TEST_CASE("make_token_set - a user theme's ghost hover stops where a darker Play icon would fall under 3:1") {
        theme value = builtin("Midnight");
        // A burnt-orange play colour reads on the control fill (3.20:1), but the quarter mix towards accentSoft that
        // keeps the text readable would drop it to 2.89:1 under a hovered ghost (the Play button).
        value.colours.play = colour("#c06020");
        const theme_colours &roles = value.colours;
        const theme_colour textOnly = readable_mix(roles.control, roles.accentSoft, GHOST_HOVERED_MIX, roles.text);
        CHECK(theme_contrast_ratio(roles.play, textOnly) < MIN_ICON_CONTRAST);
        const token_set tokens = make_token_set(value);
        const theme_colour &hovered = tokens.colour(colour_token::GHOST_HOVERED);
        CHECK(to_string(hovered) == "#2b3241");
        CHECK(theme_contrast_ratio(roles.play, hovered) >= MIN_ICON_CONTRAST);
        CHECK(theme_colour_difference(roles.control, hovered) >= MIN_STATE_STEP);
        // A ghost's held fill and a framed control's steps keep it too.
        CHECK(theme_contrast_ratio(roles.play, tokens.colour(colour_token::GHOST_HELD)) >= MIN_ICON_CONTRAST);
        CHECK(theme_contrast_ratio(roles.play, tokens.colour(colour_token::CONTROL_HOVERED)) >= MIN_ICON_CONTRAST);
        CHECK(theme_contrast_ratio(roles.play, tokens.colour(colour_token::CONTROL_HELD)) >= MIN_ICON_CONTRAST);
    }

    TEST_CASE("regression - a ghost's press shows on every surface where a user theme's sunken nears black") {
        // One GHOST_HELD serves panel, head, sunken and menu. It was the held step of the surface nearest black alone,
        // or, where that one could not step (a sunken under MIN_STATE_STEP from black), the step between it and the
        // hover, checked against no other surface: Midnight with an OLED-black sunken #08090b pressed to #1a1f2a,
        // lighter than its #181a1f menu, which could darken, so a press there moved towards the white text. Now each
        // surface's held step, then each one's between step, is tried until one shows as a press on all four.
        theme value = builtin("Midnight");
        value.colours.sunken = colour("#08090b");
        const theme_colours &roles = value.colours;
        const std::array<content_contrast, 4> contents = ghost_held_contents(roles);
        const token_set tokens = make_token_set(value);
        const theme_colour &hovered = tokens.colour(colour_token::GHOST_HOVERED);
        const theme_colour &held = tokens.colour(colour_token::GHOST_HELD);
        // The sunken's own held step, black, lies under MIN_STATE_STEP from it: it is at the pole, so the press lies
        // between it and the hover there, and darker than the other three.
        const theme_colour own = held_oracle(roles.sunken, BLACK, CONTROL_HELD_MIX, contents);
        CHECK(theme_colour_difference(roles.sunken, own) < MIN_STATE_STEP);
        CHECK(to_string(held) == "#131417");
        CHECK(held != colour("#1a1f2a"));
        CHECK(lighter(held, roles.sunken));
        const theme_colour &popup = tokens.colour(colour_token::POPUP);
        CHECK(lighter(popup, held));
        check_ghost_held_on_every_surface(roles, popup, hovered, held, contents, true);

        // Every sunken from black to Midnight's own: the press shows on all four surfaces, away from the text where a
        // surface can step that way and between it and the hover where it cannot. With #0c0d10 it went to black, a
        // step of its own sunken can take, but with #08090b to #1a1f2a: the press now goes from #131417 to black.
        for (u32 level = 0; level <= 0x1a; ++level) {
            value.colours.sunken = {static_cast<u8>(level), static_cast<u8>(level), static_cast<u8>(level + 2), 255};
            CAPTURE(to_string(value.colours.sunken));
            const token_set swept = make_token_set(value);
            const theme_colour &sweptHovered = swept.colour(colour_token::GHOST_HOVERED);
            const theme_colour &sweptHeld = swept.colour(colour_token::GHOST_HELD);
            CAPTURE(to_string(sweptHeld));
            const theme_colour &sweptPopup = swept.colour(colour_token::POPUP);
            check_ghost_held_on_every_surface(roles, sweptPopup, sweptHovered, sweptHeld, contents, true);
        }
    }

    TEST_CASE("make_token_set - a light user theme's ghost press lies away from its dark text, between on white") {
        // Dark text on white sunken, menu and control and on a grey panel and head, its tones dark enough to read
        // there. A ghost's press lies further from the text than its hover: lighter than the grey surfaces (the popup
        // surface, raised from panel towards the text, among them), and between white and the hover on the white ones
        // (they lie at the pole), MIN_STATE_STEP from each.
        theme value = builtin("Midnight");
        value.colours.panel = colour("#eceef1");
        value.colours.head = colour("#e2e5ea");
        value.colours.sunken = WHITE;
        value.colours.menu = WHITE;
        value.colours.control = WHITE;
        value.colours.text = colour("#1d2026");
        value.colours.strong = colour("#0f1115");
        value.colours.muted = colour("#5b6270");
        value.colours.play = colour("#a35f00");
        value.colours.accentSoft = colour("#c9dafc");
        value.colours.warning = colour("#8a5a00");
        value.colours.error = colour("#b3261e");
        const theme_colours &roles = value.colours;
        const std::array<content_contrast, 4> contents = ghost_held_contents(roles);
        const token_set tokens = make_token_set(value);
        const theme_colour &hovered = tokens.colour(colour_token::GHOST_HOVERED);
        const theme_colour &held = tokens.colour(colour_token::GHOST_HELD);
        CHECK(to_string(hovered) == "#f2f6fe");
        CHECK(to_string(held) == "#f7fafe");
        CHECK(held == between_oracle(WHITE, hovered, contents));
        check_ghost_held_on_every_surface(roles, tokens.colour(colour_token::POPUP), hovered, held, contents, false);

        // A paler panel and hover leave no fill that shows on every surface: the hover lies 3.24 from white, under
        // 2 x MIN_STATE_STEP, so no step between them lies MIN_STATE_STEP from both, and white lies only 2.47 from the
        // panel, so a fill MIN_STATE_STEP lighter than the panel lies near white. The press still lies on the side the
        // rule puts it on each surface, the best of the candidates (its smallest step 1.63), and falls short there,
        // as a between step can in a user theme (3.16.12).
        value.colours.panel = colour("#f3f4f6");
        value.colours.head = colour("#e8eaee");
        value.colours.accentSoft = colour("#dbe6fd");
        const token_set pale = make_token_set(value);
        const theme_colour &paleHovered = pale.colour(colour_token::GHOST_HOVERED);
        const theme_colour &paleHeld = pale.colour(colour_token::GHOST_HELD);
        CHECK(to_string(paleHovered) == "#f6f9ff");
        CHECK(to_string(paleHeld) == "#fbfcff");
        CHECK(theme_colour_difference(WHITE, paleHovered) < 2.0 * MIN_STATE_STEP);
        CHECK(lighter(paleHeld, paleHovered));
        CHECK(lighter(paleHeld, roles.panel));
        CHECK(lighter(paleHeld, roles.head));
        CHECK(lighter(WHITE, paleHeld));
        for (const theme_colour &step : {paleHovered, roles.panel, roles.head, WHITE}) {
            CAPTURE(to_string(step));
            CHECK(theme_colour_difference(step, paleHeld) > 1.6);
        }
    }

    TEST_CASE("make_token_set - a ghost's press keeps a FIELD dropdown's strong value at 4.5:1") {
        // A pressed FIELD dropdown draws its value in strong on GHOST_HELD. In a flat white user theme every surface
        // lies at the pole away from the dark text, so the press goes between white and the hover, and a grey strong
        // at its minimum on white (4.54:1) would fall to 4.39:1 there: the step is pulled back until it keeps 4.5:1.
        theme value = builtin("Midnight");
        value.colours.panel = WHITE;
        value.colours.head = WHITE;
        value.colours.sunken = WHITE;
        value.colours.menu = WHITE;
        value.colours.control = WHITE;
        value.colours.text = colour("#1d2026");
        value.colours.strong = colour("#767676");
        value.colours.muted = colour("#5b6270");
        value.colours.play = colour("#a35f00");
        value.colours.accentSoft = colour("#c9dafc");
        const theme_colours &roles = value.colours;
        REQUIRE(theme_contrast_ratio(roles.strong, WHITE) >= MIN_TEXT_CONTRAST);
        const token_set tokens = make_token_set(value);
        const theme_colour &hovered = tokens.colour(colour_token::GHOST_HOVERED);
        const theme_colour &held = tokens.colour(colour_token::GHOST_HELD);
        const std::array<content_contrast, 3> plain = plain_contents(roles);
        const theme_colour plainBetween = between_oracle(WHITE, hovered, plain);
        CHECK(to_string(plainBetween) == "#f7fafe");
        CHECK(theme_contrast_ratio(roles.strong, plainBetween) < MIN_TEXT_CONTRAST);
        CHECK(to_string(held) == "#fefeff");
        CHECK(theme_contrast_ratio(roles.strong, held) >= MIN_TEXT_CONTRAST);
        CHECK(held == between_oracle(WHITE, hovered, ghost_held_contents(roles)));
        CHECK(lighter(held, hovered));
    }

    TEST_CASE("regression - phase5 images v12-4 a sunken box's press lies MIN_HELD_STEP from rest, away from its ink") {
        // The v12 images: a clear checkbox's box, sunken at rest, took the ghost's least press held, 2.3 to 2.8 from
        // sunken in Midnight, Autumn, Deep Ocean and Aurora (Synthwave 4.2), under MIN_HELD_STEP: the press barely
        // showed. A sunken box (a clear checkbox's, a FIELD dropdown's) has its own press now, SUNKEN_HELD: sunken
        // moved away from its ink to the first fill MIN_HELD_STEP from it, as far as the pole allows (Aurora's #0f1115
        // sunken lies 3.85 from black, its pole), and the ghost's press where sunken lies at the pole (High contrast's
        // black). As built: 4.23, 4.13, 4.06, 3.85 (black), 4.27 and 17.86 from sunken.
        constexpr std::array<std::array<std::string_view, 2>, 6> EXPECTED = {{
            {"Midnight", "#0e1012"},
            {"Autumn", "#080604"},
            {"Deep Ocean", "#03080b"},
            {"Aurora", "#000000"},
            {"Synthwave", "#0d0719"},
            {"High contrast", "#2d2700"},
        }};
        for (const std::array<std::string_view, 2> &expected : EXPECTED) {
            const std::string_view name = expected[0];
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const theme_colour &held = tokens.colour(colour_token::SUNKEN_HELD);
            CHECK(to_string(held) == expected[1]);
            const std::array<content_contrast, 2> contents = {{
                {roles.strong, MIN_TEXT_CONTRAST},
                {roles.muted, MIN_TEXT_CONTRAST},
            }};
            CHECK(keeps_all(held, contents));
            const f64 step = theme_colour_difference(roles.sunken, held);
            CAPTURE(step);
            const f64 ghost = theme_colour_difference(roles.sunken, tokens.colour(colour_token::GHOST_HELD));
            const bool shortBefore = name == "Midnight" || name == "Autumn" || name == "Deep Ocean" || name == "Aurora";
            CHECK((ghost < MIN_HELD_STEP) == shortBefore);
            if (name == "High contrast") {
                // Sunken is black, the pole away from its white ink: the ghost's press, between it and the hover.
                CHECK(roles.sunken == BLACK);
                CHECK(held == tokens.colour(colour_token::GHOST_HELD));
                CHECK(step >= MIN_HELD_STEP);
                continue;
            }
            // Away from the light ink, darker, by MIN_HELD_STEP, or as far as black where black lies nearer.
            CHECK(lighter(roles.sunken, held));
            CHECK(held == held_oracle(roles.sunken, BLACK, SUNKEN_HELD_MIX, contents));
            CHECK((step >= MIN_HELD_STEP || held == BLACK));
            CHECK(step >= MIN_STATE_STEP);
            CHECK(step > ghost);
            // The least such press: the step of the way before it lies under MIN_HELD_STEP from sunken.
            if (held != BLACK) {
                u32 at = 0;
                for (u32 part = 1; part <= ACCENT_FILL_STEPS && at == 0; ++part) {
                    const f32 amount = static_cast<f32>(part) / static_cast<f32>(ACCENT_FILL_STEPS);
                    at = mix_theme_colours(roles.sunken, BLACK, amount) == held ? part : 0;
                }
                REQUIRE(at > 0);
                const f32 before = static_cast<f32>(at - 1) / static_cast<f32>(ACCENT_FILL_STEPS);
                CHECK(theme_colour_difference(roles.sunken, mix_theme_colours(roles.sunken, BLACK, before)) <
                  MIN_HELD_STEP);
            }
        }
    }

    TEST_CASE("make_token_set - a sunken box's press in user themes: lighter under dark text, between at the pole") {
        // A light user theme (dark text on light surfaces): the press lightens sunken, away from its dark ink, by
        // MIN_HELD_STEP. With sunken white, the pole itself, no step that way shows: the ghost's press, which goes
        // between white and the ghost's hover.
        theme value = builtin("Midnight");
        value.colours.panel = colour("#f4f5f7");
        value.colours.head = colour("#e9ebef");
        value.colours.sunken = colour("#e2e4e8");
        value.colours.menu = colour("#ffffff");
        value.colours.control = colour("#ffffff");
        value.colours.controlLine = colour("#c3c7cf");
        value.colours.text = colour("#1d2026");
        value.colours.strong = colour("#0b0c0e");
        value.colours.muted = colour("#4f5562");
        value.colours.faint = colour("#6f7682");
        value.colours.play = colour("#a35f00");
        value.colours.accentSoft = colour("#c9dafc");
        const theme_colours &roles = value.colours;
        const std::array<content_contrast, 2> contents = {{
            {roles.strong, MIN_TEXT_CONTRAST},
            {roles.muted, MIN_TEXT_CONTRAST},
        }};
        const token_set light = make_token_set(value);
        const theme_colour &held = light.colour(colour_token::SUNKEN_HELD);
        CHECK(lighter(held, roles.sunken));
        CHECK(theme_colour_difference(roles.sunken, held) >= MIN_HELD_STEP);
        CHECK(held == held_oracle(roles.sunken, WHITE, SUNKEN_HELD_MIX, contents));
        CHECK(keeps_all(held, contents));

        value.colours.sunken = WHITE;
        const token_set white = make_token_set(value);
        const theme_colour &atPole = white.colour(colour_token::SUNKEN_HELD);
        CHECK(atPole == white.colour(colour_token::GHOST_HELD));
        CHECK(theme_colour_difference(WHITE, atPole) >= MIN_STATE_STEP);
        CHECK(keeps_all(atPole, contents));
    }

    TEST_CASE("regression - the warning and error tones step under their own colours, kept at 4.5:1") {
        // They took the ghost's steps, whose hover keeps a plain control's contents: error had 4.44:1 on it in
        // Midnight and 4.24:1 in High contrast. ALERT_HOVERED and ALERT_HELD are the ghost's steps derived under
        // warning and error: hovered control towards accentSoft as far as both keep 4.5:1, held the ghost's press
        // from the surfaces they sit on. Where error already read on the ghost's hover, they are the ghost's.
        constexpr std::array<std::array<std::string_view, 3>, 6> EXPECTED = {{
            {"Midnight", "#2b3445", "#131417"},
            {"Autumn", "#3d2619", "#130f0d"},
            {"Deep Ocean", "#0f2f40", "#091014"},
            {"Aurora", "#24233a", "#0a0b0c"},
            {"Synthwave", "#321843", "#100c1c"},
            {"High contrast", "#393300", "#282400"},
        }};
        for (const std::array<std::string_view, 3> &expected : EXPECTED) {
            const std::string_view name = expected[0];
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const std::array<content_contrast, 2> contents = alert_contents(roles);
            const theme_colour &ghostHovered = tokens.colour(colour_token::GHOST_HOVERED);
            const theme_colour &hovered = tokens.colour(colour_token::ALERT_HOVERED);
            const theme_colour &held = tokens.colour(colour_token::ALERT_HELD);
            CHECK(to_string(hovered) == expected[1]);
            CHECK(to_string(held) == expected[2]);
            const bool fellShort = name == "Midnight" || name == "High contrast";
            CHECK((theme_contrast_ratio(roles.error, ghostHovered) < MIN_TEXT_CONTRAST) == fellShort);
            CHECK(hovered == kept_mix(roles.control, roles.accentSoft, GHOST_HOVERED_MIX, contents));
            CHECK((hovered == ghostHovered) == !fellShort);
            CHECK(keeps_all(hovered, contents));
            CHECK(keeps_all(held, contents));
            if (name == "High contrast") {
                CHECK(held == between_oracle(BLACK, hovered, contents));
            } else {
                CHECK(held == tokens.colour(colour_token::GHOST_HELD));
                check_ghost_held_on_every_surface(
                  roles,
                  tokens.colour(colour_token::POPUP),
                  hovered,
                  held,
                  contents,
                  true
                );
            }
        }
    }

    TEST_CASE("regression - a framed error button is filled at rest, a slight red apart from a disabled button") {
        // It was an outline alone, which read as disabled. Values from an independent model of the rule.
        constexpr std::array<std::array<std::string_view, 4>, 6> EXPECTED = {{
            {"Midnight", "#3d1a1a", "#542424", "#2b1212"},
            {"Autumn", "#3d1a1a", "#542424", "#2b1212"},
            {"Deep Ocean", "#3d1a1a", "#542424", "#2b1212"},
            {"Aurora", "#3d1a1a", "#542424", "#2b1212"},
            {"Synthwave", "#3d1a1a", "#542424", "#2b1212"},
            {"High contrast", "#3d1a1a", "#542424", "#2b1212"},
        }};
        for (const std::array<std::string_view, 4> &expected : EXPECTED) {
            CAPTURE(expected[0]);
            const token_set tokens = make_token_set(builtin(expected[0]));
            CHECK(to_string(tokens.colour(colour_token::ERROR_SOFT)) == expected[1]);
            CHECK(to_string(tokens.colour(colour_token::ERROR_HOVERED)) == expected[2]);
            CHECK(to_string(tokens.colour(colour_token::ERROR_HELD)) == expected[3]);
        }
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const std::array<content_contrast, 1> contents = {{{roles.error, MIN_TEXT_CONTRAST}}};
            const theme_colour &rest = tokens.colour(colour_token::ERROR_SOFT);
            CHECK(rest == kept_mix(BLACK, roles.error, ERROR_SOFT_MIX, contents));
            // Seen on the surfaces a framed button sits on, and never taken for the disabled fill (control).
            for (const theme_colour &surface : {roles.panel, roles.head, roles.control}) {
                CHECK(theme_colour_difference(rest, surface) >= 2.0 * MIN_HELD_STEP);
            }
        }
        // A dark error on a light panel: the fill lies on white's side, its label still readable.
        theme light = builtin("Midnight");
        light.colours.panel = WHITE;
        light.colours.head = WHITE;
        light.colours.error = {153, 0, 0, 255};
        const token_set tokens = make_token_set(light);
        const theme_colour &pale = tokens.colour(colour_token::ERROR_SOFT);
        CHECK(lighter(pale, light.colours.error));
        CHECK(theme_contrast_ratio(light.colours.error, pale) >= MIN_TEXT_CONTRAST);
        CHECK(pale == mix_theme_colours(WHITE, light.colours.error, ERROR_SOFT_MIX));
    }

    TEST_CASE("make_token_set - a popup stands apart from panel, its edge and rules from both, in every built-in") {
        // 3.16.12 (the phase 2 checkpoint's images): the popups used the theme's menu, 1.27 to 3.15 from panel (0 in
        // High contrast), with line2 edges and separators 1.19 (Midnight) and 1.95 (Aurora) from it. POPUP is panel
        // lifted towards its text by the least step that shows; POPUP_LINE is line2, which shows on both sides in
        // every built-in. Values from an independent model of the rule.
        constexpr std::array<std::array<std::string_view, 3>, 6> EXPECTED = {{
            {"Midnight", "#24272d", "#15171b"},
            {"Autumn", "#281f1b", "#120c09"},
            {"Deep Ocean", "#13212b", "#040c12"},
            {"Aurora", "#1b1d22", "#0b0c0f"},
            {"Synthwave", "#201736", "#0d0718"},
            {"High contrast", "#0d0d0d", "#5c5c5c"},
        }};
        for (const std::array<std::string_view, 3> &expected : EXPECTED) {
            const std::string_view name = expected[0];
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const token_set tokens = make_token_set(value);
            const theme_colour &popup = tokens.colour(colour_token::POPUP);
            const theme_colour &edge = tokens.colour(colour_token::POPUP_LINE);
            CHECK(to_string(popup) == expected[1]);
            CHECK(to_string(edge) == expected[2]);
            CHECK(edge == roles.line2);
            // The theme's menu did not stand apart: too near panel, or on the side away from the text.
            const bool menuNear = theme_colour_difference(roles.menu, roles.panel) < MIN_STATE_STEP;
            CHECK((menuNear || lighter(roles.panel, roles.menu)));
            // Raised from panel towards the text, by the least step of 1/255 of the way to white that shows.
            CHECK(theme_colour_difference(popup, roles.panel) >= MIN_STATE_STEP);
            CHECK(lighter(popup, roles.panel));
            const auto lift = [&roles](u32 step) {
                return mix_theme_colours(roles.panel, WHITE, static_cast<f32>(step) / 255.0f);
            };
            u32 step = 1;
            while (step <= ACCENT_FILL_STEPS && lift(step) != popup) {
                ++step;
            }
            REQUIRE(step <= ACCENT_FILL_STEPS);
            const theme_colour before = lift(step - 1);
            CHECK(theme_colour_difference(before, roles.panel) < MIN_STATE_STEP);
            // Everything a popup draws keeps the contrast class it has on panel.
            for (const content_contrast &content : popup_contents(roles)) {
                CAPTURE(to_string(content.colour));
                CHECK(theme_contrast_ratio(content.colour, popup) >= content.minimum);
            }
            // The edge and a menu's separators show inside and outside the edge.
            CHECK(theme_colour_difference(edge, popup) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(edge, roles.panel) >= MIN_STATE_STEP);
            // A menu's rows still step visibly on it: hovered and held.
            CHECK(theme_colour_difference(tokens.colour(colour_token::GHOST_HOVERED), popup) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(tokens.colour(colour_token::GHOST_HELD), popup) >= MIN_STATE_STEP);
        }
    }

    TEST_CASE("make_token_set - the shade is black at the least opacity that dims panel by MIN_HELD_STEP") {
        // A modal's dim and a popup's shadow (3.16.12): line2 before, which greyed High contrast's black workspace to
        // #212121 and haloed its popups, and lightened Midnight's menu bar. Black lightens nothing it covers.
        constexpr std::array<std::pair<std::string_view, u32>, 6> EXPECTED = {{
            {"Midnight", 0x62}, {"Autumn", 0x59}, {"Deep Ocean", 0x59}, {"Aurora", 0x9c}, {"Synthwave", 0x59},
            {"High contrast", 0xb3},
        }};
        const u8 least = static_cast<u8>(std::lround(SHADE_MIN_OPACITY * 255.0f));
        const u8 most = static_cast<u8>(std::lround(SHADE_MAX_OPACITY * 255.0f));
        for (const auto &[name, alpha] : EXPECTED) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const theme_colour shade = make_token_set(value).colour(colour_token::SHADE);
            CHECK(shade == theme_colour{0, 0, 0, static_cast<u8>(alpha)});
            CHECK(shade.a >= least);
            CHECK(shade.a <= most);
            // Never lighter, in any channel, than what it covers.
            for (const theme_colour &covered : covered_colours(value)) {
                const theme_colour dimmed = under(covered, shade);
                CHECK(dimmed.r <= covered.r);
                CHECK(dimmed.g <= covered.g);
                CHECK(dimmed.b <= covered.b);
            }
            const auto dim = [&roles](u8 opacity) {
                return mix_theme_colours(roles.panel, BLACK, static_cast<f32>(opacity) / 255.0f);
            };
            if (name == "High contrast") {
                // A black panel: no opacity dims it, so the most, which dims what is drawn on it.
                CHECK(shade.a == most);
                CHECK(dim(shade.a) == BLACK);
                continue;
            }
            CHECK(theme_colour_difference(roles.panel, dim(shade.a)) >= MIN_HELD_STEP);
            if (shade.a > least) {
                CHECK(theme_colour_difference(roles.panel, dim(static_cast<u8>(shade.a - 1))) < MIN_HELD_STEP);
            }
        }
    }

    TEST_CASE("make_token_set - a user popup: a raised menu kept, a text at its floor sinks it, an edge shows") {
        theme value = builtin("Midnight");
        const theme_colour lifted = make_token_set(value).colour(colour_token::POPUP);

        // A menu raised towards the text and standing apart, with every text kept on it: the theme's own choice.
        value.colours.menu = colour("#262a31");
        CHECK(make_token_set(value).colour(colour_token::POPUP) == value.colours.menu);
        // Raised too far for faint to stay a hint on it: panel lifted instead.
        value.colours.menu = colour("#3a3f48");
        REQUIRE(theme_contrast_ratio(value.colours.faint, value.colours.menu) < MIN_FAINT_CONTRAST);
        CHECK(make_token_set(value).colour(colour_token::POPUP) == lifted);
        value.colours.menu = builtin("Midnight").colours.menu;

        // A text just at 4.5:1 on panel leaves no lift towards it: the popup steps the other way, darker, as far as
        // shows, and every text keeps its class (rising, away from the text).
        value.colours.text = colour("#878787");
        REQUIRE(theme_contrast_ratio(value.colours.text, value.colours.panel) < 4.6);
        const token_set sunk = make_token_set(value);
        const theme_colour &popup = sunk.colour(colour_token::POPUP);
        CHECK(to_string(popup) == "#171a1f");
        CHECK(lighter(value.colours.panel, popup));
        CHECK(theme_colour_difference(popup, value.colours.panel) >= MIN_STATE_STEP);
        for (const content_contrast &content : popup_contents(value.colours)) {
            CHECK(theme_contrast_ratio(content.colour, popup) >= content.minimum);
        }
        value = builtin("Midnight");

        // A line2 that is the panel's colour: the edge moves away from the text, darker, until it shows on both sides.
        value.colours.line2 = value.colours.panel;
        const token_set flat = make_token_set(value);
        const theme_colour &edge = flat.colour(colour_token::POPUP_LINE);
        CHECK(to_string(edge) == "#171a1f");
        CHECK(lighter(value.colours.panel, edge));
        CHECK(theme_colour_difference(edge, flat.colour(colour_token::POPUP)) >= MIN_STATE_STEP);
        CHECK(theme_colour_difference(edge, value.colours.panel) >= MIN_STATE_STEP);

        // All black, edge included: nothing lies darker, so the edge lightens until it shows on the raised popup.
        for (theme_colour theme_colours::*role : {&theme_colours::panel, &theme_colours::head, &theme_colours::sunken,
                                                  &theme_colours::tabbar, &theme_colours::menu, &theme_colours::line2,
                                                  &theme_colours::control}) {
            value.colours.*role = BLACK;
        }
        value.colours.text = WHITE;
        value.colours.muted = colour("#e0e0e0");
        value.colours.faint = colour("#c4c4c4");
        const token_set black = make_token_set(value);
        CHECK(to_string(black.colour(colour_token::POPUP)) == "#0d0d0d");
        CHECK(to_string(black.colour(colour_token::POPUP_LINE)) == "#161616");
        CHECK(theme_colour_difference(black.colour(colour_token::POPUP_LINE), BLACK) >= MIN_STATE_STEP);
        CHECK(black.colour(colour_token::SHADE) == theme_colour{0, 0, 0, 179});
    }

    TEST_CASE("make_token_set - a light user theme's popup lies whiter than its panel, away from its dark text") {
        // Dark text on a pale panel: a lift towards the text would take its faint hint under its class at once, so
        // the popup steps towards white, the light theme's raised look, and the shade dims the pale panel lightly.
        theme value = builtin("Midnight");
        value.colours.panel = colour("#eceef1");
        value.colours.head = colour("#e2e5ea");
        value.colours.sunken = WHITE;
        value.colours.menu = WHITE;
        value.colours.control = WHITE;
        value.colours.text = colour("#1d2026");
        value.colours.strong = colour("#0f1115");
        value.colours.muted = colour("#5b6270");
        value.colours.faint = colour("#8a909c");
        value.colours.line2 = colour("#c8ccd3");
        const token_set tokens = make_token_set(value);
        const theme_colour &popup = tokens.colour(colour_token::POPUP);
        CHECK(to_string(popup) == "#f6f7f8");
        CHECK(lighter(popup, value.colours.panel));
        CHECK(theme_colour_difference(popup, value.colours.panel) >= MIN_STATE_STEP);
        for (const content_contrast &content : popup_contents(value.colours)) {
            CAPTURE(to_string(content.colour));
            CHECK(theme_contrast_ratio(content.colour, popup) >= content.minimum);
        }
        CHECK(tokens.colour(colour_token::POPUP_LINE) == value.colours.line2);
        CHECK(tokens.colour(colour_token::SHADE) == theme_colour{0, 0, 0, 0x59});
    }

    TEST_CASE("make_token_set - disabled text keeps faint's contrast class on every surface it sits on") {
        // Expected per built-in: the disabled text, and the disabled edge (3.16.4 as built).
        constexpr std::array<std::array<std::string_view, 3>, 6> EXPECTED = {{
            {"Midnight", "#6f7682", "#30343d"},
            {"Autumn", "#7e6959", "#362820"},
            {"Deep Ocean", "#527485", "#152e3e"},
            {"Aurora", "#646c7b", "#252832"},
            {"Synthwave", "#766293", "#2e1d4f"},
            {"High contrast", "#898989", "#6d6d6d"},
        }};
        for (const std::array<std::string_view, 3> &expected : EXPECTED) {
            const std::string_view name = expected[0];
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            const theme_colours &roles = value.colours;
            const theme_colour &text = tokens.colour(colour_token::DISABLED_TEXT);
            CHECK(to_string(text) == expected[1]);
            CHECK(to_string(tokens.colour(colour_token::DISABLED_LINE)) == expected[2]);
            // The rest looks keep their roles.
            CHECK(tokens.colour(colour_token::FAINT) == roles.faint);
            CHECK(tokens.colour(colour_token::CONTROL_LINE) == roles.controlLine);

            // On panel, head, sunken, control (a framed button's label) and the popup surface the class faint has
            // there holds.
            for (const theme_colour &surface : content_surfaces(roles, tokens.colour(colour_token::POPUP))) {
                CAPTURE(to_string(surface));
                CHECK(theme_contrast_ratio(text, surface) >= class_floor(roles.faint, surface));
            }
            // Never brighter than faint, never nearer the text than faint is.
            CHECK(theme_contrast_ratio(text, roles.panel) <= theme_contrast_ratio(roles.faint, roles.panel));
            CHECK(theme_contrast_ratio(roles.text, text) >= theme_contrast_ratio(roles.text, roles.faint));
            // Dimmed wherever faint has room above its class on every surface: only Midnight's faint (2.98:1 on its
            // control) has none.
            if (name == "Midnight") {
                CHECK(text == roles.faint);
                CHECK(theme_contrast_ratio(roles.faint, roles.control) < MIN_FAINT_CONTRAST);
            } else {
                CHECK(theme_contrast_ratio(text, roles.panel) < theme_contrast_ratio(roles.faint, roles.panel));
            }
        }
    }

    TEST_CASE("make_token_set - the disabled edge shows on the control fill, the panel and a field, dimmer than rest") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const theme_colour line = make_token_set(value).colour(colour_token::DISABLED_LINE);
            CAPTURE(to_string(line));
            // Seen at a glance against the edge at rest, a disabled framed button's own fill (control) and what lies
            // around it: the panel, the toolbar's head and a sunken field.
            const std::array<theme_colour, 5> neighbours = {
                roles.controlLine, roles.control, roles.panel, roles.head, roles.sunken,
            };
            for (const theme_colour &neighbour : neighbours) {
                CAPTURE(to_string(neighbour));
                CHECK(theme_colour_difference(line, neighbour) >= MIN_STATE_STEP);
            }
            CHECK(theme_contrast_ratio(line, roles.panel) < theme_contrast_ratio(roles.controlLine, roles.panel));
        }
    }

    TEST_CASE("regression - Midnight's disabled edge is not its control colour") {
        // Half way from Midnight's controlLine #363b45 to its panel #1d2026 lies exactly its control #2a2e36, so a
        // disabled framed button, ticked checkbox or toggle that is on lost its edge (CIEDE2000 0).
        const theme &value = builtin("Midnight");
        const theme_colours &roles = value.colours;
        CHECK(mix_theme_colours(roles.controlLine, roles.panel, DISABLED_LINE_MIX) == roles.control);
        const theme_colour line = make_token_set(value).colour(colour_token::DISABLED_LINE);
        CHECK(line != roles.control);
        CHECK(theme_colour_difference(line, roles.control) >= MIN_STATE_STEP);
        // Aurora's half-way edge was 1.65 from its control fill.
        const theme &aurora = builtin("Aurora");
        const theme_colours &auroraRoles = aurora.colours;
        const theme_colour halfWay = mix_theme_colours(auroraRoles.controlLine, auroraRoles.panel, DISABLED_LINE_MIX);
        CHECK(theme_colour_difference(halfWay, auroraRoles.control) < MIN_STATE_STEP);
        const theme_colour auroraLine = make_token_set(aurora).colour(colour_token::DISABLED_LINE);
        CHECK(theme_colour_difference(auroraLine, auroraRoles.control) >= MIN_STATE_STEP);
    }

    TEST_CASE("make_token_set - High contrast's disabled text is #898989 at 6:1 and its disabled edge #6d6d6d") {
        const theme &value = builtin("High contrast");
        const token_set tokens = make_token_set(value);
        const theme_colours &roles = value.colours;
        // Before, faint was the disabled content: #c4c4c4, 1.74:1 from the white text, with the #d9d9d9 edges at full
        // strength, so the disabled column looked like the rest one.
        CHECK(theme_contrast_ratio(roles.text, roles.faint) < 2.0);
        const theme_colour &text = tokens.colour(colour_token::DISABLED_TEXT);
        const theme_colour &line = tokens.colour(colour_token::DISABLED_LINE);
        CHECK(to_string(text) == "#898989");
        CHECK(to_string(line) == "#6d6d6d");
        CHECK(theme_contrast_ratio(roles.text, text) >= DIMMED_FROM_TEXT);
        CHECK(theme_contrast_ratio(roles.controlLine, line) >= DIMMED_FROM_TEXT);
        // Still body text on every surface a disabled widget sits on.
        for (const theme_colour &surface : content_surfaces(roles, tokens.colour(colour_token::POPUP))) {
            CAPTURE(to_string(surface));
            CHECK(theme_contrast_ratio(text, surface) >= MIN_TEXT_CONTRAST);
        }
        CHECK(theme_contrast_ratio(text, roles.panel) == doctest::Approx(6.0).epsilon(0.01));
    }

    TEST_CASE("make_token_set - disabled text stays in faint's class per surface, and a faint below it stays faint") {
        theme value = builtin("Midnight");
        const theme_colours roles = value.colours;
        // A faint at body strength on panel, sunken and the popup surface (5.29, 5.53 and 4.85:1) and head (4.67:1)
        // but a hint on control (4.42:1) dims until the popup surface, the nearest, reaches 4.5:1; the plain mix would
        // drop it to 3.32:1 on panel.
        value.colours.faint = colour("#8e939d");
        const token_set strong = make_token_set(value);
        const theme_colour &popup = strong.colour(colour_token::POPUP);
        const theme_colour bodyStrength = strong.colour(colour_token::DISABLED_TEXT);
        CHECK(to_string(bodyStrength) == "#8c919b");
        for (const theme_colour &surface : {roles.panel, roles.sunken, roles.head, popup}) {
            CHECK(theme_contrast_ratio(bodyStrength, surface) >= MIN_TEXT_CONTRAST);
        }
        CHECK(theme_contrast_ratio(bodyStrength, roles.control) >= MIN_FAINT_CONTRAST);
        const theme_colour plain = mix_theme_colours(value.colours.faint, roles.panel, DISABLED_TEXT_MIX);
        CHECK(theme_contrast_ratio(plain, roles.panel) < MIN_TEXT_CONTRAST);
        // A faint just at body strength on the popup surface (4.61:1) leaves the least dimming no room there: it stays
        // faint, which keeps every class (the popup surface is raised only as far as faint keeps its class on it).
        value.colours.faint = colour("#8a8f99");
        const token_set edge = make_token_set(value);
        CHECK(edge.colour(colour_token::DISABLED_TEXT) == value.colours.faint);
        CHECK(theme_contrast_ratio(value.colours.faint, edge.colour(colour_token::POPUP)) >= MIN_TEXT_CONTRAST);
        // Midnight's own faint is a hint on panel (3.57:1) but below even that on control (2.98:1): it is not dimmed,
        // as the label of a disabled framed button would fall to 2.51:1 on its fill.
        CHECK(make_token_set(builtin("Midnight")).colour(colour_token::DISABLED_TEXT) == roles.faint);
        // A faint below 3:1 everywhere (a theme that skipped validate_theme) is not dimmed further.
        value.colours.faint = colour("#5f646d");
        CHECK(make_token_set(value).colour(colour_token::DISABLED_TEXT) == value.colours.faint);
    }

    TEST_CASE("regression - phase5 review a white control under black text is pressed apart from panel and head") {
        // A light user theme: the control at white, the pole away from its black text, so its held step lay between
        // rest and hovered (#f7fafd), 2.05 from the panel and 3.35 from the head in CIEDE2000, and a pressed white
        // button read as the panel's colour. Its press goes past the hovered fill towards the ink instead.
        theme value = builtin("Midnight");
        value.colours.panel = colour("#f5f5f5");
        value.colours.head = colour("#ececec");
        value.colours.sunken = colour("#e8e8e8");
        value.colours.control = colour("#ffffff");
        value.colours.controlLine = colour("#c4c4c4");
        value.colours.text = colour("#1f1f1f");
        value.colours.strong = colour("#000000");
        value.colours.muted = colour("#545454");
        value.colours.faint = colour("#6b6b6b");
        value.colours.accent = colour("#0b5cd5");
        value.colours.accentSoft = colour("#dfe8f5");
        value.colours.accentText = colour("#ffffff");
        value.colours.play = colour("#1a7f37");
        const theme_colours &roles = value.colours;
        const token_set tokens = make_token_set(value);
        const theme_colour &rest = tokens.colour(colour_token::CONTROL);
        const theme_colour &hovered = tokens.colour(colour_token::CONTROL_HOVERED);
        const theme_colour &held = tokens.colour(colour_token::CONTROL_HELD);
        REQUIRE(rest == WHITE);
        // The hovered fill moves towards the ink, darker; the press is further that way still.
        CHECK(lighter(rest, hovered));
        CHECK(lighter(hovered, held));
        CHECK(theme_colour_difference(held, roles.panel) >= MIN_HELD_STEP);
        CHECK(theme_colour_difference(held, roles.head) >= MIN_HELD_STEP);
        CHECK(theme_colour_difference(held, hovered) >= MIN_STATE_STEP);
        // Its contents keep their contrast on it.
        CHECK(theme_contrast_ratio(roles.text, held) >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(roles.muted, held) >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(roles.play, held) >= MIN_ICON_CONTRAST);
        // The oracle's first such fill, k / ACCENT_FILL_STEPS of the way from hovered to black.
        const std::array<content_contrast, 3> contents = {{
            {roles.text, MIN_TEXT_CONTRAST},
            {roles.muted, MIN_TEXT_CONTRAST},
            {roles.play, MIN_ICON_CONTRAST},
        }};
        const theme_colour between = mix_theme_colours(rest, hovered, HELD_BETWEEN_LEAST_MIX);
        CHECK(held == held_apart_oracle(rest, hovered, between, roles, contents, false));
        CHECK(theme_colour_difference(between, roles.panel) < MIN_HELD_STEP);
    }

    TEST_CASE("derive_state_steps - the families' steps, the ink's pole and the between fallback") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            for (const state_family &family : families_of(value.colours)) {
                CAPTURE(family.name);
                const state_steps steps = derive_state_steps(
                  tokens.colour(family.rest),
                  family.partner,
                  family.hoveredMix,
                  family.heldMix,
                  family.drawn()
                );
                CHECK(steps.hovered == tokens.colour(family.hovered));
                if (family.name == "control") {
                    const theme_colour held = held_apart_oracle(
                      tokens.colour(family.rest),
                      steps.hovered,
                      steps.held,
                      value.colours,
                      family.drawn()
                    );
                    CHECK(held == tokens.colour(family.held));
                } else {
                    CHECK(steps.held == tokens.colour(family.held));
                }
            }
        }
        // The plain mix towards the partner under the pointer, the held mix towards black (Midnight's controls under
        // their text alone).
        const theme_colours &midnight = builtin("Midnight").colours;
        const state_steps plain = derive_state_steps(
          midnight.control,
          midnight.accentSoft,
          CONTROL_HOVERED_MIX,
          CONTROL_HELD_MIX,
          midnight.text
        );
        CHECK(plain.hovered == readable_mix(midnight.control, midnight.accentSoft, CONTROL_HOVERED_MIX, midnight.text));
        CHECK(plain.hovered == mix_theme_colours(midnight.control, midnight.accentSoft, CONTROL_HOVERED_MIX));
        CHECK(plain.held == mix_theme_colours(midnight.control, BLACK, CONTROL_HELD_MIX));
        CHECK(to_string(plain.held) == "#1b1e23");
        // A partner on the far side of rest from the ink (black under white text) never takes the hover: it goes
        // towards white instead. Before, the navy went towards black hovered (#2a3863) and held between (#2d3c6a).
        const theme_colour navy = colour("#304070");
        constexpr f32 FAR_HOVERED_MIX = 0.12f;
        constexpr f32 FAR_HELD_MIX = 0.2f;
        const state_steps farPartner = derive_state_steps(navy, BLACK, FAR_HOVERED_MIX, FAR_HELD_MIX, WHITE);
        CHECK(farPartner.hovered == mix_theme_colours(navy, WHITE, INK_HOVERED_MIX));
        CHECK(farPartner.held == mix_theme_colours(navy, BLACK, FAR_HELD_MIX));
        CHECK(to_string(farPartner.hovered) == "#495781");
        // One yellow for rest and partner under black text: hovered steps towards the black, held towards white.
        const theme_colour yellow = colour("#ffe100");
        const state_steps inked = derive_state_steps(yellow, yellow, SELECTED_HOVERED_MIX, SELECTED_HELD_MIX, BLACK);
        CHECK(to_string(inked.hovered) == "#e0c600");
        CHECK(to_string(inked.held) == "#ffea4d");
        // Autumn's persist pill, whose text is persist itself: the held mix towards persist stopped beside hovered
        // and held went between rest and hovered (#31431c, darker than hovered). Now it goes away from the text.
        const theme_colours &autumn = builtin("Autumn").colours;
        const state_steps persist = derive_state_steps(
          autumn.persistSoft,
          autumn.persist,
          TONE_HOVERED_MIX,
          TONE_HELD_MIX,
          autumn.persist
        );
        CHECK(to_string(persist.hovered) == "#374b20");
        CHECK(to_string(persist.held) == "#1d2910");
        CHECK(persist.held == mix_theme_colours(autumn.persistSoft, BLACK, TONE_HELD_MIX));
        const f64 persistAtRest = theme_contrast_ratio(autumn.persist, autumn.persistSoft);
        CHECK(theme_contrast_ratio(autumn.persist, persist.held) > persistAtRest);
        CHECK(theme_colour_difference(autumn.persistSoft, persist.held) >= MIN_HELD_STEP);
        // High contrast's black control under white text cannot move away from it: held goes between.
        const theme_colours &contrast = builtin("High contrast").colours;
        const std::array<content_contrast, 3> plainContents = plain_contents(contrast);
        const state_steps between = derive_state_steps(
          contrast.control,
          contrast.accentSoft,
          CONTROL_HOVERED_MIX,
          CONTROL_HELD_MIX,
          plainContents
        );
        CHECK(to_string(between.hovered) == "#6c6000");
        CHECK(to_string(between.held) == "#4c4300");
        CHECK(between.held == kept_mix(contrast.control, between.hovered, HELD_BETWEEN_MIX, plainContents));
        CHECK(between.held == between_oracle(contrast.control, between.hovered, plainContents));
    }

    TEST_CASE("derive_state_steps - several contents each keep their minimum, the nearest one turns a step around") {
        // Midnight's plain control under its text, its muted detail and the Play icon: the detail stops the hovered
        // mix at 14 of its 20 steps (4.52:1), where the text alone took the whole mix. One step further it would fall
        // to 4.46:1.
        const theme_colours &midnight = builtin("Midnight").colours;
        const std::array<content_contrast, 3> plainContents = plain_contents(midnight);
        const state_steps kept = derive_state_steps(
          midnight.control,
          midnight.accentSoft,
          CONTROL_HOVERED_MIX,
          CONTROL_HELD_MIX,
          plainContents
        );
        CHECK(to_string(kept.hovered) == "#2c3850");
        CHECK(theme_contrast_ratio(midnight.muted, kept.hovered) >= MIN_TEXT_CONTRAST);
        const f32 further = CONTROL_HOVERED_MIX * 15.0f / static_cast<f32>(READABLE_MIX_STEPS);
        const theme_colour past = mix_theme_colours(midnight.control, midnight.accentSoft, further);
        CHECK(theme_contrast_ratio(midnight.muted, past) < MIN_TEXT_CONTRAST);
        // Held goes away from all three, so it takes its whole mix; before, the detail stopped it beside hovered and
        // it went between (#2b3343).
        CHECK(to_string(kept.held) == "#1b1e23");
        CHECK(theme_contrast_ratio(midnight.muted, kept.held) > theme_contrast_ratio(midnight.muted, midnight.control));
        CHECK(theme_colour_difference(midnight.control, kept.held) >= MIN_HELD_STEP);

        // One text through either overload is one rule; without contents the plain mixes, the ink on the side of the
        // pole further from the fill.
        const std::array<content_contrast, 1> text = {{{midnight.text, MIN_TEXT_CONTRAST}}};
        const state_steps throughSpan = derive_state_steps(
          midnight.control,
          midnight.accentSoft,
          CONTROL_HOVERED_MIX,
          CONTROL_HELD_MIX,
          text
        );
        const state_steps throughText = derive_state_steps(
          midnight.control,
          midnight.accentSoft,
          CONTROL_HOVERED_MIX,
          CONTROL_HELD_MIX,
          midnight.text
        );
        CHECK(throughSpan.hovered == throughText.hovered);
        CHECK(throughSpan.held == throughText.held);
        const state_steps bare = derive_state_steps(
          midnight.control,
          midnight.accentSoft,
          CONTROL_HOVERED_MIX,
          CONTROL_HELD_MIX,
          std::span<const content_contrast>()
        );
        CHECK(bare.hovered == mix_theme_colours(midnight.control, midnight.accentSoft, CONTROL_HOVERED_MIX));
        CHECK(bare.held == mix_theme_colours(midnight.control, BLACK, CONTROL_HELD_MIX));
        // Without contents a yellow's ink side is black's: a mix towards itself shows nothing, so hovered steps towards
        // black and held towards white.
        const theme_colour yellow = colour("#ffe100");
        const state_steps bareInk = derive_state_steps(
          yellow,
          yellow,
          SELECTED_HOVERED_MIX,
          SELECTED_HELD_MIX,
          std::span<const content_contrast>()
        );
        CHECK(bareInk.hovered == mix_theme_colours(yellow, BLACK, INK_HOVERED_MIX));
        CHECK(bareInk.held == mix_theme_colours(yellow, WHITE, SELECTED_HELD_MIX));
        CHECK(to_string(bareInk.hovered) == "#e0c600");
        CHECK(to_string(bareInk.held) == "#ffea4d");

        // A grey fill under a black icon (4.69:1 of its 3) and white text (4.48:1 of its 4.5): the white text, the
        // content nearest its minimum though listed second, puts the ink on the light side, where it has no room, so
        // both steps lift away from it, towards black, as far as the black icon keeps 3:1.
        const theme_colour grey = colour("#777777");
        const std::array<content_contrast, 2> both = {{{BLACK, MIN_ICON_CONTRAST}, {WHITE, MIN_TEXT_CONTRAST}}};
        const state_steps darker = derive_state_steps(grey, grey, SELECTED_HOVERED_MIX, SELECTED_HELD_MIX, both);
        CHECK(to_string(darker.hovered) == "#5a5a5a");
        CHECK(theme_contrast_ratio(WHITE, darker.hovered) >= MIN_TEXT_CONTRAST);
        CHECK(theme_contrast_ratio(BLACK, darker.hovered) >= MIN_ICON_CONTRAST);
        // With the black icon alone, it is the nearest and the ink is dark: hovered darkens towards it, as far as it
        // keeps 3:1, and held lightens.
        const std::array<content_contrast, 1> icon = {{{BLACK, MIN_ICON_CONTRAST}}};
        const state_steps inked = derive_state_steps(grey, grey, SELECTED_HOVERED_MIX, SELECTED_HELD_MIX, icon);
        CHECK(to_string(inked.hovered) == "#696969");
        CHECK(to_string(inked.held) == "#a0a0a0");
        CHECK(theme_contrast_ratio(BLACK, inked.hovered) >= MIN_ICON_CONTRAST);
        CHECK(theme_contrast_ratio(BLACK, inked.hovered) < theme_contrast_ratio(BLACK, grey));
    }

    TEST_CASE("make_token_set - sizes scale to whole pixels at 100, 125, 150 and 200 percent") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            const theme &value = builtin(name);
            for (const f32 uiScale : {1.0f, 1.25f, 1.5f, 2.0f}) {
                CAPTURE(name);
                CAPTURE(uiScale);
                const token_set tokens = make_token_set(value, uiScale);
                const f32 scale = value.fonts.size / KIT_BASE_FONT_SIZE * uiScale;
                CHECK(tokens.scale == doctest::Approx(scale));
                for (usize index = 0; index < METRIC_COUNT; ++index) {
                    const metric size = static_cast<metric>(index);
                    CAPTURE(to_string(size));
                    const f32 expected = metric_base_value(size) * scale;
                    if (is_radius(size)) {
                        const f32 radius = expected * value.metrics.rounding / MOCKUP_ROUNDING;
                        CHECK(tokens.px(size) == doctest::Approx(radius));
                        continue;
                    }
                    CHECK(tokens.px(size) == std::max(size == metric::LINE_WIDTH || size == metric::OVERLINE ?
                      1.0f : 0.0f, std::round(expected)));
                    CHECK(tokens.px(size) == std::floor(tokens.px(size)));
                }
            }
        }
        // At 100 % with fonts.size 13 the kit draws the mockup's sizes exactly.
        const token_set midnight = make_token_set(builtin("Midnight"));
        CHECK(midnight.px(metric::TOOLBAR) == 40.0f);
        CHECK(midnight.px(metric::LABEL_WIDTH) == 78.0f);
        CHECK(midnight.px(metric::RADIUS_CONTROL) == 5.0f);
        // High contrast rounds its corners at 2 instead of 5.
        const token_set contrast = make_token_set(builtin("High contrast"));
        CHECK(contrast.px(metric::RADIUS_CONTROL) == doctest::Approx(2.0f));
        CHECK(make_token_set(builtin("Midnight"), 1.5f).px(metric::ROW) == 33.0f);
    }

    TEST_CASE("make_token_set - a scale that is not a positive number counts as one, rounding 0 squares the corners") {
        theme value = builtin("Midnight");
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        for (const f32 bad : {0.0f, -2.0f, infinity, nan}) {
            CAPTURE(bad);
            CHECK(make_token_set(value, bad).scale == 1.0f);
            // An unusable fonts.size counts as the base size, so the theme draws at the mockup's sizes.
            theme unusable = builtin("Midnight");
            unusable.fonts.size = bad;
            CHECK(make_token_set(unusable).scale == 1.0f);
            CHECK(make_token_set(unusable).px(metric::TOOLBAR) == 40.0f);
            CHECK(make_token_set(unusable, 1.5f).scale == 1.5f);
        }
        value = builtin("Midnight");
        value.metrics.rounding = 0.0f;
        const token_set square = make_token_set(value);
        for (usize index = 0; index < METRIC_COUNT; ++index) {
            const metric size = static_cast<metric>(index);
            if (is_radius(size)) {
                CAPTURE(to_string(size));
                CHECK(square.px(size) == 0.0f);
            }
        }
        // A tiny scale still draws lines one pixel wide.
        CHECK(make_token_set(builtin("Midnight"), 0.1f).px(metric::LINE_WIDTH) == 1.0f);
    }

    TEST_CASE("kit_scale - fonts.size / 13 x uiScale, clamped, unusable values counting as 13 px and 100 percent") {
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(kit_scale(KIT_BASE_FONT_SIZE, 1.0f) == 1.0f);
        CHECK(kit_scale(19.5f, 1.0f) == doctest::Approx(1.5f));
        CHECK(kit_scale(13.0f, 2.0f) == doctest::Approx(2.0f));
        CHECK(kit_scale(26.0f, 1.25f) == doctest::Approx(2.5f));
        // The extremes valid settings reach: a 32 px theme at 300 % would be 7.38, an 8 px theme at 50 % 0.31.
        const f32 largestUiScale = static_cast<f32>(MAX_UI_SCALE) / 100.0f;
        const f32 smallestUiScale = static_cast<f32>(MIN_UI_SCALE) / 100.0f;
        CHECK(kit_scale(MAX_FONT_SIZE, largestUiScale) == MAX_KIT_SCALE);
        CHECK(kit_scale(MIN_FONT_SIZE, smallestUiScale) ==
          doctest::Approx(MIN_FONT_SIZE / KIT_BASE_FONT_SIZE * smallestUiScale));
        CHECK(kit_scale(13.0f, 100.0f) == MAX_KIT_SCALE);
        CHECK(kit_scale(13.0f, 0.01f) == MIN_KIT_SCALE);
        CHECK(kit_scale(1.0f, 1.0f) == MIN_KIT_SCALE);
        for (const f32 bad : {0.0f, -2.0f, infinity, -infinity, nan}) {
            CAPTURE(bad);
            CHECK(kit_font_size(bad) == KIT_BASE_FONT_SIZE);
            CHECK(kit_scale(bad, 1.0f) == 1.0f);
            CHECK(kit_scale(13.0f, bad) == 1.0f);
            CHECK(kit_scale(bad, bad) == 1.0f);
            CHECK(kit_scale(bad, 2.0f) == 2.0f);
        }
        CHECK(kit_font_size(9.5f) == 9.5f);
    }

    TEST_CASE("make_token_set - the scale stops at MAX_KIT_SCALE and MIN_KIT_SCALE, as the typography's does") {
        // A valid theme at a valid uiScale: 32 / 13 x 3 would be 7.38, past what the typography bakes.
        theme large = builtin("Midnight");
        large.fonts.size = MAX_FONT_SIZE;
        const token_set largest = make_token_set(large, static_cast<f32>(MAX_UI_SCALE) / 100.0f);
        CHECK(largest.scale == MAX_KIT_SCALE);
        CHECK(largest.px(metric::TOOLBAR) == 40.0f * MAX_KIT_SCALE);
        CHECK(largest.px(metric::ROW) == 22.0f * MAX_KIT_SCALE);
        CHECK(make_token_set(builtin("Midnight"), 0.05f).scale == MIN_KIT_SCALE);
        CHECK(make_token_set(builtin("Midnight"), 0.05f).px(metric::TOOLBAR) == 40.0f * MIN_KIT_SCALE);
    }

    TEST_CASE("token_set - out-of-range tokens read as clear, zero and the title fill") {
        const token_set tokens = make_token_set(builtin("Midnight"));
        CHECK(tokens.colour(colour_token::COUNT).a == 0);
        CHECK(tokens.px(metric::COUNT) == 0.0f);
        CHECK(tokens.fill(fill_token::COUNT) == tokens.fill(fill_token::TITLE));
        CHECK(make_token_set(builtin("Midnight")) == tokens);
        CHECK_FALSE(make_token_set(builtin("Autumn")) == tokens);
    }

    TEST_CASE("make_token_set - dimmed text is faint where it lies 2.5:1 from text, High contrast's steps to #a3a3a3") {
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const theme_colours &roles = value.colours;
            const theme_colour dimmed = make_token_set(value).colour(colour_token::DIMMED_TEXT);
            // A dimmed row reads apart from the rows beside it at a glance, and still reads: a hint on every surface
            // faint is one on, an icon at 3:1.
            CHECK(theme_contrast_ratio(dimmed, roles.text) >= MIN_DIM_CONTRAST);
            for (const theme_colour &surface : {roles.panel, roles.head, roles.sunken}) {
                CAPTURE(to_string(surface));
                CHECK(theme_contrast_ratio(dimmed, surface) >= MIN_FAINT_CONTRAST);
                CHECK(theme_contrast_ratio(dimmed, surface) >= MIN_ICON_CONTRAST);
            }
            if (name == "High contrast") {
                // Its faint, #c4c4c4, is 1.74:1 from the white text: stepped towards the black panel until 2.5:1.
                CHECK(theme_contrast_ratio(roles.faint, roles.text) < MIN_DIM_CONTRAST);
                CHECK(to_string(dimmed) == "#a3a3a3");
                // The least step: the one before it lies under 2.5:1.
                CHECK(theme_contrast_ratio(colour("#a4a4a4"), roles.text) < MIN_DIM_CONTRAST);
                CHECK(theme_contrast_ratio(dimmed, roles.panel) >= MIN_TEXT_CONTRAST);
            } else {
                // The five dark themes' faint already lies 2.90:1 to 3.58:1 from their text: kept.
                CHECK(dimmed == roles.faint);
            }
        }
    }

    TEST_CASE("make_token_set - a user theme's faint near its text dims away from it, as far as faint's class allows") {
        theme value = builtin("Midnight");
        // A faint nearly the text: stepped towards panel until it lies 2.5:1 from the text, a hint still everywhere.
        value.colours.faint = colour("#bfc4cc");
        REQUIRE(theme_contrast_ratio(value.colours.faint, value.colours.text) < MIN_DIM_CONTRAST);
        const theme_colour stepped = make_token_set(value).colour(colour_token::DIMMED_TEXT);
        CHECK(theme_contrast_ratio(stepped, value.colours.text) >= MIN_DIM_CONTRAST);
        CHECK(lighter(value.colours.faint, stepped));
        for (const theme_colour &surface : {value.colours.panel, value.colours.head, value.colours.sunken}) {
            CHECK(theme_contrast_ratio(stepped, surface) >= MIN_FAINT_CONTRAST);
        }

        // A text so dim that no ink lies 2.5:1 from it and 3:1 from the panel: the step stops where faint's class on
        // the surfaces would break, and falls short of the step from the text (the rule's documented limit).
        value = builtin("Midnight");
        value.colours.text = colour("#a8adb5");
        value.colours.faint = colour("#787d85");
        const theme_colour stopped = make_token_set(value).colour(colour_token::DIMMED_TEXT);
        for (const theme_colour &surface : {value.colours.panel, value.colours.head, value.colours.sunken}) {
            CAPTURE(to_string(surface));
            CHECK(theme_contrast_ratio(stopped, surface) >= MIN_FAINT_CONTRAST);
        }
        CHECK(theme_contrast_ratio(stopped, value.colours.text) < MIN_DIM_CONTRAST);
        const f64 before = theme_contrast_ratio(value.colours.faint, value.colours.text);
        CHECK(theme_contrast_ratio(stopped, value.colours.text) > before);
    }

    TEST_CASE("make_token_set - the drop line is accent where it shows on each row fill, else lifted from panel") {
        // The fills of a tree row that is not selected: clear on panel, the ghost's steps.
        constexpr std::array<colour_token, 3> ROW_FILLS = {
            colour_token::PANEL, colour_token::GHOST_HOVERED, colour_token::GHOST_HELD,
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            const theme_colour &line = tokens.colour(colour_token::DROP_LINE);
            // Every built-in's accent already reads on a row's fills that are not the selection's.
            CHECK(line == value.colours.accent);
            for (const colour_token fill : ROW_FILLS) {
                CAPTURE(to_string(fill));
                CHECK(theme_contrast_ratio(line, tokens.colour(fill)) >= MIN_DROP_LINE_CONTRAST);
            }
            // Over the selection the marker takes accentText, which reads on each of its fills.
            for (const colour_token fill : {
                     colour_token::ACCENT_SOFT, colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD,
                 }) {
                CAPTURE(to_string(fill));
                CHECK(theme_contrast_ratio(tokens.colour(colour_token::ACCENT_TEXT), tokens.colour(fill)) >=
                  MIN_DROP_LINE_CONTRAST);
            }
        }

        // A user theme whose accent is nearly its panel: lifted towards white, the pole further from the dark panel,
        // until it reaches 3:1 on the panel and the ghost's steps.
        theme value = builtin("Midnight");
        value.colours.accent = colour("#2c3340");
        const token_set tokens = make_token_set(value);
        const theme_colour &line = tokens.colour(colour_token::DROP_LINE);
        CHECK(line != value.colours.accent);
        CHECK(lighter(line, value.colours.accent));
        for (const colour_token fill : ROW_FILLS) {
            CAPTURE(to_string(fill));
            CHECK(theme_contrast_ratio(line, tokens.colour(fill)) >= MIN_DROP_LINE_CONTRAST);
        }
        // On a light user theme it darkens instead.
        value.colours.panel = colour("#f4f4f4");
        value.colours.accent = colour("#e6e8ec");
        const theme_colour dark = make_token_set(value).colour(colour_token::DROP_LINE);
        CHECK(lighter(value.colours.accent, dark));
        CHECK(theme_contrast_ratio(dark, value.colours.panel) >= MIN_DROP_LINE_CONTRAST);
    }

    TEST_CASE("make_token_set - an asset tile's bands keep their colour in every theme and read on its surfaces") {
        constexpr usize FIRST = static_cast<usize>(colour_token::BAND_SCENE);
        const auto band = [](const token_set &tokens, usize index) {
            return tokens.colour(static_cast<colour_token>(FIRST + index));
        };
        CHECK(static_cast<usize>(colour_token::BAND_FILE) == FIRST + BAND_COLOURS.size() - 1);
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = builtin(name);
            const token_set tokens = make_token_set(value);
            for (usize index = 0; index < BAND_COLOURS.size(); ++index) {
                CAPTURE(index);
                CHECK(theme_contrast_ratio(band(tokens, index), value.colours.panel) >= MIN_ICON_CONTRAST);
                CHECK(theme_contrast_ratio(band(tokens, index), value.colours.sunken) >= MIN_ICON_CONTRAST);
                // The same colour to the eye, at most a step lighter.
                CHECK(theme_colour_difference(band(tokens, index), BAND_COLOURS[index]) < 6.0);
                for (usize other = 0; other < index; ++other) {
                    CAPTURE(other);
                    CHECK(theme_colour_difference(band(tokens, index), band(tokens, other)) > 15.0);
                }
            }
        }
        // Midnight, which they were chosen on, shows them as they are.
        for (usize index = 0; index < BAND_COLOURS.size(); ++index) {
            CHECK(band(make_token_set(builtin("Midnight")), index) == BAND_COLOURS[index]);
        }
        // A light user theme darkens those that would vanish.
        theme light = builtin("Midnight");
        light.colours.panel = colour("#f4f4f4");
        light.colours.sunken = colour("#ffffff");
        const theme_colour yellow = make_token_set(light).colour(colour_token::BAND_ENVIRONMENT);
        CHECK(lighter(BAND_COLOURS[5], yellow));
        CHECK(theme_contrast_ratio(yellow, light.colours.panel) >= MIN_ICON_CONTRAST);
    }
}
