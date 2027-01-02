#include "editor/ui/copy_changes_window.h"

#include "editor/core/prefab_view.h"
#include "editor/kit/prompt_box.h"
#include "editor/kit/typography.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <map>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {
    namespace {
        using kit::colour_token;
        using kit::type_role;

        constexpr std::string_view WINDOW = "copy_changes";
        constexpr f32 WIDTH = 680.0f;
        constexpr f32 ROW = 28.0f;
        constexpr f32 VISIBLE = 10.5f;

        [[nodiscard]] u64 copy_version(const scene::scene &scene, const core::uuid &guid) {
            const auto entity = scene.find_guid(guid);
            const auto *copy = entity.is_null() ? nullptr : scene.world().get<scene::prefab_instance>(entity);
            if (!copy) {
                return 0;
            }
            // The stripped values become unusable before a replacement version is published.
            const auto *slot = copy->prefab.slot();
            const bool stripped = slot && slot->componentValuesStripped.load(std::memory_order_acquire);
            return static_cast<u64>(copy->prefab.version()) * 2 + (stripped ? 1U : 0U);
        }

        [[nodiscard]] std::string copy_path(const editor_context &context, ecs::entity root) {
            const auto &scene = context.scene();
            std::string path = scene.name_of(root).to_string();
            auto parent = scene.tree().parent_of(root);
            while (!parent.is_null()) {
                path = scene.name_of(parent).to_string() + " / " + path;
                parent = scene.tree().parent_of(parent);
            }
            return std::string(context.scene_title()) + " / " + path;
        }

        [[nodiscard]] const std::string &on_hover(
          const changes::line &row, const std::string &path, const std::string &whole
        ) {
            return row.oldPosition ? row.hint : path.empty() ? whole : path;
        }

        // Leave space for both actions. At very narrow widths the cells also show
        // their full values on hover.
        struct columns {
            f32 label = 0.0f;
            f32 value = 0.0f;
            f32 gap = 0.0f;
            f32 actions = 0.0f;

            columns(f32 width, f32 scale) {
                actions = std::min(width * 0.52f, 130.0f * scale);
                gap = std::min(8.0f * scale, width * 0.04f);
                label = 0.41f * (width - actions);
                value = (width - actions - label) * 0.5f;
            }
        };

        void caption(const kit::rect &area, std::string_view name, std::string_view text) {
            kit::widget_scope scope(name, area, {.kind = kit::widget_kind::LABEL, .interactive = false,
                                                .focusable = false});
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::MUTED, type_role::BODY);
            scope.paint().text_in(type_role::BODY, area, colour_token::MUTED, text);
        }

        void cell(
          kit::rect area,
          std::string_view text,
          std::string_view hover,
          const changes::swatch &colour,
          colour_token ink,
          f32 scale
        ) {
            if (colour && area.width() >= 24.0f * scale) {
                const f32 edge = 14.0f * scale;
                const auto at = area.min + math::vec2(0.0f, (area.height() - edge) * 0.5f);
                const auto square = kit::rect::at(at, {edge, edge});
                kit::widget_scope chip("", square, {.interactive = false, .hoverable = false, .focusable = false});
                const auto &c = *colour;
                chip.paint().fill_colour(square, {c[0], c[1], c[2], c[3]}, 2.0f * scale);
                area.min.x += edge + 5.0f * scale;
            }
            kit::label({text, type_role::CONTROL, ink}, area);
            (void) kit::tooltip(hover.empty() ? text : hover);
        }

        [[nodiscard]] kit::dialog_choice row_actions(
          const kit::rect &area, f32 scale, const changes::line &row, bool canApply, bool enabled
        ) {
            const f32 top = area.min.y + 3.0f * scale;
            const auto action = [&](std::string_view text, f32 x, f32 width, bool available) {
                const kit::disabled_scope disabled(!enabled || !available);
                const kit::button_props props = {.label = text, .height = kit::control_height::TINY, .compact = true};
                const auto button = kit::rect::at({area.max.x - x * scale, top}, {width * scale, 22.0f * scale});
                const bool pressed = kit::button(text, props, button);
                if (!available) {
                    (void) kit::tooltip(row.hint);
                }
                return pressed;
            };
            const bool apply = action("Apply", 122.0f, 53.0f, canApply);
            const bool revert = action("Revert", 57.0f, 57.0f, !row.unavailable);
            return apply ? kit::dialog_choice::CONFIRM :
              revert ? kit::dialog_choice::ALTERNATIVE : kit::dialog_choice::NONE;
        }

        [[nodiscard]] bool property(
          const changes::line &row, const kit::rect &area, f32 scale, bool expanded
        ) {
            kit::widget_scope scope("change", area, {.kind = kit::widget_kind::BUTTON});
            const auto colour = row.unavailable ? colour_token::MUTED : colour_token::STRONG;
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour, type_role::CONTROL);
            const auto tint = row.script ? colour_token::SCRIPT :
              row.icon == "entity.prefab" ? colour_token::PREFAB : colour;
            const auto side = 14.0f * scale;
            const auto top = area.min.y + (area.height() - side) * 0.5f;
            if (area.width() > side) {
                scope.paint().icon(row.icon, {area.min.x, top}, side, tint);
            }
            kit::rect name = area;
            name.min.x += 20.0f * scale;
            if (row.list || expanded) {
                name.max.x -= side;
                if (name.max.x >= name.min.x) {
                    const auto turn = expanded ? kit::icon_turn::NONE : kit::icon_turn::QUARTER;
                    scope.paint().icon("chevron.down", {name.max.x, top}, side, colour, turn);
                }
            }
            scope.paint().text_in(type_role::CONTROL, name, colour, row.label);
            return scope.pressed();
        }
    }

    void copy_changes_window::read_selection(editor_context &context) {
        const auto &scene = context.scene();
        auto &selected = context.selection();
        const auto wanted = mChanged || mChoices.empty() ? selected.primary() : mChoices[mIndex].guid;
        mChoices.clear();
        mIndex = 0;
        struct copies {
            usize count = 0;
            usize index = 0;
        };
        std::map<std::string, copies> names = {};
        for (const auto &guid : selected.guids()) {
            const auto entity = scene.find_guid(guid);
            if (entity.is_null() || !scene.world().has_raw(entity, scene.ids().prefabInstance)) {
                continue;
            }
            if (guid == wanted) {
                mIndex = mChoices.size();
            }
            auto name = copy_path(context, entity);
            ++names[name].count;
            mChoices.push_back({guid, std::move(name)});
        }
        for (auto &item : mChoices) {
            auto &group = names[item.name];
            if (group.count > 1) {
                item.name += std::format(" ({})", ++group.index);
            }
        }
        if (mChanged) {
            mExpanded.clear();
        }
        mChanged = false;
    }

    void copy_changes_window::refresh(editor_context &context) {
        ++mEpoch;
        mApplyAll = false;
        mRefusal.clear();
        mProblem.clear();
        mShown = {};
        mWidth = 0.0f;
        if (mChoices.empty()) {
            return;
        }
        const auto &guid = mChoices[mIndex].guid;
        mVersion = copy_version(context.scene(), guid);
        const auto root = context.scene().find_guid(guid);
        auto result = changes::inspect(context, root);
        if (result.has_value()) {
            mShown = std::move(result).value();
            mApplyAll = mShown.may_apply_all();
            constexpr std::string_view ASSETS = "assets://";
            mPlace = mShown.file.starts_with(ASSETS) ? "assets/" + mShown.file.substr(ASSETS.size()) : mShown.file;
            // A tooltip says more than its cell, which rounds.
            const auto exact = [](std::string &whole, const std::string &shown) {
                whole = whole.empty() || whole == shown ? "" : "Exact value: " + whole;
            };
            for (auto &row : mShown.rows) {
                exact(row.beforeWhole, row.before);
                exact(row.afterWhole, row.after);
            }
        } else {
            mProblem = result.get_error().message();
        }
    }

    // The title reads on into the dropdown: "Changes to", and the copy.
    void copy_changes_window::header(editor_context &context, kit::modal_dialog &dialog) {
        const auto &widgets = kit::require_kit();
        const auto &tokens = widgets.tokens();
        const auto area = dialog.title_row(26.0f * tokens.scale);
        const kit::layout_guard guard;
        const kit::label_props title = {"Changes to", type_role::PAGE_TITLE, colour_token::STRONG};
        auto heading = area;
        heading.max.x = std::min(area.max.x, area.min.x + kit::measure(title, widgets.metrics(), tokens).x);
        kit::label(title, heading);
        const auto &item = mChoices[mIndex];
        const kit::dropdown_props copy = {
          .value = item.name,
          .look = kit::dropdown_look::FIELD,
          .open = kit::is_popup_open("copies"),
          .icon = "entity.prefab"
        };
        auto pick = area;
        pick.min.x = std::min(area.max.x, heading.max.x + 10.0f * tokens.scale);
        const f32 natural = std::max(200.0f * tokens.scale, kit::measure(copy, widgets.metrics(), tokens).x);
        pick.max.x = std::min(area.max.x, pick.min.x + natural);
        if (kit::dropdown("copy", copy, pick)) {
            kit::open_popup("copies");
        }
        if (!kit::tooltip(item.name)) {
            (void) kit::tooltip(mPlace);
        }
        if (kit::is_popup_open("copies")) {
            std::vector<kit::list_row> rows = {};
            rows.reserve(mChoices.size());
            for (const auto &option : mChoices) {
                rows.push_back({.text = option.name, .icon = "entity.prefab"});
            }
            const auto picked = kit::popup_list("copies", rows, {.anchor = pick, .selected = mIndex});
            if (picked && *picked != mIndex) {
                mIndex = *picked;
                mApplied.clear();
                mExpanded.clear();
                refresh(context);
            }
        }
    }

    // Keep the wrapped continuations of the expanded property beside its key. A list has no
    // per-index operation. Even very long lists scroll inside the same box.
    void copy_changes_window::lay_out(f32 width) {
        auto &kit = kit::require_kit();
        const auto scale = kit.tokens().scale;
        const auto fonts = kit.type().builds();
        if (width == mWidth && scale == mScale && fonts == mFonts) {
            return;
        }
        mWidth = width;
        mScale = scale;
        mFonts = fonts;
        mRows.clear();
        const columns sizes(width, scale);
        const auto wrap = [&](std::string_view text) {
            std::vector<std::string> lines = {};
            kit::detail::for_each_wrapped_line(
              text, std::max(1.0f, sizes.value - sizes.gap), kit.metrics(), type_role::BODY,
              [&](std::string_view chunk) { lines.emplace_back(chunk); }
            );
            return lines;
        };
        bool placement = false;
        bool unavailable = false;
        for (usize i = 0; i < mShown.rows.size(); ++i) {
            const auto &row = mShown.rows[i];
            if (row.unavailable && !unavailable) {
                mRows.push_back({.heading = "Unavailable changes. Revert All may discard them."});
                unavailable = true;
            } else if (row.placement && !row.unavailable && !placement) {
                mRows.push_back({.heading = "Root name and placement. Revert All keeps them."});
                placement = true;
            }
            mRows.push_back({.source = i});
            if (row.key != mExpanded) {
                continue;
            }
            if (row.oldPosition) {
                mRows.push_back({
                  i, true, std::format("Position {}", row.oldPosition), std::format("Position {}", row.newPosition)
                });
            }
            const auto left = wrap(row.before);
            const auto right = wrap(row.after);
            for (usize index = 0; index < std::max(left.size(), right.size()); ++index) {
                mRows.push_back({
                  i, true, index < left.size() ? left[index] : "", index < right.size() ? right[index] : ""
                });
            }
        }
    }

    void copy_changes_window::table(bool enabled, const changes::line *&picked, bool &apply) {
        const f32 scale = kit::require_kit().tokens().scale;
        const f32 inset = 12.0f * scale;
        const f32 width = std::max(1.0f, kit::available_width() - 2.0f * inset);
        lay_out(width);
        const columns sizes(width, scale);
        const f32 height = std::max(1.0f, std::round(ROW * scale));
        const usize count = mRows.size() + 1;
        const f32 shown = VISIBLE * height;
        const kit::detail::prompt_box box(
          static_cast<f32>(count) * height, shown, {inset, 6.0f * scale}, 5.0f * scale
        );
        if (!box.open()) {
            return;
        }
        const kit::layout_guard guard;
        const auto first = static_cast<usize>(box.scroll() / height);
        const auto last = std::min(count, first + static_cast<usize>(std::ceil(VISIBLE)) + 1);
        for (usize i = first; i < last; ++i) {
            const auto at = box.origin() + math::vec2(0.0f, height * static_cast<f32>(i));
            const auto area = kit::rect::at(at, {width, height});
            if (!kit::detail::prompt_box::shows(area)) {
                continue;
            }
            const kit::rect name = kit::rect::at(at, {sizes.label - sizes.gap, height});
            const math::vec2 value(sizes.value - sizes.gap, height);
            const auto before = kit::rect::at({at.x + sizes.label, at.y}, value);
            const auto after = kit::rect::at({before.min.x + sizes.value, at.y}, value);
            if (i == 0) {
                caption(name, "part", "Part or Property");
                caption(before, "prefab", "Prefab");
                caption(after, "instance", "This Copy");
                continue;
            }
            const auto &display = mRows[i - 1];
            if (!display.heading.empty()) {
                kit::label({display.heading, type_role::BODY, colour_token::MUTED}, area);
                (void) kit::tooltip(display.heading);
                continue;
            }
            if (display.continuation) {
                kit::label({display.before}, before);
                kit::label({display.after}, after);
                continue;
            }
            const auto &row = mShown.rows[display.source];
            const kit::id_scope key(row.key);
            const bool expanded = row.key == mExpanded;
            if (property(row, name, scale, expanded)) {
                mExpanded = expanded ? "" : row.key;
                mWidth = 0.0f;
            }
            (void) kit::tooltip(row.hint);
            const auto colour = row.unavailable ? colour_token::MUTED : colour_token::STRONG;
            cell(before, row.before, on_hover(row, row.beforeHint, row.beforeWhole), row.beforeColour, colour, scale);
            cell(after, row.after, on_hover(row, row.afterHint, row.afterWhole), row.afterColour, colour, scale);
            const kit::id_scope epoch(mEpoch);
            const auto act = row_actions(
              area, std::min(scale, sizes.actions / 130.0f), row, mShown.may_apply(row), enabled
            );
            if (act != kit::dialog_choice::NONE) {
                picked = &row;
                apply = act == kit::dialog_choice::CONFIRM;
            }
        }
    }

    void copy_changes_window::perform(editor_context &context, bool apply, const changes::line *only) {
        const auto &guid = mChoices[mIndex].guid;
        const auto &scene = context.scene();
        const auto root = scene.find_guid(guid);
        const auto *copy = root.is_null() ? nullptr : scene.world().get<scene::prefab_instance>(root);
        const auto *database = context.asset_database();
        const auto *draft = context.editing_prefab();
        if (mChanged || mDocument != context.scene_token() || mRevision != context.revision() ||
            mText.lock() != context.kept_scene_text() || !database || mDatabase != database->revision() ||
            !copy || copy_version(scene, guid) != mVersion ||
            database->asset_path_of(copy->prefab.id()) != mShown.file) {
            mRefusal = "The copy or its prefab changed. Check the list again.";
            return;
        }
        // A single change and actions in a draft check the source inside the command.
        // Check it here too for the two original whole-copy commands in a scene.
        if (!only && !draft) {
            const auto source = changes::check_source(context, copy->prefab.id());
            if (!source.has_value()) {
                mRefusal = source.get_error().message();
                return;
            }
        }
        protocol_request request = {};
        request.command = apply ? "prefab.apply" : "prefab.revert";
        request.args = core::json::object({{"entity", mShown.guid}});
        if (only) {
            request.args.set("change", only->key);
        }
        if (draft) {
            request.document = draft->token;
        }
        mRefusal.clear();
        mApplied.clear();
        const auto started = mCommand.start(context, std::move(request));
        if (!started.has_value()) {
            mRefusal = started.get_error().message();
        } else if (draft && apply) {
            // Keep the name from the press, before the rejoin refreshes the list.
            mApplied = mShown.source;
        }
    }

    bool copy_changes_window::draw(editor_context &context) {
        if (mOpening) {
            mOpening = false;
            mDocument = context.scene_token();
            mSelection = context.selection().on_changed().subscribe([this] { mChanged = true; });
            kit::open_popup(WINDOW);
        }
        kit::modal_dialog dialog(WINDOW, {.minWidth = WIDTH, .prompt = true});
        if (!dialog.open()) {
            return false;
        }
        if (!context.has_scene() || mDocument != context.scene_token() || !context.play().is_editing()) {
            dialog.close();
            return false;
        }
        const auto *database = context.asset_database();
        const u64 revision = database ? database->revision() : 0;
        if (mChanged || mRevision != context.revision() || mDatabase != revision ||
            mText.lock() != context.kept_scene_text() ||
            (!mChoices.empty() && mVersion != copy_version(context.scene(), mChoices[mIndex].guid))) {
            read_selection(context);
            refresh(context);
            mRevision = context.revision();
            mDatabase = revision;
            mText = context.kept_scene_text();
        }
        if (mChoices.empty()) {
            dialog.close();
            return false;
        }

        header(context, dialog);
        const auto *draft = context.editing_prefab();
        const bool locked = draft && (!draft->writable || draft->fromModel || draft->conflict || draft->separate);
        const bool enabled = !locked && mProblem.empty() && !mCommand.waiting();
        const changes::line *picked = nullptr;
        bool apply = false;
        if (!mProblem.empty()) {
            kit::label({mProblem, type_role::BODY, colour_token::ERR});
            (void) kit::tooltip(mProblem);
        } else if (mShown.rows.empty()) {
            kit::label({"This copy matches its prefab."});
        } else {
            table(enabled, picked, apply);
            if (mShown.writable) {
                kit::label({std::format("Apply changes {} for every copy.", mShown.source), type_role::TITLE});
                (void) kit::tooltip(std::format("{}\n{}", mPlace, mShown.apply_hint()));
            } else {
                kit::label({"This prefab is read-only. You can still revert changes on this copy."});
                (void) kit::tooltip(mPlace);
            }
        }
        if (const auto answer = mCommand.take(); answer && (!answer->ok || answer->asked)) {
            mApplied.clear();
            if (!answer->asked) {
                mRefusal = answer->errorMessage;
            }
        }
        if (!mApplied.empty() && !mCommand.waiting()) {
            const auto notice = std::format("Applied '{}'. To undo it, choose Back first.", mApplied);
            kit::label({notice});
            (void) kit::tooltip(notice);
        }
        const std::string_view reason = locked ? "This prefab is read-only or has changed on disk." :
          std::string_view(mRefusal);
        if (!reason.empty()) {
            kit::label({reason, type_role::BODY, colour_token::ERR});
            (void) kit::tooltip(reason);
        }
        const kit::id_scope epoch(mEpoch);
        const auto action = dialog.buttons({
          .confirm = "Apply All", .alternative = "Revert All", .cancel = "Close",
          .confirmEnabled = enabled && mApplyAll,
          .alternativeEnabled = enabled && mShown.count != 0
        });
        if (enabled && (picked || action == kit::dialog_choice::CONFIRM || action == kit::dialog_choice::ALTERNATIVE)) {
            perform(context, picked ? apply : action == kit::dialog_choice::CONFIRM, picked);
        }
        if (action == kit::dialog_choice::CANCEL) {
            dialog.close();
            return false;
        }
        return true;
    }
}
