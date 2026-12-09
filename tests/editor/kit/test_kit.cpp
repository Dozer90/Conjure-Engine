#include "conjure/testing/doctest.h"

#include "conjure/core/math.h"
#include "conjure/editor/kit/kit.h"

#include <type_traits>

// kit.h (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.9): the umbrella header modules include brings the whole
// authoring API, and the kit's scopes cannot be copied or moved.

using namespace conjure;
using namespace conjure::editor::kit;

TEST_SUITE("editor/kit/kit") {
    TEST_CASE("kit - the umbrella header reaches every part of the authoring API") {
        const token_set tokens = make_token_set(*editor::find_builtin_theme("Midnight"));
        CHECK(tokens.px(metric::ROW) == 22.0f);
        row_layout row(6.0f);
        (void) row.fill();
        CHECK(row.arrange(0.0f, 100.0f).box(0).extent == 100.0f);
        const fixed_text_metrics metrics;
        CHECK(metrics.measure(type_role::BODY, "a").x > 0.0f);
        frame_record record;
        CHECK(record.items().empty());
        CHECK(stock_colours().size() > 0);
        CHECK_FALSE(builtin_icon_names().empty());
        CHECK(parse_icon_svg("<svg viewBox=\"0 0 1 1\"/>").ok());
        // The data views (views.h) and the property containers (containers.h), phase 3.
        CHECK(view_px(VIEW_ROW_INSET, tokens) == 4.0f);
        CHECK(colours_of(core::log_level::WARN).message == colour_token::PLAY_TEXT);
        const rect inspectorRow{math::vec2(0.0f, 0.0f), math::vec2(320.0f, 22.0f)};
        // editor UX round 2, item 14: the leading status column (ICON_STATUS) replaces the trailing 20 px pin slot.
        CHECK(arrange_property_row(inspectorRow, tokens).status.width() == 11.0f);
        // The pointer and keys (input.h, phase 3b): neutral answers without an ImGui context.
        CHECK(to_string(mouse_button::LEFT) == "left");
        CHECK(framebuffer_scale() == math::vec2(1.0f, 1.0f));
        CHECK_FALSE(mouse_position().has_value());
    }

    TEST_CASE("kit - scopes and the context are neither copyable nor movable") {
        CHECK_FALSE(std::is_copy_constructible_v<widget_scope>);
        CHECK_FALSE(std::is_move_constructible_v<widget_scope>);
        CHECK_FALSE(std::is_copy_constructible_v<id_scope>);
        CHECK_FALSE(std::is_copy_constructible_v<disabled_scope>);
        CHECK_FALSE(std::is_copy_constructible_v<current_kit_scope>);
        CHECK_FALSE(std::is_copy_constructible_v<stock_canary_scope>);
        CHECK_FALSE(std::is_copy_constructible_v<kit_context>);
        CHECK_FALSE(std::is_move_constructible_v<kit_context>);
        CHECK_FALSE(std::is_copy_constructible_v<icon_registry>);
        CHECK_FALSE(std::is_copy_constructible_v<tree_view>);
        CHECK_FALSE(std::is_move_constructible_v<tree_view>);
        CHECK_FALSE(std::is_copy_constructible_v<list_view>);
        CHECK_FALSE(std::is_copy_constructible_v<table_view>);
        CHECK_FALSE(std::is_copy_constructible_v<table_row>);
        CHECK_FALSE(std::is_copy_constructible_v<property_grid>);
        CHECK_FALSE(std::is_copy_constructible_v<property_section>);
        CHECK_FALSE(std::is_copy_constructible_v<property_row>);
        CHECK_FALSE(std::is_copy_constructible_v<overlay_card>);
        CHECK_FALSE(std::is_copy_constructible_v<banner>);
        CHECK(std::is_copy_constructible_v<painter>);
        CHECK(std::is_trivially_copyable_v<record_item>);
    }
}
