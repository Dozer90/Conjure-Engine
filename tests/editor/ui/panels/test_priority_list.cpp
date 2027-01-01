#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "editor_test_support.h"

#include "editor/ui/panels/priority_order.h"

#include "conjure/core/json/document.h"
#include "conjure/editor/selection_set.h"

#include <algorithm>
#include <array>
#include <span>
#include <format>
#include <string>
#include <string_view>

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using namespace conjure::editor::ui::priorities;

namespace priority_test {

    struct game {
        editor_test::headless_editor editor = {};
        order_list order = {};

        std::string add(std::string_view name, const core::json::document &components) {
            const auto reply = editor.ok("entity.create", core::json::object({
              {"name", name}, {"components", components},
            }));
            return std::string(reply.root()["guid"].as_string());
        }

        template <typename Value>
        void set(std::string_view object, std::string_view path, const Value &value) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", object}, {"path", path}, {"value", value},
            }));
        }

        void disable(std::string_view object, std::string_view type) {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", object}, {"type", type}, {"enabled", false},
            }));
        }

        std::string camera() {
            return add("Lookout", core::json::object({
              {"camera", core::json::object({{"priority", 90}})},
              {"post_process", core::json::object({
                {"priority", 10}, {"overridePostProcess", true}, {"postProcess", core::json::object({
                  {"bloomIntensity", 0.1f},
                })},
              })},
            }));
        }

        std::string volume(i32 priority) {
            return add("Tunnel", core::json::object({
              {"post_process_volume", core::json::object({
                {"priority", priority}, {"overrideBloomIntensity", true}, {"bloomIntensity", 0.6f},
                {"fadeDistance", 2.0f}, {"size", core::json::array({2, 2, 2})},
              })},
            }));
        }

        std::span<const entry> show(group selected, usize settingIndex = 0) {
            editor.pump(2);
            (void) order.refresh(editor.context(), selected, settingIndex);
            return order.rows();
        }
    };
}

TEST_SUITE("editor/ui/panels/priority_list") {
    TEST_CASE("priority_list - a camera wins a volume tie and only active overrides at the eye count") {
        priority_test::game game = {};
        const auto camera = game.camera();
        const auto cave = game.volume(10);
        const auto high = game.volume(50);
        game.disable(high, "post_process_volume");
        const auto outside = game.volume(40);
        game.set(outside, "transform.position.x", 8);
        auto rows = game.show(group::POST, 1);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].result == "Switched off");
        CHECK(rows[1].result == "Outside the volume");
        CHECK(rows[2].guid.to_string() == camera);
        CHECK(rows[2].result == "Winner · Camera wins ties");
        CHECK(rows[3].result == "Tied with Lookout");

        game.set(cave, "post_process_volume.priority", 12);
        game.set(cave, "post_process_volume.bloomIntensity", 0.1f);
        rows = game.show(group::POST, 1);
        CHECK(rows[2].guid.to_string() == cave);
        CHECK(rows[2].winner);
        game.set(cave, "post_process_volume.overrideBloomIntensity", false);
        rows = game.show(group::POST, 1);
        CHECK(rows[2].result == "Override not ticked");
        CHECK(rows[3].winner);
        game.set(camera, "camera.postProcess", false);
        for (const auto &row : game.show(group::POST, 1)) {
            CHECK(row.excluded);
            CHECK_FALSE(row.winner);
        }
    }

    TEST_CASE("priority_list - moving the game camera reveals both fade weights and the final bloom") {
        priority_test::game game = {};
        (void) game.volume(20);
        const auto initial = game.show(group::POST, 1);
        REQUIRE(initial.size() == 1);
        CHECK(initial.front().result == "No game camera");
        const auto camera = game.camera();
        game.set(camera, "transform.position.x", 2);
        const auto rows = game.show(group::POST, 1);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].weight == 0.5f);
        CHECK(rows[1].weight == 0.5f);
        CHECK(game.order.blend() == "Blend · 50% over 50% · Result 0.35");
        game.set(camera, "transform.position.x", 4);
        CHECK(game.show(group::POST, 1).front().excluded);
        CHECK(game.order.blend().empty());
    }

    TEST_CASE("priority_list - Is Main outranks Priority and a disabled camera cannot win") {
        priority_test::game game = {};
        const auto low = game.camera();
        const auto high = game.add("Higher", core::json::object({
          {"camera", core::json::object({{"isMain", false}, {"priority", 500}})},
        }));
        auto rows = game.show(group::CAMERAS);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].guid.to_string() == low);
        CHECK(rows[0].winner);
        CHECK(rows[1].result == "Is Main not ticked");
        game.disable(low, "camera");
        rows = game.show(group::CAMERAS);
        CHECK(rows[0].excluded);
        CHECK(rows[1].guid.to_string() == high);
        CHECK(rows[1].winner);
    }

    TEST_CASE("priority_list - scene settings resolve each tick separately with the lower saved ID first") {
        priority_test::game game = {};
        const auto both = core::json::object({
          {"render_settings", core::json::object({{"priority", 4}, {"overridePostProcess", true}})},
        });
        const auto a = game.add("A", both);
        const auto b = game.add("B", both);
        const auto third = game.add("C", core::json::object({
          {"render_settings", core::json::object({
            {"priority", 9}, {"overridePostProcess", false}, {"overrideSsao", true},
          })},
        }));
        const auto rows = game.show(group::SCENE, 1);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0].excluded);
        CHECK(rows[1].guid.to_string() == std::min(a, b));
        CHECK(rows[1].winner);
        CHECK_FALSE(rows[2].winner);
        const auto ao = game.show(group::SCENE, 13);
        CHECK(ao[0].guid.to_string() == third);
        CHECK(ao[0].winner);
    }

    TEST_CASE("priority_list - screen sprites lead world strips and quads in reverse paint order") {
        priority_test::game game = {};
        const auto world = game.add("World", core::json::object({{"sprite", core::json::document::object()}}));
        game.set(world, "sprite.space", "WORLD");
        const auto screen = game.add("UI", core::json::object({{"sprite", core::json::object({
          {"space", "SCREEN"}, {"order", -5},
        })}}));
        (void) game.add("Line", core::json::object({{"conjure.renderer.line", core::json::document::object()}}));
        (void) game.add("Trail", core::json::object({{"conjure.renderer.trail", core::json::document::object()}}));
        auto rows = game.show(group::DRAWING);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].guid.to_string() == screen);
        CHECK(rows[0].winner);
        CHECK(rows[1].type == kind::TRAIL);
        CHECK(rows[2].type == kind::LINE);
        CHECK(rows[3].guid.to_string() == world);
        game.set(world, "sprite.layer", 1);
        rows = game.show(group::DRAWING);
        CHECK(rows[1].guid.to_string() == world);
    }
}

#endif
