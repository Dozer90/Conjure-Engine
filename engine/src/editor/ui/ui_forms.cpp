#include "editor/ui/ui_forms.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/prompt.h"

#include "conjure/core/assert.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace conjure::editor::ui::support {

    bool bin_button(std::string_view key, std::string_view label, const kit::rect &area) {
        constexpr std::string_view BIN = "action.bin";
        auto &icons = kit::require_kit().icons();
        if (!icons.contains(BIN)) {
            const auto added = icons.add(BIN,
              R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" )"
              R"(stroke-linejoin="round" stroke-linecap="round">)"
              R"(<path d="M5.75 1.25h4.5"/><path d="M0.9 3.75h14.2"/>)"
              R"(<path d="M2.75 4 3.75 14.5h8.5L13.25 4"/>)"
              R"(<path d="M6.5 6.5v5.25"/><path d="M9.5 6.5v5.25"/></svg>)"
            );
            CONJURE_ASSERT(added.has_value(), "the bin must be a kit icon");
            (void) added;
        }
        const bool pressed = kit::icon_button(key, {
          .icon = BIN, .label = label, .iconSize = kit::metric::ICON, .iconColour = kit::colour_token::MUTED
        }, area);
        (void) kit::tooltip(label);
        return pressed;
    }

    namespace {
        /// <summary>
        /// A paragraph's widget: a passive LABEL that neither takes the keyboard focus nor needs a key.
        /// </summary>
        constexpr kit::widget_options PARAGRAPH_OPTIONS = {
          .kind = kit::widget_kind::LABEL,
          .interactive = false,
          .focusable = false,
        };

        /// <summary>
        /// Calls 'line' with each line of 'text' wrapped at 'width' (wrap_line_end), the spaces between them and any
        /// empty line left out.
        /// </summary>
        template <typename LineFunction>
        void for_each_line(
          std::string_view text,
          f32 width,
          kit::type_role role,
          const kit::text_metrics &metrics,
          LineFunction &&line
        ) {
            std::string_view rest = text;
            while (!rest.empty()) {
                const usize start = rest.find_first_not_of(' ');
                if (start == std::string_view::npos) {
                    return;
                }
                rest.remove_prefix(start);
                const usize end = wrap_line_end(rest, width, role, metrics);
                if (end == 0) {
                    // A line break with nothing before it: an empty line, left out.
                    rest.remove_prefix(1);
                    continue;
                }
                line(rest.substr(0, end));
                rest.remove_prefix(end);
                // The spaces after the line, then the line break that may have ended it.
                const usize next = rest.find_first_not_of(' ');
                if (next == std::string_view::npos) {
                    return;
                }
                rest.remove_prefix(next);
                if (rest.front() == '\n') {
                    rest.remove_prefix(1);
                }
            }
        }
    }

    usize wrap_line_end(std::string_view text, f32 width, kit::type_role role, const kit::text_metrics &metrics) {
        const std::string_view segment = text.substr(0, text.find('\n'));
        usize fitting = 0;
        usize wordEnd = 0;
        while (wordEnd < segment.size()) {
            const usize wordStart = segment.find_first_not_of(' ', wordEnd);
            if (wordStart == std::string_view::npos) {
                break;
            }
            wordEnd = std::min(segment.find(' ', wordStart), segment.size());
            // The first word stays on the line whatever its width: a line never holds nothing.
            if (fitting != 0 && metrics.measure(role, segment.substr(0, wordEnd)).x > width) {
                break;
            }
            fitting = wordEnd;
        }
        return fitting;
    }

    void paragraph(std::string_view text, kit::type_role role, kit::colour_token colour, f32 limit) {
        kit::kit_context &kit = kit::require_kit();
        const kit::text_metrics &metrics = kit.metrics();
        const f32 left = std::max(0.0f, kit::available_width());
        const f32 width = limit > 0.0f ? std::min(left, limit) : left;
        // Measured first, so the widget is as tall as its lines and as wide as the widest (at most the width).
        usize lines = 0;
        f32 widest = 0.0f;
        for_each_line(text, width, role, metrics, [&](std::string_view line) {
            ++lines;
            widest = std::max(widest, std::min(metrics.measure(role, line).x, width));
        });
        if (lines == 0) {
            return;
        }
        const f32 lineHeight = metrics.measure(role, std::string_view()).y;
        kit::widget_scope scope({}, math::vec2(widest, lineHeight * static_cast<f32>(lines)), PARAGRAPH_OPTIONS);
        const kit::colour_token shown = scope.disabled() ? kit::colour_token::DISABLED_TEXT : colour;
        scope.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, shown, role);
        if (!scope.visible()) {
            return;
        }
        const kit::painter paint = scope.paint();
        math::vec2 corner = scope.bounds().min;
        for_each_line(text, width, role, metrics, [&](std::string_view line) {
            const f32 lineWidth = std::min(metrics.measure(role, line).x, width);
            paint.text_in(role, kit::rect::at(corner, math::vec2(lineWidth, lineHeight)), shown, line);
            corner.y += lineHeight;
        });
    }

    void cut_paragraph(
      std::string_view key,
      std::string_view text,
      const kit::rect &area,
      usize lines,
      kit::colour_token colour
    ) {
        constexpr auto ROLE = kit::type_role::BODY;
        kit::kit_context &kit = kit::require_kit();
        const kit::text_metrics &metrics = kit.metrics();
        bool cut = false;
        {
            kit::widget_scope scope(key, area, PARAGRAPH_OPTIONS);
            scope.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, colour, ROLE);
            kit.record().append_text(scope.record_index(), text);
            if (!scope.visible() || scope.paint().draw_list() == nullptr) {
                return;
            }
            const kit::painter paint(*scope.paint().draw_list(), kit);
            const math::vec2 size(area.width(), area.height() / static_cast<f32>(lines));
            usize line = 0;
            for_each_line(text, size.x, ROLE, metrics, [&](std::string_view shown) {
                if (line == lines) {
                    return;
                }
                const auto top = area.min + math::vec2(0.0f, size.y * static_cast<f32>(line));
                ++line;
                if (line < lines) {
                    paint.text_in(ROLE, kit::rect::at(top, size), colour, shown);
                    return;
                }
                // The last line takes what is left of the text, up to its next line break.
                const auto rest = text.substr(static_cast<usize>(shown.data() - text.data()));
                std::string last(rest.substr(0, rest.find('\n')));
                cut = rest.find_first_not_of(" \r\n", last.size()) != std::string_view::npos;
                if (cut) {
                    last += "...";
                }
                cut = cut || kit::cuts_text(metrics.measure(ROLE, last).x, size.x);
                paint.text_in(ROLE, kit::rect::at(top, size), colour, last);
            });
        }
        if (cut) {
            (void) kit::tooltip(text);
        }
    }

    void section_note(
      kit::property_section &section,
      std::string_view text,
      kit::colour_token colour,
      std::string_view icon,
      f32 left
    ) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::text_metrics &metrics = kit.metrics();
        const f32 padding = kit.tokens().px(kit::metric::PAD_CONTROL);
        const f32 body = section.header().min.x + padding;
        const f32 inset = icon.empty() ? 0.0f : std::max(0.0f, left - body);
        const f32 mark = icon.empty() ? 0.0f : kit.tokens().px(kit::metric::ICON);
        const f32 gap = icon.empty() ? 0.0f : kit.tokens().px(kit::metric::GAP_ROW);
        const f32 width = std::max(1.0f, section.header().width() - 2.0f * padding - inset - mark - gap);
        const f32 lineHeight = metrics.measure(kit::type_role::CAPTION, std::string_view()).y;
        usize lines = 0;
        for_each_line(text, width, kit::type_role::CAPTION, metrics, [&lines](std::string_view) {
            ++lines;
        });
        if (lines == 0) {
            return;
        }
        const kit::rect area = section.place(math::vec2(0.0f, lineHeight * static_cast<f32>(lines)));
        f32 top = area.min.y;
        if (!icon.empty()) {
            const auto origin = math::vec2(left, top + (lineHeight - mark) * 0.5f);
            const kit::widget_scope badge("note_icon", kit::rect::at(origin, math::vec2(mark)), PARAGRAPH_OPTIONS);
            if (badge.visible()) {
                badge.paint().icon(icon, origin, mark, colour);
            }
        }
        const f32 start = icon.empty() ? area.min.x : std::min(area.max.x, left + mark + gap);
        for_each_line(text, width, kit::type_role::CAPTION, metrics, [&](std::string_view shown) {
            const kit::rect line{math::vec2(start, top), math::vec2(area.max.x, top + lineHeight)};
            kit::label({shown, kit::type_role::CAPTION, colour}, line);
            if (kit::cuts_text(metrics.measure(kit::type_role::CAPTION, shown).x, line.width())) {
                // A word wider than the body: the line is cut, so the note reads whole in its tooltip.
                (void) kit::tooltip(text);
            }
            top += lineHeight;
        });
    }

    void problem_line(std::string_view text) {
        if (text.empty()) {
            return;
        }
        paragraph(text, kit::type_role::BODY, kit::colour_token::ERR);
    }

    void append_open_scene(string_builder &line, const editor_context &context) {
        if (!context.scene_path().empty()) {
            line.append_asset_ref(context.scene_path());
            return;
        }
        const std::string_view name = context.has_scene() ? context.scene().name() : std::string_view();
        line.append_name(name.empty() ? "Untitled" : name, icons::SCENE);
    }

    string_builder message_line(std::string_view message) {
        std::string text(message);
        if (!text.empty()) {
            text.front() = core::str::to_upper(text.front());
        }
        constexpr std::string_view QUOTED = "'assets://";
        string_builder line = {};
        std::string_view rest = text;
        for (auto start = rest.find(QUOTED); start != std::string_view::npos; start = rest.find(QUOTED)) {
            const auto end = rest.find('\'', start + 1);
            if (end == std::string_view::npos) {
                break;
            }
            line.append(rest.substr(0, start)).append_asset_ref(rest.substr(start + 1, end - start - 1));
            rest.remove_prefix(end + 1);
        }
        line.append(rest);
        const bool ended = !rest.empty() && std::string_view(".!?:").find(rest.back()) != std::string_view::npos;
        return ended ? line : std::move(line.append("."));
    }

    void hint_line(std::string_view text) {
        paragraph(text, kit::type_role::BODY, kit::colour_token::MUTED);
    }
}
