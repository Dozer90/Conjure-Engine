#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/catalogue.h"
#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// catalogue.h: the widget catalogue (docs/design/04b_editor_widget_kit.md 3.16.9), held to the widgets in both
// directions. Widgets to descriptions: every entry point the six widget headers export is a description's widget or a
// helper named here, every widget kind the frame record knows is the kind or a part of a description, every props
// struct and item type has as many props as members, each of the member's kind and with its default, every list of
// enumeration or flag names is its enumeration's, in order and in full (read from the header), and every argument a
// description gives is one its function takes, required or not as C++ has it. Descriptions to widgets: every
// description has a drawing here that calls the widget it names, and drawing it records the description's kind and
// parts.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace conjure::editor::kit::catalogue_test {

    /// <summary>
    /// Converts to anything, so an aggregate's braced initialisation with n of them is well formed exactly while n is
    /// at most its member count. The conversion is const-lvalue qualified: where the member's type also has a
    /// constructor template that takes any argument (std::optional), that constructor binds the prvalue better and
    /// wins, instead of the two being ambiguous. It is only ever named in requires-expressions, which never evaluate
    /// it, so it is declared and never defined: neither constexpr nor inline (Clang reports an inline function left
    /// undefined, -Wundefined-inline), and in a namespace of its own rather than the anonymous one (Clang reports a
    /// function of internal linkage left undefined, -Wundefined-internal).
    /// </summary>
    struct any_member {
        template <typename Member>
        operator Member() const & noexcept;
    };
}

namespace {

    /*-----------------------------------------------------------------------*/
    // The members of an aggregate, by position

    template <typename Aggregate, usize... Index>
    [[nodiscard]] constexpr bool takes_members(std::index_sequence<Index...>) noexcept {
        return requires { Aggregate{(static_cast<void>(Index), catalogue_test::any_member{})...}; };
    }

    /// <summary>
    /// An aggregate's member count: the most initialisers its braced initialisation takes.
    /// </summary>
    template <typename Aggregate, usize Count = 0>
    [[nodiscard]] constexpr usize member_count() noexcept {
        if constexpr (Count > 64 || !takes_members<Aggregate>(std::make_index_sequence<Count + 1>{})) {
            return Count;
        } else {
            return member_count<Aggregate, Count + 1>();
        }
    }

    /// <summary>
    /// References to an aggregate's members, in declaration order.
    /// </summary>
    template <typename Aggregate>
    [[nodiscard]] auto members_of(const Aggregate &value) {
        constexpr usize COUNT = member_count<Aggregate>();
        if constexpr (COUNT == 1) {
            const auto &[m0] = value;
            return std::tie(m0);
        } else if constexpr (COUNT == 2) {
            const auto &[m0, m1] = value;
            return std::tie(m0, m1);
        } else if constexpr (COUNT == 3) {
            const auto &[m0, m1, m2] = value;
            return std::tie(m0, m1, m2);
        } else if constexpr (COUNT == 4) {
            const auto &[m0, m1, m2, m3] = value;
            return std::tie(m0, m1, m2, m3);
        } else if constexpr (COUNT == 5) {
            const auto &[m0, m1, m2, m3, m4] = value;
            return std::tie(m0, m1, m2, m3, m4);
        } else if constexpr (COUNT == 6) {
            const auto &[m0, m1, m2, m3, m4, m5] = value;
            return std::tie(m0, m1, m2, m3, m4, m5);
        } else if constexpr (COUNT == 7) {
            const auto &[m0, m1, m2, m3, m4, m5, m6] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6);
        } else if constexpr (COUNT == 8) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7);
        } else if constexpr (COUNT == 9) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8);
        } else if constexpr (COUNT == 10) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9);
        } else if constexpr (COUNT == 11) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10);
        } else if constexpr (COUNT == 12) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11);
        } else if constexpr (COUNT == 13) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12);
        } else if constexpr (COUNT == 14) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13);
        } else if constexpr (COUNT == 15) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14);
        } else if constexpr (COUNT == 16) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15);
        } else if constexpr (COUNT == 17) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16);
        } else if constexpr (COUNT == 18) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17);
        } else if constexpr (COUNT == 19) {
            const auto &[m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18);
        } else if constexpr (COUNT == 20) {
            const auto &[
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19
            ] = value;
            return std::tie(m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19);
        } else if constexpr (COUNT == 21) {
            const auto &[
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20
            ] = value;
            return std::tie(
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20
            );
        } else if constexpr (COUNT == 22) {
            const auto &[
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21
            ] = value;
            return std::tie(
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21
            );
        } else if constexpr (COUNT == 23) {
            const auto &[
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21, m22
            ] = value;
            return std::tie(
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21, m22
            );
        } else if constexpr (COUNT == 24) {
            const auto &[
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21,
              m22, m23
            ] = value;
            return std::tie(
              m0, m1, m2, m3, m4, m5, m6, m7, m8, m9, m10, m11, m12, m13, m14, m15, m16, m17, m18, m19, m20, m21,
              m22, m23
            );
        } else {
            static_assert(COUNT == 0, "members_of: a props struct with more than 24 members");
            return std::tuple<>();
        }
    }

    /*-----------------------------------------------------------------------*/
    // A member's kind and default, as the catalogue writes them

    template <typename Type>
    struct is_optional : std::false_type {};

    template <typename Type>
    struct is_optional<std::optional<Type>> : std::true_type {};

    template <typename Type>
    struct is_span : std::false_type {};

    template <typename Type, usize EXTENT>
    struct is_span<std::span<Type, EXTENT>> : std::true_type {};

    template <typename Type>
    inline constexpr bool IS_FLAG_SET =
      std::is_same_v<Type, corner_flags> || std::is_same_v<Type, field_mark_flags> ||
      std::is_same_v<Type, tree_drop_flags>;

    template <typename Type>
    inline constexpr bool IS_TOKEN =
      std::is_same_v<Type, tone> || std::is_same_v<Type, colour_token> || std::is_same_v<Type, metric> ||
      std::is_same_v<Type, type_role>;

    template <typename Type>
    inline constexpr bool IS_COLOUR = std::is_same_v<Type, theme_colour> || std::is_same_v<Type, std::array<f32, 4>>;

    /// <summary>
    /// Whether a member of this type may be described as the prop's kind (NULLABLE for an optional or a pointer).
    /// </summary>
    template <typename Type>
    [[nodiscard]] bool kind_fits(const prop_desc &prop) {
        if constexpr (is_optional<Type>::value) {
            return prop.has(prop_flags::NULLABLE) && kind_fits<typename Type::value_type>(prop);
        } else if constexpr (std::is_pointer_v<Type>) {
            return prop.has(prop_flags::NULLABLE) && prop.kind == prop_kind::RECORD;
        } else if constexpr (std::is_same_v<Type, std::string_view>) {
            return prop.kind == prop_kind::STRING || prop.kind == prop_kind::ICON;
        } else if constexpr (std::is_same_v<Type, bool>) {
            return prop.kind == prop_kind::BOOL;
        } else if constexpr (std::is_integral_v<Type>) {
            return prop.kind == prop_kind::INTEGER;
        } else if constexpr (std::is_floating_point_v<Type>) {
            return prop.kind == prop_kind::NUMBER;
        } else if constexpr (std::is_same_v<Type, tone>) {
            return prop.kind == prop_kind::TONE;
        } else if constexpr (std::is_same_v<Type, colour_token>) {
            return prop.kind == prop_kind::COLOUR_TOKEN;
        } else if constexpr (std::is_same_v<Type, metric>) {
            return prop.kind == prop_kind::METRIC;
        } else if constexpr (std::is_same_v<Type, type_role>) {
            return prop.kind == prop_kind::TYPE_ROLE;
        } else if constexpr (IS_FLAG_SET<Type>) {
            return prop.kind == prop_kind::FLAGS;
        } else if constexpr (std::is_enum_v<Type>) {
            return prop.kind == prop_kind::ENUM;
        } else if constexpr (is_span<Type>::value) {
            return prop.kind == prop_kind::LIST;
        } else if constexpr (std::is_same_v<Type, math::vec2>) {
            return prop.kind == prop_kind::VECTOR;
        } else if constexpr (std::is_same_v<Type, rect>) {
            return prop.kind == prop_kind::RECT;
        } else if constexpr (IS_COLOUR<Type>) {
            return prop.kind == prop_kind::COLOUR;
        } else {
            static_assert(std::is_class_v<Type>, "kind_fits: a member type the catalogue has no kind for");
            return prop.kind == prop_kind::RECORD;
        }
    }

    /// <summary>
    /// A number as the catalogue writes it: the shortest text that reads back, "inf" and "-inf" for no limit.
    /// </summary>
    template <typename Number>
    [[nodiscard]] std::string number_text(Number value) {
        if (std::isinf(value)) {
            return value > 0 ? "inf" : "-inf";
        }
        return std::format("{}", value);
    }

    /// <summary>
    /// A flag set as the catalogue writes it: the names of its bits joined by '|' ('values' names bit 0 first), "none"
    /// without one, and "?" for a bit 'values' has no name for.
    /// </summary>
    template <typename Flags>
    [[nodiscard]] std::string flags_text(Flags value, const prop_desc &prop) {
        const u64 bits = static_cast<u64>(value);
        if (bits == 0) {
            return "none";
        }
        std::string text = {};
        for (usize bit = 0; bit < 64; ++bit) {
            if ((bits & (u64{1} << bit)) == 0) {
                continue;
            }
            if (!text.empty()) {
                text += '|';
            }
            text += bit < prop.values.size() ? std::string(prop.values[bit]) : std::string("?");
        }
        return text;
    }

    /// <summary>
    /// A member's value as the catalogue writes a default (catalogue.h); "?" where it has no such text.
    /// </summary>
    template <typename Type>
    [[nodiscard]] std::string default_text(const Type &value, const prop_desc &prop) {
        if constexpr (is_optional<Type>::value) {
            return value.has_value() ? default_text(*value, prop) : std::string("none");
        } else if constexpr (std::is_pointer_v<Type>) {
            return value == nullptr ? std::string("none") : std::string("{}");
        } else if constexpr (std::is_same_v<Type, std::string_view>) {
            return std::string(value);
        } else if constexpr (std::is_same_v<Type, bool>) {
            return value ? "true" : "false";
        } else if constexpr (std::is_integral_v<Type> && std::is_unsigned_v<Type>) {
            // A view's "no row" (NO_VIEW_ROW) is a nullable prop's none.
            if (static_cast<u64>(value) == static_cast<u64>(NO_VIEW_ROW) && prop.has(prop_flags::NULLABLE)) {
                return "none";
            }
            return std::to_string(static_cast<u64>(value));
        } else if constexpr (std::is_integral_v<Type>) {
            return std::to_string(static_cast<i64>(value));
        } else if constexpr (std::is_floating_point_v<Type>) {
            return number_text(value);
        } else if constexpr (IS_TOKEN<Type>) {
            return std::string(to_string(value));
        } else if constexpr (IS_FLAG_SET<Type>) {
            return flags_text(value, prop);
        } else if constexpr (std::is_enum_v<Type>) {
            const usize index = static_cast<usize>(value);
            return index < prop.values.size() ? std::string(prop.values[index]) : std::string("?");
        } else if constexpr (is_span<Type>::value) {
            return value.empty() ? std::string("[]") : std::string("?");
        } else if constexpr (std::is_same_v<Type, math::vec2>) {
            return std::format("({}, {})", number_text(value.x), number_text(value.y));
        } else if constexpr (IS_COLOUR<Type> || std::is_same_v<Type, rect>) {
            // A colour or a rectangle a member holds by default has no text: such a prop is nullable.
            return "?";
        } else {
            // A record holds defaults of its own.
            return "{}";
        }
    }

    /// <summary>
    /// Holds 'props' to the members of 'Aggregate': as many props (arguments aside) as members, and member i of a
    /// default 'Aggregate' of prop i's kind and with its default. Returns the problems, one per line; empty when none.
    /// </summary>
    template <typename Aggregate>
    [[nodiscard]] std::string check_members(std::string_view owner, std::span<const prop_desc> props) {
        std::vector<const prop_desc *> members = {};
        for (const prop_desc &prop : props) {
            if (!prop.has(prop_flags::ARGUMENT)) {
                members.push_back(&prop);
            }
        }
        constexpr usize COUNT = member_count<Aggregate>();
        if (members.size() != COUNT) {
            return std::format("{}: {} members, {} described\n", owner, COUNT, members.size());
        }
        std::string problems = {};
        const Aggregate defaults = {};
        usize index = 0;
        const auto check = [&](const auto &member) {
            using member_type = std::remove_cvref_t<decltype(member)>;
            const prop_desc &prop = *members[index];
            if (!kind_fits<member_type>(prop)) {
                problems += std::format("{}.{}: not of kind '{}'\n", owner, prop.name, to_string(prop.kind));
            }
            const std::string actual = default_text(member, prop);
            if (actual != prop.defaultValue) {
                problems += std::format(
                  "{}.{}: the default is '{}', described as '{}'\n",
                  owner,
                  prop.name,
                  actual,
                  prop.defaultValue
                );
            }
            ++index;
        };
        std::apply(
          [&](const auto &...member) {
              (check(member), ...);
          },
          members_of(defaults)
        );
        return problems;
    }

    /// <summary>
    /// A props struct or item type by the name the catalogue gives it, with the check of its members.
    /// </summary>
    struct member_check {
        std::string_view type = {};
        std::string (*check)(std::string_view owner, std::span<const prop_desc> props) = nullptr;
    };

    template <typename Aggregate>
    [[nodiscard]] member_check checked(std::string_view type) noexcept {
        return member_check{type, &check_members<Aggregate>};
    }

    /// <summary>
    /// Every props struct and item type of the kit's widgets.
    /// </summary>
    [[nodiscard]] std::vector<member_check> member_checks() {
        return {
            checked<button_props>("button_props"),
            checked<icon_button_props>("icon_button_props"),
            checked<toggle_props>("toggle_props"),
            checked<segmented_props>("segmented_props"),
            checked<segment_item>("segment_item"),
            checked<checkbox_props>("checkbox_props"),
            checked<pin_toggle_props>("pin_toggle_props"),
            checked<nav_row_props>("nav_row_props"),
            checked<choice_card_props>("choice_card_props"),
            checked<badge_props>("badge_props"),
            checked<dot_props>("dot_props"),
            checked<label_props>("label_props"),
            checked<separator_props>("separator_props"),
            checked<dropdown_props>("dropdown_props"),
            checked<progress_props>("progress_props"),
            checked<sparkline_props>("sparkline_props"),
            checked<text_field_props>("text_field_props"),
            checked<search_field_props>("search_field_props"),
            checked<number_field_props>("number_field_props"),
            checked<vector_field_props>("vector_field_props"),
            checked<angle_field_props>("angle_field_props"),
            checked<enum_field_props>("enum_field_props"),
            checked<reference_field_props>("reference_field_props"),
            checked<colour_swatch_props>("colour_swatch_props"),
            checked<colour_field_props>("colour_field_props"),
            checked<asset_slot_props>("asset_slot_props"),
            checked<path_field_props>("path_field_props"),
            checked<colour_picker_props>("colour_picker_props"),
            checked<gradient_stops_props>("gradient_stops_props"),
            checked<menu_props>("menu_props"),
            checked<menu_item_props>("menu_item_props"),
            checked<popup_menu_props>("popup_menu_props"),
            checked<context_menu_props>("context_menu_props"),
            checked<popup_list_props>("popup_list_props"),
            checked<list_row>("list_row"),
            checked<dialog_props>("dialog_props"),
            checked<tree_view_props>("tree_view_props"),
            checked<tree_row>("tree_row"),
            checked<grid_view_props>("grid_view_props"),
            checked<grid_tile>("grid_tile"),
            checked<list_view_props>("list_view_props"),
            checked<log_line>("log_line"),
            checked<history_entry>("history_entry"),
            checked<table_view_props>("table_view_props"),
            checked<table_column>("table_column"),
            checked<table_row_props>("table_row_props"),
            checked<split_view_props>("split_view_props"),
            checked<empty_state_props>("empty_state_props"),
            checked<screen_props>("screen_props"),
            checked<status_segment>("status_segment"),
            checked<property_grid_props>("property_grid_props"),
            checked<property_section_props>("property_section_props"),
            checked<property_row_props>("property_row_props"),
            checked<property_group_props>("property_group_props"),
            checked<overlay_card_props>("overlay_card_props"),
            checked<overlay_span>("overlay_span"),
            checked<banner_props>("banner_props"),
            checked<picture_props>("picture_props"),
        };
    }

    /*-----------------------------------------------------------------------*/
    // Drawing each widget

    const rect AREA = rect::at(math::vec2(40.0f, 40.0f), math::vec2(240.0f, 26.0f));
    const math::vec2 VIEW_SIZE(320.0f, 160.0f);

    void frames(kit_test::kit_test_frame &frame, const std::function<void()> &body, i32 count) {
        for (i32 index = 0; index < count; ++index) {
            (void) frame.frame(body);
        }
    }

    /// <summary>
    /// A right click at 'at': the button goes down in one frame and up in the next, then one frame more.
    /// </summary>
    void right_click(kit_test::kit_test_frame &frame, const math::vec2 &at, const std::function<void()> &body) {
        frame.set_mouse(at, false);
        frames(frame, body, 1);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frames(frame, body, 1);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frames(frame, body, 2);
    }

    /// <summary>
    /// Draws a popup's body after opening it in the frame before.
    /// </summary>
    void opened(kit_test::kit_test_frame &frame, std::string_view key, const std::function<void()> &body) {
        bool first = true;
        const std::function<void()> opening = [&] {
            if (first) {
                open_popup(key);
                first = false;
            }
            body();
        };
        frames(frame, opening, 3);
    }

    /// <summary>
    /// A widget of the catalogue, drawn by calling what its description names: the frame record of the last frame
    /// holds what it recorded.
    /// </summary>
    struct drawing {
        std::string_view name = {};
        void (*draw)(kit_test::kit_test_frame &frame) = nullptr;
    };

    const std::array<segment_item, 2> SEGMENTS = {{{.label = "Local"}, {.label = "World"}}};
    const std::array<std::string_view, 2> NAMES = {"Box", "Sphere"};
    const std::array<f32, 4> SAMPLES = {16.6f, 16.8f, 17.1f, 16.4f};
    const std::array<list_row, 1> LIST_ROWS = {{{.text = "Cell (19) > Transform > Position", .detail = "(1, 2, 0)"}}};
    const std::array<table_column, 2> COLUMNS = {{
        {.header = "Path", .track = {.kind = slot_kind::FILL, .size = 40.0f}},
        {.header = "Type", .track = {.kind = slot_kind::FIXED, .size = 80.0f}},
    }};

    const std::array<drawing, 58> DRAWINGS = {{
        {"button", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) button("button", {.label = "Layout"}); }, 2);
        }},
        {"icon_button", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) icon_button("add", {.icon = "action.add", .label = "Add"}); }, 2);
        }},
        {"toggle", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) toggle("move", {.icon = "tool.move", .label = "Move", .on = true}); }, 2);
        }},
        {"segmented", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) segmented("space", {.items = SEGMENTS}); }, 2);
        }},
        {"checkbox", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) checkbox("grid", {.label = "Grid", .checked = true}); }, 2);
        }},
        {"pin_toggle", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) pin_toggle("pin", {.label = "Keep", .on = true}); }, 2);
        }},
        {"nav_row", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) nav_row("graphics", {.label = "Graphics", .selected = true}); }, 2);
        }},
        {"choice_card", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) choice_card("origin", {.label = "Origin", .selected = true}); }, 2);
        }},
        {"badge", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { badge({.text = "4"}); }, 2);
        }},
        {"dot", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { dot({}); }, 2);
        }},
        {"label", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { label({.text = "67 entities"}); }, 2);
        }},
        {"separator", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { separator(); }, 2);
        }},
        {"dropdown", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) dropdown("level", {.value = "All levels"}); }, 2);
        }},
        {"progress", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { progress({.fraction = 0.5f, .label = "50 %"}); }, 2);
        }},
        {"sparkline", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { sparkline("frame", {.values = SAMPLES, .label = "Frame"}); }, 2);
        }},
        {"text_field", [](kit_test::kit_test_frame &frame) {
            std::string value = "Cell (19)";
            frames(frame, [&] { (void) text_field("name", value); }, 2);
        }},
        {"search_field", [](kit_test::kit_test_frame &frame) {
            std::string value = {};
            frames(frame, [&] { (void) search_field("filter", value, {.placeholder = "Search"}); }, 2);
        }},
        {"number_field", [](kit_test::kit_test_frame &frame) {
            f64 value = 1.5;
            frames(frame, [&] { (void) number_field("mass", value); }, 2);
        }},
        {"vector_field", [](kit_test::kit_test_frame &frame) {
            std::array<f32, 3> value = {1.0f, 2.0f, 0.0f};
            frames(frame, [&] { (void) vector_field("position", value); }, 2);
        }},
        {"angle_field", [](kit_test::kit_test_frame &frame) {
            std::array<f32, 3> value = {0.0f, 90.0f, 0.0f};
            frames(frame, [&] { (void) angle_field("rotation", value); }, 2);
        }},
        {"enum_field", [](kit_test::kit_test_frame &frame) {
            usize selected = 0;
            frames(frame, [&] { (void) enum_field("shape", selected, {.names = NAMES}); }, 2);
        }},
        {"reference_field", [](kit_test::kit_test_frame &frame) {
            std::string value = "74fcd624-2d0f-5f74-99c9-c4b8a9ed367d";
            frames(frame, [&] { (void) reference_field("target", value, {.display = "Board"}); }, 2);
        }},
        {"colour_swatch", [](kit_test::kit_test_frame &frame) {
            theme_colour value = {200, 100, 50, 255};
            frames(frame, [&] { (void) colour_swatch("tint", value); }, 2);
        }},
        {"colour_field", [](kit_test::kit_test_frame &frame) {
            std::array<f32, 4> value = {0.25f, 0.722f, 1.0f, 0.5f};
            frames(frame, [&] { (void) colour_field("tint", value); }, 2);
        }},
        {"asset_slot", [](kit_test::kit_test_frame &frame) {
            std::string value = "textures/cell.png";
            frames(frame, [&] { (void) asset_slot("texture", value); }, 2);
        }},
        {"path_field", [](kit_test::kit_test_frame &frame) {
            std::string value = "textures";
            frames(frame, [&] { (void) path_field("folder", value, {.kind = path_kind::PICK_FOLDER}); }, 2);
        }},
        {"colour_picker", [](kit_test::kit_test_frame &frame) {
            theme_colour value = {200, 100, 50, 255};
            frames(frame, [&] { (void) colour_picker("picker", value); }, 2);
        }},
        {"gradient_stops", [](kit_test::kit_test_frame &frame) {
            std::vector<theme_gradient_stop> stops = {{{0, 0, 0, 255}, 0.0f}, {{255, 255, 255, 255}, 1.0f}};
            frames(frame, [&] { (void) gradient_stops("fill", stops); }, 2);
        }},
        {"menu_bar", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                const menu_bar bar = {};
                if (bar.open()) {
                    const menu file("file", {.label = "File"});
                }
            }, 2);
        }},
        {"menu", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                const menu_bar bar = {};
                if (bar.open()) {
                    const menu file("file", {.label = "File"});
                }
            }, 2);
        }},
        {"menu_item", [](kit_test::kit_test_frame &frame) {
            opened(frame, "items", [] {
                if (const popup_menu items("items"); items.open()) {
                    (void) menu_item("save", {.label = "Save", .shortcut = "Ctrl+S"});
                }
            });
        }},
        {"menu_separator", [](kit_test::kit_test_frame &frame) {
            opened(frame, "items", [] {
                if (const popup_menu items("items"); items.open()) {
                    (void) menu_item("save", {.label = "Save"});
                    menu_separator();
                    (void) menu_item("quit", {.label = "Quit"});
                }
            });
        }},
        {"popup_menu", [](kit_test::kit_test_frame &frame) {
            opened(frame, "layout_menu", [] {
                if (const popup_menu layouts("layout_menu"); layouts.open()) {
                    (void) menu_item("default", {.label = "Default"});
                }
            });
        }},
        {"context_menu", [](kit_test::kit_test_frame &frame) {
            const std::function<void()> body = [] {
                (void) button("entity", {.label = "Cell (19)"}, AREA);
                if (const context_menu rows; rows.open()) {
                    (void) menu_item("rename", {.label = "Rename"});
                }
            };
            right_click(frame, AREA.centre(), body);
        }},
        {"popup_list", [](kit_test::kit_test_frame &frame) {
            opened(frame, "pins", [] { (void) popup_list("pins", LIST_ROWS); });
        }},
        {"modal_dialog", [](kit_test::kit_test_frame &frame) {
            opened(frame, "unsaved", [] {
                const modal_dialog dialog("unsaved", {.title = "Unsaved changes"});
                if (dialog.open()) {
                    label({.text = "Save the scene?"});
                }
            });
        }},
        {"tooltip", [](kit_test::kit_test_frame &frame) {
            bool shown = false;
            const std::function<void()> body = [&] {
                (void) icon_button("focus", {.icon = "search", .label = "Focus"}, AREA);
                shown = tooltip("Frame the selection (F)");
            };
            frame.set_mouse(AREA.centre(), false);
            for (i32 rest = 0; rest < 60 && !shown; ++rest) {
                (void) frame.frame(body);
            }
        }},
        {"show_tooltip", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { show_tooltip("Cell (19): revealed"); }, 2);
        }},
        {"tree_view", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                tree_view tree("entities", {.rows = 2, .size = VIEW_SIZE});
                while (tree.step()) {
                    for (usize index = tree.first(); index < tree.last(); ++index) {
                        tree.row(index, {.name = index == 0 ? "Board" : "Cell (19)", .depth = static_cast<u16>(index)});
                    }
                }
            }, 2);
        }},
        {"grid_view", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                grid_view grid("assets", {.tiles = 2, .size = VIEW_SIZE});
                while (grid.step()) {
                    for (usize index = grid.first(); index < grid.last(); ++index) {
                        grid.tile(index, {.caption = "cell.png", .icon = "component.sprite"});
                    }
                }
            }, 2);
        }},
        {"list_view", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                {
                    list_view lines("lines", {.rows = 1, .look = list_look::LOG, .size = VIEW_SIZE});
                    while (lines.step()) {
                        for (usize index = lines.first(); index < lines.last(); ++index) {
                            lines.line(index, {.time = "12:02:41.118", .category = "editor", .message = "Ready"});
                        }
                    }
                }
                list_view entries("entries", {.rows = 1, .look = list_look::HISTORY, .size = VIEW_SIZE});
                while (entries.step()) {
                    for (usize index = entries.first(); index < entries.last(); ++index) {
                        (void) entries.entry(index, {.label = "Set 1 value", .current = true});
                    }
                }
            }, 2);
        }},
        {"table_view", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                table_view table("assets", {.columns = COLUMNS, .rows = 1, .size = VIEW_SIZE});
                while (table.step()) {
                    for (usize index = table.first(); index < table.last(); ++index) {
                        const table_row row(table, index);
                        label({.text = "scenes/main.scene.json"}, row.cell(0));
                    }
                }
            }, 2);
        }},
        {"split_view", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                split_view split("split");
                label({.text = "Folders"});
                split.second();
                label({.text = "Files"});
            }, 2);
        }},
        {"table_row", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                table_view table("assets", {.columns = COLUMNS, .rows = 1, .size = VIEW_SIZE, .selectable = true});
                while (table.step()) {
                    for (usize index = table.first(); index < table.last(); ++index) {
                        const table_row row(table, index, {.selected = true});
                        label({.text = "Scene"}, row.cell(1));
                    }
                }
            }, 2);
        }},
        {"empty_state", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) empty_state("no_match", {.text = "No match", .action = "Clear filter"}); }, 2);
        }},
        {"viewport_bar", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                const viewport_bar bar("##catalogue_bar", bar_edge::BOTTOM, 24.0f);
                if (bar.visible()) {
                    label({.text = "Ready"});
                }
            }, 2);
        }},
        {"screen", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                const screen start("##catalogue_screen", {.columnWidth = 320.0f});
                label({.text = "Open a project"});
            }, 2);
        }},
        {"toolbar_strip", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                toolbar_strip strip("tools", strip_size::TOOL);
                (void) button("clear", {.label = "Clear"});
            }, 2);
        }},
        {"toolbar_group", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                toolbar_strip strip("tools", strip_size::MAIN);
                const toolbar_group play(strip);
                (void) toggle("play", {.icon = "play.play", .label = "Play"});
            }, 2);
        }},
        {"status_strip", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                status_strip strip("status");
                strip.segment({.text = "Ready"});
            }, 2);
        }},
        {"panel_shell", [](kit_test::kit_test_frame &frame) {
            panel_chrome chrome("Catalogue", "catalogue");
            frames(frame, [&] {
                panel_shell shell(chrome);
                if (shell.begin()) {
                    shell.footer("1 item", {});
                    if (shell.begin_content()) {
                        label({.text = "Content"});
                    }
                }
            }, 2);
        }},
        {"property_grid", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                property_grid grid("components", {.width = 340.0f});
                property_section section(grid, "transform", {.title = "Transform"});
            }, 2);
        }},
        {"property_section", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                property_grid grid("components", {.width = 340.0f});
                property_section section(grid, "transform", {.title = "Transform"});
            }, 2);
        }},
        {"property_row", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                property_grid grid("components", {.width = 340.0f});
                property_section section(grid, "transform", {.title = "Transform"});
                const property_row row(section, "position", {.label = "Position"});
            }, 2);
        }},
        {"property_group", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                property_grid grid("components", {.width = 340.0f});
                property_section section(grid, "script", {.title = "Script"});
                const property_group group(section, "scripts", {.label = "Scripts", .detail = "2 items"});
            }, 2);
        }},
        {"overlay_card", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                overlay_card stats("stats", {.anchor = {.area = rect::at(math::vec2(0.0f), VIEW_SIZE)}});
                stats.span({.text = "60 fps"});
            }, 2);
        }},
        {"banner", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] {
                banner prefab("prefab");
                prefab.span({.text = "Prefab instance"});
            }, 2);
        }},
        {"picture", [](kit_test::kit_test_frame &frame) {
            frames(frame, [] { (void) picture("scene", {}, rect::at(math::vec2(0.0f), VIEW_SIZE)); }, 2);
        }},
    }};

    /// <summary>
    /// The kinds the last frame recorded.
    /// </summary>
    [[nodiscard]] std::set<widget_kind> recorded_kinds(kit_test::kit_test_frame &frame) {
        std::set<widget_kind> kinds = {};
        for (const record_item &item : frame.kit().record().items()) {
            kinds.insert(item.kind);
        }
        return kinds;
    }

    [[nodiscard]] bool is_lower_snake_case(std::string_view name) noexcept {
        if (name.empty() || name.front() == '_' || name.back() == '_') {
            return false;
        }
        for (const char character : name) {
            const bool allowed = (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') ||
              character == '_';
            if (!allowed) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool is_lower_camel_case(std::string_view name) noexcept {
        if (name.empty() || name.front() < 'a' || name.front() > 'z') {
            return false;
        }
        for (const char character : name) {
            const bool allowed = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
              (character >= '0' && character <= '9');
            if (!allowed) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool is_sentence(std::string_view text) noexcept {
        const bool capital = !text.empty() && ((text.front() >= 'A' && text.front() <= 'Z') ||
          (text.front() >= '0' && text.front() <= '9'));
        return capital && text.back() == '.';
    }

    /// <summary>
    /// The problems of one prop list (a widget's or an item's), one per line; empty when none.
    /// </summary>
    [[nodiscard]] std::string prop_problems(std::string_view owner, std::span<const prop_desc> props) {
        std::string problems = {};
        std::set<std::string_view> names = {};
        bool argumentsBegan = false;
        bool optionalArgumentsBegan = false;
        for (const prop_desc &prop : props) {
            const std::string where = std::format("{}.{}", owner, prop.name);
            if (!is_lower_camel_case(prop.name) || !names.insert(prop.name).second) {
                problems += where + ": not a unique lower camel case name\n";
            }
            if (!is_sentence(prop.summary)) {
                problems += where + ": the summary is not a sentence\n";
            }
            if (prop.has(prop_flags::TWO_WAY) && !prop.has(prop_flags::BINDABLE)) {
                problems += where + ": two-way but not bindable\n";
            }
            const bool named = prop.kind == prop_kind::ENUM || prop.kind == prop_kind::FLAGS;
            if (named == prop.values.empty()) {
                problems += where + ": enumeration names where the kind takes none, or none where it does\n";
            }
            const bool required = prop.has(prop_flags::REQUIRED);
            if (required && (!prop.has(prop_flags::ARGUMENT) || prop.has(prop_flags::NULLABLE))) {
                problems += where + ": required but not an argument, or nullable\n";
            }
            const bool textual = prop.kind == prop_kind::STRING || prop.kind == prop_kind::ICON;
            if (required != prop.defaultValue.empty() && !(textual && !required)) {
                problems += where + ": a default of \"\" is a required argument's alone (or a text's)\n";
            }
            if (required && optionalArgumentsBegan) {
                problems += where + ": a required argument after an optional one\n";
            }
            optionalArgumentsBegan = optionalArgumentsBegan || (prop.has(prop_flags::ARGUMENT) && !required);
            if (prop.kind == prop_kind::ENUM && !prop.has(prop_flags::NULLABLE) && !required) {
                bool found = false;
                for (const std::string_view value : prop.values) {
                    found = found || value == prop.defaultValue;
                }
                if (!found) {
                    problems += where + ": the default is not one of its names\n";
                }
            }
            for (const std::string_view value : prop.values) {
                if (!is_lower_snake_case(value)) {
                    problems += where + ": a name that is not lower snake case\n";
                }
            }
            if (prop.defaultValue == "none" && !prop.has(prop_flags::NULLABLE) && prop.kind != prop_kind::FLAGS &&
                prop.kind != prop_kind::ENUM && prop.kind != prop_kind::TONE) {
                problems += where + ": 'none' for a prop that is not nullable\n";
            }
            if (argumentsBegan && !prop.has(prop_flags::ARGUMENT)) {
                problems += where + ": a member after the arguments\n";
            }
            argumentsBegan = argumentsBegan || prop.has(prop_flags::ARGUMENT);
        }
        return problems;
    }
}

namespace {

    /*-----------------------------------------------------------------------*/
    // The widget headers, read as text

    /// <summary>
    /// The six headers that declare the kit's widgets.
    /// </summary>
    constexpr std::array<std::string_view, 6> WIDGET_HEADERS = {
        "conjure/editor/kit/controls.h", "conjure/editor/kit/fields.h", "conjure/editor/kit/colour_picker.h",
        "conjure/editor/kit/popups.h", "conjure/editor/kit/views.h", "conjure/editor/kit/containers.h",
    };

    /// <summary>
    /// The entry points of the widget headers that are no widget: layout and measure helpers, names, the popups'
    /// stack, colour conversions, and the frame machinery a panel and the dock space run on (panel_chrome, dock_chrome,
    /// dockspace_scope, property_reveal).
    /// </summary>
    constexpr std::array<std::string_view, 83> HELPER_ENTRY_POINTS = {
        "any_modal_open", "any_popup_open", "arrange", "arrange_colour_picker", "arrange_columns",
        "arrange_empty_state", "arrange_gradient_stops",
        "arrange_grid_tile", "arrange_list_row", "arrange_log_line", "arrange_menu_row", "arrange_number_track",
        "arrange_overlay",
        "arrange_progress", "arrange_property_row", "arrange_status", "arrange_tree_row", "arrange_vector",
        "banner_height", "banner_padding", "choice_card_picture", "close_current_popup", "close_popup",
        "colours_of", "dialog_body_span_of",
        "dock_chrome", "dockspace_scope", "dragged_tile", "draw", "drop_tree_row", "dropdown_text",
        "empty_state_text_size", "fill_least", "first_floating_place", "format_number",
        "gradient_colour", "gradient_handle",
        "grid_columns", "grid_tile_rect", "grid_tile_size",
        "hdr_intensity", "height_of", "intensity_text", "is_popup_open", "log_line_width", "log_time_width", "measure",
        "menu_bar_height", "menu_choice", "menu_row_width", "menu_search_index", "open_popup",
        "paint_checkerboard", "paint_mixed_mark", "panel_chrome", "parse_number", "place_overlay", "popup_id",
        "popup_list_size", "popup_px", "prompt_close_room", "prompt_form_row", "prompt_heading", "prompt_size",
        "property_label_room", "property_label_width",
        "property_reveal", "reveal_strength", "rounded_number",
        "shown_colour", "shown_hdr_colour", "size_of",
        "sparkline_points", "sparkline_range", "sparkline_sample_at", "spell_window_name", "tab_width", "to_hsv",
        "to_rgb", "to_string", "tooltip_due", "tooltip_size", "view_px",
    };

    /// <summary>
    /// The text of a public header ("conjure/editor/kit/controls.h") as the source tree holds it.
    /// </summary>
    [[nodiscard]] std::string header_text(std::string_view header) {
        const std::filesystem::path path =
          std::filesystem::path(CONJURE_EDITOR_TEST_INCLUDE_DIR) / std::filesystem::path(header);
        std::ifstream stream(path, std::ios::binary);
        REQUIRE_MESSAGE(stream.is_open(), path.string());
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] bool identifier_character(char character) noexcept {
        return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
    }

    [[nodiscard]] std::string_view trimmed(std::string_view text) noexcept {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
            text.remove_prefix(1);
        }
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
            text.remove_suffix(1);
        }
        return text;
    }

    /// <summary>
    /// The entry points a header exports: the name of each function and class declared CONJURE_API, outside comments.
    /// </summary>
    [[nodiscard]] std::set<std::string> exported_names(std::string_view text) {
        constexpr std::string_view API = "CONJURE_API";
        std::set<std::string> names = {};
        for (usize at = text.find(API); at != std::string_view::npos; at = text.find(API, at + API.size())) {
            const usize lineStart = text.rfind('\n', at) == std::string_view::npos ? 0 : text.rfind('\n', at) + 1;
            const std::string_view lead = trimmed(text.substr(lineStart, at - lineStart));
            if (lead.find("//") != std::string_view::npos) {
                continue;
            }
            usize cursor = at + API.size();
            if (lead.ends_with("class") || lead.ends_with("struct")) {
                while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor])) != 0) {
                    ++cursor;
                }
                const usize start = cursor;
                while (cursor < text.size() && identifier_character(text[cursor])) {
                    ++cursor;
                }
                names.insert(std::string(text.substr(start, cursor - start)));
                continue;
            }
            const usize open = text.find_first_of("(;{", cursor);
            if (open == std::string_view::npos || text[open] != '(') {
                continue;
            }
            usize end = open;
            while (end > cursor && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
                --end;
            }
            usize start = end;
            while (start > cursor && identifier_character(text[start - 1])) {
                --start;
            }
            if (start < end) {
                names.insert(std::string(text.substr(start, end - start)));
            }
        }
        return names;
    }

    /*-----------------------------------------------------------------------*/
    // Enumerations, read from their headers

    /// <summary>
    /// A list of names the catalogue gives (found by a prop that uses it) and the enumeration it names.
    /// </summary>
    struct enumeration_names {
        std::string_view owner = {};                    // a widget or an item type
        std::string_view prop = {};
        std::string_view header = {};                   // under engine/include
        std::string_view type = {};
    };

    /// <summary>
    /// Every list of names the catalogue holds, by the first prop that uses it.
    /// </summary>
    constexpr std::array<enumeration_names, 21> ENUMERATIONS = {{
        {"button", "look", "conjure/editor/kit/controls.h", "button_look"},
        {"button", "height", "conjure/editor/kit/controls.h", "control_height"},
        {"button", "corners", "conjure/editor/kit/paint.h", "corner_flags"},
        {"icon_button", "size", "conjure/editor/kit/controls.h", "icon_button_size"},
        {"separator", "direction", "conjure/editor/kit/controls.h", "separator_direction"},
        {"dropdown", "look", "conjure/editor/kit/controls.h", "dropdown_look"},
        {"label", "align", "conjure/editor/kit/paint.h", "text_align"},
        {"checkbox", "marks", "conjure/editor/kit/widget.h", "field_mark_flags"},
        {"text_field", "height", "conjure/editor/kit/fields.h", "field_height"},
        {"vector_field", "tags", "conjure/editor/kit/fields.h", "vector_tags"},
        {"path_field", "kind", "conjure/editor/kit/kit_context.h", "path_kind"},
        {"context_menu", "target", "conjure/editor/kit/popups.h", "context_target"},
        {"tree_row", "drops", "conjure/editor/kit/views.h", "tree_drop_flags"},
        {"list_view", "look", "conjure/editor/kit/views.h", "list_look"},
        {"log_line", "level", "conjure/core/log.h", "log_level"},
        {"viewport_bar", "edge", "conjure/editor/kit/containers.h", "bar_edge"},
        {"toolbar_strip", "size", "conjure/editor/kit/containers.h", "strip_size"},
        {"toolbar_group", "look", "conjure/editor/kit/containers.h", "group_look"},
        {"overlay_card", "look", "conjure/editor/kit/containers.h", "overlay_look"},
        {"picture", "backdrop", "conjure/editor/kit/containers.h", "picture_backdrop"},
        {"picture", "input", "conjure/editor/kit/containers.h", "picture_input"},
    }};

    /// <summary>
    /// The names an enumeration declared in 'text' gives, in lower snake case: an enumeration's enumerators in order
    /// (COUNT left out); a flag set's (a type named *_flags) single bits ("1 << n"), bit 0 first. Empty when the
    /// header does not declare it.
    /// </summary>
    [[nodiscard]] std::vector<std::string> enumerator_names(std::string_view text, std::string_view type) {
        const std::string opening = std::format("enum class {} :", type);
        const usize at = text.find(opening);
        if (at == std::string_view::npos) {
            return {};
        }
        const usize open = text.find('{', at);
        const usize close = text.find('}', open);
        std::string body = {};
        for (usize index = open + 1; index < close; ++index) {
            // A comment runs to the line's end.
            if (text[index] == '/' && index + 1 < close && text[index + 1] == '/') {
                index = text.find('\n', index);
                body += '\n';
                continue;
            }
            body += text[index];
        }
        const bool flags = type.ends_with("_flags");
        std::map<u32, std::string> bits = {};
        std::vector<std::string> names = {};
        usize start = 0;
        while (start <= body.size()) {
            const usize comma = std::min(body.find(',', start), body.size());
            const std::string_view entry = trimmed(std::string_view(body).substr(start, comma - start));
            start = comma + 1;
            if (entry.empty()) {
                continue;
            }
            const usize equals = entry.find('=');
            std::string name(trimmed(entry.substr(0, equals)));
            const std::string_view value = equals == std::string_view::npos ? std::string_view() :
              trimmed(entry.substr(equals + 1));
            for (char &character : name) {
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            }
            if (flags) {
                u32 bit = 0;
                const std::string_view digits = value.starts_with("1 << ") ? value.substr(5) : std::string_view();
                const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), bit);
                if (!digits.empty() && error == std::errc() && end == digits.data() + digits.size()) {
                    bits[bit] = name;
                }
                continue;
            }
            if (name != "count") {
                names.push_back(name);
            }
        }
        for (const auto &[bit, name] : bits) {
            CHECK(bit == names.size());
            names.push_back(name);
        }
        return names;
    }

    /// <summary>
    /// A prop of a widget or of an item type, by their names; nullptr when none.
    /// </summary>
    [[nodiscard]] const prop_desc *find_owned_prop(std::string_view owner, std::string_view name) {
        if (const widget_desc *widget = find_widget_desc(owner); widget != nullptr) {
            return find_prop(*widget, name);
        }
        for (const widget_desc &widget : widget_catalogue()) {
            for (const item_desc &item : widget.items) {
                if (item.name != owner) {
                    continue;
                }
                for (const prop_desc &prop : item.props) {
                    if (prop.name == name) {
                        return &prop;
                    }
                }
            }
        }
        return nullptr;
    }

    /*-----------------------------------------------------------------------*/
    // The arguments of each widget that takes some, held to its signature

    // Whether a widget's function takes arguments of these types (lvalues): a call of a function per widget, or the
    // construction of a class, with the arguments the catalogue describes between the key and the props. A pack keeps
    // every call dependent, so a call that does not compile reads false instead of failing the build.
    template <typename... Args>
    constexpr bool CALLS_TEXT_FIELD = requires(Args &...args) { text_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_SEARCH_FIELD = requires(Args &...args) { search_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_NUMBER_FIELD = requires(Args &...args) { number_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_VECTOR_FIELD = requires(Args &...args) { vector_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_ANGLE_FIELD = requires(Args &...args) { angle_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_ENUM_FIELD = requires(Args &...args) { enum_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_REFERENCE_FIELD = requires(Args &...args) { reference_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_COLOUR_SWATCH = requires(Args &...args) { colour_swatch(args...); };
    template <typename... Args>
    constexpr bool CALLS_COLOUR_FIELD = requires(Args &...args) { colour_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_ASSET_SLOT = requires(Args &...args) { asset_slot(args...); };
    template <typename... Args>
    constexpr bool CALLS_PATH_FIELD = requires(Args &...args) { path_field(args...); };
    template <typename... Args>
    constexpr bool CALLS_COLOUR_PICKER = requires(Args &...args) { colour_picker(args...); };
    template <typename... Args>
    constexpr bool CALLS_GRADIENT_STOPS = requires(Args &...args) { gradient_stops(args...); };
    template <typename... Args>
    constexpr bool CALLS_POPUP_LIST = requires(Args &...args) { popup_list(args...); };
    template <typename... Args>
    constexpr bool CALLS_TOOLTIP = requires(Args &...args) { tooltip(args...); };
    template <typename... Args>
    constexpr bool CALLS_SHOW_TOOLTIP = requires(Args &...args) { show_tooltip(args...); };
    template <typename Class, typename... Args>
    constexpr bool CONSTRUCTS = requires(Args &...args) { Class{args...}; };

    using key_type = std::string_view;
    using float_values = std::span<f32>;

    /// <summary>
    /// A widget's arguments as its signature takes them: their kinds in the catalogue's order and how many of them
    /// have no default; whether it takes arguments of those kinds (every one, and the required ones alone), and
    /// whether it would take a call without its required ones, which must not compile.
    /// </summary>
    struct argument_signature {
        std::string_view widget = {};
        std::array<prop_kind, 3> kinds = {};
        usize count = 0;
        usize required = 0;
        bool takes = false;
        bool takesWithoutRequired = false;
    };

    const std::array<argument_signature, 20> ARGUMENT_SIGNATURES = {{
        {"text_field", {prop_kind::STRING}, 1, 1, CALLS_TEXT_FIELD<key_type, std::string, text_field_props>,
          CALLS_TEXT_FIELD<key_type, text_field_props>},
        {"search_field", {prop_kind::STRING}, 1, 1, CALLS_SEARCH_FIELD<key_type, std::string, search_field_props>,
          CALLS_SEARCH_FIELD<key_type, search_field_props>},
        {"number_field", {prop_kind::NUMBER}, 1, 1,
          CALLS_NUMBER_FIELD<key_type, f64, number_field_props> && CALLS_NUMBER_FIELD<key_type, f32> &&
            CALLS_NUMBER_FIELD<key_type, i32>,
          CALLS_NUMBER_FIELD<key_type, number_field_props>},
        {"vector_field", {prop_kind::LIST}, 1, 1, CALLS_VECTOR_FIELD<key_type, float_values, vector_field_props>,
          CALLS_VECTOR_FIELD<key_type, vector_field_props>},
        {"angle_field", {prop_kind::LIST}, 1, 1, CALLS_ANGLE_FIELD<key_type, float_values, angle_field_props>,
          CALLS_ANGLE_FIELD<key_type, angle_field_props>},
        {"enum_field", {prop_kind::INTEGER}, 1, 1, CALLS_ENUM_FIELD<key_type, usize, enum_field_props>,
          CALLS_ENUM_FIELD<key_type, enum_field_props>},
        {"reference_field", {prop_kind::STRING}, 1, 1,
          CALLS_REFERENCE_FIELD<key_type, std::string, reference_field_props>,
          CALLS_REFERENCE_FIELD<key_type, reference_field_props>},
        {"colour_swatch", {prop_kind::COLOUR}, 1, 1,
          CALLS_COLOUR_SWATCH<key_type, theme_colour, colour_swatch_props> &&
            CALLS_COLOUR_SWATCH<key_type, float_values, colour_swatch_props>,
          CALLS_COLOUR_SWATCH<key_type, colour_swatch_props>},
        {"colour_field", {prop_kind::LIST}, 1, 1,
          CALLS_COLOUR_FIELD<key_type, float_values, colour_field_props>,
          CALLS_COLOUR_FIELD<key_type, colour_field_props>},
        {"asset_slot", {prop_kind::STRING}, 1, 1, CALLS_ASSET_SLOT<key_type, std::string, asset_slot_props>,
          CALLS_ASSET_SLOT<key_type, asset_slot_props>},
        {"path_field", {prop_kind::STRING}, 1, 1, CALLS_PATH_FIELD<key_type, std::string, path_field_props>,
          CALLS_PATH_FIELD<key_type, path_field_props>},
        {"colour_picker", {prop_kind::COLOUR}, 1, 1,
          CALLS_COLOUR_PICKER<key_type, theme_colour, colour_picker_props> &&
            CALLS_COLOUR_PICKER<key_type, float_values, colour_picker_props>,
          CALLS_COLOUR_PICKER<key_type, colour_picker_props>},
        {"gradient_stops", {prop_kind::LIST}, 1, 1,
          CALLS_GRADIENT_STOPS<key_type, std::vector<theme_gradient_stop>, gradient_stops_props>,
          CALLS_GRADIENT_STOPS<key_type, gradient_stops_props>},
        {"popup_list", {prop_kind::LIST}, 1, 1,
          CALLS_POPUP_LIST<key_type, std::span<const list_row>, popup_list_props>,
          CALLS_POPUP_LIST<key_type, popup_list_props>},
        {"tooltip", {prop_kind::STRING}, 1, 1, CALLS_TOOLTIP<std::string_view>, CALLS_TOOLTIP<>},
        {"show_tooltip", {prop_kind::STRING}, 1, 1, CALLS_SHOW_TOOLTIP<std::string_view>, CALLS_SHOW_TOOLTIP<>},
        {"viewport_bar", {prop_kind::ENUM, prop_kind::NUMBER, prop_kind::BOOL}, 3, 2,
          CONSTRUCTS<viewport_bar, key_type, bar_edge, f32, bool> && CONSTRUCTS<viewport_bar, key_type, bar_edge, f32>,
          CONSTRUCTS<viewport_bar, key_type, bar_edge>},
        {"toolbar_strip", {prop_kind::ENUM}, 1, 0,
          CONSTRUCTS<toolbar_strip, key_type, strip_size> && CONSTRUCTS<toolbar_strip, key_type>, false},
        {"toolbar_group", {prop_kind::ENUM}, 1, 0,
          CONSTRUCTS<toolbar_group, toolbar_strip, group_look> && CONSTRUCTS<toolbar_group, toolbar_strip>, false},
        {"panel_shell", {prop_kind::RECORD}, 1, 1, CONSTRUCTS<panel_shell, panel_chrome>, CONSTRUCTS<panel_shell>},
    }};
}

TEST_SUITE("editor/kit/catalogue") {

    TEST_CASE("widget_catalogue - one description per widget, named in lower snake case and found by its name") {
        const std::span<const widget_desc> catalogue = widget_catalogue();
        REQUIRE(catalogue.size() == DRAWINGS.size());
        std::set<std::string_view> names = {};
        for (const widget_desc &widget : catalogue) {
            CAPTURE(widget.name);
            CHECK(is_lower_snake_case(widget.name));
            CHECK(names.insert(widget.name).second);
            CHECK(widget.version >= 1);
            CHECK(widget.kind != widget_kind::COUNT);
            CHECK(is_sentence(widget.summary));
            CHECK_FALSE(widget.example.empty());
            CHECK(widget.header.starts_with("conjure/editor/kit/"));
            CHECK(find_widget_desc(widget.name) == &widget);
        }
        CHECK(find_widget_desc("") == nullptr);
        CHECK(find_widget_desc("Button") == nullptr);
        CHECK(find_widget_desc("not_a_widget") == nullptr);
    }

    TEST_CASE("widget_catalogue - props, events and items are well formed") {
        std::string problems = {};
        for (const widget_desc &widget : widget_catalogue()) {
            problems += prop_problems(widget.name, widget.props);
            if (widget.propsType.empty()) {
                for (const prop_desc &prop : widget.props) {
                    if (!prop.has(prop_flags::ARGUMENT)) {
                        problems += std::format("{}.{}: a member without a props struct\n", widget.name, prop.name);
                    }
                }
            }
            std::set<std::string_view> events = {};
            for (const event_desc &event : widget.events) {
                const bool unique = events.insert(event.name).second;
                if (!is_lower_camel_case(event.name) || !unique || !is_sentence(event.summary)) {
                    problems += std::format("{} event {}: not a unique name with a summary\n", widget.name, event.name);
                }
            }
            if ((widget.children == children_kind::ITEMS) == widget.items.empty()) {
                problems += std::format("{}: items where it holds none, or none where it holds items\n", widget.name);
            }
            for (const item_desc &item : widget.items) {
                if (!is_lower_snake_case(item.name) || item.props.empty() || !is_sentence(item.summary)) {
                    problems += std::format("{} item {}: no props or no summary\n", widget.name, item.name);
                }
                problems += prop_problems(item.name, item.props);
                for (const prop_desc &prop : item.props) {
                    if (prop.has(prop_flags::ARGUMENT)) {
                        problems += std::format("{}.{}: an item has no arguments\n", item.name, prop.name);
                    }
                }
            }
        }
        CHECK_MESSAGE(problems.empty(), problems);
    }

    TEST_CASE("widget_catalogue - a prop is found by its name") {
        const widget_desc *button = find_widget_desc("button");
        REQUIRE(button != nullptr);
        const prop_desc *look = find_prop(*button, "look");
        REQUIRE(look != nullptr);
        CHECK(look->kind == prop_kind::ENUM);
        CHECK(look->defaultValue == "framed");
        REQUIRE(look->values.size() == 4);
        CHECK(look->values[3] == "primary");
        CHECK(find_prop(*button, "Look") == nullptr);
        CHECK(find_prop(*button, "") == nullptr);
        const widget_desc *field = find_widget_desc("text_field");
        REQUIRE(field != nullptr);
        const prop_desc *value = find_prop(*field, "value");
        REQUIRE(value != nullptr);
        CHECK(value->has(prop_flags::ARGUMENT));
        CHECK(value->has(prop_flags::TWO_WAY));
        CHECK(value->has(prop_flags::BINDABLE));
        CHECK(value->has(prop_flags::REQUIRED));
        CHECK(value->defaultValue.empty());
        CHECK_FALSE(value->has(prop_flags::NULLABLE));
        // An argument with a C++ default is optional and keeps it.
        const widget_desc *bar = find_widget_desc("viewport_bar");
        REQUIRE(bar != nullptr);
        const prop_desc *navigable = find_prop(*bar, "navigable");
        REQUIRE(navigable != nullptr);
        CHECK(navigable->has(prop_flags::ARGUMENT));
        CHECK_FALSE(navigable->has(prop_flags::REQUIRED));
        CHECK(navigable->defaultValue == "true");
    }

    TEST_CASE("widget_catalogue - every widget kind is the kind or a part of a description") {
        std::set<widget_kind> described = {};
        for (const widget_desc &widget : widget_catalogue()) {
            described.insert(widget.kind);
            described.insert(widget.parts.begin(), widget.parts.end());
        }
        for (usize index = 0; index < static_cast<usize>(widget_kind::COUNT); ++index) {
            const widget_kind kind = static_cast<widget_kind>(index);
            CAPTURE(to_string(kind));
            if (kind == widget_kind::CUSTOM) {
                // What a widget without an item of its own is described with, and what the kit's internals record.
                continue;
            }
            CHECK(described.contains(kind));
        }
    }

    TEST_CASE("exported_names - reads functions and classes declared CONJURE_API, not those in comments") {
        constexpr std::string_view SAMPLE = R"(
    /// <summary>
    /// A widget (CONJURE_API widget_in_a_comment()).
    /// </summary>
    [[nodiscard]] CONJURE_API bool button(
      std::string_view key,
      const button_props &props
    );
    CONJURE_API void separator(const separator_props &props = {});
    [[nodiscard]] CONJURE_API std::optional<usize> segmented(std::string_view key);
    class CONJURE_API tree_view final {
    // CONJURE_API void commented_out();
    CONJURE_API constexpr usize NOT_A_FUNCTION = 4;
)";
        const std::set<std::string> names = exported_names(SAMPLE);
        CHECK(names == std::set<std::string>{"button", "segmented", "separator", "tree_view"});
    }

    TEST_CASE("widget_catalogue - every entry point of the widget headers is a described widget or a named helper") {
        std::map<std::string, std::string> exported = {};
        for (const std::string_view header : WIDGET_HEADERS) {
            for (const std::string &name : exported_names(header_text(header))) {
                exported.emplace(name, std::string(header));
            }
        }
        const std::set<std::string_view> helpers(HELPER_ENTRY_POINTS.begin(), HELPER_ENTRY_POINTS.end());
        CHECK(helpers.size() == HELPER_ENTRY_POINTS.size());
        // Every exported widget has its description; a helper is named as one.
        for (const auto &[name, header] : exported) {
            CAPTURE(name);
            CAPTURE(header);
            const widget_desc *widget = find_widget_desc(name);
            CHECK((widget != nullptr || helpers.contains(name)));
            CHECK_FALSE((widget != nullptr && helpers.contains(name)));
        }
        // Every description names an entry point of its own header, and every helper is still exported.
        for (const widget_desc &widget : widget_catalogue()) {
            CAPTURE(widget.name);
            const auto found = exported.find(std::string(widget.name));
            REQUIRE(found != exported.end());
            CHECK(found->second == widget.header);
        }
        for (const std::string_view helper : HELPER_ENTRY_POINTS) {
            CAPTURE(helper);
            CHECK(exported.contains(std::string(helper)));
        }
    }

    TEST_CASE("widget_catalogue - every list of names is its enumeration's, every enumerator and bit in order") {
        // Each list once, by the first prop that uses it.
        std::map<const std::string_view *, const enumeration_names *> lists = {};
        for (const enumeration_names &entry : ENUMERATIONS) {
            CAPTURE(entry.owner);
            CAPTURE(entry.prop);
            const prop_desc *prop = find_owned_prop(entry.owner, entry.prop);
            REQUIRE(prop != nullptr);
            CHECK(lists.emplace(prop->values.data(), &entry).second);
            const std::vector<std::string> expected = enumerator_names(header_text(entry.header), entry.type);
            REQUIRE_FALSE(expected.empty());
            CHECK(prop->kind == (entry.type.ends_with("_flags") ? prop_kind::FLAGS : prop_kind::ENUM));
            REQUIRE(prop->values.size() == expected.size());
            for (usize index = 0; index < expected.size(); ++index) {
                CAPTURE(index);
                CHECK(prop->values[index] == expected[index]);
            }
        }
        // Every prop of an enumeration or a flag set uses one of those lists.
        const auto check_listed = [&lists](std::string_view owner, const prop_desc &prop) {
            if (prop.kind != prop_kind::ENUM && prop.kind != prop_kind::FLAGS) {
                return;
            }
            CAPTURE(owner);
            CAPTURE(prop.name);
            CHECK(lists.contains(prop.values.data()));
        };
        for (const widget_desc &widget : widget_catalogue()) {
            for (const prop_desc &prop : widget.props) {
                check_listed(widget.name, prop);
            }
            for (const item_desc &item : widget.items) {
                for (const prop_desc &prop : item.props) {
                    check_listed(item.name, prop);
                }
            }
        }
    }

    TEST_CASE("enumerator_names - an enumeration's names in order, a flag set's single bits, COUNT and comments out") {
        constexpr std::string_view SAMPLE = R"(
    enum class sample_look : u8 {
        FRAMED = 0,     // a comment, with a comma
        GHOST,
        COUNT
    };
    enum class sample_flags : u8 {
        NONE = 0,
        LEFT = 1 << 1,
        TOP = 1 << 0,
        BOTH = LEFT | TOP
    };
)";
        CHECK(enumerator_names(SAMPLE, "sample_look") == std::vector<std::string>{"framed", "ghost"});
        CHECK(enumerator_names(SAMPLE, "sample_flags") == std::vector<std::string>{"top", "left"});
        CHECK(enumerator_names(SAMPLE, "absent_look").empty());
    }

    TEST_CASE("widget_catalogue - every argument a description gives is its signature's, required as C++ has it") {
        std::set<std::string_view> signed_widgets = {};
        for (const argument_signature &signature : ARGUMENT_SIGNATURES) {
            CAPTURE(signature.widget);
            CHECK(signed_widgets.insert(signature.widget).second);
            const widget_desc *widget = find_widget_desc(signature.widget);
            REQUIRE(widget != nullptr);
            // The widget takes arguments of the kinds described, and refuses a call without its first required one.
            CHECK(signature.takes);
            CHECK_FALSE(signature.takesWithoutRequired);
            std::vector<const prop_desc *> arguments = {};
            for (const prop_desc &prop : widget->props) {
                if (prop.has(prop_flags::ARGUMENT)) {
                    arguments.push_back(&prop);
                }
            }
            REQUIRE(arguments.size() == signature.count);
            usize required = 0;
            for (usize index = 0; index < arguments.size(); ++index) {
                CAPTURE(arguments[index]->name);
                CHECK(arguments[index]->kind == signature.kinds[index]);
                required += arguments[index]->has(prop_flags::REQUIRED) ? 1u : 0u;
            }
            CHECK(required == signature.required);
        }
        // Every description with arguments has its signature here.
        for (const widget_desc &widget : widget_catalogue()) {
            const auto argument = [](const prop_desc &prop) {
                return prop.has(prop_flags::ARGUMENT);
            };
            const bool takesArguments = std::any_of(widget.props.begin(), widget.props.end(), argument);
            CAPTURE(widget.name);
            CHECK(takesArguments == signed_widgets.contains(widget.name));
        }
    }

    TEST_CASE("widget_catalogue - each description draws its widget, which records the kind and parts it names") {
        std::set<std::string_view> drawn = {};
        for (const drawing &entry : DRAWINGS) {
            CAPTURE(entry.name);
            CHECK(drawn.insert(entry.name).second);
            const widget_desc *widget = find_widget_desc(entry.name);
            REQUIRE_MESSAGE(widget != nullptr, "a drawing of a widget the catalogue does not describe");
            kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
            entry.draw(frame);
            const std::set<widget_kind> kinds = recorded_kinds(frame);
            CHECK_FALSE(kinds.empty());
            // CUSTOM: a frame or a popup that records nothing of its own, only what it holds.
            CHECK((widget->kind == widget_kind::CUSTOM || kinds.contains(widget->kind)));
            for (const widget_kind part : widget->parts) {
                CAPTURE(to_string(part));
                CHECK(kinds.contains(part));
            }
            CHECK(frame.last_canary().vertices == 0);
        }
        for (const widget_desc &widget : widget_catalogue()) {
            CAPTURE(widget.name);
            CHECK(drawn.contains(widget.name));
        }
    }

    TEST_CASE("widget_catalogue - the props match each props struct's members in number, kind and default") {
        const std::vector<member_check> checks = member_checks();
        std::set<std::string_view> used = {};
        std::string problems = {};
        for (const widget_desc &widget : widget_catalogue()) {
            if (widget.propsType.empty()) {
                continue;
            }
            used.insert(widget.propsType);
            const auto check = std::find_if(checks.begin(), checks.end(), [&](const member_check &candidate) {
                return candidate.type == widget.propsType;
            });
            if (check == checks.end()) {
                problems += std::format("{}: no member check for {}\n", widget.name, widget.propsType);
                continue;
            }
            problems += check->check(widget.propsType, widget.props);
        }
        for (const widget_desc &widget : widget_catalogue()) {
            for (const item_desc &item : widget.items) {
                used.insert(item.name);
                const auto check = std::find_if(checks.begin(), checks.end(), [&](const member_check &candidate) {
                    return candidate.type == item.name;
                });
                if (check == checks.end()) {
                    problems += std::format("{}: no member check for item {}\n", widget.name, item.name);
                    continue;
                }
                problems += check->check(item.name, item.props);
            }
        }
        for (const member_check &check : checks) {
            if (!used.contains(check.type)) {
                problems += std::format("{}: no description uses it\n", check.type);
            }
        }
        CHECK_MESSAGE(problems.empty(), problems);

        // Checking a default only exercises ITEM. Check the names at the actual ordinals a caller can pass.
        const auto &target = CONJURE_REQUIRE_NOT_NULL(find_owned_prop("context_menu", "target"));
        for (const auto choice : {context_target::ITEM, context_target::WINDOW, context_target::NONE}) {
            const auto index = static_cast<usize>(choice);
            REQUIRE(index < target.values.size());
            CHECK(target.values[index] == to_string(choice));
        }
    }

    TEST_CASE("widget_catalogue - a member check finds a missing prop, a prop too many, a wrong kind and a default") {
        const std::array<prop_desc, 2> exact = {{
            {"label", prop_kind::STRING, "", {}, prop_flags::BINDABLE, "The text."},
            {"emphasis", prop_kind::TONE, "persist", {}, prop_flags::NONE, "The tone."},
        }};
        CHECK(check_members<badge_props>("badge_props", exact).empty());
        CHECK_FALSE(check_members<badge_props>("badge_props", std::span(exact).first(1)).empty());
        const std::array<prop_desc, 3> tooMany = {{exact[0], exact[1], exact[1]}};
        CHECK_FALSE(check_members<badge_props>("badge_props", tooMany).empty());
        std::array<prop_desc, 2> wrongKind = exact;
        wrongKind[1].kind = prop_kind::COLOUR_TOKEN;
        CHECK(check_members<badge_props>("badge_props", wrongKind).find("not of kind") != std::string::npos);
        std::array<prop_desc, 2> wrongDefault = exact;
        wrongDefault[1].defaultValue = "accent";
        CHECK(check_members<badge_props>("badge_props", wrongDefault).find("the default is 'persist'") !=
          std::string::npos);
        // An argument is not a member.
        const std::array<prop_desc, 3> withArgument = {{
            exact[0], exact[1], {"value", prop_kind::STRING, "", {}, prop_flags::ARGUMENT, "An argument."},
        }};
        CHECK(check_members<badge_props>("badge_props", withArgument).empty());
    }

    TEST_CASE("member_count - counts an aggregate's members, optional and nested ones too") {
        CHECK(member_count<badge_props>() == 2);
        // editor UX round 2, items 2, 3, 7 and 12: button_props gains its accessible name.
        CHECK(member_count<button_props>() == 15);
        CHECK(member_count<progress_props>() == 3);
        CHECK(member_count<banner_props>() == 2);
        // editor UX round 2, item 14f: vector_field_props gains the per-component persisted bits. Editing several
        // objects: and the components an edit changed.
        CHECK(member_count<vector_field_props>() == 7);
        CHECK(member_count<colour_picker_props>() == 3);
        // editor UX round 2, item 15: tree_row gains pinned and markers. #489: and the dot after the name.
        // #458: and what a drag of the row carries. #461: and the tooltip of the arrow that opens it.
        CHECK(member_count<tree_row>() == 24);
    }

    TEST_CASE("prop_kind - every kind has a lower snake case name, and none outside the enumeration") {
        std::set<std::string_view> names = {};
        for (u8 index = 0; index <= static_cast<u8>(prop_kind::RECORD); ++index) {
            const std::string_view name = to_string(static_cast<prop_kind>(index));
            CAPTURE(index);
            CHECK(is_lower_snake_case(name));
            CHECK(names.insert(name).second);
        }
        CHECK(to_string(prop_kind::COLOUR_TOKEN) == "colour_token");
        CHECK(to_string(static_cast<prop_kind>(static_cast<u8>(prop_kind::RECORD) + 1)).empty());
    }

    TEST_CASE("children_kind - every kind has a name, and none outside the enumeration") {
        CHECK(to_string(children_kind::NONE) == "none");
        CHECK(to_string(children_kind::WIDGETS) == "widgets");
        CHECK(to_string(children_kind::ITEMS) == "items");
        CHECK(to_string(static_cast<children_kind>(3)).empty());
    }
}
