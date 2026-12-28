#include "editor/ui/new_project_form.h"

#include "editor/core/commands/starting_objects.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

namespace conjure::editor::ui {

    namespace {
        using project_flow::project_template;

        // The form's sizes at 100 %, as its approved mockup has them.
        constexpr f32 LABEL_WIDTH = 90.0f;
        constexpr f32 LABEL_GAP = 14.0f;
        constexpr f32 ROW_GAP = 5.0f;
        constexpr f32 TEMPLATE_GAP = 19.0f;         // from the last field to the word above the templates
        constexpr f32 CAPTION_LINE = 15.0f;
        constexpr f32 CAPTION_GAP = 5.0f;
        constexpr f32 LIST_HEIGHT = 214.0f;
        constexpr f32 LIST_PADDING = 4.0f;          // its edge included
        constexpr f32 LIST_ROW_GAP = 1.0f;
        constexpr f32 ICON_SIDE = 32.0f;
        constexpr f32 ICON_GAP = 8.0f;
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

        /// <summary>
        /// The label of a field at the left of its row; what is left of the row is the field's.
        /// </summary>
        [[nodiscard]] kit::rect labelled(std::string_view text, const kit::rect &row, const kit::token_set &tokens) {
            const f32 labelRight = std::min(row.max.x, row.min.x + std::round(LABEL_WIDTH * tokens.scale));
            kit::label(
              {.text = text, .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED},
              kit::rect{row.min, math::vec2(labelRight, row.max.y)}
            );
            const f32 fieldLeft = std::min(row.max.x, labelRight + std::round(LABEL_GAP * tokens.scale));
            return {math::vec2(fieldLeft, row.min.y), row.max};
        }
    }

    void new_project_form::reset(const editor_context &context) {
        mName = FIRST_NAME;
        mLocation = support::native_path_text(project_flow::default_location(context));
        mTemplate = row_of(project_template::SIMPLE).needs.empty() ? project_template::SIMPLE : project_template::EMPTY;
    }

    bool new_project_form::draw(
      const editor_context &context,
      const math::vec2 &position,
      f32 width,
      bool takeFocus
    ) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const auto px = [&tokens](f32 size) {
            return std::round(size * tokens.scale);
        };
        const f32 field = kit::height_of(kit::field_height::REGULAR, tokens);
        const f32 locationTop = field + px(ROW_GAP);
        const f32 captionTop = locationTop + field + px(TEMPLATE_GAP);
        const f32 listTop = captionTop + px(CAPTION_LINE) + px(CAPTION_GAP);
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
        const kit::rect nameArea = labelled("Project name", band(area, 0.0f, field), tokens);
        (void) kit::text_field(NAME_KEY, mName, nameProps, nameArea);

        const std::string folder = own_folder();
        const kit::path_field_props locationProps = {
          .kind = kit::path_kind::PICK_FOLDER,
          .placeholder = "Folder to create it in",
          .height = kit::field_height::REGULAR,
          .suffix = folder,
        };
        const kit::rect locationArea = labelled("Location", band(area, locationTop, field), tokens);
        const kit::edit_result edit = kit::path_field(LOCATION_KEY, mLocation, locationProps, locationArea);
        if (edit.committed) {
            // Typed, pasted with quotes or picked: it stands as the system writes it, as the folder after it does.
            mLocation = support::native_path_text(support::path_from_utf8(support::trim_path_text(mLocation)));
        }

        kit::label(
          {.text = "Template", .role = kit::type_role::BODY, .colour = kit::colour_token::MUTED},
          band(area, captionTop, px(CAPTION_LINE))
        );
        const kit::rect list = band(area, listTop, px(LIST_HEIGHT));
        {
            const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
            kit::widget_scope well("templates", list, options);
            const auto edge = well.disabled() ? kit::colour_token::DISABLED_LINE : kit::colour_token::CONTROL_LINE;
            well.describe(kit::colour_token::SUNKEN, edge, kit::colour_token::CLEAR, kit::type_role::BODY);
            const kit::painter paint = well.paint();
            const f32 radius = tokens.px(kit::metric::RADIUS_CONTROL);
            paint.fill(list, kit::colour_token::SUNKEN, radius);
            paint.stroke(list, edge, radius);
        }
        const f32 padding = px(LIST_PADDING);
        const f32 rowHeight = px(ICON_SIDE) + 2.0f * px(TEMPLATE_PAD_Y);
        f32 top = list.min.y + padding;
        for (const template_row &row : TEMPLATES) {
            const math::vec2 corner(list.min.x + padding, top);
            draw_template(
              context,
              row.option,
              {corner, math::vec2(std::max(corner.x, list.max.x - padding), top + rowHeight)}
            );
            top += rowHeight + px(LIST_ROW_GAP);
        }
        return edit.submitted;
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

    void new_project_form::draw_template(
      const editor_context &context,
      project_flow::project_template option,
      const kit::rect &area
    ) {
        const template_row &row = row_of(option);
        const kit::disabled_scope unavailable(!row.needs.empty());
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
            draw_project_icon(paint, icon, context, {}, off);
            const f32 lines = px(NAME_LINE) + px(NOTE_LINE);
            const f32 left = icon.max.x + px(ICON_GAP);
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
              row.needs.empty() ? row.note : row.needs
            );
            kit::detail::focus_ring(paint, item.look(), area, radius);
        }
    }
}
