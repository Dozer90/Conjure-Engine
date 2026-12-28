#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "ui/draw_test_support.h"

#include "conjure/core/types.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/user_settings.h"
#include "editor/ui/box_selection_cards.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

// editor/ui/box_selection_cards.h (#492): the picture each style plays, as pure functions of the time, and the three
// cards of Preferences > Scene View.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::array<box_selection, 3> STYLES = {
        box_selection::INTERSECT, box_selection::ORIGIN, box_selection::ENCOMPASS,
    };
}

TEST_SUITE("editor/ui/box_selection_cards") {

    TEST_CASE("box_card_at - the box grows, the triangle is selected at each style's moment, and it plays again") {
        // The share of one play at which a style selects, and how much of the box is drawn then.
        constexpr std::array<std::pair<f64, f32>, 3> SELECTED = {{
            {0.337, 0.402f}, {0.456, 0.588f}, {0.585, 0.789f},
        }};
        for (usize index = 0; index < STYLES.size(); ++index) {
            const box_selection style = STYLES[index];
            CAPTURE(to_string(style));
            const auto at = [style](f64 share) {
                return box_card_at(style, share * BOX_CARD_SECONDS, false);
            };
            CHECK(at(0.0).box == 0.0f);
            CHECK(at(0.07).box == 0.0f);
            CHECK(at(0.40).box == doctest::Approx(0.5f));
            CHECK(at(0.73).box == 1.0f);
            CHECK(at(0.99).box == 1.0f);
            CHECK_FALSE(at(SELECTED[index].first - 0.001).selected);
            CHECK(at(SELECTED[index].first + 0.001).selected);
            CHECK(at(SELECTED[index].first).box == doctest::Approx(SELECTED[index].second).epsilon(0.01));
            CHECK(at(0.99).selected);
            CHECK_FALSE(at(1.01).selected);
            CHECK(at(7.40).box == doctest::Approx(0.5f));
        }
        // A time before the start or without a number is the start.
        CHECK(box_card_at(box_selection::ORIGIN, -5.0, false).box == 0.0f);
        CHECK(box_card_at(box_selection::ORIGIN, std::numeric_limits<f64>::quiet_NaN(), false).box == 0.0f);
    }

    TEST_CASE("box_card_at - with less motion it stands still at the moment the triangle is selected") {
        f32 last = 0.0f;
        for (const box_selection style : STYLES) {
            CAPTURE(to_string(style));
            const box_card_frame first = box_card_at(style, 0.0, true);
            CHECK(first.selected);
            CHECK(first.box > last);
            CHECK(first.box < 1.0f);
            CHECK(box_card_at(style, 1.7, true).box == first.box);
            last = first.box;
        }
    }

    TEST_CASE("box_selection_cards - three cards in a row, the chosen one marked, and a press says which") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope(math::vec2(800.0f, 400.0f));
        editor_test::ui_kit uiKit;
        std::optional<box_selection> pressed = {};
        const math::vec2 corner(20.0f, 20.0f);
        f32 width = 700.0f;
        math::vec2 size(0.0f);
        const auto draw = [&](f64 seconds) {
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(800.0f, 400.0f));
                ImGui::Begin("cards", nullptr, ImGuiWindowFlags_NoDecoration);
                size = box_selection_cards_size(width);
                if (const auto style = box_selection_cards(corner, width, box_selection::ORIGIN, seconds, false)) {
                    pressed = style;
                }
                ImGui::End();
            }
            scope.end_frame();
        };
        draw(0.0);
        draw(2.0);
        const kit::frame_record &record = kit::current()->record();
        constexpr std::array<std::string_view, 3> NAMES = {"Intersect", "Origin", "Encompass"};
        f32 end = corner.x;
        std::array<u32, 3> ids = {};
        for (usize index = 0; index < STYLES.size(); ++index) {
            const kit::record_item &card = CONJURE_REQUIRE_NOT_NULL(record.find(to_string(STYLES[index])));
            CHECK(card.kind == kit::widget_kind::CHOICE_CARD);
            CHECK(record.text_of(card) == NAMES[index]);
            CHECK((card.line == kit::colour_token::ACCENT) == (STYLES[index] == box_selection::ORIGIN));
            CHECK(card.bounds.min.x >= end);
            end = card.bounds.max.x;
            ids[index] = card.id;
        }
        CHECK(end == doctest::Approx(corner.x + size.x));
        CHECK_FALSE(pressed.has_value());
        ImGui::ActivateItemByID(ids[0]);
        draw(2.1);
        draw(2.2);
        CHECK(pressed == box_selection::INTERSECT);

        // The cards go on on the next line where the width ends: two and one, then one on each, however narrow.
        const math::vec2 one = CONJURE_REQUIRE_NOT_NULL(record.find("intersect")).bounds.size();
        const f32 row = size.x;
        const auto places = [&](f32 room) {
            width = room;
            draw(2.3);
            std::array<math::vec2, 3> corners = {};
            for (usize index = 0; index < STYLES.size(); ++index) {
                const kit::rect bounds = CONJURE_REQUIRE_NOT_NULL(record.find(to_string(STYLES[index]))).bounds;
                CHECK(bounds.size() == one);
                corners[index] = bounds.min - corner;
            }
            CHECK(size.y == corners[2].y + one.y);
            return corners;
        };
        const f32 gap = (row - one.x * 3.0f) * 0.5f;
        CHECK(places(row)[2] == math::vec2(row - one.x, 0.0f));
        const std::array<math::vec2, 3> two = places(row - 1.0f);
        CHECK(two[1] == math::vec2(one.x + gap, 0.0f));
        CHECK(two[2] == math::vec2(0.0f, one.y + gap));
        for (const f32 narrow : {one.x + 1.0f, one.x * 0.5f}) {
            const std::array<math::vec2, 3> single = places(narrow);
            CHECK(single[1] == two[2]);
            CHECK(single[2] == two[2] * 2.0f);
        }
    }
}
