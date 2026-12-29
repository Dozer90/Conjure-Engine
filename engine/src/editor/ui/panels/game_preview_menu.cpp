#include "editor/ui/panels/game_preview_menu.h"

#include "editor/core/game_shapes.h"
#include "editor/kit/choice_menu.h"
#include "editor/kit/prompt_box.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/engine/aspect_ratio.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view MENU = "game_previews";
        constexpr std::string_view DIALOG = "customise_previews";
        constexpr std::string_view PREVIEW_DELETE_ICON = "game_preview.delete";
        constexpr f32 BODY_WIDTH = 454.0f;

        [[nodiscard]] f32 px(f32 base) {
            return kit::popup_px(base, kit::require_kit().tokens());
        }

        [[nodiscard]] kit::rect block(std::string_view key, f32 height) {
            const auto area = kit::rect::at(kit::layout_cursor(), {px(BODY_WIDTH), px(height)});
            const kit::widget_scope item(key, area, {
              .kind = kit::widget_kind::CONTAINER, .interactive = false, .hoverable = false, .focusable = false
            });
            return area;
        }

        [[nodiscard]] kit::rect part(const kit::rect &area, f32 x, f32 y, f32 width) {
            return kit::rect::at(area.min + math::vec2(px(x), px(y)), {px(width), px(22.0f)});
        }

        [[nodiscard]] std::string_view preview_label(const game_previews &menu) {
            if (menu.selected == "free") {
                return "Free Aspect";
            }
            for (const auto &preset : game_presets()) {
                if (preset.shape.name == menu.selected) {
                    return preset.label;
                }
            }
            return menu.selected;
        }

        void choose(editor_context &context, std::string_view name) {
            kit::close_current_popup();
            const auto result = support::run_status(
              context, "editor.preferences.set", core::json::object({{"gameShape", name}})
            );
            if (!result.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", result.get_error().message());
            }
        }

        void caption(std::string_view group) {
            kit::menu_separator();
            kit::label({.text = group, .role = kit::type_role::GROUP_CAPTION, .colour = kit::colour_token::MUTED});
        }

        void preset_choices(editor_context &context) {
            const auto &menu = context.user_settings().previews;
            std::string_view group = {};
            for (const auto &preset : game_presets()) {
                const auto &shape = preset.shape;
                if (!preview_visible(menu, shape.name)) {
                    continue;
                }
                if (group != preset.group) {
                    group = preset.group;
                    caption(group);
                }
                if (kit::menu_choice(shape.name, preset.label, shape.name == menu.selected)) {
                    choose(context, shape.name);
                }
                if (!preset.model.empty()) {
                    (void) kit::tooltip(std::format("{} × {}", shape.width, shape.height));
                }
            }
        }

        void draw_choices(editor_context &context) {
            const auto &menu = context.user_settings().previews;
            if (kit::menu_choice("free", "Free Aspect", menu.selected == "free")) {
                choose(context, "free");
            }
            preset_choices(context);
            bool first = true;
            for (const auto &shape : menu.custom) {
                if (!preview_visible(menu, shape.name)) {
                    continue;
                }
                if (first) {
                    caption("Custom");
                    first = false;
                }
                const auto label = std::format(
                  "{}{}{}    {}", shape.width, shape.pixels ? " × " : ":", shape.height, shape.name
                );
                const kit::id_scope custom("custom");
                if (kit::menu_choice(shape.name, label, shape.name == menu.selected)) {
                    choose(context, shape.name);
                }
            }
        }
    }

    void game_preview_menu::draw(editor_context &context, kit::panel_shell &shell) {
        kit::rect anchor = {};
        const auto &menu = context.user_settings().previews;
        const bool pressed = shell.header_dropdown("game_shape", preview_label(menu), kit::is_popup_open(MENU), anchor);
        if (anchor.width() <= 0.0f) {
            // On a loose or narrow Game, the tab menu opens it over the picture.
            anchor = kit::rect::at(shell.body().min, {std::min(px(188.0f), shell.body().width()), 0.0f});
        }
        if (pressed || mRequested) {
            mRequested = false;
            kit::open_popup(MENU);
        }
        bool edit = false;
        if (kit::is_popup_open(MENU)) {
            edit = kit::detail::choice_menu(
              MENU, anchor, [&] { draw_choices(context); }, "customise", "Customise..."
            );
        }
        if (edit) {
            begin_edit(context);
            kit::open_popup(DIALOG);
        }
        if (kit::is_popup_open(DIALOG)) {
            customise(context);
        }
    }

    void game_preview_menu::begin_edit(editor_context &context) {
        const auto &session = context.user_settings().previews;
        mOriginal = mUnsavedBase.value_or(session);
        mRows.clear();
        mDeviceGroup = {};
        mHidden.clear();
        for (const auto &preset : game_presets()) {
            if (!preview_visible(session, preset.shape.name)) {
                mHidden.push_back(preset.shape.name);
            }
        }
        for (const auto &shape : session.custom) {
            mRows.push_back({shape, shape.name, ++mNextKey, preview_visible(session, shape.name)});
        }
        mProblem.clear();
        auto &icons = kit::require_kit().icons();
        if (!icons.contains(PREVIEW_DELETE_ICON)) {
            const auto added = icons.add(PREVIEW_DELETE_ICON,
              R"(<svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.4" )"
              R"(stroke-linejoin="round" stroke-linecap="round">)"
              R"(<path d="M6 1.5h4M1 4h14M3 4l1 10h8l1-10M6.5 7v4M9.5 7v4"/></svg>)"
            );
            CONJURE_ASSERT(added.has_value(), "the Game preview delete icon must be a kit icon");
            (void) added;
        }
    }

    void game_preview_menu::visibility(const std::string &name, std::string_view label, const kit::rect &area) {
        const auto hidden = std::ranges::find(mHidden, name);
        const bool shown = hidden == mHidden.end();
        if (kit::checkbox(name, {.label = label, .checked = shown}, area)) {
            if (shown) {
                mHidden.push_back(name);
            } else {
                mHidden.erase(hidden);
            }
        }
    }

    void game_preview_menu::draw_presets() {
        const auto area = block("presets", 112.0f);
        const kit::layout_guard below;
        for (const bool sizes : {false, true}) {
            const f32 x = sizes ? 228.0f : 0.0f;
            const std::string_view group = sizes ? "Pixel Sizes" : "Ratios";
            kit::label({.text = group, .role = kit::type_role::HEADING}, part(area, x, 0.0f, 220.0f));
            f32 y = 22.0f;
            for (const auto &preset : game_presets()) {
                if (preset.group != group) {
                    continue;
                }
                visibility(preset.shape.name, preset.label, part(area, x, y, 220.0f));
                y += 22.0f;
            }
        }
    }

    void game_preview_menu::draw_devices() {
        // Keep both group headings in reach and expand at most one list above Custom.
        const auto header = block("device_groups", 22.0f);
        {
            const kit::layout_guard below;
            f32 x = 0.0f;
            for (const std::string_view group : {"Apple", "Android"}) {
                const bool open = mDeviceGroup == group;
                if (kit::detail::disclosure(group, group, part(header, x, 0.0f, 220.0f), open)) {
                    mDeviceGroup = open ? std::string_view{} : group;
                }
                x += 228.0f;
            }
        }
        if (mDeviceGroup.empty()) {
            return;
        }

        // Each model has two consecutive choices, portrait first. Keep the complete name as the checkbox key.
        kit::rect area = {};
        for (const auto &preset : game_presets()) {
            if (preset.group != mDeviceGroup) {
                continue;
            }
            if (preset.portrait) {
                area = block(preset.model, 22.0f);
            }
            const kit::layout_guard below;
            if (preset.portrait) {
                kit::label({.text = preset.model}, part(area, 0.0f, 0.0f, 220.0f));
                visibility(preset.shape.name, "Portrait", part(area, 228.0f, 0.0f, 104.0f));
            } else {
                visibility(preset.shape.name, "Landscape", part(area, 336.0f, 0.0f, 118.0f));
            }
            (void) kit::tooltip(std::format("{} × {}", preset.shape.width, preset.shape.height));
        }
    }

    void game_preview_menu::draw_custom() {
        constexpr std::array<std::string_view, 2> TYPES = {"Ratio", "Pixel Size"};
        const auto header = block("custom", 24.0f);
        {
            const kit::layout_guard below;
            kit::label({.text = "Custom", .role = kit::type_role::HEADING}, part(header, 0.0f, 0.0f, 200.0f));
            const kit::disabled_scope full(mRows.size() >= MAX_CUSTOM_PREVIEWS);
            const kit::button_props add = {
              .label = "Add", .icon = "action.add", .height = kit::control_height::TINY,
            };
            const auto &uiKit = kit::require_kit();
            const auto width = std::ceil(kit::measure(add, uiKit.metrics(), uiKit.tokens()).x);
            const auto right = part(header, 0.0f, 0.0f, BODY_WIDTH).max;
            if (kit::button("add_preview", add, kit::rect{math::vec2(right.x - width, header.min.y), right})) {
                mRows.push_back({{"", 16, 9}, {}, ++mNextKey, true});
            }
        }
        std::optional<u64> remove = {};
        for (auto &entry : mRows) {
            const kit::id_scope id(entry.key);
            const auto area = block("preview", 22.0f);
            const kit::layout_guard below;
            auto &shape = entry.shape;
            if (kit::checkbox("shown", {.checked = entry.shown, .name = "Show Preview"},
              part(area, 0.0f, 0.0f, 18.0f))) {
                entry.shown = !entry.shown;
            }
            (void) kit::text_field("preview_name", shape.name, {
              .placeholder = "Name", .live = true
            }, part(area, 20.0f, 0.0f, 184.0f));
            usize type = shape.pixels ? 1 : 0;
            (void) kit::enum_field("type", type, {.names = TYPES}, part(area, 210.0f, 0.0f, 94.0f));
            shape.pixels = type == 1;
            const auto side = [&](std::string_view key, u32 &value, f32 x) {
                i32 number = static_cast<i32>(value);
                (void) kit::number_field(key, number, {
                  .speed = 1.0, .minimum = 1.0, .maximum = 65535.0
                }, part(area, x, 0.0f, 44.0f));
                value = static_cast<u32>(number);
            };
            side("width", shape.width, 310.0f);
            kit::label({.text = shape.pixels ? "×" : ":", .align = kit::text_align::CENTRE},
              part(area, 354.0f, 0.0f, 16.0f));
            side("height", shape.height, 370.0f);
            if (kit::icon_button("remove_preview", {
                  .icon = PREVIEW_DELETE_ICON, .label = "Delete Preview", .iconSize = kit::metric::ICON,
                  .iconColour = kit::colour_token::MUTED
                }, part(area, 428.0f, 0.0f, 26.0f))) {
                remove = entry.key;
            }
            (void) kit::tooltip("Delete Preview");
        }
        if (remove.has_value()) {
            std::erase_if(mRows, [&](const row &entry) { return entry.key == *remove; });
        }
    }

    bool game_preview_menu::save(editor_context &context) {
        auto &current = context.user_settings().previews;
        game_previews next = {};
        next.hidden = mHidden;
        if (std::ranges::none_of(current.custom, [&](const game_shape &shape) {
            return shape.name == current.selected;
        })) {
            next.selected = current.selected;
        }
        for (const auto &entry : mRows) {
            const auto &shape = entry.shape;
            if (!valid_custom_shape(shape) || std::ranges::any_of(next.custom, [&](const game_shape &other) {
                return core::str::iequals(shape.name, other.name);
            })) {
                mProblem = "Use a short, unique name without extra spaces and a size above zero.";
                if (!shape.pixels && (shape.width > engine::aspect_ratio::MAX_SIDE ||
                  shape.height > engine::aspect_ratio::MAX_SIDE)) {
                    mProblem = "Use numbers from 1 to 10,000 for a ratio.";
                }
                return false;
            }
            if (const auto problem = game_shape_problem(context, shape); entry.shown && !problem.empty()) {
                mProblem = problem;
                return false;
            }
            next.custom.push_back(shape);
            if (!entry.shown) {
                next.hidden.push_back(shape.name);
            }
            if (entry.originalName == current.selected) {
                next.selected = shape.name;
            }
        }
        if (find_game_shape(next, next.selected) == nullptr) {
            next.selected = "free";
        }
        if (context.keeps_column_widths() && !context.user_config_directory().empty()) {
            const auto saved = save_preview_list(context.user_config_directory(), mOriginal, next);
            if (saved.has_value() && !saved.value()) {
                mUnsavedBase.reset();
                auto disk = peek_user_settings(context.user_config_directory()).previews;
                current.custom = std::move(disk.custom);
                current.hidden = std::move(disk.hidden);
                if (find_game_shape(current, current.selected) == nullptr) {
                    current.selected = "free";
                }
                mProblem = "Another editor changed the list. Cancel and reopen to see its changes.";
                return false;
            }
            if (saved.has_value()) {
                mUnsavedBase.reset();
            } else {
                // Keep editing the session rows, but compare the next save with the last known file.
                mUnsavedBase = mOriginal;
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't save Game previews.", saved.get_error().message(),
                    support::SESSION_CHOICE)
                );
            }
        }
        current = std::move(next);
        return true;
    }

    void game_preview_menu::customise(editor_context &context) {
        kit::modal_dialog dialog(DIALOG, {.title = "Customise Previews", .minWidth = 480.0f});
        if (!dialog.open()) {
            return;
        }
        draw_presets();
        draw_devices();
        draw_custom();
        if (!mProblem.empty()) {
            kit::label({.text = mProblem, .colour = kit::colour_token::ERR});
        }
        const auto action = dialog.buttons({.confirm = "Save", .cancel = "Cancel"});
        if (action == kit::dialog_choice::CANCEL || (action == kit::dialog_choice::CONFIRM && save(context))) {
            dialog.close();
        }
    }
}
