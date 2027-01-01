#include "editor/ui/panels/priority_list.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/core/component_access.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/display_text.h"
#include "editor/ui/ui_common.h"

#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <utility>

namespace conjure::editor::ui::priorities {
    namespace {
        using colour = kit::colour_token;
        using pin = kit::pin_state;
        constexpr std::array<std::string_view, 4> GROUPS = {
          "Post Process", "Cameras", "Scene Settings", "2D Drawing Order",
        };
        constexpr std::array<std::string_view, 7> KINDS = {
          "Volume", "Camera", "Camera", "Settings", "Sprite", "Line", "Trail",
        };

        // The same drawer in a table cell instead of the Inspector grid's value slot.
        class cell_host final : public kit::layout_host {
            private:
                kit::rect mArea = {};
                kit::layout_host *mPrevious = nullptr;

            public:
                explicit cell_host(kit::rect area) :
                    mArea(area),
                    mPrevious(kit::require_kit().host()) {
                    kit::require_kit().set_host(this);
                }

                ~cell_host() override {
                    kit::require_kit().set_host(mPrevious);
                }

                [[nodiscard]] kit::rect place(const math::vec2 &size) override {
                    return kit::rect::at(
                      {mArea.min.x, kit::centre_in(mArea.min.y, mArea.height(), size.y)}, {mArea.width(), size.y}
                    );
                }
        };

        void read_cell(
          cell &out,
          std::string_view type,
          const core::reflect::type_info &info,
          const core::json::document &live,
          std::string path
        ) {
            if (path.empty()) {
                return;
            }
            out.pointer = std::move(path);
            out.path = out.pointer;
            std::ranges::replace(out.path, '/', '.');
            out.path.insert(0, type);
            const auto part = std::string_view(out.pointer).substr(1);
            const auto slash = part.find('/');
            out.field = info.find_field(part.substr(0, slash));
            if (slash != std::string_view::npos && out.field != nullptr && out.field->structType != nullptr) {
                out.field = out.field->structType->find_field(part.substr(slash + 1));
            }
            out.value = core::json::document::from_value(live.at_pointer(out.pointer));
            // The enum drawer normally expands the labels on each draw. Keep them with this row instead.
            if (out.field != nullptr && out.field->enumType != nullptr) {
                for (const auto &choice : out.field->enumType->values) {
                    out.labels.push_back(display::sentence_words(choice.first));
                }
                for (const auto &label : out.labels) {
                    out.names.push_back(label);
                }
            }
        }

        void read_fields(editor_context &context, const entry &item, setting option, row_fields &fields) {
            const auto type = component(item.type);
            const auto id = context.components().find(core::string_id(type));
            if (!id.is_valid()) {
                return;
            }
            const auto *info = context.components().info(id).reflection;
            const auto live = access::read_component(context.scene(), item.entity, id);
            if (!live.has_value() || info == nullptr) {
                return;
            }
            read_cell(fields.rank, type, *info, live.value(), item.type >= kind::SPRITE ? "/layer" : "/priority");
            const auto value = pointer(item.type, option);
            if (value != fields.rank.pointer) {
                read_cell(fields.value, type, *info, live.value(), value);
                read_cell(fields.tick, type, *info, live.value(), override_pointer(item.type, option));
            }
            if (!context.play().is_editing()) {
                const auto before = context.play().snapshot_component_json(item.guid, type);
                for (auto *field : {&fields.rank, &fields.tick, &fields.value}) {
                    if (field->field != nullptr) {
                        field->changed = !before.has_value() ||
                          changed_from_edited(context, type, live.value(), before.value(), field->pointer);
                    }
                }
            }
        }

        void commit(editor_context &context, const entry &item, const cell &field) {
            const auto guid = item.guid.to_string();
            (void) support::run_command(
              context, "component.set",
              core::json::object({{"entity", guid}, {"path", field.path}, {"value", field.value}}),
              support::coalesce_key(guid, field.path)
            );
        }

        [[nodiscard]] kit::rect leading_square(kit::rect &area, f32 size) {
            const auto y = kit::centre_in(area.min.y, area.height(), size);
            const auto box = kit::rect::at({area.min.x, y}, {size, size});
            area.min.x = std::min(box.max.x, area.max.x);
            return box;
        }

        [[nodiscard]] kit::field_mark_flags status(
          editor_context &context,
          const entry &item,
          kit::rect &area,
          const cell &field,
          const cell *tick
        ) {
            const auto &tokens = kit::require_kit().tokens();
            const auto state = field_pin(context, item, field, tick, false);
            const bool on = state == pin::PINNED;
            const bool covered = state == pin::COVERED;
            const auto point = kit::mouse_position();
            const bool alt = point && area.contains(*point) && kit::window_hovered() &&
              kit::modifiers_held() == platform::key_modifier_flags::ALT && kit::mouse_clicked(kit::mouse_button::LEFT);
            const std::string_view hint = covered ? "Kept by a wider pin" :
              on ? "Unpin this value" : "Keep this value after Stop";
            const auto box = leading_square(area, tokens.px(kit::metric::PIN));
            const bool pressed = kit::pin_toggle("pin", {
              .label = hint, .on = on, .partial = state == pin::PARTIAL, .covered = covered,
            }, box);
            (void) kit::tooltip(hint);
            if ((pressed || alt) && !covered) {
                (void) field_pin(context, item, field, tick, true);
            }
            if (field.changed || (tick && tick->changed)) {
                kit::dot({}, leading_square(area, tokens.px(kit::metric::DOT)));
            }
            return on || covered ? kit::field_mark_flags::PERSISTED : kit::field_mark_flags::NONE;
        }

        // Show the volume's two-way switch exactly as in volume_rows. On camera and scene components
        // the override is a group field of its own, not part of the numeric field's pin.
        [[nodiscard]] bool choice(cell &field, kit::field_mark_flags marks) {
            const auto *info = field.field->enumType;
            if (info == nullptr) {
                constexpr std::array<std::string_view, 2> NAMES = {"On", "Off"};
                usize value = field.value.root().as_bool() ? 0 : 1;
                return kit::enum_field("value", value, {.names = NAMES, .marks = marks}).committed &&
                  field.value.set_pointer("", value == 0);
            }
            usize current = 0;
            while (current < info->values.size() && info->values[current].first != field.value.root().as_string()) {
                ++current;
            }
            const auto edit = kit::enum_field("value", current, {.names = field.names, .marks = marks});
            return edit.committed && current < info->values.size() &&
              field.value.set_pointer("", std::string_view(info->values[current].first));
        }

        [[nodiscard]] bool draw_cell(
          editor_context &context,
          const property_drawer_registry &drawers,
          property_draw_context &draw,
          const entry &item,
          kit::rect area,
          cell &field,
          cell *tick
        ) {
            if (!field.field || area.empty()) {
                return false;
            }
            const kit::id_scope fieldKey(field.pointer);
            const bool local = item.type == kind::VOLUME && tick;
            const bool playing = !context.play().is_editing();
            const auto marks = playing ? status(context, item, area, field, local ? tick : nullptr) :
              kit::field_mark_flags::NONE;
            bool disabled = false;
            if (tick != nullptr) {
                const kit::id_scope flag(tick->pointer);
                const auto tickMarks = playing && !local ? status(context, item, area, *tick, nullptr) : marks;
                const bool checked = tick->value.root().as_bool();
                const auto square = leading_square(area, kit::require_kit().tokens().px(kit::metric::ROW));
                if (kit::checkbox("tick", {.checked = checked, .name = "Override", .marks = tickMarks}, square)) {
                    (void) tick->value.set_pointer("", !checked);
                    commit(context, item, *tick);
                    return true;
                }
                disabled = local && !checked;
            }
            if (area.empty()) {
                return false;
            }
            const kit::disabled_scope unavailable(disabled);
            const cell_host host(area);
            const bool asChoice = !field.names.empty() ||
              (local && field.field->kind == core::reflect::field_kind::BOOL);
            draw.field = field.field;
            draw.readOnly = disabled;
            draw.marks = marks;
            const bool edited = asChoice ? choice(field, marks) : drawers.draw(field.field->kind, draw, field.value);
            if (edited && !disabled) {
                commit(context, item, field);
                return true;
            }
            return false;
        }

        void picker(
          std::string_view key,
          std::string_view label,
          std::span<const std::string_view> names,
          usize &index,
          kit::rect area
        ) {
            const auto &kit = kit::require_kit();
            const auto width = kit.metrics().measure(kit::type_role::BODY, label).x;
            const f32 edge = std::min(area.max.x, area.min.x + width);
            kit::label({label, kit::type_role::BODY, colour::MUTED}, kit::rect{area.min, {edge, area.max.y}});
            area.min.x = std::min(area.max.x, edge + kit.tokens().px(kit::metric::PAD_CONTROL));
            if (!area.empty()) {
                (void) kit::enum_field(key, index, {.names = names}, area);
            }
        }
    }

    priority_list::priority_list(const property_drawer_registry &drawers) :
        editor_panel("Priority List", false),
        mDrawers(drawers) {}

    priority_list::~priority_list() = default;

    std::optional<persist_entry> priority_list::take_target() {
        return std::exchange(mTarget, std::nullopt);
    }

    void priority_list::show(std::string_view type, core::uuid entity) {
        for (usize i = 0; i < KINDS.size(); ++i) {
            const auto part = static_cast<kind>(i);
            if (component(part) == type) {
                mGroup = part == kind::CAMERA ? group::CAMERAS : part == kind::SETTINGS ? group::SCENE :
                  part >= kind::SPRITE ? group::DRAWING : group::POST;
                mSetting = 0;
                mNewGroup = true;
                mKind = part;
                mFollow = entity;
                mReveal = 3;
                return;
            }
        }
    }

    void priority_list::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        shell.set_flush(true);
    }

    void priority_list::controls(editor_context &context) {
        const auto &kit = kit::require_kit();
        const f32 pad = kit.tokens().px(kit::metric::PAD_CONTROL);
        const f32 height = kit.tokens().px(kit::metric::ROW);
        const auto origin = kit::layout_cursor();
        const auto width = kit::available_width();
        const auto band = kit::rect::at(origin, {width, height + 2.0f * pad});
        {
            const kit::widget_scope space("filters", band, kit::detail::frame_options(kit::widget_kind::CONTAINER));
        }
        const kit::layout_guard restore;
        auto pick = kit::rect::at(origin + math::vec2(pad), {std::max(0.0f, width - 2.0f * pad), height});
        const bool options = mGroup == group::POST || mGroup == group::SCENE;
        const auto middle = pick.centre().x;
        const auto right = pick.max.x;
        if (options) {
            pick.max.x = middle - pad;
        }
        usize index = static_cast<usize>(mGroup);
        picker("group", "Group", GROUPS, index, pick);
        if (index != static_cast<usize>(mGroup)) {
            mGroup = static_cast<group>(index);
            mSetting = 0;
            mNewGroup = true;
            mFollow = context.selection().primary();
            mReveal = 0;
        }
        if (options && settings(mGroup).size() > 1) {
            std::array<std::string_view, 32> names = {};
            const auto available = settings(mGroup);
            for (usize i = 0; i < available.size(); ++i) {
                names[i] = available[i].label;
            }
            pick.min.x = middle + pad;
            pick.max.x = right;
            const auto previous = mSetting;
            const kit::id_scope part(index);
            picker("setting", "Setting", std::span(names).first(available.size()), mSetting, pick);
            mNewGroup |= previous != mSetting;
        }
    }

    void priority_list::select(editor_context &context, const entry &item, bool inspect) {
        if (item.guid.is_null() || context.scene().find_guid(item.guid) != item.entity) {
            return;
        }
        context.selection().set(std::array{item.guid});
        if (inspect) {
            auto &target = mTarget.emplace();
            target.entity = item.guid;
            target.component = component(item.type);
            target.pointer = item.type == kind::CAMERA ? "/priority" : pointer(item.type, settings(mGroup)[mSetting]);
            target.path = target.component + target.pointer;
            std::ranges::replace(target.path, '/', '.');
        }
    }

    void priority_list::draw_row(editor_context &context, kit::table_view &table, usize index) {
        const auto &item = mOrder.rows()[index];
        const auto &scene = context.scene();
        const bool current = !item.guid.is_null() && scene.find_guid(item.guid) == item.entity;
        const bool selected = current && context.selection().primary() == item.guid;
        const auto key = item.guid.hash() ^ item.entity.to_u64() ^ (static_cast<u64>(item.type) << 56u);
        const kit::table_row row(table, index, {.selected = selected, .key = key});
        if (!current) {
            row.text(0, "(No scene ID)", kit::type_role::BODY, colour::DIMMED_TEXT);
            row.text(1, KINDS[static_cast<usize>(item.type)]);
            row.text(4, item.result);
            return;
        }
        const auto ink = item.excluded ? colour::DIMMED_TEXT : colour::BODY_TEXT;
        const auto name = scene.name_of(item.entity).view();
        const auto title = name.empty() ? std::string_view("(Unnamed)") : name;
        const auto &ids = scene.ids();
        if (scene.world().has_raw(item.entity, ids.prefabLink) ||
          scene.world().has_raw(item.entity, ids.prefabInstance)) {
            row.icon_text(0, "entity.prefab", title, kit::type_role::BODY, ink);
            row.hint(0, "Changes this scene. Use Apply to change the prefab.");
        } else {
            row.text(0, title, kit::type_role::BODY, ink);
        }
        row.text(1, KINDS[static_cast<usize>(item.type)], kit::type_role::BODY, ink);
        if (item.type >= kind::SPRITE) {
            row.hint(1, item.screen ? "Screen space" : "World space");
        }
        if (item.winner) {
            // A normal table cell takes the selection's text colour. Keep the winning result green on blue too.
            kit::label({.text = item.result, .colour = colour::ONLINE}, row.cell(4));
        } else {
            row.text(4, item.result, kit::type_role::BODY, ink);
        }
        row.hint(4, item.result);

        auto [where, fresh] = mFields.try_emplace(index);
        auto &fields = where->second;
        if (fresh) {
            read_fields(context, item, settings(mGroup)[mSetting], fields);
        }
        const bool rank = draw_cell(context, mDrawers, mDraw, item, row.cell(2), fields.rank, nullptr);
        const bool value = draw_cell(
          context, mDrawers, mDraw, item, row.cell(3), fields.value,
          fields.tick.field != nullptr ? &fields.tick : nullptr
        );
        if (rank || value) {
            mEditing = true;
            mFollow = item.guid;
            mKind = item.type;
            mReveal = 3;
            select(context, item, false);
        } else if (row.pressed() || row.reached() || row.activated()) {
            const auto mouse = kit::mouse_position();
            const bool inField = mouse && kit::mouse_clicked(kit::mouse_button::LEFT) &&
              (row.cell(2).contains(*mouse) || (fields.value.field && row.cell(3).contains(*mouse)));
            select(context, item, row.activated() && !inField);
        }
    }

    void priority_list::draw_contents(editor_context &context, kit::panel_shell &shell) {
        const kit::stock_canary_scope canary;
        if (!shell.begin_content()) {
            return;
        }
        if (!context.has_scene()) {
            (void) kit::empty_state("empty", {.text = "Open a scene to see its priorities."});
            return;
        }
        controls(context);
        const auto now = context.moment();
        const auto frame = kit::require_kit().frame();
        if (now != mMoment || mNewGroup || !mEditing || mHoldThrough != frame) {
            if (mOrder.refresh(context, mGroup, mSetting) || mEditing) {
                // A refused or clamped edit also reads back from the scene at the end of the gesture.
                mFields.clear();
            }
            mEditing = false;
            mMoment = now;
        }
        const kit::id_scope sceneKey(now.generation);
        const kit::id_scope playKey(now.playStateChanges);
        const kit::id_scope groupKey(static_cast<u64>(mGroup));
        if (mGroup == group::POST) {
            const auto &scene = context.scene();
            const auto eye = mOrder.camera();
            const auto guid = scene.guid_of(eye);
            const auto &tokens = kit::require_kit().tokens();
            const auto origin = kit::layout_cursor();
            const auto width = kit::available_width();
            const auto strip = kit::rect::at(origin, {width, tokens.px(kit::metric::ROW)});
            {
                const kit::widget_scope space("view", strip, kit::detail::frame_options(kit::widget_kind::CONTAINER));
            }
            const kit::layout_guard restore;
            auto label = strip;
            label.min.x += tokens.px(kit::metric::PAD_CONTROL);
            const auto &metrics = kit::require_kit().metrics();
            label.max.x = label.min.x + metrics.measure(kit::type_role::BODY, "Game camera").x +
              tokens.px(kit::metric::PAD_CONTROL);
            kit::label({"Game camera", kit::type_role::BODY, colour::MUTED}, label);
            auto link = strip;
            link.min.x = label.max.x;
            link.max.x = std::min(strip.max.x, link.min.x + width * 0.35f);
            if (!link.empty() && (!guid || guid->is_null())) {
                kit::label({"None"}, link);
            } else if (!link.empty()) {
                const auto name = scene.name_of(eye).view();
                const auto text = name.empty() ? std::string_view("Camera") : name;
                link.max.x = std::min(link.max.x, link.min.x + metrics.measure(kit::type_role::BODY, text).x);
                kit::widget_scope button("camera", link, kit::detail::options_of(kit::widget_kind::BUTTON));
                kit::detail::pointer_cursor(button);
                button.paint().text_in(kit::type_role::BODY, link, colour::ACCENT, text);
                if (button.pressed()) {
                    context.selection().set(std::array{*guid});
                }
            }
            auto blend = strip;
            blend.min.x = link.max.x + tokens.px(kit::metric::PAD_CONTROL);
            if (!mOrder.blend().empty() && !blend.empty()) {
                kit::label({mOrder.blend()}, blend);
            }
        }

        const auto rows = mOrder.rows();
        if (rows.empty()) {
            mHoldThrough = 0;
            (void) kit::empty_state("unused", {.text = "Nothing in this scene uses it."});
            return;
        }
        const bool drawing = mGroup == group::DRAWING;
        const bool cameras = mGroup == group::CAMERAS;
        const bool values = drawing || cameras || mSetting != 0;
        const bool narrow = kit::available_width() < kit::require_kit().tokens().scale * 690.0f;
        const std::array<kit::table_column, 5> columns = {{
            {.header = "Name", .track = {kit::slot_kind::FILL, 0.0f, 1.0f}},
            {.header = "Kind", .track = {kit::slot_kind::FIXED, 76.0f}, .resizable = true},
            {.header = drawing ? "Layer" : "Priority", .track = {kit::slot_kind::FIXED, narrow ? 76.0f : 98.0f},
              .resizable = true},
            {.header = drawing ? "Order" : cameras ? "Is Main" : values ? "Value" : "",
              .track = {kit::slot_kind::FIXED, values ? (narrow ? 106.0f : 144.0f) : 0.0f}, .resizable = values},
            {.header = "Result", .track = {kit::slot_kind::FIXED, narrow ? 140.0f : 182.0f}, .resizable = true},
        }};
        kit::table_view table("order", {
          .columns = columns, .rows = rows.size(), .sort = {2, kit::sort_direction::DESCENDING},
          .selectable = true, .keyed = true, .toTop = mNewGroup,
        });
        mNewGroup = false;
        if (mReveal > 0 && !mEditing) {
            for (usize index = 0; index < rows.size(); ++index) {
                if (rows[index].guid == mFollow && rows[index].type == mKind) {
                    table.reveal(index);
                    break;
                }
            }
            --mReveal;
        }
        while (table.step()) {
            for (usize i = table.first(); i < table.last(); ++i) {
                draw_row(context, table, i);
            }
        }
        // A number reports its hold only once drawn. Carry it for one frame so a hidden panel
        // cannot resume an old drag. Release or Escape lets the next refresh sort the rows again.
        mHoldThrough = mEditing && kit::require_kit().edits().holds_value() ? frame + 1 : 0;
    }
}

#endif
