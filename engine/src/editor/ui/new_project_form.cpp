#include "editor/ui/new_project_form.h"

#include "editor/core/commands/starting_objects.h"
#include "editor/kit/action_list.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        using project_flow::project_template;

        // The form's sizes at 100 %, as its approved mockup has them.
        constexpr f32 NEW_PROJECT_FORM_COLUMN_GAP = 14.0f;
        constexpr f32 NEW_PROJECT_FORM_ROW_GAP = 13.0f;
        constexpr f32 PATH_GAP = 5.0f;
        constexpr f32 TEMPLATE_GAP = 10.0f;
        constexpr f32 CAPTION_LINE = 15.0f;
        constexpr f32 CAPTION_GAP = 5.0f;
        constexpr f32 LIST_HEIGHT = 214.0f;
        constexpr f32 LIST_PADDING = 4.0f;          // its edge included
        constexpr f32 LIST_ROW_GAP = 1.0f;
        constexpr f32 ICON_SIDE = 32.0f;
        constexpr f32 NEW_PROJECT_FORM_ICON_GAP = 8.0f;
        constexpr f32 TEMPLATE_PAD_X = 6.0f;
        constexpr f32 TEMPLATE_PAD_Y = 5.0f;
        constexpr f32 NAME_LINE = 15.0f;
        constexpr f32 NOTE_LINE = 14.0f;

        /// <summary>
        /// A template as its row shows it. 'needs' says why this build cannot make it, "" when it can.
        /// </summary>
        struct template_row {
            project_template option = project_template::EMPTY;
            std::string_view key = {};
            std::string_view name = {};
            std::string_view note = {};
            std::string_view needs = {};
        };

        constexpr std::array TEMPLATES = {
            template_row{
              project_template::SIMPLE,
              new_project_form::SIMPLE_KEY,
              "Simple",
              "Ground, sky, and a camera",
              editor::support::NEEDS_SHAPES
            },
            template_row{
              project_template::EMPTY,
              new_project_form::EMPTY_KEY,
              "Empty",
              "A scene with nothing in it",
              {}
            },
            template_row{project_template::GAME_2D, "template_2d", "2D Game", "A flat camera and a sprite", {}},
            template_row{
              project_template::FIRST_PERSON,
              "template_first_person",
              "First Person",
              "A player who walks and looks",
              {}
            },
        };

        [[nodiscard]] const template_row &row_of(project_template option) noexcept {
            const auto found = std::find_if(TEMPLATES.begin(), TEMPLATES.end(), [option](const template_row &row) {
                return row.option == option;
            });
            return found != TEMPLATES.end() ? *found : TEMPLATES.back();
        }

        [[nodiscard]] bool separates(char c) noexcept {
            return c == '/' || c == '\\';
        }

        /// <summary>
        /// A rectangle 'height' tall across 'area', 'top' below its own top.
        /// </summary>
        [[nodiscard]] kit::rect band(const kit::rect &area, f32 top, f32 height) noexcept {
            return {
              math::vec2(area.min.x, area.min.y + top), math::vec2(area.max.x, area.min.y + top + height)
            };
        }

        void caption_label(std::string_view title, const kit::rect &area) {
            kit::label({.text = title, .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED}, area);
        }

        void draw_well(std::string_view key, const kit::rect &area) {
            const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
            kit::widget_scope well(key, area, options);
            const auto edge = well.disabled() ? kit::colour_token::DISABLED_LINE : kit::colour_token::CONTROL_LINE;
            well.describe(kit::colour_token::SUNKEN, edge, kit::colour_token::CLEAR, kit::type_role::BODY);
            const kit::painter paint = well.paint();
            const f32 radius = well.tokens().px(kit::metric::RADIUS_CONTROL);
            paint.fill(area, kit::colour_token::SUNKEN, radius);
            paint.stroke(area, edge, radius);
        }

        [[nodiscard]] bool expand_pack(const kit::rect &box, bool open) {
            kit::widget_scope arrow("expand", box, {.kind = kit::widget_kind::ICON_BUTTON});
            kit::detail::pointer_cursor(arrow);
            const auto paint = arrow.paint();
            const auto ink = arrow.disabled() ? kit::colour_token::DISABLED_TEXT : kit::colour_token::MUTED;
            const auto fill = kit::detail::GHOST_FILLS.pick(arrow.look());
            arrow.describe(fill, kit::colour_token::CLEAR, ink, kit::type_role::BODY);
            if (arrow.visible()) {
                const f32 side = arrow.tokens().px(kit::metric::ICON_TINY);
                const f32 radius = arrow.tokens().px(kit::metric::RADIUS_FIELD);
                const auto turn = open ? kit::icon_turn::NONE : kit::icon_turn::QUARTER;
                paint.fill(box, fill, radius);
                paint.icon("chevron.down", box.centre() - math::vec2(side * 0.5f), side, ink, turn);
                kit::detail::focus_ring(paint, arrow.look(), box, radius);
            }
            return arrow.pressed();
        }
    }

    starter_pack::starter_pack(
      std::span<const starter::item> group,
      const starter::choices &picked,
      const starter::sources &needs
    ) : items(group) {
        for (const auto &item : items) {
            if (!item.problem.empty()) {
                continue;
            }
            if (needs.contains(item.id)) {
                ++checked;
            } else if (picked.contains(item.id)) {
                ++checked;
                canRemove = true;
            } else {
                canAdd = true;
            }
        }
    }

    void starter_pack::toggle(starter::choices &picked, const starter::sources &needs) const {
        for (const auto &item : items) {
            if (item.problem.empty() && !needs.contains(item.id)) {
                if (canAdd) {
                    picked.insert(item.id);
                } else {
                    picked.erase(item.id);
                }
            }
        }
    }

    void new_project_form::reset(const editor_context &context) {
        mCatalogue = {};
        mProblem.clear();
        mPicked.clear();
        mOpen = {"Scripts"};
        mResetScroll = true;
        auto loaded = starter::read(context.engine().engine_directory() / "starter");
        if (loaded.has_value()) {
            mCatalogue = std::move(loaded.value());
        } else {
            mProblem = loaded.get_error().message();
        }
        mName = FIRST_NAME;
        mLocation = support::native_path_text(project_flow::default_location(context));
        mTemplate = row_of(project_template::SIMPLE).needs.empty() ? project_template::SIMPLE : project_template::EMPTY;
    }

    bool new_project_form::draw(const math::vec2 &position, f32 width, bool takeFocus) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const auto px = [&tokens](f32 size) {
            return std::round(size * tokens.scale);
        };
        const f32 field = kit::height_of(kit::field_height::REGULAR, tokens);
        const f32 caption = px(CAPTION_LINE);
        const f32 fieldTop = caption + px(CAPTION_GAP);
        const f32 locationTop = fieldTop + field + px(NEW_PROJECT_FORM_ROW_GAP);
        const f32 pathTop = locationTop + fieldTop + field + px(PATH_GAP);
        const f32 captionTop = pathTop + px(NOTE_LINE) + px(TEMPLATE_GAP);
        const f32 listTop = captionTop + fieldTop;
        const math::vec2 size(std::max(1.0f, width), listTop + px(LIST_HEIGHT));
        const kit::rect area = kit::rect::at(position, size);
        {
            // One item to whoever shows the form; its parts are placed inside it.
            const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
            const kit::widget_scope place("new_project_form", area, options);
        }
        const kit::layout_guard guard;

        const kit::text_field_props nameProps = {
          .placeholder = FIRST_NAME,
          .height = kit::field_height::REGULAR,
          .takeFocus = takeFocus,
          .live = true,
        };
        caption_label("Project Name", band(area, 0.0f, caption));
        (void) kit::text_field(NAME_KEY, mName, nameProps, band(area, fieldTop, field));

        const kit::path_field_props locationProps = {
          .kind = kit::path_kind::PICK_FOLDER,
          .placeholder = "Folder to create it in",
          .height = kit::field_height::REGULAR,
        };
        caption_label("Location", band(area, locationTop, caption));
        const auto locationArea = band(area, locationTop + fieldTop, field);
        const kit::edit_result edit = kit::path_field(LOCATION_KEY, mLocation, locationProps, locationArea);
        if (edit.committed) {
            mLocation = support::native_path_text(support::path_from_utf8(support::trim_path_text(mLocation)));
        }
        if (!own_folder().empty()) {
            const auto name = core::str::trim(mName);
            const auto folder = support::path_from_utf8(support::trim_path_text(mLocation)) /
              support::path_from_utf8(name);
            const auto file = folder / support::path_from_utf8(engine::project_file_name(name));
            const std::string hint = "Makes " + support::native_path_text(file);
            kit::label(
              {.text = hint, .role = kit::type_role::CAPTION, .colour = kit::colour_token::MUTED},
              band(area, pathTop, px(NOTE_LINE))
            );
            (void) kit::tooltip(hint);
        }

        const auto gap = std::min(width, px(NEW_PROJECT_FORM_COLUMN_GAP));
        const auto half = std::max(0.0f, std::floor((width - gap) * 0.5f));
        auto left = area;
        auto right = area;
        left.max.x = left.min.x + half;
        right.min.x = left.max.x + gap;
        caption_label("Template", band(left, captionTop, caption));
        caption_label("Starter Content", band(right, captionTop, caption));
        const auto list = band(left, listTop, px(LIST_HEIGHT));
        draw_well("templates", list);
        const f32 padding = px(LIST_PADDING);
        const f32 rowHeight = px(ICON_SIDE) + 2.0f * px(TEMPLATE_PAD_Y);
        f32 top = list.min.y + padding;
        for (const template_row &row : TEMPLATES) {
            const math::vec2 corner(list.min.x + padding, top);
            draw_template(
              row.option,
              {corner, math::vec2(std::max(corner.x, list.max.x - padding), top + rowHeight)}
            );
            top += rowHeight + px(LIST_ROW_GAP);
        }
        const auto packs = band(right, listTop, px(LIST_HEIGHT));
        draw_well("starter", packs);
        draw_packs(packs.inset(padding));
        return edit.submitted;
    }

    void new_project_form::draw_packs(const kit::rect &area) {
        if (area.empty()) {
            return;
        }
        if (!mProblem.empty()) {
            kit::label({.text = "Starter content unavailable", .colour = kit::colour_token::MUTED}, area);
            (void) kit::tooltip(mProblem);
            return;
        }

        const auto &tokens = kit::require_kit().tokens();
        const f32 header = kit::view_px(25.0f, tokens);
        const f32 line = kit::view_px(22.0f, tokens);
        const f32 indent = kit::view_px(28.0f, tokens);
        const auto needs = mCatalogue.required_by(project_flow::template_id(mTemplate), mPicked);
        const auto packs = std::span<const starter::item>(mCatalogue.entries);
        f32 height = 0.0f;
        std::string_view previous = {};
        for (const auto &item : packs) {
            if (item.pack.empty()) {
                break;
            }
            if (item.pack != previous) {
                previous = item.pack;
                height += header;
            }
            if (mOpen.contains(item.pack)) {
                height += line;
            }
        }

        auto cursor = kit::save_layout_state();
        cursor.cursor = area.min;
        kit::restore_layout_state(cursor);
        kit::detail::action_list view("items", area.size(), height, mResetScroll ? 0.0f : -1.0f);
        view.follow = false;
        if (view.bounds.empty()) {
            return;
        }
        mResetScroll = false;
        f32 y = -view.scroll;
        usize first = 0;
        while (first < packs.size() && !packs[first].pack.empty()) {
            const auto &name = packs[first].pack;
            const kit::id_scope id(name);
            const bool open = mOpen.contains(name);
            usize end = first + 1;
            while (end < packs.size() && packs[end].pack == name) {
                ++end;
            }
            const starter_pack pack(packs.subspan(first, end - first), mPicked, needs);
            first = end;
            auto row = band(view.bounds, y, header);
            y += header;
            if (row.max.y > view.bounds.min.y && row.min.y < view.bounds.max.y) {
                const f32 left = std::min(row.max.x, row.min.x + kit::view_px(22.0f, tokens));
                const f32 right = std::max(left, row.max.x - kit::view_px(58.0f, tokens));
                if (expand_pack({row.min, {left, row.max.y}}, open)) {
                    if (open) {
                        mOpen.erase(name);
                    } else {
                        mOpen.insert(name);
                    }
                }
                const usize total = pack.items.size();
                const bool mixed = pack.checked > 0 && pack.checked < total;
                const kit::checkbox_props props = {
                  .label = name,
                  .checked = pack.checked == total,
                  .marks = mixed ? kit::field_mark_flags::MIXED : kit::field_mark_flags::NONE,
                  .labelColour = kit::colour_token::STRONG,
                };
                {
                    const kit::disabled_scope off(!pack.canAdd && !pack.canRemove);
                    const kit::rect tick{{left, row.min.y}, {right, row.max.y}};
                    if (kit::checkbox("pack", props, tick)) {
                        pack.toggle(mPicked, needs);
                    }
                }
                const auto count = mixed ? std::format("{} of {}", pack.checked, total) :
                  std::format("{}{}", pack.checked == 0 ? "" : "all ", total);
                row.min.x = right;
                row.max.x = std::max(right, row.max.x - kit::view_px(12.0f, tokens));   // clear of the scrollbar
                kit::label(
                  {.text = count, .role = kit::type_role::CAPTION, .colour = kit::colour_token::MUTED,
                   .align = kit::text_align::RIGHT},
                  row
                );
            }
            if (!open) {
                continue;
            }
            for (const auto &item : pack.items) {
                auto box = band(view.bounds, y, line);
                y += line;
                if (box.max.y <= view.bounds.min.y || box.min.y >= view.bounds.max.y) {
                    continue;
                }
                box.min.x = std::min(box.max.x, box.min.x + indent);
                const auto owner = needs.find(item.id);
                const bool locked = owner != needs.end();
                const bool picked = mPicked.contains(item.id);
                const kit::disabled_scope off(locked || !item.problem.empty());
                if (kit::checkbox(item.id, {.label = item.name, .checked = locked || picked}, box)) {
                    if (picked) {
                        mPicked.erase(item.id);
                    } else {
                        mPicked.insert(item.id);
                    }
                }
                if (locked) {
                    (void) kit::tooltip("Needed by " + owner->second);
                } else if (!item.problem.empty()) {
                    (void) kit::tooltip(item.problem);
                }
            }
        }
    }

    std::string new_project_form::own_folder() const {
        const std::string_view leaf = core::str::trim(mName);
        const std::string_view parent = core::str::trim(mLocation);
        if (leaf.empty() || parent.empty()) {
            return {};
        }
        std::string folder = {};
        if (!separates(parent.back())) {
            folder += static_cast<char>(std::filesystem::path::preferred_separator);
        }
        folder += leaf;
        return folder;
    }

    void new_project_form::draw_template(project_flow::project_template option, const kit::rect &area) {
        const template_row &row = row_of(option);
        std::string_view reason = row.needs;
        if (option == project_template::GAME_2D || option == project_template::FIRST_PERSON) {
            const auto *game = mCatalogue.find(project_flow::template_id(option));
            reason = game == nullptr ? "Template not installed." : std::string_view(game->problem);
        }
        const kit::disabled_scope unavailable(!reason.empty());
        kit::widget_scope item(row.key, area, {.kind = kit::widget_kind::LIST_ROW});
        kit::detail::pointer_cursor(item);
        if (item.pressed()) {
            mTemplate = option;
        }
        const bool chosen = mTemplate == option;
        const bool off = item.disabled();
        constexpr kit::detail::state_fills CHOSEN_FILLS = {
            kit::colour_token::ACCENT_SOFT, kit::colour_token::SELECTED_HOVERED, kit::colour_token::SELECTED_HELD,
        };
        const kit::colour_token fill = off ? kit::detail::disabled_fill(chosen) :
          (chosen ? CHOSEN_FILLS : kit::detail::GHOST_FILLS).pick(item.look());
        kit::colour_token nameInk = chosen ? kit::colour_token::ACCENT_TEXT : kit::colour_token::STRONG;
        kit::colour_token noteInk = chosen ? kit::colour_token::ACCENT_TEXT : kit::colour_token::MUTED;
        if (off) {
            nameInk = kit::colour_token::DISABLED_TEXT;
            noteInk = kit::colour_token::DISABLED_TEXT;
        }
        item.describe(fill, kit::colour_token::CLEAR, nameInk, kit::type_role::CONTROL);
        if (item.visible()) {
            const kit::painter paint = item.paint();
            const kit::token_set &tokens = item.tokens();
            const auto px = [&tokens](f32 size) {
                return std::round(size * tokens.scale);
            };
            const f32 radius = tokens.px(kit::metric::RADIUS_FIELD);
            paint.fill(area, fill, radius);
            const f32 side = px(ICON_SIDE);
            const math::vec2 corner = area.min + math::vec2(px(TEMPLATE_PAD_X), px(TEMPLATE_PAD_Y));
            const kit::rect icon = kit::rect::at(corner, math::vec2(side, side));
            draw_project_icon(paint, icon, 0, off);
            const f32 lines = px(NAME_LINE) + px(NOTE_LINE);
            const f32 left = icon.max.x + px(NEW_PROJECT_FORM_ICON_GAP);
            const f32 top = kit::centre_in(icon.min.y, side, lines);
            const f32 right = std::max(left, area.max.x - px(TEMPLATE_PAD_X));
            const f32 middle = top + px(NAME_LINE);
            paint.text_in(
              kit::type_role::CONTROL,
              {math::vec2(left, top), math::vec2(right, middle)},
              nameInk,
              row.name
            );
            paint.text_in(
              kit::type_role::CAPTION,
              {math::vec2(left, middle), math::vec2(right, top + lines)},
              noteInk,
              reason.empty() ? row.note : reason
            );
            kit::detail::focus_ring(paint, item.look(), area, radius);
            (void) kit::tooltip(reason);
        }
    }
}
