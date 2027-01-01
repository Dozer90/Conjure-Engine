#include "conjure/editor/kit/fields.h"

#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/views.h"
#include "editor/kit/colour_forms.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/number_math.h"
#include "editor/kit/typography.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The kit's fields (docs/design/04b_editor_widget_kit.md 3.16.4), on the shared edit session (graft 4, phase 0 memo).

namespace conjure::editor::kit {

    namespace {

        [[nodiscard]] bool has(field_mark_flags marks, field_mark_flags flag) noexcept {
            return (marks & flag) == flag;
        }

        /*-------------------------------------------------------------------*/
        // The frame every field paints

        /// <summary>
        /// The tokens a field was painted with.
        /// </summary>
        struct field_colours {
            colour_token fill = colour_token::SUNKEN;
            colour_token line = colour_token::CONTROL_LINE;
            colour_token text = colour_token::STRONG;
        };

        /// <summary>
        /// While it lives, keeps a field joined after the control on its left (number_field_props::joinedLeft) off the
        /// edge they share: the draw list is clipped to the right of the field's snapped left edge, where the control
        /// drew its own edge. Nothing for a field that is not joined. Cannot be copied or moved.
        /// </summary>
        class shared_edge_clip final {
            private:
                ImDrawList *mDrawList = nullptr;    // the clipped draw list; nullptr: nothing was pushed

            public:
                shared_edge_clip(const painter &paint, const rect &bounds, f32 line, bool joinedLeft) {
                    if (!joinedLeft || paint.draw_list() == nullptr) {
                        return;
                    }
                    mDrawList = paint.draw_list();
                    // Only the shared column and what lies left of it (a persisted ring's left side, which would cross
                    // the control) are taken away: the clip is otherwise the draw list's own.
                    const f32 edge = snap(bounds).min.x + line;
                    mDrawList->PushClipRect(ImVec2(edge, -FLT_MAX), ImVec2(FLT_MAX, FLT_MAX), true);
                }

                ~shared_edge_clip() {
                    if (mDrawList != nullptr) {
                        mDrawList->PopClipRect();
                    }
                }

                shared_edge_clip(const shared_edge_clip &) = delete;
                shared_edge_clip &operator=(const shared_edge_clip &) = delete;
                shared_edge_clip(shared_edge_clip &&) = delete;
                shared_edge_clip &operator=(shared_edge_clip &&) = delete;
        };

        /// <summary>
        /// Paints a field's frame for its look and marks: fill (clear when read-only), edge (detail::field_line),
        /// the persisted ring and the focus ring. 'text' is the value's colour at rest. A field joined after the
        /// control on its left paints none of its frame over the edge they share (the focus ring, outside the field,
        /// stays whole).
        /// </summary>
        field_colours paint_field_frame(
          widget_scope &scope,
          field_mark_flags marks,
          bool active,
          f32 radius,
          corner_flags corners,
          colour_token text,
          bool joinedLeft
        ) {
            const bool disabled = scope.disabled();
            const bool readOnly = has(marks, field_mark_flags::READ_ONLY);
            const item_state_flags look = scope.look();
            field_colours colours = {};
            colours.fill = readOnly ? colour_token::CLEAR : colour_token::SUNKEN;
            colours.line = colour_token::DISABLED_LINE;
            if (!disabled) {
                const bool invalid = has(marks, field_mark_flags::INVALID);
                colours.line = detail::field_line(look, active, invalid, has(marks, field_mark_flags::PERSISTED));
            }
            colours.text = text;
            if (readOnly) {
                colours.text = colour_token::MUTED;
            }
            if (disabled) {
                colours.text = colour_token::DISABLED_TEXT;
            }
            if (!scope.visible()) {
                return colours;
            }
            const painter paint = scope.paint();
            const rect &bounds = scope.bounds();
            const f32 line = scope.tokens().px(metric::LINE_WIDTH);
            {
                const shared_edge_clip clip(paint, bounds, line, joinedLeft);
                paint.fill(bounds, colours.fill, radius, corners);
                paint.stroke(bounds, colours.line, radius, line, corners);
                if (has(marks, field_mark_flags::PERSISTED)) {
                    paint.ring(bounds, colour_token::PERSIST_SOFT, radius, line, 0.0f, corners);
                }
            }
            detail::focus_ring(paint, look, bounds, radius, corners);
            return colours;
        }

        /// <summary>
        /// The colour a swatch of 'value' (a colour swatch, an asset slot's thumbnail) is filled with: the value, or
        /// while disabled the value's colour moved DISABLED_SWATCH_MIX towards panel with its alpha kept, so it recedes
        /// with the rest of a disabled column and stays recognisable (3.16.12).
        /// </summary>
        [[nodiscard]] theme_colour swatch_colour(const widget_scope &scope, const theme_colour &value) noexcept {
            if (!scope.disabled()) {
                return value;
            }
            // Only the colour dims: the panel is opaque, so mixing the alpha too would show a transparent value (drawn
            // as nothing while enabled) as a square of its hidden colour and make a translucent one denser.
            const theme_colour &panel = scope.tokens().colour(colour_token::PANEL);
            theme_colour dimmed = mix_theme_colours(value, panel, DISABLED_SWATCH_MIX);
            dimmed.a = value.a;
            return dimmed;
        }

        /// <summary>
        /// The vertical padding that centres a font's line in a field's height (ImGui draws an edited text at its
        /// frame's top plus FramePadding.y).
        /// </summary>
        [[nodiscard]] f32 edit_padding(const kit_context &kit, type_role role, f32 height) {
            const ImFont *font = kit.type().font(role);
            const f32 fontSize = font != nullptr ? font->FontSize : ImGui::GetFontSize();
            return std::max(0.0f, std::floor((height - fontSize) * 0.5f));
        }

        /// <summary>
        /// The share of a number field's padding its text may use before rounding: always on the right,
        /// and on the left too once the number doesn't fit otherwise. The code font's advances are snapped to whole
        /// pixels at each raster size, so a number that fits at 100 % (the mockup's "-1.25" in a 48 px vector
        /// component, 0.7 px to spare) outgrew the scaled text area by about a pixel at 125, 150 and 200 % (the phase 5
        /// goldens). The left half makes up for the space between a vector's components (GAP_VECTOR). The outer half
        /// stays clear of the edge.
        /// </summary>
        constexpr f32 NUMBER_TEXT_PADDING_ROOM = 0.5f;

        /// <summary>
        /// The 1/16 px the painter forgives a text measured for its rectangle (TEXT_FIT_TOLERANCE in paint.cpp).
        /// </summary>
        constexpr f32 NUMBER_FIT_TOLERANCE = 1.0f / 16.0f;

        /// <summary>
        /// Where a field shows its text: 'start' pixels in from the left (the padding, and a leading icon with its
        /// gap) to 'padding' pixels in from the right, the field's full height. Empty in a field narrower than its
        /// insets, which then shows no text and starts no text edit.
        /// </summary>
        [[nodiscard]] rect text_area_of(const rect &bounds, f32 start, f32 padding) noexcept {
            return rect{
              math::vec2(bounds.min.x + start, bounds.min.y),
              math::vec2(bounds.max.x - padding, bounds.max.y)
            };
        }

        /// <summary>
        /// The rectangle an edit draws in: from where the text starts to the inner side of the field's edge, so a
        /// scrolled text never covers the leading icon, the left padding or the edge. ImGui keeps the caret left of
        /// the frame's right edge, so the right padding shows text while an edit scrolls (as a stock field's does).
        /// </summary>
        [[nodiscard]] rect edit_clip(const rect &bounds, const rect &textArea, f32 line) noexcept {
            return rect{
              math::vec2(textArea.min.x, bounds.min.y + line),
              math::vec2(bounds.max.x - line, bounds.max.y - line)
            };
        }

        /// <summary>
        /// True when the left button went down this frame where ImGui's edit takes the click: on the field (its hover
        /// also settles the window, the hovered and active ids and the disabled state, as InputTextEx's does) and
        /// inside the frame TempInputText builds from the field's rectangle. ImGui computes that frame's far corner
        /// as the near one plus the size, which a rounding can put an ulp inside 'max'; a click there starts nothing,
        /// rather than an edit ImGui would never take (TempInputText asserts it took the item).
        /// </summary>
        [[nodiscard]] bool click_edits(const widget_scope &scope, const rect &bounds) {
            if (!scope.hovered() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                return false;
            }
            const ImVec2 corner(bounds.min.x, bounds.min.y);
            const ImVec2 size(bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y);
            return ImGui::IsMouseHoveringRect(corner, ImVec2(corner.x + size.x, corner.y + size.y));
        }

        /// <summary>
        /// True when a text field that is not being edited starts an edit this frame: a click on it, keyboard (or
        /// ActivateItemByID) activation while it has the navigation focus, or 'takeFocus'. InputTextEx takes an
        /// activation from navigation only with PreferInput or from the keyboard, so a navigation activation asks for
        /// input. A field without a text area ('editable' false) starts none: nothing of the edit could be seen.
        /// </summary>
        [[nodiscard]] bool edit_requested(
          const widget_scope &scope,
          const rect &bounds,
          bool editable,
          bool takeFocus
        ) {
            if (!editable || scope.disabled() || scope.id() == 0) {
                return false;
            }
            ImGuiContext &context = *ImGui::GetCurrentContext();
            if (takeFocus) {
                // As keyboard navigation would start it: InputTextEx takes the edit with the whole text selected, and
                // the focus. ImGui never clips the item it is activating, so a dialog's field starts its edit in the
                // frame the dialog appears, while ImGui still hides the new window to measure it.
                context.NavActivateId = scope.id();
                context.NavActivateFlags = ImGuiActivateFlags_PreferInput;
                return true;
            }
            if (!scope.visible()) {
                return false;
            }
            const bool clicked = click_edits(scope, bounds);
            const bool navigated = scope.id() != 0 && context.NavActivateId == scope.id();
            if (navigated) {
                context.NavActivateFlags |= ImGuiActivateFlags_PreferInput;
            }
            return clicked || navigated;
        }

        /// <summary>
        /// Lets go of an edit ImGui still holds for the field while the session does not: the session forgets its
        /// edit when the ImGui context changes, and ImGui would otherwise keep the item active, with its old text,
        /// while nothing draws the edit.
        /// </summary>
        void release_forgotten_edit(const edit_session &session, u32 id) {
            if (id != 0 && !session.owns(id) && ImGui::TempInputIsActive(id)) {
                ImGui::ClearActiveID();
            }
        }

        /*-------------------------------------------------------------------*/
        // Text fields

        /// <summary>
        /// What a text-valued field shows: its role and colours, its insets and its optional leading icon.
        /// </summary>
        struct text_look {
            std::string_view placeholder = {};
            std::string_view icon = {};
            std::string_view display = {};      // shown at rest instead of the value (a reference's name); empty: none
            std::string_view suffix = {};       // after the value at rest, in faint, never recorded
            type_role role = type_role::BODY;
            type_role displayRole = type_role::BODY;
            std::optional<type_role> placeholderRole = std::nullopt;    // nullopt: role
            colour_token text = colour_token::STRONG;
            std::optional<colour_token> restText = std::nullopt;    // at rest instead of 'text', read only too
            colour_token iconColour = colour_token::FAINT;  // a search icon is a hint; a reference's icon is muted
            field_mark_flags marks = field_mark_flags::NONE;
            metric radius = metric::RADIUS_FIELD;
            metric padding = metric::PAD_FIELD;
            metric iconSize = metric::ICON_SMALL;
            f32 tail = 0.0f;                    // right end of the frame occupied by an action
            corner_flags corners = corner_flags::ALL;
            bool takeFocus = false;
            bool live = false;                  // the value follows the edit's text as it is typed (a filter)
            bool unbounded = false;             // the edit takes a text of any length (edit_session::begin)
        };

        /// <summary>
        /// Paints a text field's suffix straight after its value, cut where the text area ends; nothing where the
        /// value leaves no room for it. It goes to no frame record: the field's text there is its value alone.
        /// </summary>
        void paint_suffix(
          const widget_scope &scope,
          const text_look &look,
          std::string_view value,
          const rect &textArea,
          colour_token ink
        ) {
            if (look.suffix.empty()) {
                return;
            }
            kit_context &kit = scope.kit();
            const f32 start = textArea.min.x + kit.metrics().measure(look.role, value).x;
            if (start >= textArea.max.x) {
                return;
            }
            const painter unrecorded(*scope.paint().draw_list(), kit);
            unrecorded.text_in(look.role, rect{math::vec2(start, textArea.min.y), textArea.max}, ink, look.suffix);
        }

        edit_result edit_text(widget_scope &scope, std::string &value, const text_look &look, const char *label) {
            kit_context &kit = scope.kit();
            edit_session &session = kit.edits();
            const token_set &tokens = kit.tokens();
            const u32 id = scope.id();
            rect bounds = scope.bounds();
            bounds.max.x -= look.tail;
            const f32 padding = tokens.px(look.padding);
            const f32 icon = look.icon.empty() ? 0.0f : tokens.px(look.iconSize);
            const f32 start = icon > 0.0f ? padding + icon + tokens.px(metric::GAP_ROW) : padding;
            const rect textArea = text_area_of(bounds, start, padding);
            const bool mixed = has(look.marks, field_mark_flags::MIXED);
            edit_result result = {};
            (void) session.collect(id, value, result);
            release_forgotten_edit(session, id);
            bool editing = session.owns(id);
            // Values that differ in a field nobody may change leave no text to select or to copy.
            const bool closed = mixed && has(look.marks, field_mark_flags::READ_ONLY);
            if (!editing && !closed && edit_requested(scope, bounds, !textArea.empty(), look.takeFocus)) {
                // Mixed values have no one text to start from: the edit starts empty, so Enter on it changes nothing.
                session.begin(id, mixed ? std::string_view() : std::string_view(value), look.unbounded);
                result.started = true;
                editing = true;
            }

            const f32 radius = tokens.px(look.radius);
            field_colours colours = paint_field_frame(
              scope,
              look.marks,
              editing,
              radius,
              look.corners,
              look.text,
              false
            );
            if (look.restText.has_value() && !editing && !scope.disabled()) {
                colours.text = *look.restText;
            }
            scope.describe(colours.fill, colours.line, colours.text, look.role);
            const painter paint = scope.paint();
            // The hints (the search icon, the placeholder, the mixed mark) are faint, and dimmed with the rest of a
            // disabled field.
            const colour_token hint = scope.disabled() ? colour_token::DISABLED_TEXT : colour_token::FAINT;
            if (icon > 0.0f && scope.visible()) {
                const colour_token iconInk = scope.disabled() ? colour_token::DISABLED_TEXT : look.iconColour;
                const math::vec2 corner(bounds.min.x + padding, centre_in(bounds.min.y, bounds.height(), icon));
                paint.icon(look.icon, corner, icon, iconInk);
            }
            const bool shownEmpty = value.empty() && look.display.empty();
            const bool empty = editing ? session.buffer().empty() : shownEmpty;
            if (empty && !look.placeholder.empty() && !(mixed && !editing) && scope.visible()) {
                paint.text_in(look.placeholderRole.value_or(look.role), textArea, hint, look.placeholder);
            }
            if (!editing) {
                if (scope.hovered() && !closed && !textArea.empty() &&
                    ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
                }
                if (mixed) {
                    // The mark stands for the values; the value given is still recorded.
                    if (scope.visible()) {
                        paint_mixed_mark(paint, textArea, hint);
                    }
                    kit.record().append_text(scope.record_index(), value);
                } else if (!look.display.empty() && scope.visible()) {
                    paint.text_in(look.displayRole, textArea, colours.text, look.display);
                } else if (!value.empty() && scope.visible()) {
                    paint.text_in(look.role, textArea, colours.text, value);
                    paint_suffix(scope, look, value, textArea, hint);
                }
                return result;
            }

            // ImGui edits up to any trailing action. Its click, hover and caret placement cover the padding and the
            // icon, with its text where the kit's starts, in the role's font and colour, its own frame invisible. A
            // field that lost its text area ends the edit (an empty frame does), as one that never had it starts none.
            const i32 flags = has(look.marks, field_mark_flags::READ_ONLY) ? ImGuiInputTextFlags_ReadOnly : 0;
            const math::vec2 inset(start, edit_padding(kit, look.role, bounds.height()));
            const f32 line = tokens.px(metric::LINE_WIDTH);
            const edit_result step = session.edit(
              textArea.empty() ? rect{} : bounds,
              id,
              label,
              flags,
              kit.type().font(look.role),
              inset,
              value,
              paint.packed(colours.text),
              edit_clip(bounds, textArea, line),
              &kit.type(),
              look.role
            );
            result.changed = step.changed;
            result.committed = result.committed || step.committed;
            result.cancelled = result.cancelled || step.cancelled;
            result.submitted = step.submitted;
            if (look.live && step.changed && !has(look.marks, field_mark_flags::READ_ONLY)) {
                // A filter narrows as it is typed: the value takes each change and keeps it when the edit ends, but
                // Escape puts back the text the edit started from (ImGui restores it into the buffer and reports the
                // change), so the filter goes back to what it was, as ImGui's own field did.
                value.assign(session.buffer());
            }
            return result;
        }

        /*-------------------------------------------------------------------*/
        // Number fields

        template <typename ValueType>
        struct number_traits;

        template <>
        struct number_traits<f64> {
            static constexpr ImGuiDataType TYPE = ImGuiDataType_Double;
            static constexpr bool SINGLE = false;
        };

        template <>
        struct number_traits<f32> {
            static constexpr ImGuiDataType TYPE = ImGuiDataType_Float;
            static constexpr bool SINGLE = true;
        };

        // The integer types carry no SINGLE: number_text writes their digits without format_number.
        template <>
        struct number_traits<i64> {
            static constexpr ImGuiDataType TYPE = ImGuiDataType_S64;
        };

        template <>
        struct number_traits<i32> {
            static constexpr ImGuiDataType TYPE = ImGuiDataType_S32;
        };

        template <>
        struct number_traits<u64> {
            static constexpr ImGuiDataType TYPE = ImGuiDataType_U64;
        };

        /// <summary>
        /// A 64-bit float as a value of a float field's type, rounded to the nearest single as IEEE 754 does, without
        /// ever casting a value beyond the single's range (undefined behaviour): one less than FLT_MAX plus half its
        /// ulp rounds to FLT_MAX, so "3.4028235e38", FLT_MAX's own shortest text, reads back as FLT_MAX; from there on
        /// it is the infinity (the tie goes to the even significand, which lies past FLT_MAX). Integer fields never
        /// pass through a float.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] ValueType from_f64(f64 value) noexcept {
            static_assert(std::is_floating_point_v<ValueType>, "integer fields keep their values in integers");
            if constexpr (std::is_same_v<ValueType, f32>) {
                constexpr f64 SINGLE_MAX = static_cast<f64>(FLT_MAX);
                constexpr f64 SINGLE_OVERFLOW = 0x1.ffffffp127;     // 2^128 - 2^103: FLT_MAX plus half its ulp
                const f64 magnitude = std::abs(value);
                if (std::isfinite(value) && magnitude > SINGLE_MAX) {
                    const f32 rounded = magnitude < SINGLE_OVERFLOW ? FLT_MAX : std::numeric_limits<f32>::infinity();
                    return value > 0.0 ? rounded : -rounded;
                }
                return static_cast<f32>(value);
            } else {
                return value;
            }
        }

        /// <summary>
        /// True when two values of a field are the same value: NaN never equals itself, but a NaN dragged or put back
        /// is no change.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] bool same_value(ValueType left, ValueType right) noexcept {
            if constexpr (std::is_floating_point_v<ValueType>) {
                return left == right || (std::isnan(left) && std::isnan(right));
            } else {
                return left == right;
            }
        }

        /// <summary>
        /// A value held within a float field's limits (each applied on its own, so crossed limits never assert).
        /// </summary>
        [[nodiscard]] f64 within_limits(f64 value, const number_field_props &props) noexcept {
            if (value < props.minimum) {
                value = props.minimum;
            }
            if (value > props.maximum) {
                value = props.maximum;
            }
            return value;
        }

        /// <summary>
        /// One past an integer type's largest value, 2 to the power of its value bits: exact as a double, where the
        /// largest value itself (2^63 - 1) is not.
        /// </summary>
        template <typename IntegerType>
        [[nodiscard]] f64 integer_end() noexcept {
            return std::ldexp(1.0, std::numeric_limits<IntegerType>::digits);
        }

        /// <summary>
        /// A field's lower limit as a whole number of an integer type: the least one at or above it, the type's
        /// lowest for no limit (infinite or NaN) or one below the type's range, its largest for one above it.
        /// </summary>
        template <typename IntegerType>
        [[nodiscard]] IntegerType integer_minimum(f64 minimum) noexcept {
            constexpr IntegerType LOWEST = std::numeric_limits<IntegerType>::lowest();
            constexpr IntegerType HIGHEST = std::numeric_limits<IntegerType>::max();
            if (!(minimum > static_cast<f64>(LOWEST))) {
                return LOWEST;
            }
            const f64 whole = std::ceil(minimum);
            if (!(whole < integer_end<IntegerType>())) {
                return HIGHEST;
            }
            return static_cast<IntegerType>(whole);
        }

        /// <summary>
        /// A field's upper limit as a whole number of an integer type: the greatest one at or below it, the type's
        /// largest for no limit (infinite or NaN) or one above the type's range, its lowest for one below it.
        /// </summary>
        template <typename IntegerType>
        [[nodiscard]] IntegerType integer_maximum(f64 maximum) noexcept {
            constexpr IntegerType LOWEST = std::numeric_limits<IntegerType>::lowest();
            constexpr IntegerType HIGHEST = std::numeric_limits<IntegerType>::max();
            if (!(maximum < integer_end<IntegerType>())) {
                return HIGHEST;
            }
            const f64 whole = std::floor(maximum);
            if (!(whole > static_cast<f64>(LOWEST))) {
                return LOWEST;
            }
            return static_cast<IntegerType>(whole);
        }

        /// <summary>
        /// The text of a number field's value (format_number, or the integer's digits).
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] std::string_view number_text(
          ValueType value,
          const number_field_props &props,
          std::span<char> buffer
        ) noexcept {
            if constexpr (std::is_integral_v<ValueType>) {
                const std::to_chars_result written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
                if (written.ec != std::errc()) {
                    return {};
                }
                return std::string_view(buffer.data(), static_cast<usize>(written.ptr - buffer.data()));
            } else {
                return format_number(static_cast<f64>(value), props.decimals, number_traits<ValueType>::SINGLE, buffer);
            }
        }

        /// <summary>
        /// The text a number field's integer edit accepts: decimal digits with a sign (a leading '+' before a digit),
        /// read exactly whatever their size, or a number with a point or an exponent that is whole and below 2^53 in
        /// size, where every double is exactly the integer that was written.
        /// </summary>
        [[nodiscard]] std::optional<i64> parse_integer(std::string_view text) noexcept {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
                text.remove_prefix(1);
            }
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
                text.remove_suffix(1);
            }
            std::string_view digits = text;
            const bool signedDigit = digits.size() > 1 && std::isdigit(static_cast<unsigned char>(digits[1])) != 0;
            if (signedDigit && digits.front() == '+') {
                digits.remove_prefix(1);
            }
            i64 value = 0;
            const std::from_chars_result read = std::from_chars(digits.data(), digits.data() + digits.size(), value);
            if (!digits.empty() && read.ec == std::errc() && read.ptr == digits.data() + digits.size()) {
                return value;
            }
            // The text as it was typed: parse_number applies the one leading '+' the rule allows.
            const std::optional<f64> number = parse_number(text);
            if (!number.has_value() || !std::isfinite(*number) || std::trunc(*number) != *number) {
                return std::nullopt;
            }
            // From 2^53 a double stands for several integers (9007199254740993 reads as 2^53), so it is refused
            // rather than written as another number than the one typed.
            constexpr f64 EXACT_LIMIT = 9007199254740992.0;
            if (!(std::abs(*number) < EXACT_LIMIT)) {
                return std::nullopt;
            }
            return static_cast<i64>(*number);
        }

        /// <summary>
        /// The text a number field's unsigned edit accepts: decimal digits (one leading '+' before a digit), read
        /// exactly whatever their size, or a number with a point or an exponent that is whole, not negative and below
        /// 2^53. A negative number is refused (a minus sign on zero reads as zero).
        /// </summary>
        [[nodiscard]] std::optional<u64> parse_unsigned(std::string_view text) noexcept {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
                text.remove_prefix(1);
            }
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
                text.remove_suffix(1);
            }
            std::string_view digits = text;
            const bool signedDigit = digits.size() > 1 && std::isdigit(static_cast<unsigned char>(digits[1])) != 0;
            if (signedDigit && digits.front() == '+') {
                digits.remove_prefix(1);
            }
            u64 value = 0;
            const std::from_chars_result read = std::from_chars(digits.data(), digits.data() + digits.size(), value);
            if (!digits.empty() && read.ec == std::errc() && read.ptr == digits.data() + digits.size()) {
                return value;
            }
            const std::optional<f64> number = parse_number(text);
            if (!number.has_value() || !std::isfinite(*number) || std::trunc(*number) != *number || *number < 0.0) {
                return std::nullopt;
            }
            constexpr f64 EXACT_LIMIT = 9007199254740992.0;
            if (!(*number < EXACT_LIMIT)) {
                return std::nullopt;
            }
            return static_cast<u64>(*number);
        }

        /// <summary>
        /// What a sum comes to in an integer field, rounded to the nearest whole number, halves away from zero.
        /// nullopt for a text that is no sum, and for one that meets a number from 2^53 on, its own value included: a
        /// double stands for several integers there, so the sum could end as another integer than the right one.
        /// </summary>
        [[nodiscard]] std::optional<f64> whole_sum(std::string_view text, f64 own, std::string_view unit) noexcept {
            constexpr f64 EXACT_LIMIT = 9007199254740992.0;
            const std::optional<f64> sum = detail::work_out(text, own, unit, EXACT_LIMIT);
            return sum.has_value() ? std::optional<f64>(std::round(*sum)) : std::nullopt;
        }

        /// <summary>
        /// The number the dash stands for in a float field: the one the field shows. A single is the shortest decimal
        /// that names it, 1.1 and not the 1.10000002 it is as a double.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] f64 own_number(ValueType value) noexcept {
            const f64 widened = static_cast<f64>(value);
            if constexpr (std::is_same_v<ValueType, f32>) {
                std::array<char, 32> buffer = {};
                return parse_number(format_number(widened, -1, true, buffer)).value_or(widened);
            } else {
                return widened;
            }
        }

        /// <summary>
        /// Writes a committed text to a number field's value: a plain number parsed, any other text worked out as a
        /// sum over the value (number_math.h), held within the limits (a NaN only when there are none). False when the
        /// text is neither, or comes to nothing the field's type holds. A plain integer stays a 64-bit integer
        /// throughout, so every value the type holds is reached exactly.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] bool apply_number_text(std::string_view text, ValueType &value, const number_field_props &props) {
            const std::string_view plain = detail::without_unit(text, props.unit);
            if constexpr (std::is_unsigned_v<ValueType>) {
                // Unsigned values stay unsigned: past i64's range a signed path would refuse or wrap them.
                std::optional<u64> parsed = parse_unsigned(plain);
                if (!parsed.has_value()) {
                    const std::optional<f64> sum = whole_sum(text, static_cast<f64>(value), props.unit);
                    if (!sum.has_value() || *sum < 0.0) {
                        return false;
                    }
                    parsed = static_cast<u64>(*sum);
                }
                u64 number = *parsed;
                const u64 lower = integer_minimum<u64>(props.minimum);
                const u64 upper = integer_maximum<u64>(props.maximum);
                if (number < lower) {
                    number = lower;
                }
                if (number > upper) {
                    number = upper;
                }
                if (number > static_cast<u64>(std::numeric_limits<ValueType>::max())) {
                    return false;
                }
                value = static_cast<ValueType>(number);
                return true;
            } else if constexpr (std::is_integral_v<ValueType>) {
                std::optional<i64> parsed = parse_integer(plain);
                if (!parsed.has_value()) {
                    const std::optional<f64> sum = whole_sum(text, static_cast<f64>(value), props.unit);
                    if (!sum.has_value()) {
                        return false;
                    }
                    parsed = static_cast<i64>(*sum);
                }
                // Each limit on its own, as for floats, so crossed limits never assert.
                i64 number = *parsed;
                const i64 lower = integer_minimum<i64>(props.minimum);
                const i64 upper = integer_maximum<i64>(props.maximum);
                if (number < lower) {
                    number = lower;
                }
                if (number > upper) {
                    number = upper;
                }
                // A value the type cannot hold is refused rather than wrapped or saturated without notice.
                constexpr i64 TYPE_LOWEST = static_cast<i64>(std::numeric_limits<ValueType>::lowest());
                constexpr i64 TYPE_HIGHEST = static_cast<i64>(std::numeric_limits<ValueType>::max());
                if (number < TYPE_LOWEST || number > TYPE_HIGHEST) {
                    return false;
                }
                value = static_cast<ValueType>(number);
                return true;
            } else {
                const std::optional<f64> parsed = parse_number(plain);
                if (!parsed.has_value()) {
                    constexpr f64 NO_LIMIT = std::numeric_limits<f64>::infinity();
                    const std::optional<f64> sum = detail::work_out(text, own_number(value), props.unit, NO_LIMIT);
                    if (!sum.has_value()) {
                        return false;
                    }
                    // A sum past a single's range is refused. A plain number there is written as an infinity.
                    const ValueType result = from_f64<ValueType>(within_limits(*sum, props));
                    if (!std::isfinite(result)) {
                        return false;
                    }
                    value = result;
                    return true;
                }
                f64 number = *parsed;
                const bool limited = std::isfinite(props.minimum) || std::isfinite(props.maximum);
                if (std::isnan(number)) {
                    if (limited) {
                        return false;
                    }
                } else {
                    number = within_limits(number, props);
                }
                value = from_f64<ValueType>(number);
                return true;
            }
        }

        /// <summary>
        /// Starts the drag slot of a number field from its value, exactly (an integer as an integer).
        /// </summary>
        template <typename ValueType>
        void start_drag(edit_session &session, u32 id, ValueType value) noexcept {
            if constexpr (std::is_integral_v<ValueType>) {
                session.begin_drag(id, static_cast<i64>(value));
            } else {
                session.begin_drag(id, static_cast<f64>(value));
            }
        }

        /// <summary>
        /// The value the field's drag started from, in the field's type (a single went in as a double, exactly).
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] ValueType drag_start_of(const edit_session &session) noexcept {
            if constexpr (std::is_integral_v<ValueType>) {
                return static_cast<ValueType>(session.integer_drag_start());
            } else {
                return static_cast<ValueType>(session.drag_start());
            }
        }

        /// <summary>
        /// Ends a number field's text edit when 'ended' says it ended: a committed text that parses or can be worked
        /// out is written, anything else cancels, and so does the lone dash that stands for the value it has. A row
        /// that edits several objects may refuse the text too (typed_text_reader). An edit that went on from a
        /// keyboard tweak (Space, the arrows, then Enter) ends the tweak too, as one transaction from the tweak's start
        /// value: Escape puts that value back, and otherwise the value as it stands commits when it differs from that
        /// start. What a tweak reaches goes to every object, so a text that ends it is worked out once, over that
        /// value.
        /// </summary>
        template <typename ValueType>
        void end_number_edit(
          edit_session &session,
          u32 id,
          const edit_result &ended,
          std::string_view text,
          ValueType &value,
          const number_field_props &props,
          edit_result &result
        ) {
            if (!ended.committed && !ended.cancelled) {
                return;
            }
            const bool kept = ended.committed && detail::is_own_value(text);
            ValueType typed = value;
            const bool written = ended.committed && !kept && apply_number_text(text, typed, props) &&
              (session.dragging(id) || session.takes_typed(text));
            if (written) {
                value = typed;
            }
            result.refused = ended.committed && !written && !kept;
            if (!session.dragging(id)) {
                if (written) {
                    result.committed = true;
                } else {
                    result.cancelled = true;
                }
                return;
            }
            const ValueType start = drag_start_of<ValueType>(session);
            session.end_drag();
            session.report_drag(false);     // the text is the end of the tweak's own edit
            if (!written && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                value = start;
                result.changed = true;
                result.cancelled = true;
                return;
            }
            if (same_value(value, start)) {
                result.cancelled = true;
            } else {
                result.committed = true;
            }
        }

        /// <summary>
        /// How wide a number and its unit are, as paint_number_text sets them.
        /// </summary>
        [[nodiscard]] f32 number_text_width(const text_metrics &metrics, std::string_view text, std::string_view unit) {
            const f32 value = metrics.measure(type_role::MONO, text).x;
            if (unit.empty()) {
                return value;
            }
            const f32 space = unit == ANGLE_UNIT ? 0.0f : metrics.measure(type_role::MONO, " ").x;
            return value + space + metrics.measure(type_role::MONO, unit).x;
        }

        /// <summary>
        /// Paints a number field's text at rest and, where the text and its unit both fit, the unit after it in muted
        /// (dimmed while disabled): a value is never cut for its unit, which is left out instead. One space (a code
        /// cell) parts a unit from its number, as every number and its unit read in the editor ("13 px", "0.05 ms",
        /// "123 %", 3.16.12), but the degree sign of an angle, which joins it ("90°") as SI writes it.
        /// </summary>
        void paint_number_text(
          const painter &paint,
          const text_metrics &metrics,
          const rect &textArea,
          colour_token colour,
          std::string_view text,
          std::string_view unit,
          bool disabled
        ) {
            if (unit.empty()) {
                paint.text_in(type_role::MONO, textArea, colour, text);
                return;
            }
            const f32 value = metrics.measure(type_role::MONO, text).x;
            const f32 space = unit == ANGLE_UNIT ? 0.0f : metrics.measure(type_role::MONO, " ").x;
            const f32 suffix = metrics.measure(type_role::MONO, unit).x;
            if (value + space + suffix > textArea.width() + NUMBER_FIT_TOLERANCE) {
                paint.text_in(type_role::MONO, textArea, colour, text);
                return;
            }
            const f32 split = textArea.min.x + value;
            paint.text_in(type_role::MONO, rect{textArea.min, math::vec2(split, textArea.max.y)}, colour, text);
            const f32 unitStart = split + space;
            const rect unitArea{math::vec2(unitStart, textArea.min.y), math::vec2(unitStart + suffix, textArea.max.y)};
            const colour_token unitColour = disabled ? colour_token::DISABLED_TEXT : colour_token::MUTED;
            paint.text_in(type_role::MONO, unitArea, unitColour, unit);
        }

        /// <summary>
        /// Moves the value of the active number field 'id' as ImGui's drags do: by the pointer's way times the speed,
        /// or by the Left and Right arrows of a keyboard tweak, within the limits. Ends its activation when the button
        /// that held it is up. True when it wrote another value.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] bool scrub_number(u32 id, ValueType &value, const number_field_props &props) {
            ValueType minimum = {};
            ValueType maximum = {};
            const ValueType *lower = nullptr;
            const ValueType *upper = nullptr;
            // Drag precision can exceed the displayed digits without rounding the editable text.
            std::array<char, 8> format = {'%', 'd', '\0'};
            if constexpr (std::is_integral_v<ValueType>) {
                // The limits as whole numbers of the type, as the text edit holds them.
                minimum = integer_minimum<ValueType>(props.minimum);
                maximum = integer_maximum<ValueType>(props.maximum);
                lower = &minimum;
                upper = &maximum;
            } else {
                minimum = from_f64<ValueType>(props.minimum);
                maximum = from_f64<ValueType>(props.maximum);
                lower = std::isfinite(props.minimum) ? &minimum : nullptr;
                upper = std::isfinite(props.maximum) ? &maximum : nullptr;
                const i32 shownDecimals = props.decimals >= 0 ? props.decimals : 3;
                const i32 decimals = std::min(std::max(shownDecimals, props.dragDecimals), 15);
                format[1] = '.';
                const std::to_chars_result written = std::to_chars(format.data() + 2, format.data() + 4, decimals);
                written.ptr[0] = 'f';
                written.ptr[1] = '\0';
            }
            return ImGui::DragBehavior(
              id,
              number_traits<ValueType>::TYPE,
              &value,
              static_cast<f32>(props.speed),
              lower,
              upper,
              format.data(),
              ImGuiSliderFlags_None
            );
        }

        /*-------------------------------------------------------------------*/
        // A number field's track

        // Its sizes at 100 %: where it starts, the least that is worth showing, its line, and how far the knob reaches
        // past the line at rest and while it is hovered or held.
        constexpr f32 NUMBER_TRACK_START = 60.0f;
        constexpr f32 NUMBER_TRACK_LEAST = 40.0f;
        constexpr f32 NUMBER_TRACK_LINE = 3.0f;
        constexpr f32 NUMBER_TRACK_REACH = 3.0f;
        constexpr f32 NUMBER_TRACK_HELD_REACH = 4.0f;

        // The empty part of the line lies this far from control line, the field's own edge, towards faint, so it reads
        // on sunken without looking like text. A disabled track's filled part lies halfway from its line to its knob.
        constexpr f32 NUMBER_TRACK_LINE_MIX = 0.3f;
        constexpr f32 NUMBER_TRACK_DISABLED_MIX = 0.5f;

        /// <summary>
        /// The height of a track's line and the diameters of its knob at a scale, in whole pixels, all odd or all even,
        /// so that the painter's snapping leaves them on one middle.
        /// </summary>
        struct number_track_sizes {
            f32 line = 0.0f;
            f32 knob = 0.0f;
            f32 heldKnob = 0.0f;
        };

        [[nodiscard]] number_track_sizes number_track_sizes_of(const token_set &tokens) noexcept {
            number_track_sizes sizes = {};
            sizes.line = std::max(1.0f, std::round(NUMBER_TRACK_LINE * tokens.scale));
            sizes.knob = sizes.line + 2.0f * std::round(NUMBER_TRACK_REACH * tokens.scale);
            sizes.heldKnob = sizes.line + 2.0f * std::round(NUMBER_TRACK_HELD_REACH * tokens.scale);
            return sizes;
        }

        /// <summary>
        /// The room a field's value and its track need between them: the held knob's half and a small gap.
        /// </summary>
        [[nodiscard]] f32 number_track_gap(const token_set &tokens) noexcept {
            return number_track_sizes_of(tokens).heldKnob * 0.5f + tokens.px(metric::GAP_ICON_TEXT);
        }

        /// <summary>
        /// Where a field with a track shows its value, clear of the knob at the track's start.
        /// </summary>
        [[nodiscard]] rect track_text_area(const rect &bounds, const rect &track, const token_set &tokens) noexcept {
            const f32 end = bounds.max.x - (track.min.x - number_track_gap(tokens));
            return text_area_of(bounds, tokens.px(metric::PAD_FIELD), end);
        }

        /// <summary>
        /// The values a number field's track runs between, in the field's type.
        /// </summary>
        template <typename ValueType>
        struct number_range {
            ValueType lower = {};
            ValueType upper = {};
        };

        /// <summary>
        /// A field's limits for its track: nullopt without one asked for, for a read-only field, and for limits that
        /// are open, crossed, or leave a single value.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] std::optional<number_range<ValueType>> track_range_of(const number_field_props &props) noexcept {
            const bool finite = std::isfinite(props.minimum) && std::isfinite(props.maximum);
            if (!props.track || !finite || has(props.marks, field_mark_flags::READ_ONLY)) {
                return std::nullopt;
            }
            number_range<ValueType> range = {};
            if constexpr (std::is_integral_v<ValueType>) {
                range.lower = integer_minimum<ValueType>(props.minimum);
                range.upper = integer_maximum<ValueType>(props.maximum);
            } else {
                range.lower = from_f64<ValueType>(props.minimum);
                range.upper = from_f64<ValueType>(props.maximum);
                if (!std::isfinite(range.lower) || !std::isfinite(range.upper)) {
                    return std::nullopt;
                }
            }
            if (!(range.lower < range.upper)) {
                return std::nullopt;
            }
            return range;
        }

        /// <summary>
        /// Where a value lies on its track, from 0 to 1: the end next to it for one beyond a limit, nullopt for NaN.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] std::optional<f64> share_on_track(
          ValueType value,
          const number_range<ValueType> &range
        ) noexcept {
            const f64 number = static_cast<f64>(value);
            if (std::isnan(number)) {
                return std::nullopt;
            }
            const f64 lower = static_cast<f64>(range.lower);
            const f64 upper = static_cast<f64>(range.upper);
            if (number <= lower) {
                return 0.0;
            }
            if (number >= upper) {
                return 1.0;
            }
            // Halves where the whole way from limit to limit is more than a double holds.
            const f64 part = std::isfinite(upper - lower) ? 1.0 : 0.5;
            return (number * part - lower * part) / (upper * part - lower * part);
        }

        /// <summary>
        /// The decimals that tell one pixel of a track 'length' pixels long from the next: 3 for 0.0083 a pixel, -1 for
        /// 38. A whole number has none, and a field with fixed decimals no more than those.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] f64 track_decimals(
          const number_range<ValueType> &range,
          f32 length,
          const number_field_props &props
        ) noexcept {
            const f64 pixels = static_cast<f64>(length);
            const f64 pixel = static_cast<f64>(range.upper) / pixels - static_cast<f64>(range.lower) / pixels;
            const f64 decimals = std::ceil(-std::log10(pixel));
            if constexpr (std::is_integral_v<ValueType>) {
                return std::min(decimals, 0.0);
            } else {
                return props.decimals < 0 ? decimals :
                  std::min(decimals, static_cast<f64>(std::max(props.decimals, props.dragDecimals)));
            }
        }

        /// <summary>
        /// 'number' to so many decimals, below 0 to zeros before the point.
        /// </summary>
        [[nodiscard]] f64 round_to_decimals(f64 number, f64 decimals) noexcept {
            // The powers of ten a double holds exactly.
            constexpr f64 EXACT_POWERS = 22.0;
            if (std::abs(decimals) <= EXACT_POWERS) {
                const f64 power = std::pow(10.0, std::abs(decimals));
                return decimals >= 0.0 ? std::round(number * power) / power : std::round(number / power) * power;
            }
            if (number == 0.0) {
                return number;
            }
            // Past them the digits are written out and read back.
            constexpr f64 MOST_DIGITS = 16.0;
            const f64 digits = std::floor(std::log10(std::abs(number))) + decimals;
            std::array<char, 32> buffer = {};
            char *const end = buffer.data() + buffer.size();
            const auto written = std::to_chars(
              buffer.data(),
              end,
              number,
              std::chars_format::scientific,
              static_cast<i32>(std::clamp(digits, 0.0, MOST_DIGITS))
            );
            f64 rounded = number;       // kept where it rounds past the largest double
            (void) std::from_chars(buffer.data(), written.ptr, rounded);
            return rounded;
        }

        /// <summary>
        /// The value at a share of a track 'length' pixels long. Its ends are the limits exactly. Between them it has
        /// no more digits than tell one pixel's value from the next, nor than the field shows where that is fixed:
        /// 0.558 and not 0.5583333, and 550 on a track to 5,000.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] ValueType value_on_track(
          f64 share,
          const number_range<ValueType> &range,
          f32 length,
          const number_field_props &props
        ) noexcept {
            if (!(share > 0.0)) {
                return range.lower;
            }
            if (share >= 1.0) {
                return range.upper;
            }
            const f64 lower = static_cast<f64>(range.lower);
            const f64 upper = static_cast<f64>(range.upper);
            const f64 decimals = track_decimals(range, length, props);
            f64 number = round_to_decimals(std::lerp(lower, upper, share), decimals);
            if (number <= lower) {
                return range.lower;
            }
            if (number >= upper) {
                return range.upper;
            }
            if (number == 0.0) {
                number = 0.0;       // never "-0"
            }
            if constexpr (std::is_integral_v<ValueType>) {
                return static_cast<ValueType>(number);
            } else {
                return from_f64<ValueType>(number);
            }
        }

        /// <summary>
        /// The text of a value beside its track: all of it where that fits in 'width'. Else, for a float, its rounded
        /// text, then the digits its track tells apart. Rounding may take a hundredth of the way between the limits: in
        /// a range to 0.001 every value would be 0 or 0.001 otherwise. Empty where none of them is that close and fits.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] std::string_view close_track_text(
          ValueType value,
          const number_range<ValueType> &range,
          f32 length,
          const number_field_props &props,
          f32 width,
          const text_metrics &metrics,
          std::span<char> buffer
        ) {
            const auto fits = [&](std::string_view text) {
                return metrics.measure(type_role::MONO, text).x <= width + NUMBER_FIT_TOLERANCE;
            };
            const std::string_view whole = number_text(value, props, buffer);
            const bool wholeFits = fits(whole);
            if constexpr (std::is_floating_point_v<ValueType>) {
                const f64 number = static_cast<f64>(value);
                if (std::isfinite(number) && (props.rounded || !wholeFits)) {
                    constexpr f64 CLOSE = 0.01;
                    const bool inside = value >= range.lower && value <= range.upper;
                    const f64 way = static_cast<f64>(range.upper) * CLOSE - static_cast<f64>(range.lower) * CLOSE;
                    const f64 slack = inside ? way : std::abs(number) * CLOSE;
                    // rounded_number names a value past a single's range "inf".
                    if (std::abs(number) <= static_cast<f64>(FLT_MAX)) {
                        const std::string_view brief = rounded_number(number, width, metrics, buffer);
                        const f64 shown = parse_number(brief).value_or(std::numeric_limits<f64>::infinity());
                        if (fits(brief) && std::abs(shown - number) <= slack) {
                            return brief;
                        }
                    }
                    if (!wholeFits) {
                        const f64 told = round_to_decimals(number, track_decimals(range, length, props));
                        const std::string_view text = number_text(from_f64<ValueType>(told), props, buffer);
                        return fits(text) && std::abs(told - number) <= slack ? text : std::string_view();
                    }
                    return number_text(value, props, buffer);
                }
            }
            return wholeFits ? whole : std::string_view();
        }

        /// <summary>
        /// The text of a value beside its track, as close_track_text() has it. Where that has none a float's rounded
        /// text that fits, however far off, else all of the value.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] std::string_view track_number_text(
          ValueType value,
          const number_range<ValueType> &range,
          f32 length,
          const number_field_props &props,
          f32 width,
          const text_metrics &metrics,
          std::span<char> buffer
        ) {
            if (const auto close = close_track_text(value, range, length, props, width, metrics, buffer);
                !close.empty()) {
                return close;
            }
            if constexpr (std::is_floating_point_v<ValueType>) {
                const f64 number = static_cast<f64>(value);
                if (std::abs(number) <= static_cast<f64>(FLT_MAX)) {
                    const std::string_view brief = rounded_number(number, width, metrics, buffer);
                    if (metrics.measure(type_role::MONO, brief).x <= width + NUMBER_FIT_TOLERANCE) {
                        return brief;
                    }
                }
            }
            return number_text(value, props, buffer);
        }

        /// <summary>
        /// Where a field's track runs, empty where the field has no room for it: beside the value it shows now, unless
        /// 'anyText' keeps the track even without room (while the pointer holds it, and for mixed values).
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] rect number_track_of(
          const kit_context &kit,
          const rect &bounds,
          ValueType value,
          const number_range<ValueType> &range,
          const number_field_props &props,
          bool anyText
        ) {
            const token_set &tokens = kit.tokens();
            const text_metrics &metrics = kit.metrics();
            const rect usual = arrange_number_track(bounds, 0.0f, tokens);
            if (usual.empty()) {
                return rect{};
            }
            // The limits decide the start, never the value, so the track stands still while the value changes. Places
            // between them count too: a range to 0.001 has 0.000382 in it, and one to 1e+30 3.8e+29.
            std::array<char, 64> buffer = {};
            const f32 room = track_text_area(bounds, usual, tokens).width();
            f32 widest = 0.0f;
            const auto make_room = [&](ValueType shown) {
                std::string_view text = close_track_text(shown, range, usual.width(), props, room, metrics, buffer);
                if (text.empty()) {
                    text = number_text(shown, props, buffer);
                }
                widest = std::max(widest, number_text_width(metrics, text, props.unit));
            };
            make_room(range.lower);
            make_room(range.upper);
            if constexpr (std::is_floating_point_v<ValueType>) {
                // No round parts of the way, whose values may have fewer digits than their neighbours.
                for (const f64 share : {0.146, 0.382, 0.618, 0.854}) {
                    make_room(value_on_track(share, range, usual.width(), props));
                }
            }
            const rect track = arrange_number_track(bounds, widest, tokens);
            if (track.empty() || anyText) {
                return track;
            }
            const f32 width = track_text_area(bounds, track, tokens).width();
            const std::string_view text = track_number_text(
              value, range, track.width(), props, width, metrics, buffer
            );
            return metrics.measure(type_role::MONO, text).x <= width + NUMBER_FIT_TOLERANCE ? track : rect{};
        }

        /// <summary>
        /// Moves a value along its track with the pointer that holds it, on the press and whenever the pointer moves.
        /// A knob taken off its middle keeps that distance, and one put back where it was taken has its old value
        /// again, to the last digit. Ends the field's activation when the button is up. True when it wrote a value.
        /// </summary>
        template <typename ValueType>
        [[nodiscard]] bool slide_number(
          const edit_session &session,
          u32 id,
          ValueType &value,
          const number_range<ValueType> &range,
          const rect &track,
          const number_field_props &props
        ) {
            const ImGuiIO &io = ImGui::GetIO();
            if (!io.MouseDown[ImGuiMouseButton_Left]) {
                ImGui::ClearActiveID();
                return false;
            }
            const std::optional<f32> grab = session.track_grab();
            const bool jumps = io.MouseClicked[ImGuiMouseButton_Left] && !grab.has_value();
            if ((!jumps && io.MouseDelta.x == 0.0f) || track.empty()) {
                return false;
            }
            if (grab.has_value() && io.MousePos.x == io.MouseClickedPos[ImGuiMouseButton_Left].x) {
                if (session.dragging(id)) {
                    value = drag_start_of<ValueType>(session);
                }
                return true;
            }
            const f64 way = static_cast<f64>(io.MousePos.x - grab.value_or(0.0f) - track.min.x);
            value = value_on_track(way / static_cast<f64>(track.width()), range, track.width(), props);
            return true;
        }

        /// <summary>
        /// True in the frame a Left or Right arrow goes down while the keyboard is on the item 'id' and no item is
        /// active: the arrow is the item's, so the move it asked of ImGui's navigation is cancelled. One held since it
        /// moved the keyboard here goes on moving it.
        /// </summary>
        [[nodiscard]] bool take_track_arrow(u32 id) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            const bool sideways = context.NavMoveDir == ImGuiDir_Left || context.NavMoveDir == ImGuiDir_Right;
            const bool fresh = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) ||
              ImGui::IsKeyPressed(ImGuiKey_RightArrow, false);
            if (context.NavId != id || context.ActiveId != 0 || !sideways || !fresh || context.IO.KeyAlt) {
                return false;
            }
            ImGui::NavClearPreferredPosForAxis(ImGuiAxis_X);
            ImGui::NavMoveRequestCancel();
            return true;
        }

        /// <summary>
        /// Paints a line with round ends. A rounded rectangle this low keeps nearly square ones: ImGui rounds it by at
        /// most a pixel less than half its height.
        /// </summary>
        void paint_round_line(const painter &paint, const rect &line, const theme_colour &colour) {
            const f32 radius = line.height() * 0.5f;
            const f32 middle = line.centre().y;
            const rect straight{
              math::vec2(line.min.x + radius, line.min.y),
              math::vec2(line.max.x - radius, line.max.y)
            };
            paint.fill_colour(straight, colour);
            paint.dot(math::vec2(straight.min.x, middle), line.height(), colour);
            paint.dot(math::vec2(straight.max.x, middle), line.height(), colour);
        }

        /// <summary>
        /// Paints a track: its line, the part up to the value, and the knob ('share' along it; nullopt: the line alone,
        /// for values that differ or are no number), small and in accent at rest, larger and in strong while 'lively'.
        /// </summary>
        void paint_number_track(
          const painter &paint,
          const rect &track,
          std::optional<f64> share,
          bool lively,
          bool disabled
        ) {
            const token_set &tokens = paint.tokens();
            const number_track_sizes sizes = number_track_sizes_of(tokens);
            const theme_colour &dimmed = tokens.colour(colour_token::DISABLED_LINE);
            const theme_colour line = mix_theme_colours(
              tokens.colour(colour_token::CONTROL_LINE),
              tokens.colour(colour_token::FAINT),
              NUMBER_TRACK_LINE_MIX
            );
            paint_round_line(paint, track, disabled ? dimmed : line);
            if (!share.has_value()) {
                return;
            }
            const theme_colour &knob = tokens.colour(disabled ? colour_token::DISABLED_TEXT : colour_token::ACCENT);
            const math::vec2 centre(track.min.x + track.width() * static_cast<f32>(*share), track.centre().y);
            const theme_colour filled = disabled ? mix_theme_colours(dimmed, knob, NUMBER_TRACK_DISABLED_MIX) : knob;
            // The knob covers this part's end, and all of it at the minimum.
            paint_round_line(paint, rect{track.min, math::vec2(centre.x, track.max.y)}, filled);
            const bool large = lively && !disabled;
            const theme_colour &shown = large ? tokens.colour(colour_token::STRONG) : knob;
            paint.dot(centre, large ? sizes.heldKnob : sizes.knob, shown);
        }

        template <typename ValueType>
        edit_result edit_number(
          widget_scope &scope,
          ValueType &value,
          const number_field_props &props,
          const char *label
        ) {
            kit_context &kit = scope.kit();
            edit_session &session = kit.edits();
            const token_set &tokens = kit.tokens();
            ImGuiContext &context = *ImGui::GetCurrentContext();
            const u32 id = scope.id();
            const bool readOnly = has(props.marks, field_mark_flags::READ_ONLY);
            const rect &bounds = scope.bounds();
            const f32 padding = tokens.px(metric::PAD_FIELD);
            const rect textArea = text_area_of(bounds, padding, padding);
            std::array<char, 64> buffer = {};
            edit_result result = {};

            // A text edit that ended while the field was not drawn, or was taken by a field drawn earlier. Only then
            // is the value formatted as a string, so a frame of an edit in progress allocates nothing.
            if (session.has_ended(id)) {
                std::string text(number_text(value, props, buffer));
                edit_result ended = {};
                (void) session.collect(id, text, ended);
                end_number_edit(session, id, ended, text, value, props, result);
            }
            release_forgotten_edit(session, id);

            // A start: the text edit (Ctrl+click, double click, Enter, a click released without a drag) or the drag.
            bool editing = session.owns(id);
            const std::optional<number_range<ValueType>> limits = track_range_of<ValueType>(props);
            const number_range<ValueType> range = limits.value_or(number_range<ValueType>{});
            rect track = {};
            if (limits.has_value() && !editing) {
                const bool anyText = session.track_held(id) == track_hold::POINTER ||
                  has(props.marks, field_mark_flags::MIXED);
                track = number_track_of(kit, bounds, value, range, props, anyText);
            }
            if (!editing && !scope.disabled() && scope.visible() && id != 0) {
                const bool hovered = scope.hovered();
                // A Shift + left press on a row that takes a paste is the row's, which holds the button: it starts no
                // text edit here, pressed twice or released in place. A drag from it still scrubs this field.
                const bool pasting = session.paste_row() != 0;
                const bool clicked = hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                  (pasting && context.IO.MouseClicked[ImGuiMouseButton_Left]));
                const bool doubleClicked = clicked && context.IO.MouseClickedCount[ImGuiMouseButton_Left] == 2;
                const bool navigated = context.NavActivateId == id;
                const bool preferInput = navigated && (context.NavActivateFlags & ImGuiActivateFlags_PreferInput) != 0;
                // The track's part of the field, to the field's own edge: a click there never asks for the text.
                const f32 reach = number_track_sizes_of(tokens).heldKnob * 0.5f;
                const bool overTrack = !track.empty() && context.IO.MousePos.x >= track.min.x - reach;
                const f32 threshold = context.IO.MouseDragThreshold * detail::DRAG_THRESHOLD_FACTOR;
                const bool releasedInPlace = context.ActiveId == id && hovered && context.IO.MouseReleased[0] &&
                  !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left, threshold) && !session.dragging(id) &&
                  session.track_held(id) == track_hold::NONE;
                const bool byMouse = !pasting && ((clicked && context.IO.KeyCtrl) || (doubleClicked && !overTrack) ||
                  releasedInPlace || (readOnly && clicked));
                const bool textAsked = byMouse || preferInput || (readOnly && navigated) ||
                  (props.takeFocus && !readOnly);
                if (textAsked && !textArea.empty()) {
                    // Every start asks InputTextEx for input through navigation, as DragScalar does, so ImGui takes the
                    // edit wherever on the field the click landed (a number's whole text is selected anyway).
                    context.NavActivateId = id;
                    context.NavActivateFlags = ImGuiActivateFlags_PreferInput;
                    // Enter during a keyboard tweak goes on with the tweak's transaction: one start, one end.
                    result.started = result.started || !session.dragging(id);
                    // Mixed values have no one text: the edit starts from the dash that stands for each one's own.
                    const bool mixed = has(props.marks, field_mark_flags::MIXED) && !session.dragging(id);
                    session.begin(id, mixed ? detail::OWN_VALUE : number_text(value, props, buffer));
                    editing = true;
                } else if (!textAsked && !readOnly && (clicked || navigated)) {
                    // A field without a text area starts no text edit; a press or Space still drags or tweaks it.
                    ImGuiWindow *window = context.CurrentWindow;
                    ImGui::SetActiveID(id, window);
                    ImGui::SetFocusID(id, window);
                    ImGui::FocusWindow(window);
                    context.ActiveIdUsingNavDirMask = (1u << ImGuiDir_Left) | (1u << ImGuiDir_Right);
                    if (clicked) {
                        ImGui::SetKeyOwner(ImGuiKey_MouseLeft, id);
                    }
                    if (clicked && overTrack && !pasting) {
                        // On the knob it takes hold of it as it stands. Beside it the knob comes to the pointer.
                        std::optional<f32> grab = {};
                        const std::optional<f64> share = share_on_track(value, range);
                        if (share.has_value() && !has(props.marks, field_mark_flags::MIXED)) {
                            const f32 knob = track.min.x + track.width() * static_cast<f32>(*share);
                            const f32 off = context.IO.MousePos.x - knob;
                            grab = std::abs(off) <= reach ? std::optional<f32>(off) : std::nullopt;
                        }
                        session.hold_track(id, track_hold::POINTER, grab);
                    } else {
                        session.hold_track(id, track_hold::NONE);
                    }
                } else if (!textAsked && !track.empty() && take_track_arrow(id)) {
                    ImGuiWindow *window = context.CurrentWindow;
                    ImGui::SetActiveID(id, window);
                    // A tweak as Space starts one, already under way: this press is its first step.
                    context.ActiveIdSource = ImGuiInputSource_Keyboard;
                    context.ActiveIdIsJustActivated = false;
                    context.DragCurrentAccum = 0.0f;
                    context.DragCurrentAccumDirty = false;
                    ImGui::SetFocusID(id, window);
                    context.ActiveIdUsingNavDirMask = (1u << ImGuiDir_Left) | (1u << ImGuiDir_Right);
                    session.hold_track(id, track_hold::ARROWS);
                }
            }

            // The drag, live: every change is written and reported; the end is a commit, or a cancel on Escape.
            if (!editing && !readOnly && !scope.disabled() && id != 0) {
                ValueType dragged = value;
                const track_hold hold = limits.has_value() ? session.track_held(id) : track_hold::NONE;
                const bool sliding = hold == track_hold::POINTER;
                const bool changed = sliding ? slide_number(session, id, dragged, range, track, props) :
                  scrub_number(id, dragged, props);
                if (changed && !same_value(dragged, value)) {
                    const bool starts = !session.dragging(id);
                    if (starts) {
                        start_drag(session, id, value);
                        result.started = true;
                    }
                    session.report_drag(starts);
                    value = dragged;
                    result.changed = true;
                }
                const bool held = context.ActiveId == id && context.ActiveIdSource == ImGuiInputSource_Mouse;
                const bool escape = (held || session.dragging(id)) && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
                if (held && !escape) {
                    // Lock on press: at a screen edge the pointer might never reach the drag threshold otherwise.
                    session.hold_number(id);
                    if (sliding) {
                        // Nothing locks this pointer, and it may cross other panels: the input stays the field's.
                        capture_input();
                    }
                }
                if (hold == track_hold::ARROWS && context.ActiveId == id && !ImGui::IsKeyDown(ImGuiKey_LeftArrow) &&
                  !ImGui::IsKeyDown(ImGuiKey_RightArrow)) {
                    ImGui::ClearActiveID();
                }
                if (session.dragging(id)) {
                    if (escape || context.ActiveId != id) {
                        const ValueType start = drag_start_of<ValueType>(session);
                        session.end_drag();
                        if (escape) {
                            session.report_drag(false);
                            value = start;
                            result.changed = true;
                            result.cancelled = true;
                        } else if (!same_value(value, start)) {
                            result.committed = true;
                        } else {
                            result.cancelled = true;
                        }
                    }
                }
                if (escape && context.ActiveId == id) {
                    ImGui::ClearActiveID();
                }
            }

            // The pointer at rest and through a drag (an edit's I-beam is ImGui's own): the horizontal resize over a
            // field a drag scrubs, kept while the mouse holds it wherever the pointer goes, and the I-beam over a
            // read-only one, whose click edits its text to select and copy. Asked only where nothing drawn earlier
            // asked for another shape.
            if (!editing && !scope.disabled() && ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow) {
                const bool mouseHeld = id != 0 && context.ActiveId == id &&
                  context.ActiveIdSource == ImGuiInputSource_Mouse;
                if (readOnly) {
                    if (scope.hovered() && !textArea.empty()) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
                    }
                } else if (scope.hovered() || mouseHeld) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                }
            }

            // The frame, then the text at rest or ImGui's edit over it.
            const bool active = editing || session.dragging(id) || (id != 0 && context.ActiveId == id);
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            const field_colours colours = paint_field_frame(
              scope,
              props.marks,
              active,
              radius,
              props.corners,
              colour_token::STRONG,
              props.joinedLeft
            );
            scope.describe(colours.fill, colours.line, colours.text, type_role::MONO);
            const painter paint = scope.paint();
            if (!editing) {
                const f32 tight = padding * (1.0f - NUMBER_TEXT_PADDING_ROOM);
                const bool slider = !track.empty();
                const rect roomy = slider ? track_text_area(bounds, track, tokens) : text_area_of(bounds, tight, tight);
                std::string_view text = {};
                if constexpr (std::is_floating_point_v<ValueType>) {
                    if (slider) {
                        text = track_number_text(
                          value, range, track.width(), props, roomy.width(), kit.metrics(), buffer
                        );
                    } else if (props.rounded && std::abs(static_cast<f64>(value)) <= static_cast<f64>(FLT_MAX)) {
                        // Decimals give way to the unit: "202.3°" says more than "202.27". Where not even the whole
                        // number leaves it room, the unit goes instead.
                        const f64 exact = static_cast<f64>(value);
                        text = rounded_number(
                          exact,
                          roomy.width() - number_text_width(kit.metrics(), {}, props.unit),
                          kit.metrics(),
                          buffer
                        );
                        if (number_text_width(kit.metrics(), text, props.unit) > roomy.width() + NUMBER_FIT_TOLERANCE) {
                            text = rounded_number(exact, roomy.width(), kit.metrics(), buffer);
                        }
                    } else {
                        text = number_text(value, props, buffer);
                    }
                } else {
                    text = number_text(value, props, buffer);
                }
                // A drag shows the values it writes: the mark stands for mixed values only until they are one.
                const bool differing = has(props.marks, field_mark_flags::MIXED) && !session.dragging(id);
                if (slider && scope.visible()) {
                    const bool lively = active || scope.shows(item_state_flags::HOVERED) ||
                      scope.shows(item_state_flags::HELD);
                    const std::optional<f64> share = differing ? std::nullopt : share_on_track(value, range);
                    paint_number_track(paint, track, share, lively, scope.disabled());
                }
                if (differing) {
                    if (scope.visible()) {
                        const bool disabled = scope.disabled();
                        paint_mixed_mark(paint, textArea, disabled ? colour_token::DISABLED_TEXT : colour_token::FAINT);
                    }
                    kit.record().append_text(scope.record_index(), text);
                    return result;
                }
                if (scope.visible()) {
                    const rect usual = slider ? roomy : text_area_of(bounds, padding, tight);
                    const text_metrics &metrics = kit.metrics();
                    const auto cut = [&](std::string_view digits) {
                        return cuts_text(metrics.measure(type_role::MONO, digits).x, roomy.width());
                    };
                    // A prefix of "-4.7683716e-07" looks like a different position. Try fewer decimals even in a
                    // plain field, after borrowing the padding. Never narrow an integer or show a large double as inf.
                    std::string_view unit = props.unit;
                    bool fits = !cuts_text(number_text_width(metrics, text, unit), usual.width());
                    if (!fits && cut(text)) {
                        if constexpr (std::is_floating_point_v<ValueType>) {
                            const f64 exact = static_cast<f64>(value);
                            if (std::abs(exact) <= static_cast<f64>(FLT_MAX)) {
                                text = rounded_number(exact, roomy.width(), metrics, buffer);
                            }
                        }
                        if (cut(text)) {
                            text = "...";
                            unit = {};
                        }
                        fits = !cuts_text(number_text_width(metrics, text, unit), usual.width());
                    }
                    paint_number_text(paint, metrics, fits ? usual : roomy, colours.text, text, unit, scope.disabled());
                    if (scope.hovered()) {
                        std::array<char, 64> full = {};
                        const std::string_view exact = number_text(value, {}, full);
                        // Asked only with something to show: ImGui times one item's hover at a time, and a number that
                        // fits leaves it to its row's hint.
                        if (exact != text && cut(exact) && tooltip_due()) {
                            show_tooltip(exact);
                        }
                    }
                }
                return result;
            }
            const i32 flags = readOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_AutoSelectAll;
            const math::vec2 inset(padding, edit_padding(kit, type_role::MONO, bounds.height()));
            const f32 line = tokens.px(metric::LINE_WIDTH);
            // As a text field's edit (a lost text area ends it). The final text stays in the session's buffer, so an
            // edit's frames build no string.
            const edit_result step = session.run(
              textArea.empty() ? rect{} : bounds,
              id,
              label,
              flags,
              kit.type().font(type_role::MONO),
              inset,
              paint.packed(colours.text),
              edit_clip(bounds, textArea, line),
              &kit.type(),
              type_role::MONO
            );
            result.changed = result.changed || step.changed;
            result.submitted = step.submitted;
            end_number_edit(session, id, step, session.buffer(), value, props, result);
            return result;
        }

        template <typename ValueType>
        edit_result number_field_of(
          std::string_view key,
          ValueType &value,
          const number_field_props &props,
          const std::optional<rect> &bounds
        ) {
            kit_context &kit = require_kit();
            const detail::hidden_label label(key);
            math::vec2 size = measure(props, kit.metrics(), kit.tokens());
            if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
                size = detail::fill_size(size, 0.0f);
            }
            const widget_options options = detail::field_options(widget_kind::NUMBER_FIELD);
            return detail::with_scope(label.view(), bounds, size, options, [&](widget_scope &scope) {
                return edit_number(scope, value, props, label.c_str());
            });
        }

    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Sizes

    f32 height_of(field_height height, const token_set &tokens) noexcept {
        return height == field_height::REGULAR ? tokens.px(metric::CONTROL_HEIGHT) : tokens.px(metric::CONTROL_TINY);
    }

    void paint_mixed_mark(const painter &paint, const rect &textArea, colour_token colour) {
        if (textArea.empty()) {
            return;
        }
        const token_set &tokens = paint.tokens();
        const f32 length = std::min(tokens.px(metric::ICON_TINY), textArea.width());
        const f32 middle = textArea.centre().y;
        paint.line(
          math::vec2(textArea.min.x, middle),
          math::vec2(textArea.min.x + length, middle),
          colour,
          tokens.px(metric::LINE_WIDTH)
        );
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Text and search fields

    math::vec2 measure(const text_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
    }

    edit_result text_field(
      std::string_view key,
      std::string &value,
      const text_field_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const detail::hidden_label label(key);
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        text_look look = {};
        look.placeholder = props.placeholder;
        look.role = props.role;
        look.placeholderRole = props.placeholderRole;
        look.marks = props.marks;
        look.corners = props.corners;
        look.takeFocus = props.takeFocus;
        look.live = props.live;
        look.unbounded = props.unbounded;
        look.suffix = props.suffix;
        const widget_options options = detail::field_options(widget_kind::TEXT_FIELD);
        return detail::with_scope(label.view(), bounds, size, options, [&](widget_scope &scope) {
            return edit_text(scope, value, look, label.c_str());
        });
    }

    math::vec2 measure(const search_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
    }

    edit_result search_field(
      std::string_view key,
      std::string &value,
      const search_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return detail::search_with_tail(key, value, props, bounds, 0.0f);
    }

    edit_result detail::search_with_tail(
      std::string_view key,
      std::string &value,
      const search_field_props &props,
      const std::optional<rect> &bounds,
      f32 tail
    ) {
        kit_context &kit = require_kit();
        const detail::hidden_label label(key);
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        text_look look = {};
        look.placeholder = props.placeholder;
        look.icon = props.icon;
        look.text = colour_token::BODY_TEXT;
        look.marks = props.marks;
        look.radius = metric::RADIUS_CONTROL;
        look.padding = metric::PAD_SEARCH;
        look.tail = tail;
        look.takeFocus = props.takeFocus;
        look.live = props.live;
        // A filter inside an Inspector picker edits the search, never the scene.
        const edit_session::scene_scope filter(kit.edits(), false);
        const widget_options options = detail::field_options(widget_kind::SEARCH_FIELD);
        return detail::with_scope(label.view(), bounds, size, options, [&](widget_scope &scope) {
            return edit_text(scope, value, look, label.c_str());
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Number fields

    math::vec2 measure(const number_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
    }

    rect arrange_number_track(const rect &bounds, f32 textWidth, const token_set &tokens) noexcept {
        const f32 needed = tokens.px(metric::PAD_FIELD) + textWidth + number_track_gap(tokens);
        const f32 start = bounds.min.x + std::max(std::round(NUMBER_TRACK_START * tokens.scale), std::ceil(needed));
        const f32 end = bounds.max.x - tokens.px(metric::PAD_CONTROL);
        if (!(end - start >= std::round(NUMBER_TRACK_LEAST * tokens.scale))) {
            return rect{};
        }
        const f32 line = number_track_sizes_of(tokens).line;
        const f32 top = std::round(bounds.centre().y - line * 0.5f);
        return rect{math::vec2(start, top), math::vec2(end, top + line)};
    }

    edit_result number_field(
      std::string_view key,
      f64 &value,
      const number_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return number_field_of(key, value, props, bounds);
    }

    edit_result number_field(
      std::string_view key,
      f32 &value,
      const number_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return number_field_of(key, value, props, bounds);
    }

    edit_result number_field(
      std::string_view key,
      i64 &value,
      const number_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return number_field_of(key, value, props, bounds);
    }

    edit_result number_field(
      std::string_view key,
      i32 &value,
      const number_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return number_field_of(key, value, props, bounds);
    }

    edit_result number_field(
      std::string_view key,
      u64 &value,
      const number_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return number_field_of(key, value, props, bounds);
    }

    std::string_view format_number(f64 value, i32 decimals, bool single, std::span<char> buffer) noexcept {
        const auto copy = [&buffer](std::string_view text) noexcept {
            if (text.size() > buffer.size()) {
                return std::string_view();
            }
            std::copy(text.begin(), text.end(), buffer.begin());
            return std::string_view(buffer.data(), text.size());
        };
        if (std::isnan(value)) {
            return copy("nan");
        }
        if (std::isinf(value)) {
            return copy(value > 0.0 ? "inf" : "-inf");
        }
        // Negative zero shows as 0.
        const f64 shown = value == 0.0 ? 0.0 : value;
        char *const begin = buffer.data();
        char *const end = buffer.data() + buffer.size();
        std::to_chars_result written = {};
        if (decimals >= 0) {
            const i32 digits = std::min(decimals, 17);
            // A value beyond a single's range shows as its infinity, as the shortest text does.
            const auto in_format = [&](std::chars_format format) noexcept {
                return single ?
                  std::to_chars(begin, end, from_f64<f32>(shown), format, digits) :
                  std::to_chars(begin, end, shown, format, digits);
            };
            // Fixed notation spells out every digit before the point, 309 for the largest double: a text the buffer
            // cannot hold falls back to scientific notation with the same decimals ("1.00e+300"), at most 25 bytes.
            written = in_format(std::chars_format::fixed);
            if (written.ec != std::errc()) {
                written = in_format(std::chars_format::scientific);
            }
        } else if (single) {
            written = std::to_chars(begin, end, from_f64<f32>(shown));
        } else {
            written = std::to_chars(begin, end, shown);
        }
        if (written.ec != std::errc()) {
            return {};
        }
        return std::string_view(begin, static_cast<usize>(written.ptr - begin));
    }

    std::string_view rounded_number(f64 value, f32 width, const text_metrics &metrics, std::span<char> buffer) {
        constexpr i32 DECIMALS = 3;
        const auto fits = [&](std::string_view text) {
            return metrics.measure(type_role::MONO, text).x <= width + NUMBER_FIT_TOLERANCE;
        };
        const auto rounded = [&](i32 decimals) noexcept {
            // As a double, so that one with more digits than a single holds is not shown as its neighbour.
            std::string_view text = format_number(value, decimals, false, buffer);
            if (text.find('.') != std::string_view::npos && text.find('e') == std::string_view::npos) {
                text = text.substr(0, text.find_last_not_of('0') + 1);
                if (text.ends_with('.')) {
                    text.remove_suffix(1);
                }
            }
            return text == "-0" ? text.substr(1) : text;
        };
        if (!std::isfinite(value)) {
            return format_number(value, -1, true, buffer);
        }
        const bool fraction = std::abs(value) < 1.0;
        for (i32 decimals = DECIMALS; decimals >= (fraction ? 2 : 0); --decimals) {
            const std::string_view text = rounded(decimals);
            if (fits(text)) {
                return text;
            }
        }
        if (!fraction) {
            return format_number(value, -1, true, buffer);
        }
        // "0.72" without its zero, the sign kept: "-0.72" is written over as "-.72".
        const std::string_view text = rounded(2);
        const usize zero = text.starts_with('-') ? 1 : 0;
        if (!text.substr(zero).starts_with("0.")) {
            return text;
        }
        if (zero == 1) {
            buffer[1] = '-';
        }
        return text.substr(1);
    }

    std::optional<f64> parse_number(std::string_view text) noexcept {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
            text.remove_prefix(1);
        }
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
            text.remove_suffix(1);
        }
        if (text.size() > 1 && text.front() == '+' && text[1] != '-' && text[1] != '+') {
            text.remove_prefix(1);
        }
        if (text.empty()) {
            return std::nullopt;
        }
        // from_chars reads "inf", "infinity" and "nan" in any case, with a minus sign, and never a locale.
        f64 value = 0.0;
        const std::from_chars_result read = std::from_chars(text.data(), text.data() + text.size(), value);
        if (read.ec != std::errc() || read.ptr != text.data() + text.size()) {
            return std::nullopt;
        }
        return value;
    }

    std::optional<f64> detail::typed_number(std::string_view text, f64 own, const number_field_props &props) {
        return apply_number_text(text, own, props) ? std::optional<f64>(own) : std::nullopt;
    }

    std::optional<f32> detail::typed_number(std::string_view text, f32 own, const number_field_props &props) {
        return apply_number_text(text, own, props) ? std::optional<f32>(own) : std::nullopt;
    }

    std::optional<i64> detail::typed_number(std::string_view text, i64 own, const number_field_props &props) {
        return apply_number_text(text, own, props) ? std::optional<i64>(own) : std::nullopt;
    }

    std::optional<u64> detail::typed_number(std::string_view text, u64 own, const number_field_props &props) {
        return apply_number_text(text, own, props) ? std::optional<u64>(own) : std::nullopt;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Vector fields

    math::vec2 measure(const vector_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.number.height, tokens));
    }

    row_arrangement arrange_vector(usize components, const rect &bounds, const token_set &tokens, vector_tags tags) {
        row_arrangement placed = {};
        if (components < 2 || components > 4) {
            return placed;
        }
        // Tagged components lie GAP_VECTOR apart, a little air between them (owner 2026-12-27; they abutted before);
        // untagged ones are plain fields GAP_ROW apart (a matrix row).
        const f32 gap = tokens.px(tags == vector_tags::NONE ? metric::GAP_ROW : metric::GAP_VECTOR);
        f32 tag = 0.0f;
        if (tags == vector_tags::CHANNELS) {
            tag = std::round(COLOUR_LINE_WIDTH * tokens.scale);
        } else if (tags != vector_tags::NONE) {
            tag = tokens.px(metric::AXIS_TAG_WIDTH);
        }
        const f32 count = static_cast<f32>(components);
        const f32 component = std::max(0.0f, (bounds.width() - gap * (count - 1.0f)) / count);
        for (usize index = 0; index < components; ++index) {
            const f32 start = bounds.min.x + static_cast<f32>(index) * (component + gap);
            placed.boxes[index * 2] = slot_box{start, std::min(tag, component)};
            placed.boxes[index * 2 + 1] = slot_box{start + tag, std::max(0.0f, component - tag)};
        }
        placed.count = components * 2;
        placed.overflow = std::max(0.0f, gap * (count - 1.0f) + tag * count - bounds.width());
        return placed;
    }

    edit_result vector_field(
      std::string_view key,
      std::span<f32> values,
      const vector_field_props &props,
      const std::optional<rect> &bounds
    ) {
        CONJURE_ASSERT(values.size() >= 2 && values.size() <= 4, "a vector field has 2 to 4 components");
        edit_result result = {};
        if (values.size() < 2 || values.size() > 4) {
            return result;
        }
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        constexpr std::array<std::string_view, 4> KEYS = {"x", "y", "z", "w"};
        constexpr std::array<std::string_view, 4> AXIS_TAGS = {"X", "Y", "Z", "W"};
        constexpr std::array<std::string_view, 4> RECT_TAGS = {"X", "Y", "W", "H"};
        constexpr std::array<colour_token, 4> AXES = {
            colour_token::AXIS_X, colour_token::AXIS_Y, colour_token::AXIS_Z, colour_token::MUTED,
        };
        // A rectangle's corner on its axes' colours, its width and height muted: they are sizes, no axis (3.16.12).
        constexpr std::array<colour_token, 4> RECT_COLOURS = {
            colour_token::AXIS_X, colour_token::AXIS_Y, colour_token::MUTED, colour_token::MUTED,
        };
        const bool tagged = props.tags != vector_tags::NONE;
        const bool lettered = tagged && props.tags != vector_tags::CHANNELS;
        const bool rectangle = props.tags == vector_tags::RECT;
        const std::array<std::string_view, 4> &tags = rectangle ? RECT_TAGS : AXIS_TAGS;
        const std::array<colour_token, 4> &tagColours = rectangle ? RECT_COLOURS : AXES;
        const widget_options options = detail::frame_options(widget_kind::VECTOR_FIELD);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            const layout_guard layout;
            const rect &area = scope.bounds();
            const row_arrangement placed = arrange_vector(values.size(), area, tokens, props.tags);
            const painter paint = scope.paint();
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            const bool disabled = scope.disabled();
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::AXIS_TEXT, type_role::AXIS);
            number_field_props component = props.number;
            component.width = 0.0f;
            component.corners = tagged ? corner_flags::RIGHT : corner_flags::ALL;
            // The tags first, so the vector's own texts ("X Y Z") are recorded before its components record theirs.
            for (usize index = 0; index < values.size() && scope.visible() && tagged; ++index) {
                const slot_box tagBox = placed.box(index * 2);
                const rect tag{math::vec2(tagBox.start, area.min.y), math::vec2(tagBox.end(), area.max.y)};
                // The tag joins its field: rounded on its outer side only (3.16.12).
                const colour_token fill = disabled ? colour_token::CONTROL : tagColours[index];
                const colour_token text = disabled ? colour_token::DISABLED_TEXT : colour_token::AXIS_TEXT;
                paint.fill(tag, fill, radius, corner_flags::LEFT);
                if (lettered) {
                    paint.text_in(type_role::AXIS, tag, text, tags[index], text_align::CENTRE);
                }
            }
            const id_scope ids(key);
            for (usize index = 0; index < values.size(); ++index) {
                const slot_box fieldBox = placed.box(index * 2 + 1);
                const rect field{math::vec2(fieldBox.start, area.min.y), math::vec2(fieldBox.end(), area.max.y)};
                component.marks = props.marks;
                component.takeFocus = props.number.takeFocus && index == 0;
                if ((props.mixed & (1u << index)) != 0) {
                    component.marks |= field_mark_flags::MIXED;
                }
                if ((props.persisted & (1u << index)) != 0) {
                    component.marks |= field_mark_flags::PERSISTED;
                }
                kit.edits().type_part(static_cast<u8>(index));
                const edit_result edit = number_field(KEYS[index], values[index], component, field);
                if (props.editedAxes != nullptr && (edit.changed || edit.committed)) {
                    *props.editedAxes |= static_cast<u8>(1u << index);
                }
                detail::join_results(result, edit);
            }
            kit.edits().type_part(0);
            return result;
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Angle fields

    math::vec2 measure(const angle_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
    }

    edit_result angle_field(
      std::string_view key,
      std::span<f32> degrees,
      const angle_field_props &props,
      const std::optional<rect> &bounds
    ) {
        CONJURE_ASSERT(!degrees.empty() && degrees.size() <= 4, "an angle field has 1 to 4 angles");
        if (degrees.empty() || degrees.size() > 4) {
            return {};
        }
        number_field_props number = {};
        number.speed = props.speed;
        number.minimum = props.minimum;
        number.maximum = props.maximum;
        number.decimals = props.decimals;
        number.rounded = props.rounded;
        number.height = props.height;
        number.unit = ANGLE_UNIT;
        if (degrees.size() == 1) {
            number.width = props.width;
            number.marks = props.marks;
            if ((props.mixed & 1u) != 0) {
                number.marks |= field_mark_flags::MIXED;
            }
            return number_field(key, degrees[0], number, bounds);
        }
        vector_field_props vector = {};
        vector.number = number;
        vector.marks = props.marks;
        vector.width = props.width;
        vector.mixed = props.mixed;
        vector.editedAxes = props.editedAxes;
        return vector_field(key, degrees, vector, bounds);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Enum fields

    namespace {
        /// <summary>
        /// The control height an enum field of a field height takes: a property row's 22, or the regular 26.
        /// </summary>
        [[nodiscard]] control_height control_height_of(field_height height) noexcept {
            return height == field_height::REGULAR ? control_height::REGULAR : control_height::TINY;
        }

        /// <summary>
        /// How many enumerators an enum field lists without allocating (larger enumerations take the heap while their
        /// list is open).
        /// </summary>
        constexpr usize INLINE_ENUM_ROWS = 64;
    }

    math::vec2 measure(const enum_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
    }

    edit_result enum_field(
      std::string_view key,
      usize &selected,
      const enum_field_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const bool named = selected < props.names.size();
        dropdown_props dropdown = {};
        dropdown.look = dropdown_look::FIELD;
        dropdown.height = control_height_of(props.height);
        dropdown.value = named ? props.names[selected] : props.placeholder;
        dropdown.placeholder = !named;
        dropdown.marks = props.marks;
        edit_result result = {};
        detail::with_scope(key, bounds, size, detail::options_of(widget_kind::DROPDOWN), [&](widget_scope &scope) {
            // The list is keyed under the field, where it is opened, checked and drawn.
            const id_scope ids(key);
            dropdown.open = is_popup_open("list");
            const bool pressed = draw(scope, dropdown);
            const bool choosable = !scope.disabled() && !has(props.marks, field_mark_flags::READ_ONLY);
            if (pressed && choosable) {
                open_popup("list");
            }
            if (!is_popup_open("list")) {
                return;
            }
            std::array<list_row, INLINE_ENUM_ROWS> inlineRows = {};
            std::vector<list_row> heapRows = {};
            std::span<list_row> rows(inlineRows.data(), std::min(props.names.size(), INLINE_ENUM_ROWS));
            if (props.names.size() > INLINE_ENUM_ROWS) {
                heapRows.resize(props.names.size());
                rows = heapRows;
            }
            // A name past the end of 'enabled' can be chosen.
            const auto choosable_name = [&props](usize index) noexcept {
                return index >= props.enabled.size() || props.enabled[index];
            };
            for (usize index = 0; index < rows.size(); ++index) {
                rows[index].text = props.names[index];
                rows[index].enabled = choosable_name(index);
            }
            popup_list_props list = {};
            list.anchor = scope.bounds();
            if (named) {
                list.selected = selected;
            }
            const std::optional<usize> chosen = popup_list("list", rows, list);
            // A mixed field's selection holds other values than 'selected' too: choosing it sets them all.
            const bool mixed = has(props.marks, field_mark_flags::MIXED);
            const bool allowed = chosen.has_value() && *chosen < props.names.size() && choosable_name(*chosen);
            if (allowed && (*chosen != selected || mixed)) {
                // One choice is one transaction: it starts and commits in the frame it is made.
                selected = *chosen;
                result.started = true;
                result.committed = true;
            }
        });
        return result;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Reference fields

    math::vec2 measure(const reference_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
    }

    edit_result reference_field(
      std::string_view key,
      std::string &value,
      const reference_field_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const detail::hidden_label label(key);
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        text_look look = {};
        look.placeholder = props.placeholder;
        look.icon = props.icon;
        look.iconSize = metric::ICON;
        look.iconColour = colour_token::MUTED;
        look.display = props.display;
        look.role = props.role;
        look.marks = props.marks;
        // It shows a name and is typed as an id, so Tab stops at it and leaves the name there.
        widget_options options = detail::field_options(widget_kind::TEXT_FIELD);
        options.typed = false;
        return detail::with_scope(label.view(), bounds, size, options, [&](widget_scope &scope) {
            return edit_text(scope, value, look, label.c_str());
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Colour swatch and asset slot

    math::vec2 measure(const colour_swatch_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), tokens.px(metric::CONTROL_TINY));
    }

    namespace {
        /// <summary>
        /// Paints a colour swatch's frame showing 'shown' (the value as 8-bit sRGB): the value (dimmed while disabled),
        /// the edge for its look and marks, the persisted ring and the focus ring; MIXED, a sunken box with the mixed
        /// mark instead of a value; READ_ONLY, the value as a chip READ_ONLY_SWATCH_INSET inside a clear frame, as a
        /// read-only field shows its text without the sunken well, so it no longer looks like a swatch that opens.
        /// Records the swatch's hex as its text.
        /// </summary>
        void paint_swatch(widget_scope &scope, const theme_colour &shown, field_mark_flags marks) {
            const token_set &tokens = scope.tokens();
            const item_state_flags look = scope.look();
            const bool disabled = scope.disabled();
            const bool persisted = has(marks, field_mark_flags::PERSISTED);
            const bool mixed = has(marks, field_mark_flags::MIXED);
            const bool readOnly = has(marks, field_mark_flags::READ_ONLY);
            colour_token line = colour_token::DISABLED_LINE;
            if (!disabled) {
                line = detail::field_line(look, false, has(marks, field_mark_flags::INVALID), persisted);
            }
            const colour_token fill = mixed ? colour_token::SUNKEN : colour_token::CLEAR;
            scope.describe(fill, line, colour_token::CLEAR, type_role::MONO);
            if (!scope.visible()) {
                return;
            }
            const painter paint = scope.paint();
            const rect &bounds = scope.bounds();
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            if (mixed) {
                paint.fill(bounds, colour_token::SUNKEN, radius);
                const f32 padding = tokens.px(metric::PAD_FIELD);
                const colour_token mark = disabled ? colour_token::DISABLED_TEXT : colour_token::FAINT;
                paint_mixed_mark(paint, text_area_of(bounds, padding, padding), mark);
            } else if (readOnly) {
                const f32 inset = std::round(READ_ONLY_SWATCH_INSET * tokens.scale);
                const rect chip = bounds.inset(inset, inset);
                if (!chip.empty()) {
                    paint.fill_colour(chip, swatch_colour(scope, shown), std::max(0.0f, radius - inset));
                }
            } else {
                paint.fill_colour(bounds, swatch_colour(scope, shown), radius);
            }
            paint.stroke(bounds, line, radius);
            if (persisted) {
                paint.ring(bounds, colour_token::PERSIST_SOFT, radius);
            }
            detail::focus_ring(paint, look, bounds, radius);
        }

        /// <summary>
        /// True when a click on a swatch with these marks opens its picker, neither read-only nor mixed (a mixed colour
        /// has no one value to start a picker from): it shows the pointing hand then (#331), the arrow otherwise.
        /// </summary>
        [[nodiscard]] bool swatch_clickable(field_mark_flags marks) noexcept {
            return !has(marks, field_mark_flags::READ_ONLY) && !has(marks, field_mark_flags::MIXED);
        }

        /// <summary>
        /// Whether a swatch opens its picker: pressed while enabled and swatch_clickable.
        /// </summary>
        [[nodiscard]] bool opens_popup(const widget_scope &scope, field_mark_flags marks) noexcept {
            return scope.pressed() && !scope.disabled() && swatch_clickable(marks);
        }

        // A swatch's context menu, keyed in the swatch's own id scope, and its two items.
        constexpr std::string_view SWATCH_MENU_KEY = "menu";

        /// <summary>
        /// One edit made and ended in the frame it happens (a drop, a paste).
        /// </summary>
        [[nodiscard]] edit_result whole_edit() noexcept {
            edit_result result = {};
            result.started = true;
            result.changed = true;
            result.committed = true;
            return result;
        }

        /// <summary>
        /// Writes a colour of 0 to 1 channels ('colour': red, green, blue, alpha) into a swatch's channels in their own
        /// units ('scale': 255 for an 8-bit colour, 1 for float channels), each held to 0 to 1 unless 'hdr' (float
        /// channels past 1 stay), the alpha only with 'alpha' and a fourth channel. True when a channel changed.
        /// </summary>
        bool write_colour(std::span<f32> value, const std::array<f32, 4> &colour, f32 scale, bool alpha, bool hdr) {
            bool changed = false;
            const usize count = alpha ? value.size() : std::min<usize>(value.size(), 3);
            for (usize index = 0; index < count; ++index) {
                const f32 channel = std::isfinite(colour[index]) ? colour[index] : 0.0f;
                const f32 held = hdr && index < 3 ? channel : std::clamp(channel, 0.0f, 1.0f);
                const f32 written = scale == 1.0f ? held : std::round(held * scale);
                if (written != value[index]) {
                    value[index] = written;
                    changed = true;
                }
            }
            return changed;
        }

        /// <summary>
        /// A colour of 0 to 1 channels (red, green, blue, alpha) as a swatch that is not HDR takes it: one brighter
        /// than white divided by its intensity, its brightest finite channel, so it keeps its hue as shown_hdr_colour
        /// shows it (each channel clamped would turn orange yellow); any other colour as it is. The alpha is never
        /// divided.
        /// </summary>
        [[nodiscard]] std::array<f32, 4> within_intensity(const std::array<f32, 4> &colour) noexcept {
            f32 intensity = 1.0f;
            for (usize index = 0; index < 3; ++index) {
                if (std::isfinite(colour[index])) {
                    intensity = std::max(intensity, colour[index]);
                }
            }
            std::array<f32, 4> divided = colour;
            for (usize index = 0; index < 3; ++index) {
                divided[index] = colour[index] / intensity;
            }
            return divided;
        }

        /// <summary>
        /// What a swatch exchanges with others besides its picker, over its channels in their own units ('scale'): a
        /// drag out of it carries its colour (COLOUR_DRAG_PAYLOAD, 0 to 1 channels; not a MIXED one, which has none),
        /// with its hex under the pointer; a colour dropped on it is written (not while disabled or READ_ONLY; on a
        /// swatch that is not 'hdr' within its intensity, within_intensity), the accent edge showing while one hovers
        /// it; and its context menu copies its hex and pastes a hex from the clipboard. The hex spells what the swatch
        /// shows: an 'hdr' colour at its hue (shown_hdr_colour). A drop and a paste are each one edit. Call it while
        /// the swatch is the item submitted last.
        /// </summary>
        [[nodiscard]] edit_result exchange_colour(
          const widget_scope &scope,
          field_mark_flags marks,
          std::span<f32> value,
          f32 scale,
          bool alpha,
          bool hdr,
          bool rowMenu = false
        ) {
            edit_result result = {};
            const bool mixed = has(marks, field_mark_flags::MIXED);
            const bool editable = !scope.disabled() && !has(marks, field_mark_flags::READ_ONLY);
            const std::array<f32, 4> carried = {
              value[0] / scale,
              value[1] / scale,
              value[2] / scale,
              value.size() > 3 ? value[3] / scale : 1.0f,
            };
            std::array<char, detail::HEX_TEXT_SIZE> hexBuffer = {};
            const theme_colour shown = hdr ? shown_hdr_colour(carried) : shown_colour(carried);
            const std::string_view hex = detail::hex_text(shown, hexBuffer);
            if (!scope.disabled() && !mixed && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                (void) ImGui::SetDragDropPayload(
                  COLOUR_DRAG_PAYLOAD.data(),
                  carried.data(),
                  sizeof(carried),
                  ImGuiCond_Once
                );
                show_tooltip(hex);
                ImGui::EndDragDropSource();
            }
            if (editable && ImGui::BeginDragDropTarget()) {
                // The kit's own edge while a colour hovers the swatch, never ImGui's drop rectangle.
                constexpr ImGuiDragDropFlags ACCEPT = ImGuiDragDropFlags_AcceptBeforeDelivery |
                  ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
                const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(COLOUR_DRAG_PAYLOAD.data(), ACCEPT);
                if (payload != nullptr && payload->DataSize == static_cast<int>(sizeof(carried))) {
                    if (scope.visible()) {
                        const token_set &tokens = require_kit().tokens();
                        scope.paint().stroke(
                          scope.bounds(),
                          colour_token::ACCENT,
                          tokens.px(metric::RADIUS_FIELD),
                          tokens.px(metric::OVERLINE)
                        );
                    }
                    std::array<f32, 4> dropped = {};
                    std::memcpy(dropped.data(), payload->Data, sizeof(dropped));
                    const std::array<f32, 4> taken = hdr ? dropped : within_intensity(dropped);
                    if (payload->IsDelivery() && write_colour(value, taken, scale, alpha, hdr)) {
                        result = whole_edit();
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (rowMenu) {
                return result;
            }
            const context_menu menu(SWATCH_MENU_KEY);
            if (!menu.open()) {
                return result;
            }
            if (menu_item(COPY_HEX_ITEM, {.label = "Copy hex", .enabled = !mixed})) {
                set_clipboard_text(hex);
            }
            const char *clipboard = ImGui::GetClipboardText();
            const std::optional<theme_colour> pasted =
              clipboard != nullptr ? parse_theme_colour(std::string_view(clipboard)) : std::nullopt;
            if (menu_item(PASTE_HEX_ITEM, {.label = "Paste hex", .enabled = editable && pasted.has_value()}) &&
              editable && pasted.has_value()) {
                const std::array<f32, 4> colour = {
                  static_cast<f32>(pasted->r) / 255.0f,
                  static_cast<f32>(pasted->g) / 255.0f,
                  static_cast<f32>(pasted->b) / 255.0f,
                  static_cast<f32>(pasted->a) / 255.0f,
                };
                if (write_colour(value, colour, scale, alpha, false)) {
                    result = whole_edit();
                }
            }
            return result;
        }

        // A swatch's picker in its own id scope: the popup's key, the picker's, and in the swatch's window state
        // whether the popup was up, whether it opened as an HDR picker and the colour it opened on (the picker's before
        // chip, and what Escape puts back).
        constexpr std::string_view PICKER_POPUP_KEY = "picker";
        constexpr std::string_view PICKER_KEY = "colour";
        constexpr std::string_view PICKER_OPEN_STATE = "picker.open";
        constexpr std::string_view PICKER_HDR_STATE = "picker.hdr";
        constexpr std::array<std::string_view, 4> PICKER_BEFORE_STATE = {
            "picker.r", "picker.g", "picker.b", "picker.a",
        };

        /// <summary>
        /// A swatch's popup and picker over 'value' (the colour's channels in its own units, which the picker edits),
        /// opened by the swatch's press. While it is up, the picker shows the colour it opened on as its before chip;
        /// Escape closes it and puts that colour back (one edit, started and committed, when it differs), and a click
        /// outside closes it keeping the colour. 'edit' runs the picker in the popup, given the colour it opened on and
        /// whether it is an HDR picker: 'hdr' as the popup opened, held while it is up, so a caller that decides it
        /// from the value (a colour outside 0 to 1) never turns the picker into a clamped one, its hex appearing and
        /// its channels held, under a drag that brings the value into 0 to 1.
        /// </summary>
        template <typename EditType>
        [[nodiscard]] edit_result picker_popup(
          const widget_scope &scope,
          field_mark_flags marks,
          std::span<f32> value,
          bool hdr,
          EditType &&edit,
          bool selection = false
        ) {
            edit_result result = {};
            if (opens_popup(scope, marks)) {
                open_popup(PICKER_POPUP_KEY);
                // The colour it opens on and its HDR choice, kept in the swatch's window while the popup is up.
                store_bool(PICKER_OPEN_STATE, true);
                store_bool(PICKER_HDR_STATE, hdr);
                for (usize index = 0; index < PICKER_BEFORE_STATE.size(); ++index) {
                    store_f32(PICKER_BEFORE_STATE[index], index < value.size() ? value[index] : 1.0f);
                }
            }
            std::array<f32, 4> before = {};
            for (usize index = 0; index < PICKER_BEFORE_STATE.size(); ++index) {
                before[index] = stored_f32(PICKER_BEFORE_STATE[index], index < value.size() ? value[index] : 1.0f);
            }
            const bool wasOpen = stored_bool(PICKER_OPEN_STATE, false);
            const bool openedHdr = stored_bool(PICKER_HDR_STATE, hdr);
            // Sized by the picker, not by the swatch: a 484 px swatch row left a 267 px picker in a popup of 429.
            const popup_menu popup(PICKER_POPUP_KEY, {.anchor = scope.bounds(), .openerWidth = false});
            if (popup.open()) {
                detail::join_results(result, edit(before, openedHdr));
                return result;
            }
            if (!wasOpen) {
                return result;
            }
            // Closed since the last frame: by Escape (ImGui closes the top popup on it before this frame's widgets),
            // which puts the colour it opened on back, or by a click outside, which keeps the colour.
            store_bool(PICKER_OPEN_STATE, false);
            if (!ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                return result;
            }
            if (selection) {
                // Discard the outstanding drag. The before chip belongs to just the primary object.
                return {.cancelled = true};
            }
            bool restored = false;
            for (usize index = 0; index < value.size(); ++index) {
                const bool unchanged = value[index] == before[index] ||
                  (std::isnan(value[index]) && std::isnan(before[index]));
                if (!unchanged) {
                    value[index] = before[index];
                    restored = true;
                }
            }
            if (restored) {
                result.started = true;
                result.changed = true;
                result.committed = true;
                // The end of the last drag in the picker, so the two are one undo step. After an edit that was none
                // (a typed hex) nothing joins, and putting the colour back is a step of its own.
                scope.kit().edits().report_drag(false);
            }
            return result;
        }
    }

    edit_result colour_swatch(
      std::string_view key,
      theme_colour &value,
      const colour_swatch_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        edit_result result = {};
        const widget_options options = detail::options_of(widget_kind::COLOUR_SWATCH);
        detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            detail::pointer_cursor(scope, swatch_clickable(props.marks));
            paint_swatch(scope, value, props.marks);
            // The picker in a kit popup under the swatch, keyed in the swatch's own id scope so every swatch has its
            // own, laid out at the popup's own cursor, never where a strip or group around the swatch would place it.
            const id_scope ids(key);
            std::array<f32, 4> channels = {
              static_cast<f32>(value.r),
              static_cast<f32>(value.g),
              static_cast<f32>(value.b),
              static_cast<f32>(value.a),
            };
            const edit_result exchanged = exchange_colour(scope, props.marks, channels, 255.0f, props.alpha, false);
            result = picker_popup(scope, props.marks, channels, false, [&](const std::array<f32, 4> &before, bool) {
                colour_picker_props picker = {};
                picker.alpha = props.alpha;
                picker.before = before;
                const edit_result edited = colour_picker(PICKER_KEY, value, picker);
                channels = {
                  static_cast<f32>(value.r),
                  static_cast<f32>(value.g),
                  static_cast<f32>(value.b),
                  static_cast<f32>(value.a),
                };
                return edited;
            });
            detail::join_results(result, exchanged);
            const auto byte = [](f32 channel) noexcept {
                return static_cast<u8>(std::lround(std::clamp(channel, 0.0f, 255.0f)));
            };
            value = theme_colour{byte(channels[0]), byte(channels[1]), byte(channels[2]), byte(channels[3])};
        });
        return result;
    }

    static edit_result float_swatch(
      std::string_view key,
      std::span<f32> channels,
      const colour_swatch_props &props,
      const std::optional<rect> &bounds,
      bool rowMenu,
      bool *picked = nullptr
    ) {
        CONJURE_ASSERT(channels.size() == 3 || channels.size() == 4, "a colour swatch has 3 or 4 float channels");
        edit_result result = {};
        if (channels.size() != 3 && channels.size() != 4) {
            return result;
        }
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = detail::options_of(widget_kind::COLOUR_SWATCH);
        detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            // A multi-object row supplies the last selected colour for its picker. Keep the mixed
            // appearance and leave copying and dragging out of the swatch disabled.
            const auto marks = picked != nullptr ? (props.marks & ~field_mark_flags::MIXED) : props.marks;
            detail::pointer_cursor(scope, swatch_clickable(marks));
            paint_swatch(scope, props.hdr ? shown_hdr_colour(channels) : shown_colour(channels), props.marks);
            const id_scope ids(key);
            const edit_result exchanged =
              exchange_colour(scope, props.marks, channels, 1.0f, props.alpha, props.hdr, rowMenu);
            const auto edit = [&](const std::array<f32, 4> &before, bool hdr) {
                // The channels as they are, unclamped with hdr: a colour brighter than white keeps its values.
                colour_picker_props picker = {};
                picker.alpha = props.alpha;
                picker.hdr = hdr;
                picker.before = before;
                kit.edits().type_in_picker(true);
                const edit_result edited = colour_picker(PICKER_KEY, channels, picker);
                kit.edits().type_in_picker(false);
                return edited;
            };
            result = picker_popup(scope, marks, channels, props.hdr, edit, picked != nullptr);
            if (picked != nullptr) {
                *picked = result.changed || result.committed;
            }
            detail::join_results(result, exchanged);
        });
        return result;
    }

    edit_result colour_swatch(
      std::string_view key,
      std::span<f32> channels,
      const colour_swatch_props &props,
      const std::optional<rect> &bounds
    ) {
        return float_swatch(key, channels, props, bounds, false);
    }

    math::vec2 measure(const colour_field_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), tokens.px(metric::CONTROL_TINY));
    }

    edit_result colour_field(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props,
      const std::optional<rect> &bounds
    ) {
        return detail::colour_row(key, channels, props, bounds, {});
    }

    // A displaced text edit can report its commit the next time this field is drawn. Keep it only while the
    // row was drawn continuously in this form and nobody (Undo or another editor command) replaced the colour.
    static bool stale_colour_text(const edit_result &edit, std::span<const f32> before) {
        constexpr std::array<std::string_view, 4> KEYS = {"text.r", "text.g", "text.b", "text.a"};
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const ImGuiID key = ImGui::GetID("colour.text.frame");
        const int frame = ImGui::GetFrameCount();
        if (edit.started && !edit.committed && !edit.cancelled && drag_of_frame() == 0) {
            for (usize index = 0; index < before.size(); ++index) {
                store_f32(KEYS[index], before[index]);
            }
            state.SetInt(key, frame);
            return false;
        }
        const int previous = state.GetInt(key);
        if (previous == 0) {
            return false;
        }
        bool stale = previous != frame - 1;
        for (usize index = 0; index < before.size() && !stale; ++index) {
            stale = stored_f32(KEYS[index]) != before[index];
        }
        const bool end = edit.committed || edit.cancelled || edit.started;
        state.SetInt(key, end ? 0 : (stale ? -1 : frame));
        return edit.committed && !edit.started && stale;
    }

    edit_result detail::colour_row(
      std::string_view key,
      std::span<f32> channels,
      const colour_field_props &props,
      const std::optional<rect> &bounds,
      std::string_view form,
      bool *picked
    ) {
        CONJURE_ASSERT(channels.size() == 3 || channels.size() == 4, "a colour field has 3 or 4 float channels");
        if (channels.size() != 3 && channels.size() != 4) {
            return {};
        }
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        // The row has no key and so no id of its own: the numbers take the key, and the swatch lies inside its scope.
        const widget_options options = detail::frame_options(widget_kind::CUSTOM);
        return detail::with_scope({}, bounds, size, options, [&](widget_scope &scope) {
            const layout_guard layout;
            const rect &area = scope.bounds();
            const f32 square = std::min(area.width(), area.height());
            const f32 end = std::max(area.min.x, area.max.x - square - tokens.px(metric::GAP_VECTOR));
            vector_field_props numbers = {.marks = props.marks, .tags = vector_tags::CHANNELS};
            numbers.mixed = props.mixed;
            numbers.editedAxes = props.editedAxes;
            numbers.number.speed = COLOUR_CHANNEL_SPEED;
            numbers.number.rounded = true;
            detail::limit_channel(numbers.number, props.hdr);
            const usize count = props.alpha ? channels.size() : 3;
            const rect values{area.min, math::vec2(end, area.max.y)};
            const bool hosted = !form.empty();
            std::array<f32, 4> before = {};
            std::copy_n(channels.begin(), count, before.begin());
            edit_result result = !hosted || form == "rgba" ?
              vector_field(key, channels.first(count), numbers, values) :
              colour_values(key, channels.first(count), props, values, form);
            const id_scope ids(key);
            if (hosted) {
                const id_scope mode(form);
                if (stale_colour_text(result, std::span(before).first(count))) {
                    std::copy_n(before.begin(), count, channels.begin());
                    result = {.cancelled = true, .refused = true};
                }
            }
            colour_swatch_props swatch = {.marks = props.marks, .alpha = props.alpha, .hdr = props.hdr};
            if (props.mixed != 0) {
                swatch.marks |= field_mark_flags::MIXED;
            }
            const rect last{math::vec2(area.max.x - square, area.min.y), area.max};
            const auto shown = hosted ? channels.first(count) : channels;
            detail::join_results(result, float_swatch(COLOUR_FIELD_SWATCH_KEY, shown, swatch, last, hosted, picked));
            return result;
        });
    }

    theme_colour shown_colour(std::span<const f32> channels) noexcept {
        const auto byte = [](f32 channel) noexcept {
            if (!std::isfinite(channel)) {
                return static_cast<u8>(0);
            }
            return static_cast<u8>(std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
        };
        theme_colour colour = {};
        colour.r = channels.size() > 0 ? byte(channels[0]) : static_cast<u8>(0);
        colour.g = channels.size() > 1 ? byte(channels[1]) : static_cast<u8>(0);
        colour.b = channels.size() > 2 ? byte(channels[2]) : static_cast<u8>(0);
        colour.a = channels.size() > 3 ? byte(channels[3]) : static_cast<u8>(255);
        return colour;
    }

    theme_colour shown_hdr_colour(std::span<const f32> channels) noexcept {
        f32 intensity = 1.0f;
        for (usize index = 0; index < std::min<usize>(channels.size(), 3); ++index) {
            if (std::isfinite(channels[index])) {
                intensity = std::max(intensity, channels[index]);
            }
        }
        std::array<f32, 4> divided = {};
        for (usize index = 0; index < std::min<usize>(channels.size(), 4); ++index) {
            divided[index] = index < 3 ? channels[index] / intensity : channels[index];
        }
        return shown_colour(std::span<const f32>(divided.data(), std::min<usize>(channels.size(), 4)));
    }

    math::vec2 measure(const asset_slot_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        const f32 lines = props.actions != nullptr && props.actions->preview ? 2.0f : 1.0f;
        return math::vec2(std::max(0.0f, props.width), tokens.px(metric::CONTROL_TINY) * lines);
    }

    namespace {
        constexpr std::string_view MISSING_ASSET_ICON = "asset.problem";

        /// <summary>
        /// The icon in an asset slot's square, centred: 'ink' (STRONG for an asset), FAINT for the kind of asset an
        /// empty slot takes ('empty'), every paint in the one disabled ink in a disabled slot. Nothing in a square too
        /// narrow.
        /// </summary>
        void paint_slot_icon(
          const widget_scope &scope,
          const rect &square,
          std::string_view icon,
          bool empty,
          colour_token ink
        ) {
            kit_context &kit = require_kit();
            const token_set &tokens = kit.tokens();
            const f32 size = std::round(ASSET_SLOT_ICON * tokens.scale);
            if (icon.empty() || square.width() < size) {
                return;
            }
            const math::vec2 corner(
              centre_in(square.min.x, square.width(), size),
              centre_in(square.min.y, square.height(), size)
            );
            const painter paint = scope.paint();
            if (!empty && !scope.disabled()) {
                paint.icon(icon, corner, size, ink);
                return;
            }
            if (paint.draw_list() == nullptr) {
                return;
            }
            const colour_token dim = scope.disabled() ? colour_token::DISABLED_TEXT : colour_token::FAINT;
            // Every paint of the icon in the one ink, its own token paints included (the dim rule, 3.16.12).
            (void) kit.icons().draw(
              *paint.draw_list(),
              icon,
              corner,
              size,
              tokens.colour(dim),
              tokens,
              icon_tint::CALLER
            );
        }

        /// <summary>
        /// The tile or row being dragged over the asset slot 'area', in the part of it the window shows; nullopt while
        /// none is, and over a slot that takes nothing (disabled or READ_ONLY).
        /// </summary>
        [[nodiscard]] std::optional<std::string_view> tile_over_slot(
          const widget_scope &scope,
          const asset_slot_props &props,
          const rect &area
        ) {
            if (scope.disabled() || has(props.marks, field_mark_flags::READ_ONLY)) {
                return std::nullopt;
            }
            const std::optional<std::string_view> carried = dragged_tile();
            const ImVec2 least(area.min.x, area.min.y);
            const ImVec2 most(area.max.x, area.max.y);
            if (!carried.has_value() || !ImGui::IsMouseHoveringRect(least, most) || !window_takes_drop()) {
                return std::nullopt;
            }
            return carried;
        }

        [[nodiscard]] bool slot_clear(std::string_view key, rect &field, const token_set &tokens) {
            const id_scope ids(key);
            const f32 side = std::min(field.width(), tokens.px(metric::CONTROL_TINY));
            const rect area = {math::vec2(field.max.x - side, field.min.y), field.max};
            field.max.x = std::max(field.min.x, area.min.x - tokens.px(metric::GAP_ROW));
            return icon_button("slot_clear", {
              .icon = "window.close", .label = "Clear",
              .size = icon_button_size::HEADER, .iconSize = metric::ICON_SMALL,
            }, area);
        }

        void slot_dropdown(
          widget_scope &scope,
          const asset_slot_props &props,
          asset_slot_actions &actions,
          bool editable
        ) {
            const dropdown_props button = {
              .value = props.display.empty() ? props.placeholder : props.display,
              .look = dropdown_look::FIELD,
              .height = control_height::TINY,
              .open = actions.open,
              .marks = props.marks,
              .placeholder = !actions.assigned,
              .icon = actions.object ? props.icon : std::string_view(),
            };
            if (draw(scope, button)) {
                const auto mouse = mouse_position();
                actions.reveal = actions.revealName && mouse_released(mouse_button::LEFT) && mouse &&
                  dropdown_text(button, scope.bounds()).contains(*mouse);
                actions.pick = !actions.reveal && editable;
            }
        }
    }

    edit_result asset_slot(
      std::string_view key,
      std::string &value,
      const asset_slot_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const bool object = props.actions != nullptr && props.actions->object;
        const auto options = detail::frame_options(object ? widget_kind::CUSTOM : widget_kind::ASSET_SLOT);
        const std::string_view frame = object ? std::string_view() : key;
        return detail::with_scope(frame, bounds, size, options, [&](widget_scope &scope) {
            const layout_guard layout;
            const rect &area = scope.bounds();
            asset_slot_actions *actions = props.actions;
            const f32 tiny = tokens.px(metric::CONTROL_TINY);
            const f32 height = std::min(area.height(), tiny);
            const f32 top = centre_in(area.min.y, area.height(), height);
            rect field = rect::at(math::vec2(area.min.x, top), math::vec2(std::max(area.width(), 0.0f), height));
            const bool editable = !scope.disabled() && !has(props.marks, field_mark_flags::READ_ONLY);
            const bool buttons = actions && (editable || (actions->keepButtons && scope.disabled()));
            if (actions != nullptr) {
                actions->cleared = false;
                actions->pick = false;
                actions->reveal = false;
                if (buttons && actions->assigned && slot_clear(key, field, tokens) && editable) {
                    actions->cleared = true;
                    value.clear();
                    return whole_edit();
                }
                if (actions->object) {
                    widget_scope button(key, field, detail::options_of(widget_kind::DROPDOWN));
                    slot_dropdown(button, props, *actions, editable);
                    return edit_result{};
                }
            }
            const f32 desired = actions != nullptr && actions->preview ? 2.0f * tiny : tiny;
            const f32 side = std::min({desired, area.height(), field.width()});
            const rect square = rect::at(
              math::vec2(area.min.x, centre_in(area.min.y, area.height(), side)), math::vec2(side)
            );
            const id_scope ids(key);
            if (actions != nullptr && editable) {
                widget_scope pick("slot_pick", square, detail::options_of(widget_kind::ICON_BUTTON));
                detail::pointer_cursor(pick);
                actions->pick = pick.pressed();
            }
            const colour_token line = scope.disabled() ? colour_token::DISABLED_LINE : colour_token::CONTROL_LINE;
            scope.describe(colour_token::SUNKEN, line, colour_token::CLEAR, type_role::BODY);
            if (scope.visible()) {
                const painter paint = scope.paint();
                const f32 radius = tokens.px(metric::RADIUS_FIELD);
                const u64 picture = actions != nullptr && actions->picture && !props.missing ? actions->picture() : 0;
                if (picture != 0) {
                    paint.image(picture, square, math::vec2(0.0f), math::vec2(1.0f), radius);
                    if (scope.disabled()) {
                        theme_colour veil = tokens.colour(colour_token::PANEL);
                        veil.a = static_cast<u8>(255.0f * DISABLED_SWATCH_MIX);
                        paint.fill_colour(square, veil, radius);
                    }
                } else if (props.thumbnail.has_value() && !props.missing) {
                    paint.fill_colour(square, swatch_colour(scope, *props.thumbnail), radius);
                } else {
                    paint.fill(square, colour_token::SUNKEN, radius);
                    const std::string_view icon = props.missing ? MISSING_ASSET_ICON : props.icon;
                    const colour_token ink = props.missing ? colour_token::WARNING : colour_token::STRONG;
                    paint_slot_icon(scope, square, icon, value.empty() && !props.missing, ink);
                }
                paint.stroke(square, line, radius);
            }
            // A drop lands anywhere on the slot. It is one edit, made and ended in the frame of the release; the drag
            // began in another panel, so the keyboard comes along.
            const std::optional<std::string_view> over = tile_over_slot(scope, props, area);
            const bool taken = over.has_value() && props.takesDrop && mouse_released(mouse_button::LEFT);
            const bool dropped = taken && value != *over;
            if (dropped) {
                value.assign(*over);
            }
            if (taken) {
                focus_window();
            } else if (over.has_value() && !props.takesDrop) {
                kit.refuse_drag(props.refusal);
            }
            field.min.x = std::min(square.max.x + tokens.px(metric::GAP_ROW), field.max.x);
            if (actions != nullptr && actions->revealName && !dropped) {
                widget_scope name("##name", field, detail::options_of(widget_kind::TEXT_FIELD));
                slot_dropdown(name, props, *actions, editable);
                if (over.has_value() && props.takesDrop && !taken && scope.visible()) {
                    scope.paint().stroke(
                      area,
                      colour_token::DROP_LINE,
                      tokens.px(metric::RADIUS_FIELD),
                      tokens.px(metric::OVERLINE)
                    );
                }
                return edit_result{};
            }
            if (buttons && !dropped) {
                const f32 width = std::min(field.width(), tiny);
                const rect arrow{math::vec2(field.max.x - width, field.min.y), field.max};
                field.max.x = std::max(field.min.x, arrow.min.x - tokens.px(metric::GAP_ROW));
                if (icon_button("slot_list", {
                  .icon = "chevron.down", .label = "Choose", .size = icon_button_size::HEADER,
                  .iconSize = metric::ICON_SMALL,
                }, arrow) && editable) {
                    actions->pick = true;
                }
            }
            // The name field as text_field draws it, with the display shown at rest (editor UX round 2, item 13: an
            // asset reference shows the asset's name, and an edit starts from its guid). Its default props give only
            // its size: the placeholder, the display and the marks are the look's.
            const text_field_props name = {};
            text_look look = {};
            look.placeholder = props.placeholder;
            look.display = props.display;
            look.marks = props.marks;
            if (props.missing) {
                look.restText = colour_token::WARNING;
            }
            const detail::hidden_label label("name");
            const math::vec2 nameSize = measure(name, kit.metrics(), tokens);
            widget_options nameOptions = detail::field_options(widget_kind::TEXT_FIELD);
            nameOptions.typed = false;      // as a reference field: Tab leaves the name there, Enter types the guid
            const edit_result typed = detail::with_scope(
              label.view(),
              field,
              nameSize,
              nameOptions,
              [&](widget_scope &nameScope) {
                  return edit_text(nameScope, value, look, label.c_str());
              }
            );
            if (over.has_value() && props.takesDrop && !taken && scope.visible()) {
                // Over the name field's own line. The edge a drop shows everywhere (3.16.12), never ImGui's rectangle.
                scope.paint().stroke(
                  area,
                  colour_token::DROP_LINE,
                  tokens.px(metric::RADIUS_FIELD),
                  tokens.px(metric::OVERLINE)
                );
            }
            return dropped ? whole_edit() : typed;
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Path field

    edit_result path_field(
      std::string_view key,
      std::string &value,
      const path_field_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const text_field_props text = {
          .placeholder = props.placeholder,
          .role = type_role::MONO,
          .placeholderRole = type_role::BODY,
          .height = props.height,
          .marks = props.marks,
          .takeFocus = props.takeFocus,
          .live = props.live,
          .suffix = props.suffix,
        };
        math::vec2 size = math::vec2(std::max(0.0f, props.width), height_of(props.height, tokens));
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        // The frame records nothing of its own: the field and the button inside it do.
        const widget_options options = detail::frame_options(widget_kind::CUSTOM);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            const layout_guard layout;
            const rect &area = scope.bounds();
            const button_props dots = {.label = "...", .height = control_height_of(props.height)};
            const f32 dotsWidth = std::min(area.width(), measure(dots, kit.metrics(), tokens).x);
            const f32 fieldRight = std::max(area.min.x, area.max.x - dotsWidth - tokens.px(metric::GAP_ROW));
            edit_result result = text_field(key, value, text, rect{area.min, math::vec2(fieldRight, area.max.y)});
            const path_picker &picker = kit.picker();
            // A READ_ONLY path is never changed (widget.h), through the dialog either.
            const bool readOnly = has(props.marks, field_mark_flags::READ_ONLY);
            const bool available = picker.pick != nullptr && picker.unavailable.empty();
            const bool usable = available && !readOnly;
            bool pressed = false;
            {
                const id_scope ids(key);
                const disabled_scope off(!usable);
                pressed = button("pick", dots, rect{math::vec2(area.max.x - dotsWidth, area.min.y), area.max});
                std::string_view reason = "Choose with the system's dialog";
                if (readOnly) {
                    reason = "This path is read-only";
                } else if (!available) {
                    reason = picker.unavailable.empty() ? std::string_view("No file picker here: type the path.") :
                      std::string_view(picker.unavailable);
                }
                (void) tooltip(reason);
            }
            if (!pressed || !usable) {
                return result;
            }
            // The dialog waits for the person: this frame stands still until it closes. A folder field opens at its
            // own path unless the props name a folder.
            const bool here = props.folder.empty() && props.kind == path_kind::PICK_FOLDER;
            const path_request request = {props.kind, props.filterName, props.extensions, here ? value : props.folder};
            std::optional<std::string> picked = picker.pick(request);
            if (picked.has_value()) {
                // A whole edit in one frame, as the enum field's choice: started, changed and committed together.
                value = std::move(*picked);
                result.started = true;
                result.changed = true;
                result.committed = true;
            }
            return result;
        });
    }
}
