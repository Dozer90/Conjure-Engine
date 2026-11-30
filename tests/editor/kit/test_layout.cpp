#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"

#include "conjure/core/error.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/layout.h"

#include <limits>
#include <string>

// layout.h (docs/design/04b_editor_widget_kit.md 3.16.1, graft 3): the rectangle and the pure row layout, checked
// against the mockup's own rows (3.16.3) without ImGui.

using namespace conjure;
using namespace conjure::editor::kit;

TEST_SUITE("editor/kit/layout") {
    TEST_CASE("rect - size, centre, containment, insets and snapping") {
        const rect area = rect::at(math::vec2(10.0f, 20.0f), math::vec2(30.0f, 40.0f));
        CHECK(area.min == math::vec2(10.0f, 20.0f));
        CHECK(area.max == math::vec2(40.0f, 60.0f));
        CHECK(area.width() == 30.0f);
        CHECK(area.height() == 40.0f);
        CHECK(area.size() == math::vec2(30.0f, 40.0f));
        CHECK(area.centre() == math::vec2(25.0f, 40.0f));
        CHECK(area.contains(math::vec2(10.0f, 20.0f)));
        CHECK_FALSE(area.contains(math::vec2(40.0f, 30.0f)));     // max is excluded
        CHECK(area.inset(5.0f) == rect{math::vec2(15.0f, 25.0f), math::vec2(35.0f, 55.0f)});
        CHECK(area.inset(-1.0f, 2.0f) == rect{math::vec2(9.0f, 22.0f), math::vec2(41.0f, 58.0f)});
        CHECK_FALSE(area.empty());
        CHECK(rect{}.empty());
        CHECK(rect{math::vec2(5.0f, 5.0f), math::vec2(4.0f, 9.0f)}.empty());
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(rect{math::vec2(0.0f, 0.0f), math::vec2(nan, 1.0f)}.empty());
        // An infinite edge is not finite either, so nothing is drawn with it.
        const f32 infinity = std::numeric_limits<f32>::infinity();
        CHECK(rect{math::vec2(0.0f, 0.0f), math::vec2(infinity, 1.0f)}.empty());
        CHECK(rect{math::vec2(-infinity, 0.0f), math::vec2(1.0f, 1.0f)}.empty());
        CHECK(rect{math::vec2(0.0f, -infinity), math::vec2(1.0f, infinity)}.empty());
        CHECK_FALSE(rect{math::vec2(-1.0e30f, 0.0f), math::vec2(1.0e30f, 1.0f)}.empty());
        CHECK(snap(rect{math::vec2(0.4f, 1.6f), math::vec2(10.5f, 3.49f)}) ==
          rect{math::vec2(0.0f, 2.0f), math::vec2(11.0f, 3.0f)});
    }

    TEST_CASE("row_layout - the inspector's property row at 340 px gives 6 | 78 | 198 | 20") {
        row_layout row(6.0f, 10.0f, 10.0f);
        CHECK(row.fixed(6.0f) == 0);
        CHECK(row.fixed(78.0f) == 1);
        CHECK(row.fill() == 2);
        CHECK(row.fixed(20.0f) == 3);
        const row_arrangement placed = row.arrange(0.0f, 340.0f);
        REQUIRE(placed.count == 4);
        CHECK(placed.box(0) == slot_box{10.0f, 6.0f});      // change dot 10 to 16
        CHECK(placed.box(1) == slot_box{22.0f, 78.0f});     // label 22 to 100
        CHECK(placed.box(2) == slot_box{106.0f, 198.0f});   // values 106 to 304
        CHECK(placed.box(3) == slot_box{310.0f, 20.0f});    // pin 310 to 330
        CHECK(placed.box(3).end() == 330.0f);
        CHECK(placed.overflow == 0.0f);
        CHECK(row.minimum_extent() == doctest::Approx(142.0f));
        // Placed elsewhere, everything moves with the origin.
        CHECK(row.arrange(1260.0f, 340.0f).box(2).start == 1366.0f);
    }

    TEST_CASE("row_layout - the Persist table's columns 150 170 1fr 150 26 with gap 10") {
        const core::result<row_layout> parsed = row_layout::from_template("150 170 1fr 150 26", 10.0f, 10.0f, 10.0f);
        CONJURE_REQUIRE_OK(parsed);
        const row_layout &columns = parsed.value();
        REQUIRE(columns.size() == 5);
        CHECK(columns.at(2).kind == slot_kind::FILL);
        // The bottom dock's left pane is 946.3 px; the table's area has padding 10 at both ends.
        const row_arrangement placed = columns.arrange(0.0f, 946.3f);
        CHECK(placed.box(0) == slot_box{10.0f, 150.0f});
        CHECK(placed.box(1).start == 170.0f);
        CHECK(placed.box(2).start == 350.0f);
        CHECK(placed.box(2).extent == doctest::Approx(390.3f));
        CHECK(placed.box(4).end() == doctest::Approx(936.3f));
    }

    TEST_CASE("row_layout - the toolbar's middle cluster centres between Snap and Undo with two equal spacers") {
        // padding 0 10, gap 10: tools 152, Pivot 90, Snap 100, spacer, play 146, state 96, Persist 84, spacer,
        // Undo 28, Redo 28, separator 1, Layout 110 (the measured widths of one frame).
        row_layout toolbar(10.0f, 10.0f, 10.0f);
        (void) toolbar.fixed(152.0f);
        (void) toolbar.fit(90.0f);
        const usize snap = toolbar.fit(100.0f);
        const usize left = toolbar.fill();
        const usize play = toolbar.fixed(146.0f);
        (void) toolbar.fit(96.0f);
        const usize persist = toolbar.fit(84.0f);
        const usize right = toolbar.fill();
        const usize undo = toolbar.fixed(28.0f);
        (void) toolbar.fixed(28.0f);
        (void) toolbar.fixed(1.0f);
        (void) toolbar.fit(110.0f);
        const row_arrangement placed = toolbar.arrange(0.0f, 1600.0f);
        CHECK(placed.box(left).extent == doctest::Approx(placed.box(right).extent));
        const f32 before = placed.box(play).start - placed.box(snap).end();
        const f32 after = placed.box(undo).start - placed.box(persist).end();
        CHECK(before == doctest::Approx(after));
        CHECK(placed.box(11).end() == doctest::Approx(1590.0f));
    }

    TEST_CASE("row_layout - fill slots share by weight on top of their least size") {
        row_layout row(0.0f);
        (void) row.fill(1.0f);
        (void) row.fill(3.0f, 10.0f);
        const row_arrangement placed = row.arrange(0.0f, 110.0f);
        CHECK(placed.box(0).extent == doctest::Approx(25.0f));
        CHECK(placed.box(1).extent == doctest::Approx(85.0f));
        // A weight at or below 0 counts as 1.
        row_layout even(0.0f);
        (void) even.fill(0.0f);
        (void) even.fill(-4.0f);
        CHECK(even.at(0).weight == 1.0f);
        CHECK(even.arrange(0.0f, 50.0f).box(1).extent == doctest::Approx(25.0f));
    }

    TEST_CASE("row_layout - too little space keeps the least sizes and reports the overflow") {
        row_layout row(4.0f, 2.0f, 2.0f);
        (void) row.fixed(30.0f);
        (void) row.fill(1.0f, 20.0f);
        (void) row.fit(30.0f);
        const row_arrangement placed = row.arrange(0.0f, 60.0f);
        CHECK(placed.box(1).extent == 20.0f);
        CHECK(placed.overflow == doctest::Approx(32.0f));
        // The last slot ends where the padding at the end would begin: 92 less 2.
        CHECK(placed.box(2).end() == doctest::Approx(90.0f));
        // Without fill slots the free space stays at the end.
        row_layout fixedOnly(0.0f);
        (void) fixedOnly.fixed(10.0f);
        const row_arrangement left = fixedOnly.arrange(5.0f, 100.0f);
        CHECK(left.box(0) == slot_box{5.0f, 10.0f});
        CHECK(left.overflow == 0.0f);
    }

    TEST_CASE("row_layout - empty rows, bad numbers and boxes past the end") {
        const row_layout empty(3.0f, 1.0f, 2.0f);
        CHECK(empty.empty());
        CHECK(empty.minimum_extent() == 3.0f);
        CHECK(empty.arrange(0.0f, 100.0f).count == 0);
        CHECK(empty.arrange(0.0f, 100.0f).box(0) == slot_box{});

        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        row_layout cleaned(-5.0f, nan, std::numeric_limits<f32>::infinity());
        CHECK(cleaned.gap() == 0.0f);
        (void) cleaned.fixed(-3.0f);
        (void) cleaned.fit(nan);
        CHECK(cleaned.at(0).size == 0.0f);
        CHECK(cleaned.at(1).size == 0.0f);
        const row_arrangement placed = cleaned.arrange(nan, nan);
        CHECK(placed.box(0).start == 0.0f);
        CHECK(placed.overflow == 0.0f);
    }

    TEST_CASE("row_layout - a full row and a slot past the end assert") {
        row_layout row(0.0f);
        for (usize index = 0; index < MAX_ROW_SLOTS; ++index) {
            (void) row.fixed(1.0f);
        }
        CHECK(row.size() == MAX_ROW_SLOTS);
        CONJURE_CHECK_ASSERTS((void) row.fixed(1.0f));
        CHECK(row.size() == MAX_ROW_SLOTS);
        CONJURE_CHECK_ASSERTS((void) row.at(MAX_ROW_SLOTS));
    }

    TEST_CASE("row_layout - from_template reads lengths, fractions and measured tracks") {
        const core::result<row_layout> parsed = row_layout::from_template("  12.5\t2fr fit:40 0  ");
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed.value().size() == 4);
        CHECK(parsed.value().at(0) == slot{slot_kind::FIXED, 12.5f, 1.0f});
        CHECK(parsed.value().at(1) == slot{slot_kind::FILL, 0.0f, 2.0f});
        CHECK(parsed.value().at(2) == slot{slot_kind::FIT, 40.0f, 1.0f});
        CHECK(parsed.value().at(3) == slot{slot_kind::FIXED, 0.0f, 1.0f});
    }

    TEST_CASE("row_layout - from_template refuses what is not a track list, naming the track") {
        const auto refuses = [](std::string_view tracks, std::string_view fragment) {
            CAPTURE(tracks);
            const core::result<row_layout> parsed = row_layout::from_template(tracks);
            REQUIRE_FALSE(parsed.has_value());
            CHECK(parsed.get_error().is(core::error_code::INVALID_ARGUMENT));
            CHECK(parsed.get_error().message().find(fragment) != std::string::npos);
        };
        refuses("", "empty");
        refuses("   ", "empty");
        refuses("150 abc", "track 2 ('abc')");
        refuses("-5", "track 1");
        refuses("+5", "track 1");
        refuses("0fr", "positive fraction");
        refuses("xfr", "positive fraction");
        refuses("fit:", "fit:<pixels>");
        refuses("fit:-3", "fit:<pixels>");
        refuses("1e999", "track 1");
        std::string many = {};
        for (usize index = 0; index <= MAX_ROW_SLOTS; ++index) {
            many += "1 ";
        }
        refuses(many, "exceeds");
    }

    TEST_CASE("centre_in - centres to a whole pixel, the odd pixel below") {
        CHECK(centre_in(0.0f, 26.0f, 16.0f) == 5.0f);
        CHECK(centre_in(10.0f, 27.0f, 16.0f) == 15.0f);
        CHECK(centre_in(0.0f, 22.0f, 14.5f) == 3.0f);
        CHECK(centre_in(0.0f, 10.0f, 20.0f) == -5.0f);
    }
}
