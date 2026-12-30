#include "editor/ui/volume_rows.h"

#include "editor/core/property_help.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/property_edit.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/type_info.h"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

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

        void volume_heading(kit::property_section &section, std::string_view text) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 gap = tokens.px(kit::metric::GAP_SECTION_ROW);
            // A full line breaks the divider. Align the heading with the labels below, past the pin column.
            auto area = section.place(math::vec2(0.0f, tokens.px(kit::metric::ROW) + gap));
            area.min.x = kit::arrange_property_row(area, tokens).label.min.x;
            area.min.y += gap;
            kit::label({.text = text, .role = kit::type_role::HEADING, .colour = kit::colour_token::STRONG}, area);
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
                volume_heading(*walk.section, spec.heading);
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
