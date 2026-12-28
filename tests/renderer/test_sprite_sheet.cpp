#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "conjure/renderer/sprite_sheet.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"

#include <string_view>

using namespace conjure;
using namespace conjure::renderer;

TEST_SUITE("renderer/sprite_sheet") {

    TEST_CASE("sprite_sheet - exact grids run from the top left and do not accept leftover pixels") {
        const sprite_sheet sheet = {.x = 4, .y = 2};
        const auto grid = sheet.layout(128, 64);
        CONJURE_REQUIRE_OK(grid);
        CHECK(grid.value().columns == 4);
        CHECK(grid.value().rows == 2);
        CHECK(grid.value().width == 32);
        CHECK(grid.value().height == 32);
        CONJURE_CHECK_APPROX(grid.value().uv(5, false), math::vec4(0.25f, 0.5f, 0.5f, 1.0f));
        CONJURE_CHECK_ERROR(sheet.layout(129, 64), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(sheet.layout(128, 65), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(sheet.layout(2, 1), core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("sprite_sheet - a grid refuses gutters remaining after a previous cell cut") {
        for (const std::string_view key : {"margin", "spacing"}) {
            CAPTURE(key);
            auto input = core::json::object({{"x", 4}, {"y", 2}});
            input.set(key, 2);
            const auto grid = sprite_sheet::from_json(input.root());
            REQUIRE_FALSE(grid.has_value());
            CHECK(grid.get_error().message().find("margin and spacing need mode cell") != std::string_view::npos);
            CHECK(grid.get_error().message().find("send null") != std::string_view::npos);
            input.set(key, 0);
            CONJURE_REQUIRE_OK(sprite_sheet::from_json(input.root()));
        }
    }

    TEST_CASE("sprite_sheet - a smaller picture identifies the broken clip and both frame counts") {
        const auto input = core::json::document::parse(
          R"({"mode":"cell","x":8,"y":8,"clips":[{"name":"Bounce","first":1,"last":12}]})"
        );
        CONJURE_REQUIRE_OK(input);
        const auto sheet = sprite_sheet::from_json(input.value().root());
        CONJURE_REQUIRE_OK(sheet);
        const auto resized = sheet.value().layout(32, 16);
        REQUIRE_FALSE(resized.has_value());
        const auto message = resized.get_error().message();
        CHECK(message.find("Bounce") != std::string_view::npos);
        CHECK(message.find("12") != std::string_view::npos);
        CHECK(message.find("8") != std::string_view::npos);
        const sprite_sheet named = {.x = 3, .names = {"Left", "Right"}};
        const auto mismatch = named.layout(30, 10);
        REQUIRE_FALSE(mismatch.has_value());
        CHECK(mismatch.get_error().message().find("2 frame names for 3 frames") != std::string_view::npos);
    }

    TEST_CASE("sprite_sheet - a bad clip number identifies its clip and field") {
        for (const std::string_view key : {"first", "last", "fps"}) {
            CAPTURE(key);
            auto entry = core::json::object({{"name", "Blink"}, {"first", 1}, {"last", 2}});
            entry.set(key, 0);
            const auto input = core::json::object({{"x", 2}, {"clips", core::json::array({entry})}});
            const auto sheet = sprite_sheet::from_json(input.root());
            REQUIRE_FALSE(sheet.has_value());
            CHECK(sheet.get_error().message().find("Blink") != std::string_view::npos);
            CHECK(sheet.get_error().message().find(key) != std::string_view::npos);
        }
    }

    TEST_CASE("sprite_sheet - margin and spacing leave unused pixels only after the last whole cell") {
        const auto cells = core::json::object({
          {"mode", "cell"}, {"x", 32}, {"y", 32}, {"margin", 2}, {"spacing", 2}
        });
        const auto read = sprite_sheet::from_json(cells.root());
        CONJURE_REQUIRE_OK(read);
        const auto &sheet = read.value();
        const auto grid = sheet.layout(146, 74);
        CONJURE_REQUIRE_OK(grid);
        CHECK(grid.value().columns == 4);
        CHECK(grid.value().rows == 2);
        CHECK(grid.value().unusedRight == 10);
        CHECK(grid.value().unusedBottom == 6);
        const math::vec4 scale(146.0f, 74.0f, 146.0f, 74.0f);
        CONJURE_CHECK_APPROX(grid.value().uv(5, false) * scale, math::vec4(36.0f, 36.0f, 68.0f, 68.0f));
        CONJURE_CHECK_APPROX(grid.value().uv(0, true) * scale, math::vec4(2.5f, 2.5f, 33.5f, 33.5f));
        const auto one = sheet.layout(34, 34);
        CONJURE_REQUIRE_OK(one);
        CHECK(one.value().columns == 1);
        CHECK(one.value().unusedRight == 0);
        CONJURE_CHECK_ERROR(sheet.layout(34, 33), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(sheet.layout(1, 90), core::error_code::INVALID_ARGUMENT);
        const sprite_sheet pixels = {.cellSize = true};
        CONJURE_REQUIRE_OK(pixels.layout(64, 64));
        CONJURE_CHECK_ERROR(pixels.layout(65, 64), core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("sprite_sheet - reserved hash spellings identify the offending frame or clip") {
        for (const std::string_view name : {
          "#0123456789abcdef", "#0123456789ABCDEF", "#aBcDeF9876543210", "#0000000000000000", "#FFFFFFFFFFFFFFFF",
          "#+123456789abcdef", "#0x23456789abcdef", "#0X23456789ABCDEF", "#+0x3456789abcdef", "#+0X3456789ABCDEF"
        }) {
            CAPTURE(name);
            const auto checkName = [name](const core::json::document &source, std::string_view kind) {
                CAPTURE(kind);
                const auto read = sprite_sheet::from_json(source.root());
                REQUIRE_FALSE(read.has_value());
                CONJURE_CHECK_ERROR(read, core::error_code::INVALID_ARGUMENT);
                const std::string_view message = read.get_error().message();
                CHECK(message.find(kind) != std::string_view::npos);
                CHECK(message.find(name) != std::string_view::npos);
                CHECK(message.find("16 hex digits") != std::string_view::npos);
                CHECK(message.find("as a hash") != std::string_view::npos);
            };
            checkName(core::json::object({{"x", 2}, {"names", core::json::array({"Idle", name})}}), "frame 2");
            checkName(core::json::object({{"clips", core::json::array({
              core::json::object({{"name", "Run"}, {"first", 1}, {"last", 1}}),
              core::json::object({{"name", name}, {"first", 1}, {"last", 1}})
            })}}), "clip 2");
        }
    }

    TEST_CASE("sprite_sheet - near misses of the hash spelling remain literal names") {
        for (const std::string_view name : {
          "#", "#0123456789abcde", "#0123456789abcdef0", "X0123456789abcdef", "0123456789ABCDEF",
          "#g123456789abcdef", "#0123456789ABCDEG", "#-123456789abcdef", "#++23456789abcdef",
          "#+123456789abcde", "#0x123456789abcdef", "#0x23456789abcdeg", "#+0X3456789ABCDEG"
        }) {
            CAPTURE(name);
            const auto sheet = core::json::object({
              {"names", core::json::array({name})},
              {"clips", core::json::array({core::json::object({{"name", name}, {"first", 1}, {"last", 1}})})}
            });
            const auto read = sprite_sheet::from_json(sheet.root());
            CONJURE_REQUIRE_OK(read);
            REQUIRE(read.value().names.size() == 1);
            REQUIRE(read.value().clips.size() == 1);
            CHECK(read.value().names.front() == name);
            CHECK(read.value().clips.front().name == name);
        }
    }

    TEST_CASE("sprite_sheet - invalid names and ranges are refused without trimming or clamping") {
        for (const std::string_view raw : {
          R"({"mode":"bad"})", R"({"x":0})", R"({"y":1.5})", R"({"mode":"cell","margin":-1})",
          R"({"mode":"cell","spacing":16385})", R"({"x":16385})", R"({"x":64,"y":65})",
          R"({"names":[" "]})", R"({"names":["a\nb"]})", R"({"x":2,"names":["a","a"]})",
          R"({"x":2,"names":["a"]})", R"({"typo":2})", R"({"clips":[{"name":"Run","first":2,"last":1}]})",
          R"({"clips":[{"name":"Run","first":1,"last":2}]})",
          R"({"clips":[{"name":"Run","first":1,"last":1,"fps":121}]})",
          R"({"clips":[{"name":"A","first":1,"last":1},{"name":"A","first":1,"last":1}]})"
        }) {
            CAPTURE(raw);
            const auto json = core::json::document::parse(raw);
            CONJURE_REQUIRE_OK(json);
            CONJURE_CHECK_ERROR(sprite_sheet::from_json(json.value().root()), core::error_code::INVALID_ARGUMENT);
        }
    }
}
