#include "editor/ui/volume_rows.h"

#include "editor/core/property_help.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/property_edit.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/type_info.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/ecs/world.h"
    #include "conjure/editor/editor_context.h"
    #include "conjure/editor/selection_set.h"
    #include "conjure/engine/application.h"
    #include "conjure/engine/main_camera.h"
    #include "conjure/scene/scene.h"
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"
    #include "engine/volume_settings.h"
#endif

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::ui {
    namespace {
        using core::reflect::field_kind;
        using kit::pin_state;

        // Keep the real pointers for marks, Persist and edits. Only the left-hand labels are abbreviated.
        struct volume_row {
            std::string_view label = {};
            std::string_view value = {};
            std::string_view tick = {};
            std::string_view heading = {};
        };

        constexpr volume_row VOLUME_ROWS[] = {
            {"Shape", "/shape"},
            {"Size", "/size"},
            {"Radius", "/radius"},
            {"Offset", "/offset"},
            {"Fade", "/fadeDistance"},
            {"Priority", "/priority"},

            {"Mode", "/exposure", "/overrideExposure", "Exposure"},
            {"EV100", "/manualEv100", "/overrideManualEv100"},
            {"Compensation", "/exposureCompensation", "/overrideExposureCompensation"},
            {"Minimum", "/minEv100", "/overrideMinEv100"},
            {"Maximum", "/maxEv100", "/overrideMaxEv100"},
            {"Speed up", "/adaptationSpeedUp", "/overrideAdaptationSpeedUp"},
            {"Speed down", "/adaptationSpeedDown", "/overrideAdaptationSpeedDown"},

            {"Curve", "/tonemap", "/overrideTonemap", "Tone Mapping"},
            {"Look", "/agxLook", "/overrideAgxLook"},
            {"White point", "/reinhardWhitePoint", "/overrideReinhardWhitePoint"},

            {"Enabled", "/bloomEnabled", "/overrideBloomEnabled", "Bloom"},
            {"Intensity", "/bloomIntensity", "/overrideBloomIntensity"},

            {"Enabled", "/ssaoEnabled", "/overrideSsaoEnabled", "Ambient Occlusion"},
            {"Radius", "/ssaoRadius", "/overrideSsaoRadius"},
            {"Intensity", "/ssaoIntensity", "/overrideSsaoIntensity"},
            {"Thickness", "/ssaoThickness", "/overrideSsaoThickness"},
        };

        // A box has no radius, and a sphere no size.
        [[nodiscard]] bool volume_row_applies(std::string_view pointer, const core::json::value &volume) {
            const bool sphere = volume["shape"].as_string("BOX") == "SPHERE";
            return pointer != (sphere ? "/size" : "/radius");
        }

        [[nodiscard]] property_field_marks paired_marks(
          property_field_marks value,
          const property_field_marks &tick
        ) {
            auto &marks = value.marks;
            marks.changedByPlay = marks.changedByPlay || tick.marks.changedByPlay;
            marks.differs = marks.differs || tick.marks.differs;
            marks.pinnable = marks.pinnable && tick.marks.pinnable;
            marks.persisted = marks.persisted && tick.marks.persisted;
            if (marks.pin != tick.marks.pin) {
                marks.pin = pin_state::PARTIAL;
                value.pinLabel = "Part of this setting is pinned. Click to keep both the tick and the value.";
            }
            return value;
        }

        // The clipboard holds the plain value, so it goes to and comes from any other row. A pasted value is
        // one the volume should set: it brings the tick.
        [[nodiscard]] field_menu_reply volume_menu(
          const kit::property_row &row,
          const property_field_marks &marks,
          const property_field &field,
          const property_values *values,
          bool readOnly,
          bool resets,
          const core::json::value &value
        ) {
            const auto accepts = [&](const core::json::value &pasted) {
                return values->fits(field, pasted);
            };
            std::function<bool(const core::json::value &)> fits = {};
            if (!readOnly && values != nullptr && values->fits) {
                fits = std::cref(accepts);
            }
            return draw_field_menu(clicks_of(row), {
              .name = field.field->name,
              .marks = marks,
              .value = value,
              .resets = resets,
              .fits = fits,
              .singleOnly = values != nullptr && values->selection != nullptr,
            });
        }

        bool volume_switch(const property_draw_context &context, core::json::document &value) {
            constexpr std::array<std::string_view, 2> NAMES = {"On", "Off"};
            usize selected = value.root().as_bool() ? 0 : 1;
            auto marks = context.marks;
            if (context.edit != nullptr && context.edit->differs) {
                marks |= kit::field_mark_flags::MIXED;
            }
            if (!kit::enum_field("value", selected, {.names = NAMES, .marks = marks}).committed) {
                return false;
            }
            return value.set_pointer("", selected == 0);
        }

        // The tick and its gutter take one row height horizontally. Leave the row as the layout
        // host so the number or enum fills the remaining width and keeps its usual keyboard target.
        bool volume_tick(kit::property_row &row, const kit::checkbox_props &props) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 height = tokens.px(kit::metric::ROW);
            const auto area = row.place(math::vec2(height - tokens.px(kit::metric::GAP_ROW), height));
            return kit::checkbox("tick", props, area);
        }

        // Keep the camera mark outside the number's drag target and the switch's menu.
        class marked_value final : public kit::layout_host {
            private:
                kit::property_row &mRow;
                f32 mGutter = 0.0f;

            public:
                explicit marked_value(kit::property_row &row) :
                    mRow(row) {
                    auto &kit = kit::require_kit();
                    const auto &tokens = kit.tokens();
                    const f32 size = tokens.px(kit::metric::ICON);
                    const auto area = row.values();
                    mGutter = size + tokens.px(kit::metric::GAP_ROW);
                    const auto at = math::vec2(area.max.x - size, area.min.y + (area.height() - size) * 0.5f);
                    const auto options = kit::detail::frame_options(kit::widget_kind::CONTAINER);
                    kit::widget_scope mark("camera_mark", kit::rect::at(at, math::vec2(size)), options);
                    mark.paint().icon("entity.camera", at, size, kit::colour_token::WARNING);
                    kit.set_host(this);
                }

                ~marked_value() override {
                    kit::require_kit().set_host(&mRow);
                }

                [[nodiscard]] kit::rect place(const math::vec2 &size) override {
                    auto field = mRow.place(size);
                    field.max.x = std::max(field.min.x, std::min(field.max.x, mRow.values().max.x - mGutter));
                    return field;
                }
        };
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        struct priority_note {
            ecs::entity first = {};
            ecs::entity second = {};
            i32 priority = 0;
            i32 other = 0;
            f32 weight = 1.0f;
            bool several = false;
            std::string fields = {};
        };

        // Collapse fields with the same explanation. Walk the actual contributors, so an unchecked
        // row, a switch below half weight or a box the camera has left cannot generate a warning.
        [[nodiscard]] std::vector<priority_note> comparisons(
          const std::vector<engine::volume_setting> &layers,
          ecs::entity camera,
          const renderer::post_process_component &overrides,
          ecs::entity selected,
          bool onCamera,
          std::vector<std::string_view> &cameraFields
        ) {
            std::vector<priority_note> notes = {};
            for (const auto &row : VOLUME_ROWS) {
                if (row.tick.empty()) {
                    continue;
                }
                const auto field = row.value.substr(1);
                const engine::volume_setting *local = nullptr;
                const engine::volume_setting *last = nullptr;
                const engine::volume_setting *previous = nullptr;
                for (const auto &layer : layers) {
                    if (layer.field == field) {
                        if (onCamera || layer.entity == selected) {
                            local = &layer;
                        }
                        previous = last;
                        last = &layer;
                    }
                }
                if (local == nullptr || last == nullptr) {
                    continue;
                }
                const bool ao = local->group == renderer::render_settings_group::SSAO;
                if (!(ao ? overrides.overrideSsao : overrides.overridePostProcess)) {
                    continue;
                }
                priority_note match = {};
                if (last->afterCamera) {
                    match.first = last->entity;
                    match.priority = last->priority;
                    match.weight = last->weight;
                    const bool compareLocal = !onCamera && last != local && match.weight == 1.0f;
                    match.second = compareLocal ? local->entity : camera;
                    match.other = compareLocal ? local->priority : overrides.priority;
                    if (match.weight < 1.0f && previous != nullptr && previous->afterCamera) {
                        match.second = previous->entity;
                        match.other = previous->priority;
                        match.several = previous->weight < 1.0f;
                    }
                } else {
                    match.first = camera;
                    match.priority = overrides.priority;
                    match.second = local->entity;
                    match.other = local->priority;
                    cameraFields.push_back(field);
                }
                const auto found = std::ranges::find_if(notes, [&](const priority_note &note) {
                    return note.first == match.first && note.second == match.second &&
                      note.weight == match.weight && note.several == match.several;
                });
                if (found == notes.end()) {
                    match.fields = display::field_title(field);
                    notes.push_back(std::move(match));
                } else {
                    found->fields += ", " + display::field_title(field);
                }
            }
            return notes;
        }

        // Wrap the whole sentence once. Only the other object's name is a button, even when it
        // wraps or the priority changes while the button is down.
        [[nodiscard]] bool priority_card(
          kit::property_section &section,
          std::string_view text,
          usize start,
          usize length
        ) {
            const auto &kit = kit::require_kit();
            const auto &tokens = kit.tokens();
            const auto &metrics = kit.metrics();
            const auto pad = tokens.px(kit::metric::PAD_CONTROL);
            const auto indent = tokens.px(kit::metric::ICON) + tokens.px(kit::metric::GAP_ICON_TEXT);
            const auto room = std::max(1.0f, section.header().width() - 4.0f * pad - indent);
            constexpr auto ROLE = kit::type_role::BODY;
            const auto line = metrics.measure(ROLE, "Ag").y;
            f32 height = 2.0f * pad;
            kit::detail::for_each_wrapped_line(text, room, metrics, ROLE, [&](std::string_view) { height += line; });
            const auto area = section.place({0.0f, height});
            const auto origin = area.min + math::vec2(pad);
            {
                kit::widget_scope box("priority_note", area, kit::detail::frame_options(kit::widget_kind::CONTAINER));
                const auto paint = box.paint();
                paint.fill(area, kit::colour_token::SUNKEN, tokens.px(kit::metric::RADIUS_CONTROL));
                paint.icon("entity.camera", origin, tokens.px(kit::metric::ICON), kit::colour_token::WARNING);
            }
            const kit::layout_guard below;
            const f32 left = origin.x + indent;
            f32 y = origin.y;
            bool pressed = false;
            kit::detail::for_each_wrapped_line(text, room, metrics, ROLE, [&](std::string_view part) {
                const auto offset = static_cast<usize>(part.data() - text.data());
                const auto begin = std::clamp(start, offset, offset + part.size()) - offset;
                const auto end = std::clamp(start + length, offset, offset + part.size()) - offset;
                f32 x = left;
                const auto plain = [&](std::string_view piece) {
                    if (!piece.empty()) {
                        const auto width = metrics.measure(ROLE, piece).x;
                        kit::label({piece, ROLE, kit::colour_token::WARNING}, kit::rect::at({x, y}, {width, line}));
                        x += width;
                    }
                };
                plain(part.substr(0, begin));
                if (end > begin) {
                    const kit::id_scope fragment(offset);
                    const auto name = part.substr(begin, end - begin);
                    const auto width = metrics.measure(ROLE, name).x;
                    const auto bounds = kit::rect::at({x, y}, {width, line});
                    const auto options = kit::detail::options_of(kit::widget_kind::BUTTON);
                    kit::widget_scope link("priority_target", bounds, options);
                    kit::detail::pointer_cursor(link);
                    const auto paint = link.paint();
                    paint.text_in(ROLE, bounds, kit::colour_token::ACCENT, name);
                    const f32 base = bounds.max.y - 1.0f;
                    paint.line({x, base}, {x + width, base}, kit::colour_token::ACCENT);
                    pressed = link.pressed() || pressed;
                    x += width;
                }
                plain(part.substr(end));
                y += line;
            });
            return pressed;
        }
    }

    bool volume_rows::priority_notes(
      editor_context &context,
      kit::property_section &section,
      ecs::entity selected,
      bool onCamera,
      std::vector<std::string_view> &cameraFields
    ) {
        const auto &world = context.world();
        const auto &scene = context.scene();
        const auto eye = onCamera ? selected : engine::find_main_camera(world);
        if (eye.is_null() || !scene.is_active(eye)) {
            return false;
        }
        const auto *camera = world.get_enabled<renderer::camera_component>(eye);
        const auto *overrides = world.get_enabled<renderer::post_process_component>(eye);
        if (camera == nullptr || overrides == nullptr) {
            return false;
        }
        if (onCamera && !camera->postProcess) {
            section.note("Post processing is off on this camera.", kit::colour_token::WARNING);
            return false;
        }
        if (!overrides->overridePostProcess && !overrides->overrideSsao) {
            return false;
        }
        const auto *subsystem = engine::renderer_subsystem::find(context.engine().subsystems());
        if (subsystem != nullptr && !subsystem->has_volumes(world)) {
            return false;
        }
        auto resolved = renderer::resolve_camera_settings({}, *camera, overrides);
        std::vector<engine::volume_setting> layers = {};
        engine::apply_volume_settings(world, eye, resolved, &layers);
        const auto notes = comparisons(layers, eye, *overrides, selected, onCamera, cameraFields);
        if (!camera->postProcess && !notes.empty()) {
            cameraFields.clear();
            section.note("Post processing is off on the game camera.", kit::colour_token::WARNING);
            return false;
        }
        const auto name = [&](ecs::entity entity) {
            const auto label = scene.name_of(entity).view();
            return label.empty() ? std::string_view("Unnamed") : label;
        };
        for (const auto &note : notes) {
            const auto first = name(note.first);
            const auto second = name(note.second);
            const bool linkFirst = note.first != selected;
            const auto target = scene.guid_of(linkFirst ? note.first : note.second);
            if (!target) {
                continue;
            }
            std::string text = std::format("{} ({}) ", first, note.priority);
            const bool tie = note.priority == note.other && note.weight == 1.0f;
            if (note.weight < 1.0f) {
                text += std::format("blends {} at {:.3g}% in the fade with ", note.fields, note.weight * 100.0f);
            } else if (tie) {
                text += std::format("sets {} instead of ", note.fields);
            } else {
                text += std::format("sets {} because its priority is higher than ", note.fields);
            }
            const usize start = linkFirst ? 0 : text.size();
            text += std::format("{} ({})", second, note.other);
            text += note.several ? " and earlier settings." : ".";
            if (tie) {
                text += note.first == eye ? " The camera wins a tie." : " The lower volume ID wins a tie.";
            }
            const kit::id_scope destination(target->to_string());
            const kit::id_scope group(note.fields);
            const usize length = linkFirst ? first.size() : second.size();
            if (priority_card(section, text, start, length)) {
                context.selection().set(std::array{*target});
                return true;
            }
        }
        return false;
    }
#endif

    void volume_rows::heading(kit::property_section &section, std::string_view text) {
        const auto &tokens = kit::require_kit().tokens();
        const f32 gap = tokens.px(kit::metric::GAP_SECTION_ROW);
        // A full line breaks the divider. Align the heading with the labels below, past the pin column.
        auto area = section.place(math::vec2(0.0f, tokens.px(kit::metric::ROW) + gap));
        area.min.x = kit::arrange_property_row(area, tokens).label.min.x;
        area.min.y += gap;
        kit::label({.text = text, .role = kit::type_role::HEADING, .colour = kit::colour_token::STRONG}, area);
    }

    std::string_view volume_rows::reveal_key(std::string_view pointer) noexcept {
        for (const auto &row : VOLUME_ROWS) {
            if (!row.tick.empty() && pointer == row.tick) {
                return row.value;
            }
        }
        return pointer;
    }

    bool property_drawer_registry::draw_volume_rows(
      const core::reflect::type_info &type,
      core::json::document &object,
      bool readOnly,
      field_walk &walk
    ) const {
        // The two paths must stay alive together through menu validation and the pin callbacks.
        field_walk ticks = walk;
        auto *selection = walk.values != nullptr ? walk.values->selection : nullptr;
        bool changed = false;
        for (const auto &spec : VOLUME_ROWS) {
            const auto *field = type.find_field(spec.value.substr(1));
            if (field == nullptr || field->attributes.hidden) {
                continue;
            }
            const auto *tick = spec.tick.empty() ? nullptr : type.find_field(spec.tick.substr(1));
            if (!spec.tick.empty() && (tick == nullptr || tick->attributes.hidden)) {
                continue;
            }
            const auto mark = walk.enter_member(field->name);
            const auto applies = [&spec](const core::json::document &volume) {
                return volume_row_applies(spec.value, volume.root());
            };
            if (!applies(object) || (selection != nullptr && !selection->shown_by_all(walk.pointer, applies))) {
                walk.leave(mark);
                continue;
            }
            if (!spec.heading.empty()) {
                volume_rows::heading(*walk.section, spec.heading);
            }
            property_draw_context context = {};
            context.field = field;
            context.label = spec.label;
            context.help = help::field_text(type, *field);
            context.readOnly = readOnly || field->attributes.readOnly;
            const auto current = object.root()[field->name];
            auto value = core::json::document::from_value(current);
            if (!current.is_valid() && field->kind == field_kind::F32) {
                // As in draw_fields, a missing float starts at zero. An explicit null means NaN.
                (void) value.set_pointer("", 0.0f);
            }
            if (tick == nullptr) {
                if (draw_leaf(field->kind, std::move(context), value, walk, field)) {
                    object.set(field->name, value);
                    changed = true;
                }
                walk.leave(mark);
                continue;
            }

            const auto tickMark = ticks.enter_member(tick->name);
            const auto fieldMarks = walk.marks_of(field, false);
            const auto tickMarks = ticks.marks_of(tick, false);
            const auto marks = paired_marks(fieldMarks, tickMarks);
            context.readOnly = context.readOnly || tick->attributes.readOnly;
            bool checked = object.root()[tick->name].as_bool();
            bool partly = selection != nullptr && selection->difference(ticks.pointer).mixed;
            const auto *defaults = walk.values != nullptr ? walk.values->defaults : nullptr;
            const bool hasDefaults = defaults != nullptr && defaults->at_pointer(spec.tick).is_bool() &&
              defaults->at_pointer(spec.value).is_valid();
            const bool resets = hasDefaults && (walk.resets(value.root(), context.readOnly) ||
              ticks.resets(object.root()[tick->name], context.readOnly));
            std::string hint(context.help);
            const auto tickHelp = help::field_text(type, *tick);
            if (!tickHelp.empty() && tickHelp != context.help) {
                hint += ' ';
                hint += tickHelp;
            }
            if (spec.value == "/agxLook") {
                hint += " The look applies only with the AgX curve.";
            }
            kit::property_row_props props = {};
            props.label = spec.label;
            props.hint = hint;
            props.pinLabel = marks.pinLabel;
            props.changeLabel = marks.changeLabel;
            props.marks = marks.marks;
            // A stored but inactive value can still be reset. Keep its label muted until ticked.
            props.marks.differs = checked || partly || marks.marks.differs;
            props.readOnly = context.readOnly;
            props.valueClicks = true;
            props.pasteScope = walk.valueScope;
            kit::property_row row(*walk.section, walk.pointer, props);
            context.marks = row.field_marks();
            context.name = walk.field_name();
            property_edit edit = {};
            if (selection != nullptr) {
                prepare_edit(*selection, walk.path, walk.pointer, field->kind, walk.valueScope, context, value, edit);
            }
            std::optional<kit::id_scope> scope = {};
            if (!walk.valueScope.empty()) {
                scope.emplace(walk.valueScope);
            }
            bool tickChanged = false;
            bool valueChanged = false;
            bool fromMenu = false;
            {
                const kit::disabled_scope controls(walk.values != nullptr && walk.values->disableFields);
                tickChanged = volume_tick(row, {
                  .checked = checked, .name = context.label, .marks = row.field_marks(), .partly = partly,
                });
                if (tickChanged) {
                    checked = partly || !checked;
                    partly = false;
                }
                // Every selected volume must set the value before one edit can change it for all of them.
                const bool active = checked && !partly;
                const kit::disabled_scope inactive(!active);
                context.readOnly = context.readOnly || !active;
                std::optional<marked_value> marked = {};
                if (active && walk.values != nullptr && std::ranges::find(walk.values->cameraFields, field->name) !=
                    walk.values->cameraFields.end()) {
                    marked.emplace(row);
                }
                const bool moved = field->kind == field_kind::BOOL ? volume_switch(context, value) :
                  draw(field->kind, context, value);
                valueChanged = !tickChanged && moved && !context.readOnly;
            }
            const auto member = walk.here(field, false);
            const auto flag = ticks.here(tick, false);
            auto reply = volume_menu(
              row, marks, member, walk.values, props.readOnly, resets, value.root()
            );
            if (row.pin_pressed() || reply.pin) {
                // One part may already be pinned by a command. Complete that pair, or remove both.
                const bool remove = marks.marks.pin == pin_state::PINNED;
                if (remove || fieldMarks.marks.pin == pin_state::OFF) {
                    walk.pin_pressed(field, false, std::nullopt);
                }
                if (remove || tickMarks.marks.pin == pin_state::OFF) {
                    ticks.pin_pressed(tick, false, std::nullopt);
                }
            }
            if (reply.reset && resets) {
                checked = defaults->at_pointer(spec.tick).as_bool();
                value = core::json::document::from_value(defaults->at_pointer(spec.value));
                if (walk.values->reset) {
                    walk.values->reset(member);
                    walk.values->reset(flag);
                }
                fromMenu = true;
            } else if (reply.pasted.has_value()) {
                checked = true;
                value = std::move(*reply.pasted);
                fromMenu = true;
            }
            tickChanged = tickChanged || fromMenu;
            valueChanged = valueChanged || fromMenu;
            if (selection != nullptr) {
                // The Inspector sends all that is queued here as one command, so a tick and its value stay together.
                if (tickChanged) {
                    core::json::document ticked = {};
                    (void) ticked.set_pointer("", checked);
                    selection->replace(ticks.path, ticks.pointer, ticked);
                }
                if (fromMenu || (!tickChanged && !context.readOnly)) {
                    collect_edit(*selection, walk.path, walk.pointer, value, edit, valueChanged, fromMenu);
                }
            } else {
                if (tickChanged) {
                    object.set(tick->name, checked);
                }
                if (valueChanged) {
                    object.set(field->name, value);
                }
                changed = changed || tickChanged || valueChanged;
            }
            ticks.leave(tickMark);
            walk.leave(mark);
        }
        return changed;
    }
}
