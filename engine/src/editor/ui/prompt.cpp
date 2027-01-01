#include "conjure/editor/ui/prompt.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/widget.h"
#include "editor/kit/item_probe.h"
#include "editor/kit/prompt_box.h"
#include "editor/kit/typography.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/panels/asset_tile.h"

#include "conjure/core/assert.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <span>

namespace conjure::editor::ui {
    namespace {
        // All at 100 %.
        constexpr f32 PROMPT_WIDTH = 420.0f;
        constexpr f32 RECOVERY_TABLE_WIDTH = 840.0f;    // a name, a time, and a size beside each other in one line
        constexpr f32 TEXT_LINE = 18.0f;
        constexpr f32 REFERENCE_ICON = 14.0f;
        constexpr f32 REFERENCE_GAP = 5.0f;
        constexpr f32 LIST_GAP = 5.0f;
        constexpr f32 SUBTITLE_GAP = 10.0f;
        constexpr f32 BELOW_ROW_GAP = 1.0f;
        constexpr f32 BOX_COLUMN_GAP = 16.0f;
        constexpr f32 FORM_LABEL = 90.0f;
        constexpr f32 FORM_GAP = 14.0f;
        constexpr f32 REFERENCE_CELL = 190.0f;
        constexpr f32 BOX_SIDE = 10.0f;
        constexpr f32 BOX_TOP = 8.0f;
        constexpr f32 BAR = 6.0f;
        constexpr f32 RING = 24.0f;             // around the number of a running step
        constexpr f32 STEP_NAME_GAP = 4.0f;
        constexpr f32 RUNNING_NAME_GAP = 10.0f;
        constexpr f32 LOG_BOX = 164.0f;
        constexpr f32 LOG_LINE = 14.0f;
        constexpr f32 FEWEST_LOG_LINES = 3.0f;

        [[nodiscard]] f32 step_line(const kit::token_set &tokens) {
            return kit::height_of(kit::control_height::SMALL, tokens);
        }

        // Words of one piece on one line, or a whole reference.
        struct text_strip {
            usize piece = 0;
            usize row = 0;
            std::string_view text = {};
            f32 x = 0.0f;
            f32 width = 0.0f;
        };

        struct wrapped_text {
            std::vector<text_strip> strips = {};
            std::vector<f32> widths = {};       // of each row
        };

        [[nodiscard]] kit::type_role role_of(const string_builder::piece &piece) noexcept {
            return piece.strong ? kit::type_role::HEADING : kit::type_role::BODY;
        }

        // Wrap the pieces as one text, which also breaks at its line breaks. A reference stays whole, and is cut only
        // when it is wider than a row.
        [[nodiscard]] wrapped_text wrap_pieces(const string_builder &text, f32 width, const kit::kit_context &kit) {
            const auto &metrics = kit.metrics();
            const auto &tokens = kit.tokens();
            const f32 lead = kit::popup_px(REFERENCE_ICON + REFERENCE_GAP, tokens);
            wrapped_text wrapped = {};
            wrapped.widths.push_back(0.0f);
            f32 x = 0.0f;
            usize breaks = 0;       // that wait for the words after them: one at the very end starts no row
            const auto next_row = [&] {
                wrapped.widths.push_back(0.0f);
                x = 0.0f;
            };
            const auto take_breaks = [&] {
                for (; breaks != 0; --breaks) {
                    next_row();
                }
            };
            const auto place = [&](usize piece, std::string_view words, f32 extent) {
                const usize row = wrapped.widths.size() - 1;
                auto &strips = wrapped.strips;
                // Words of a piece that follow each other are drawn as one text.
                if (!strips.empty() && strips.back().piece == piece && strips.back().row == row &&
                    !text.pieces()[piece].reference) {
                    auto &last = strips.back();
                    last.text = {last.text.data(), static_cast<usize>(words.data() + words.size() - last.text.data())};
                    last.width = metrics.measure(role_of(text.pieces()[piece]), last.text).x;
                    x = last.x + last.width;
                } else {
                    strips.push_back({piece, row, words, x, extent});
                    x += extent;
                }
                wrapped.widths.back() = x;
            };
            for (usize i = 0; i < text.pieces().size(); ++i) {
                const auto &piece = text.pieces()[i];
                const auto role = role_of(piece);
                if (piece.reference) {
                    take_breaks();
                    const f32 extent = lead + metrics.measure(role, piece.text).x;
                    if (x > 0.0f && x + extent > width) {
                        next_row();
                    }
                    place(i, piece.text, std::min(extent, width));
                    continue;
                }
                const auto wrap_line = [&](std::string_view rest) {
                    while (!rest.empty()) {
                        const usize start = std::min(rest.find_first_not_of(' '), rest.size());
                        const usize end = std::min(rest.find(' ', start), rest.size());
                        const auto word = rest.substr(0, end);
                        const f32 extent = metrics.measure(role, word).x;
                        if (x + extent <= width) {
                            place(i, word, extent);
                        } else {
                            if (x > 0.0f) {
                                next_row();
                            }
                            // A path without spaces can be wider than a row.
                            kit::detail::for_each_wrapped_line(
                              word.substr(start), width, metrics, role, [&](std::string_view part) {
                                  if (x > 0.0f) {
                                      next_row();
                                  }
                                  place(i, part, metrics.measure(role, part).x);
                              }
                            );
                        }
                        rest.remove_prefix(end);
                    }
                };
                std::string_view lines = piece.text;
                while (!lines.empty()) {
                    const usize end = std::min(lines.find('\n'), lines.size());
                    auto textLine = lines.substr(0, end);
                    if (textLine.ends_with('\r')) {
                        textLine.remove_suffix(1);
                    }
                    if (!textLine.empty()) {
                        take_breaks();
                        wrap_line(textLine);
                    }
                    if (end == lines.size()) {
                        break;
                    }
                    ++breaks;
                    lines.remove_prefix(end + 1);
                }
            }
            return wrapped;
        }

        // An entry of a log is one line. Only what follows a line break in it is broken between words, and each of its
        // rows keeps the spaces it starts with. A line break at its start gives no row of its own.
        [[nodiscard]] wrapped_text wrap_log_entry(const string_builder &entry, f32 width, const kit::kit_context &kit) {
            constexpr auto ROLE = kit::type_role::LOG;
            const auto &metrics = kit.metrics();
            wrapped_text wrapped = {};
            wrapped.widths.push_back(0.0f);
            const auto place = [&](usize piece, std::string_view words, f32 x) {
                const f32 extent = metrics.measure(ROLE, words).x;
                wrapped.strips.push_back({piece, wrapped.widths.size() - 1, words, x, extent});
                wrapped.widths.back() = x + extent;
            };
            bool broken = false;
            for (usize i = 0; i < entry.pieces().size(); ++i) {
                std::string_view rest = entry.pieces()[i].text;
                while (true) {
                    if (i == 0 && !broken && rest.starts_with('\n')) {
                        rest.remove_prefix(1);
                        broken = true;
                    }
                    const usize end = std::min(rest.find('\n'), rest.size());
                    const auto part = rest.substr(0, end);
                    if (!broken || wrapped.widths.back() > 0.0f) {
                        place(i, part, wrapped.widths.back());
                    } else {
                        const usize spaces = std::min(part.find_first_not_of(' '), part.size());
                        const f32 left = metrics.measure(ROLE, part.substr(0, spaces)).x;
                        const f32 room = std::max(1.0f, width - left);
                        bool first = true;
                        kit::detail::for_each_wrapped_line(
                          part.substr(spaces), room, metrics, ROLE, [&](std::string_view words) {
                              if (!std::exchange(first, false)) {
                                  wrapped.widths.push_back(0.0f);
                              }
                              place(i, words, left);
                          }
                        );
                    }
                    if (end == rest.size()) {
                        break;
                    }
                    rest.remove_prefix(end + 1);
                    wrapped.widths.push_back(0.0f);
                    broken = true;
                }
            }
            return wrapped;
        }

        // Most lists hold one reference a line. They need no measuring.
        [[nodiscard]] bool is_reference(const string_builder &text) noexcept {
            return text.pieces().size() == 1 && text.pieces().front().reference;
        }

        [[nodiscard]] bool starts_with_reference(const string_builder &text) noexcept {
            return !text.empty() && text.pieces().front().reference;
        }

        [[nodiscard]] f32 text_height(const string_builder &text, f32 width, const kit::kit_context &kit) {
            const usize rows = is_reference(text) ? 1 : wrap_pieces(text, width, kit).widths.size();
            return kit::popup_px(TEXT_LINE, kit.tokens()) * static_cast<f32>(rows);
        }

        // An asset, or a file by its path from the project's folder that lies in the assets.
        [[nodiscard]] bool is_asset_path(std::string_view path) noexcept {
            return path == "assets" || path.starts_with("assets/") || path.starts_with("assets://");
        }

        void draw_text(const string_builder &text, const kit::rect &area, kit::text_align align) {
            auto &kit = kit::require_kit();
            const auto &tokens = kit.tokens();
            const auto id = text.text();
            auto options = kit::detail::frame_options(kit::widget_kind::LABEL);
            options.hoverable = std::ranges::any_of(text.pieces(), [](const string_builder::piece &piece) {
                return !piece.path.empty();
            });
            kit::widget_scope scope("text", area, options);
            const auto colour = text.empty() ? kit::colour_token::BODY_TEXT : text.pieces().front().colour;
            scope.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, colour, kit::type_role::BODY);
            kit.record().append_text(scope.record_index(), id);
            if (!scope.visible() || scope.paint().draw_list() == nullptr) {
                return;
            }
            const kit::painter paint(*scope.paint().draw_list(), kit);
            const auto wrapped = wrap_pieces(text, area.width(), kit);
            const f32 height = kit::popup_px(TEXT_LINE, tokens);
            const f32 icon = kit::popup_px(REFERENCE_ICON, tokens);
            const f32 lead = icon + kit::popup_px(REFERENCE_GAP, tokens);
            const auto pointer = kit::mouse_position();
            for (const auto &strip : wrapped.strips) {
                const auto &piece = text.pieces()[strip.piece];
                const f32 spare = std::max(0.0f, area.width() - wrapped.widths[strip.row]);
                const f32 shift = align == kit::text_align::RIGHT ? spare :
                  align == kit::text_align::CENTRE ? std::floor(spare * 0.5f) : 0.0f;
                const math::vec2 at(
                  area.min.x + strip.x + shift, area.min.y + height * static_cast<f32>(strip.row)
                );
                auto cell = kit::rect::at(at, math::vec2(strip.width, height));
                if (!piece.reference) {
                    cell.max.x += 1.0f;
                    paint.text_in(role_of(piece), cell, piece.colour, strip.text);
                    continue;
                }
                paint.icon(piece.icon.name, {at.x, at.y + (height - icon) * 0.5f}, icon, piece.icon.colour);
                const kit::rect name{{at.x + lead, at.y}, {cell.max.x + 1.0f, cell.max.y}};
                paint.text_in(role_of(piece), name, piece.colour, strip.text);
                if (piece.path.empty() || !pointer || !cell.contains(*pointer) || !scope.hovered()) {
                    continue;
                }
                // The Assets panel, where a link leads, shows no file outside the assets.
                const bool asset = is_asset_path(piece.path);
                const bool link = asset && kit.link_exists(piece.path);
                if (link) {
                    kit::detail::show_link_pointer();
                }
                if (link && kit::mouse_clicked(kit::mouse_button::LEFT)) {
                    kit.follow_link(piece.path);
                } else if (kit::tooltip_due()) {
                    kit::show_tooltip(link || !asset ? piece.path : "Missing: " + piece.path);
                }
            }
        }

        // Where an asset is, as a person says it: "assets/textures/door.png".
        [[nodiscard]] std::string place_of(std::string_view path) {
            constexpr std::string_view SCHEME = "assets://";
            constexpr std::string_view ROOT = "assets";
            if (path.starts_with(SCHEME)) {
                path.remove_prefix(SCHEME.size());
            } else if (path == ROOT || path.starts_with("assets/")) {
                return std::string(path);
            }
            return path.empty() ? std::string(ROOT) : std::format("{}/{}", ROOT, path);
        }

        // The folder a file is in, "" for none. That of an asset starts below the assets folder unless it is 'whole'.
        [[nodiscard]] std::string folder_of(std::string_view path, bool whole) {
            constexpr std::string_view ASSETS = "assets/";
            while (path.size() > 1 && path.ends_with('/')) {
                path.remove_suffix(1);
            }
            std::string folder = is_asset_path(path) ? place_of(path) : std::string(path);
            const auto slash = folder.find_last_of("/\\");
            folder.resize(slash == std::string::npos ? 0 : slash + 1);
            if (!whole && folder.starts_with(ASSETS)) {
                folder.erase(0, ASSETS.size());
            }
            if (!folder.empty()) {
                folder.pop_back();
            }
            return folder;
        }

        // Lines that each hold the name of one of these files: those of one name are told apart by their folders.
        void name_folders_of_doubles(std::span<string_builder> lines, std::span<const std::string> paths) {
            std::map<std::string_view, usize> counts = {};
            for (const auto &text : lines) {
                ++counts[text.pieces().front().text];
            }
            std::vector<usize> doubles = {};
            for (usize i = 0; i < lines.size(); ++i) {
                if (counts[lines[i].pieces().front().text] > 1) {
                    doubles.push_back(i);
                }
            }
            // "scripts" outside the assets and "assets/scripts" are two folders.
            const bool whole = !std::ranges::all_of(paths, is_asset_path);
            for (const usize i : doubles) {
                const auto folder = folder_of(paths[i], whole);
                if (!folder.empty()) {
                    lines[i].append_note("   " + folder);
                }
            }
        }

        // The name of a control is quieter than its value, as in the forms.
        [[nodiscard]] string_builder control_label(string_builder label) {
            if (starts_with_reference(label)) {
                return label;
            }
            string_builder quiet = {};
            quiet.append_note(label.text());
            return quiet;
        }

        [[nodiscard]] string_builder strong_text(std::string_view text) {
            string_builder line = {};
            line.append_strong(text);
            return line;
        }
    }

    /*-----------------------------------------------------------------------*/
    // Icons and text

    prompt_icon icons::of_asset(std::string_view path) noexcept {
        struct ending {
            std::string_view text = {};
            std::string_view icon = {};
        };
        constexpr std::array ENDINGS = {
            ending{".scene.json", "tile.scene"}, ending{".prefab.json", "tile.prefab"},
            ending{".cs", SCRIPT_TILE_ICON}, ending{".cmat", "tile.material"},
            ending{".ui.json", "tile.ui"}, ending{".font.json", "tile.font"}, ending{".ttf", "tile.font"},
            ending{".otf", "tile.font"}, ending{".gltf", "tile.model"}, ending{".glb", "tile.model"},
            ending{".png", TEXTURE_TILE_ICON}, ending{".jpg", TEXTURE_TILE_ICON},
            ending{".jpeg", TEXTURE_TILE_ICON}, ending{".jxl", TEXTURE_TILE_ICON},
            ending{".tga", TEXTURE_TILE_ICON}, ending{".bmp", TEXTURE_TILE_ICON},
            ending{".hdr", "tile.environment"}, ending{".wav", SOUND_TILE_ICON}, ending{".ogg", SOUND_TILE_ICON},
            ending{".flac", SOUND_TILE_ICON}, ending{".mp3", SOUND_TILE_ICON},
        };
        const auto name = path.substr(path.find_last_of("/\\") + 1);
        for (const auto &[text, icon] : ENDINGS) {
            if (core::str::iends_with(name, text)) {
                return {icon};
            }
        }
        return name.find('.') == std::string_view::npos ? FOLDER : prompt_icon{"tile.file"};
    }

    string_builder::string_builder() = default;

    string_builder &string_builder::append(std::string_view text) {
        if (!text.empty()) {
            mPieces.push_back({.text = std::string(text)});
        }
        return *this;
    }

    string_builder &string_builder::append_strong(std::string_view text) {
        if (!text.empty()) {
            mPieces.push_back({.text = std::string(text), .colour = kit::colour_token::STRONG, .strong = true});
        }
        return *this;
    }

    string_builder &string_builder::append_note(std::string_view text) {
        if (!text.empty()) {
            mPieces.push_back({.text = std::string(text), .colour = kit::colour_token::MUTED});
        }
        return *this;
    }

    string_builder &string_builder::append_warning(std::string_view text) {
        if (!text.empty()) {
            mPieces.push_back({.text = std::string(text), .colour = kit::colour_token::WARNING});
        }
        return *this;
    }

    string_builder &string_builder::append_problem(std::string_view text) {
        if (!text.empty()) {
            mPieces.push_back({.text = std::string(text), .colour = kit::colour_token::ERR});
        }
        return *this;
    }

    string_builder &string_builder::append_asset_ref(std::string_view path) {
        return append_asset_ref(path, icons::of_asset(path));
    }

    string_builder &string_builder::append_asset_ref(std::string_view path, prompt_icon icon) {
        while (path.size() > 1 && path.ends_with('/')) {
            path.remove_suffix(1);
        }
        auto name = path.substr(path.find_last_of("/\\") + 1);
        // The icon says which kind of file it is, and the tooltip its whole path.
        for (const std::string_view suffix : {".scene.json", ".prefab.json"}) {
            if (name.size() > suffix.size() && name.ends_with(suffix)) {
                name.remove_suffix(suffix.size());
            }
        }
        auto place = place_of(path);
        mPieces.push_back({
          .text = name.empty() ? place : std::string(name),
          .path = std::move(place),
          .icon = icon,
          .colour = kit::colour_token::STRONG,
          .reference = true
        });
        return *this;
    }

    string_builder &string_builder::append_file_ref(std::string_view path) {
        append_asset_ref(path);
        if (!is_asset_path(path)) {
            mPieces.back().path = path;
        }
        return *this;
    }

    string_builder &string_builder::append_name(std::string_view name, prompt_icon icon) {
        mPieces.push_back({
          .text = std::string(name), .icon = icon, .colour = kit::colour_token::STRONG, .reference = true
        });
        return *this;
    }

    std::string string_builder::text() const {
        std::string whole = {};
        for (const auto &part : mPieces) {
            whole += part.text;
        }
        return whole;
    }

    /*-----------------------------------------------------------------------*/
    // Drawing

    struct prompt::drawing {
        prompt &owner;
        kit::kit_context &kit;
        bool focusField = false;
        bool afterRow = false;      // the last line drawn stands close to a row after it

        [[nodiscard]] f32 px(f32 base) const {
            return kit::popup_px(base, kit.tokens());
        }

        [[nodiscard]] f32 control_height() const {
            return kit.tokens().px(kit::metric::CONTROL_HEIGHT);
        }

        // A line that stands close to its neighbours: a list's, a form's.
        [[nodiscard]] static bool is_row(const line &item) {
            return item.kind != line_kind::BOX && item.kind != line_kind::WIDGETS &&
              item.kind != line_kind::STEP && item.kind != line_kind::PROGRESS && item.kind != line_kind::SUBTITLE &&
              (item.kind != line_kind::WORDS || item.labelled || starts_with_reference(item.text));
        }

        // Words under a row with a control belong to that row, so they stand closer to it than the next row does.
        [[nodiscard]] static f32 gap_between(const line &above, const line &item) {
            const bool words = item.kind == line_kind::WORDS && !item.labelled;
            const bool control = is_row(above) && above.kind != line_kind::WORDS;
            if (words && control) {
                return BELOW_ROW_GAP;
            }
            const bool wordsAbove = above.kind == line_kind::WORDS && !is_row(above);
            const bool begins = is_row(item) && item.kind != line_kind::WORDS && wordsAbove;
            return item.kind == line_kind::SUBTITLE || begins ? SUBTITLE_GAP : LIST_GAP;
        }

        [[nodiscard]] static bool full_width(const line &item) {
            return item.kind == line_kind::SUBTITLE || item.kind == line_kind::PROGRESS;
        }

        // The room the labels of neighbouring lines share, 0 without any. In a form they keep a common least width.
        [[nodiscard]] f32 label_width(std::span<const line> lines, usize columns, usize column, bool form) const {
            f32 widest = 0.0f;
            usize cell = 0;
            for (const auto &item : lines) {
                if (full_width(item)) {
                    cell = 0;
                    continue;
                }
                if (cell++ % columns == column && item.labelled && !starts_with_reference(item.label)) {
                    widest = std::max(widest, kit.metrics().measure(kit::type_role::BODY, item.label.text()).x);
                }
            }
            if (widest == 0.0f) {
                return 0.0f;
            }
            return form ? std::max(widest, px(FORM_LABEL)) + px(FORM_GAP) : widest + px(BOX_COLUMN_GAP);
        }

        [[nodiscard]] f32 height_of(const line &item, f32 width, f32 label) const {
            switch (item.kind) {
                case line_kind::WORDS: {
                    const f32 lead = item.labelled ? label : 0.0f;
                    return text_height(item.text, std::max(1.0f, width - lead), kit);
                }
                case line_kind::SUBTITLE: return text_height(item.text, width, kit);
                case line_kind::STEP: {
                    const f32 log = item.logHeight > 0.0f ? item.logHeight : px(LOG_BOX);
                    return step_height() + (shows_log(item) ? px(LIST_GAP) + log : 0.0f);
                }
                case line_kind::PROGRESS: return px(BAR) + (item.total != 0 ? px(LIST_GAP + TEXT_LINE) : 0.0f);
                case line_kind::DROPDOWN:
                case line_kind::CHECKBOX:
                case line_kind::TEXT_FIELD:
                case line_kind::CELL: return control_height();
                case line_kind::WIDGETS:
                case line_kind::BOX:
                case line_kind::CONTENT: break;
            }
            return 0.0f;
        }

        void draw_dropdown(line &item, const kit::rect &area) const {
            const prompt_option *current = item.selected && *item.selected < item.options.size() ?
              &item.options[*item.selected] : nullptr;
            if (kit::dropdown("dropdown", {
                  .value = current ? std::string_view(current->text) : std::string_view(item.value),
                  .look = kit::dropdown_look::FIELD,
                  .open = kit::is_popup_open("options"),
                  .placeholder = current == nullptr,
                  .icon = current ? current->icon.name : std::string_view(),
                  .destructive = current != nullptr && current->destructive
                }, area)) {
                kit::open_popup("options");
            }
            if (!kit::is_popup_open("options")) {
                return;
            }
            std::vector<kit::list_row> rows = {};
            rows.reserve(item.options.size());
            for (const auto &option : item.options) {
                rows.push_back({
                  .text = option.text, .detail = option.detail, .icon = option.icon.name, .enabled = option.enabled,
                  .emphasis = option.destructive ? kit::tone::ERR : kit::tone::NONE
                });
            }
            const auto picked = kit::popup_list("options", rows, {.anchor = area, .selected = item.selected});
            if (picked) {
                item.selected = picked;
                if (item.chosen) {
                    item.chosen(*picked);
                }
            }
        }

        [[nodiscard]] f32 step_height() const {
            return step_line(kit.tokens());
        }

        [[nodiscard]] static bool shows_log(const line &item) {
            return item.checked && !item.log.empty();
        }

        void draw_log(const line &item, const kit::rect &area) const {
            const f32 height = px(LOG_LINE);
            const f32 room = kit::detail::log_box::room(area.width());
            std::vector<wrapped_text> entries = {};
            std::vector<f32> tops = {};
            entries.reserve(item.log.size());
            tops.reserve(item.log.size());
            math::vec2 size(0.0f, 0.0f);
            const auto hasAction = [&](usize i) {
                return i < item.actions.size() && item.actions[i].pressed;
            };
            const f32 indent = px(20.0f);
            const f32 gap = px(8.0f);
            for (usize i = 0; i < item.log.size(); ++i) {
                const f32 inset = hasAction(i) ? indent : 0.0f;
                entries.push_back(wrap_log_entry(item.log[i], std::max(1.0f, room - inset), kit));
                tops.push_back(size.y);
                const auto &widths = entries.back().widths;
                size.x = std::max(size.x, inset + std::ranges::max(widths));
                size.y += height * static_cast<f32>(widths.size());
                if (hasAction(i)) {
                    size.y += gap + control_height();
                    if (i + 1 < item.log.size()) {
                        size.y += gap;
                    }
                }
            }
            const kit::detail::log_content content = {
                .size = size, .row = height, .tops = tops, .numbers = item.numbers
            };
            const kit::detail::log_box box(area, content, static_cast<i32>(item.state));
            if (!box.open()) {
                return;
            }
            const kit::layout_guard guard;
            for (usize i = 0; i < entries.size(); ++i) {
                const auto &entry = item.log[i];
                const f32 inset = hasAction(i) ? indent : 0.0f;
                const math::vec2 extent(size.x - inset, height * static_cast<f32>(entries[i].widths.size()));
                const auto place = kit::rect::at(box.origin() + math::vec2(inset, tops[i]), extent);
                const kit::id_scope scope(static_cast<u64>(i));
                // A scrolled log can show the button alone, with its text already above the window.
                if (hasAction(i)) {
                    const auto &action = item.actions[i];
                    const kit::button_props props = {.label = action.label};
                    const auto at = math::vec2(place.min.x, place.max.y + gap);
                    const auto bounds = kit::rect::at(at, kit::measure(props, kit.metrics(), kit.tokens()));
                    if (kit::button("log_action", props, bounds)) {
                        action.pressed();
                    }
                }
                if (!kit::detail::prompt_box::shows(place)) {
                    continue;
                }
                kit::widget_scope text("text", place, kit::detail::frame_options(kit::widget_kind::LABEL));
                const auto colour = entry.empty() ? kit::colour_token::MUTED : entry.pieces().front().colour;
                text.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, colour, kit::type_role::LOG);
                kit.record().append_text(text.record_index(), entry.text());
                if (!text.visible() || text.paint().draw_list() == nullptr) {
                    continue;
                }
                const kit::painter paint(*text.paint().draw_list(), kit);
                if (hasAction(i)) {
                    paint.icon("asset.problem", place.min - math::vec2(inset, 0.0f), height, colour);
                }
                for (const auto &strip : entries[i].strips) {
                    const auto at = place.min + math::vec2(strip.x, height * static_cast<f32>(strip.row));
                    const auto cell = kit::rect::at(at, {strip.width + 1.0f, height});
                    paint.text_in(kit::type_role::LOG, cell, entry.pieces()[strip.piece].colour, strip.text);
                }
            }
        }

        void draw_step(line &item, const kit::rect &area) const {
            const kit::rect row{area.min, {area.max.x, area.min.y + step_height()}};
            const f32 text = px(TEXT_LINE);
            const f32 top = row.min.y + std::floor((row.height() - text) * 0.5f);
            const auto mark = kit::rect::at({row.min.x, top}, {text, text});
            const auto number = std::to_string(item.number);
            const bool running = item.state == step_state::RUNNING;
            const bool waiting = item.state == step_state::WAITING;
            if (running) {
                // The ring is wider than the room of the other marks, which it shares its centre with.
                const f32 beyond = (text - px(RING)) * 0.5f;
                const auto share = item.total == 0 ? std::nullopt :
                  std::optional(static_cast<f32>(item.done) / static_cast<f32>(item.total));
                kit::detail::running_mark(mark.inset(beyond), number, share);
            } else {
                const kit::id_scope scope("mark");
                kit::widget_scope place("text", mark, kit::detail::frame_options(kit::widget_kind::LABEL));
                if (waiting) {
                    const auto colour = kit::colour_token::MUTED;
                    place.paint().text_in(kit::type_role::BODY, mark, colour, number, kit::text_align::CENTRE);
                } else {
                    const bool done = item.state == step_state::DONE;
                    // The X fills its square, the check does not.
                    const f32 size = px(done ? 16.0f : 10.0f);
                    const f32 inset = (text - size) * 0.5f;
                    place.paint().icon(
                      done ? "check.tick" : "window.close",
                      mark.min + math::vec2(inset, inset),
                      size,
                      done ? kit::colour_token::ONLINE : kit::colour_token::ERR
                    );
                }
            }
            // Before the toggle, which may be what closes it.
            const bool logged = shows_log(item);
            f32 right = row.max.x;
            if (item.toggled && !item.log.empty()) {
                constexpr std::string_view LABEL = "Output";
                right -= kit::detail::disclosure_width(LABEL);
                if (kit::detail::disclosure("log", LABEL, {{right, row.min.y}, row.max}, item.checked)) {
                    item.checked = !item.checked;
                    item.toggled(item.checked);
                }
                right -= px(FORM_GAP);
            }
            {
                const f32 left = mark.max.x + px(running ? RUNNING_NAME_GAP : STEP_NAME_GAP);
                const auto place = kit::rect::at({left, top}, {std::max(1.0f, right - left), text});
                const bool quiet = waiting || item.state == step_state::FAILED;
                const auto colour = running ? kit::colour_token::STRONG :
                  quiet ? kit::colour_token::MUTED : kit::colour_token::BODY_TEXT;
                const auto role = running ? kit::type_role::HEADING : kit::type_role::BODY;
                kit::widget_scope name("text", place, kit::detail::frame_options(kit::widget_kind::LABEL));
                name.describe(kit::colour_token::CLEAR, kit::colour_token::CLEAR, colour, role);
                name.paint().text_in(role, place, colour, item.value);
            }
            if (logged) {
                draw_log(item, {{area.min.x, row.max.y + px(LIST_GAP)}, area.max});
            }
        }

        void draw_line(line &item, const kit::rect &area, f32 label, kit::text_align align) {
            kit::rect rest = area;
            if (item.labelled) {
                const bool reference = starts_with_reference(item.label);
                const f32 cell = reference ? std::min(px(REFERENCE_CELL), area.width() * 0.5f) : 0.0f;
                const f32 lead = reference ? area.width() - cell : label;
                rest.min.x = std::min(area.min.x + lead, area.max.x);
                const f32 text = px(TEXT_LINE);
                const f32 top = item.kind == line_kind::WORDS ? 0.0f :
                  std::floor((area.height() - text) * 0.5f);
                const math::vec2 at(area.min.x, area.min.y + top);
                const f32 width = std::max(1.0f, lead - (reference ? px(FORM_GAP) : 0.0f));
                if (!item.label.empty()) {
                    const kit::id_scope scope("label");
                    draw_text(item.label, kit::rect::at(at, {width, text}), kit::text_align::LEFT);
                }
            }
            switch (item.kind) {
                case line_kind::WORDS:
                case line_kind::SUBTITLE:
                    draw_text(item.text, rest, align);
                    break;
                case line_kind::DROPDOWN:
                    draw_dropdown(item, rest);
                    break;
                case line_kind::CHECKBOX: {
                    const auto name = item.text.text();
                    const kit::checkbox_props props = {.label = name, .checked = item.checked};
                    rest.min.x = std::min(area.min.x + label, area.max.x);
                    const auto size = kit::measure(props, kit.metrics(), kit.tokens());
                    const f32 top = std::floor((area.height() - size.y) * 0.5f);
                    if (kit::checkbox("check", props, kit::rect::at({rest.min.x, area.min.y + top}, size))) {
                        item.checked = !item.checked;
                        if (item.toggled) {
                            item.toggled(item.checked);
                        }
                    }
                    (void) kit::tooltip(item.hint);
                    break;
                }
                case line_kind::TEXT_FIELD: {
                    const kit::text_field_props props = {
                        .placeholder = item.hint,
                        .height = kit::field_height::REGULAR,
                        .takeFocus = std::exchange(focusField, false),
                        .live = true
                    };
                    if (kit::text_field("field", item.value, props, rest).changed && item.edited) {
                        item.edited(item.value);
                    }
                    break;
                }
                case line_kind::CELL:
                    item.cell(rest);
                    break;
                case line_kind::STEP:
                    draw_step(item, area);
                    break;
                case line_kind::PROGRESS: {
                    kit::progress_props props = {};
                    if (item.total != 0) {
                        props.fraction = static_cast<f32>(item.done) / static_cast<f32>(item.total);
                    }
                    kit::progress(props, kit::rect::at(area.min, {area.width(), px(BAR)}));
                    if (item.total != 0) {
                        string_builder text = {};
                        text.append_note(std::format("{} of {}", item.done, item.total));
                        draw_text(text, {{area.min.x, area.max.y - px(TEXT_LINE)}, area.max}, align);
                    }
                    break;
                }
                case line_kind::WIDGETS:
                case line_kind::BOX:
                case line_kind::CONTENT:
                    break;
            }
        }

        // The places of a box's lines in a content 'room' wide: those of the last frame while nothing they came from
        // has changed. Lines are only ever added.
        void place_lines(std::span<const line> lines, usize columns, f32 room, placement &placed) const {
            const auto *metrics = &kit.metrics();
            const u64 fonts = kit.type().builds();
            const f32 scale = kit.tokens().scale;
            if (placed.metrics == metrics && placed.fonts == fonts && placed.scale == scale &&
                placed.width == room && placed.lines.size() == lines.size()) {
                return;
            }
            const f32 gap = px(BOX_COLUMN_GAP);
            const auto spaces = static_cast<f32>(columns - 1);
            const f32 cell = std::max(1.0f, (room - gap * spaces) / static_cast<f32>(columns));
            std::vector<f32> labels = {};
            for (usize i = 0; i < columns; ++i) {
                labels.push_back(std::min(label_width(lines, columns, i, false), cell * 0.5f));
            }
            std::vector<kit::rect> places = {};
            places.reserve(lines.size());
            f32 y = 0.0f;
            for (usize i = 0; i < lines.size();) {
                if (i != 0) {
                    y += px(gap_between(lines[i - 1], lines[i]));
                }
                if (full_width(lines[i])) {
                    const f32 height = height_of(lines[i], room, 0.0f);
                    places.push_back(kit::rect::at({0.0f, y}, {room, height}));
                    y += height;
                    ++i;
                    continue;
                }
                f32 height = 0.0f;
                const usize first = i;
                for (; i < lines.size() && i - first < columns && !full_width(lines[i]); ++i) {
                    height = std::max(height, height_of(lines[i], cell, labels[i - first]));
                }
                for (usize column = 0; column < i - first; ++column) {
                    const f32 x = (cell + gap) * static_cast<f32>(column);
                    places.push_back(kit::rect::at({x, y}, {cell, height}));
                }
                y += height;
            }
            placed = {
                .lines = std::move(places), .labels = std::move(labels), .height = y, .width = room, .scale = scale,
                .fonts = fonts, .metrics = metrics
            };
        }

        void draw_box(std::span<line> lines, const content_box &box, placement &placed) {
            const f32 side = px(BOX_SIDE);
            const f32 room = std::max(1.0f, std::max(1.0f, kit::available_width()) - 2.0f * side);
            place_lines(lines, std::max<usize>(1, box.columns), room, placed);
            const auto &places = placed.lines;
            // Half a line at the end shows that there is more below.
            const f32 row = px(TEXT_LINE + LIST_GAP);
            const f32 most = (static_cast<f32>(std::max<usize>(1, box.visibleRows)) + 0.5f) * row;
            const f32 shown = std::min(placed.height, most);
            const kit::detail::prompt_box frame(placed.height, shown, {side, px(BOX_TOP)}, px(5.0f));
            if (!frame.open()) {
                return;
            }
            const kit::layout_guard guard;
            usize column = 0;
            for (usize i = 0; i < lines.size(); ++i) {
                column = places[i].min.x == 0.0f ? 0 : column + 1;
                const kit::rect place{frame.origin() + places[i].min, frame.origin() + places[i].max};
                if (!kit::detail::prompt_box::shows(place)) {
                    continue;
                }
                const kit::id_scope scope(static_cast<u64>(i));
                draw_line(lines[i], place, full_width(lines[i]) ? 0.0f : placed.labels[column], box.align);
            }
        }

        void draw_lines() {
            auto &lines = owner.mLines;
            const f32 label = outer_label_width();
            u64 count = 0;
            for (usize i = 0; i < lines.size();) {
                auto &item = lines[i];
                // What a box holds comes and goes. The lines after it keep their ids, and with those what is
                // remembered of them, such as how far a log is scrolled.
                const u64 id = count++;
                if (item.kind == line_kind::WIDGETS) {
                    // The caller's own widgets keep the keys they were given, and form one block with rows after them.
                    item.widgets();
                    kit::detail::ensure_line_gap();
                    afterRow = true;
                    ++i;
                    continue;
                }
                const kit::id_scope scope(id);
                if (item.kind == line_kind::CONTENT) {
                    // A callback in here may replace the caller's content. The line keeps this one until then.
                    drawing content = {*item.content, kit, focusField, afterRow};
                    content.draw_lines();
                    focusField = content.focusField;
                    afterRow = content.afterRow;
                    ++i;
                    continue;
                }
                const bool row = is_row(item);
                // A list of steps stands as close as rows do.
                const bool nextStep = item.kind == line_kind::STEP && i != 0 && lines[i - 1].kind == line_kind::STEP;
                if ((row && afterRow) || nextStep) {
                    kit::detail::set_line_gap(px(LIST_GAP));
                }
                afterRow = row;
                if (item.kind == line_kind::BOX) {
                    draw_box(std::span(lines).subspan(i + 1, item.count), item.box, item.placed);
                    i += item.count + 1;
                    continue;
                }
                ++i;
                const f32 width = std::max(1.0f, kit::available_width());
                const math::vec2 size(width, height_of(item, width, label));
                const auto area = kit::rect::at(kit::layout_cursor(), size);
                {
                    const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
                    const kit::widget_scope place("line", area, options);
                }
                const kit::layout_guard guard;
                draw_line(item, area, label, kit::text_align::LEFT);
            }
        }

        // The lines outside of the boxes share one column of labels.
        [[nodiscard]] f32 outer_label_width() const {
            const auto &lines = owner.mLines;
            f32 widest = 0.0f;
            for (usize i = 0; i < lines.size(); i += lines[i].count + 1) {
                const bool form = lines[i].kind == line_kind::WIDGETS && lines[i].labelled;
                const f32 width = form ? px(FORM_LABEL) + px(FORM_GAP) : label_width({&lines[i], 1}, 1, 0, true);
                widest = std::max(widest, width);
            }
            return widest;
        }
    };

    /*-----------------------------------------------------------------------*/
    // The prompt

    prompt::prompt() : mWidth(PROMPT_WIDTH) {}

    prompt::prompt(std::string_view title, prompt_icon icon) :
        mTitle(title),
        mIcon(icon),
        mWidth(PROMPT_WIDTH) {}

    void prompt::set_title(std::string_view title) {
        mTitle = title;
    }

    void prompt::set_title_icon(prompt_icon icon) {
        mIcon = icon;
    }

    void prompt::set_width(f32 width) noexcept {
        mWidth = width;
    }

    void prompt::set_enter_presses(bool presses) noexcept {
        mEnterPresses = presses;
    }

    prompt::line &prompt::append_line(line_kind kind) {
        if (mBox) {
            ++mLines[*mBox].count;
        }
        mLines.push_back({.kind = kind});
        return mLines.back();
    }

    void prompt::add_text_line(string_builder text) {
        append_line(line_kind::WORDS).text = std::move(text);
    }

    void prompt::add_problem(std::string_view text) {
        if (!text.empty()) {
            append_line(line_kind::WORDS).text.append_problem(text);
        }
    }

    void prompt::add_subtitle(std::string_view text) {
        append_line(line_kind::SUBTITLE).text = strong_text(text);
    }

    void prompt::add_label_line(std::string_view label, string_builder text) {
        auto &item = append_line(line_kind::WORDS);
        item.labelled = true;
        item.label.append_note(label);
        item.text = std::move(text);
    }

    void prompt::add_asset_lines(const std::vector<std::string> &paths, usize most) {
        append_names(paths, most, [](string_builder &shown, std::string_view path) { shown.append_file_ref(path); });
    }

    void prompt::add_name_lines(const std::vector<std::string> &names, usize most) {
        append_names(names, most, [](string_builder &shown, std::string_view name) {
            shown.append_name(name.substr(name.find_last_of("/\\") + 1), icons::of_asset(name));
        });
    }

    template <typename Append>
    void prompt::append_names(const std::vector<std::string> &names, usize most, Append &&append) {
        // A prompt that is made again in every frame can't take a list of thousands.
        const usize shown = std::min(names.size(), most);
        std::vector<string_builder> lines(shown);
        for (usize i = 0; i < shown; ++i) {
            append(lines[i], names[i]);
        }
        name_folders_of_doubles(lines, std::span(names).first(shown));
        mLines.reserve(mLines.size() + shown + 1);
        for (auto &text : lines) {
            append_line(line_kind::WORDS).text = std::move(text);
        }
        if (shown < names.size()) {
            append_line(line_kind::WORDS).text.append_note(std::format("and {} more", names.size() - shown));
        }
    }

    void prompt::add_dropdown(
      string_builder label,
      std::vector<prompt_option> options,
      std::optional<usize> selected,
      std::function<void(usize)> chosen,
      std::string_view placeholder
    ) {
        auto &item = append_line(line_kind::DROPDOWN);
        item.labelled = !label.empty();
        item.label = control_label(std::move(label));
        item.options = std::move(options);
        item.selected = selected;
        item.chosen = std::move(chosen);
        item.value = placeholder;
    }

    void prompt::add_checkbox(
      std::string_view label,
      bool checked,
      std::function<void(bool)> toggled,
      std::string_view help
    ) {
        auto &item = append_line(line_kind::CHECKBOX);
        item.text.append(label);
        item.checked = checked;
        item.toggled = std::move(toggled);
        item.hint = help;
    }

    void prompt::add_text_field(
      std::string_view label,
      std::string_view value,
      std::function<void(std::string_view)> edited,
      std::string_view placeholder
    ) {
        auto &item = append_line(line_kind::TEXT_FIELD);
        item.labelled = !label.empty();
        item.label.append_note(label);
        item.value = value;
        item.edited = std::move(edited);
        item.hint = placeholder;
    }

    void prompt::add_cell(string_builder label, std::function<void(const kit::rect &)> draw) {
        CONJURE_ASSERT(draw != nullptr, "a prompt's cell needs a drawing");
        auto &item = append_line(line_kind::CELL);
        item.labelled = !label.empty();
        item.label = control_label(std::move(label));
        item.cell = std::move(draw);
    }

    void prompt::add_progress(usize done, usize total) {
        auto &item = append_line(line_kind::PROGRESS);
        item.done = done;
        item.total = total;
    }

    void prompt::add_step(prompt_step step, std::function<void(bool)> toggled) {
        CONJURE_ASSERT(!mBox, "a step shows its own box");
        const auto number = static_cast<usize>(std::ranges::count(mLines, line_kind::STEP, &line::kind)) + 1;
        auto &item = append_line(line_kind::STEP);
        item.number = number;
        item.value = std::move(step.name);
        item.state = step.state;
        item.checked = step.open;
        item.toggled = std::move(toggled);
        CONJURE_ASSERT(
          step.numbers.empty() || step.numbers.size() == step.log.size(), "each entry of a log has its number"
        );
        item.log = step.log;
        item.numbers = step.numbers;
        item.actions = std::move(step.actions);
        item.logHeight = step.logHeight;
        item.done = step.done;
        item.total = step.total;
    }

    f32 prompt::log_height(usize steps, f32 room) {
        const auto &tokens = kit::require_kit().tokens();
        const f32 lines = FEWEST_LOG_LINES * kit::popup_px(LOG_LINE, tokens);
        const f32 usual = kit::popup_px(LOG_BOX, tokens);
        return std::clamp(room - steps_height(steps, 0.0f), kit::detail::log_box::height_for(lines), usual);
    }

    f32 prompt::steps_height(usize steps, f32 logHeight) {
        const auto &tokens = kit::require_kit().tokens();
        return (step_line(tokens) + kit::popup_px(LIST_GAP, tokens)) * static_cast<f32>(steps) + logHeight;
    }

    void prompt::add_widgets(std::function<void()> draw, bool form) {
        CONJURE_ASSERT(draw != nullptr && !mBox, "a prompt's widgets need a drawing, outside a content box");
        auto &item = append_line(line_kind::WIDGETS);
        item.widgets = std::move(draw);
        item.labelled = form;
    }

    void prompt::begin_content_box(content_box box) {
        CONJURE_ASSERT(!mBox, "content boxes do not nest");
        mBox.reset();
        append_line(line_kind::BOX).box = box;
        mBox = mLines.size() - 1;
    }

    void prompt::end_content_box() {
        mBox.reset();
    }

    void prompt::add_content(std::shared_ptr<prompt> content) {
        CONJURE_ASSERT(
          content != nullptr && content.get() != this && !mBox,
          "a prompt's content is another prompt, outside a content box"
        );
        append_line(line_kind::CONTENT).content = std::move(content);
    }

    void prompt::add_button(std::string_view label, button_look look) {
        append_button(label, look, true, {});
    }

    void prompt::append_button(std::string_view label, button_look look, bool enabled, prompt_action action) {
        CONJURE_ASSERT(mButtons.size() < 4, "a prompt takes four buttons at most");
        mButtons.push_back({std::string(label), look, enabled, std::move(action)});
    }

    void prompt::close(std::string_view key) {
        kit::modal_dialog dialog(key);
        dialog.close();
    }

    void prompt::set_button_enabled(std::string_view label, bool enabled) noexcept {
        for (auto &item : mButtons) {
            if (item.label == label) {
                item.enabled = enabled;
            }
        }
    }

    void prompt::draw(std::string_view key) {
        kit::modal_dialog dialog(key, {.minWidth = mWidth, .prompt = true});
        if (dialog.open() && draw(dialog)) {
            dialog.close();
        }
    }

    void prompt::draw_lines() {
        drawing{*this, kit::require_kit(), false}.draw_lines();
    }

    bool prompt::draw(kit::modal_dialog &dialog) {
        dialog.title(mTitle, mIcon.name, mIcon.colour, !mEnterPresses);
        drawing drawn = {*this, kit::require_kit(), dialog.appearing()};
        drawn.draw_lines();
        if (mButtons.empty()) {
            return false;
        }

        // The dialog's row knows four places: the main button, another one, an extra one, and the way out.
        const auto with = [&](button_look look) {
            return std::ranges::find(mButtons, look, &button::look);
        };
        const auto none = mButtons.end();
        const auto primary = with(button_look::PRIMARY);
        const auto destructive = with(button_look::DESTRUCTIVE);
        auto leave = none;
        auto other = none;
        for (auto item = mButtons.begin(); item != none; ++item) {
            if (item->look == button_look::PLAIN) {
                other = leave;
                leave = item;
            }
        }
        const auto main = destructive != none ? destructive : primary;
        auto extra = none;
        if (destructive != none && primary != none) {
            extra = other;
            other = primary;
        }
        const auto text = [&](auto item) {
            return item == none ? std::string_view() : std::string_view(item->label);
        };
        const auto choice = dialog.buttons({
          .confirm = text(main),
          .alternative = text(other),
          .cancel = text(leave),
          .confirmEnabled = main != none && main->enabled,
          .destructive = destructive != none,
          .primaryAlternative = destructive != none && primary != none,
          .alternativeEnabled = other == none || other->enabled,
          .extra = text(extra),
          .extraEnabled = extra == none || extra->enabled
        });
        auto pressed = none;
        switch (choice) {
            case kit::dialog_choice::CONFIRM: pressed = main; break;
            case kit::dialog_choice::ALTERNATIVE: pressed = other; break;
            case kit::dialog_choice::EXTRA: pressed = extra; break;
            case kit::dialog_choice::CANCEL: pressed = leave != none ? leave : primary; break;
            case kit::dialog_choice::NONE: return false;
        }
        // An action may replace this prompt's owner, so nothing of it is read after that.
        const auto action = pressed != none ? pressed->action : prompt_action();
        return !action || action();
    }

    /*-----------------------------------------------------------------------*/
    // Ready-made prompts

    namespace {
        struct subject_words {
            std::string_view one = {};
            std::string_view many = {};
            prompt_icon icon = {};      // for a name that is no path
            bool file = true;
        };

        [[nodiscard]] subject_words words_of(prompt_subject subject) noexcept {
            switch (subject) {
                case prompt_subject::FOLDER: return {"Folder", "Folders", icons::FOLDER};
                case prompt_subject::ASSET: return {"Asset", "Assets"};
                case prompt_subject::SCENE: return {"Scene", "Scenes", icons::SCENE};
                case prompt_subject::SCRIPT: return {"Script", "Scripts", icons::SCRIPT};
                case prompt_subject::ENTITY: return {"Entity", "Entities", {"component.transform"}, false};
                case prompt_subject::THEME: return {"Theme", "Themes", {"tile.ui"}, false};
                case prompt_subject::LAYOUT: return {"Layout", "Layouts", {"tile.ui"}, false};
                case prompt_subject::FILE: break;
            }
            return {"File", "Files"};
        }

        void append_name(string_builder &line, std::string_view name, const subject_words &words) {
            if (words.icon.name.empty()) {
                line.append_asset_ref(name);
            } else if (!words.file) {
                line.append_name(name, words.icon);
            } else {
                line.append_asset_ref(name, words.icon);
            }
        }

        void add_names(prompt &question, const std::vector<std::string> &names, const subject_words &words) {
            question.begin_content_box();
            std::vector<string_builder> lines(names.size());
            for (usize i = 0; i < names.size(); ++i) {
                append_name(lines[i], names[i], words);
            }
            if (words.file) {
                name_folders_of_doubles(lines, names);
            }
            for (auto &line : lines) {
                question.add_text_line(std::move(line));
            }
            question.end_content_box();
        }

        [[nodiscard]] std::string lower(std::string_view word) {
            return core::str::to_lower(word);
        }
    }

    prompt prompts::delete_prompt(deletion request) {
        const auto words = words_of(request.subject);
        const bool one = request.names.size() == 1;
        prompt question(
          std::format("Delete {}", one ? words.one : words.many), request.permanent ? icons::IMPORTANT : icons::NONE
        );
        if (one) {
            string_builder line("Delete ");
            append_name(line, request.names.front(), words);
            question.add_text_line(std::move(line.append("?")));
        } else {
            question.add_text_line(std::format("The following {} will be deleted:", lower(words.many)));
            add_names(question, request.names, words);
        }
        if (request.permanent) {
            question.add_text_line("This can't be undone.");
        }
        question.add_button("Delete", button_look::DESTRUCTIVE, std::move(request.confirm));
        question.add_button("Cancel");
        return question;
    }

    prompt prompts::move_prompt(moving request) {
        const auto words = words_of(request.subject);
        const bool one = request.names.size() == 1;
        prompt question(std::format("Move {}", one ? words.one : words.many));
        string_builder line = {};
        if (one) {
            append_name(line.append("Move "), request.names.front(), words);
            line.append(" to ").append_asset_ref(request.folder, icons::FOLDER).append("?");
        } else {
            line.append(std::format("The following {} will be moved to ", lower(words.many)));
            line.append_asset_ref(request.folder, icons::FOLDER).append(":");
        }
        question.add_text_line(std::move(line));
        if (!one) {
            add_names(question, request.names, words);
        }
        question.add_button("Move", button_look::PRIMARY, std::move(request.confirm));
        question.add_button("Cancel");
        return question;
    }

    prompt prompts::recovery_prompt(recovery request) {
        prompt question("File Recovery", icons::IMPORTANT);
        const bool one = request.files.size() == 1;
        question.add_text_line(std::format(
          "The following {} recovered after an unexpected shutdown:", one ? "file was" : "files were"
        ));
        if (!one) {
            question.set_width(RECOVERY_TABLE_WIDTH);
        }
        question.begin_content_box({.columns = one ? usize{1} : usize{3}});
        for (const auto &file : request.files) {
            string_builder name = {};
            if (is_asset_path(file.path)) {
                name.append_asset_ref(file.path);
            } else {
                name.append_name(file.path.empty() ? "Untitled" : std::string_view(file.path), icons::SCENE);
            }
            if (one) {
                question.add_label_line("File", std::move(name));
                question.add_label_line("Last Saved", file.time);
                if (!file.size.empty()) {
                    question.add_label_line("Size", file.size);
                }
            } else {
                question.add_text_line(std::move(name));
                for (const auto &detail : {file.time, file.size}) {
                    string_builder note = {};
                    question.add_text_line(std::move(note.append_note(detail)));
                }
            }
        }
        question.end_content_box();
        if (!request.problem.empty()) {
            question.add_problem(request.problem);
        }
        question.add_button("Keep", button_look::PRIMARY, std::move(request.keep));
        if (request.allowSaveAs) {
            question.add_button("Save As...", button_look::PLAIN, std::move(request.saveAs));
        }
        question.add_button("Discard", button_look::DESTRUCTIVE, std::move(request.discard));
        question.add_button("Later", button_look::PLAIN, std::move(request.later));
        return question;
    }

    prompt prompts::broken_reference_prompt(broken_reference request) {
        prompt question("Broken Reference", icons::IMPORTANT);
        string_builder line("The file ");
        question.add_text_line(std::move(line.append_asset_ref(request.missing).append(" is missing.")));
        if (request.users != nullptr) {
            question.add_content(std::move(request.users));
        }
        if (request.replace) {
            question.add_button("Replace...", button_look::PRIMARY, std::move(request.replace));
        }
        if (request.remove) {
            const auto label = request.anyway ? "Remove Anyway" : "Remove References";
            question.add_button(label, button_look::DESTRUCTIVE, std::move(request.remove));
        }
        question.add_button("Cancel");
        return question;
    }

    prompt prompts::message_prompt(std::string_view title, string_builder text, prompt_icon icon) {
        prompt message(title, icon);
        message.add_text_line(std::move(text));
        message.add_button("OK", button_look::PRIMARY);
        return message;
    }
}
