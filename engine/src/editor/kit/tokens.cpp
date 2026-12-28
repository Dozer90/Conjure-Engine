#include "conjure/editor/kit/tokens.h"

#include "editor/core/theme_colour_math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>

// The kit's tokens (docs/design/04b_editor_widget_kit.md 3.16.2): names, base values and their resolution for a theme.

namespace conjure::editor::kit {

    namespace {

        /*-------------------------------------------------------------------*/
        // Tables

        constexpr std::array<std::string_view, COLOUR_TOKEN_COUNT> COLOUR_TOKEN_NAMES = {
            "panel", "head", "sunken", "tabbar", "menu", "line", "line2", "control", "controlLine", "text", "strong",
            "muted", "faint", "accent", "accentSoft", "accentText", "play", "playSoft", "playText", "persist",
            "persistSoft", "prefab", "prefabSoft", "prefabLine", "script", "warning", "error", "overlay", "frame",
            "statusText", "statusDim", "controlHovered", "controlHeld", "ghostHovered", "rowHovered",
            "selectedHovered", "focusRing", "selectedHeld", "accentHovered", "accentHeld", "playHovered", "playHeld",
            "persistHovered", "persistHeld", "disabledText", "disabledLine", "accentFillText", "accentFill",
            "ghostHeld", "alertHovered", "alertHeld", "errorSoft", "errorHovered", "errorHeld", "popup", "popupLine",
            "shade", "dimmedText", "dropLine", "sunkenHeld", "bandScene", "bandPrefab", "bandModel", "bandTexture",
            "bandMaterial", "bandEnvironment", "bandSound", "bandFont", "bandUi", "bandScript", "bandFile", "axisX",
            "axisY", "axisZ", "axisText", "axisWidgetText", "online", "clear",
        };

        // The theme role each role token copies (nullptr: the token is derived, fixed, or comes from the chrome).
        constexpr std::array<theme_colour theme_colours::*, COLOUR_TOKEN_COUNT> ROLE_MEMBERS = {
            &theme_colours::panel, &theme_colours::head, &theme_colours::sunken, &theme_colours::tabbar,
            &theme_colours::menu, &theme_colours::line, &theme_colours::line2, &theme_colours::control,
            &theme_colours::controlLine, &theme_colours::text, &theme_colours::strong, &theme_colours::muted,
            &theme_colours::faint, &theme_colours::accent, &theme_colours::accentSoft, &theme_colours::accentText,
            &theme_colours::play, &theme_colours::playSoft, &theme_colours::playText, &theme_colours::persist,
            &theme_colours::persistSoft, &theme_colours::prefab, &theme_colours::prefabSoft,
            &theme_colours::prefabLine, &theme_colours::script, &theme_colours::warning, &theme_colours::error,
            &theme_colours::overlay, &theme_colours::frame, nullptr, &theme_colours::statusDim,
        };

        struct metric_entry {
            std::string_view name = {};
            f32 base = 0.0f;
        };

        constexpr std::array<metric_entry, METRIC_COUNT> METRICS = {{
            {"menu_bar", 26.0f},
            {"toolbar", 40.0f},
            {"sub_strip", 32.0f},
            {"tool_row", 30.0f},
            {"tab_bar", 28.0f},
            {"header", 28.0f},
            {"footer", 24.0f},
            {"status_bar", 24.0f},
            {"table_header", 24.0f},
            {"table_row", 30.0f},
            {"row", 22.0f},
            {"log_row", 19.0f},
            {"control_height", 26.0f},
            {"control_small", 24.0f},
            {"control_tiny", 22.0f},
            {"icon_button_width", 28.0f},
            {"icon_button_height", 26.0f},
            {"play_button_width", 34.0f},
            {"header_action", 22.0f},
            {"segment_height", 30.0f},
            {"checkbox", 14.0f},
            {"pin", 20.0f},
            {"axis_tag_width", 15.0f},
            {"thumbnail", 72.0f},
            {"caption_width", 76.0f},
            {"badge_height", 15.0f},
            {"dot", 6.0f},
            {"status_dot", 7.0f},
            {"separator_height", 20.0f},
            {"scrollbar", 6.0f},
            {"icon_xlarge", 18.0f},
            {"icon_large", 16.0f},
            {"icon", 14.0f},
            {"icon_small", 12.0f},
            {"icon_tiny", 10.0f},
            {"icon_status", 11.0f},
            {"pin_icon", 13.0f},
            {"pad_control", 10.0f},
            {"pad_field", 6.0f},
            {"pad_search", 8.0f},
            {"pad_segment", 2.0f},
            {"pad_tab", 12.0f},
            {"gap_segment", 2.0f},
            {"gap_row", 6.0f},
            {"gap_toolbar", 10.0f},
            {"gap_status", 16.0f},
            {"gap_section_row", 5.0f},
            {"gap_header", 8.0f},
            {"gap_log", 10.0f},
            {"gap_check", 5.0f},
            {"gap_vector", 4.0f},           // a little air between components, owner 2026-12-27
            {"gap_icon_text", 4.0f},
            {"tree_indent", 16.0f},
            {"tree_indent_base", 6.0f},
            {"label_width", 78.0f},
            {"line_width", 1.0f},
            {"overline", 2.0f},
            {"dash", 3.0f},
            {"radius_checkbox", 3.0f},
            {"radius_field", 4.0f},
            {"radius_control", 5.0f},
            {"radius_group", 6.0f},
            {"radius_badge", 8.0f},
            {"radius_pill", 9.0f},
        }};

        constexpr std::array<std::string_view, TYPE_ROLE_COUNT> TYPE_ROLE_NAMES = {
            "caption", "body", "control", "heading", "title", "badge", "axis", "mono", "mono_small", "log",
            "page_title", "group_caption",
        };

        constexpr std::array<type_spec, TYPE_ROLE_COUNT> TYPE_SPECS = {{
            {type_face::UI, 400, 11.0f, 16.0f},
            {type_face::UI, 400, 12.0f, 0.0f},
            {type_face::UI, 500, 12.0f, 0.0f},
            {type_face::UI, 600, 12.0f, 0.0f},
            {type_face::UI, 400, 13.0f, 0.0f},
            {type_face::UI, 400, 10.0f, 15.0f},
            {type_face::UI, 600, 10.0f, 0.0f},
            {type_face::MONO, 400, 12.0f, 0.0f},
            {type_face::MONO, 400, 11.0f, 16.0f},
            {type_face::MONO, 400, 11.5f, 19.0f},
            {type_face::UI, 600, 15.0f, 20.0f},
            {type_face::UI, 600, 11.0f, 16.0f},
        }};

        constexpr std::array<std::string_view, 7> TONE_NAMES = {
            "none", "accent", "play", "persist", "prefab", "warning", "error",
        };

        constexpr std::array<tone_colours, 7> TONE_COLOURS = {{
            {colour_token::CONTROL, colour_token::CONTROL_LINE, colour_token::BODY_TEXT},
            {colour_token::ACCENT_SOFT, colour_token::ACCENT, colour_token::ACCENT_TEXT},
            {colour_token::PLAY_SOFT, colour_token::PLAY, colour_token::PLAY_TEXT},
            {colour_token::PERSIST_SOFT, colour_token::PERSIST, colour_token::PERSIST},
            {colour_token::PREFAB_SOFT, colour_token::PREFAB_LINE, colour_token::STRONG},
            {colour_token::CLEAR, colour_token::WARNING, colour_token::WARNING},
            {colour_token::CLEAR, colour_token::ERR, colour_token::ERR},
        }};

        constexpr std::array<std::string_view, FILL_TOKEN_COUNT> FILL_NAMES = {
            "title", "toolbar", "status", "viewport",
        };

        constexpr theme_colour CLEAR_COLOUR = {0, 0, 0, 0};

        [[nodiscard]] constexpr bool tables_are_complete() noexcept {
            for (const std::string_view name : COLOUR_TOKEN_NAMES) {
                if (name.empty()) {
                    return false;
                }
            }
            // Every metric is a size above 0; an entry the table leaves out has no name.
            for (const metric_entry &entry : METRICS) {
                if (entry.name.empty() || !(entry.base > 0.0f)) {
                    return false;
                }
            }
            return true;
        }

        static_assert(tables_are_complete(), "every colour token and metric has a name and a base value");

        [[nodiscard]] bool positive_finite(f32 value) noexcept {
            return std::isfinite(value) && value > 0.0f;
        }

        [[nodiscard]] usize index_of(colour_token colourToken) noexcept {
            return static_cast<usize>(colourToken);
        }

        /*-------------------------------------------------------------------*/
        // Derived states

        constexpr theme_colour WHITE = {255, 255, 255, 255};
        constexpr theme_colour BLACK = {0, 0, 0, 255};

        [[nodiscard]] bool shows(const theme_colour &first, const theme_colour &second) noexcept {
            return theme_colour_difference(first, second) >= MIN_STATE_STEP;
        }

        /// <summary>
        /// A content's contrast on 'fill' over its minimum: 1 or more where it keeps its minimum there.
        /// </summary>
        [[nodiscard]] f64 kept_share(const content_contrast &content, const theme_colour &fill) noexcept {
            return theme_contrast_ratio(content.colour, fill) / content.minimum;
        }

        /// <summary>
        /// The content that lies nearest its minimum on 'fill' (the first of equals); nullptr without contents. A
        /// content without a positive minimum asks for nothing and is passed over.
        /// </summary>
        [[nodiscard]] const content_contrast *nearest_content(
          const theme_colour &fill,
          std::span<const content_contrast> contents
        ) noexcept {
            const content_contrast *nearest = nullptr;
            f64 lowest = std::numeric_limits<f64>::infinity();
            for (const content_contrast &content : contents) {
                if (!(content.minimum > 0.0)) {
                    continue;
                }
                const f64 share = kept_share(content, fill);
                if (nearest == nullptr || share < lowest) {
                    nearest = &content;
                    lowest = share;
                }
            }
            return nearest;
        }

        /// <summary>
        /// The share of its minimum the content nearest it keeps on 'fill', so 1 or more means every content keeps its
        /// own; infinity without contents.
        /// </summary>
        [[nodiscard]] f64 weakest_content(
          const theme_colour &fill,
          std::span<const content_contrast> contents
        ) noexcept {
            const content_contrast *nearest = nearest_content(fill, contents);
            return nearest == nullptr ? std::numeric_limits<f64>::infinity() : kept_share(*nearest, fill);
        }

        /// <summary>
        /// 'from' moved towards 'to' by 'amount' as far as every content keeps its minimum: readable_mix's pull-back
        /// with the weakest content as the measure.
        /// </summary>
        [[nodiscard]] theme_colour content_mix(
          const theme_colour &from,
          const theme_colour &to,
          f32 amount,
          std::span<const content_contrast> contents
        ) noexcept {
            const auto measure = [contents](const theme_colour &mixed) noexcept {
                return weakest_content(mixed, contents);
            };
            return colour_math::pull_back_mix(from, to, amount, 1.0, measure);
        }

        /// <summary>
        /// The pole a fill lifts towards: away from the content that lies nearest its minimum on it (white under a
        /// darker content: one with less contrast against black than the fill has), or the other pole when the fill
        /// already lies at that one. Without contents, the pole further from the fill.
        /// </summary>
        [[nodiscard]] theme_colour lift_pole(
          const theme_colour &rest,
          std::span<const content_contrast> contents
        ) noexcept {
            const content_contrast *nearest = nearest_content(rest, contents);
            if (nearest == nullptr) {
                return theme_contrast_ratio(rest, WHITE) >= theme_contrast_ratio(rest, BLACK) ? WHITE : BLACK;
            }
            const bool darkerContent = theme_contrast_ratio(nearest->colour, BLACK) < theme_contrast_ratio(rest, BLACK);
            const theme_colour away = darkerContent ? WHITE : BLACK;
            if (shows(rest, away)) {
                return away;
            }
            return darkerContent ? BLACK : WHITE;
        }

        /// <summary>
        /// The two poles of a fill under its content: the ink's, on the side the content lies on (white under a light
        /// text), which a hovered fill moves towards, and the other, which a held fill moves towards.
        /// </summary>
        struct ink_poles {
            theme_colour ink = WHITE;
            theme_colour away = BLACK;
            bool lightInk = true;
        };

        [[nodiscard]] constexpr ink_poles poles_for(bool lightInk) noexcept {
            return lightInk ? ink_poles{WHITE, BLACK, true} : ink_poles{BLACK, WHITE, false};
        }

        /// <summary>
        /// The poles of 'rest' under its contents: the ink lies on the side of 'rest' the content nearest its minimum
        /// lies on (lighter or darker in WCAG luminance). Without contents, on the side of the pole further from
        /// 'rest', where a content would read best.
        /// </summary>
        [[nodiscard]] ink_poles poles_of(
          const theme_colour &rest,
          std::span<const content_contrast> contents
        ) noexcept {
            const content_contrast *nearest = nearest_content(rest, contents);
            if (nearest == nullptr) {
                return poles_for(theme_contrast_ratio(rest, WHITE) >= theme_contrast_ratio(rest, BLACK));
            }
            return poles_for(colour_math::relative_luminance(nearest->colour) > colour_math::relative_luminance(rest));
        }

        /// <summary>
        /// True when 'moved' lies on the ink's side of 'rest': lighter under a light ink, darker under a dark one.
        /// </summary>
        [[nodiscard]] bool towards_ink(
          const theme_colour &rest,
          const theme_colour &moved,
          const ink_poles &poles
        ) noexcept {
            const f64 before = colour_math::relative_luminance(rest);
            const f64 after = colour_math::relative_luminance(moved);
            return poles.lightInk ? after > before : after < before;
        }

        /// <summary>
        /// True when 'moved' lies on the side of 'rest' away from the ink: darker under a light ink, lighter under a
        /// dark one.
        /// </summary>
        [[nodiscard]] bool away_from_ink(
          const theme_colour &rest,
          const theme_colour &moved,
          const ink_poles &poles
        ) noexcept {
            const f64 before = colour_math::relative_luminance(rest);
            const f64 after = colour_math::relative_luminance(moved);
            return poles.lightInk ? after < before : after > before;
        }

        /// <summary>
        /// A held fill: 'rest' moved 'heldMix' towards 'away' as far as every content keeps its minimum, then on
        /// towards it in steps of 1 / ACCENT_FILL_STEPS of the way until it lies MIN_HELD_STEP from 'rest', as far as
        /// the pole and the contents allow. Away from the ink a content's contrast only rises, so the contents stop it
        /// only where one lies on that side.
        /// </summary>
        [[nodiscard]] theme_colour held_step(
          const theme_colour &rest,
          const theme_colour &away,
          f32 heldMix,
          std::span<const content_contrast> contents
        ) noexcept {
            theme_colour held = content_mix(rest, away, heldMix, contents);
            for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                if (theme_colour_difference(rest, held) >= MIN_HELD_STEP) {
                    break;
                }
                const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                if (amount <= heldMix) {
                    continue;
                }
                const theme_colour further = mix_theme_colours(rest, away, amount);
                if (weakest_content(further, contents) < 1.0) {
                    break;
                }
                held = further;
            }
            return held;
        }

        /// <summary>
        /// A held step between 'rest' and 'hovered' (a fill at the pole away from its ink): the furthest towards
        /// hovered of the mixes from HELD_BETWEEN_MIX down to HELD_BETWEEN_LEAST_MIX (in steps of 1 /
        /// READABLE_MIX_STEPS) that still lies MIN_STATE_STEP from it, so the press shows on black (High contrast)
        /// where the hover lies far and stays apart from a hover near rest (a white fill under black text);
        /// HELD_BETWEEN_LEAST_MIX where none does. Each as far as every content keeps its minimum.
        /// </summary>
        [[nodiscard]] theme_colour between_step(
          const theme_colour &rest,
          const theme_colour &hovered,
          std::span<const content_contrast> contents
        ) noexcept {
            const f32 steps = static_cast<f32>(READABLE_MIX_STEPS);
            const i32 most = static_cast<i32>(std::lround(HELD_BETWEEN_MIX * steps));
            const i32 least = static_cast<i32>(std::lround(HELD_BETWEEN_LEAST_MIX * steps));
            for (i32 step = most; step > least; --step) {
                const theme_colour held = content_mix(rest, hovered, static_cast<f32>(step) / steps, contents);
                if (shows(hovered, held)) {
                    return held;
                }
            }
            return content_mix(rest, hovered, HELD_BETWEEN_LEAST_MIX, contents);
        }

        /// <summary>
        /// A family's steps once its hovered fill is known: held away from the ink (held_step), or between rest and
        /// hovered where the fill lies at that pole; and, where 'hovered' shows no step towards the ink (the content
        /// nearest its minimum keeps no room that way), both states lifted away from that content instead.
        /// </summary>
        [[nodiscard]] state_steps finish_steps(
          const theme_colour &rest,
          const theme_colour &hovered,
          const ink_poles &poles,
          f32 heldMix,
          std::span<const content_contrast> contents
        ) noexcept {
            state_steps steps = {};
            if (!shows(rest, hovered) || !towards_ink(rest, hovered, poles)) {
                const theme_colour pole = lift_pole(rest, contents);
                steps.hovered = content_mix(rest, pole, LIFT_HOVERED_MIX, contents);
                steps.held = content_mix(rest, pole, LIFT_HELD_MIX, contents);
                return steps;
            }
            steps.hovered = hovered;
            steps.held = held_step(rest, poles.away, heldMix, contents);
            if (!shows(rest, steps.held)) {
                steps.held = between_step(rest, hovered, contents);
            }
            return steps;
        }

        // The surfaces a framed control sits on: panel (a panel's rows, a dialog) and head (a section's header).
        constexpr usize FRAMED_SURFACE_COUNT = 2;

        /// <summary>
        /// A plain control's held fill kept MIN_HELD_STEP from each surface a framed control sits on: where its held
        /// step lands near one, it moves on away from the ink, in steps of 1 / ACCENT_FILL_STEPS of the way from rest,
        /// to the first fill that lies that far from every one, as far as every content keeps its minimum (the v11
        /// images: 35 % towards black lay 0 to 1.7 from the panel in the five dark themes, so a pressed button's fill
        /// seemed to vanish). Where it cannot move that way far enough (a fill at the pole away from its ink, a white
        /// control under black text, whose held step lies between rest and hovered), it goes past the hovered fill
        /// towards the ink instead, to the first fill that lies that far from every surface and MIN_STATE_STEP from
        /// hovered, as far as every content keeps its minimum. Where neither finds one, the held step is kept.
        /// </summary>
        [[nodiscard]] theme_colour held_apart(
          const theme_colour &rest,
          const theme_colour &hovered,
          const theme_colour &held,
          std::span<const theme_colour> surfaces,
          std::span<const content_contrast> contents
        ) noexcept {
            const ink_poles poles = poles_of(rest, contents);
            const auto clear_of_surfaces = [surfaces](const theme_colour &fill) noexcept {
                return std::all_of(surfaces.begin(), surfaces.end(), [&fill](const theme_colour &surface) noexcept {
                    return theme_colour_difference(fill, surface) >= MIN_HELD_STEP;
                });
            };
            if (clear_of_surfaces(held)) {
                return held;
            }
            if (away_from_ink(rest, held, poles)) {
                const f64 heldStep = theme_colour_difference(rest, held);
                for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                    const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                    const theme_colour further = mix_theme_colours(rest, poles.away, amount);
                    if (weakest_content(further, contents) < 1.0) {
                        break;
                    }
                    if (theme_colour_difference(rest, further) >= heldStep && clear_of_surfaces(further)) {
                        return further;
                    }
                }
            }
            for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                const theme_colour past = mix_theme_colours(hovered, poles.ink, amount);
                if (weakest_content(past, contents) < 1.0) {
                    break;
                }
                if (shows(hovered, past) && clear_of_surfaces(past)) {
                    return past;
                }
            }
            return held;
        }

        void set_steps(token_set &tokens, colour_token hovered, colour_token held, const state_steps &steps) noexcept {
            tokens.colours[index_of(hovered)] = steps.hovered;
            tokens.colours[index_of(held)] = steps.held;
        }

        /*-------------------------------------------------------------------*/
        // The ghost's held fill

        // The surfaces a borderless control sits on: panel, head, sunken (a segmented group's track) and the popup
        // surface (a menu's rows).
        constexpr usize GHOST_SURFACE_COUNT = 4;

        // A ghost's held fill is chosen among each surface's held step and each one's step between it and the hovered
        // fill.
        constexpr usize GHOST_HELD_CANDIDATE_COUNT = GHOST_SURFACE_COUNT * 2;

        /// <summary>
        /// How well 'held' serves as a ghost's press on every surface it sits on, by the one state rule: the smallest
        /// of its CIEDE2000 steps from 'hovered' and from each surface, so MIN_STATE_STEP or more shows the press on
        /// all of them. Held lies further from the ink than 'hovered' (else the step from 'hovered' counts negative),
        /// so on a surface it lies either away from the ink or, towards it, between the surface and 'hovered', the step
        /// of a fill at that pole; a surface it lies neither lighter nor darker than counts 0.
        /// </summary>
        [[nodiscard]] f64 ghost_held_margin(
          const theme_colour &held,
          const theme_colour &hovered,
          std::span<const theme_colour> surfaces,
          const ink_poles &poles
        ) noexcept {
            const f64 fromHovered = theme_colour_difference(hovered, held);
            if (!away_from_ink(hovered, held, poles)) {
                return -fromHovered;
            }
            f64 margin = fromHovered;
            for (const theme_colour &surface : surfaces) {
                const bool moved = away_from_ink(surface, held, poles) || towards_ink(surface, held, poles);
                margin = std::min(margin, moved ? theme_colour_difference(surface, held) : 0.0);
            }
            return margin;
        }

        /// <summary>
        /// True when a surface lies at the pole a press moves towards: no fill shows a step past it that way.
        /// </summary>
        [[nodiscard]] bool at_pole(const theme_colour &surface, const theme_colour &pole) noexcept {
            return !shows(surface, pole);
        }

        /// <summary>
        /// True when 'held' serves as a ghost's least press (least_ghost_press): MIN_STATE_STEP further from the ink
        /// than 'hovered'; on every surface MIN_STATE_STEP away from the ink, or, on a surface at the pole,
        /// MIN_STATE_STEP from it (between it and the hover); and MIN_HELD_STEP from panel, where most ghosts are
        /// pressed, unless panel lies at the pole.
        /// </summary>
        [[nodiscard]] bool serves_as_press(
          const theme_colour &held,
          const theme_colour &hovered,
          const theme_colour &panel,
          std::span<const theme_colour> surfaces,
          const ink_poles &poles
        ) noexcept {
            if (!away_from_ink(hovered, held, poles) || !shows(hovered, held)) {
                return false;
            }
            for (const theme_colour &surface : surfaces) {
                const bool apart = shows(surface, held);
                if (!apart || (!at_pole(surface, poles.away) && !away_from_ink(surface, held, poles))) {
                    return false;
                }
            }
            return at_pole(panel, poles.away) || theme_colour_difference(panel, held) >= MIN_HELD_STEP;
        }

        /// <summary>
        /// The least press the one state rule allows a ghost (3.16.12, the v11 images: its presses were near-black
        /// pills): along each surface's line to the pole away from the ink, the first fill that serves_as_press (as
        /// far as every content keeps its minimum), and of those the one nearest the ink. Nullopt where none does (High
        /// contrast, whose surfaces lie at the pole: its press goes between).
        /// </summary>
        [[nodiscard]] std::optional<theme_colour> least_ghost_press(
          const theme_colour &panel,
          const theme_colour &hovered,
          std::span<const theme_colour> surfaces,
          const ink_poles &poles,
          std::span<const content_contrast> contents
        ) noexcept {
            std::optional<theme_colour> least = std::nullopt;
            for (const theme_colour &surface : surfaces) {
                for (u32 step = 0; step <= ACCENT_FILL_STEPS; ++step) {
                    const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                    const theme_colour candidate = mix_theme_colours(surface, poles.away, amount);
                    if (weakest_content(candidate, contents) < 1.0) {
                        break;
                    }
                    if (!serves_as_press(candidate, hovered, panel, surfaces, poles)) {
                        continue;
                    }
                    if (!least.has_value() || towards_ink(*least, candidate, poles)) {
                        least = candidate;
                    }
                    break;
                }
            }
            return least;
        }

        /// <summary>
        /// GHOST_HELD, or ALERT_HELD under the warning and error tones' contents: a ghost has no fill at rest, so its
        /// press steps from the surface under it, and one token serves panel, head, sunken and 'popup'. The candidates
        /// are each surface's held step (held_step, CONTROL_HELD_MIX towards the pole away from the ink), the surface
        /// nearest that pole first, then each one's step between it and 'hovered' (HELD_BETWEEN_MIX). The first whose
        /// ghost_held_margin reaches MIN_STATE_STEP is taken: it shows as a press on every surface, away from the ink
        /// on each where one fill can be, and between where a surface lies at that pole (High contrast's black, and its
        /// #0d0d0d head, as the only fill MIN_STATE_STEP darker than that head is the black of the others). Where none
        /// reaches it (a user theme whose hovered fill lies under 2 x MIN_STATE_STEP from a surface at the pole), the
        /// one with the largest margin, which falls short.
        /// </summary>
        [[nodiscard]] theme_colour derive_ghost_held(
          const theme_colours &roles,
          const theme_colour &popup,
          const theme_colour &hovered,
          std::span<const content_contrast> contents
        ) noexcept {
            std::array<theme_colour, GHOST_SURFACE_COUNT> surfaces = {
                roles.panel, roles.head, roles.sunken, popup,
            };
            const ink_poles poles = poles_of(roles.control, contents);
            // The least press first; the candidates below where none serves (surfaces at the pole: between).
            const std::optional<theme_colour> least =
              least_ghost_press(roles.panel, hovered, surfaces, poles, contents);
            if (least.has_value()) {
                return *least;
            }
            // Nearest the pole away from the ink first (the most contrast against the ink's pole), equals in their
            // order: an insertion sort, which never allocates.
            const auto nearerAway = [&poles](const theme_colour &first, const theme_colour &second) noexcept {
                return theme_contrast_ratio(first, poles.ink) > theme_contrast_ratio(second, poles.ink);
            };
            for (usize index = 1; index < surfaces.size(); ++index) {
                for (usize at = index; at > 0 && nearerAway(surfaces[at], surfaces[at - 1]); --at) {
                    std::swap(surfaces[at], surfaces[at - 1]);
                }
            }

            theme_colour best = surfaces[0];
            f64 bestMargin = -std::numeric_limits<f64>::infinity();
            for (usize index = 0; index < GHOST_HELD_CANDIDATE_COUNT; ++index) {
                const theme_colour &surface = surfaces[index % GHOST_SURFACE_COUNT];
                const theme_colour candidate = index < GHOST_SURFACE_COUNT ?
                  held_step(surface, poles.away, CONTROL_HELD_MIX, contents) :
                  between_step(surface, hovered, contents);
                const f64 margin = ghost_held_margin(candidate, hovered, surfaces, poles);
                if (margin >= MIN_STATE_STEP) {
                    return candidate;
                }
                if (margin > bestMargin) {
                    best = candidate;
                    bestMargin = margin;
                }
            }
            return best;
        }

        /*-------------------------------------------------------------------*/
        // A sunken box's press

        /// <summary>
        /// SUNKEN_HELD (tokens.h, SUNKEN_HELD_MIX): 'sunken' moved away from its ink to the first fill that lies
        /// MIN_HELD_STEP from it (held_step), as far as the pole and the contents allow; 'ghostHeld', the ghost's press
        /// between the surface and its hover, where sunken lies at that pole and no step away shows.
        /// </summary>
        [[nodiscard]] theme_colour derive_sunken_held(
          const theme_colour &sunken,
          const theme_colour &ghostHeld,
          std::span<const content_contrast> contents
        ) noexcept {
            const ink_poles poles = poles_of(sunken, contents);
            const theme_colour held = held_step(sunken, poles.away, SUNKEN_HELD_MIX, contents);
            if (shows(sunken, held) && away_from_ink(sunken, held, poles)) {
                return held;
            }
            return ghostHeld;
        }

        /*-------------------------------------------------------------------*/
        // The accent fill

        /// <summary>
        /// The pole a fill moves to away from its ink: black under an ink with at least as much contrast against black
        /// as against white (a light ink), white under a darker one.
        /// </summary>
        [[nodiscard]] theme_colour away_from(const theme_colour &ink) noexcept {
            return theme_contrast_ratio(ink, BLACK) >= theme_contrast_ratio(ink, WHITE) ? BLACK : WHITE;
        }

        // The CIELAB constants of colour_math's forward conversion (D65 white, the CIE function's exact constants),
        // for the way back, and the sRGB matrix's inverse (IEC 61966-2-1).
        constexpr f64 LAB_WHITE_X = 0.95047;
        constexpr f64 LAB_WHITE_Z = 1.08883;
        constexpr f64 LAB_EPSILON = 216.0 / 24389.0;
        constexpr f64 LAB_KAPPA = 24389.0 / 27.0;
        constexpr std::array<f64, 3> XYZ_TO_RED = {3.2404542, -1.5371385, -0.4985314};
        constexpr std::array<f64, 3> XYZ_TO_GREEN = {-0.9692660, 1.8760108, 0.0415560};
        constexpr std::array<f64, 3> XYZ_TO_BLUE = {0.0556434, -0.2040259, 1.0572252};

        // How finely the gamut's edge is found: halvings of the chroma, far below a level of any channel.
        constexpr u32 GAMUT_SEARCH_STEPS = 32;

        /// <summary>
        /// The linear sRGB channels of a CIELAB colour (unbounded: a colour outside sRGB has one below 0 or past 1).
        /// </summary>
        [[nodiscard]] std::array<f64, 3> linear_of(f64 lightness, f64 a, f64 b) noexcept {
            const f64 fy = (lightness + 16.0) / 116.0;
            const f64 fx = fy + a / 500.0;
            const f64 fz = fy - b / 200.0;
            const auto inverse = [](f64 f) noexcept {
                const f64 cubed = f * f * f;
                return cubed > LAB_EPSILON ? cubed : (116.0 * f - 16.0) / LAB_KAPPA;
            };
            const f64 x = inverse(fx) * LAB_WHITE_X;
            const f64 y = lightness > LAB_KAPPA * LAB_EPSILON ? fy * fy * fy : lightness / LAB_KAPPA;
            const f64 z = inverse(fz) * LAB_WHITE_Z;
            const auto row = [x, y, z](const std::array<f64, 3> &weights) noexcept {
                return weights[0] * x + weights[1] * y + weights[2] * z;
            };
            return {row(XYZ_TO_RED), row(XYZ_TO_GREEN), row(XYZ_TO_BLUE)};
        }

        [[nodiscard]] bool in_srgb(const std::array<f64, 3> &linear) noexcept {
            constexpr f64 SLACK = 1.0e-9;
            return std::all_of(linear.begin(), linear.end(), [](f64 channel) noexcept {
                return channel >= -SLACK && channel <= 1.0 + SLACK;
            });
        }

        [[nodiscard]] u8 encoded_channel(f64 linear) noexcept {
            const f64 clamped = std::clamp(linear, 0.0, 1.0);
            const f64 encoded = clamped <= 0.0031308 ? 12.92 * clamped : 1.055 * std::pow(clamped, 1.0 / 2.4) - 0.055;
            return static_cast<u8>(std::lround(std::clamp(encoded, 0.0, 1.0) * 255.0));
        }

        /// <summary>
        /// The colour of CIELAB 'lightness' at 'hue' (radians) with 'chroma', lowered only as far as sRGB needs.
        /// </summary>
        [[nodiscard]] theme_colour from_lightness(f64 lightness, f64 chroma, f64 hue) noexcept {
            const f64 cosine = std::cos(hue);
            const f64 sine = std::sin(hue);
            std::array<f64, 3> linear = linear_of(lightness, chroma * cosine, chroma * sine);
            if (!in_srgb(linear)) {
                f64 inside = 0.0;
                f64 outside = chroma;
                for (u32 halving = 0; halving < GAMUT_SEARCH_STEPS; ++halving) {
                    const f64 middle = (inside + outside) * 0.5;
                    if (in_srgb(linear_of(lightness, middle * cosine, middle * sine))) {
                        inside = middle;
                    } else {
                        outside = middle;
                    }
                }
                linear = linear_of(lightness, inside * cosine, inside * sine);
            }
            return theme_colour{
              encoded_channel(linear[0]),
              encoded_channel(linear[1]),
              encoded_channel(linear[2]),
              255,
            };
        }

        /// <summary>
        /// The accent's lightness line (3.16.12): its CIELAB lightness moved towards a pole's (0 for black, 100 for
        /// white) with its hue and chroma kept, the chroma lowered only as far as sRGB needs, so a darker or lighter
        /// accent keeps its colour (a mix towards black in sRGB greys it: the v11 images' brown Autumn and dull teal
        /// Deep Ocean primaries). at(t) for t from 0 (accent) to 1 lies towards the pole away from the ink, for a
        /// negative t as far towards the ink's pole.
        /// </summary>
        class accent_line final {
            private:
                theme_colour mAccent = {};
                f64 mLightness = 0.0;
                f64 mChroma = 0.0;
                f64 mHue = 0.0;
                f64 mAwayLightness = 0.0;
                f64 mInkLightness = 100.0;

            public:
                accent_line(const theme_colour &accent, const ink_poles &poles) noexcept :
                    mAccent(accent) {
                    const colour_math::cielab lab = colour_math::to_cielab(accent);
                    mLightness = lab.lightness;
                    mChroma = std::hypot(lab.a, lab.b);
                    mHue = std::atan2(lab.b, lab.a);
                    mAwayLightness = poles.away == BLACK ? 0.0 : 100.0;
                    mInkLightness = 100.0 - mAwayLightness;
                }

                [[nodiscard]] theme_colour at(f64 amount) const noexcept {
                    if (amount == 0.0) {
                        return mAccent;
                    }
                    const f64 pole = amount > 0.0 ? mAwayLightness : mInkLightness;
                    const f64 lightness = mLightness + (pole - mLightness) * std::min(std::abs(amount), 1.0);
                    return from_lightness(lightness, mChroma, mHue);
                }
        };

        [[nodiscard]] f64 line_amount(i32 step) noexcept {
            return static_cast<f64>(step) / static_cast<f64>(ACCENT_FILL_STEPS);
        }

        /// <summary>
        /// The hovered fill of the fill at 'step' on the line: the first of the steps back towards the ink that lies
        /// ACCENT_HOVERED_STEP from it, and its amount; nullopt where none does.
        /// </summary>
        [[nodiscard]] std::optional<std::pair<theme_colour, f64>> hovered_on(
          const accent_line &line,
          i32 step
        ) noexcept {
            const theme_colour rest = line.at(line_amount(step));
            const i32 last = -static_cast<i32>(ACCENT_FILL_STEPS);
            for (i32 back = step - 1; back >= last; --back) {
                const theme_colour hovered = line.at(line_amount(back));
                if (theme_colour_difference(rest, hovered) >= ACCENT_HOVERED_STEP) {
                    return std::pair<theme_colour, f64>(hovered, line_amount(back));
                }
            }
            return std::nullopt;
        }

        /// <summary>
        /// The least step k / ACCENT_FILL_STEPS along the accent's line at which 'ink' reaches 'target' on the fill
        /// there and on its hovered step (hovered_on), that step no further than MAX_ACCENT_FILL_SHIFT towards the
        /// pole; nullopt when none does.
        /// </summary>
        [[nodiscard]] std::optional<i32> readable_step(const accent_line &line, const theme_colour &ink, f64 target) {
            for (i32 step = 0; step <= static_cast<i32>(ACCENT_FILL_STEPS); ++step) {
                const std::optional<std::pair<theme_colour, f64>> hovered = hovered_on(line, step);
                if (!hovered.has_value()) {
                    continue;
                }
                if (hovered->second > static_cast<f64>(MAX_ACCENT_FILL_SHIFT)) {
                    break;
                }
                const bool restReads = theme_contrast_ratio(ink, line.at(line_amount(step))) >= target;
                if (restReads && theme_contrast_ratio(ink, hovered->first) >= target) {
                    return step;
                }
            }
            return std::nullopt;
        }

        /// <summary>
        /// Where on the accent's line the fill rests under 'ink': the least step that keeps the ink at
        /// MIN_TEXT_CONTRAST plus ACCENT_FILL_CONTRAST_MARGIN on the fill and its hovered step, or, where none keeps
        /// the margin, at MIN_TEXT_CONTRAST; nullopt when neither is reached within MAX_ACCENT_FILL_SHIFT.
        /// </summary>
        [[nodiscard]] std::optional<i32> accent_fill_step(const theme_colour &accent, const theme_colour &ink) {
            const accent_line line(accent, poles_for(away_from(ink) == BLACK));
            const std::optional<i32> withMargin =
              readable_step(line, ink, MIN_TEXT_CONTRAST + ACCENT_FILL_CONTRAST_MARGIN);
            if (withMargin.has_value()) {
                return withMargin;
            }
            // The theme's ink on a fill that reads without the margin still beats giving the ink up (3.16.12: the ink
            // falls back only where no fill of the accent's hue lets it reach the minimum).
            return readable_step(line, ink, MIN_TEXT_CONTRAST);
        }

        /*-------------------------------------------------------------------*/
        // The disabled look

        // The surfaces a disabled widget's content is drawn on, and the fills its edge is drawn on and beside.
        constexpr usize CONTENT_SURFACE_COUNT = 5;
        constexpr usize EDGE_NEIGHBOUR_COUNT = 5;

        /// <summary>
        /// The contrast a disabled widget's content keeps on a surface: the class faint is in there (MIN_TEXT_CONTRAST
        /// where faint reaches it, else MIN_FAINT_CONTRAST), or faint's own contrast where faint is below both.
        /// </summary>
        [[nodiscard]] f64 contrast_floor(const theme_colour &faint, const theme_colour &surface) noexcept {
            const f64 contrast = theme_contrast_ratio(faint, surface);
            if (contrast >= MIN_TEXT_CONTRAST) {
                return MIN_TEXT_CONTRAST;
            }
            if (contrast >= MIN_FAINT_CONTRAST) {
                return MIN_FAINT_CONTRAST;
            }
            return contrast;
        }

        /// <summary>
        /// A disabled widget's content: faint towards panel by DISABLED_TEXT_MIX, held on panel, head, sunken, control
        /// and 'popup' (a disabled menu row) at the contrast class faint is in on each (contrast_floor). Measured as
        /// the weakest surface's contrast over its floor, so 1 keeps every class, and faint itself always measures 1.
        /// </summary>
        [[nodiscard]] theme_colour derive_disabled_text(
          const theme_colours &roles,
          const theme_colour &popup
        ) noexcept {
            const std::array<theme_colour, CONTENT_SURFACE_COUNT> surfaces = {
                roles.panel, roles.head, roles.sunken, roles.control, popup,
            };
            std::array<f64, CONTENT_SURFACE_COUNT> floors = {};
            for (usize index = 0; index < surfaces.size(); ++index) {
                floors[index] = contrast_floor(roles.faint, surfaces[index]);
            }
            const auto weakest = [&surfaces, &floors](const theme_colour &mixed) noexcept {
                f64 lowest = std::numeric_limits<f64>::infinity();
                for (usize index = 0; index < surfaces.size(); ++index) {
                    lowest = std::min(lowest, theme_contrast_ratio(mixed, surfaces[index]) / floors[index]);
                }
                return lowest;
            };
            return colour_math::pull_back_mix(roles.faint, roles.panel, DISABLED_TEXT_MIX, 1.0, weakest);
        }

        /// <summary>
        /// A disabled widget's edge: controlLine towards panel by DISABLED_LINE_MIX, held MIN_STATE_STEP from
        /// controlLine (the edge at rest) and from the fills it is drawn on and beside: control (a framed button's, a
        /// toggle's that is on), panel, head and sunken.
        /// </summary>
        [[nodiscard]] theme_colour derive_disabled_line(const theme_colours &roles) noexcept {
            const std::array<theme_colour, EDGE_NEIGHBOUR_COUNT> neighbours = {
                roles.controlLine, roles.control, roles.panel, roles.head, roles.sunken,
            };
            const auto nearest = [&neighbours](const theme_colour &mixed) noexcept {
                f64 smallest = std::numeric_limits<f64>::infinity();
                for (const theme_colour &neighbour : neighbours) {
                    smallest = std::min(smallest, theme_colour_difference(mixed, neighbour));
                }
                return smallest;
            };
            const theme_colour &rest = roles.controlLine;
            return colour_math::pull_back_mix(rest, roles.panel, DISABLED_LINE_MIX, MIN_STATE_STEP, nearest);
        }

        /*-------------------------------------------------------------------*/
        // Popups

        // The texts a popup draws on its surface: a row's text, a chevron or a list's detail in muted, a shortcut or
        // a note in faint, and the error and warning tones' rows.
        constexpr usize POPUP_CONTENT_COUNT = 5;

        /// <summary>
        /// The texts a popup draws, each held to the contrast class it has on panel (contrast_floor): the surface lifts
        /// from panel only as far as none of them reads worse there than on the panels behind it.
        /// </summary>
        [[nodiscard]] std::array<content_contrast, POPUP_CONTENT_COUNT> popup_contents(
          const theme_colours &roles
        ) noexcept {
            std::array<content_contrast, POPUP_CONTENT_COUNT> contents = {{
                {roles.text, 0.0},
                {roles.muted, 0.0},
                {roles.faint, 0.0},
                {roles.warning, 0.0},
                {roles.error, 0.0},
            }};
            for (content_contrast &content : contents) {
                content.minimum = contrast_floor(content.colour, roles.panel);
            }
            return contents;
        }

        /// <summary>
        /// 'from' moved towards 'pole' in steps of 1 / ACCENT_FILL_STEPS of the way until it lies MIN_STATE_STEP from
        /// 'from', as far as every content keeps its minimum: the first step that shows, or the last that kept them
        /// all ('from' itself when the first step already loses one).
        /// </summary>
        [[nodiscard]] theme_colour step_apart(
          const theme_colour &from,
          const theme_colour &pole,
          std::span<const content_contrast> contents
        ) noexcept {
            theme_colour kept = from;
            for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                const theme_colour moved = mix_theme_colours(from, pole, amount);
                if (weakest_content(moved, contents) < 1.0) {
                    break;
                }
                kept = moved;
                if (shows(from, moved)) {
                    break;
                }
            }
            return kept;
        }

        /// <summary>
        /// POPUP (tokens.h, SHADE_MIN_OPACITY): the theme's menu where it already stands apart from panel on the ink's
        /// side with every text kept, else panel stepped towards the ink's pole until it shows, else away from it; of
        /// two steps that both fall short, the one further from panel.
        /// </summary>
        [[nodiscard]] theme_colour derive_popup(const theme_colours &roles) noexcept {
            const std::array<content_contrast, POPUP_CONTENT_COUNT> contents = popup_contents(roles);
            const ink_poles poles = poles_of(roles.panel, contents);
            const bool menuRaised = towards_ink(roles.panel, roles.menu, poles) && shows(roles.panel, roles.menu);
            if (menuRaised && weakest_content(roles.menu, contents) >= 1.0) {
                return roles.menu;
            }
            const theme_colour lifted = step_apart(roles.panel, poles.ink, contents);
            if (shows(roles.panel, lifted)) {
                return lifted;
            }
            const theme_colour sunk = step_apart(roles.panel, poles.away, contents);
            const bool sunkFurther =
              theme_colour_difference(roles.panel, sunk) > theme_colour_difference(roles.panel, lifted);
            return sunkFurther ? sunk : lifted;
        }

        /// <summary>
        /// POPUP_LINE: line2 where it lies MIN_STATE_STEP from both 'popup' (inside the edge, around a separator) and
        /// panel (outside the edge); else line2 moved in steps of 1 / ACCENT_FILL_STEPS towards the pole away from the
        /// ink (the shadow's side), then towards the ink's, the first that lies that far from both; where none does,
        /// the one that lies furthest from the nearer of them.
        /// </summary>
        [[nodiscard]] theme_colour derive_popup_line(const theme_colours &roles, const theme_colour &popup) noexcept {
            const auto apart = [&roles, &popup](const theme_colour &line) noexcept {
                return std::min(theme_colour_difference(line, popup), theme_colour_difference(line, roles.panel));
            };
            if (apart(roles.line2) >= MIN_STATE_STEP) {
                return roles.line2;
            }
            const ink_poles poles = poles_of(roles.panel, popup_contents(roles));
            theme_colour best = roles.line2;
            f64 bestApart = apart(roles.line2);
            for (const theme_colour &pole : {poles.away, poles.ink}) {
                for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                    const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                    const theme_colour moved = mix_theme_colours(roles.line2, pole, amount);
                    const f64 distance = apart(moved);
                    if (distance >= MIN_STATE_STEP) {
                        return moved;
                    }
                    if (distance > bestApart) {
                        best = moved;
                        bestApart = distance;
                    }
                }
            }
            return best;
        }

        /// <summary>
        /// SHADE: black at the least opacity k / 255 from SHADE_MIN_OPACITY to SHADE_MAX_OPACITY at which panel under
        /// it lies MIN_HELD_STEP from panel; SHADE_MAX_OPACITY where none does. Black never lightens what it covers.
        /// </summary>
        [[nodiscard]] theme_colour derive_shade(const theme_colours &roles) noexcept {
            const u32 least = static_cast<u32>(std::lround(SHADE_MIN_OPACITY * 255.0f));
            const u32 most = static_cast<u32>(std::lround(SHADE_MAX_OPACITY * 255.0f));
            for (u32 alpha = least; alpha <= most; ++alpha) {
                const theme_colour shaded = mix_theme_colours(roles.panel, BLACK, static_cast<f32>(alpha) / 255.0f);
                if (theme_colour_difference(roles.panel, shaded) >= MIN_HELD_STEP) {
                    return theme_colour{0, 0, 0, static_cast<u8>(alpha)};
                }
            }
            return theme_colour{0, 0, 0, static_cast<u8>(most)};
        }

        /*-------------------------------------------------------------------*/
        // Dimmed content and the drop marker

        // The surfaces dimmed content is drawn on: a tree's and a list's rows lie on panel, a section's on head, a
        // log's on sunken.
        constexpr usize DIMMED_SURFACE_COUNT = 3;

        /// <summary>
        /// DIMMED_TEXT (tokens.h, MIN_DIM_CONTRAST): faint where it lies MIN_DIM_CONTRAST from text; else faint moved
        /// towards panel in steps of 1 / ACCENT_FILL_STEPS until it does, as far as it keeps MIN_FAINT_CONTRAST on
        /// panel, head and sunken (faint's own contrast there where that is lower), the last step that kept it where
        /// none reaches the step.
        /// </summary>
        [[nodiscard]] theme_colour derive_dimmed_text(const theme_colours &roles) noexcept {
            if (theme_contrast_ratio(roles.faint, roles.text) >= MIN_DIM_CONTRAST) {
                return roles.faint;
            }
            const std::array<theme_colour, DIMMED_SURFACE_COUNT> surfaces = {roles.panel, roles.head, roles.sunken};
            std::array<f64, DIMMED_SURFACE_COUNT> floors = {};
            for (usize index = 0; index < surfaces.size(); ++index) {
                floors[index] = std::min(MIN_FAINT_CONTRAST, theme_contrast_ratio(roles.faint, surfaces[index]));
            }
            const auto keeps = [&surfaces, &floors](const theme_colour &dimmed) noexcept {
                for (usize index = 0; index < surfaces.size(); ++index) {
                    if (theme_contrast_ratio(dimmed, surfaces[index]) < floors[index]) {
                        return false;
                    }
                }
                return true;
            };
            theme_colour kept = roles.faint;
            for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                const theme_colour moved = mix_theme_colours(roles.faint, roles.panel, amount);
                if (!keeps(moved)) {
                    break;
                }
                kept = moved;
                if (theme_contrast_ratio(moved, roles.text) >= MIN_DIM_CONTRAST) {
                    break;
                }
            }
            return kept;
        }

        /// <summary>
        /// 'colour' where it keeps 'minimum' contrast on every one of 'fills'; else moved towards the pole further from
        /// the first fill in steps of 1 / ACCENT_FILL_STEPS until it does, or the step whose weakest contrast is
        /// highest.
        /// </summary>
        [[nodiscard]] theme_colour lift_to_contrast(
          const theme_colour &colour,
          std::span<const theme_colour> fills,
          f64 minimum
        ) noexcept {
            const auto weakest = [fills](const theme_colour &line) noexcept {
                f64 lowest = std::numeric_limits<f64>::infinity();
                for (const theme_colour &fill : fills) {
                    lowest = std::min(lowest, theme_contrast_ratio(line, fill));
                }
                return lowest;
            };
            theme_colour best = colour;
            f64 bestContrast = weakest(colour);
            if (bestContrast >= minimum || fills.empty()) {
                return colour;
            }
            const theme_colour &surface = fills.front();
            const theme_colour pole =
              theme_contrast_ratio(surface, WHITE) >= theme_contrast_ratio(surface, BLACK) ? WHITE : BLACK;
            for (u32 step = 1; step <= ACCENT_FILL_STEPS; ++step) {
                const f32 amount = static_cast<f32>(step) / static_cast<f32>(ACCENT_FILL_STEPS);
                const theme_colour moved = mix_theme_colours(colour, pole, amount);
                const f64 contrast = weakest(moved);
                if (contrast >= minimum) {
                    return moved;
                }
                if (contrast > bestContrast) {
                    best = moved;
                    bestContrast = contrast;
                }
            }
            return best;
        }

        /// <summary>
        /// DROP_LINE (tokens.h, MIN_DROP_LINE_CONTRAST): accent as it shows on panel, 'ghostHovered' and 'ghostHeld'
        /// (the fills of a row that is not selected).
        /// </summary>
        [[nodiscard]] theme_colour derive_drop_line(
          const theme_colours &roles,
          const theme_colour &ghostHovered,
          const theme_colour &ghostHeld
        ) noexcept {
            const std::array<theme_colour, 3> fills = {roles.panel, ghostHovered, ghostHeld};
            return lift_to_contrast(roles.accent, fills, MIN_DROP_LINE_CONTRAST);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Derived states

    state_steps derive_state_steps(
      const theme_colour &rest,
      const theme_colour &partner,
      f32 hoveredMix,
      f32 heldMix,
      std::span<const content_contrast> contents
    ) noexcept {
        // Under the pointer towards the ink's side: the partner where it lies there and shows, else the ink's pole.
        const ink_poles poles = poles_of(rest, contents);
        theme_colour hovered = content_mix(rest, partner, hoveredMix, contents);
        if (!shows(rest, hovered) || !towards_ink(rest, hovered, poles)) {
            hovered = content_mix(rest, poles.ink, INK_HOVERED_MIX, contents);
        }
        return finish_steps(rest, hovered, poles, heldMix, contents);
    }

    state_steps derive_state_steps(
      const theme_colour &rest,
      const theme_colour &partner,
      f32 hoveredMix,
      f32 heldMix,
      const theme_colour &text
    ) noexcept {
        const std::array<content_contrast, 1> contents = {{{text, MIN_TEXT_CONTRAST}}};
        return derive_state_steps(rest, partner, hoveredMix, heldMix, contents);
    }

    theme_colour accent_line_colour(const theme_colour &accent, const theme_colour &ink, f64 amount) noexcept {
        const theme_colour opaque{accent.r, accent.g, accent.b, 255};
        return accent_line(opaque, poles_for(away_from(ink) == BLACK)).at(std::isfinite(amount) ? amount : 0.0);
    }

    accent_fill_colours derive_accent_fill(const theme_colour &accent, const theme_colour &accentText) noexcept {
        // The theme's own ink, as on accentSoft, with the fill moved under it. White or black only where no fill that
        // still reads as the accent lets accentText read with the hover step taken; the better of them reaches 4.58:1
        // on any colour, so the fill there lies near accent itself.
        accent_fill_colours colours = {};
        colours.ink = accentText;
        std::optional<i32> step = accent_fill_step(accent, accentText);
        if (!step.has_value()) {
            const bool whiteReads = theme_contrast_ratio(WHITE, accent) >= theme_contrast_ratio(BLACK, accent);
            colours.ink = whiteReads ? WHITE : BLACK;
            step = accent_fill_step(accent, colours.ink);
        }
        // The fallback ink always finds a step (its hovered step near accent itself reads); should it not, the fill
        // rests on accent.
        const i32 rest = step.value_or(0);
        const ink_poles poles = poles_for(away_from(colours.ink) == BLACK);
        const accent_line line(accent, poles);
        colours.rest = line.at(line_amount(rest));

        // Hovered lies ACCENT_HOVERED_STEP back along the line, where the step keeps the ink readable; held goes on
        // towards the pole until it lies ACCENT_HELD_STEP from rest, raising the ink's contrast, or to the pole itself
        // where that lies MIN_HELD_STEP from rest, else between rest and hovered (a fill already at the pole).
        const std::optional<std::pair<theme_colour, f64>> hovered = hovered_on(line, rest);
        colours.hovered = hovered.has_value() ? hovered->first : colours.rest;
        std::optional<theme_colour> held = std::nullopt;
        for (i32 further = rest + 1; further <= static_cast<i32>(ACCENT_FILL_STEPS); ++further) {
            const theme_colour candidate = line.at(line_amount(further));
            if (theme_colour_difference(colours.rest, candidate) >= ACCENT_HELD_STEP) {
                held = candidate;
                break;
            }
        }
        if (!held.has_value()) {
            const theme_colour pole = line.at(1.0);
            const bool apart = theme_colour_difference(colours.rest, pole) >= MIN_HELD_STEP;
            const std::array<content_contrast, 1> inked = {{{colours.ink, MIN_TEXT_CONTRAST}}};
            held = apart ? pole : between_step(colours.rest, colours.hovered, inked);
        }
        colours.held = *held;
        return colours;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Names

    std::string_view to_string(colour_token token) noexcept {
        const usize index = static_cast<usize>(token);
        return index < COLOUR_TOKEN_NAMES.size() ? COLOUR_TOKEN_NAMES[index] : std::string_view();
    }

    std::optional<colour_token> find_colour_token(std::string_view name) noexcept {
        for (usize index = 0; index < COLOUR_TOKEN_NAMES.size(); ++index) {
            if (COLOUR_TOKEN_NAMES[index] == name) {
                return static_cast<colour_token>(index);
            }
        }
        return std::nullopt;
    }

    tone_colours colours_of(tone emphasis) noexcept {
        const usize index = static_cast<usize>(emphasis);
        return index < TONE_COLOURS.size() ? TONE_COLOURS[index] : TONE_COLOURS[0];
    }

    std::string_view to_string(tone emphasis) noexcept {
        const usize index = static_cast<usize>(emphasis);
        return index < TONE_NAMES.size() ? TONE_NAMES[index] : std::string_view();
    }

    f32 metric_base_value(metric size) noexcept {
        const usize index = static_cast<usize>(size);
        return index < METRICS.size() ? METRICS[index].base : 0.0f;
    }

    bool is_radius(metric size) noexcept {
        return size >= metric::RADIUS_CHECKBOX && size < metric::COUNT;
    }

    std::string_view to_string(metric size) noexcept {
        const usize index = static_cast<usize>(size);
        return index < METRICS.size() ? METRICS[index].name : std::string_view();
    }

    type_spec spec_of(type_role role) noexcept {
        const usize index = static_cast<usize>(role);
        return index < TYPE_SPECS.size() ? TYPE_SPECS[index] : TYPE_SPECS[static_cast<usize>(type_role::BODY)];
    }

    std::string_view to_string(type_role role) noexcept {
        const usize index = static_cast<usize>(role);
        return index < TYPE_ROLE_NAMES.size() ? TYPE_ROLE_NAMES[index] : std::string_view();
    }

    std::string_view to_string(fill_token fill) noexcept {
        const usize index = static_cast<usize>(fill);
        return index < FILL_NAMES.size() ? FILL_NAMES[index] : std::string_view();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The scale

    f32 kit_font_size(f32 fontSize) noexcept {
        return positive_finite(fontSize) ? fontSize : KIT_BASE_FONT_SIZE;
    }

    f32 kit_scale(f32 fontSize, f32 uiScale) noexcept {
        const f32 ui = positive_finite(uiScale) ? uiScale : 1.0f;
        return std::clamp(kit_font_size(fontSize) / KIT_BASE_FONT_SIZE * ui, MIN_KIT_SCALE, MAX_KIT_SCALE);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The token set

    const theme_colour &token_set::colour(colour_token token) const noexcept {
        const usize index = index_of(token);
        return index < colours.size() ? colours[index] : CLEAR_COLOUR;
    }

    f32 token_set::px(metric size) const noexcept {
        const usize index = static_cast<usize>(size);
        return index < metrics.size() ? metrics[index] : 0.0f;
    }

    const theme_fill &token_set::fill(fill_token token) const noexcept {
        const usize index = static_cast<usize>(token);
        return index < fills.size() ? fills[index] : fills[0];
    }

    token_set make_token_set(const theme &value, f32 uiScale) {
        token_set tokens = {};
        tokens.scale = kit_scale(value.fonts.size, uiScale);
        tokens.fonts = value.fonts;

        // Roles, the status text, the derived states and the constants.
        const theme_colours &roles = value.colours;
        for (usize index = 0; index < ROLE_MEMBERS.size(); ++index) {
            if (ROLE_MEMBERS[index] != nullptr) {
                tokens.colours[index] = roles.*(ROLE_MEMBERS[index]);
            }
        }
        tokens.colours[index_of(colour_token::STATUS_TEXT)] = value.chrome.statusText;

        // The popups' surface first: a menu's rows (ghosts) and its disabled rows are drawn on it.
        const theme_colour popup = derive_popup(roles);
        tokens.colours[index_of(colour_token::POPUP)] = popup;
        tokens.colours[index_of(colour_token::POPUP_LINE)] = derive_popup_line(roles, popup);
        tokens.colours[index_of(colour_token::SHADE)] = derive_shade(roles);

        // A plain control's hovered and held fills carry its text, a muted detail (a dropdown's value) and the Play
        // button's icon (3.16.12): each keeps its contrast on them, as on the control fill at rest.
        const std::array<content_contrast, 3> plainContents = {{
            {roles.text, MIN_TEXT_CONTRAST},
            {roles.muted, MIN_TEXT_CONTRAST},
            {roles.play, MIN_ICON_CONTRAST},
        }};
        state_steps plain =
          derive_state_steps(roles.control, roles.accentSoft, CONTROL_HOVERED_MIX, CONTROL_HELD_MIX, plainContents);
        const std::array<theme_colour, FRAMED_SURFACE_COUNT> framedSurfaces = {roles.panel, roles.head};
        plain.held = held_apart(roles.control, plain.hovered, plain.held, framedSurfaces, plainContents);
        set_steps(tokens, colour_token::CONTROL_HOVERED, colour_token::CONTROL_HELD, plain);
        // A ghost carries what a plain control does, and a section header's title in strong. The warning and error
        // tones, ghosts in their own colours, take the same steps under those.
        const std::array<content_contrast, 4> ghostHeldContents = {{
            {roles.text, MIN_TEXT_CONTRAST},
            {roles.muted, MIN_TEXT_CONTRAST},
            {roles.play, MIN_ICON_CONTRAST},
            {roles.strong, MIN_TEXT_CONTRAST},
        }};
        const std::array<content_contrast, 2> alertContents = {{
            {roles.warning, MIN_TEXT_CONTRAST},
            {roles.error, MIN_TEXT_CONTRAST},
        }};
        const theme_colour ghostHovered =
          content_mix(roles.control, roles.accentSoft, GHOST_HOVERED_MIX, plainContents);
        tokens.colours[index_of(colour_token::GHOST_HOVERED)] = ghostHovered;
        tokens.colours[index_of(colour_token::GHOST_HELD)] =
          derive_ghost_held(roles, popup, ghostHovered, ghostHeldContents);
        const theme_colour alertHovered =
          content_mix(roles.control, roles.accentSoft, GHOST_HOVERED_MIX, alertContents);
        tokens.colours[index_of(colour_token::ALERT_HOVERED)] = alertHovered;
        tokens.colours[index_of(colour_token::ALERT_HELD)] =
          derive_ghost_held(roles, popup, alertHovered, alertContents);
        const std::array<content_contrast, 1> errorContents = {{{roles.error, MIN_TEXT_CONTRAST}}};
        const theme_colour errorSoft =
          content_mix(poles_of(roles.panel, errorContents).away, roles.error, ERROR_SOFT_MIX, errorContents);
        tokens.colours[index_of(colour_token::ERROR_SOFT)] = errorSoft;
        set_steps(
          tokens,
          colour_token::ERROR_HOVERED,
          colour_token::ERROR_HELD,
          derive_state_steps(errorSoft, roles.error, TONE_HOVERED_MIX, TONE_HELD_MIX, roles.error)
        );
        // A sunken box pressed (a clear checkbox's box, a FIELD dropdown): its own press, MIN_HELD_STEP from sunken,
        // under a FIELD dropdown's value in strong and its muted placeholder, chevron and mixed dash.
        const std::array<content_contrast, 2> sunkenContents = {{
            {roles.strong, MIN_TEXT_CONTRAST},
            {roles.muted, MIN_TEXT_CONTRAST},
        }};
        tokens.colours[index_of(colour_token::SUNKEN_HELD)] =
          derive_sunken_held(roles.sunken, tokens.colours[index_of(colour_token::GHOST_HELD)], sunkenContents);
        tokens.colours[index_of(colour_token::ROW_HOVERED)] =
          readable_mix(roles.panel, roles.accentSoft, ROW_HOVERED_MIX, roles.text);
        set_steps(
          tokens,
          colour_token::SELECTED_HOVERED,
          colour_token::SELECTED_HELD,
          derive_state_steps(roles.accentSoft, roles.accent, SELECTED_HOVERED_MIX, SELECTED_HELD_MIX, roles.accentText)
        );
        tokens.colours[index_of(colour_token::FOCUS_RING)] = roles.accent;
        const accent_fill_colours accentFill = derive_accent_fill(roles.accent, roles.accentText);
        tokens.colours[index_of(colour_token::ACCENT_FILL_TEXT)] = accentFill.ink;
        tokens.colours[index_of(colour_token::ACCENT_FILL)] = accentFill.rest;
        tokens.colours[index_of(colour_token::ACCENT_HOVERED)] = accentFill.hovered;
        tokens.colours[index_of(colour_token::ACCENT_HELD)] = accentFill.held;
        set_steps(
          tokens,
          colour_token::PLAY_HOVERED,
          colour_token::PLAY_HELD,
          derive_state_steps(roles.playSoft, roles.play, TONE_HOVERED_MIX, TONE_HELD_MIX, roles.playText)
        );
        set_steps(
          tokens,
          colour_token::PERSIST_HOVERED,
          colour_token::PERSIST_HELD,
          derive_state_steps(roles.persistSoft, roles.persist, TONE_HOVERED_MIX, TONE_HELD_MIX, roles.persist)
        );
        tokens.colours[index_of(colour_token::DISABLED_TEXT)] = derive_disabled_text(roles, popup);
        tokens.colours[index_of(colour_token::DISABLED_LINE)] = derive_disabled_line(roles);
        tokens.colours[index_of(colour_token::DIMMED_TEXT)] = derive_dimmed_text(roles);
        tokens.colours[index_of(colour_token::DROP_LINE)] =
          derive_drop_line(roles, ghostHovered, tokens.colours[index_of(colour_token::GHOST_HELD)]);
        const std::array<theme_colour, 2> bandFills = {roles.sunken, roles.panel};
        for (usize band = 0; band < BAND_COLOURS.size(); ++band) {
            tokens.colours[index_of(colour_token::BAND_SCENE) + band] =
              lift_to_contrast(BAND_COLOURS[band], bandFills, MIN_ICON_CONTRAST);
        }
        tokens.colours[index_of(colour_token::AXIS_X)] = AXIS_X_COLOUR;
        tokens.colours[index_of(colour_token::AXIS_Y)] = AXIS_Y_COLOUR;
        tokens.colours[index_of(colour_token::AXIS_Z)] = AXIS_Z_COLOUR;
        tokens.colours[index_of(colour_token::AXIS_TEXT)] = AXIS_TEXT_COLOUR;
        tokens.colours[index_of(colour_token::AXIS_WIDGET_TEXT)] = AXIS_WIDGET_TEXT_COLOUR;
        tokens.colours[index_of(colour_token::ONLINE)] = ONLINE_COLOUR;
        tokens.colours[index_of(colour_token::CLEAR)] = CLEAR_COLOUR;

        // Sizes snap to whole pixels so rows and bars tile without seams; lines never vanish; radii follow rounding.
        const f32 rounding = std::isfinite(value.metrics.rounding) ?
          std::clamp(value.metrics.rounding, 0.0f, MAX_ROUNDING) :
          MOCKUP_ROUNDING;
        for (usize index = 0; index < METRICS.size(); ++index) {
            const metric size = static_cast<metric>(index);
            const f32 scaled = METRICS[index].base * tokens.scale;
            if (is_radius(size)) {
                tokens.metrics[index] = scaled * rounding / MOCKUP_ROUNDING;
            } else if (size == metric::LINE_WIDTH || size == metric::OVERLINE) {
                tokens.metrics[index] = std::max(1.0f, std::round(scaled));
            } else {
                tokens.metrics[index] = std::round(scaled);
            }
        }

        tokens.fills[static_cast<usize>(fill_token::TITLE)] = value.chrome.title;
        tokens.fills[static_cast<usize>(fill_token::TOOLBAR)] = value.chrome.toolbar;
        tokens.fills[static_cast<usize>(fill_token::STATUS)] = value.chrome.status;
        tokens.fills[static_cast<usize>(fill_token::VIEWPORT)] = value.chrome.viewportBackdrop;
        return tokens;
    }
}
