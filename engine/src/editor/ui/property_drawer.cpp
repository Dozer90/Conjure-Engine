#include "conjure/editor/ui/property_drawer.h"

#include "editor/core/project_lists.h"
#include "editor/core/property_help.h"
#include "editor/kit/colour_forms.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/number_math.h"
#include "editor/ui/asset_picker.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/panels/priority_order.h"
#include "editor/ui/display_text.h"
#include "editor/ui/panels/asset_tile.h"
#include "editor/ui/panels/inspector_selection.h"
#include "editor/ui/property_edit.h"
#include "editor/ui/skylight_rows.h"
#include "editor/ui/volume_rows.h"

#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/play_edit_log.h"

#include "conjure/core/json/json.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The default drawers: one kit field per field kind over the component's JSON form (04_editor.md 4.2; the widget kit,
// 04b_editor_widget_kit.md 3.16.4). Each drawer edits the JSON value in place and returns true when its field changed
// the value, so the inspector writes exactly what the agent protocol would write. Every field is keyed "value" (or by
// its part: "position", a flag's name) in the id scope of its row.
//
// Floats follow the reflection JSON encoding (10_core.md C15): a finite value is a number, +infinity the string
// "inf", -infinity the string "-inf" and NaN null. The float drawers read all four and write back what they read
// for everything the user did not change, so an infinite or NaN value is shown as inf, -inf or nan and survives
// an edit of a neighbouring component. They never add one: a non-finite value the user typed is not written.
//
// A float field's unit attribute (core::reflect::field_unit) changes only what is shown: a RADIANS field is shown
// and typed in degrees, and its min, max and step, authored in radians, are converted with it; a DEGREES field is
// shown as stored. Both show the degree sign after the value (kit::ANGLE_UNIT, "90°"). What is written back is in the
// stored unit, and only when the user changed the value, so a field that is merely shown keeps its exact value.
//
// A number typed for several objects is read for each of them as if it were the only one selected, so "— - 5" takes 5
// from every object's own number (typed_row). An object that cannot take the text refuses it for all of them. What a
// row knows beyond the value, the angles typed for a rotation and the hue of a grey, is kept for each object as well
// (inspector_memory).
//
// An Alt + left click on a row pins it (04b 3.16.5); on one component of a plain vector (editor UX round 2, item 14e)
// the row reports that component, found from the click's point with the vector field's own arrangement
// (kit::arrange_vector), so the caller pins it alone. Rotations, colour swatches, UV rects, matrices and transforms pin
// whole; a colour with an infinite or NaN channel, drawn as numbers with channel tags, pins by channel.

namespace conjure::editor::ui {

    namespace {
        using core::reflect::field_kind;

        /// <summary>
        /// The key of a drawer's field in its row's id scope.
        /// </summary>
        constexpr std::string_view VALUE_KEY = "value";

        /// <summary>
        /// What a drag moves a float field by per pixel without a step attribute.
        /// </summary>
        constexpr f64 FLOAT_SPEED = 0.05;

        /// <summary>
        /// What an integer field drags by per pixel without a step attribute.
        /// </summary>
        constexpr f64 PROPERTY_DRAWER_INTEGER_SPEED = 1.0;

        /// <summary>
        /// What an angle drags by per pixel, in degrees: a rotation's Euler angles, and a float field with a unit and
        /// no step attribute.
        /// </summary>
        constexpr f64 ANGLE_SPEED = 0.5;

        /// <summary>
        /// What a number of a quaternion drags by per pixel: it goes from -1 to 1.
        /// </summary>
        constexpr f64 QUATERNION_SPEED = 0.005;

        /// <summary>
        /// The placeholder of an empty reference (an entity, an asset).
        /// </summary>
        constexpr std::string_view NO_REFERENCE = "None";

        /// <summary>
        /// A JSON scalar as a document of its own.
        /// </summary>
        template <typename Value>
        [[nodiscard]] core::json::document scalar(Value value) {
            return core::json::document::from_value(core::json::object({{"v", value}}).root()["v"]);
        }

        /// <summary>
        /// How a float field's unit is shown: the factor from the stored value to the shown one and the unit its number
        /// field shows after the value (the degree sign, kit::ANGLE_UNIT, for an angle). Only F32 and F64 fields (and
        /// their array elements) take a unit, as validate_layout requires; any other field, a hand-built one included,
        /// is shown as a plain number.
        /// </summary>
        struct unit_display {
            f64 scale = 1.0;
            std::string_view unit = {};
            bool isAngle = false;
        };

        [[nodiscard]] unit_display unit_display_of(const property_draw_context &context) noexcept {
            if (context.field == nullptr || !core::reflect::is_float_kind(context.field->value_kind())) {
                return unit_display{};
            }
            switch (context.field->attributes.unit) {
                case core::reflect::field_unit::RADIANS:
                    return unit_display{180.0 / std::numbers::pi_v<f64>, kit::ANGLE_UNIT, true};
                case core::reflect::field_unit::DEGREES:
                    return unit_display{1.0, kit::ANGLE_UNIT, true};
                case core::reflect::field_unit::NONE:
                    break;
            }
            return unit_display{};
        }

        /// <summary>
        /// Value per pixel of a drag, in the shown unit: the field's step converted from the stored unit, or a default
        /// ('fallback'; ANGLE_SPEED for an angle).
        /// </summary>
        [[nodiscard]] f64 drag_speed(const property_draw_context &context, f64 fallback) noexcept {
            const unit_display display = unit_display_of(context);
            if (context.field != nullptr && context.field->attributes.step > 0.0) {
                return context.field->attributes.step * display.scale;
            }
            return display.isAngle ? ANGLE_SPEED : fallback;
        }

        [[nodiscard]] std::optional<f64> minimum_of(const property_draw_context &context) noexcept {
            if (context.range.has_value()) {
                return context.range->minimum;
            }
            return context.field != nullptr ? context.field->attributes.min : std::nullopt;
        }

        [[nodiscard]] std::optional<f64> maximum_of(const property_draw_context &context) noexcept {
            if (context.range.has_value()) {
                return context.range->maximum;
            }
            return context.field != nullptr ? context.field->attributes.max : std::nullopt;
        }

        /// <summary>
        /// Where value line 'index' of the drawer's row lies; nullopt without a row (the field goes at the layout
        /// position, or where the layout host puts it).
        /// </summary>
        [[nodiscard]] std::optional<kit::rect> line_of(const property_draw_context &context, u32 index) {
            if (context.row == nullptr) {
                return std::nullopt;
            }
            return context.row->line(index);
        }

        /// <summary>
        /// A double converted to an integer type without undefined behaviour: NaN becomes zero and values outside
        /// the type saturate. The type's limits convert to doubles exactly (powers of two), so the comparisons are
        /// exact at the edges.
        /// </summary>
        template <typename Integer>
        [[nodiscard]] Integer saturate_to(f64 value) noexcept {
            if (std::isnan(value)) {
                return Integer{0};
            }
            if (value <= static_cast<f64>(std::numeric_limits<Integer>::lowest())) {
                return std::numeric_limits<Integer>::lowest();
            }
            if (value >= static_cast<f64>(std::numeric_limits<Integer>::max())) {
                return std::numeric_limits<Integer>::max();
            }
            return static_cast<Integer>(value);
        }

        constexpr std::string_view POSITIVE_INFINITY_TEXT = "inf";
        constexpr std::string_view NEGATIVE_INFINITY_TEXT = "-inf";
        // Allow a rotation written by the drawer to round on its way back. A freshly read rotation
        // needs no such allowance: even a very small external change can be intentional.
        constexpr f32 EULER_CACHE_TOLERANCE = 1.0e-5f;

        /// <summary>
        /// The value of a float in reflection JSON: a number, "inf", "-inf" or null (NaN). 'fallback' for anything
        /// else, a missing value included.
        /// </summary>
        [[nodiscard]] f64 read_float(const core::json::value &source, f64 fallback) noexcept {
            if (source.is_string()) {
                const std::string_view text = source.as_string();
                if (text == POSITIVE_INFINITY_TEXT) {
                    return std::numeric_limits<f64>::infinity();
                }
                if (text == NEGATIVE_INFINITY_TEXT) {
                    return -std::numeric_limits<f64>::infinity();
                }
                return fallback;
            }
            if (source.is_valid() && source.is_null()) {
                return std::numeric_limits<f64>::quiet_NaN();
            }
            return source.as_f64(fallback);
        }

        // Match the number field's rounding at the top of the single range. Both a JSON number and a
        // conversion to degrees can exceed it. Never cast a finite value outside that range.
        [[nodiscard]] f32 single_for_field(f64 value) noexcept {
            constexpr f64 SINGLE_OVERFLOW = 0x1.ffffffp127;     // Half a step above the largest finite single.
            const f64 magnitude = std::abs(value);
            if (magnitude > static_cast<f64>(std::numeric_limits<f32>::max())) {
                const f32 rounded = magnitude < SINGLE_OVERFLOW ?
                  std::numeric_limits<f32>::max() : std::numeric_limits<f32>::infinity();
                return value > 0.0 ? rounded : -rounded;
            }
            return static_cast<f32>(value);
        }

        /// <summary>
        /// True when an edit moved a float: NaN-aware, so a NaN left as it was is no edit and a number typed over one
        /// is.
        /// </summary>
        template <typename Float>
        [[nodiscard]] bool float_moved(Float before, Float after) noexcept {
            if (std::isnan(before) && std::isnan(after)) {
                return false;
            }
            return before != after;
        }

        /// <summary>
        /// Notes the hue and saturation the row shows of the last selected object now, before an edit is worked out
        /// over it. During Play the row follows that object every frame, and the memories only when the values are
        /// compared again. Its angles need no such note: the edit has them (property_edit::primary).
        /// </summary>
        void remember_shown(const property_edit &edit) {
            inspector_values &selection = *edit.selection;
            const auto found = selection.memories.find(edit.pointer);
            if (edit.form == property_edit::representation::HSV && found != selection.memories.end()) {
                inspector_memory &memory = found->second[selection.primary];
                memory.hue = edit.hsv.h;
                memory.saturation = edit.hsv.s;
            }
        }

        /// <summary>
        /// Edits an object's value, or the member of its transform the edit is in, which leaves the others alone.
        /// </summary>
        template <typename Edit>
        [[nodiscard]] bool edit_part(core::json::document &target, std::string_view member, const Edit &edit) {
            if (member.empty()) {
                return edit(target);
            }
            core::json::document part = core::json::document::from_value(target.root()[member]);
            if (!edit(part)) {
                return false;
            }
            target.set(member, part);
            return true;
        }

        /// <summary>
        /// Reads what is typed in a row for each selected object while the row's fields are drawn. 'Read' takes the
        /// edit as the row showed it, the text, one object's value and what its row remembers: it writes the value the
        /// text gives that object, or returns false when the object cannot take it. Without an edit (one object
        /// selected) it does nothing: the field's own result stands. Nothing is allocated until a text is committed.
        /// </summary>
        template <typename Read>
        class typed_row final : public kit::typed_text_reader {
            private:
                property_edit *mEdit = nullptr;
                Read mRead;

            public:
                typed_row(property_edit *edit, Read read) : mEdit(edit), mRead(std::move(read)) {
                    if (mEdit != nullptr) {
                        kit::require_kit().edits().read_typed(this);
                    }
                }

                ~typed_row() override {
                    if (mEdit != nullptr) {
                        kit::require_kit().edits().read_typed(nullptr);
                    }
                }

                typed_row(const typed_row &) = delete;
                typed_row &operator=(const typed_row &) = delete;
                typed_row(typed_row &&) = delete;
                typed_row &operator=(typed_row &&) = delete;

            public:
                /// <summary>
                /// Tries the text on every object first, so that one of them can refuse it before anything is written.
                /// The reading is kept for the write, which works on the objects' values at that moment.
                /// </summary>
                [[nodiscard]] bool read(const kit::typed_text &typed) override {
                    std::function<bool(core::json::document &, inspector_memory &)> reading =
                      [reader = mRead, state = *mEdit, text = std::string(typed.text), part = typed.part,
                        picker = typed.picker](core::json::document &target, inspector_memory &memory) {
                        return edit_part(target, state.member, [&](core::json::document &value) {
                            return reader(state, kit::typed_text{text, part, picker}, value, memory);
                        });
                    };
                    const inspector_values *selection = mEdit->selection;
                    if (selection == nullptr) {
                        return false;
                    }
                    remember_shown(*mEdit);
                    for (usize index = 0; index < selection->samples.size(); ++index) {
                        const core::json::value stored = selection->stored(index, mEdit->pointer);
                        if (!stored.is_valid()) {
                            return false;
                        }
                        core::json::document target = core::json::document::from_value(stored);
                        inspector_memory memory = selection->memory(mEdit->pointer, index);
                        if (!reading(target, memory)) {
                            return false;
                        }
                    }
                    mEdit->typed = std::move(reading);
                    return true;
                }
        };

        bool draw_bool(const property_draw_context &context, core::json::document &value) {
            const bool current = value.root().as_bool(false);
            kit::checkbox_props props = {};
            props.checked = current;
            props.partly = context.edit != nullptr && context.edit->differs;
            props.name = context.label;
            props.marks = context.marks;
            // A read-only checkbox (its row's READ_ONLY mark) never presses.
            if (!kit::checkbox(VALUE_KEY, props, line_of(context, 0))) {
                return false;
            }
            value = scalar(props.partly || !current);
            return true;
        }

        /// <summary>
        /// The limits an integer field of the type range [typeMin, typeMax] keeps to: each bound attribute on its own,
        /// clamped to the type; an inverted pair is no limit (the type's range).
        /// </summary>
        template <typename Integer>
        [[nodiscard]] std::pair<Integer, Integer> integer_limits(
          const property_draw_context &context,
          Integer typeMin,
          Integer typeMax
        ) noexcept {
            Integer lower = typeMin;
            Integer upper = typeMax;
            if (const std::optional<f64> minimum = minimum_of(context); minimum.has_value()) {
                lower = std::clamp(saturate_to<Integer>(*minimum), typeMin, typeMax);
            }
            if (const std::optional<f64> maximum = maximum_of(context); maximum.has_value()) {
                upper = std::clamp(saturate_to<Integer>(*maximum), typeMin, typeMax);
            }
            if (lower > upper) {
                return {typeMin, typeMax};
            }
            return {lower, upper};
        }

        /// <summary>
        /// Clamp edits to the storage type and its bounds. Reflected integers show a bounded value. A script
        /// can set a value outside its Inspector limits, so show that exact value until the maker edits it.
        /// </summary>
        template <typename Integer>
        bool draw_integer_as(
          const property_draw_context &context,
          core::json::document &value,
          Integer typeMin,
          Integer typeMax
        ) {
            const std::pair<Integer, Integer> limits = integer_limits<Integer>(context, typeMin, typeMax);
            const Integer lower = limits.first;
            const Integer upper = limits.second;
            const bool exact = context.range.has_value();
            const auto shown = [lower, upper, exact](const core::json::value &stored) {
                Integer number = Integer{0};
                if constexpr (std::is_signed_v<Integer>) {
                    number = stored.as_i64(0);
                } else {
                    number = stored.as_u64(0);
                }
                return exact ? number : std::clamp(number, lower, upper);
            };
            Integer current = shown(value.root());
            const Integer before = current;
            kit::number_field_props props = {};
            props.takeFocus = context.takeFocus;
            props.speed = drag_speed(context, PROPERTY_DRAWER_INTEGER_SPEED);
            props.minimum = static_cast<f64>(lower);
            props.maximum = static_cast<f64>(upper);
            props.marks = context.marks;
            props.track = context.range.has_value();
            typed_row typing(
              context.edit,
              [shown, props, lower, upper](
                const property_edit &,
                const kit::typed_text &typed,
                core::json::document &target,
                inspector_memory &
              ) {
                const Integer own = shown(target.root());
                const std::optional<Integer> number = kit::detail::typed_number(typed.text, own, props);
                if (!number.has_value()) {
                    return false;
                }
                if (*number != own) {
                    target = scalar(std::clamp(*number, lower, upper));
                }
                return true;
            });
            const auto edit = kit::number_field(VALUE_KEY, current, props, line_of(context, 0));
            if (context.edit != nullptr) {
                context.edit->record(edit);
            }
            if (current != before && !(edit.cancelled && context.range.has_value())) {
                current = std::clamp(current, lower, upper);
            }
            if (current == before) {
                return false;
            }
            value = scalar(current);
            return true;
        }

        /// <summary>
        /// A signed field of storage type Field, edited as i64 within Field's range.
        /// </summary>
        template <typename Field>
        bool draw_signed(const property_draw_context &context, core::json::document &value) {
            return draw_integer_as<i64>(
              context,
              value,
              static_cast<i64>(std::numeric_limits<Field>::min()),
              static_cast<i64>(std::numeric_limits<Field>::max())
            );
        }

        /// <summary>
        /// An unsigned field of storage type Field, edited as u64 within Field's range.
        /// </summary>
        template <typename Field>
        bool draw_unsigned(const property_draw_context &context, core::json::document &value) {
            return draw_integer_as<u64>(context, value, u64{0}, static_cast<u64>(std::numeric_limits<Field>::max()));
        }

        /// <summary>
        /// A float field: a number field over f32 (shortest single text) or f64, each bound attribute applying on its
        /// own (an inverted pair is open). An infinity or NaN it holds shows as inf, -inf or nan and stays until a
        /// number is typed or dragged over it; a non-finite value typed is not written.
        /// </summary>
        bool draw_number(const property_draw_context &context, core::json::document &value, bool singlePrecision) {
            // Each bound applies on its own; a missing or inverted one is open. The bounds and the value are in the
            // stored unit; the field works on them in the shown unit (degrees for a RADIANS field).
            f64 lower = minimum_of(context).value_or(-std::numeric_limits<f64>::infinity());
            f64 upper = maximum_of(context).value_or(std::numeric_limits<f64>::infinity());
            if (lower > upper) {
                lower = -std::numeric_limits<f64>::infinity();
                upper = std::numeric_limits<f64>::infinity();
            }
            const unit_display display = unit_display_of(context);
            kit::number_field_props props = {};
            props.takeFocus = context.takeFocus;
            props.speed = drag_speed(context, FLOAT_SPEED);
            props.minimum = lower * display.scale;
            props.maximum = upper * display.scale;
            if (context.range.has_value() && upper > lower) {
                // Keep the normal step for broad ranges. A narrow one needs precision during the drag
                // without limiting the digits in the separately editable text.
                const f64 step = props.maximum / 200.0 - props.minimum / 200.0;
                if (step > 0.0 && step < props.speed) {
                    props.speed = step;
                    props.dragDecimals = 1 + static_cast<i32>(std::ceil(-std::log10(step)));
                }
                // A very broad one needs a step that a single's largest values do not swallow.
                constexpr f64 MOST_SPEED = 1e30;
                props.speed = std::max(props.speed, std::min(step / 500.0, MOST_SPEED));
            }
            props.marks = context.marks;
            props.unit = display.unit.empty() ? context.numberUnit : display.unit;
            props.track = context.range.has_value();
            const f64 scale = display.scale;
            const auto shown_number = [scale, singlePrecision](const core::json::value &source) {
                // The short decimal and the old widened spelling must give the same angle before scaling.
                const f64 number = read_float(source, 0.0);
                const f64 stored = singlePrecision ? static_cast<f64>(single_for_field(number)) : number;
                return stored * scale;
            };
            typed_row typing(
              context.edit,
              [shown_number, props, scale, lower, upper, singlePrecision](
                const property_edit &,
                const kit::typed_text &typed,
                core::json::document &target,
                inspector_memory &
              ) {
                f64 own = shown_number(target.root());
                std::optional<f64> number = {};
                if (singlePrecision) {
                    const f32 single = single_for_field(own);
                    own = static_cast<f64>(single);
                    number = kit::detail::typed_number(typed.text, single, props);
                } else {
                    number = kit::detail::typed_number(typed.text, own, props);
                }
                if (!number.has_value() || !std::isfinite(*number)) {
                    return false;
                }
                if (float_moved(own, *number)) {
                    target = scalar(std::clamp(*number / scale, lower, upper));
                }
                return true;
            });
            const f64 shown = shown_number(value.root());
            f64 before = shown;
            f64 edited = shown;
            kit::edit_result edit = {};
            if (singlePrecision) {
                f32 single = single_for_field(shown);
                before = static_cast<f64>(single);
                edit = kit::number_field(VALUE_KEY, single, props, line_of(context, 0));
                edited = static_cast<f64>(single);
            } else {
                edit = kit::number_field(VALUE_KEY, edited, props, line_of(context, 0));
            }
            if (context.edit != nullptr) {
                // Refused input must leave every object's own number intact.
                if (!std::isfinite(edited)) {
                    edit = {.cancelled = true, .refused = true};
                }
                context.edit->record(edit);
            }
            if (!std::isfinite(edited) || !float_moved(before, edited)) {
                return false;
            }
            // Escape restores even an out-of-range value supplied by script. Otherwise clamp again in the stored
            // unit so that rounding through the shown unit cannot leave the authored range.
            const f64 numberInUnits = edited / display.scale;
            value = scalar(edit.cancelled && context.range.has_value() ?
              numberInUnits : std::clamp(numberInUnits, lower, upper));
            return true;
        }

        bool draw_string(const property_draw_context &context, core::json::document &value) {
            std::string current = std::string(value.root().as_string(""));
            kit::text_field_props props = {};
            props.marks = context.marks;
            props.takeFocus = context.takeFocus;
            // The value changes only on a commit (Enter, a click elsewhere); the same text is no commit.
            if (!kit::text_field(VALUE_KEY, current, props, line_of(context, 0)).committed) {
                return false;
            }
            value = scalar(std::string_view(current));
            return true;
        }

        /// <summary>
        /// A name stored as its id. No name is an empty field, not the hash of the null id, and an emptied field stores
        /// the null id again, not the id of an empty name.
        /// </summary>
        bool draw_name(const property_draw_context &context, core::json::document &value) {
            const std::string none = core::string_id::null().to_string();
            if (value.root().as_string("") == none) {
                value = scalar(std::string_view());
            }
            const bool changed = draw_string(context, value);
            if (value.root().as_string("").empty()) {
                value = scalar(std::string_view(none));
            }
            return changed;
        }

        /// <summary>
        /// A guid typed into a field: "" for an empty text, its canonical form for one that parses, nullopt for one
        /// that does not (nothing is written).
        /// </summary>
        [[nodiscard]] std::optional<std::string> typed_guid(std::string_view text) {
            if (text.empty()) {
                return std::string();
            }
            const std::optional<core::uuid> parsed = core::uuid::parse(text);
            if (!parsed.has_value()) {
                return std::nullopt;
            }
            return parsed->to_string();
        }

        /// <summary>
        /// INVALID for a guid text that is neither empty nor a guid.
        /// </summary>
        [[nodiscard]] kit::field_mark_flags guid_marks(std::string_view text) {
            const bool invalid = !text.empty() && !core::uuid::parse(text).has_value();
            return invalid ? kit::field_mark_flags::INVALID : kit::field_mark_flags::NONE;
        }

        bool draw_uuid(const property_draw_context &context, core::json::document &value) {
            std::string current = std::string(value.root().as_string(""));
            kit::text_field_props props = {};
            props.role = kit::type_role::MONO;
            props.marks = context.marks | guid_marks(current);
            if (!kit::text_field(VALUE_KEY, current, props, line_of(context, 0)).committed) {
                return false;
            }
            const std::optional<std::string> guid = typed_guid(current);
            if (!guid.has_value()) {
                return false;
            }
            // ECS stores an unbound asset as null. A script's serialised field stays a string.
            value = context.field != nullptr && guid->empty() ? scalar(nullptr) : scalar(std::string_view(*guid));
            return true;
        }

        /// <summary>
        /// Why an asset of the type 'dragged' does not go into the field labelled 'label', which takes 'wanted', in
        /// one short line: "Clip takes a sound file".
        /// </summary>
        [[nodiscard]] std::string refused_asset(
          std::string_view label,
          std::string_view wanted,
          std::string_view dragged
        ) {
            struct taken_asset {
                std::string_view type = {};
                std::string_view words = {};
            };
            constexpr std::array<taken_asset, 10> TAKEN = {{
                {"conjure.audio.clip", "a sound file"},
                {"conjure.renderer.texture", "an image file"},
                {"conjure.renderer.material", "a material"},
                {"conjure.renderer.mesh", "one mesh"},
                {"conjure.renderer.environment", "an environment image"},
                {"conjure.physics.collision_mesh", "a collision mesh"},
                {"conjure.scene.prefab", "a prefab"},
                {"conjure.scene.scene", "a scene"},
                {"conjure.text.font", "a font"},
                {"conjure.ui.document", "a UI document"},
            }};
            // What looks like the right file is named as well: a model holds meshes, and the other two pairs share a
            // word or a kind of file.
            struct mistaken_asset {
                std::string_view wanted = {};
                std::string_view dragged = {};
                std::string_view words = {};
            };
            constexpr std::array<mistaken_asset, 3> MISTAKEN = {{
                {"conjure.renderer.mesh", "conjure.renderer.model", "one mesh, not a whole model"},
                {"conjure.renderer.mesh", "conjure.physics.collision_mesh", "one mesh, not a collision mesh"},
                {"conjure.renderer.texture", "conjure.renderer.environment", "a picture, not an environment image"},
            }};
            for (const mistaken_asset &known : MISTAKEN) {
                if (known.wanted == wanted && known.dragged == dragged) {
                    return std::format("{} takes {}", label, known.words);
                }
            }
            for (const taken_asset &known : TAKEN) {
                if (known.type == wanted) {
                    return std::format("{} takes {}", label, known.words);
                }
            }
            return std::format("{} takes assets of the type {}", label, display::asset_type_title(wanted));
        }

        constexpr std::string_view MESH_TYPE = "conjure.renderer.mesh";
        constexpr std::string_view MODEL_TYPE = "conjure.renderer.model";

        // Why a mesh slot takes no model that holds no mesh, also one whose import failed.
        constexpr std::string_view NO_MESH_FOUND = "No mesh was found in this model";

        // The key of the list of a dropped model's meshes, in its slot's row.
        constexpr std::string_view PARTS_LIST_KEY = "asset_parts";

        /// <summary>
        /// The list of the meshes of the model dropped on this slot, at the pointer while it is open; the guid of the
        /// one chosen this frame.
        /// </summary>
        [[nodiscard]] std::optional<std::string> chosen_part(asset_part_source &source, std::string_view type) {
            if (!kit::is_popup_open(PARTS_LIST_KEY)) {
                return std::nullopt;
            }
            const std::span<const asset_part> parts = source.find(source.listed, type);
            const std::string_view icon = look_of_asset(type).icon;
            std::vector<kit::list_row> rows = {};
            rows.reserve(parts.size());
            for (const asset_part &part : parts) {
                rows.push_back({.text = part.name, .icon = icon});
            }
            const kit::popup_list_props props = {.anchor = kit::rect{source.at, source.at}, .empty = NO_MESH_FOUND};
            const std::optional<usize> chosen = kit::popup_list(PARTS_LIST_KEY, rows, props);
            return chosen.has_value() ? std::optional(parts[*chosen].guid) : std::nullopt;
        }

        // The tooltip of an asset slot whose asset is missing (asset_kind::missing).
        constexpr std::string_view MISSING_ASSET_HINT =
          "The file of this asset is gone or was replaced. Choose the asset again.";

        /// <summary>
        /// The kind of the asset 'value' refers to; nullopt for no asset, a text that is no guid, or a caller that
        /// knows no kinds.
        /// </summary>
        [[nodiscard]] std::optional<asset_kind> kind_of_value(
          const property_draw_context &context,
          const core::json::document &value
        ) {
            const std::string_view stored = value.root().as_string("");
            const std::optional<core::uuid> guid = core::uuid::parse(stored);
            const bool known = context.assetKind != nullptr && *context.assetKind;
            return known && guid.has_value() && !guid->is_null() ? std::optional((*context.assetKind)(stored)) :
              std::nullopt;
        }

        /// <summary>
        /// An asset reference: an asset slot of its guid, which shows the asset's name instead at rest when the caller
        /// names assets (property_draw_context::assetName) and knows this one (editor UX round 2, item 13: internal
        /// ids follow the guid, shown in Advanced; the slot's display); an edit starts from the guid and writes the
        /// guid typed. A text that is no guid is marked invalid and shown as it is. The slot's icon is the asset's
        /// kind, or the kind an empty one takes; an asset of the field's type dropped on it becomes the value, and
        /// another says why not while it is over the slot (property_draw_context::assetKind). A model dropped on a mesh
        /// slot gives it its mesh, or opens a list of its meshes at the pointer; until one is chosen the value stays
        /// (assetParts). An asset whose file is gone or was replaced shows the problem icon and its name in the warning
        /// colour (draw_row says why).
        /// </summary>
        bool draw_asset(const property_draw_context &context, core::json::document &value) {
            const std::string stored = std::string(value.root().as_string(""));
            const bool mixed = context.edit != nullptr && context.edit->differs;
            std::string current = mixed ? std::string() : stored;
            asset_picker *picker = context.assetParts != nullptr ? context.assetParts->picker : nullptr;
            auto bounds = line_of(context, 0);
            if (picker && context.assetType == asset_picker::TEXTURE && bounds) {
                bounds->max = context.row->line(1).max;
            }
            const bool named = !mixed && !stored.empty() && context.assetName != nullptr && *context.assetName &&
              core::uuid::parse(stored).has_value();
            std::optional<std::string> name = std::nullopt;
            if (named) {
                name = (*context.assetName)(stored);
            }
            kit::asset_slot_props props = {};
            props.display = name.has_value() ? std::string_view(*name) : std::string_view();
            props.placeholder = NO_REFERENCE;
            props.marks = context.marks | guid_marks(current);
            const bool kinds = context.assetKind != nullptr && *context.assetKind;
            if (!context.assetType.empty()) {
                props.icon = look_of_asset(context.assetType).icon;
            }
            if (const auto held = kind_of_value(context, value); !mixed && held.has_value()) {
                props.icon = held->icon;
                props.missing = held->missing;
            }
            const std::optional<std::string_view> dragged = kinds ? kit::dragged_tile() : std::nullopt;
            std::string refusal = "";
            std::span<const asset_part> parts = {};
            bool holder = false;
            if (dragged.has_value()) {
                const asset_kind kind = (*context.assetKind)(*dragged);
                holder = context.assetParts != nullptr && context.assetParts->find && kind.type == MODEL_TYPE &&
                  context.assetType == MESH_TYPE;
                if (holder) {
                    parts = context.assetParts->find(*dragged, context.assetType);
                }
                props.takesDrop = context.assetType.empty() || kind.type == context.assetType || !parts.empty();
                if (kind.missing && !context.listLabel.empty()) {
                    props.takesDrop = false;
                    props.refusal = "This asset is missing.";
                } else if (holder) {
                    props.refusal = NO_MESH_FOUND;
                } else if (!props.takesDrop) {
                    // An element of a list is refused in the list's name.
                    const std::string &label = context.listLabel.empty() ? context.label : context.listLabel;
                    refusal = refused_asset(label, context.assetType, kind.type);
                    props.refusal = refusal;
                }
            }
            // Keep the picker layout in a locked Inspector without giving the document a live picker.
            if (context.assetParts && context.assetParts->showLockedPicker && kit::is_disabled()) {
                kit::asset_slot_actions locked = {};
                const auto id = core::uuid::parse(current);
                locked.assigned = id ? !id->is_null() : !current.empty();
                locked.keepButtons = true;
                props.actions = &locked;
                (void) kit::asset_slot(VALUE_KEY, current, props, bounds);
                return false;
            }
            const bool committed = picker != nullptr ?
              picker->draw(VALUE_KEY, current, props, bounds, {.type = context.assetType}) !=
                asset_picker::change::NONE :
              kit::asset_slot(VALUE_KEY, current, props, bounds).committed;
            if (context.assetParts != nullptr && context.assetType == MESH_TYPE) {
                if (committed && holder && current == *dragged) {
                    if (parts.size() > 1) {
                        context.assetParts->listed.assign(*dragged);
                        context.assetParts->at = kit::mouse_position().value_or(math::vec2(0.0f));
                        kit::open_popup(PARTS_LIST_KEY);
                        return false;
                    }
                    current = parts.front().guid;
                } else if (const std::optional<std::string> part = chosen_part(*context.assetParts, MESH_TYPE)) {
                    current = *part;
                } else if (!committed) {
                    return false;
                }
                if (!mixed && current == stored) {
                    return false;
                }
            } else if (!committed) {
                return false;
            }
            const std::optional<std::string> guid = typed_guid(current);
            if (!guid.has_value()) {
                return false;
            }
            // As in draw_uuid: an unbound asset is null in the ECS and "" in a script's field.
            value = context.field != nullptr && guid->empty() ? scalar(nullptr) : scalar(std::string_view(*guid));
            return true;
        }

        // Add takes the same typed assets as a row. A model with several meshes still needs a choice.
        [[nodiscard]] std::optional<std::string> list_asset_drop(
          const kit::property_group &group,
          const property_draw_context &context
        ) {
            if (context.assetKind == nullptr || !*context.assetKind) {
                return std::nullopt;
            }
            const bool mesh = context.assetType == MESH_TYPE && context.assetParts != nullptr &&
              context.assetParts->find;
            const auto dragged = kit::dragged_tile();
            if (!dragged || !group.over_add()) {
                return mesh ? chosen_part(*context.assetParts, MESH_TYPE) : std::nullopt;
            }
            const asset_kind kind = (*context.assetKind)(*dragged);
            if (kind.missing || !core::uuid::parse(*dragged).has_value()) {
                kit::require_kit().refuse_drag("This asset is missing.");
                return std::nullopt;
            }
            const bool model = mesh && kind.type == MODEL_TYPE;
            if (!model && !context.assetType.empty() && context.assetType != kind.type) {
                kit::require_kit().refuse_drag(refused_asset(context.label, context.assetType, kind.type));
                return std::nullopt;
            }
            const auto parts = model ? context.assetParts->find(*dragged, MESH_TYPE) : std::span<const asset_part>();
            if (model && parts.empty()) {
                kit::require_kit().refuse_drag(NO_MESH_FOUND);
                return std::nullopt;
            }
            if (!group.take_add_drop()) {
                return std::nullopt;
            }
            if (parts.size() > 1) {
                context.assetParts->listed.assign(*dragged);
                context.assetParts->at = kit::mouse_position().value_or(math::vec2(0.0f));
                kit::open_popup(PARTS_LIST_KEY);
                return std::nullopt;
            }
            return model ? parts.front().guid : std::string(*dragged);
        }

        [[nodiscard]] std::optional<object_choice> dropped_object(object_source *source, const kit::rect &area) {
            if (source == nullptr || !source->resolve || source->tree == 0) {
                return std::nullopt;
            }
            const auto key = kit::drop_tree_row(source->tree, area);
            return key ? source->resolve(*key, {}) : std::nullopt;
        }

        /// <summary>
        /// A scene change, a Play transition, or an edit cancels an open picker. The dropdown itself
        /// keeps its row id so finishing a text edit on mouse down still delivers the release.
        /// </summary>
        struct object_popup_ids {
            kit::id_scope scene;
            kit::id_scope play;
            kit::id_scope revision;

            explicit object_popup_ids(const object_source *source) :
                scene(source != nullptr ? source->scene : 0),
                play(source != nullptr ? source->play : 0),
                revision(source != nullptr ? source->revision : 0) {
            }
        };

        void open_object_list(object_source &source) {
            source.rows.clear();
            source.offered.clear();
            if (source.list) {
                source.offered = source.list();
            }
            source.rows.reserve(source.offered.size() + 1);
            source.rows.push_back({.text = NO_REFERENCE});
            for (const auto &item : source.offered) {
                source.rows.push_back({.text = item.name, .detail = item.parent, .icon = item.icon});
            }
        }

        [[nodiscard]] bool object_list(
          object_source *source,
          const std::optional<kit::rect> &area,
          bool packed,
          core::json::document &value
        ) {
            const kit::list_row none = {.text = NO_REFERENCE};
            std::span<const kit::list_row> rows(&none, 1);
            kit::popup_list_props list = {.anchor = area};
            if (source != nullptr) {
                list.search = &source->search;
                list.keepFirst = true;
                rows = source->rows;
            }
            const auto index = kit::popup_list("objects", rows, list);
            if (!index) {
                return false;
            }
            if (*index == 0) {
                value = packed ? scalar(u64{0}) : scalar(nullptr);
                return true;
            }
            if (source == nullptr || !source->resolve || *index > source->offered.size()) {
                return false;
            }
            const auto &chosen = source->offered[*index - 1];
            const auto current = source->resolve(chosen.handle, chosen.guid);
            if (!current) {
                return false;
            }
            value = packed ? scalar(current->handle) : scalar(std::string_view(current->guid));
            return true;
        }

        struct object_label {
            bool empty = false;
            std::optional<object_choice> target = {};

            [[nodiscard]] std::string_view title() const {
                if (!target) {
                    return empty ? NO_REFERENCE : "Missing Object";
                }
                return target->name.empty() ? "Unnamed" : std::string_view(target->name);
            }

            [[nodiscard]] std::string_view icon() const {
                if (!target) {
                    return {};
                }
                return target->icon.empty() ? "component.transform" : target->icon;
            }
        };

        [[nodiscard]] object_label describe_object(
          const property_draw_context &context, const core::json::value &item
        ) {
            const u64 handle = item.as_u64();
            const auto guid = item.as_string();
            object_label label = {};
            label.empty = !context.missingObject && (item.is_number() ? handle == 0 : guid.empty());
            if (!label.empty && context.objects != nullptr && context.objects->resolve) {
                label.target = context.objects->resolve(handle, guid);
            } else if (!label.empty && context.entityName != nullptr && *context.entityName) {
                if (const auto name = (*context.entityName)(guid)) {
                    label.target = object_choice{.name = *name};
                }
            }
            return label;
        }

        bool draw_entity(const property_draw_context &context, core::json::document &value) {
            object_source *source = context.objects;
            const bool packed = value.root().is_number();
            const auto label = describe_object(context, value.root());
            const auto &target = label.target;
            const auto area = line_of(context, 0);
            const bool mixed = context.edit != nullptr && context.edit->differs;
            kit::asset_slot_actions actions = {
              .object = true, .revealName = !mixed && target.has_value(), .assigned = mixed || !label.empty,
            };
            kit::asset_slot_props props = {.placeholder = NO_REFERENCE, .marks = context.marks, .actions = &actions};
            if (!mixed && !label.empty) {
                props.display = label.title();
                props.icon = label.icon();
                if (!target) {
                    props.marks |= kit::field_mark_flags::INVALID;
                }
            }
            if (context.readOnly) {
                props.marks |= kit::field_mark_flags::READ_ONLY;
            }
            {
                const object_popup_ids ids(source);
                actions.open = kit::is_popup_open("objects");
            }
            std::string reference = {};
            const auto edit = kit::asset_slot(VALUE_KEY, reference, props, area);
            if (actions.reveal && target && source != nullptr) {
                source->reveal = target->guid;
                return false;
            }
            if (context.readOnly || kit::is_disabled()) {
                return false;
            }
            if (edit.committed) {
                value = packed ? scalar(u64{0}) : scalar(nullptr);
                return true;
            }
            if (actions.pick || actions.open) {
                const object_popup_ids ids(source);
                if (actions.pick) {
                    if (source != nullptr) {
                        open_object_list(*source);
                    }
                    kit::open_popup("objects");
                }
                return object_list(source, area, packed, value);
            }
            if (area) {
                if (const auto dropped = dropped_object(source, *area)) {
                    value = packed ? scalar(dropped->handle) : scalar(std::string_view(dropped->guid));
                    return true;
                }
            }
            return false;
        }

        bool read_floats(const core::json::value &source, std::span<f32> out) {
            if (!source.is_array() || source.size() < out.size()) {
                return false;
            }
            for (usize index = 0; index < out.size(); ++index) {
                out[index] = single_for_field(read_float(source[index], 0.0));
            }
            return true;
        }

        /// <summary>
        /// The inverse of read_floats: a document cannot hold a non-finite number, so an infinity goes back as its
        /// string and a NaN as null.
        /// </summary>
        core::json::document floats_to_json(std::span<const f32> values) {
            core::json::document array = core::json::document::array();
            for (const f32 value : values) {
                if (std::isnan(value)) {
                    array.push_back(nullptr);
                } else if (std::isinf(value)) {
                    array.push_back(value > 0.0f ? POSITIVE_INFINITY_TEXT : NEGATIVE_INFINITY_TEXT);
                } else {
                    array.push_back(value);
                }
            }
            return array;
        }

        [[nodiscard]] bool all_finite(std::span<const f32> values) noexcept {
            return std::all_of(values.begin(), values.end(), [](f32 value) { return std::isfinite(value); });
        }

        /// <summary>
        /// What an edit of a row of floats may write. A component the field left non-finite goes back to what it
        /// was: either it was not touched (the infinity or NaN the value holds), or the user typed "inf" or "nan"
        /// or dragged a NaN, which adds nothing a field can use. Returns true when a component still differs from
        /// 'before'.
        /// </summary>
        [[nodiscard]] bool accept_float_edit(std::span<const f32> before, std::span<f32> after) noexcept {
            bool changed = false;
            for (usize index = 0; index < after.size(); ++index) {
                if (!std::isfinite(after[index])) {
                    after[index] = before[index];
                    continue;
                }
                // A NaN before compares unequal to the number typed over it, as it must.
                changed = changed || after[index] != before[index];
            }
            return changed;
        }

        /// <summary>
        /// True when a colour's channels may lie past 1 or below 0 (an HDR colour), which its swatch's picker then
        /// edits unclamped and without a hex: the field's limits say so (a max above 1 or a min below 0), or the value
        /// already lies outside 0 to 1, which a picker held to 0 to 1 would clamp at its first edit. Any other colour
        /// (a sprite's tint, a light's colour) is held to 0 to 1, with its hex.
        /// </summary>
        [[nodiscard]] bool allows_hdr(const property_draw_context &context, std::span<const f32> channels) noexcept {
            if (context.field != nullptr) {
                const core::reflect::field_attributes &limits = context.field->attributes;
                if ((limits.max.has_value() && *limits.max > 1.0) || (limits.min.has_value() && *limits.min < 0.0)) {
                    return true;
                }
            }
            return std::any_of(channels.begin(), channels.end(), [](f32 channel) {
                return channel < 0.0f || channel > 1.0f;
            });
        }

        /// <summary>
        /// Types a text into one channel of an object's colour, in the form its row shows (a picker's fields show red,
        /// green and blue in every form). 'hdr' is the field's own; a colour outside 0 to 1, or with a channel that is
        /// not finite, has no limits either, as in a row of its own. A grey counts with the hue its row remembers.
        /// </summary>
        [[nodiscard]] bool type_colour(
          const kit::typed_text &typed,
          std::string_view form,
          bool hdr,
          core::json::document &target,
          inspector_memory &memory
        ) {
            constexpr std::array<std::string_view, 4> PATHS = {"/0", "/1", "/2", "/3"};
            std::array<f32, 4> stored = {};
            const usize count = target.root().size();
            if (count < 3 || count > 4 || !read_floats(target.root(), std::span(stored).first(count))) {
                return false;
            }
            const std::array<f32, 4> before = stored;
            const std::span<f32> channels = std::span(stored).first(count);
            const bool outside = std::ranges::any_of(channels, [](f32 channel) {
                return !(channel >= 0.0f && channel <= 1.0f);
            });
            const std::string_view typedForm = typed.picker ? std::string_view() : form;
            kit::hsv_colour shown = kit::detail::as_hsv(channels, memory.hue, memory.saturation);
            if (!kit::detail::type_channel(typedForm, channels, typed.part, typed.text, hdr || outside, &shown)) {
                return false;
            }
            if (typedForm == "hsva") {
                memory.hue = shown.h;
                memory.saturation = shown.s;
            }
            for (usize index = 0; index < count; ++index) {
                if (!float_moved(before[index], stored[index])) {
                    continue;
                }
                if (!std::isfinite(stored[index]) || !target.set_pointer(PATHS[index], stored[index])) {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool type_axis(
          const property_edit &state,
          const kit::typed_text &typed,
          property_edit::representation form,
          std::string_view unit,
          core::json::document &target,
          inspector_memory &memory
        );

        /// <summary>
        /// A vector of floats in one field: a colour swatch for a colour of three or four finite channels (a VEC3 or
        /// VEC4 field whose name says colour; HDR only where allows_hdr), a vector field otherwise, with channel tags
        /// for a colour (one with an infinite or NaN channel has no swatch colour, so it is edited as numbers) and axis
        /// tags for the rest.
        /// </summary>
        bool draw_floats(
          const property_draw_context &context,
          std::span<f32> components,
          bool asColour,
          std::string_view key,
          const std::optional<kit::rect> &bounds
        ) {
            std::array<f32, 16> before = {};
            std::copy(components.begin(), components.end(), before.begin());
            kit::edit_result step = {};
            const bool colour = asColour && components.size() >= 3;
            const bool numbers = !colour || !all_finite(components);
            typed_row typing(
              context.edit,
              [colour, hdr = allows_hdr(context, {}), form = numbers ? std::string_view() : context.form](
                const property_edit &state,
                const kit::typed_text &typed,
                core::json::document &target,
                inspector_memory &memory
              ) {
                return colour ? type_colour(typed, form, hdr, target, memory) :
                  type_axis(state, typed, property_edit::representation::DIRECT, {}, target, memory);
            });
            if (!numbers) {
                kit::colour_field_props props = {};
                props.marks = context.marks;
                props.hdr = allows_hdr(context, components);
                if (context.edit != nullptr) {
                    context.edit->describe(props);
                    props.editedHsv = &context.edit->hsv;
                }
                bool picked = false;
                step = kit::detail::colour_row(
                  key, components, props, bounds, context.form, context.edit != nullptr ? &picked : nullptr
                );
                if (picked && context.edit != nullptr) {
                    auto &start = context.edit->pickerStart.emplace();
                    std::copy_n(before.begin(), components.size(), start.begin());
                }
            } else {
                kit::vector_field_props props = {};
                props.number.speed = drag_speed(context, FLOAT_SPEED);
                props.number.takeFocus = context.takeFocus;
                props.marks = context.marks;
                props.tags = asColour ? kit::vector_tags::CHANNELS : kit::vector_tags::AXES;
                // A component a pin keeps alone shows the persisted mark on its own field (item 14f); a colour edited
                // as numbers is pinned by channel as any plain vector is (item 14e).
                props.persisted = context.persistedComponents;
                if (context.edit != nullptr) {
                    context.edit->describe(props);
                }
                step = kit::vector_field(key, components, props, bounds);
            }
            if (context.edit != nullptr) {
                context.edit->record(step, components);
            }
            return accept_float_edit(std::span<const f32>(before.data(), components.size()), components);
        }

        template <usize Count>
        bool draw_vector(const property_draw_context &context, core::json::document &value, bool asColour) {
            std::array<f32, Count> components = {};
            (void) read_floats(value.root(), components);
            if (!draw_floats(context, components, asColour, VALUE_KEY, line_of(context, 0))) {
                return false;
            }
            value = floats_to_json(components);
            return true;
        }

        [[nodiscard]] bool looks_like_colour(const property_draw_context &context) noexcept {
            return context.field != nullptr && display::names_colour(context.field->name);
        }

        /// <summary>
        /// True for a VEC4 field whose name says it holds a UV rectangle ("uvRect", or a name ending in "UvRect"): the
        /// renderer stores one as its two corners (min u, min v, max u, max v; sprite_batch.h), never as a corner and
        /// a size.
        /// </summary>
        [[nodiscard]] bool looks_like_corner_rect(const property_draw_context &context) noexcept {
            if (context.field == nullptr) {
                return false;
            }
            const std::string_view name = context.field->name;
            return name == "uvRect" || name.ends_with("UvRect");
        }

        /// <summary>
        /// A rectangle stored as its two corners shown as its corner and size, X Y W H (kit::vector_tags::RECT,
        /// docs/design/04b_editor_widget_kit.md 3.16.12): X and Y the first corner, W and H the second less the first.
        /// An edit writes the corners back, the second the corner plus the size, so changing X or Y moves the
        /// rectangle and W or H resizes it. One with a corner, or a size, that is not finite has no corner and size to
        /// show and is edited as its four numbers with axis tags.
        /// </summary>
        bool draw_corner_rect(const property_draw_context &context, core::json::document &value) {
            std::array<f32, 4> corners = {};
            (void) read_floats(value.root(), corners);
            std::array<f32, 4> shown = {corners[0], corners[1], corners[2] - corners[0], corners[3] - corners[1]};
            if (!all_finite(corners) || !all_finite(shown)) {
                return draw_vector<4>(context, value, false);
            }
            const std::array<f32, 4> before = shown;
            kit::vector_field_props props = {};
            props.number.speed = drag_speed(context, FLOAT_SPEED);
            props.marks = context.marks;
            props.tags = kit::vector_tags::RECT;
            if (context.edit != nullptr) {
                context.edit->describe(props);
            }
            typed_row typing(
              context.edit,
              [](
                const property_edit &state,
                const kit::typed_text &typed,
                core::json::document &target,
                inspector_memory &memory
              ) {
                return type_axis(state, typed, property_edit::representation::CORNERS, {}, target, memory);
            });
            const auto step = kit::vector_field(VALUE_KEY, shown, props, line_of(context, 0));
            if (context.edit != nullptr) {
                context.edit->record(step, shown);
            }
            if (!accept_float_edit(before, shown)) {
                return false;
            }
            corners = {shown[0], shown[1], shown[0] + shown[2], shown[1] + shown[3]};
            value = floats_to_json(corners);
            return true;
        }

        /// <summary>
        /// The state keys of the Euler angles a rotation field shows, in its id scope: the degrees and the quaternion
        /// they produced, so the angles are derived from the quaternion only when it changed elsewhere (an Euler
        /// decomposition folds yaw past 90 degrees into (180, 180 - yaw, 180)).
        /// </summary>
        constexpr std::array<std::string_view, 3> EULER_DEGREE_KEYS = {"euler.x", "euler.y", "euler.z"};
        constexpr std::array<std::string_view, 3> EULER_VALUE_KEYS = {"euler.vx", "euler.vy", "euler.vz"};
        constexpr std::array<std::string_view, 4> EULER_QUATERNION_KEYS = {
          "euler.qx", "euler.qy", "euler.qz", "euler.qw",
        };
        constexpr std::string_view EULER_VALID_KEY = "euler.valid";
        constexpr std::string_view EULER_EDITED_KEY = "euler.edited";

        void store_euler(
          const std::array<f32, 3> &degrees,
          const std::array<f32, 3> &values,
          const math::quat &rotation,
          bool edited
        ) {
            for (usize axis = 0; axis < degrees.size(); ++axis) {
                kit::store_f32(EULER_DEGREE_KEYS[axis], degrees[axis]);
                kit::store_f32(EULER_VALUE_KEYS[axis], values[axis]);
            }
            kit::store_f32(EULER_QUATERNION_KEYS[0], rotation.x);
            kit::store_f32(EULER_QUATERNION_KEYS[1], rotation.y);
            kit::store_f32(EULER_QUATERNION_KEYS[2], rotation.z);
            kit::store_f32(EULER_QUATERNION_KEYS[3], rotation.w);
            kit::store_bool(EULER_VALID_KEY, true);
            kit::store_bool(EULER_EDITED_KEY, edited);
        }

        /// <summary>
        /// The angles and the rotation store_euler kept last in the current id scope.
        /// </summary>
        [[nodiscard]] inspector_memory stored_euler() {
            inspector_memory memory = {};
            memory.rotation = math::quat(
              kit::stored_f32(EULER_QUATERNION_KEYS[3], 1.0f),
              kit::stored_f32(EULER_QUATERNION_KEYS[0]),
              kit::stored_f32(EULER_QUATERNION_KEYS[1]),
              kit::stored_f32(EULER_QUATERNION_KEYS[2])
            );
            for (usize axis = 0; axis < memory.degrees.size(); ++axis) {
                memory.degrees[axis] = kit::stored_f32(EULER_DEGREE_KEYS[axis]);
                memory.values[axis] = kit::stored_f32(EULER_VALUE_KEYS[axis]);
            }
            return memory;
        }

        /// <summary>
        /// Recover X, Y and Z for Z * Y * X. Near either pole the sine of Y rounds to one in magnitude
        /// long before the cosine vanishes. Keep both, forming the matrix terms in double precision.
        /// At a pole only the combination of X and Z is known. Put it all on X and start Z at zero.
        /// </summary>
        [[nodiscard]] std::array<f32, 3> rotation_angles(const math::quat &rotation) {
            const f64 x = static_cast<f64>(rotation.x);
            const f64 y = static_cast<f64>(rotation.y);
            const f64 z = static_cast<f64>(rotation.z);
            const f64 w = static_cast<f64>(rotation.w);
            const f64 pitchSin = 2.0 * (w * x + y * z);
            const f64 pitchCos = (w * w - y * y) + (z * z - x * x);
            const f64 yawCos = std::hypot(pitchSin, pitchCos);
            const f64 yawSin = 2.0 * (w * y - x * z);
            const auto degrees = [](f64 sine, f64 cosine) {
                return static_cast<f32>(glm::degrees(std::atan2(sine, cosine)));
            };
            // Nearer than single floats tell apart, X and Z would be two arbitrary halves of one turn.
            if (yawCos < 5.0e-7) {
                return {degrees(2.0 * w * x, w * w - x * x), degrees(yawSin, yawCos), 0.0f};
            }
            return {
              degrees(pitchSin, pitchCos),
              degrees(yawSin, yawCos),
              degrees(2.0 * (w * z + x * y), (w * w - y * y) + (x * x - z * z)),
            };
        }

        /// <summary>
        /// True when typing these angles would store this rotation: each component is as close as single floats keep
        /// it, measured by the products it is summed from, so a turn that is small beside no other still counts.
        /// </summary>
        [[nodiscard]] bool gives_rotation(const std::array<f32, 3> &degrees, const math::quat &rotation) {
            constexpr f32 ROUNDING = std::numeric_limits<f32>::epsilon();
            const math::vec3 radians = glm::radians(math::vec3(degrees[0], degrees[1], degrees[2]));
            math::quat made = glm::normalize(math::quat(radians));
            if (glm::dot(made, rotation) < 0.0f) {
                made = -made;
            }
            const math::vec3 half = glm::abs(radians) * 0.5f;
            const math::vec3 c = glm::abs(glm::cos(half));
            const math::vec3 s = glm::abs(glm::sin(half));
            const f32 turn = ROUNDING * (half.x + half.y + half.z);
            const auto near = [turn](f32 first, f32 second, f32 products) {
                return std::abs(first - second) <= 4.0f * ROUNDING * products + turn;
            };
            return near(made.w, rotation.w, c.x * c.y * c.z + s.x * s.y * s.z) &&
              near(made.x, rotation.x, s.x * c.y * c.z + c.x * s.y * s.z) &&
              near(made.y, rotation.y, c.x * s.y * c.z + s.x * c.y * s.z) &&
              near(made.z, rotation.z, c.x * c.y * s.z + s.x * s.y * c.z);
        }

        /// <summary>
        /// The angles to show for a rotation: each with the fewest decimals that, with the other two, still give it. A
        /// quaternion holds -9 degrees as single floats, which come back as -9.000001. Where all three can't be short,
        /// as beside a turn made on purpose that is smaller than four decimals, as few as possible keep every digit.
        /// </summary>
        [[nodiscard]] std::array<f32, 3> short_angles(const std::array<f32, 3> &values, const math::quat &rotation) {
            constexpr f64 NOISE_DEGREES = 5.0e-5;                       // more than single floats ever add to an angle
            constexpr std::array<f64, 5> STEPS_PER_DEGREE = {1.0, 10.0, 100.0, 1000.0, 10000.0};
            constexpr std::array<u32, 7> FULL_AXES = {0b000, 0b001, 0b010, 0b100, 0b011, 0b101, 0b110};
            // X and Z share one turn close to a pole, so their own noise grows as Y nears 90 degrees.
            const f64 level = std::max(std::cos(glm::radians(static_cast<f64>(values[1]))), 1.0e-3);
            std::array<f32, 3> brief = values;
            for (usize axis = 0; axis < values.size(); ++axis) {
                const auto value = static_cast<f64>(values[axis]);
                const f64 noise = axis == 1 ? NOISE_DEGREES : NOISE_DEGREES / level;
                for (const f64 steps : STEPS_PER_DEGREE) {
                    const f64 rounded = std::round(value * steps) / steps;
                    if (std::abs(value - rounded) <= noise) {
                        brief[axis] = static_cast<f32>(rounded + 0.0);   // adding zero turns -0 into 0
                        break;
                    }
                }
            }
            for (const u32 full : FULL_AXES) {
                std::array<f32, 3> shown = brief;
                for (usize axis = 0; axis < shown.size(); ++axis) {
                    if ((full & (1u << axis)) != 0) {
                        shown[axis] = values[axis];
                    }
                }
                if (gives_rotation(shown, rotation)) {
                    return shown;
                }
            }
            return values;
        }

        /// <summary>
        /// A rotation (a quaternion in JSON, x y z w) as an angle field of its Euler angles in degrees, kept in the
        /// window's state under the current id scope between frames. Returns true with 'value' rewritten when an angle
        /// was edited.
        /// </summary>
        bool draw_rotation(
          const property_draw_context &context,
          core::json::document &value,
          const std::optional<kit::rect> &bounds
        ) {
            std::array<f32, 4> components = {0.0f, 0.0f, 0.0f, 1.0f};
            (void) read_floats(value.root(), components);
            const math::quat rotation = glm::normalize(math::quat(
              components[3],
              components[0],
              components[1],
              components[2]
            ));
            const inspector_memory kept = stored_euler();
            std::array<f32, 3> degrees = {};   // short text for editing, or the angles as typed
            std::array<f32, 3> values = {};    // retain the full angles on axes the user leaves alone
            const f32 tolerance = kit::stored_bool(EULER_EDITED_KEY) ? EULER_CACHE_TOLERANCE : 0.0f;
            if (!all_finite(components)) {
                // A quaternion with an infinite or NaN component is no rotation, so its three angles are NaN, shown
                // as nan. They are set here, not decomposed: a NaN that arithmetic produced (an infinity normalises
                // through inf * 0) may carry a sign. Typing an angle repairs the rotation, with the angles that are
                // still not numbers taken as zero.
                degrees.fill(std::numeric_limits<f32>::quiet_NaN());
            } else if (kit::stored_bool(EULER_VALID_KEY) && math::same_rotation(*kept.rotation, rotation, tolerance)) {
                degrees = kept.degrees;
                values = kept.values;
            } else {
                values = rotation_angles(rotation);
                degrees = short_angles(values, rotation);
                store_euler(degrees, values, rotation, false);
            }
            const std::array<f32, 3> before = degrees;
            kit::angle_field_props props = {};
            props.speed = ANGLE_SPEED;
            props.rounded = true;
            props.marks = context.marks;
            if (context.edit != nullptr) {
                context.edit->describe(props);
                context.edit->primary.degrees = degrees;
                context.edit->primary.values = values;
            }
            typed_row typing(
              context.edit,
              [](
                const property_edit &state,
                const kit::typed_text &typed,
                core::json::document &target,
                inspector_memory &memory
              ) {
                return type_axis(state, typed, property_edit::representation::ANGLES, kit::ANGLE_UNIT, target, memory);
            });
            const auto step = kit::angle_field(VALUE_KEY, degrees, props, bounds);
            if (context.edit != nullptr) {
                context.edit->record(step, degrees);
            }
            if (!accept_float_edit(before, degrees)) {
                return false;
            }
            for (usize axis = 0; axis < degrees.size(); ++axis) {
                degrees[axis] = std::isfinite(degrees[axis]) ? degrees[axis] : 0.0f;
                if (degrees[axis] != before[axis]) {
                    values[axis] = degrees[axis];
                }
            }
            const math::quat updated = glm::normalize(math::quat(glm::radians(math::vec3(
              values[0],
              values[1],
              values[2]
            ))));
            store_euler(degrees, values, updated, true);
            const std::array<f32, 4> out = {updated.x, updated.y, updated.z, updated.w};
            value = floats_to_json(out);
            return true;
        }

        /// <summary>
        /// The state keys of the numbers a drag of a quaternion's component has reached, in its id scope, and whether
        /// one is under way. The value holds their unit quaternion, which would move the other numbers under the drag
        /// and leave Escape nothing to go back to.
        /// </summary>
        constexpr std::array<std::string_view, 4> QUATERNION_DRAG_KEYS = {
          "quaternion.x", "quaternion.y", "quaternion.z", "quaternion.w",
        };
        constexpr std::string_view QUATERNION_DRAGGED_KEY = "quaternion.dragged";

        /// <summary>
        /// The rotation these numbers are stored as, x y z w, one that is no number taken as 0: their unit quaternion;
        /// nullopt when all are 0.
        /// </summary>
        [[nodiscard]] std::optional<math::quat> stored_rotation(const std::array<f32, 4> &numbers) noexcept {
            const auto part = [&numbers](usize index) {
                return std::isfinite(numbers[index]) ? numbers[index] : 0.0f;
            };
            return scene::storable_rotation(math::quat(part(3), part(0), part(1), part(2)));
        }

        /// <summary>
        /// A rotation as the four numbers of its quaternion, X Y Z W. What is typed or dragged is written as the unit
        /// quaternion along it, and four zeros, which are no rotation, are not written.
        /// </summary>
        bool draw_quaternion(
          const property_draw_context &context,
          core::json::document &value,
          const std::optional<kit::rect> &bounds
        ) {
            std::array<f32, 4> numbers = {0.0f, 0.0f, 0.0f, 1.0f};
            (void) read_floats(value.root(), numbers);
            if (kit::stored_bool(QUATERNION_DRAGGED_KEY)) {
                std::array<f32, 4> dragged = {};
                for (usize index = 0; index < dragged.size(); ++index) {
                    dragged[index] = kit::stored_f32(QUATERNION_DRAG_KEYS[index]);
                }
                const std::optional<math::quat> written = stored_rotation(dragged);
                const math::quat now(numbers[3], numbers[0], numbers[1], numbers[2]);
                // A rotation changed elsewhere since is shown, not the drag's numbers.
                if (!written.has_value() || math::same_rotation(*written, now, EULER_CACHE_TOLERANCE)) {
                    numbers = dragged;
                }
            }
            const std::array<f32, 4> before = numbers;
            kit::vector_field_props props = {};
            props.number.speed = drag_speed(context, QUATERNION_SPEED);
            props.marks = context.marks;
            if (context.edit != nullptr) {
                context.edit->describe(props);
            }
            typed_row typing(
              context.edit,
              [](
                const property_edit &state,
                const kit::typed_text &typed,
                core::json::document &target,
                inspector_memory &memory
              ) {
                return type_axis(state, typed, property_edit::representation::QUATERNION, {}, target, memory);
            });
            const kit::edit_result result = kit::vector_field(VALUE_KEY, numbers, props, bounds);
            if (context.edit != nullptr) {
                context.edit->record(result, numbers);
            }
            const bool ended = result.committed || result.cancelled;
            if (ended) {
                kit::store_bool(QUATERNION_DRAGGED_KEY, false);
            }
            if (!accept_float_edit(before, numbers)) {
                return false;
            }
            if (!ended) {
                for (usize index = 0; index < numbers.size(); ++index) {
                    kit::store_f32(QUATERNION_DRAG_KEYS[index], numbers[index]);
                }
                kit::store_bool(QUATERNION_DRAGGED_KEY, true);
            }
            const std::optional<math::quat> rotation = stored_rotation(numbers);
            if (!rotation.has_value()) {
                return false;
            }
            value = floats_to_json(std::array<f32, 4>{rotation->x, rotation->y, rotation->z, rotation->w});
            return true;
        }

        bool draw_quat(const property_draw_context &context, core::json::document &value) {
            if (context.form == VALUE_FORM_QUATERNION) {
                const kit::id_scope mode(VALUE_FORM_QUATERNION);
                return draw_quaternion(context, value, line_of(context, 0));
            }
            return draw_rotation(context, value, line_of(context, 0));
        }

        using representation = property_edit::representation;

        [[nodiscard]] std::optional<i64> flag_bits(const core::reflect::enum_info *info, core::json::value value) {
            if (value.is_integer()) {
                return value.as_i64();
            }
            return info != nullptr ? info->parse_value(value.as_string()) : std::nullopt;
        }

        [[nodiscard]] representation display_of(field_kind kind, const property_draw_context &context) {
            if (kind == field_kind::TRANSFORM) {
                return representation::ANGLES;      // of the rotation in it
            }
            if (kind == field_kind::QUAT) {
                return context.form == VALUE_FORM_QUATERNION ? representation::QUATERNION : representation::ANGLES;
            }
            if (kind == field_kind::VEC4 && looks_like_corner_rect(context)) {
                return representation::CORNERS;
            }
            return context.form == "hsva" ? representation::HSV : representation::DIRECT;
        }

        using selection_channels = std::array<f32, 4>;

        // Interpret an object's stored numbers in the same coordinates as the active control, as its own row would
        // with what it remembers.
        [[nodiscard]] selection_channels shown_as(
          const core::json::value &value,
          representation form,
          bool shortened,
          const inspector_memory &memory = {},
          const inspector_memory &primary = {}
        ) {
            selection_channels part = {};
            (void) read_floats(value, std::span(part).first(std::min(value.size(), part.size())));
            if (form == representation::ANGLES) {
                const auto q = glm::normalize(math::quat(part[3], part[0], part[1], part[2]));
                // Y = 120 and 180/60/180 describe the same orientation. An object turned exactly as the last selected
                // one takes the angles on screen, whatever was typed for it before: equal rotations stay equal. Any
                // other one takes the angles typed for it.
                const inspector_memory *known = nullptr;
                if (primary.rotation && math::same_rotation(q, *primary.rotation, 0.0f)) {
                    known = &primary;
                } else if (memory.rotation && math::same_rotation(q, *memory.rotation, EULER_CACHE_TOLERANCE)) {
                    known = &memory;
                }
                if (known != nullptr) {
                    const auto &angles = shortened ? known->degrees : known->values;
                    std::copy(angles.begin(), angles.end(), part.begin());
                    return part;
                }
                const auto full = rotation_angles(q);
                const auto shown = shortened ? short_angles(full, q) : full;
                return {shown[0], shown[1], shown[2], 0.0f};
            }
            if (form == representation::CORNERS) {
                return {part[0], part[1], part[2] - part[0], part[3] - part[1]};
            }
            if (form == representation::HSV) {
                const auto colour = kit::detail::as_hsv(part, memory.hue, memory.saturation);
                return {colour.h, colour.s, colour.v, part[3]};
            }
            return part;
        }

        // The rotation a row edits: its value, or the one inside a transform.
        [[nodiscard]] math::quat rotation_in(field_kind kind, const core::json::value &value) {
            const auto stored = kind == field_kind::TRANSFORM ? value["rotation"] : value;
            const auto part = shown_as(stored, representation::DIRECT, false);
            return glm::normalize(math::quat(part[3], part[0], part[1], part[2]));
        }

        [[nodiscard]] math::quat rotation_of(const selection_channels &degrees) {
            return glm::normalize(math::quat(glm::radians(math::vec3(degrees[0], degrees[1], degrees[2]))));
        }

        /// <summary>
        /// Brings what is remembered of the selected objects up to date with their values, for a row that shows angles
        /// or hues ('form'). The first time it is read where each object's own row keeps it, under the object's id, and
        /// the last selected one's goes on in the row drawn for all of them ('scope'). From then on it follows the
        /// values as a row does: angles are dropped once their rotation changed elsewhere, and the hue and saturation
        /// are those of the colour. These go back to the object's own row, where the next colour made of a grey or
        /// black takes them from; angles can be read from the rotation again.
        /// </summary>
        void recall_rows(
          inspector_values &selection,
          std::string_view pointer,
          field_kind kind,
          representation form,
          std::string_view scope
        ) {
            // The ids draw_row_with and draw_transform push around these fields.
            const auto in_row = [kind](std::string_view object, const auto &visit) {
                const kit::id_scope row(object);
                std::optional<kit::id_scope> part = {};
                if (kind == field_kind::TRANSFORM) {
                    part.emplace("rotation");
                }
                visit();
            };
            const bool hues = form == representation::HSV;
            auto found = selection.memories.find(pointer);
            if (found == selection.memories.end()) {
                std::vector<inspector_memory> memories(selection.objects.size());
                for (usize index = 0; index < memories.size(); ++index) {
                    in_row(selection.objects[index].to_string(), [hues, &memory = memories[index]] {
                        if (hues) {
                            const kit::hsv_colour shown = kit::detail::shown_hsv(VALUE_KEY);
                            memory.hue = shown.h;
                            memory.saturation = shown.s;
                        } else if (kit::stored_bool(EULER_EDITED_KEY)) {
                            memory = stored_euler();
                        }
                    });
                }
                in_row(scope, [hues, &last = memories[selection.primary]] {
                    if (hues) {
                        kit::detail::show_hsv(VALUE_KEY, last.hue, last.saturation);
                    } else if (last.rotation) {
                        store_euler(last.degrees, last.values, *last.rotation, true);
                    }
                });
                found = selection.memories.emplace(std::string(pointer), std::move(memories)).first;
            }
            for (usize index = 0; index < found->second.size(); ++index) {
                inspector_memory &memory = found->second[index];
                const auto stored = selection.stored(index, pointer);
                if (!hues) {
                    if (memory.rotation &&
                      !math::same_rotation(rotation_in(kind, stored), *memory.rotation, EULER_CACHE_TOLERANCE)) {
                        memory.rotation.reset();
                    }
                    continue;
                }
                const auto shown = shown_as(stored, form, true, memory);
                if (all_finite(shown)) {
                    memory.hue = shown[0];
                    memory.saturation = shown[1];
                    in_row(selection.objects[index].to_string(), [&memory] {
                        kit::detail::show_hsv(VALUE_KEY, memory.hue, memory.saturation);
                    });
                }
            }
        }

        // What the object's own row would remember of the numbers written: as short as it shows them, and in full.
        void remember_axes(
          inspector_memory &memory,
          representation form,
          const selection_channels &shown,
          const selection_channels &part
        ) {
            if (form == representation::ANGLES) {
                memory.rotation = rotation_of(part);
                std::copy_n(shown.begin(), memory.degrees.size(), memory.degrees.begin());
                std::copy_n(part.begin(), memory.values.size(), memory.values.begin());
            } else if (form == representation::HSV) {
                memory.hue = part[0];
                memory.saturation = part[1];
            }
        }

        [[nodiscard]] bool holds_axes(const core::json::value &value) {
            return value.is_array() && value.size() >= 2 && value.size() <= 4;
        }

        // Store the numbers of the axes that changed, given in the coordinates of the active control.
        [[nodiscard]] bool store_axes(
          core::json::document &value,
          selection_channels part,
          representation form,
          u32 axes
        ) {
            const usize count = value.root().size();
            u32 affected = axes;
            if (form == representation::ANGLES || form == representation::QUATERNION) {
                std::optional<math::quat> rotation = {};
                if (form == representation::ANGLES) {
                    rotation = rotation_of(part);
                } else {
                    rotation = stored_rotation(part);
                }
                if (!rotation.has_value()) {
                    return false;
                }
                part = {rotation->x, rotation->y, rotation->z, rotation->w};
                affected = 15u;
            } else if (form == representation::CORNERS) {
                part[2] += part[0];
                part[3] += part[1];
                affected |= (affected & 3u) << 2u;
            } else if (form == representation::HSV && (axes & 7u) != 0) {
                kit::detail::set_hsv(part, {part[0], part[1], part[2]});
                affected |= 7u;
            }
            // Do not round-trip an untouched channel through a different coordinate system.
            constexpr std::array<std::string_view, 4> paths = {"/0", "/1", "/2", "/3"};
            for (usize i = 0; i < count; ++i) {
                if ((affected & (1u << i)) != 0 && (!std::isfinite(part[i]) || !value.set_pointer(paths[i], part[i]))) {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool patch_axes(
          core::json::document &value,
          const property_edit &edit,
          inspector_memory &memory
        ) {
            if (!holds_axes(value.root())) {
                return false;
            }
            auto shown = shown_as(value.root(), edit.form, true, memory, edit.primary);
            auto part = shown_as(value.root(), edit.form, false, memory, edit.primary);
            const selection_channels input = edit.form == representation::HSV ?
              selection_channels{edit.hsv.h, edit.hsv.s, edit.hsv.v, edit.entered[3]} : edit.entered;
            for (usize i = 0; i < value.root().size(); ++i) {
                if ((edit.axes & (1u << i)) != 0) {
                    shown[i] = input[i];
                    part[i] = input[i];
                }
            }
            remember_axes(memory, edit.form, shown, part);
            return store_axes(value, part, edit.form, edit.axes);
        }

        // Type a text into one axis of another object. Its own number is the one its row alone would show, and the
        // other axes keep every digit they have.
        [[nodiscard]] bool type_axis(
          const property_edit &state,
          const kit::typed_text &typed,
          property_edit::representation form,
          std::string_view unit,
          core::json::document &target,
          inspector_memory &memory
        ) {
            if (!holds_axes(target.root()) || typed.part >= target.root().size()) {
                return false;
            }
            selection_channels shown = shown_as(target.root(), form, true, memory, state.primary);
            if (form == representation::CORNERS && !all_finite(shown)) {
                // Without a corner and a size, a rectangle's row shows its four numbers.
                form = representation::DIRECT;
                shown = shown_as(target.root(), form, true);
            }
            kit::number_field_props number = {};
            number.unit = unit;
            const std::optional<f32> next = kit::detail::typed_number(typed.text, shown[typed.part], number);
            if (!next.has_value() || !std::isfinite(*next)) {
                return false;
            }
            if (!float_moved(shown[typed.part], *next)) {
                return true;
            }
            selection_channels part = shown_as(target.root(), form, false, memory, state.primary);
            shown[typed.part] = *next;
            part[typed.part] = *next;
            if (form == representation::ANGLES) {
                // A typed angle repairs a rotation that is none, as in a row of its own.
                const auto none = [](f32 angle) { return !std::isfinite(angle); };
                std::ranges::replace_if(shown, none, 0.0f);
                std::ranges::replace_if(part, none, 0.0f);
            }
            remember_axes(memory, form, shown, part);
            return store_axes(target, part, form, 1u << typed.part);
        }

        void compare_axes(
          inspector_values &selection,
          std::string_view pointer,
          field_kind kind,
          property_draw_context &context,
          property_edit &edit
        ) {
            auto &difference = selection.difference(pointer);
            edit.differs = difference.mixed;
            const auto *reflected = context.field != nullptr ? context.field->enumType : nullptr;
            const auto *choices = context.field != nullptr ? reflected : context.choices;
            if (kind == field_kind::ENUM && choices != nullptr && choices->isFlags) {
                edit.flags = reflected;
                if (difference.mixed && !difference.flags) {
                    const auto first = flag_bits(reflected, selection.stored(0, pointer));
                    i64 mask = 0;
                    for (usize index = 0; index < selection.samples.size(); ++index) {
                        const auto bits = flag_bits(reflected, selection.stored(index, pointer));
                        mask |= first.value_or(0) ^ bits.value_or(0);
                    }
                    difference.flags = mask;
                }
                edit.mixedFlags = difference.flags.value_or(0);
                return;
            }
            if (kind == field_kind::BOOL || !difference.mixed) {
                return;
            }
            const bool vector = kind == field_kind::VEC2 || kind == field_kind::VEC3 ||
              kind == field_kind::VEC4 || kind == field_kind::QUAT;
            if (!vector || context.form == "hex" || context.form == "integer") {
                context.marks |= kit::field_mark_flags::MIXED;
                return;
            }
            if (!difference.axes) {
                inspector_memory primary = {};
                const auto shown_of = [&](usize index) {
                    const auto stored = selection.stored(index, pointer);
                    return shown_as(stored, edit.form, true, selection.memory(pointer, index), primary);
                };
                const auto last = shown_of(selection.primary);
                if (edit.form == representation::ANGLES) {
                    // The angles on screen, which count for every object turned the same, as in an edit.
                    primary.rotation = rotation_in(kind, selection.stored(selection.primary, pointer));
                    std::copy_n(last.begin(), primary.degrees.size(), primary.degrees.begin());
                }
                u8 mask = 0;
                for (usize index = 0; index < selection.samples.size(); ++index) {
                    const auto shown = shown_of(index);
                    for (usize i = 0; i < shown.size(); ++i) {
                        if (shown[i] != last[i]) {
                            mask |= static_cast<u8>(1u << i);
                        }
                    }
                }
                difference.axes = mask;
            }
            edit.mixed = *difference.axes;
        }
    }

    void prepare_edit(
      inspector_values &selection,
      std::string_view path,
      std::string_view pointer,
      field_kind kind,
      std::string_view scope,
      property_draw_context &context,
      core::json::document &value,
      property_edit &edit
    ) {
        context.edit = &edit;
        edit.selection = &selection;
        edit.pointer = pointer;
        edit.form = display_of(kind, context);
        const bool angles = edit.form == representation::ANGLES;
        if (auto &difference = selection.difference(pointer); difference.form != context.form) {
            // The values were read anew, or a person chose another form. A form without angles or hues leaves what is
            // remembered of them alone, as an object's own row does.
            difference.form.emplace(context.form);
            difference.axes.reset();
            if (angles || edit.form == representation::HSV) {
                recall_rows(selection, pointer, kind, edit.form, scope);
            }
        }
        if (angles) {
            // Compare with the primary's live rotation, before substituting any drag preview.
            edit.primary.rotation = rotation_in(kind, value.root());
        }
        compare_axes(selection, pointer, kind, context, edit);
        auto &draft = selection.draft;
        if (draft.path == path) {
            if (draft.frame + 1 == kit::require_kit().frame()) {
                value = draft.value;
            } else {
                draft = {};
            }
        }
    }

    void collect_edit(
      inspector_values &selection,
      std::string_view path,
      std::string_view pointer,
      const core::json::document &value,
      property_edit &edit,
      bool changed,
      bool fromMenu
    ) {
        auto &draft = selection.draft;
        const bool holding = draft.path == path;
        if (!fromMenu && edit.gesture) {
            const auto &gesture = *edit.gesture;
            if (holding && draft.pickerStart) {
                edit.pickerStart = draft.pickerStart;
            }
            if (!gesture.cancelled && !gesture.committed) {
                if (changed || holding) {
                    draft = {std::string(path), value, kit::require_kit().frame(), edit.pickerStart};
                }
                return;
            }
            if (holding) {
                draft = {};
            }
            // A grey takes a hue, and black a saturation, without a new value.
            const bool remembered = edit.form == representation::HSV && edit.axes != 0;
            if (gesture.cancelled || (!changed && !holding && !edit.differs && !remembered)) {
                return;
            }
            if (edit.pickerStart && !edit.typed) {
                // The picker returns RGB even in an HSV row. Compare with the start of this drag,
                // not just the preceding frame, which can already show the released colour.
                edit.form = representation::DIRECT;
                edit.axes = 0;
                for (usize i = 0; i < edit.entered.size(); ++i) {
                    if (edit.entered[i] != (*edit.pickerStart)[i]) {
                        edit.axes |= static_cast<u8>(1u << i);
                    }
                }
                if (edit.axes == 0) {
                    return;
                }
            }
        } else if (!changed) {
            return;
        }
        draft = {};
        selection.replace(path, pointer, value);
        if (!fromMenu && edit.typed) {
            selection.writes.back().patch = std::move(edit.typed);
        } else if (!fromMenu && edit.toggle != 0) {
            selection.writes.back().patch = [edit](core::json::document &target, inspector_memory &) {
                const auto before = flag_bits(edit.flags, target.root());
                if (!before) {
                    return false;
                }
                const i64 next = edit.enable ? (*before | edit.toggle) : (*before & ~edit.toggle);
                const auto text = edit.flags != nullptr ? edit.flags->format_value(next) : std::nullopt;
                target = text ? scalar(std::string_view(*text)) : scalar(next);
                return true;
            };
        } else if (edit.axes != 0) {
            if (!fromMenu) {
                remember_shown(edit);
            }
            selection.writes.back().patch = [edit](core::json::document &target, inspector_memory &memory) {
                return edit_part(target, edit.member, [&](core::json::document &part) {
                    return patch_axes(part, edit, memory);
                });
            };
        }
    }

    namespace {
        // A colour with non-finite channels falls back to a plain numeric vector, including its menu.
        [[nodiscard]] std::span<const value_form> forms_of(
          field_kind kind,
          const property_draw_context &context,
          const core::json::value &value,
          bool &hdr
        ) {
            if (kind == field_kind::QUAT) {
                return ROTATION_FORMS;
            }
            if ((kind == field_kind::VEC3 || kind == field_kind::VEC4) && looks_like_colour(context) &&
              !looks_like_corner_rect(context)) {
                std::array<f32, 4> channels = {};
                const auto shown = std::span(channels).first(kind == field_kind::VEC3 ? 3 : 4);
                if (read_floats(value, shown) && all_finite(shown)) {
                    hdr = allows_hdr(context, shown);
                    return COLOUR_FORMS;
                }
            }
            return {};
        }

        [[nodiscard]] std::string_view default_form(const property_values &values, std::span<const value_form> forms) {
            return forms.front().id == VALUE_FORM_ANGLES ? values.rotationDefault : values.colourDefault;
        }

        bool draw_mat4(const property_draw_context &context, core::json::document &value) {
            std::array<f32, 16> cells = {};
            (void) read_floats(value.root(), cells);
            const std::array<f32, 16> before = cells;
            // One line per row of the matrix: four plain fields, no axis tags, each line in an id scope of its own.
            for (u32 row = 0; row < 4; ++row) {
                const kit::id_scope line(static_cast<u64>(row));
                kit::vector_field_props props = {};
                props.number.speed = drag_speed(context, FLOAT_SPEED);
                props.marks = context.marks;
                props.tags = kit::vector_tags::NONE;
                const std::span<f32> values = std::span<f32>(cells).subspan(static_cast<usize>(row) * 4, 4);
                (void) kit::vector_field(VALUE_KEY, values, props, line_of(context, row));
            }
            if (!accept_float_edit(before, cells)) {
                return false;
            }
            value = floats_to_json(cells);
            return true;
        }

        bool draw_transform(const property_draw_context &whole, core::json::document &value) {
            // A transform pins whole: no component of its parts is kept alone.
            property_draw_context context = whole;
            context.persistedComponents = 0;
            if (!value.root().is_object()) {
                value = core::json::object({
                  {"position", core::json::array({0.0f, 0.0f, 0.0f})},
                  {"rotation", core::json::array({0.0f, 0.0f, 0.0f, 1.0f})},
                  {"scale", core::json::array({1.0f, 1.0f, 1.0f})},
                });
            }
            if (whole.edit != nullptr) {
                whole.edit->gesture.emplace();
            }
            bool changed = false;
            // For several objects each part has an edit of its own. The row's becomes the one something happened in.
            const auto draw_part = [&](std::string_view name, representation form, const auto &draw) {
                property_edit part = {};
                if (whole.edit != nullptr) {
                    part.form = form;
                    part.differs = whole.edit->differs;
                    part.primary = whole.edit->primary;
                    part.selection = whole.edit->selection;
                    part.pointer = whole.edit->pointer;
                    part.member = name;
                    context.edit = &part;
                }
                const bool moved = draw();
                context.edit = whole.edit;
                changed = changed || moved;
                if (whole.edit != nullptr && (moved || part.gesture->committed || part.gesture->cancelled)) {
                    *whole.edit = std::move(part);
                }
            };
            // Its position, rotation (Euler degrees) and scale on three lines, each part keyed by its name.
            draw_part("position", representation::DIRECT, [&] {
                std::array<f32, 3> position = {};
                (void) read_floats(value.root()["position"], position);
                if (!draw_floats(context, position, false, "position", line_of(context, 0))) {
                    return false;
                }
                value.set("position", floats_to_json(position));
                return true;
            });
            draw_part("rotation", representation::ANGLES, [&] {
                const kit::id_scope rotationIds("rotation");
                core::json::document rotation = core::json::document::from_value(value.root()["rotation"]);
                if (!draw_rotation(context, rotation, line_of(context, 1))) {
                    return false;
                }
                value.set("rotation", rotation);
                return true;
            });
            draw_part("scale", representation::DIRECT, [&] {
                std::array<f32, 3> scale = {1.0f, 1.0f, 1.0f};
                (void) read_floats(value.root()["scale"], scale);
                if (!draw_floats(context, scale, false, "scale", line_of(context, 2))) {
                    return false;
                }
                value.set("scale", floats_to_json(scale));
                return true;
            });
            return changed;
        }

        [[nodiscard]] u32 enum_lines(const core::reflect::enum_info *info) noexcept {
            if (info == nullptr || !info->isFlags) {
                return 1;
            }
            const auto flags = std::ranges::count_if(info->values, [](const auto &item) { return item.second != 0; });
            return std::max(1u, static_cast<u32>(flags));
        }

        /// <summary>
        /// The flags of a flags enumeration: a checkbox per non-zero enumerator, labelled with its name in sentence
        /// words, one a value line, keyed by the enumerator's name.
        /// </summary>
        bool draw_flags(
          const property_draw_context &context,
          const core::reflect::enum_info &info,
          std::string_view current,
          core::json::document &value
        ) {
            const i64 bits = context.choices != nullptr ? value.root().as_i64() : info.parse_value(current).value_or(0);
            i64 updated = bits;
            bool changed = false;
            u32 line = 0;
            for (const auto &[name, bit] : info.values) {
                if (bit == 0) {
                    continue;
                }
                const std::string shown = context.choices != nullptr ? name : display::sentence_words(name);
                kit::checkbox_props props = {};
                props.label = shown;
                props.checked = (bits & bit) == bit;
                props.marks = context.marks;
                props.partly = context.edit != nullptr && (context.edit->mixedFlags & bit) != 0;
                if (kit::checkbox(name, props, line_of(context, line))) {
                    const bool enable = props.partly || !props.checked;
                    updated = enable ? (updated | bit) : (updated & ~bit);
                    if (context.edit != nullptr) {
                        context.edit->toggle = bit;
                        context.edit->enable = enable;
                    }
                    changed = true;
                }
                ++line;
            }
            if (!changed) {
                return false;
            }
            value = context.choices != nullptr ? scalar(updated) :
              scalar(std::string_view(info.format_value(updated).value_or(std::to_string(updated))));
            return true;
        }

        [[nodiscard]] std::string choice_label(const core::reflect::enum_info &info, std::string_view name) {
            if (info.name == "conjure.physics.one_way_face") {
                if (name == "UP") {
                    return "Up (+Y)";
                }
                if (name == "DOWN") {
                    return "Down (-Y)";
                }
                if (name == "RIGHT") {
                    return "Right (+X)";
                }
                if (name == "LEFT") {
                    return "Left (-X)";
                }
                if (name == "FORWARD") {
                    return "Forward (-Z)";
                }
                if (name == "BACK") {
                    return "Back (+Z)";
                }
            }
            if (info.name == "conjure.physics.platform_leave") {
                if (name == "KEEP_SIDEWAYS_SPEED") {
                    return "Keep Sideways Speed";
                }
                if (name == "KEEP_ALL_SPEED") {
                    return "Keep All Speed";
                }
                if (name == "KEEP_ALL_BUT_DOWNWARD_SPEED") {
                    return "Keep All But Downward Speed";
                }
                if (name == "DROP_SPEED") {
                    return "Drop Speed";
                }
            }
            return display::sentence_words(name);
        }

        // Colliders use a slot. Sources store a group name, and Master is the null string id. A lost
        // reference is a placeholder. Never change it just because the list of choices changed.
        bool draw_project_choice(
          const property_draw_context &context, core::json::document &value, const project_lists &lists, bool layer
        ) {
            std::vector<std::string_view> names = {};
            std::vector<usize> slots = {};
            usize selected = std::numeric_limits<usize>::max();
            const auto slot = static_cast<usize>(value.root().as_u64());
            const auto none = core::string_id::null().to_string();
            const auto raw = value.root().as_string();
            const auto group = raw == none ? std::string_view{} : raw;
            if (layer) {
                for (usize index = 0; index < lists.collisions.size(); ++index) {
                    if (lists.retired[index]) {
                        continue;
                    }
                    if (index == slot) {
                        selected = names.size();
                    }
                    slots.push_back(index);
                    names.push_back(lists.collisions[index]);
                }
            } else {
                names.emplace_back("Master");
                if (group.empty()) {
                    selected = 0;
                }
                for (const auto &row : lists.groups) {
                    if (row.name == group) {
                        selected = names.size();
                    }
                    names.push_back(row.name);
                }
            }
            const auto shown = layer ? lists.collision_label(slot) : lists.sound_label(group);
            kit::enum_field_props props = {};
            props.names = names;
            props.placeholder = shown;
            props.marks = context.marks;
            const auto result = kit::enum_field(VALUE_KEY, selected, props, line_of(context, 0));
            if (!result.committed || selected >= names.size()) {
                return false;
            }
            value = layer ? scalar(static_cast<u64>(slots[selected])) :
              scalar(selected == 0 ? std::string_view(none) : names[selected]);
            return true;
        }

        bool draw_enum(const property_draw_context &context, core::json::document &value) {
            const auto *info = context.field != nullptr ? context.field->enumType : context.choices;
            if (info == nullptr || info->values.empty()) {
                return draw_string(context, value);
            }
            std::string current = std::string(value.root().as_string(""));
            if (context.choices != nullptr) {
                const auto *name = info->find_name(value.root().as_i64());
                current = name != nullptr ? *name : "";
            } else if (value.root().is_integer()) {
                current = info->format_value(value.root().as_i64()).value_or(std::to_string(value.root().as_i64()));
            }
            if (info->isFlags) {
                return draw_flags(context, *info, current, value);
            }
            // The enumerators in sentence words ("WORLD" is "World"); a value no enumerator has shows as it is, faint.
            std::vector<std::string> shown = {};
            std::vector<std::string_view> names = {};
            shown.reserve(info->values.size());
            names.reserve(info->values.size());
            usize selected = info->values.size();
            for (usize index = 0; index < info->values.size(); ++index) {
                const auto &name = info->values[index].first;
                shown.push_back(context.choices != nullptr ? name : choice_label(*info, name));
                if (info->values[index].first == current) {
                    selected = index;
                }
            }
            for (const std::string &name : shown) {
                names.push_back(name);
            }
            kit::enum_field_props props = {};
            props.names = names;
            props.placeholder = current.empty() && context.choices != nullptr ? "Unknown" : std::string_view(current);
            props.marks = context.marks;
            // A choice commits (a mixed field's commits its row again too); Escape or a click outside commits nothing.
            const kit::edit_result result = kit::enum_field(VALUE_KEY, selected, props, line_of(context, 0));
            if (!result.committed || selected >= info->values.size()) {
                return false;
            }
            value = context.choices != nullptr ? scalar(info->values[selected].second) :
              scalar(std::string_view(info->values[selected].first));
            return true;
        }

        /// <summary>
        /// A value no drawer edits: its short text (display::value_text, never JSON; its JSON where it has none), MONO
        /// in faint, read only.
        /// </summary>
        bool draw_fallback(const property_draw_context &context, core::json::document &value) {
            std::string text = display::value_text(value.root());
            if (text.empty()) {
                text = value.to_string();
            }
            kit::label({text, kit::type_role::MONO, kit::colour_token::FAINT}, line_of(context, 0));
            return false;
        }

        /// <summary>
        /// The kind an unreflected JSON value draws as when it is one field: a bool, an integer, a number, a string,
        /// or a list of two to four numbers (a vector). nullopt for null, an object and any other list.
        /// </summary>
        [[nodiscard]] std::optional<field_kind> json_leaf_kind(const core::json::value &value) noexcept {
            if (value.is_bool()) {
                return field_kind::BOOL;
            }
            if (value.is_integer()) {
                return field_kind::I64;
            }
            if (value.is_number()) {
                return field_kind::F64;
            }
            if (value.is_string()) {
                return field_kind::STRING;
            }
            if (!value.is_array() || value.size() < 2 || value.size() > 4) {
                return std::nullopt;
            }
            for (usize index = 0; index < value.size(); ++index) {
                if (!value[index].is_number()) {
                    return std::nullopt;
                }
            }
            constexpr std::array<field_kind, 3> VECTOR_KINDS = {field_kind::VEC2, field_kind::VEC3, field_kind::VEC4};
            return VECTOR_KINDS[value.size() - 2];
        }

        /// <summary>
        /// The kind a JSON value of which the caller knows 'known' draws as when it is one field: none for a list, the
        /// known kind where the value has that kind's shape, else json_leaf_kind's. JSON has no number for an infinity,
        /// so where the value is known to be a float its two spellings are one, never a text.
        /// </summary>
        [[nodiscard]] std::optional<field_kind> known_leaf_kind(
          const core::json::value &value,
          const json_member_info &known
        ) noexcept {
            if (known.list && value.is_array()) {
                return std::nullopt;
            }
            const std::string_view text = value.as_string();
            const bool infinite = (known.kind == field_kind::F32 || known.kind == field_kind::F64) &&
              (text == POSITIVE_INFINITY_TEXT || text == NEGATIVE_INFINITY_TEXT);
            const bool fits = known.kind == field_kind::ASSET_REF ? value.is_string() : value.is_number() || infinite;
            return known.kind.has_value() && fits ? known.kind : json_leaf_kind(value);
        }

        /// <summary>
        /// A list's summary in its group's values: "1 item", "3 items".
        /// </summary>
        [[nodiscard]] std::string items_text(usize count) {
            return std::format("{} {}", count, count == 1 ? "item" : "items");
        }

        /// <summary>
        /// The label of a list element's row or group: its index in brackets.
        /// </summary>
        [[nodiscard]] std::string element_label(usize index) {
            return std::format("[{}]", index);
        }

        /// <summary>
        /// How many components a value of 'kind' shows as a plain vector field with axis or channel tags, which an
        /// Alt + left click pins one by one (item 14e): 2 to 4 for a VEC2, VEC3 or VEC4 that is not a UV rect and not
        /// a colour drawn as a swatch (a colour with an infinite or NaN channel is drawn as numbers with channel tags,
        /// so it counts); 0 for everything else (a rotation, a colour swatch, a rect, a matrix, a transform), which
        /// pins whole.
        /// </summary>
        [[nodiscard]] usize plain_vector_components(
          field_kind kind,
          const property_draw_context &context,
          const core::json::document &value
        ) {
            std::array<f32, 4> channels = {};
            const auto swatch = [&](usize count) {
                const std::span<f32> shown = std::span<f32>(channels).first(count);
                (void) read_floats(value.root(), shown);
                return looks_like_colour(context) && all_finite(shown);
            };
            switch (kind) {
                case field_kind::VEC2:
                    return 2;
                case field_kind::VEC3:
                    return swatch(3) ? 0 : 3;
                case field_kind::VEC4:
                    return looks_like_corner_rect(context) || swatch(4) ? 0 : 4;
                default:
                    return 0;
            }
        }

        /// <summary>
        /// The component of a plain vector of 'components' drawn at 'line' that 'point' lands on (its tag or its
        /// field), as kit::vector_field arranges them; nullopt off the vector (the label, the status column).
        /// </summary>
        [[nodiscard]] std::optional<u8> vector_component_at(
          usize components,
          const kit::rect &line,
          const math::vec2 &point,
          const kit::token_set &tokens
        ) {
            if (components < 2 || point.y < line.min.y || point.y > line.max.y) {
                return std::nullopt;
            }
            const kit::row_arrangement placed = kit::arrange_vector(components, line, tokens);
            for (usize index = 0; index < components; ++index) {
                const f32 start = placed.box(index * 2).start;
                const f32 end = placed.box(index * 2 + 1).end();
                if (point.x >= start && point.x < end) {
                    return static_cast<u8>(index);
                }
            }
            return std::nullopt;
        }
    }

    u32 value_lines(core::reflect::field_kind kind, const core::reflect::field_info *field) noexcept {
        switch (kind) {
            case field_kind::MAT4:
                return 4;
            case field_kind::TRANSFORM:
                return 3;
            case field_kind::ENUM:
                return enum_lines(field != nullptr ? field->enumType : nullptr);
            default:
                return 1;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // field_walk

    property_drawer_registry::field_walk::field_walk(kit::property_section &target, const property_walk &walk) :
        path(walk.basePath),
        pointer(walk.basePointer),
        marks(walk.marks),
        entityName(walk.entityName),
        objects(walk.objects),
        missingObjects(walk.missingObjects),
        assetName(walk.assetName),
        assetKind(walk.assetKind),
        assetParts(walk.assetParts),
        section(&target),
        valueScope(walk.valueScope),
        nameStart(walk.nameBase.empty() ? walk.basePath.size() : walk.nameBase.size()),
        values(walk.values),
        basePath(walk.basePath.size()),
        project(walk.project),
        basePointer(walk.basePointer.size()),
        listEdit(walk.listEdit),
        listScope(walk.listScope) {}

    std::string_view property_drawer_registry::field_walk::field_name() const noexcept {
        std::string_view inner = std::string_view(path).substr(std::min(nameStart, path.size()));
        if (inner.starts_with('.')) {
            inner.remove_prefix(1);
        }
        return inner;
    }

    std::pair<usize, usize> property_drawer_registry::field_walk::enter_member(std::string_view name) {
        const std::pair<usize, usize> mark(path.size(), pointer.size());
        if (!path.empty()) {
            path += '.';
        }
        path += name;
        pointer += '/';
        // RFC 6901: '~' and '/' inside a key are escaped.
        for (const char character : name) {
            if (character == '~') {
                pointer += "~0";
            } else if (character == '/') {
                pointer += "~1";
            } else {
                pointer += character;
            }
        }
        return mark;
    }

    std::pair<usize, usize> property_drawer_registry::field_walk::enter_element(usize index) {
        const std::pair<usize, usize> mark(path.size(), pointer.size());
        std::format_to(std::back_inserter(path), "[{}]", index);
        std::format_to(std::back_inserter(pointer), "/{}", index);
        return mark;
    }

    void property_drawer_registry::field_walk::leave(std::pair<usize, usize> mark) noexcept {
        path.resize(mark.first);
        pointer.resize(mark.second);
    }

    property_field_marks property_drawer_registry::field_walk::marks_of(
      const core::reflect::field_info *field,
      bool container
    ) const {
        if (marks == nullptr || !marks->marks) {
            return {};
        }
        return marks->marks(here(field, container));
    }

    property_field property_drawer_registry::field_walk::here(
      const core::reflect::field_info *field,
      bool container
    ) const {
        property_field current = {};
        current.field = field;
        current.path = path;
        current.pointer = pointer;
        current.container = container;
        return current;
    }

    core::json::value property_drawer_registry::field_walk::reset_value() const {
        const auto start = values->defaults->at_pointer(std::string_view(pointer).substr(basePointer));
        return start.is_valid() ? start : emptyItem;
    }

    bool property_drawer_registry::field_walk::owns_action(const kit::property_row &row, bool pressed) const {
        auto &edit = *listEdit;
        const auto at = pressed ? kit::mouse_position() : std::nullopt;
        if (at && row.bounds().contains(*at) && !kit::any_popup_open() && edit.grip == 0) {
            // Capture only on the press. draw_list checks the snapshot and revision on each subsequent frame.
            edit = {};
            edit.choosing = true;
            edit.owner = item->owner;
            edit.from = itemIndex;
            edit.original = *items;
            edit.revision = objects != nullptr ? objects->revision : 0;
        }
        if (!edit.choosing || edit.owner != item->owner || edit.from != itemIndex) {
            kit::close_popup(COPY_NAME_MENU_KEY);
            return false;
        }
        // A row that scrolls out of view must not resume its action later. A paste owns the mouse until release.
        if (pressed || kit::mouse_down(kit::mouse_button::RIGHT) || kit::require_kit().edits().paste_row() != 0 ||
          row.menu_requested() || kit::is_popup_open(COPY_NAME_MENU_KEY)) {
            edit.frame = kit::require_kit().frame();
        }
        return true;
    }

    bool property_drawer_registry::field_walk::resets(const core::json::value &value, bool readOnly) const {
        if (readOnly || values == nullptr || values->defaults == nullptr) {
            return false;
        }
        const core::json::value start = reset_value();
        return start.is_valid() && (!same_json_value(value, start) ||
          (values->selection != nullptr && values->selection->difference(pointer).mixed));
    }

    std::string property_drawer_registry::field_walk::form_key() const {
        std::string key = values != nullptr ? std::string(values->formScope) : std::string();
        bool index = false;
        for (const char character : std::string_view(path).substr(basePath)) {
            index = index || character == '[';
            if (!index) {
                key += character;
            }
            index = index && character != ']';
        }
        return key;
    }

    property_drawer_registry::field_walk::menu_answer property_drawer_registry::field_walk::answer_menu(
      const row_clicks &clicks,
      const property_field &field,
      const property_field_marks &fieldMarks,
      const core::json::value &value,
      bool readOnly,
      std::span<const value_form> forms,
      std::string_view form,
      bool hdr
    ) const {
        std::optional<core::json::document> prepared = std::nullopt;
        const auto accepts = [this, &field, &prepared](const core::json::value &pasted) {
            if (!values->preparePaste) {
                return values->fits(field, pasted);
            }
            prepared = core::json::document::from_value(pasted);
            return values->preparePaste(field, *prepared) && values->fits(field, prepared->root());
        };
        std::function<bool(const core::json::value &)> fits = {};
        if (!readOnly && values != nullptr && values->fits) {
            fits = std::cref(accepts);
        }
        bool priority = false;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (values && values->priorityList && (field.pointer == "/priority" || field.pointer == "/order")) {
            for (const auto type : {priorities::kind::CAMERA, priorities::kind::OVERRIDE, priorities::kind::VOLUME,
              priorities::kind::SETTINGS, priorities::kind::SPRITE, priorities::kind::LINE, priorities::kind::TRAIL}) {
                if (values->formScope == priorities::component(type)) {
                    priority = true;
                    break;
                }
            }
        }
#endif
        const field_menu menu = {
            .name = field_name(),
            .marks = fieldMarks,
            .value = value,
            .resets = resets(value, readOnly),
            .fits = fits,
            .forms = forms,
            .form = form,
            .hdr = hdr,
            .priority = priority,
            .singleOnly = values != nullptr && values->selection != nullptr,
        };
        // Container menus have no enclosing value field to keep a pending Paste on its original selection.
        std::optional<kit::id_scope> targets = {};
        if (field.container && !valueScope.empty()) {
            targets.emplace(valueScope);
        }
        field_menu_reply reply = draw_field_menu(clicks, menu);
        if (reply.showPriority && values && values->priorityList) {
            *values->priorityList = values->formScope;
        }
        menu_answer answer = {};
        answer.pinChosen = reply.pin;
        if (!reply.form.empty()) {
            const auto fallback = default_form(*values, forms);
            values->chooseForm(form_key(), reply.form == fallback ? std::string_view() : reply.form);
        }
        if (reply.reset && menu.resets) {
            answer.value = core::json::document::from_value(reset_value());
            if (values->reset) {
                values->reset(field);
            }
        } else if (reply.pasted.has_value()) {
            answer.value = prepared.has_value() ? std::move(prepared) : std::move(reply.pasted);
            answer.rgbOnly = reply.colourChannels == 3;
        }
        return answer;
    }

    void property_drawer_registry::field_walk::pin_pressed(
      const core::reflect::field_info *field,
      bool container,
      std::optional<u8> component
    ) const {
        if (marks == nullptr || !marks->pinPressed) {
            return;
        }
        property_field current = here(field, container);
        current.component = component;
        marks->pinPressed(current);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // property_drawer_registry

    property_drawer_registry::property_drawer_registry() {
        install_defaults();
        mInstalled = true;
    }

    property_drawer_registry::~property_drawer_registry() = default;

    void property_drawer_registry::set(field_kind kind, draw_fn drawer) {
        const usize index = static_cast<usize>(kind);
        if (index >= static_cast<usize>(field_kind::COUNT)) {
            return;
        }
        mDrawers[index] = std::move(drawer);
        mReplaced[index] = mInstalled;
    }

    const draw_fn &property_drawer_registry::drawer(field_kind kind) const noexcept {
        const usize index = static_cast<usize>(kind);
        if (index >= static_cast<usize>(field_kind::COUNT) || !mDrawers[index]) {
            return mFallback;
        }
        return mDrawers[index];
    }

    bool property_drawer_registry::draw(
      field_kind kind,
      const property_draw_context &context,
      core::json::document &value
    ) const {
        const draw_fn &function = drawer(kind);
        if (!function) {
            return false;
        }
        return function(context, value);
    }

    property_row_reply property_drawer_registry::draw_row(
      kit::property_section &section,
      std::string_view key,
      field_kind kind,
      const property_draw_context &context,
      core::json::document &value,
      const property_field_marks &marks,
      std::string_view valueScope
    ) const {
        return draw_row_with(section, key, kind, context, value, marks, valueScope, nullptr, nullptr);
    }

    const module_drawer_entry *property_drawer_registry::module_drawer_of(const core::reflect::type_info *type) const {
        if (mModuleDrawers == nullptr || type == nullptr) {
            return nullptr;
        }
        return mModuleDrawers->find_drawer(type->name);
    }

    property_row_reply property_drawer_registry::draw_row_with(
      kit::property_section &section,
      std::string_view key,
      field_kind kind,
      const property_draw_context &context,
      core::json::document &value,
      const property_field_marks &marks,
      std::string_view valueScope,
      const module_drawer_entry *module,
      const field_walk *walk
    ) const {
        const bool hasMenu = walk != nullptr && !context.name.empty();
        auto *selection = walk != nullptr && walk->values != nullptr ? walk->values->selection : nullptr;
        const bool absent = selection != nullptr && selection->difference(walk->pointer).missing;
        kit::property_row_props props = {};
        props.label = context.label;
        props.hint = context.help;
        if (props.hint.empty() && context.field != nullptr) {
            props.hint = context.field->attributes.tooltip;
        }
        if (module == nullptr && kind == field_kind::ASSET_REF) {
            const std::optional<asset_kind> held = kind_of_value(context, value);
            props.valuesHint = held.has_value() && held->missing ? MISSING_ASSET_HINT : std::string_view();
        }
        props.marks = marks.marks;
        props.marks.differs = marks.marks.differs || (walk != nullptr && walk->resets(value.root(), context.readOnly));
        props.pinLabel = marks.pinLabel;
        props.changeLabel = marks.changeLabel;
        props.lines = context.choices != nullptr ? enum_lines(context.choices) : value_lines(kind, context.field);
        if (module == nullptr && kind == field_kind::ASSET_REF && context.assetParts != nullptr &&
          context.assetParts->picker != nullptr && context.assetType == asset_picker::TEXTURE) {
            props.lines = 2;
        }
        props.readOnly = context.readOnly || absent;
        props.valueClicks = hasMenu;
        props.pasteScope = valueScope;
        props.item = walk != nullptr ? walk->item : nullptr;
        // Read before the row claims Shift + left for Paste.
        const bool itemPress = props.item != nullptr &&
          (kit::mouse_clicked(kit::mouse_button::RIGHT) || (kit::mouse_clicked(kit::mouse_button::LEFT) &&
            kit::modifiers_held() == platform::key_modifier_flags::SHIFT));
        kit::property_row row(section, key, props);
        property_draw_context inner = context;
        // The row is the layout host while it lives: the drawer's fields land in its values slot.
        inner.row = &row;
        inner.takeFocus = props.item != nullptr && props.item->takeFocus;
        inner.marks = context.marks | row.field_marks();
        inner.persistedComponents = static_cast<u8>(context.persistedComponents | marks.persistedComponents);
        const usize kindIndex = static_cast<usize>(kind);
        const bool builtIn = module == nullptr && kindIndex < static_cast<usize>(field_kind::COUNT) &&
          !mReplaced[kindIndex];
        // The form a person chose, where the built-in drawer has more than one and the caller keeps the choice.
        std::span<const value_form> forms = {};
        bool hdr = false;
        if (hasMenu && builtIn && walk->values != nullptr && walk->values->form && walk->values->chooseForm) {
            forms = forms_of(kind, inner, value.root(), hdr);
        }
        if (!forms.empty()) {
            const std::string_view chosen = walk->values->form(walk->form_key());
            inner.form = displayed_form(forms, chosen, default_form(*walk->values, forms), hdr);
        }
        property_edit edit = {};
        if (selection != nullptr) {
            inner.readOnly = props.readOnly;
            prepare_edit(*selection, walk->path, walk->pointer, kind, valueScope, inner, value, edit);
        }
        std::optional<kit::id_scope> values = std::nullopt;
        if (!valueScope.empty()) {
            values.emplace(valueScope);
        }
        bool fromMenu = false;
        property_row_reply reply = {};
        if (module == nullptr) {
            const bool disabled = walk != nullptr && walk->values != nullptr && walk->values->disableFields;
            const kit::disabled_scope controls(disabled || absent);
            const bool layer = walk != nullptr && (walk->path == "conjure.physics.rigid_body.layer" ||
              walk->path == "conjure.physics.character_controller.layer");
            const bool group = walk != nullptr && walk->path == "conjure.audio.audio_source.group";
            if (builtIn && (layer || group) && walk->project != nullptr) {
                const auto lists = project_lists::read(*walk->project);
                reply.changed = lists.has_value() ? draw_project_choice(inner, value, lists.value(), layer)
                                                  : draw(kind, inner, value);
            } else {
                reply.changed = draw(kind, inner, value);
            }
        } else if (module->draw != nullptr && !context.readOnly) {
            reply.changed = module->draw(&row, &value, module->userData);
        } else if (module->draw != nullptr) {
            // Read only: the module draws a copy (its row's field marks say READ_ONLY), so nothing it does is kept.
            core::json::document shown = core::json::document::from_value(value.root());
            (void) module->draw(&row, &shown, module->userData);
        }
        reply.pinPressed = row.pin_pressed();
        if (hasMenu && (props.item == nullptr || walk->owns_action(row, itemPress))) {
            const property_field field = walk->here(context.field, false);
            field_walk::menu_answer answer =
              walk->answer_menu(clicks_of(row), field, marks, value.root(), props.readOnly, forms, inner.form, hdr);
            reply.pinPressed = reply.pinPressed || answer.pinChosen;
            if (answer.value.has_value()) {
                value = std::move(*answer.value);
                // The clipboard is already in RGB space, including when the row displays HSV.
                edit = {};
                if (selection != nullptr && answer.rgbOnly) {
                    edit.axes = 7;
                    (void) read_floats(value.root(), std::span(edit.entered).first(3));
                }
                fromMenu = true;
                reply.changed = true;
            }
        }
        // An Alt + left click on one component of a plain vector the built-in drawer drew pins that component alone.
        if (const std::optional<math::vec2> at = row.alt_pin_at(); reply.pinPressed && at.has_value() && builtIn) {
            reply.pinComponent = vector_component_at(
              plain_vector_components(kind, inner, value),
              row.line(0),
              *at,
              kit::require_kit().tokens()
            );
        }
        if (selection != nullptr) {
            if (!props.readOnly) {
                collect_edit(*selection, walk->path, walk->pointer, value, edit, reply.changed, fromMenu);
            }
            // The component stays intact. Only the selected member goes to component.set_many.
            reply.changed = false;
        }
        return reply;
    }

    bool property_drawer_registry::draw_object(
      const core::reflect::type_info &type,
      core::json::document &object,
      bool readOnly,
      kit::property_section &section,
      const property_walk &walk
    ) const {
        field_walk state(section, walk);
        return draw_fields(type, object, readOnly, state);
    }

    bool property_drawer_registry::draw_json(
      std::string_view label,
      core::json::document &value,
      bool readOnly,
      kit::property_section &section,
      const property_walk &walk
    ) const {
        field_walk state(section, walk);
        if (value.root().is_object() || (value.root().is_array() && !json_leaf_kind(value.root()).has_value())) {
            return draw_json_members(label, value, json_member_info{.readOnly = readOnly}, state, walk.member);
        }
        // A value that is no container is one row of its own: 'value' itself is not marked.
        property_draw_context context = {};
        context.label = std::string(label);
        context.readOnly = readOnly;
        context.entityName = walk.entityName;
        context.assetName = walk.assetName;
        context.assetKind = walk.assetKind;
        context.assetParts = walk.assetParts;
        const field_kind kind = json_leaf_kind(value.root()).value_or(field_kind::COUNT);
        const std::string_view key = state.pointer.empty() ? label : std::string_view(state.pointer);
        return draw_row(section, key, kind, context, value, {}, walk.valueScope).changed;
    }

    namespace {
        [[nodiscard]] bool joint_row(std::string_view name, const core::json::value &value) {
            if (name == "toWorld") {
                return value["other"].is_null() && !value["toWorld"].as_bool();
            }
            const auto drive = value["drive"].as_string("OFF");
            const auto kind = value["kind"].as_string("HINGE");
            const bool slider = kind == "SLIDER";
            const bool distance = kind == "DISTANCE";
            if (name == "otherAnchor" || name == "worldOffset") {
                return distance && (value["toWorld"].as_bool() == (name == "worldOffset"));
            }
            if (name == "minimumLength" || name == "maximumLength") {
                return distance;
            }
            if (name == "spring") {
                return distance && value["minimumLength"].as_f32() == value["maximumLength"].as_f32();
            }
            if (kind == "FIXED" || distance) {
                if (name == "frequency" || name == "damping") {
                    return distance && value["spring"].as_bool();
                }
                return name == "anchor" || name == "body" || name == "other" || name == "kind" ||
                  name == "collideConnected";
            }
            if (name == "minimumAngle" || name == "maximumAngle") {
                return !slider && value["limits"].as_bool();
            }
            if (name == "minimumTravel" || name == "maximumTravel") {
                return slider && value["limits"].as_bool();
            }
            if (name == "speed" || name == "angularSpeed") {
                return drive == "SPEED" && (slider == (name == "speed"));
            }
            if (name == "frequency" || name == "damping") {
                return drive == "SPRING";
            }
            return name != "maxForce" || drive != "OFF";
        }

        // A light shows the settings its type uses. Its place is its entity's, so it has no position row.
        [[nodiscard]] bool light_row(std::string_view name, const core::json::value &value) {
            const auto type = value["type"].as_string("POINT");
            if (name == "position") {
                return false;
            }
            if (name == "direction") {
                return type != "POINT";
            }
            if (name == "range" || name == "shadowResolution") {
                return type != "DIRECTIONAL";
            }
            if (name == "innerRange" || name == "attenuation") {
                return type == "POINT";
            }
            if (name == "falloff") {
                return type == "POINT" && value["attenuation"].as_string("NATURAL") == "SMOOTH";
            }
            return type == "SPOT" || (name != "innerConeRadians" && name != "outerConeRadians");
        }
    }

    bool property_drawer_registry::draw_fields(
      const core::reflect::type_info &type,
      core::json::document &object,
      bool readOnly,
      field_walk &walk
    ) const {
        if (type.name == skylight_rows::TYPE) {
            return draw_skylight_rows(type, object, readOnly, walk);
        }
        if (type.name == volume_rows::TYPE) {
            return draw_volume_rows(type, object, readOnly, walk);
        }
        bool changed = false;
        const bool joint = type.name == "conjure.physics.joint";
        const bool light = type.name == "conjure.renderer.light_data";
        const bool character = type.name == "conjure.physics.character_controller";
        const auto drawField = [&](const core::reflect::field_info &field) {
            if (field.attributes.hidden || (joint && !joint_row(field.name, object.root())) ||
                (light && !light_row(field.name, object.root()))) {
                return;
            }
            property_draw_context context = {};
            context.field = &field;
            context.label = display::field_title(field.name);
            if (type.name == "conjure.renderer.post_process") {
                if (field.name == "ssao") {
                    context.label = "Ambient Occlusion";
                } else if (field.name == "postProcess") {
                    context.label = "Post Process";
                }
            }
            if (field.name == "layer" && (type.name == "conjure.physics.rigid_body" ||
                type.name == "conjure.physics.character_controller")) {
                context.label = "Collision Layer";
            }
            if (type.name == "conjure.audio.audio_source" && field.name == "group") {
                context.label = "Sound Group";
            }
            if (light && field.name == "innerRange") {
                context.label = "Inner Range";
            }
            if (type.name == "conjure.renderer.particle_emitter" && field.name == "spreadRadians") {
                context.label = "Spread";
            }
            if (character) {
                if (field.name == "rideMovingGround") {
                    context.label = "Ride Moving Ground";
                } else if (field.name == "slideOnMovingGround") {
                    context.label = "Slide on Moving Ground";
                } else if (field.name == "counterSlide") {
                    context.label = "Counter Slide";
                } else if (field.name == "whenLeavingAPlatform") {
                    context.label = "When Leaving a Platform";
                }
            }
            if (joint) {
                // Each multiword joint label has two words, such as Max Force and World Offset.
                const auto space = context.label.find(' ');
                if (space != std::string::npos && space + 1 < context.label.size()) {
                    context.label[space + 1] = core::str::to_upper(context.label[space + 1]);
                }
            }
            const bool partner = joint && field.name == "other";
            if (partner && object.root()["other"].is_null()) {
                context.missingObject = !object.root()["toWorld"].as_bool();
                context.label = context.missingObject ? "Other (Missing)" : "Other (World)";
            }
            context.help = help::field_text(type, field);
            context.assetType = field.assetType;
            context.readOnly = readOnly || field.attributes.readOnly;
            context.entityName = walk.entityName;
            context.assetName = walk.assetName;
            context.assetKind = walk.assetKind;
            context.assetParts = walk.assetParts;
            const core::json::value member = object.root()[field.name];
            core::json::document value = core::json::document::from_value(member);
            if (!member.is_valid() && (field.kind == field_kind::F32 || field.kind == field_kind::F64)) {
                // A member the object does not hold copies as null, which a float drawer reads as NaN. Null means
                // NaN only where the object holds it: a missing float starts at zero like every other number.
                value = scalar(0.0);
            }
            const std::pair<usize, usize> mark = walk.enter_member(field.name);
            if ((joint || light) && walk.values != nullptr && walk.values->selection != nullptr) {
                // A setting such as a spot cone must apply to all the objects this edit would affect.
                const auto parent = std::string_view(walk.pointer).substr(0, mark.second);
                const bool shown = walk.values->selection->shown_by_all(walk.pointer, [&](const auto &sample) {
                    return joint ? joint_row(field.name, sample.root()) :
                      light_row(field.name, sample.at_pointer(parent));
                });
                if (!shown) {
                    walk.leave(mark);
                    return;
                }
            }
            bool fieldChanged = false;
            const module_drawer_entry *module =
              field.kind == field_kind::STRUCT ? module_drawer_of(field.structType) : nullptr;
            if (module != nullptr) {
                // A module draws the whole struct in one row (kit_drawer_desc).
                if (!value.root().is_object()) {
                    value = core::json::document::object();
                }
                fieldChanged = draw_leaf(field.kind, std::move(context), value, walk, &field, module);
            } else if (field.kind == field_kind::STRUCT && field.structType != nullptr) {
                kit::property_group_props props = {};
                props.label = context.label;
                props.hint = context.help;
                props.defaultOpen = true;
                fieldChanged = draw_group(&field, props, value, context.readOnly, walk, [&]() {
                    if (!value.root().is_object()) {
                        value = core::json::document::object();
                    }
                    return draw_fields(*field.structType, value, context.readOnly, walk);
                });
            } else if (field.kind == field_kind::ARRAY) {
                if (!value.root().is_array()) {
                    value = core::json::document::array();
                }
                const std::string detail = items_text(value.root().size());
                kit::property_group_props props = {};
                props.label = context.label;
                props.detail = detail;
                props.hint = context.help;
                props.defaultOpen = false;
                fieldChanged = draw_group(&field, props, value, context.readOnly, walk, [&]() {
                    return draw_elements(field, context, value, walk);
                });
            } else {
                fieldChanged = draw_leaf(field.kind, std::move(context), value, walk, &field);
            }
            walk.leave(mark);
            if (fieldChanged) {
                object.set(field.name, value);
                if (partner) {
                    object.set("toWorld", value.root().is_null());
                }
                changed = true;
            }
        };
        // The C# mirror fixes the reflected order. Put Slide beside Ride here, using this frame's choices.
        const auto *slide = character ? type.find_field("slideOnMovingGround") : nullptr;
        const auto *counter = character ? type.find_field("counterSlide") : nullptr;
        for (const core::reflect::field_info &field : type.fields) {
            if (&field == slide || &field == counter) {
                continue;
            }
            drawField(field);
            if (slide != nullptr && field.name == "rideMovingGround" && object.root()[field.name].as_bool(true)) {
                drawField(*slide);
                if (counter != nullptr && object.root()[slide->name].as_bool()) {
                    drawField(*counter);
                }
            }
        }
        return changed;
    }

    bool property_drawer_registry::draw_elements(
      const core::reflect::field_info &field,
      const property_draw_context &context,
      core::json::document &list,
      field_walk &walk
    ) const {
        bool changed = false;
        const bool structs = field.elementKind == field_kind::STRUCT && field.structType != nullptr;
        const module_drawer_entry *module = structs ? module_drawer_of(field.structType) : nullptr;
        const usize count = list.root().size();
        for (usize index = 0; index < count; ++index) {
            property_draw_context element = context;
            element.label = element_label(index);
            element.listLabel = context.label;
            core::json::document item = core::json::document::from_value(list.root()[index]);
            const std::pair<usize, usize> mark = walk.enter_element(index);
            bool itemChanged = false;
            if (module != nullptr) {
                // A module draws each element in one row (kit_drawer_desc).
                if (!item.root().is_object()) {
                    item = core::json::document::object();
                }
                itemChanged = draw_leaf(field.elementKind, std::move(element), item, walk, &field, module);
            } else if (structs) {
                kit::property_group_props props = {};
                props.label = element.label;
                props.hint = element.help;
                props.defaultOpen = true;
                itemChanged = draw_group(&field, props, item, context.readOnly, walk, [&]() {
                    if (!item.root().is_object()) {
                        item = core::json::document::object();
                    }
                    return draw_fields(*field.structType, item, context.readOnly, walk);
                });
            } else {
                itemChanged = draw_leaf(field.elementKind, std::move(element), item, walk, &field);
            }
            walk.leave(mark);
            if (itemChanged) {
                (void) list.set_pointer(std::format("/{}", index), item);
                changed = true;
            }
        }
        return changed;
    }

    bool property_drawer_registry::draw_json_members(
      std::string_view label,
      core::json::document &value,
      const json_member_info &known,
      field_walk &walk,
      const json_member_fn *member
    ) const {
        bool changed = false;
        if (value.root().is_array()) {
            // What is known of a list is known of its elements, each a value of its own: a vector in it draws as one.
            json_member_info element = known;
            element.list = false;
            const usize count = value.root().size();
            for (usize index = 0; index < count; ++index) {
                core::json::document item = core::json::document::from_value(value.root()[index]);
                const std::pair<usize, usize> mark = walk.enter_element(index);
                const bool itemChanged = draw_json_value(element_label(index), item, element, walk, label);
                walk.leave(mark);
                if (itemChanged) {
                    (void) value.set_pointer(std::format("/{}", index), item);
                    changed = true;
                }
            }
            return changed;
        }
        // Snapshot names before a write can invalidate the object iterator. A category has no path of its own:
        // the children's menus, pins and reveals still use their field paths.
        std::vector<std::pair<std::string, json_member_info>> entries = {};
        for (const core::json::member entry : value.root().members()) {
            json_member_info info = member != nullptr ? (*member)(entry.key) : json_member_info();
            info.readOnly = info.readOnly || known.readOnly;
            entries.emplace_back(entry.key, std::move(info));
        }
        for (usize first = 0; first < entries.size();) {
            usize end = first + 1;
            const auto &[name, info] = entries[first];
            std::optional<kit::property_group> heading = {};
            if (!info.category.empty()) {
                kit::property_group_props props = {};
                props.category = true;
                props.defaultOpen = true;
                props.label = info.category;
                while (end < entries.size() && entries[end].second.category == info.category) {
                    ++end;
                }
                for (usize i = first; i < end; ++i) {
                    const auto mark = walk.enter_member(entries[i].first);
                    props.revealChild = props.revealChild || walk.section->revealing(walk.pointer);
                    const auto status = walk.marks_of(nullptr, entries[i].second.list);
                    if (status.marks.changedByPlay) {
                        props.marks.changedByPlay = true;
                        props.changeLabel = status.changeLabel;
                    }
                    walk.leave(mark);
                }
                heading.emplace(*walk.section, std::format("#category/{}", name), props);
            }
            if (!heading || heading->open()) {
                for (usize i = first; i < end; ++i) {
                    const auto &[key, itemKnown] = entries[i];
                    core::json::document item = core::json::document::from_value(value.root()[key]);
                    const auto mark = walk.enter_member(key);
                    const bool itemChanged = draw_json_value(display::field_title(key), item, itemKnown, walk);
                    walk.leave(mark);
                    if (itemChanged) {
                        value.set(key, item);
                        changed = true;
                    }
                }
            }
            first = end;
        }
        return changed;
    }

    bool property_drawer_registry::draw_json_value(
      std::string_view label,
      core::json::document &value,
      const json_member_info &known,
      field_walk &walk,
      std::string_view listLabel
    ) const {
        const std::optional<field_kind> leafKind = known_leaf_kind(value.root(), known);
        const bool container = !leafKind.has_value() && (value.root().is_array() || value.root().is_object());
        property_draw_context context = {};
        context.label = std::string(label);
        context.listLabel = std::string(listLabel);
        context.readOnly = known.readOnly;
        context.choices = known.choices.has_value() ? &*known.choices : nullptr;
        context.entityName = walk.entityName;
        context.assetName = walk.assetName;
        context.assetKind = walk.assetKind;
        context.assetParts = walk.assetParts;
        context.assetType = known.assetType;
        context.help = known.help;
        context.range = known.range;
        if (!container) {
            // An unsubmitted number lives in the kit, before the Inspector has a draft to invalidate.
            std::optional<kit::id_scope> declaration = {};
            if (known.declaredType != 0) {
                declaration.emplace(known.declaredType);
            }
            // A null (or anything else without a field) shows its short text, read only.
            return draw_leaf(leafKind.value_or(field_kind::COUNT), std::move(context), value, walk, nullptr);
        }
        const std::string detail = value.root().is_array() ? items_text(value.root().size()) : std::string();
        kit::property_group_props props = {};
        props.label = label;
        props.hint = known.help;
        props.detail = detail;
        props.defaultOpen = true;
        return draw_group(nullptr, props, value, known.readOnly, walk, [&]() {
            return draw_json_members(label, value, known, walk);
        }, known.list && value.root().is_array() ? &known : nullptr);
    }

    void property_drawer_registry::field_walk::describe_drag(
      const json_member_info &known, const core::json::value &entry
    ) const {
        auto &edit = *listEdit;
        if (known.kind == field_kind::ENTITY) {
            const auto key = std::format("{}/{}", pointer, edit.from);
            property_draw_context context = {};
            context.entityName = entityName;
            context.objects = objects;
            context.missingObject = std::ranges::find(missingObjects, key) != missingObjects.end();
            const auto label = describe_object(context, entry);
            edit.title = label.title();
            edit.icon = label.icon();
            return;
        }
        if (known.choices) {
            edit.title = known.choices->format_value(entry.as_i64()).value_or("Unknown");
            if (edit.title.empty()) {
                edit.title = NO_REFERENCE;
            }
            return;
        }
        edit.title = entry.is_string() ? std::string(entry.as_string()) : core::json::to_string(entry);
        if (known.kind == field_kind::ASSET_REF) {
            if (assetKind && *assetKind) {
                edit.icon = (*assetKind)(edit.title).icon;
            }
            if (assetName && *assetName) {
                edit.title = (*assetName)(edit.title).value_or(edit.title);
            }
        }
        if (edit.title.empty()) {
            edit.title = element_label(edit.from);
        }
    }

    bool property_drawer_registry::draw_list(
      kit::property_group &group,
      const json_member_info &known,
      std::string_view label,
      core::json::document &value,
      field_walk &walk
    ) const {
        auto &edit = *walk.listEdit;
        const std::string owner =
          std::format("{}{}:{}:{}", walk.listScope, walk.pointer, known.elementType, known.assetType);
        const u64 frame = kit::require_kit().frame();
        const u64 revision = walk.objects != nullptr ? walk.objects->revision : 0;
        const usize count = value.root().size();
        if (edit.owner == owner) {
            // A shared item write updates the previous picture with the committed value. Read it
            // before this frame compares the list again. The game may have swapped two items since.
            const bool starting = edit.startCount != 0;
            if (starting && walk.values != nullptr && walk.values->selection != nullptr) {
                edit.original = walk.values->selection->lists[walk.pointer].items;
            }
            const bool stale = edit.original != value ||
              (starting ? count != edit.startCount : !edit.focusLast && edit.revision != revision);
            if (edit.frame + 1 != frame || !group.open() || stale) {
                edit = {};
            } else if (starting) {
                edit.startCount = 0;
                edit.committedList.clear();
                edit.revision = revision;
                walk.describe_drag(known, value.root()[edit.from]);
            }
        }
        if (edit.owner == owner && !edit.choosing) {
            edit.frame = frame;
        }
        bool append = group.added();
        core::json::document next = {};
        if (known.kind == field_kind::ENTITY) {
            if (const auto added = dropped_object(walk.objects, group.header())) {
                next = scalar(added->handle);
                append = true;
            }
        } else if (known.kind == field_kind::ASSET_REF) {
            property_draw_context target = {};
            target.label = label;
            target.assetType = known.assetType;
            target.assetKind = walk.assetKind;
            target.assetParts = walk.assetParts;
            const kit::id_scope destination(owner);
            if (const auto guid = list_asset_drop(group, target)) {
                next = scalar(std::string_view(*guid));
                append = true;
            }
        }

        const bool focus = edit.owner == owner && edit.focusLast;
        const bool texture = known.kind == field_kind::ASSET_REF && walk.assetParts != nullptr &&
          walk.assetParts->picker != nullptr && known.assetType == asset_picker::TEXTURE;
        const u32 lines = known.choices ? enum_lines(&*known.choices) : texture ? 2u : 1u;
        const auto range = group.list_rows(walk.pointer, count, lines, focus);
        // A shared edit relies on all objects still showing the same list. On one object a running
        // timer may change the value being typed over, but a resize can put another item at its index.
        const auto previousScope = walk.valueScope;
        std::string itemScope = {};
        if (walk.values != nullptr && walk.values->selection != nullptr) {
            auto &selection = *walk.values->selection;
            auto &picture = selection.lists[walk.pointer];
            if (picture.items != value) {
                picture.items = value;
                ++picture.version;
                const auto &path = selection.draft.path;
                if (path.starts_with(walk.path) && path.size() > walk.path.size() && path[walk.path.size()] == '[') {
                    selection.draft = {};
                }
            }
            itemScope = std::format("{}/{}", previousScope, picture.version);
        } else {
            itemScope = std::format("{}/length/{}", previousScope, count);
        }
        walk.valueScope = itemScope;
        bool changed = false;
        std::optional<usize> remove = {};
        json_member_info element = known;
        element.list = false;
        element.newItem.reset();
        const auto &session = kit::require_kit().edits();
        const auto drawItem = [&](usize index) {
            group.place_list_row(index);
            const u32 before = session.owner();
            kit::property_list_item controls = {};
            controls.owner = owner;
            controls.moving = edit.owner == owner && edit.grip != 0 && edit.from == index;
            controls.takeFocus = focus && index + 1 == count;
            auto item = core::json::document::from_value(value.root()[index]);
            const auto mark = walk.enter_element(index);
            walk.item = &controls;
            walk.items = &value;
            walk.itemIndex = index;
            walk.emptyItem = known.newItem->root();
            const bool written = draw_json_value(element_label(index), item, element, walk, label);
            walk.item = nullptr;
            walk.items = nullptr;
            walk.emptyItem = {};
            walk.leave(mark);
            if (session.owner() != 0 && session.owner() != before) {
                group.keep_list_edit(index);
            }
            if (written) {
                changed = value.set_pointer(std::format("/{}", index), item) || changed;
            }
            if (controls.takeFocus && edit.focusLast) {
                edit = {};
            }
            if (controls.remove) {
                remove = index;
            }
            if (controls.grip != 0) {
                edit = {};
                edit.owner = owner;
                edit.frame = frame;
                edit.grip = controls.grip;
                edit.from = index;
                edit.startCount = count;
            }
        };
        if (range.editing && *range.editing < range.first) {
            drawItem(*range.editing);
        }
        for (usize index = range.first; index < range.end; ++index) {
            drawItem(index);
        }
        if (range.editing && *range.editing >= range.end) {
            drawItem(*range.editing);
        }
        walk.valueScope = previousScope;
        // Include a field that committed later in the same draw, even in a row below the grip.
        if (edit.owner == owner && edit.startCount != 0 && (walk.values == nullptr || !walk.values->selection)) {
            edit.original = value;
            if (changed) {
                edit.committedList = walk.pointer;
            }
        }
        if (append) {
            value.push_back(next.root().is_null() ? *known.newItem : next);
            edit = {};
            // A Hierarchy drop on a folded heading appends quietly. Add still reveals the new item.
            if (!group.open() && known.kind == field_kind::ENTITY && !group.added() && !group.over_add()) {
                return true;
            }
            edit.owner = owner;
            edit.frame = frame;
            edit.focusLast = true;
            edit.original = value;
            return true;
        }
        // A boundary is an index in the original list. Inserting before or after the source is a no-op.
        // Without a move it lies past every index and past the end, so nothing is inserted.
        const usize noMove = count + 1;
        usize boundary = noMove;
        if (edit.owner == owner && edit.grip != 0 && edit.startCount == 0) {
            const std::optional<usize> carried = group.carry(edit.grip, edit.title, edit.icon);
            if (carried && !changed && *carried != edit.from && *carried != edit.from + 1) {
                boundary = *carried;
                remove = edit.from;
            }
            if (edit.grip == 0 || changed) {
                edit = {};
            }
        }
        if (!remove) {
            return changed;
        }
        core::json::document reordered = core::json::document::array();
        const auto moved = value.root()[*remove];
        usize index = 0;
        for (const auto entry : value.root()) {
            if (boundary == index) {
                reordered.push_back(moved);
            }
            if (index != *remove) {
                reordered.push_back(entry);
            }
            ++index;
        }
        if (boundary == count) {
            reordered.push_back(moved);
        }
        // An append above leaves existing indices intact. A bin shifts the tail, a move just the
        // intervening items. Include the source itself, even when it was the last item removed.
        if (walk.marks != nullptr && walk.marks->itemsShifted && reordered != value) {
            const usize first = std::min(*remove, boundary);
            const usize end = boundary != noMove ? std::max(*remove + 1, boundary) : count;
            walk.marks->itemsShifted(walk.here(nullptr, true), first, end);
        }
        value = std::move(reordered);
        return true;
    }

    bool property_drawer_registry::draw_group(
      const core::reflect::field_info *field,
      kit::property_group_props props,
      core::json::document &value,
      bool readOnly,
      field_walk &walk,
      const std::function<bool()> &body,
      const json_member_info *list
    ) const {
        auto *selection = walk.values != nullptr ? walk.values->selection : nullptr;
        const bool compared = selection != nullptr && value.root().is_array();
        readOnly = readOnly || (compared && selection->difference(walk.pointer).missing);
        const property_field_marks marks = walk.marks_of(field, true);
        props.marks = marks.marks;
        props.marks.differs = marks.marks.differs || walk.resets(value.root(), readOnly);
        props.pinLabel = marks.pinLabel;
        props.changeLabel = marks.changeLabel;
        props.valueClicks = true;
        props.pasteScope = walk.valueScope;
        // A replacement removes every index beyond its new end. Another selected object can
        // have a longer list than the one shown, so check its own pins through the entire tail.
        const auto replaced = [&](const core::json::document &next) {
            if (list != nullptr && next.root().is_array() && walk.marks != nullptr && walk.marks->itemsShifted) {
                const usize end = compared ? std::numeric_limits<usize>::max() : value.root().size();
                if (next.root().size() < end) {
                    walk.marks->itemsShifted(walk.here(field, true), next.root().size(), end);
                }
            }
        };
        if (compared && selection->difference(walk.pointer).mixed) {
            // A list with different contents has no common order to edit by index. Its menu
            // still replaces the whole list with the default or a compatible clipboard value.
            const kit::property_row row(*walk.section, walk.pointer, {
              .label = props.label, .hint = props.hint, .marks = props.marks, .valueClicks = true,
              .pasteScope = walk.valueScope,
            });
            std::string empty = {};
            const auto flags = kit::field_mark_flags::MIXED | kit::field_mark_flags::READ_ONLY;
            (void) kit::text_field(VALUE_KEY, empty, {.marks = flags}, row.line(0));
            const auto answer = walk.answer_menu(clicks_of(row), walk.here(field, true), marks, value.root(), readOnly);
            if (answer.value) {
                replaced(*answer.value);
                selection->replace(walk.path, walk.pointer, *answer.value);
            }
            return false;
        }
        const bool editableList = list != nullptr && !readOnly &&
          (walk.values == nullptr || !walk.values->disableFields);
        props.canAdd = editableList && list->newItem.has_value() && walk.listEdit != nullptr;
        props.emptyList = props.canAdd && value.root().size() == 0;
        props.actionScope = walk.listScope;
        if (props.canAdd && walk.listEdit->focusLast) {
            const auto &edit = *walk.listEdit;
            props.revealChild = edit.owner ==
              std::format("{}{}:{}:{}", walk.listScope, walk.pointer, list->elementType, list->assetType) &&
              edit.original == value;
        }
        kit::property_group group(*walk.section, walk.pointer, props);
        field_walk::menu_answer answer =
          walk.answer_menu(clicks_of(group), walk.here(field, true), marks, value.root(), readOnly);
        if (group.pin_pressed() || answer.pinChosen) {
            walk.pin_pressed(field, true);
        }
        bool changed = props.canAdd ? draw_list(group, *list, props.label, value, walk) : group.open() && body();
        if (editableList && list->kind == field_kind::ENTITY && !props.canAdd) {
            if (const auto added = dropped_object(walk.objects, group.header())) {
                value.push_back(added->handle);
                changed = true;
            }
        }
        if (answer.value.has_value()) {
            replaced(*answer.value);
            value = std::move(*answer.value);
            changed = true;
        }
        if (selection != nullptr && changed) {
            selection->replace(walk.path, walk.pointer, value);
            selection->writes.back().madeOfShown = !answer.value.has_value();
            return false;
        }
        return changed;
    }

    bool property_drawer_registry::draw_leaf(
      field_kind kind,
      property_draw_context context,
      core::json::document &value,
      field_walk &walk,
      const core::reflect::field_info *field,
      const module_drawer_entry *module
    ) const {
        const property_field_marks marks = walk.marks_of(field, false);
        // Keyed by its pointer, unique in the section; the label where the walk starts at the component's root.
        const std::string_view key = walk.pointer.empty() ? std::string_view(context.label) : walk.pointer;
        context.name = walk.field_name();
        if (kind == field_kind::ENTITY) {
            context.objects = walk.objects;
            context.missingObject = context.missingObject ||
              std::ranges::find(walk.missingObjects, walk.pointer) != walk.missingObjects.end();
        }
        const property_row_reply reply =
          draw_row_with(*walk.section, key, kind, context, value, marks, walk.valueScope, module, &walk);
        if (reply.changed && (kind == field_kind::ENTITY || kind == field_kind::ASSET_REF) && walk.objects != nullptr) {
            walk.objects->edited = true;
        }
        if (reply.pinPressed) {
            walk.pin_pressed(field, false, reply.pinComponent);
        }
        return reply.changed;
    }

    void property_drawer_registry::install_defaults() {
        set(field_kind::BOOL, &draw_bool);
        set(field_kind::I8, [](const property_draw_context &context, core::json::document &value) {
            return draw_signed<i8>(context, value);
        });
        set(field_kind::U8, [](const property_draw_context &context, core::json::document &value) {
            return draw_unsigned<u8>(context, value);
        });
        set(field_kind::I16, [](const property_draw_context &context, core::json::document &value) {
            return draw_signed<i16>(context, value);
        });
        set(field_kind::U16, [](const property_draw_context &context, core::json::document &value) {
            return draw_unsigned<u16>(context, value);
        });
        set(field_kind::I32, [](const property_draw_context &context, core::json::document &value) {
            return draw_signed<i32>(context, value);
        });
        set(field_kind::U32, [](const property_draw_context &context, core::json::document &value) {
            return draw_unsigned<u32>(context, value);
        });
        set(field_kind::I64, [](const property_draw_context &context, core::json::document &value) {
            return draw_signed<i64>(context, value);
        });
        set(field_kind::U64, [](const property_draw_context &context, core::json::document &value) {
            return draw_unsigned<u64>(context, value);
        });
        set(field_kind::F32, [](const property_draw_context &context, core::json::document &value) {
            return draw_number(context, value, true);
        });
        set(field_kind::F64, [](const property_draw_context &context, core::json::document &value) {
            return draw_number(context, value, false);
        });
        set(field_kind::STRING, &draw_string);
        set(field_kind::STRING_ID, &draw_name);
        set(field_kind::UUID, &draw_uuid);
        set(field_kind::VEC2, [](const property_draw_context &context, core::json::document &value) {
            return draw_vector<2>(context, value, false);
        });
        set(field_kind::VEC3, [](const property_draw_context &context, core::json::document &value) {
            return draw_vector<3>(context, value, looks_like_colour(context));
        });
        set(field_kind::VEC4, [](const property_draw_context &context, core::json::document &value) {
            if (looks_like_corner_rect(context)) {
                return draw_corner_rect(context, value);
            }
            return draw_vector<4>(context, value, looks_like_colour(context));
        });
        set(field_kind::QUAT, &draw_quat);
        set(field_kind::MAT4, &draw_mat4);
        set(field_kind::TRANSFORM, &draw_transform);
        set(field_kind::ENUM, &draw_enum);
        set(field_kind::ENTITY, &draw_entity);
        set(field_kind::ASSET_REF, &draw_asset);
        mFallback = &draw_fallback;
    }
}
