#include "editor/ui/example_projects.h"

#include "editor/kit/widget_look.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/ui_common.h"
#include "editor/ui/ui_forms.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <string_view>

namespace conjure::editor::ui {

    namespace {
        using colour = kit::colour_token;
        using role = kit::type_role;

        enum class example_action : u8 {
            NONE,
            DOWNLOAD,
            CANCEL,
            CREATE,
            UNINSTALL
        };

        // A still supplied with the editor. The approved crop shows the drone, relics, and dock
        // from the 16:9 flight picture. Other examples show the centre at the same card aspect.
        void draw_cover(const kit::painter &paint, const kit::rect &box, u64 image, std::string_view id) {
            if (box.empty()) {
                return;
            }
            const f32 radius = kit::view_px(4.0f, paint.tokens());
            paint.fill(box, colour::SUNKEN, radius);
            if (image != 0) {
                const bool grid = id == "grid-sweeper";
                const f32 height = grid ? 144.0f / 297.0f : 1.0f;
                const f32 width = height * (box.width() / box.height()) * (9.0f / 16.0f);
                const f32 centre = grid ? 253.0f / 528.0f : 0.5f;
                const math::vec2 from(centre - 0.5f * width, grid ? 53.0f / 297.0f : 0.0f);
                paint.image(image, box, from, from + math::vec2(width, height), radius);
            }
        }

        void draw_progress(const kit::painter &paint, const kit::rect &box, const example_pack &entry) {
            if (box.empty()) {
                return;
            }
            const f64 fraction = entry.bytes == 0 ? 0.0 :
              std::min(1.0, static_cast<f64>(entry.received) / static_cast<f64>(entry.bytes));
            const auto &tokens = paint.tokens();
            const f32 height = kit::view_px(4.0f, tokens);
            const kit::rect track{{box.min.x, box.max.y - height}, box.max};
            paint.fill(track, colour::CONTROL_LINE, height * 0.5f);
            if (fraction > 0.0) {
                auto filled = track;
                filled.max.x = filled.min.x + static_cast<f32>(fraction) * track.width();
                paint.fill(filled, colour::ACCENT, height * 0.5f);
            }
            std::array<char, 4> buffer = {};
            auto end = std::to_chars(buffer.data(), buffer.data() + 3, static_cast<u32>(fraction * 100.0)).ptr;
            *end++ = '%';
            const std::string_view percent(buffer.data(), end);
            auto line = box;
            line.max.y = track.min.y - kit::view_px(5.0f, tokens);
            paint.text_in(role::CAPTION, line, colour::MUTED, percent, kit::text_align::RIGHT);
            line.max.x -= kit::view_px(37.0f, tokens);
            paint.text_in(role::CAPTION, line, colour::MUTED, "Downloading");
        }

        void draw_description(const kit::painter &paint, std::string_view text, kit::rect line) {
            const auto &metrics = kit::require_kit().metrics();
            for (usize i = 0; i < 3 && !text.empty(); ++i) {
                const auto end = i == 2 ? text.size() : support::wrap_line_end(text, line.width(), role::BODY, metrics);
                paint.text_in(role::BODY, line, colour::BODY_TEXT, text.substr(0, end));
                text = core::str::trim(text.substr(end));
                const f32 height = line.height();
                line.min.y += height;
                line.max.y += height;
            }
        }

        [[nodiscard]] example_action draw_card(
          const example_pack &entry,
          const kit::rect &area,
          u64 image,
          std::string_view size,
          std::string_view problem
        ) {
            const auto &kit = kit::require_kit();
            const auto px = [&kit](f32 value) {
                return kit::view_px(value, kit.tokens());
            };
            const bool installed = entry.state == example_state::INSTALLED;
            const bool running = entry.state == example_state::DOWNLOADING;
            const std::string_view key = installed ? "use_example" : (running ? "cancel_download" : "download");
            const kit::button_props props = {
              .label = installed ? "New Project..." : (running ? "Cancel" : "Download"),
              .look = running ? kit::button_look::FRAMED : kit::button_look::PRIMARY,
              .fill = true
            };
            const auto inset = area.inset(px(7.0f));
            // Below the column's usual width, shrink the picture with its aspect intact. Let
            // feedback and actions use the whole line once they fit under the smaller picture.
            const f32 width = std::clamp(std::round(inset.width() * 204.0f / 496.0f), 0.0f, px(204.0f));
            const f32 height = std::min(inset.height(), std::round(width * 144.0f / 204.0f));
            const bool compact = height <= px(78.0f);
            const f32 top = compact ? inset.min.y : kit::centre_in(inset.min.y, inset.height(), height);
            const auto cover = kit::rect::at({inset.min.x, top}, {width, height});
            const f32 left = cover.max.x + px(compact ? 8.0f : 16.0f);
            const f32 actions = compact ? inset.min.x : left;
            const f32 right = std::max(left, inset.max.x - px(3.0f));
            const f32 bottom = inset.max.y - px(7.0f);
            const f32 buttonWidth = std::max(px(85.0f), kit::measure(props, kit.metrics(), kit.tokens()).x);
            const kit::rect button{{std::max(actions, right - buttonWidth), bottom - px(26.0f)}, {right, bottom}};
            const kit::rect status{{actions, button.min.y}, {button.min.x - px(10.0f), bottom}};
            const auto mouse = kit::mouse_position();
            const bool pointed = mouse && area.contains(*mouse) && kit::window_hovered_for_context_press();
            const bool focused = kit::detail::has_keyboard_focus(kit::widget_id(key));
            bool disabled = false;
            {
                kit::widget_scope row("example", area, kit::detail::frame_options(kit::widget_kind::LIST_ROW));
                disabled = row.disabled();
                const bool lit = !disabled && (pointed || focused || kit::is_popup_open("example_menu"));
                const auto fill = lit ? colour::CONTROL : colour::CLEAR;
                const auto edge = lit ? colour::ACCENT : colour::CLEAR;
                row.describe(fill, edge, colour::STRONG, role::HEADING);
                if (row.visible()) {
                    const auto paint = row.paint();
                    paint.fill(area, fill, px(7.0f));
                    paint.stroke(area, edge, px(7.0f));
                    draw_cover(paint, cover, image, entry.id);
                    const f32 title = inset.min.y + px(7.0f);
                    const kit::rect heading{{left, title}, {right, title + px(17.0f)}};
                    paint.text_in(role::HEADING, heading, colour::STRONG, entry.name);
                    draw_description(
                      paint, entry.description, {{left, title + px(23.0f)}, {right, title + px(40.0f)}}
                    );
                    if (running) {
                        draw_progress(paint, status, entry);
                    } else {
                        paint.text_in(role::BODY, status, colour::MUTED, installed ? "Installed" : size);
                    }
                }
            }
            if (!problem.empty()) {
                const kit::rect error{{actions, button.min.y - px(23.0f)}, {right, button.min.y - px(6.0f)}};
                kit::label({.text = problem, .colour = colour::ERR}, error);
                (void) kit::tooltip(problem);
            }
            {
                const bool blocked = !installed && !running && !entry.disabledReason.empty();
                const kit::disabled_scope off(blocked);
                if (kit::button(key, props, button)) {
                    return installed ? example_action::CREATE :
                      (running ? example_action::CANCEL : example_action::DOWNLOAD);
                }
                if (blocked) {
                    (void) kit::tooltip(entry.disabledReason);
                }
            }
            if (!installed || disabled) {
                return example_action::NONE;
            }
            using key_code = platform::key;
            const bool keyboard = focused && !kit::any_popup_open() &&
              (kit::key_chord_pressed(key_code::MENU) ||
               kit::key_chord_pressed(key_code::F10, platform::key_modifier_flags::SHIFT));
            if (keyboard || (pointed && kit::mouse_released(kit::mouse_button::RIGHT))) {
                kit::open_popup("example_menu");
            }
            const kit::context_menu menu("example_menu", {.target = kit::context_target::NONE});
            if (menu.open()) {
                if (kit::menu_item("uninstall", {.label = "Uninstall", .enabled = entry.disabledReason.empty()})) {
                    return example_action::UNINSTALL;
                }
                if (!entry.disabledReason.empty()) {
                    (void) kit::tooltip(entry.disabledReason);
                }
            }
            return example_action::NONE;
        }
    }

    std::string_view example_projects::draw(
      editor_context &context,
      example_packs &service,
      recent_icons &pictures,
      const kit::rect &area
    ) {
        const auto &tokens = kit::require_kit().tokens();
        const f32 height = kit::view_px(158.0f, tokens);
        f32 top = area.min.y;
        pictures.begin(context);
        const auto entries = service.entries();
        mCards.resize(entries.size());
        example_action action = example_action::NONE;
        usize chosen = 0;
        for (usize index = 0; index < entries.size(); ++index) {
            const auto &entry = entries[index];
            const kit::id_scope scope(entry.id);
            auto &cache = mCards[index];
            if (cache.id != entry.id || cache.picture != entry.picture || cache.bytes != entry.bytes) {
                cache = {};
                cache.id = entry.id;
                cache.picture = entry.picture;
                cache.path = support::utf8_from_path(entry.picture);
                cache.bytes = entry.bytes;
                cache.size = core::str::format_short_bytes(entry.bytes);
            }
            if (cache.state != entry.state) {
                cache.state = entry.state;
                cache.problem.clear();
            }
            const kit::rect row{{area.min.x, top}, {area.max.x, top + height}};
            const auto image = pictures.cover(context, cache.path);
            const auto &problem = cache.problem.empty() ? entry.error : cache.problem;
            const auto pressed = draw_card(entry, row, image, cache.size, problem);
            if (pressed != example_action::NONE) {
                action = pressed;
                chosen = index;
            }
            top += height + kit::view_px(3.0f, tokens);
        }
        // No call into the service while drawing its snapshot. Even the argument belongs to this screen.
        if (action == example_action::NONE) {
            return {};
        }
        auto &selected = mCards[chosen];
        selected.problem.clear();
        if (action == example_action::CREATE) {
            return selected.id;
        }
        if (action == example_action::CANCEL) {
            service.cancel(selected.id);
        } else {
            auto result = action == example_action::DOWNLOAD ? service.download(selected.id) :
              service.uninstall(selected.id);
            if (!result.has_value()) {
                selected.problem = result.get_error().message();
            }
        }
        return {};
    }
}
