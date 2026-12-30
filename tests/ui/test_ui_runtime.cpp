#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"
#include "ui_paint_support.h"
#include "ui_test_support.h"

#include "conjure/ui/draw_data.h"
#include "conjure/ui/ui_runtime.h"
#include "ui/navigation.h"
#include "ui/runtime_parts.h"

#include "conjure/core/containers/slot_map.h"
#include "conjure/core/error.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/platform/window.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// The game UI runtime (docs/design/19_ui_system.md 4, 8.5, 8.6, 8.8, 10.10, 16.4) driven through its frame steps on
// the HUD fixture: ShowScreen presents at the next step 3, a click on the button raises its declared event for the
// next step 2, subscriptions are fanned out at step 2 and released with their instance, values check the facade's
// contract hash, and the push rule holds: an idle frame evaluates nothing, a write evaluates exactly its dependents
// and an equal write publishes nothing. A split screen has a context per player (6.5): each lays out and draws in its
// part of the picture, its events name it and its player, and the mouse is player 0's. Game code finds and writes the
// elements a contract exposes and no others (6.3): a listed member is a slot of the store, another waits in the element
// write queue for step 4.1, and one a binding writes is refused.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    // The HUD fixture's member indices: properties in id order, then its event.
    constexpr member_index RUNTIME_TEST_HEALTH = 0;
    constexpr member_index RUNTIME_TEST_MAX_HEALTH = 1;
    constexpr member_index RUNTIME_TEST_SHOW_HINT = 3;
    constexpr member_index RUNTIME_TEST_PAUSE_CLICKED = 7;

    // The HUD's reference surface, 1920x1080.
    [[nodiscard]] math::rect runtime_test_surface() {
        return math::rect{.min = math::vec2(0.0f), .max = math::vec2(1920.0f, 1080.0f)};
    }

    // More frames than a new scale must last before glyphs are rasterised ahead at it.
    constexpr u32 RUNTIME_TEST_SETTLE_FRAMES = 14;

    // The middle of the HUD's pause button at 1920x1080: 48 reference units square, 16 in from the top right.
    constexpr math::vec2 RUNTIME_TEST_BUTTON = {1880.0f, 40.0f};

    // The halves of that surface for two players, at half the scale, and the middle of the button in each.
    constexpr math::vec2 RUNTIME_TEST_LEFT_BUTTON = {940.0f, 20.0f};
    constexpr math::vec2 RUNTIME_TEST_RIGHT_BUTTON = {1900.0f, 20.0f};

    [[nodiscard]] context_desc runtime_test_half(u8 player) {
        context_desc desc = {};
        const f32 left = player == 0 ? 0.0f : 960.0f;
        desc.surface = {.min = {left, 0.0f}, .max = {left + 960.0f, 1080.0f}};
        desc.owningPlayer = player;
        return desc;
    }

    /// <summary>
    /// A runtime holding the HUD fixture's document, with the test font, the fake rasteriser and a 1920x1080 GAME
    /// surface, run one frame at a time through steps 2 to 4.
    /// </summary>
    class runtime_rig {
        public:
            text::testing::scoped_fake_rasteriser fake = {};
            ui_import_fixture documents = {};
            test_fonts fonts = {};
            test_images images = {};
            ui_document hud;
            ui_runtime runtime;
            std::vector<event_delivery> records = {};
            std::vector<std::byte> payload = {};
            u64 frameIndex = 0;

        public:
            runtime_rig() :
                runtime_rig(text::glyph_pool_desc{}) {}

            explicit runtime_rig(const text::glyph_pool_desc &pool) :
                hud(documents.hud()),
                runtime(runtime_desc{.fonts = &fonts, .pool = pool}) {
                runtime.set_image_metrics_provider(&images);
                text::testing::text_import_fixture fontFixture = {};
                fonts.family = fontFixture.family_of(conjure::testing::make_ligature_font());
                runtime.set_surface(GAME_CONTEXT, runtime_test_surface());
            }

        public:
            [[nodiscard]] instance_handle create(context_id context = GAME_CONTEXT) {
                const core::result<instance_handle> created = runtime.create_instance(context, hud);
                REQUIRE(created.has_value());
                return created.value();
            }

            instance_handle create_shown(context_id context = GAME_CONTEXT) {
                const instance_handle instance = create(context);
                REQUIRE(runtime.show_screen(instance).has_value());
                frame();
                return instance;
            }

            [[nodiscard]] context_id add_context(const context_desc &desc) {
                const core::result<context_id> added = runtime.create_context(desc);
                REQUIRE(added.has_value());
                return added.value();
            }

            subscription_handle subscribe(instance_handle instance, member_index event, u32 slot) {
                subscription_desc desc = {};
                desc.instance = instance;
                desc.event = event;
                desc.managedSlot = slot;
                desc.managedGeneration = 1;
                const core::result<subscription_handle> subscribed = runtime.subscribe(desc);
                REQUIRE(subscribed.has_value());
                return subscribed.value();
            }

            [[nodiscard]] core::result<void> set_int(instance_handle instance, member_index member, i32 value) {
                return runtime.set_value(instance, hud.contract_hash(), member, value_view::of_int(value));
            }

            /// <summary>
            /// Step 2's take, then steps 3 and 4; returns the number of records step 2 took.
            /// </summary>
            u32 frame() {
                const u32 taken = runtime.take_events(records, payload);
                runtime.publish(++frameIndex);
                runtime.update(1.0f / 60.0f);
                return taken;
            }

            /// <summary>
            /// A left click at a point of the surface; returns whether the press was consumed.
            /// </summary>
            bool click(math::vec2 point) {
                CHECK_FALSE(runtime.route_event(pointer_at(point.x, point.y)));
                const bool consumed = runtime.route_event(left_button(platform::button_action::PRESS));
                CHECK_FALSE(runtime.route_event(left_button(platform::button_action::RELEASE)));
                return consumed;
            }
    };

    // A menu with exposed elements. Members: Score 0, Level 1, Heading 2; Start's enabled 3; Title's visible 4 and text
    // 5; Bound's text 6 and colour 7, which bindings write; and the event Pressed 8. The image is named, not exposed.
    constexpr member_index RUNTIME_MENU_LEVEL = 1;
    constexpr member_index RUNTIME_MENU_HEADING = 2;
    constexpr member_index RUNTIME_MENU_START_ENABLED = 3;
    constexpr member_index RUNTIME_MENU_TITLE_TEXT = 5;
    constexpr member_index RUNTIME_MENU_BOUND_TEXT = 6;
    constexpr member_index RUNTIME_MENU_PRESSED = 8;
    constexpr math::vec2 RUNTIME_MENU_START = {150.0f, 150.0f};

    [[nodiscard]] std::string runtime_menu_json() {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 9,
"nextMemberId": 9, "contract": {"name": "Menu", "enums": [{"name": "Mode", "values": ["EASY", "HARD"]}],
"properties": [{"id": 1, "name": "Score", "kind": "INT", "default": 0},
{"id": 2, "name": "Level", "kind": "ENUM", "enum": "Mode", "default": "EASY"},
{"id": 3, "name": "Heading", "kind": "STRING", "default": "a0"}],
"events": [{"id": 4, "name": "Pressed"}],
"elements": [{"id": 6, "name": "Title", "node": 2, "members": ["text", "visible"]},
{"id": 5, "name": "Start", "node": 3, "members": ["enabled"]},
{"id": 7, "name": "Bound", "node": 4, "members": ["colour", "text"]},
{"id": 8, "name": "Rows", "node": 6}]},
"root": {"id": 1, "type": "panel", "name": "Root", "children": [)";
        text += fixed_node(2, "label", {0.0f, 0.0f, 400.0f, 50.0f}, R"("text": "x", "size": 20)");
        text += ", " + fixed_node(3, "button", {100.0f, 100.0f, 100.0f, 100.0f}, R"("colour": [1, 1, 1, 1])");
        text += ", " + fixed_node(4, "label", {0.0f, 300.0f, 400.0f, 50.0f}, R"("size": 20)");
        text += ", " + fixed_node(5, "image", {500.0f, 0.0f, 50.0f, 50.0f});
        text += ", " + fixed_node(6, "stack", {600.0f, 0.0f, 50.0f, 50.0f}, R"("axis": "ROW")");
        text += R"(]}, "bindings": [{"node": 4, "prop": "text", "source": "Heading"},
{"node": 4, "prop": "colour", "source": "Level",
"convert": [{"select": {"EASY": [0, 1, 0, 1], "HARD": [1, 0, 0, 1]}}]}],
"routes": [{"node": 3, "on": "clicked", "do": [{"do": "emit", "event": "Pressed"}]}]})";
        return text;
    }

    /// <summary>
    /// The menu, shown in the runtime of a runtime_rig.
    /// </summary>
    class menu_rig {
        public:
            runtime_rig base = {};
            ui_document document = {};
            instance_handle menu = {};

        public:
            menu_rig() {
                const assets::imported_asset cooked = base.documents.cook("menu.ui.json", runtime_menu_json());
                core::result<ui_document> loaded = base.documents.load<ui_document>(cooked.payload);
                REQUIRE(loaded.has_value());
                document = std::move(loaded).value();
                menu = create();
                REQUIRE(base.runtime.show_screen(menu).has_value());
                base.frame();
            }

        public:
            [[nodiscard]] instance_handle create() {
                const core::result<instance_handle> created = base.runtime.create_instance(GAME_CONTEXT, document);
                REQUIRE(created.has_value());
                return created.value();
            }

            [[nodiscard]] element_handle find(std::string_view name) const {
                const element_lookup found = base.runtime.find_element(menu, name);
                REQUIRE(found.status == lookup_status::OK);
                return found.element;
            }

            [[nodiscard]] value_view get(std::string_view name, element_property property) const {
                const core::result<value_view> value = base.runtime.get_element(find(name), property);
                REQUIRE(value.has_value());
                return value.value();
            }

            [[nodiscard]] core::result<void> set(
              std::string_view name,
              element_property property,
              const value_view &value
            ) {
                return base.runtime.set_element(find(name), property, value);
            }

            /// <summary>
            /// The quads of one material in the last paint.
            /// </summary>
            [[nodiscard]] u32 quads(draw_material material) const {
                u32 count = 0;
                for (const draw_command &command : base.runtime.draw_data_of(GAME_CONTEXT)->commands) {
                    count += command.material == material ? command.indexCount / 6 : 0u;
                }
                return count;
            }
    };

    void check_surface_vertices(const draw_data &actual, const draw_data &expected) {
        REQUIRE(actual.vertices.size() == expected.vertices.size());
        for (usize index = 0; index < expected.vertices.size(); ++index) {
            CHECK(actual.vertices[index].position == expected.vertices[index].position);
            CHECK(actual.vertices[index].colour == expected.vertices[index].colour);
        }
        CHECK(actual.commands.size() == expected.commands.size());
    }
}

TEST_SUITE("ui/ui_runtime") {

    TEST_CASE("ui_runtime - a created instance stays hidden and ShowScreen presents it at the next step 3") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create();
        rig.frame();
        CHECK_FALSE(rig.runtime.active_screen(GAME_CONTEXT).is_valid());
        REQUIRE(rig.runtime.draw_data_of(GAME_CONTEXT) != nullptr);
        CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());

        // A handler at step 2 shows the screen: nothing changes until step 3 applies the queue.
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 0);
        CONJURE_CHECK_OK(rig.runtime.show_screen(hud));
        CHECK_FALSE(rig.runtime.active_screen(GAME_CONTEXT).is_valid());
        rig.runtime.publish(++rig.frameIndex);
        CHECK(rig.runtime.active_screen(GAME_CONTEXT) == hud);
        CHECK(rig.runtime.counters().managerOperations == 1);
        rig.runtime.update(0.0f);
        CHECK_FALSE(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
        CHECK(rig.runtime.draw_data_of(context_id::NONE) == nullptr);
    }

    TEST_CASE("ui_runtime - a late resize keeps the published HUD and leaves pending changes for the next update") {
        runtime_rig rig = {};
        const math::rect small = {.min = {0.0f, 0.0f}, .max = {960.0f, 720.0f}};
        rig.images.known = {{BAR_ID, {.width = 8, .height = 8}}};
        rig.runtime.set_surface(GAME_CONTEXT, small);
        const instance_handle hud = rig.create_shown();
        CONJURE_REQUIRE_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 25));
        rig.frame();
        const math::rect large = runtime_test_surface();
        const auto barEnd = [&rig]() {
            const draw_data &data = *rig.runtime.draw_data_of(GAME_CONTEXT);
            for (const draw_command &command : data.commands) {
                if (command.material == draw_material::IMAGE && command.texture == BAR_ID) {
                    return data.vertices[data.indices[command.firstIndex] + 2].position.x;
                }
            }
            return 0.0f;
        };
        const runtime_counters before = rig.runtime.counters();
        CONJURE_REQUIRE_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 75));

        rig.runtime.refit_surface(context_id::NONE, large);
        rig.runtime.refit_surface(GAME_CONTEXT, {});
        rig.runtime.refit_surface(GAME_CONTEXT, small);
        CHECK(rig.runtime.counters().paintsRun == before.paintsRun);
        rig.runtime.refit_surface(GAME_CONTEXT, large);
        const auto &after = rig.runtime.counters();
        CHECK(after.instancesPublished == before.instancesPublished);
        CHECK(after.changesPublished == before.changesPublished);
        CHECK(after.bindingsEvaluated == before.bindingsEvaluated);
        CHECK(after.occurrencesQueued == before.occurrencesQueued);
        CHECK(after.managerOperations == before.managerOperations);
        CHECK(after.layoutsRun == before.layoutsRun + 1);
        CHECK(after.paintsRun == before.paintsRun + 1);
        const draw_data &live = *rig.runtime.draw_data_of(GAME_CONTEXT);
        CHECK(live.viewport == math::urect{.width = 1920, .height = 1080});
        CHECK(barEnd() == 464.0f);     // 25% of 1920 less the 16-pixel inset
        // The pause button's new location is live for the very next press, before the next layout.
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        rig.frame();
        CHECK(after.bindingsEvaluated == before.bindingsEvaluated + 2);
        CHECK(barEnd() == 1424.0f);
    }

    TEST_CASE("ui_runtime - text survives a late resize without another glyph frame") {
        runtime_rig rig = {};
        const auto label = fixed_node(2, "label", {0.0f, 0.0f, 1000.0f, 400.0f}, R"("text":"a0x","size":120)");
        const auto cooked = rig.documents.cook("late.ui.json", screen_json(label));
        const auto document = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(document);
        rig.hud = document.value();
        rig.runtime.set_surface(GAME_CONTEXT, {.min = {0.0f, 0.0f}, .max = {480.0f, 270.0f}});
        (void) rig.create_shown();
        const auto &pool = rig.runtime.glyph_pool();
        const auto before = pool.stats();
        REQUIRE_FALSE(pool.dirty_pages().empty());
        const auto count = pool.dirty_pages().size();
        rig.runtime.refit_surface(GAME_CONTEXT, runtime_test_surface());
        CHECK(pool.stats() == before);
        CHECK(pool.dirty_pages().size() == count);
        const auto &data = *rig.runtime.draw_data_of(GAME_CONTEXT);
        CHECK(data.viewport == math::urect{.width = 1920, .height = 1080});
        u32 letters = 0;
        for (const draw_command &command : data.commands) {
            if (command.material == draw_material::COVERAGE_TEXT) {
                letters += command.indexCount / 6;
            }
        }
        CHECK(letters == 3);
        rig.frame();
        CHECK(pool.stats().glyphsRasterised > before.glyphsRasterised);
    }

    TEST_CASE("ui_runtime - a second surface uses published values without stealing a live press") {
        runtime_rig rig = {};
        const math::rect narrow = {.min = {0.0f, 0.0f}, .max = {960.0f, 720.0f}};
        CHECK_FALSE(rig.runtime.paint_surface(GAME_CONTEXT, narrow).has_value());
        const instance_handle hud = rig.create_shown();
        CHECK_FALSE(rig.runtime.paint_surface(context_id::NONE, narrow).has_value());
        CHECK_FALSE(rig.runtime.paint_surface(GAME_CONTEXT, {}).has_value());
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 5);
        CONJURE_REQUIRE_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 25));
        CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
        REQUIRE(rig.runtime.route_event(left_button(platform::button_action::PRESS)));
        rig.frame();
        const runtime_counters before = rig.runtime.counters();
        const draw_data original = *rig.runtime.draw_data_of(GAME_CONTEXT);
        const auto second = rig.runtime.paint_surface(GAME_CONTEXT, narrow);
        REQUIRE(second.has_value());
        CHECK(second->data.viewport == math::urect{.width = 960, .height = 720});
        const auto same = rig.runtime.paint_surface(GAME_CONTEXT, runtime_test_surface());
        REQUIRE(same.has_value());
        check_surface_vertices(same->data, original);
        REQUIRE(rig.frame() == 0);
        CHECK(rig.runtime.counters().layoutsRun == before.layoutsRun);
        CHECK(rig.runtime.counters().paintsRun == before.paintsRun);
        CHECK(rig.runtime.counters().bindingsEvaluated == before.bindingsEvaluated);
        CHECK(rig.runtime.counters().occurrencesQueued == before.occurrencesQueued);
        CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->viewport == original.viewport);
        check_surface_vertices(*rig.runtime.draw_data_of(GAME_CONTEXT), original);
        CHECK(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::RELEASE)));
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records.front().event == RUNTIME_TEST_PAUSE_CLICKED);

        // The second layout must match a real change of surface, including anchors and the bound health bar.
        rig.runtime.set_surface(GAME_CONTEXT, narrow);
        rig.frame();
        const draw_data &resized = *rig.runtime.draw_data_of(GAME_CONTEXT);
        REQUIRE(second->data.vertices.size() == resized.vertices.size());
        for (usize index = 0; index < resized.vertices.size(); ++index) {
            CHECK(second->data.vertices[index].position == resized.vertices[index].position);
        }
        CONJURE_REQUIRE_OK(rig.runtime.destroy_instance(hud));
        rig.frame();
        CHECK_FALSE(rig.runtime.paint_surface(GAME_CONTEXT, narrow).has_value());
    }

    TEST_CASE("ui_runtime - a second surface scales each safe inset along its own axis") {
        runtime_rig rig = {};
        const auto source = screen_json(R"({"id":2,"type":"safe_area",
          "layout":{"x":{"anchor":[0,1]},"y":{"anchor":[0,1]}},"children":[
          {"id":3,"type":"panel","colour":[1,0,0,1],"layout":{"x":{"anchor":[0,1]},"y":{"anchor":[0,1]}}}]})");
        const auto cooked = rig.documents.cook("safe.ui.json", source);
        const auto document = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(document);
        rig.hud = document.value();
        const insets original = {.left = 96.0f, .top = 40.0f, .right = 48.0f, .bottom = 80.0f};
        rig.runtime.set_safe_area(GAME_CONTEXT, original);
        (void) rig.create_shown();
        const math::rect narrow = {.min = {0.0f, 0.0f}, .max = {960.0f, 270.0f}};
        const auto copy = rig.runtime.paint_surface(GAME_CONTEXT, narrow);
        REQUIRE(copy.has_value());
        REQUIRE(copy->data.vertices.size() == 4);
        CHECK(copy->data.vertices[0].position == math::vec2(48.0f, 10.0f));
        CHECK(copy->data.vertices[2].position == math::vec2(936.0f, 250.0f));
        CHECK(rig.runtime.game_context().desc().safeArea == original);
        rig.runtime.set_surface(GAME_CONTEXT, narrow);
        rig.runtime.set_safe_area(GAME_CONTEXT, {.left = 48.0f, .top = 10.0f, .right = 24.0f, .bottom = 20.0f});
        rig.frame();
        check_surface_vertices(copy->data, *rig.runtime.draw_data_of(GAME_CONTEXT));
    }

    TEST_CASE("ui_runtime - large text on a second surface grows only its own glyph pool") {
        runtime_rig rig(text::glyph_pool_desc{.pages = 1});
        std::string labels = {};
        for (u32 index = 0; index < 4; ++index) {
            if (index != 0) {
                labels += ", ";
            }
            const f32 left = index % 2 == 0 ? 0.0f : 960.0f;
            const f32 top = index < 2 ? 0.0f : 500.0f;
            labels += fixed_node(index + 2, "label", {left, top, 960.0f, 400.0f},
                R"("text": "a0x", "size": )" + std::to_string(300 - index * 4));
        }
        const auto cooked = rig.documents.cook("large.ui.json", screen_json(labels));
        const auto document = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(document);
        const auto hud = rig.runtime.create_instance(GAME_CONTEXT, document.value());
        CONJURE_REQUIRE_OK(hud);
        CONJURE_REQUIRE_OK(rig.runtime.show_screen(hud.value()));
        rig.runtime.set_surface(GAME_CONTEXT, {.min = {0.0f, 0.0f}, .max = {480.0f, 270.0f}});
        rig.frame();
        const text::glyph_pool &live = rig.runtime.glyph_pool();
        const auto before = live.stats();
        REQUIRE(live.page_count() == 1);
        const auto page = live.page_pixels(0);
        const std::vector<u8> pixels(page.begin(), page.end());
        const auto large = rig.runtime.paint_surface(GAME_CONTEXT, runtime_test_surface());
        REQUIRE(large.has_value());
        CHECK(large->glyphs.page_count() > 1);
        CHECK(live.stats() == before);
        CHECK(std::ranges::equal(pixels, live.page_pixels(0)));
    }

    TEST_CASE("ui_runtime - ShowScreen replaces the base screen, keeps the old instance and refuses a dead one") {
        runtime_rig rig = {};
        const instance_handle first = rig.create_shown();
        const instance_handle second = rig.create();
        CONJURE_CHECK_OK(rig.runtime.show_screen(second));
        CONJURE_CHECK_OK(rig.runtime.show_screen(first));
        CONJURE_CHECK_OK(rig.runtime.show_screen(second));
        rig.frame();
        CHECK(rig.runtime.active_screen(GAME_CONTEXT) == second);
        CHECK(rig.runtime.is_alive(first));
        CHECK(rig.runtime.counters().managerOperations == 4);

        // Showing the base screen again changes nothing; a ShowScreen of an instance destroyed before step 3 is
        // dropped with it.
        const u64 paints = rig.runtime.counters().paintsRun;
        CONJURE_CHECK_OK(rig.runtime.show_screen(second));
        rig.frame();
        CHECK(rig.runtime.counters().paintsRun == paints);
        CONJURE_CHECK_OK(rig.runtime.show_screen(first));
        CONJURE_CHECK_OK(rig.runtime.destroy_instance(first));
        rig.frame();
        CHECK(rig.runtime.active_screen(GAME_CONTEXT) == second);
        CONJURE_CHECK_ERROR(rig.runtime.show_screen(first), ui_error::INSTANCE_NOT_ALIVE);
        CHECK_FALSE(rig.runtime.active_screen(context_id::NONE).is_valid());
    }

    TEST_CASE("ui_runtime - destroying the shown screen leaves the context with nothing to draw") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        CHECK_FALSE(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
        CONJURE_CHECK_OK(rig.runtime.destroy_instance(hud));
        CHECK_FALSE(rig.runtime.active_screen(GAME_CONTEXT).is_valid());
        rig.frame();
        CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
        CONJURE_CHECK_ERROR(rig.runtime.destroy_instance(hud), ui_error::INSTANCE_NOT_ALIVE);
    }

    TEST_CASE("ui_runtime - ShowScreen past the frame's queue bound fails with QUEUE_FULL") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create();
        for (u32 index = 0; index < MAX_MANAGER_OPERATIONS; ++index) {
            REQUIRE(rig.runtime.show_screen(hud).has_value());
        }
        CONJURE_CHECK_ERROR(rig.runtime.show_screen(hud), ui_error::QUEUE_FULL);
        rig.frame();
        CONJURE_CHECK_OK(rig.runtime.show_screen(hud));
    }

    TEST_CASE("ui_runtime - a click on the button raises its declared event for the next step 2") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 5);

        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        CHECK(rig.runtime.counters().occurrencesQueued == 1);
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        const event_delivery &delivery = rig.records[0];
        CHECK(delivery.instance == hud);
        CHECK(delivery.event == RUNTIME_TEST_PAUSE_CLICKED);
        CHECK(delivery.managedSlot == 5);
        CHECK(delivery.managedGeneration == 1);
        CHECK(delivery.context == GAME_CONTEXT);
        CHECK(delivery.method == change_method::DIRECT);
        CHECK(delivery.player == 0);
        CHECK(delivery.payloadSize == 0);
        CHECK_FALSE(delivery.released);
        CHECK(rig.payload.empty());
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 0);

        // Off the button nothing is consumed and nothing is raised; the pointer over it is captured.
        CHECK_FALSE(rig.click({200.0f, 600.0f}));
        CHECK_FALSE(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
        CHECK(rig.runtime.captures_pointer());
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 0);
    }

    TEST_CASE("ui_runtime - two players' contexts draw in their halves, and an event names its context and player") {
        runtime_rig rig = {};
        const context_id left = rig.add_context(runtime_test_half(0));
        const context_id right = rig.add_context(runtime_test_half(1));
        const std::span<const context_id> ids = rig.runtime.contexts();
        CHECK(std::vector<context_id>(ids.begin(), ids.end()) == std::vector<context_id>{GAME_CONTEXT, left, right});
        const instance_handle first = rig.create_shown(left);
        const instance_handle second = rig.create_shown(right);
        CHECK(first.context() == left);
        CHECK(rig.runtime.active_screen(left) == first);
        CHECK(rig.runtime.active_screen(right) == second);
        CHECK_FALSE(rig.runtime.active_screen(GAME_CONTEXT).is_valid());
        CONJURE_REQUIRE_OK(rig.runtime.register_instance(left, "Hud", first));
        CONJURE_REQUIRE_OK(rig.runtime.register_instance(right, "Hud", second));
        CHECK(rig.runtime.find_registered(left, "Hud") == first);
        CHECK(rig.runtime.find_registered(right, "Hud") == second);

        // The same picture twice, the second one half a surface to the right.
        const draw_data &leftPaint = *rig.runtime.draw_data_of(left);
        const draw_data &rightPaint = *rig.runtime.draw_data_of(right);
        CHECK(leftPaint.viewport == math::urect{.x = 0, .y = 0, .width = 960, .height = 1080});
        CHECK(rightPaint.viewport == math::urect{.x = 960, .y = 0, .width = 960, .height = 1080});
        CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
        REQUIRE_FALSE(leftPaint.empty());
        REQUIRE(rightPaint.vertices.size() == leftPaint.vertices.size());
        for (usize index = 0; index < leftPaint.vertices.size(); ++index) {
            CHECK(rightPaint.vertices[index].position == leftPaint.vertices[index].position + math::vec2(960.0f, 0.0f));
        }

        // The mouse is player 0's: the other player's button does not take it.
        rig.subscribe(first, RUNTIME_TEST_PAUSE_CLICKED, 5);
        rig.subscribe(second, RUNTIME_TEST_PAUSE_CLICKED, 6);
        CHECK(rig.click(RUNTIME_TEST_LEFT_BUTTON));
        CHECK(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.click(RUNTIME_TEST_RIGHT_BUTTON));
        CHECK_FALSE(rig.runtime.captures_pointer());
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records[0].instance == first);
        CHECK(rig.records[0].context == left);
        CHECK(rig.records[0].player == 0);
        CHECK(rig.records[0].managedSlot == 5);

        // A value written to one player's HUD changes that HUD alone.
        rig.subscribe(second, RUNTIME_TEST_HEALTH, 7);
        rig.subscribe(first, RUNTIME_TEST_HEALTH, 8);
        CONJURE_REQUIRE_OK(rig.set_int(second, RUNTIME_TEST_HEALTH, 7));
        const u64 paints = rig.runtime.counters().paintsRun;
        rig.frame();
        CHECK(rig.runtime.counters().paintsRun == paints + 1);
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records[0].instance == second);
        CHECK(rig.records[0].context == right);
        CHECK(rig.records[0].player == 1);
        CHECK(rig.records[0].managedSlot == 7);
        const core::result<value_view> untouched =
          rig.runtime.get_value(first, rig.hud.contract_hash(), RUNTIME_TEST_HEALTH);
        CONJURE_REQUIRE_OK(untouched);
        CHECK(untouched.value().as_int() != 7);
        CONJURE_CHECK_NO_ALLOCATIONS(rig.frame());
    }

    TEST_CASE("ui_runtime - where contexts lie over one another, the last one drawn takes the press") {
        runtime_rig rig = {};
        const instance_handle below = rig.create_shown();
        context_desc desc = {};
        desc.surface = runtime_test_surface();
        const context_id over = rig.add_context(desc);
        const instance_handle above = rig.create_shown(over);
        rig.subscribe(below, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(above, RUNTIME_TEST_PAUSE_CLICKED, 2);
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].managedSlot == 2);

        // With its surface empty it takes nothing, and the one below has the press.
        rig.runtime.set_surface(over, {});
        rig.frame();
        CHECK(rig.runtime.draw_data_of(over)->empty());
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].managedSlot == 1);

        // A preview takes no input at all.
        desc.kind = context_kind::PREVIEW;
        const context_id preview = rig.add_context(desc);
        static_cast<void>(rig.create_shown(preview));
        CHECK_FALSE(rig.runtime.draw_data_of(preview)->empty());
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].managedSlot == 1);
    }

    TEST_CASE("ui_runtime - a context shown or made after the mouse moved knows where it is") {
        runtime_rig rig = {};
        context_desc desc = {};
        desc.surface = runtime_test_surface();
        const context_id over = rig.add_context(desc);
        rig.create_shown(over);
        CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
        CHECK(rig.runtime.captures_pointer());

        // The mouse leaves the button while the context is hidden.
        rig.runtime.set_surface(over, {});
        rig.frame();
        CHECK_FALSE(rig.runtime.route_event(pointer_at(500.0f, 500.0f)));
        rig.runtime.set_surface(over, desc.surface);
        rig.frame();
        CHECK_FALSE(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::PRESS)));
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::RELEASE)));

        // It rests on the place of a button that is not there yet.
        CONJURE_REQUIRE_OK(rig.runtime.destroy_context(over));
        CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
        CHECK_FALSE(rig.runtime.captures_pointer());
        const instance_handle fresh = rig.create_shown(rig.add_context(desc));
        rig.subscribe(fresh, RUNTIME_TEST_PAUSE_CLICKED, 1);
        CHECK(rig.runtime.captures_pointer());
        CHECK(rig.runtime.route_event(left_button(platform::button_action::PRESS)));
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::RELEASE)));
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 1);
    }

    TEST_CASE("ui_runtime - Play stopping leaves nothing of the game to press, and an editor's preview as it is") {
        runtime_rig rig = {};
        const instance_handle game = rig.create_shown();
        context_desc desc = {};
        desc.surface = runtime_test_surface();
        const context_id over = rig.add_context(desc);
        rig.create_shown(over);
        desc.kind = context_kind::PREVIEW;
        const context_id preview = rig.add_context(desc);
        const instance_handle shown = rig.create_shown(preview);
        rig.subscribe(game, RUNTIME_TEST_SHOW_HINT, 1);
        rig.subscribe(shown, RUNTIME_TEST_SHOW_HINT, 2);
        CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
        CHECK(rig.runtime.captures_pointer());

        // Both write a value that is published and not bound yet when Play stops.
        for (const instance_handle instance : {game, shown}) {
            CONJURE_REQUIRE_OK(rig.runtime.set_value(
              instance,
              rig.hud.contract_hash(),
              RUNTIME_TEST_SHOW_HINT,
              value_view::of_bool(true)
            ));
        }
        rig.runtime.publish(++rig.frameIndex);
        const usize drawn = rig.runtime.draw_data_of(preview)->indices.size();
        rig.runtime.destroy_all_instances();
        CHECK_FALSE(rig.runtime.is_alive(game));
        CHECK(rig.runtime.find_context(over) == nullptr);
        CHECK(rig.runtime.is_alive(shown));
        CHECK(rig.runtime.active_screen(preview) == shown);
        const std::span<const context_id> ids = rig.runtime.contexts();
        CHECK(std::vector<context_id>(ids.begin(), ids.end()) == std::vector<context_id>{GAME_CONTEXT, preview});
        CHECK_FALSE(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::PRESS)));

        const u64 evaluated = rig.runtime.counters().bindingsEvaluated;
        rig.runtime.update(1.0f / 60.0f);
        CHECK(rig.runtime.counters().bindingsEvaluated > evaluated);
        CHECK(rig.runtime.draw_data_of(preview)->indices.size() > drawn);       // the hint shows
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].managedSlot == 2);

        // The ended context's id is given out again with nothing left of it.
        desc.kind = context_kind::GAME;
        CHECK(rig.add_context(desc) == over);
        CHECK_FALSE(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::PRESS)));
    }

    TEST_CASE("ui_runtime - what one context draws keeps its glyphs while another's text needs room") {
        // Six glyphs of about 300 pixels fill the pool's one page.
        runtime_rig rig(text::glyph_pool_desc{.pages = 1});
        const auto screen = [&rig](f32 size) {
            const auto label = [](u32 id, f32 top, f32 height) {
                return fixed_node(id, "label", {0.0f, top, 1000.0f, 400.0f},
                  R"("text": "a0x", "size": )" + std::to_string(height));
            };
            const std::string text = screen_json(label(2, 0.0f, size) + ", " + label(3, 500.0f, size - 4.0f));
            core::result<ui_document> loaded =
              rig.documents.load<ui_document>(rig.documents.cook("glyphs.ui.json", text).payload);
            REQUIRE(loaded.has_value());
            return std::move(loaded).value();
        };
        const auto show = [&rig](context_id context, const ui_document &document) {
            const core::result<instance_handle> created = rig.runtime.create_instance(context, document);
            REQUIRE(created.has_value());
            REQUIRE(rig.runtime.show_screen(created.value()).has_value());
            rig.frame();
        };
        const auto glyphs = [&rig](context_id context) {
            u32 count = 0;
            for (const draw_command &command : rig.runtime.draw_data_of(context)->commands) {
                count += command.material == draw_material::COVERAGE_TEXT ? command.indexCount / 6 : 0u;
            }
            return count;
        };
        show(GAME_CONTEXT, screen(300.0f));
        REQUIRE(glyphs(GAME_CONTEXT) == 6);
        context_desc desc = {};
        desc.surface = runtime_test_surface();
        const context_id second = rig.add_context(desc);
        show(second, screen(292.0f));
        // The other text takes a page past the budget, and neither context paints again or loses a page, however long
        // both stay as they are.
        const text::glyph_pool &pool = rig.runtime.glyph_pool();
        const u64 paints = rig.runtime.counters().paintsRun;
        for (u32 frame = 0; frame < text::GLYPH_POOL_IDLE_FRAMES + 4; ++frame) {
            CAPTURE(frame);
            REQUIRE(glyphs(GAME_CONTEXT) == 6);
            REQUIRE(glyphs(second) == 6);
            REQUIRE(pool.stats().pageEvictions == 0);
            REQUIRE(pool.page_count() == 2);
            rig.frame();
        }
        CHECK(rig.runtime.counters().paintsRun == paints);
        // A context that paints anew gives its own page up at once, and the page past the budget goes with its text.
        CONJURE_REQUIRE_OK(rig.runtime.destroy_context(second));
        show(GAME_CONTEXT, screen(284.0f));
        CHECK(glyphs(GAME_CONTEXT) == 6);
        CHECK(pool.stats().pageEvictions == 1);
        for (u32 frame = 0; frame < text::GLYPH_POOL_IDLE_FRAMES + 1; ++frame) {
            rig.frame();
        }
        CHECK(pool.page_count() == 1);
        CHECK(glyphs(GAME_CONTEXT) == 6);
        CHECK(pool.stats().fullPoolTofu == 0);
    }

    TEST_CASE("ui_runtime - a destroyed context's handles stay dead when its id is given out again") {
        runtime_rig rig = {};
        const context_id second = rig.add_context(runtime_test_half(0));
        const context_id third = rig.add_context(runtime_test_half(1));
        const instance_handle hud = rig.create_shown(second);
        const instance_handle other = rig.create_shown(third);
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 9);
        CHECK(rig.click(RUNTIME_TEST_LEFT_BUTTON));
        CONJURE_REQUIRE_OK(rig.runtime.destroy_context(second));
        CHECK_FALSE(rig.runtime.is_alive(hud));
        CHECK(rig.runtime.is_alive(other));
        CHECK(rig.runtime.find_context(second) == nullptr);
        CHECK(rig.runtime.draw_data_of(second) == nullptr);
        CHECK(rig.runtime.contexts().size() == 2);
        // As with destroy_instance: the queued click is dropped, the subscription released.
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records[0].released);
        CHECK(rig.records[0].managedSlot == 9);
        CHECK_FALSE(rig.click(RUNTIME_TEST_LEFT_BUTTON));

        const context_id again = rig.add_context(runtime_test_half(0));
        CHECK(again == second);
        const std::span<const context_id> ids = rig.runtime.contexts();
        CHECK(std::vector<context_id>(ids.begin(), ids.end()) == std::vector<context_id>{GAME_CONTEXT, second, third});
        CHECK(rig.runtime.draw_data_of(again)->empty());
        const instance_handle fresh = rig.create_shown(again);
        CHECK(fresh.slot() == hud.slot());
        CHECK(fresh != hud);
        CHECK_FALSE(rig.runtime.is_alive(hud));
        CONJURE_CHECK_ERROR(rig.runtime.show_screen(hud), ui_error::INSTANCE_NOT_ALIVE);
        CHECK_FALSE(rig.runtime.draw_data_of(again)->empty());

        // Play stopping ends every context of the game but the GAME one.
        rig.runtime.destroy_all_instances();
        CHECK(rig.runtime.contexts().size() == 1);
        CHECK(rig.runtime.find_context(third) == nullptr);
        CHECK_FALSE(rig.runtime.is_alive(fresh));
        CHECK_FALSE(rig.runtime.is_alive(other));
    }

    TEST_CASE("ui_runtime - a context nobody can own or measure is refused, and so is one past the limit") {
        runtime_rig rig = {};
        context_desc desc = {};
        desc.owningPlayer = MAX_PLAYERS;
        CONJURE_CHECK_ERROR(rig.runtime.create_context(desc), core::error_code::INVALID_ARGUMENT);
        desc = {};
        desc.kind = context_kind::PANEL;
        CONJURE_CHECK_ERROR(rig.runtime.create_context(desc), ui_error::NOT_YET_SUPPORTED);
        for (const math::vec2 &size : {math::vec2(0.0f, 1080.0f), math::vec2(1920.0f, -1.0f),
                                       math::vec2(std::numeric_limits<f32>::infinity(), 1080.0f)}) {
            desc = {};
            desc.referenceSize = size;
            CONJURE_CHECK_ERROR(rig.runtime.create_context(desc), core::error_code::INVALID_ARGUMENT);
        }
        CHECK(rig.runtime.contexts().size() == 1);
        CONJURE_CHECK_ERROR(rig.runtime.destroy_context(GAME_CONTEXT), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(rig.runtime.destroy_context(static_cast<context_id>(2)), ui_error::CONTEXT_NOT_FOUND);
        CONJURE_CHECK_ERROR(
          rig.runtime.create_instance(static_cast<context_id>(2), rig.hud),
          ui_error::CONTEXT_NOT_FOUND
        );
        while (rig.runtime.contexts().size() < MAX_CONTEXTS) {
            static_cast<void>(rig.add_context({}));
        }
        CONJURE_CHECK_ERROR(rig.runtime.create_context({}), ui_error::LIMIT_REACHED);
    }

    TEST_CASE("ui_runtime - the OS scale reaches the contexts that scale by it, and the safe area its context") {
        runtime_rig rig = {};
        context_desc desc = runtime_test_half(0);
        desc.scalePolicy = scale_policy::PHYSICAL;
        const context_id physical = rig.add_context(desc);
        static_cast<void>(rig.create_shown(physical));
        rig.create_shown();
        const u64 layouts = rig.runtime.counters().layoutsRun;
        rig.runtime.set_content_scale(1.5f);
        rig.frame();
        CHECK(rig.runtime.find_context(physical)->scale() == 1.5f);
        CHECK(rig.runtime.game_context().scale() == 1.0f);
        CHECK(rig.runtime.counters().layoutsRun == layouts + 1);        // the other one's scale is its surface's
        rig.runtime.set_safe_area(physical, {.left = 12.0f});
        CHECK(rig.runtime.find_context(physical)->desc().safeArea.left == 12.0f);
        CHECK(rig.runtime.game_context().desc().safeArea == insets{});
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == layouts + 2);
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == layouts + 2);
    }

    TEST_CASE("ui_runtime - a screen with an aspect frame is drawn and clicked in the frame of its context") {
        runtime_rig rig = {};
        const std::string button =
          fixed_node(2, "button", {0.0f, 0.0f, 100.0f, 100.0f}, R"("colour": [1, 0, 0, 1])");
        std::string text = screen_json(button);
        const std::string_view kind = R"("kind": "SCREEN", )";
        text.insert(text.find(kind) + kind.size(), R"("aspect": {"ratio": 2}, )");
        const core::result<ui_document> framed =
          rig.documents.load<ui_document>(rig.documents.cook("framed.ui.json", text).payload);
        CONJURE_REQUIRE_OK(framed);
        const core::result<instance_handle> screen = rig.runtime.create_instance(GAME_CONTEXT, framed.value());
        CONJURE_REQUIRE_OK(screen);
        CONJURE_REQUIRE_OK(rig.runtime.show_screen(screen.value()));
        rig.runtime.set_surface(GAME_CONTEXT, {.min = math::vec2(0.0f), .max = math::vec2(1920.0f, 1200.0f)});
        rig.frame();
        // The frame is 1920 x 960 with a bar of 120 above and below, and its height sets the scale: 960 of 1080.
        const draw_data &painted = *rig.runtime.draw_data_of(GAME_CONTEXT);
        REQUIRE(painted.vertices.size() == 4);
        CHECK(painted.vertices[0].position == math::vec2(0.0f, 120.0f));
        CHECK(painted.vertices[2].position == math::vec2(89.0f, 209.0f));
        CHECK_FALSE(rig.click({40.0f, 100.0f}));
        CHECK(rig.click({40.0f, 130.0f}));
        CHECK_FALSE(rig.click({40.0f, 215.0f}));
    }

    TEST_CASE("ui_runtime - text is rasterised ahead at the scale of its own context and of its aspect frame") {
        // Whether a hidden screen, once shown, needs no glyph that was not drawn ahead.
        const auto ready = [](runtime_rig &rig, context_id context, const ui_document &document) {
            const core::result<instance_handle> screen = rig.runtime.create_instance(context, document);
            CONJURE_REQUIRE_OK(screen);
            const text::glyph_pool_stats &stats = rig.runtime.glyph_pool().stats();
            const u64 before = stats.glyphsPrewarmed;
            for (u32 frame = 0; frame < 4; ++frame) {
                rig.frame();
            }
            CHECK(stats.glyphsPrewarmed > before);
            const u64 ahead = stats.glyphsRasterised;
            CONJURE_REQUIRE_OK(rig.runtime.show_screen(screen.value()));
            rig.frame();
            REQUIRE_FALSE(rig.runtime.draw_data_of(context)->vertices.empty());
            return stats.glyphsRasterised == ahead;
        };
        {
            runtime_rig rig = {};
            CHECK(ready(rig, GAME_CONTEXT, rig.hud));
            CHECK(ready(rig, rig.add_context(runtime_test_half(0)), rig.hud));      // the HUD at half the scale
        }
        // The frame of 2 to 1 is 1920 x 960 on this surface, so its text is smaller than the context's scale says.
        runtime_rig rig = {};
        std::string text = screen_json(
          fixed_node(2, "label", {0.0f, 0.0f, 400.0f, 100.0f}, R"("text": "a0x", "size": 40)")
        );
        const std::string_view kind = R"("kind": "SCREEN", )";
        text.insert(text.find(kind) + kind.size(), R"("aspect": {"ratio": 2}, )");
        const core::result<ui_document> framed =
          rig.documents.load<ui_document>(rig.documents.cook("framed.ui.json", text).payload);
        CONJURE_REQUIRE_OK(framed);
        rig.runtime.set_surface(GAME_CONTEXT, {.min = math::vec2(0.0f), .max = math::vec2(1920.0f, 1200.0f)});
        CHECK(ready(rig, GAME_CONTEXT, framed.value()));
    }

    TEST_CASE("ui_runtime - text of the shown screen that nothing of can be seen is rasterised ahead") {
        const std::string label =
          fixed_node(3, "label", {0.0f, 0.0f, 400.0f, 100.0f}, R"("text": "a0x", "size": 40)");
        const std::array<std::string, 3> screens = {
          fixed_node(2, "panel", {0.0f, 0.0f, 400.0f, 100.0f}, R"("opacity": 0)", label),
          fixed_node(2, "panel", {0.0f, 0.0f, 0.0f, 100.0f}, R"("clip": true)", label),
          fixed_node(2, "panel", {0.0f, 0.0f, 400.0f, 100.0f}, R"("visible": false)", label),
        };
        for (const std::string &nodes : screens) {
            CAPTURE(nodes);
            runtime_rig rig = {};
            const core::result<ui_document> document =
              rig.documents.load<ui_document>(rig.documents.cook("unseen.ui.json", screen_json(nodes)).payload);
            CONJURE_REQUIRE_OK(document);
            const core::result<instance_handle> screen = rig.runtime.create_instance(GAME_CONTEXT, document.value());
            CONJURE_REQUIRE_OK(screen);
            CONJURE_REQUIRE_OK(rig.runtime.show_screen(screen.value()));
            for (u32 frame = 0; frame < 4; ++frame) {
                rig.frame();
            }
            const text::glyph_pool_stats &stats = rig.runtime.glyph_pool().stats();
            CHECK(stats.glyphsPrewarmed > 0);
            CHECK(stats.glyphsRasterised == stats.glyphsPrewarmed);     // paint asked for none
        }
    }

    TEST_CASE("ui_runtime - an empty surface draws nothing and ignores the pointer") {
        runtime_rig rig = {};
        rig.create_shown();
        rig.runtime.set_surface(GAME_CONTEXT, {});
        rig.frame();
        CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
        CHECK_FALSE(rig.click(RUNTIME_TEST_BUTTON));
        CHECK_FALSE(rig.runtime.captures_pointer());
        CHECK(rig.runtime.counters().occurrencesQueued == 0);

        // Back at the same size, nothing is laid out again and the screen is drawn.
        const u64 layouts = rig.runtime.counters().layoutsRun;
        rig.runtime.set_surface(GAME_CONTEXT, runtime_test_surface());
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == layouts);
        CHECK_FALSE(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());

        // A press armed before the surface empties never clicks: not when a frame passes with the surface empty,
        // and not when an event arrives while it is.
        CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
        CHECK(rig.runtime.route_event(left_button(platform::button_action::PRESS)));
        rig.runtime.set_surface(GAME_CONTEXT, {});
        rig.frame();
        rig.runtime.set_surface(GAME_CONTEXT, runtime_test_surface());
        rig.frame();
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::RELEASE)));
        CHECK(rig.runtime.counters().occurrencesQueued == 0);
        CHECK(rig.runtime.route_event(left_button(platform::button_action::PRESS)));
        const u64 queued = rig.runtime.counters().occurrencesQueued;
        rig.runtime.set_surface(GAME_CONTEXT, {});
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::RELEASE)));
        rig.runtime.set_surface(GAME_CONTEXT, runtime_test_surface());
        CHECK_FALSE(rig.runtime.route_event(left_button(platform::button_action::RELEASE)));
        CHECK(rig.runtime.counters().occurrencesQueued == queued);

        // A cursor that leaves while the surface is empty is not over the button when it returns.
        CHECK(rig.runtime.captures_pointer());
        rig.runtime.set_surface(GAME_CONTEXT, {});
        CHECK_FALSE(rig.runtime.route_event(platform::cursor_enter_event{.entered = false}));
        rig.runtime.set_surface(GAME_CONTEXT, runtime_test_surface());
        rig.frame();
        CHECK_FALSE(rig.runtime.captures_pointer());
    }

    TEST_CASE("ui_runtime - invalidate_content lays out and paints an idle screen once") {
        runtime_rig rig = {};
        rig.create_shown();
        rig.frame();
        const runtime_counters settled = rig.runtime.counters();
        rig.runtime.invalidate_content();
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == settled.layoutsRun + 1);
        CHECK(rig.runtime.counters().paintsRun == settled.paintsRun + 1);
        CHECK(rig.runtime.counters().bindingsEvaluated == settled.bindingsEvaluated);
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == settled.layoutsRun + 1);
        CHECK(rig.runtime.counters().paintsRun == settled.paintsRun + 1);

        // Installing a font provider takes every measure again too.
        rig.runtime.set_font_provider(&rig.fonts);
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == settled.layoutsRun + 2);
        CHECK(rig.runtime.counters().paintsRun == settled.paintsRun + 2);
    }

    TEST_CASE("ui_runtime - a letter no font has is reported once, not in each frame that lays it out") {
        conjure::testing::log_capture logs = {};
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 60));
        rig.frame();
        CHECK(logs.contains(core::log_level::WARN, "U+0036") == static_cast<bool>(CONJURE_DEV_TOOLS_ENABLED));

        // The health label, "HP 60" so far, has other text of the same letters in each frame.
        const u32 warnings = logs.count(core::log_level::WARN);
        const u64 layouts = rig.runtime.counters().layoutsRun;
        for (const i32 health : {600, 606, 660, 666, 66}) {
            CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, health));
            rig.frame();
        }
        CHECK(rig.runtime.counters().layoutsRun == layouts + 5);
        CHECK(logs.count(core::log_level::WARN) == warnings);
    }

    TEST_CASE("ui_runtime - a global font fallback draws what the labels' font lacks, and every label measures again") {
        runtime_rig rig = {};
        rig.create_shown();
        rig.frame();
        const auto positions = [&rig]() {
            const draw_data &drawn = CONJURE_REQUIRE_NOT_NULL(rig.runtime.draw_data_of(GAME_CONTEXT));
            std::vector<math::vec2> found = {};
            for (const draw_vertex &vertex : drawn.vertices) {
                found.push_back(vertex.position);
            }
            return found;
        };
        const std::vector<math::vec2> without = positions();
        const runtime_counters settled = rig.runtime.counters();

        // The test font has no 'P', and in this family of the same font 'P' is its 'a' with a cell twice as wide.
        conjure::testing::ligature_font_options options = {};
        options.extraCharacters = {{u'P', conjure::testing::glyph_id(conjure::testing::ligature_glyph::LETTER_A)}};
        text::testing::text_import_fixture fontFixture = {};
        const text::font_family wide = text::testing::edited_family(
          fontFixture.family_of(conjure::testing::make_ligature_font(options)),
          [](text::detail::font_family_data &data) {
              data.faces[0].unitsPerEm = 500;
          }
        );
        rig.runtime.set_global_font_fallback(wide);
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == settled.layoutsRun + 1);
        CHECK(rig.runtime.counters().paintsRun == settled.paintsRun + 1);
        CHECK(positions() != without);

        rig.runtime.set_global_font_fallback(text::font_family::create_fallback());
        rig.frame();
        CHECK(positions() == without);
    }

    TEST_CASE("ui_runtime - a frame that drew stand-in glyphs paints again until every glyph is resident") {
        text::glyph_pool_desc pool = {};
        pool.rasterisePerFrame = 1;
        runtime_rig rig(pool);
        rig.create_shown();

        // At half the surface every label is half its size: the budget rasterises one glyph a frame, and the others
        // draw scaled from their cached size until their turn comes.
        rig.runtime.set_surface(GAME_CONTEXT, {.min = math::vec2(0.0f), .max = math::vec2(960.0f, 540.0f)});
        bool drewStandIns = true;       // the new size paints the first frame whatever the pool says
        u32 standInFrames = 0;
        for (u32 frame = 0; frame < 16; ++frame) {
            CAPTURE(frame);
            const u64 fallbacks = rig.runtime.glyph_pool().stats().budgetFallbacks;
            const u64 paints = rig.runtime.counters().paintsRun;
            rig.frame();
            CHECK((rig.runtime.counters().paintsRun != paints) == drewStandIns);
            drewStandIns = rig.runtime.glyph_pool().stats().budgetFallbacks != fallbacks;
            standInFrames += drewStandIns ? 1u : 0u;
        }
        CHECK(standInFrames > 1);
        CHECK_FALSE(drewStandIns);
    }

    TEST_CASE("ui_runtime - a screen made before it shows, or at a new scale, finds its glyphs rasterised") {
        runtime_rig rig = {};
        const text::glyph_pool_stats &stats = rig.runtime.glyph_pool().stats();
        const instance_handle screen = rig.create();
        rig.frame();
        rig.frame();
        REQUIRE(stats.glyphsPrewarmed > 0);
        const u64 ahead = stats.glyphsRasterised;
        CHECK(ahead == stats.glyphsPrewarmed);
        REQUIRE(rig.runtime.show_screen(screen).has_value());
        rig.frame();
        rig.frame();
        CHECK(rig.runtime.counters().paintsRun > 0);
        CHECK(stats.glyphsRasterised == ahead);

        // Another instance, hidden while the surface halves: its glyphs are queued at the new size.
        static_cast<void>(rig.create());
        rig.runtime.set_surface(GAME_CONTEXT, {.min = math::vec2(0.0f), .max = math::vec2(960.0f, 540.0f)});
        for (u32 frame = 0; frame < RUNTIME_TEST_SETTLE_FRAMES; ++frame) {
            rig.frame();
        }
        CHECK(stats.glyphsPrewarmed > ahead);
        const u64 settled = stats.glyphsRasterised;
        rig.frame();
        CHECK(stats.glyphsRasterised == settled);
    }

    TEST_CASE("ui_runtime - a window that is dragged rasterises nothing ahead until its size stays") {
        runtime_rig rig = {};
        const text::glyph_pool_stats &stats = rig.runtime.glyph_pool().stats();
        const instance_handle screen = rig.create();
        rig.frame();
        rig.frame();
        const u64 before = stats.glyphsRasterised;
        REQUIRE(before > 0);
        for (u32 step = 1; step <= 100; ++step) {
            const math::vec2 size = math::vec2(1920.0f, 1080.0f) * (1.0f - static_cast<f32>(step) * 0.004f);
            rig.runtime.set_surface(GAME_CONTEXT, {.min = math::vec2(0.0f), .max = size});
            rig.frame();
        }
        CHECK(stats.glyphsRasterised == before);

        // The last size is the one the screen finds when it shows.
        for (u32 frame = 0; frame < RUNTIME_TEST_SETTLE_FRAMES; ++frame) {
            rig.frame();
        }
        const u64 ahead = stats.glyphsRasterised;
        CHECK(ahead > before);
        REQUIRE(rig.runtime.show_screen(screen).has_value());
        rig.frame();
        rig.frame();
        CHECK(rig.runtime.counters().paintsRun > 0);
        CHECK(stats.glyphsRasterised == ahead);
    }

    TEST_CASE("ui_runtime - a new scale drops the glyphs that still wait to be rasterised at the old one") {
        text::glyph_pool_desc pool = {};
        pool.rasterisePerFrame = 1;
        const math::rect half = {.min = math::vec2(0.0f), .max = math::vec2(960.0f, 540.0f)};
        const auto rasterised_after = [](runtime_rig &rig, u32 frames) {
            for (u32 frame = 0; frame < frames; ++frame) {
                rig.frame();
            }
            return rig.runtime.glyph_pool().stats().glyphsRasterised;
        };
        runtime_rig small(pool);
        small.runtime.set_surface(GAME_CONTEXT, half);
        static_cast<void>(small.create());
        const u64 needed = rasterised_after(small, 1000);
        REQUIRE(needed > 4);
        REQUIRE(rasterised_after(small, 10) == needed);

        runtime_rig rig(pool);
        static_cast<void>(rig.create());
        static_cast<void>(rasterised_after(rig, 2));
        rig.runtime.set_surface(GAME_CONTEXT, half);
        const u64 before = rasterised_after(rig, 1);
        CHECK(rasterised_after(rig, 1010) <= before + needed);
    }

    TEST_CASE("ui_runtime - an image event or another instance does not read a font's prewarm list again") {
        text::glyph_pool_desc pool = {};
        pool.pages = 1;
        runtime_rig rig(pool);
        // Forty large glyphs, of which the page keeps six at most, so a list that is read again is drawn again.
        rig.fonts.family = text::testing::edited_family(rig.fonts.family, [](text::detail::font_family_data &data) {
            for (u32 index = 0; index < 40; ++index) {
                const char32_t character = static_cast<char32_t>(0x4E00 + index);
                data.faces[0].characters.emplace_back(character, static_cast<u16>(60 + index));
                data.prewarmCharacters.push_back(character);
            }
            data.prewarmSizesPx = {300.0f};
        });
        const auto rendered_after_frames = [&rig]() {
            for (u32 frame = 0; frame < 4; ++frame) {
                rig.frame();
            }
            return rig.fake.counters().glyphsRendered.load();
        };
        static_cast<void>(rig.create());
        const u32 once = rendered_after_frames();
        CHECK(once > 40);
        rig.runtime.invalidate_content();
        CHECK(rendered_after_frames() == once);
        static_cast<void>(rig.create());
        CHECK(rendered_after_frames() == once);

        // A font event has the labels queued again, whose glyphs are there, and a reloaded family is another one.
        rig.runtime.invalidate_fonts();
        CHECK(rendered_after_frames() == once);
        rig.fonts.family = text::testing::edited_family(rig.fonts.family, [](text::detail::font_family_data &) {});
        rig.runtime.invalidate_fonts();
        CHECK(rendered_after_frames() > once);
    }

    TEST_CASE("ui_runtime - glyphs past the frame's request list are asked for again until every one is drawn") {
        runtime_rig plain = {};
        plain.create_shown();
        const usize whole = CONJURE_REQUIRE_NOT_NULL(plain.runtime.draw_data_of(GAME_CONTEXT)).vertices.size();
        const u32 glyphs = plain.fake.counters().glyphsRendered;

        text::glyph_pool_desc pool = {};
        pool.requestCapacity = 1;       // the font has two of the characters the HUD shows
        runtime_rig rig(pool);
        rig.create_shown();
        const draw_data &drawn = CONJURE_REQUIRE_NOT_NULL(rig.runtime.draw_data_of(GAME_CONTEXT));
        CHECK(drawn.vertices.size() < whole);
        CHECK(rig.runtime.glyph_pool().stats().unansweredRequests > 0);
        for (u32 frame = 0; frame < glyphs + 1; ++frame) {
            rig.frame();
        }
        CHECK(drawn.vertices.size() == whole);
        const u64 paints = rig.runtime.counters().paintsRun;
        rig.frame();
        CHECK(rig.runtime.counters().paintsRun == paints);
    }

    TEST_CASE("ui_runtime - set_value and get_value with another contract's hash fail with CONTRACT_MISMATCH") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create();
        const u64 stale = rig.hud.contract_hash() ^ 1u;
        CHECK(rig.runtime.matches(hud, rig.hud.contract_hash()).value());
        CHECK_FALSE(rig.runtime.matches(hud, stale).value());

        // The hash is checked before the member, so a stale facade never reaches a member index.
        CONJURE_CHECK_ERROR(
          rig.runtime.set_value(hud, stale, RUNTIME_TEST_HEALTH, value_view::of_int(5)),
          ui_error::CONTRACT_MISMATCH
        );
        CONJURE_CHECK_ERROR(rig.runtime.set_value(hud, stale, 99, value_view::of_int(5)), ui_error::CONTRACT_MISMATCH);
        CONJURE_CHECK_ERROR(rig.runtime.get_value(hud, stale, RUNTIME_TEST_HEALTH), ui_error::CONTRACT_MISMATCH);
        CHECK(rig.runtime.get_value(hud, rig.hud.contract_hash(), RUNTIME_TEST_HEALTH).value().as_int() == 100);
        CHECK(rig.runtime.game_context().dirty_instances().empty());
        CHECK(rig.frame() == 0);
        CHECK(rig.runtime.counters().changesPublished == 0);

        // With the right hash: read-your-writes, then the member and kind checks.
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 5));
        CHECK(rig.runtime.get_value(hud, rig.hud.contract_hash(), RUNTIME_TEST_HEALTH).value().as_int() == 5);
        CONJURE_CHECK_ERROR(rig.set_int(hud, 99, 5), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(
          rig.runtime.set_value(hud, rig.hud.contract_hash(), RUNTIME_TEST_HEALTH, value_view::of_bool(true)),
          ui_error::KIND_MISMATCH
        );
        CONJURE_CHECK_ERROR(rig.runtime.matches({}, rig.hud.contract_hash()), ui_error::INSTANCE_NOT_ALIVE);
    }

    TEST_CASE("ui_runtime - a destroyed instance's subscriptions are released before the next deliveries") {
        runtime_rig rig = {};
        const instance_handle kept = rig.create_shown();
        const instance_handle doomed = rig.create();
        rig.subscribe(kept, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(doomed, RUNTIME_TEST_PAUSE_CLICKED, 2);
        rig.subscribe(doomed, RUNTIME_TEST_HEALTH, 3);

        // The click was raised before the destroy; the releases still come first, and nothing names the dead
        // instance but them.
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        CONJURE_CHECK_OK(rig.set_int(doomed, RUNTIME_TEST_HEALTH, 1));
        rig.runtime.publish(++rig.frameIndex);
        CONJURE_CHECK_OK(rig.runtime.destroy_instance(doomed));
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 3);
        CHECK(rig.records[0].released);
        CHECK(rig.records[0].instance == doomed);
        CHECK(rig.records[0].managedSlot == 2);
        CHECK(rig.records[0].event == RUNTIME_TEST_PAUSE_CLICKED);
        CHECK(rig.records[1].released);
        CHECK(rig.records[1].managedSlot == 3);
        CHECK(rig.records[1].payloadSize == 0);
        CHECK_FALSE(rig.records[2].released);
        CHECK(rig.records[2].instance == kept);
        CHECK(rig.records[2].managedSlot == 1);
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 0);
    }

    TEST_CASE("ui_runtime - clear_subscriptions keeps queued occurrences for the subscriptions made after it") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        const subscription_handle before = rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        CHECK(rig.click(RUNTIME_TEST_BUTTON));

        // The Game assembly reloads: no release is appended, and the subscription made again receives the click
        // once.
        rig.runtime.clear_subscriptions();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 9);
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].managedSlot == 9);
        CHECK_FALSE(rig.records[0].released);
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 0);
        CONJURE_CHECK_OK(rig.runtime.unsubscribe(before));
    }

    TEST_CASE("ui_runtime - clear_subscriptions drops the released deliveries not yet taken") {
        runtime_rig rig = {};
        const instance_handle doomed = rig.create();
        rig.subscribe(doomed, RUNTIME_TEST_PAUSE_CLICKED, 3);
        CONJURE_CHECK_OK(rig.runtime.destroy_instance(doomed));

        // The reload drops the managed table the release names, so a new subscription in slot 3 is never freed.
        rig.runtime.clear_subscriptions();
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 0);
    }

    TEST_CASE("ui_runtime - unsubscribing a subscription that is already gone succeeds and changes nothing") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        const subscription_handle ended = rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 2);
        CONJURE_CHECK_OK(rig.runtime.unsubscribe(ended));
        CONJURE_CHECK_OK(rig.runtime.unsubscribe(ended));
        CONJURE_CHECK_OK(rig.runtime.unsubscribe({}));
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].managedSlot == 2);

        // Subscriptions released with their instance or cleared at a reload end quietly too.
        const instance_handle other = rig.create();
        const subscription_handle released = rig.subscribe(other, RUNTIME_TEST_PAUSE_CLICKED, 3);
        CONJURE_CHECK_OK(rig.runtime.destroy_instance(other));
        CONJURE_CHECK_OK(rig.runtime.unsubscribe(released));
        CHECK(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CONJURE_CHECK_ERROR(rig.runtime.subscribe(subscription_desc{.instance = other}), ui_error::INSTANCE_NOT_ALIVE);
    }

    TEST_CASE("ui_runtime - subscribing to a member index past the contract fails with UNKNOWN_MEMBER") {
        runtime_rig rig = {};
        subscription_desc desc = {};
        desc.instance = rig.create();
        desc.event = 8;
        CONJURE_CHECK_ERROR(rig.runtime.subscribe(desc), ui_error::UNKNOWN_MEMBER);
        desc.event = NO_MEMBER;
        CONJURE_CHECK_ERROR(rig.runtime.subscribe(desc), ui_error::UNKNOWN_MEMBER);
    }

    TEST_CASE("ui_runtime - two registrations of one document keep independent subscriptions") {
        runtime_rig rig = {};
        const instance_handle first = rig.create_shown();
        const instance_handle second = rig.create();
        CONJURE_CHECK_OK(rig.runtime.register_instance(GAME_CONTEXT, "Hud", first));
        CONJURE_CHECK_OK(rig.runtime.register_instance(GAME_CONTEXT, "SecondHud", second));
        CHECK(rig.runtime.find_registered(GAME_CONTEXT, "SecondHud") == second);
        CHECK_FALSE(rig.runtime.find_registered(context_id::NONE, "Hud").is_valid());
        CONJURE_CHECK_ERROR(rig.runtime.register_instance(context_id::NONE, "Hud", first), ui_error::CONTEXT_NOT_FOUND);
        rig.subscribe(first, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(second, RUNTIME_TEST_PAUSE_CLICKED, 2);
        rig.subscribe(second, RUNTIME_TEST_HEALTH, 3);

        // The first is shown, so only its button clicks; only the second's Health changes.
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        CONJURE_CHECK_OK(rig.set_int(second, RUNTIME_TEST_HEALTH, 40));
        CONJURE_CHECK_OK(rig.set_int(first, RUNTIME_TEST_HEALTH, 30));
        rig.runtime.publish(++rig.frameIndex);
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 2);
        CHECK(rig.records[0].instance == first);
        CHECK(rig.records[0].managedSlot == 1);
        CHECK(rig.records[1].instance == second);
        CHECK(rig.records[1].managedSlot == 3);
        CHECK(rig.records[1].event == RUNTIME_TEST_HEALTH);
        CHECK(rig.records[1].method == change_method::SCRIPT);
    }

    TEST_CASE("ui_runtime - past the bound the oldest occurrences drop with one WARN in the frame") {
        conjure::testing::log_capture logs = {};
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(hud, RUNTIME_TEST_HEALTH, 2);

        // Health's Changed occurrence is the oldest and the clicks push it out; the newest, Health's again, stays.
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 50));
        rig.runtime.publish(++rig.frameIndex);
        for (u32 index = 0; index < MAX_QUEUED_OCCURRENCES + 1; ++index) {
            REQUIRE(rig.click(RUNTIME_TEST_BUTTON));
        }
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 60));
        rig.runtime.publish(++rig.frameIndex);
        // The test font lacks letters of the HUD's labels, which warns too, once for each letter.
        const auto dropWarnings = [&logs]() {
            const std::vector<std::string> warnings = logs.messages(core::log_level::WARN);
            return std::ranges::count_if(warnings, [](const std::string &warning) {
                return warning.find("occurrences were dropped") != std::string::npos;
            });
        };
        CHECK(dropWarnings() == 1);
        CHECK(logs.contains(core::log_level::WARN, "3 UI event occurrences were dropped"));
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == MAX_QUEUED_OCCURRENCES);
        CHECK(rig.records.front().event == RUNTIME_TEST_PAUSE_CLICKED);
        CHECK(rig.records.back().event == RUNTIME_TEST_HEALTH);
        const auto isHealth = [](const event_delivery &record) { return record.event == RUNTIME_TEST_HEALTH; };
        CHECK(std::count_if(rig.records.begin(), rig.records.end(), isHealth) == 1);
        rig.runtime.publish(++rig.frameIndex);
        CHECK(dropWarnings() == 1);
    }

    TEST_CASE("ui_runtime - destroy_all_instances ends everything and releases nothing") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        CONJURE_CHECK_OK(rig.runtime.show_screen(hud));
        rig.runtime.destroy_all_instances();
        CHECK_FALSE(rig.runtime.is_alive(hud));
        CHECK_FALSE(rig.runtime.active_screen(GAME_CONTEXT).is_valid());
        CHECK(rig.frame() == 0);
        CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());

        // The runtime is ready for the next Play.
        const instance_handle again = rig.create_shown();
        CHECK(rig.runtime.active_screen(GAME_CONTEXT) == again);
    }

    TEST_CASE("ui_runtime - a label whose font resolves to no family logs one ERROR and draws") {
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        runtime_rig rig = {};
        rig.fonts.resolves = false;
        rig.create_shown();
        rig.runtime.invalidate_content();
        rig.frame();
        rig.frame();
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, "ui.default_font"));
        CHECK(logs.contains(core::log_level::ERR, "ui.default_font in the project file"));
        CHECK_FALSE(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
    }

    TEST_CASE("ui_runtime - calls from a thread that does not own the runtime fail with WRONG_THREAD") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create();
        const subscription_handle subscription = rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        const u64 hash = rig.hud.contract_hash();
        std::atomic<u32> wrongThread = 0;
        {
            core::jobs::dedicated_thread helper("ui-runtime-test", [&](std::stop_token) {
                const auto count = [&wrongThread](bool wasRefused) {
                    if (wasRefused) {
                        ++wrongThread;
                    }
                };
                ui_runtime &runtime = rig.runtime;
                const auto refused = [](const auto &result) {
                    return conjure::testing::has_error(result, ui_error::WRONG_THREAD);
                };
                count(refused(runtime.create_instance(GAME_CONTEXT, rig.hud)));
                count(refused(runtime.set_value(hud, hash, RUNTIME_TEST_HEALTH, value_view::of_int(1))));
                count(refused(runtime.get_value(hud, hash, RUNTIME_TEST_HEALTH)));
                count(refused(runtime.subscribe(subscription_desc{.instance = hud})));
                count(refused(runtime.unsubscribe(subscription)));
                count(refused(runtime.show_screen(hud)));
                count(refused(runtime.destroy_instance(hud)));
                count(refused(runtime.create_context({})));
                count(refused(runtime.destroy_context(GAME_CONTEXT)));
                count(refused(runtime.set_element({}, element_property::VISIBLE, value_view::of_bool(true))));
                count(refused(runtime.get_element({}, element_property::VISIBLE)));
            });
            helper.join();
        }
        CHECK(wrongThread.load() == 11);
        CHECK(rig.runtime.is_alive(hud));
        CHECK(rig.runtime.game_context().dirty_instances().empty());
    }
}

TEST_SUITE("ui/exposed") {

    TEST_CASE("ui_exposed - a listed member is a slot of the store, by its index and by its element") {
        menu_rig rig = {};
        ui_runtime &runtime = rig.base.runtime;
        const u64 hash = rig.document.contract_hash();
        CHECK(rig.document.members().size() == RUNTIME_MENU_PRESSED);
        CHECK(rig.document.contract().events[0].index == RUNTIME_MENU_PRESSED);
        CHECK(rig.get("Title", element_property::LABEL_TEXT).as_string() == "x");
        CHECK(rig.quads(draw_material::COVERAGE_TEXT) == 3);        // "x" and the heading's "a0"

        const u64 published = runtime.counters().changesPublished;
        CONJURE_REQUIRE_OK(rig.set("Title", element_property::LABEL_TEXT, value_view::of_string("a0x")));
        CHECK(rig.get("Title", element_property::LABEL_TEXT).as_string() == "a0x");
        CHECK(runtime.get_value(rig.menu, hash, RUNTIME_MENU_TITLE_TEXT).value().as_string() == "a0x");
        CHECK(rig.quads(draw_material::COVERAGE_TEXT) == 3);
        rig.base.frame();
        CHECK(runtime.counters().changesPublished == published + 1);
        CHECK(rig.quads(draw_material::COVERAGE_TEXT) == 5);

        CONJURE_REQUIRE_OK(runtime.set_value(rig.menu, hash, RUNTIME_MENU_TITLE_TEXT, value_view::of_string("0")));
        CHECK(rig.get("Title", element_property::LABEL_TEXT).as_string() == "0");
        CONJURE_REQUIRE_OK(rig.set("Title", element_property::VISIBLE, value_view::of_bool(false)));
        rig.base.frame();
        CHECK(rig.quads(draw_material::COVERAGE_TEXT) == 2);
        CONJURE_CHECK_ERROR(
          rig.set("Title", element_property::VISIBLE, value_view::of_int(1)),
          ui_error::KIND_MISMATCH
        );
        CONJURE_CHECK_ERROR(
          rig.set("Title", element_property::LABEL_TEXT, value_view::of_string(std::string(MAX_STRING_BYTES + 1, 'x'))),
          core::error_code::INVALID_ARGUMENT
        );
    }

    TEST_CASE("ui_exposed - a disabled button takes no click, and its event keeps its own index") {
        menu_rig rig = {};
        ui_runtime &runtime = rig.base.runtime;
        rig.base.subscribe(rig.menu, RUNTIME_MENU_PRESSED, 1);
        CHECK(rig.base.click(RUNTIME_MENU_START));
        CHECK(rig.base.frame() == 1);
        CHECK(rig.base.records[0].event == RUNTIME_MENU_PRESSED);

        const u64 hash = rig.document.contract_hash();
        CONJURE_REQUIRE_OK(
          runtime.set_value(rig.menu, hash, RUNTIME_MENU_START_ENABLED, value_view::of_bool(false))
        );
        rig.base.frame();
        CHECK_FALSE(rig.base.click(RUNTIME_MENU_START));
        CHECK(rig.base.frame() == 0);
        // The events have no slot.
        CONJURE_CHECK_ERROR(
          runtime.set_value(rig.menu, hash, RUNTIME_MENU_PRESSED, value_view::of_bool(true)),
          ui_error::UNKNOWN_MEMBER
        );
    }

    TEST_CASE("ui_exposed - a property the contract does not list waits in the queue for step 4") {
        menu_rig rig = {};
        ui_runtime &runtime = rig.base.runtime;
        const u32 boxes = rig.quads(draw_material::SOLID);
        const u64 published = runtime.counters().changesPublished;
        CONJURE_REQUIRE_OK(rig.set("Start", element_property::VISIBLE, value_view::of_bool(true)));
        CONJURE_REQUIRE_OK(rig.set("Start", element_property::VISIBLE, value_view::of_bool(false)));
        CHECK_FALSE(rig.get("Start", element_property::VISIBLE).as_bool());
        CHECK(rig.quads(draw_material::SOLID) == boxes);
        CHECK(rig.base.click(RUNTIME_MENU_START));      // what is drawn is what takes the pointer
        rig.base.frame();
        CHECK(rig.quads(draw_material::SOLID) == boxes - 1);
        CHECK_FALSE(rig.base.click(RUNTIME_MENU_START));
        CHECK_FALSE(rig.get("Start", element_property::VISIBLE).as_bool());
        CHECK(runtime.counters().changesPublished == published);        // no member of the contract changed

        CONJURE_REQUIRE_OK(rig.set("Start", element_property::COLOUR, value_view::of_colour(math::vec4(0.5f))));
        CONJURE_REQUIRE_OK(rig.set("Start", element_property::VISIBLE, value_view::of_bool(true)));
        rig.base.frame();
        // The pointer still rests on the button, and a light one shows that with a border of four quads.
        CHECK(rig.quads(draw_material::SOLID) == boxes + 4);
        CHECK(rig.get("Start", element_property::COLOUR).as_colour() == math::vec4(0.5f));
        CONJURE_CHECK_ERROR(
          rig.set("Start", element_property::COLOUR, value_view::of_bool(true)),
          ui_error::KIND_MISMATCH
        );
    }

    TEST_CASE("ui_exposed - Game code reads a property that a binding writes, and cannot write it") {
        menu_rig rig = {};
        ui_runtime &runtime = rig.base.runtime;
        const u64 hash = rig.document.contract_hash();
        CHECK(rig.get("Bound", element_property::LABEL_TEXT).as_string() == "a0");
        const core::result<void> owned = rig.set("Bound", element_property::LABEL_TEXT, value_view::of_string("x"));
        CONJURE_CHECK_ERROR(owned, ui_error::BINDING_OWNED);
        CHECK(owned.get_error().message().find("Menu: a binding writes 'text' of 'Bound' from 'Heading'") !=
              std::string::npos);
        CONJURE_CHECK_ERROR(
          runtime.set_value(rig.menu, hash, RUNTIME_MENU_BOUND_TEXT, value_view::of_string("x")),
          ui_error::BINDING_OWNED
        );
        CONJURE_REQUIRE_OK(runtime.set_value(rig.menu, hash, RUNTIME_MENU_HEADING, value_view::of_string("0x")));
        rig.base.frame();
        CHECK(rig.get("Bound", element_property::LABEL_TEXT).as_string() == "0x");
        CHECK(runtime.get_value(rig.menu, hash, RUNTIME_MENU_BOUND_TEXT).value().as_string() == "0x");
        CONJURE_CHECK_OK(rig.set("Bound", element_property::VISIBLE, value_view::of_bool(false)));

        // A tool stages any member (5.2); the binding goes on writing the element.
        CONJURE_REQUIRE_OK(runtime.game_context().stage(
          rig.menu,
          RUNTIME_MENU_BOUND_TEXT,
          value_view::of_string("xx"),
          change_origin::EDITOR,
          {}
        ));
        rig.base.frame();
        CHECK(rig.get("Bound", element_property::LABEL_TEXT).as_string() == "0x");
    }

    TEST_CASE("ui_exposed - an element's member has no event to subscribe to") {
        menu_rig rig = {};
        const auto subscribe = [&rig](member_index event) {
            return rig.base.runtime.subscribe({.instance = rig.menu, .event = event, .managedGeneration = 1});
        };
        CONJURE_CHECK_ERROR(subscribe(RUNTIME_MENU_TITLE_TEXT), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(subscribe(RUNTIME_MENU_BOUND_TEXT), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_OK(subscribe(RUNTIME_MENU_HEADING));
        CONJURE_CHECK_OK(subscribe(RUNTIME_MENU_PRESSED));
    }

    TEST_CASE("ui_exposed - a select maps an enum's value, and the store takes none the enum lacks") {
        menu_rig rig = {};
        ui_runtime &runtime = rig.base.runtime;
        const u64 hash = rig.document.contract_hash();
        CHECK(rig.get("Bound", element_property::COLOUR).as_colour() == math::vec4(0.0f, 1.0f, 0.0f, 1.0f));
        CONJURE_REQUIRE_OK(runtime.set_value(rig.menu, hash, RUNTIME_MENU_LEVEL, value_view::of_enum(1)));
        rig.base.frame();
        CHECK(rig.get("Bound", element_property::COLOUR).as_colour() == math::vec4(1.0f, 0.0f, 0.0f, 1.0f));
        CONJURE_CHECK_ERROR(
          runtime.set_value(rig.menu, hash, RUNTIME_MENU_LEVEL, value_view::of_enum(2)),
          core::error_code::INVALID_ARGUMENT
        );
    }

    TEST_CASE("ui_exposed - a write to a dead, unknown or unexposed element fails and says why") {
        menu_rig rig = {};
        ui_runtime &runtime = rig.base.runtime;
        const auto write = [&runtime](element_handle element, element_property property) {
            return runtime.set_element(element, property, value_view::of_bool(true));
        };
        const element_handle start = rig.find("Start");
        const element_handle image = {rig.menu, core::slot_key{4, 1}.to_u64()};
        CONJURE_CHECK_ERROR(write(image, element_property::VISIBLE), ui_error::NOT_EXPOSED);
        CONJURE_CHECK_ERROR(runtime.get_element(image, element_property::VISIBLE), ui_error::NOT_EXPOSED);
        CONJURE_CHECK_ERROR(write(start, element_property::LABEL_TEXT), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(write(start, element_property::VALUE), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(write(rig.find("Rows"), element_property::COLOUR), ui_error::UNKNOWN_MEMBER);
        const element_handle never = {rig.menu, core::slot_key{2, 2}.to_u64()};
        CONJURE_CHECK_ERROR(write(never, element_property::VISIBLE), ui_error::ELEMENT_NOT_ALIVE);
        CONJURE_CHECK_ERROR(write({rig.menu, 0}, element_property::VISIBLE), ui_error::ELEMENT_NOT_ALIVE);

        CONJURE_REQUIRE_OK(write(start, element_property::VISIBLE));
        CONJURE_REQUIRE_OK(runtime.destroy_instance(rig.menu));
        CONJURE_CHECK_ERROR(write(start, element_property::VISIBLE), ui_error::INSTANCE_NOT_ALIVE);
        CONJURE_CHECK_ERROR(runtime.get_element(start, element_property::VISIBLE), ui_error::INSTANCE_NOT_ALIVE);
        rig.base.frame();       // the write that waited went with its instance
        const instance_handle next = rig.create();
        CHECK(next.slot() == rig.menu.slot());
        CONJURE_CHECK_ERROR(write(start, element_property::VISIBLE), ui_error::INSTANCE_NOT_ALIVE);
    }

    TEST_CASE("ui_exposed - the finders tell an unexposed name from one that nothing has") {
        menu_rig rig = {};
        const ui_runtime &runtime = rig.base.runtime;
        const auto element = [&](std::string_view path) { return runtime.find_element(rig.menu, path).status; };
        const auto param = [&](std::string_view name) { return runtime.find_param(rig.menu, name).status; };
        CHECK(element("Title") == lookup_status::OK);
        CHECK(element("N5") == lookup_status::NOT_EXPOSED);
        CHECK(element("N2") == lookup_status::NOT_EXPOSED);     // the title's node; the contract gives it its name
        CHECK(element("Score") == lookup_status::KIND_MISMATCH);
        CHECK(element("Pressed") == lookup_status::KIND_MISMATCH);
        CHECK(element("title") == lookup_status::NOT_FOUND);
        CHECK(element("") == lookup_status::NOT_FOUND);
        CHECK(element("Title/Score") == lookup_status::NOT_FOUND);
        CHECK(element("N5/Score") == lookup_status::NOT_EXPOSED);
        CHECK(param("Title") == lookup_status::KIND_MISMATCH);
        CHECK(param("Pressed") == lookup_status::KIND_MISMATCH);
        CHECK(param("N5") == lookup_status::NOT_EXPOSED);
        CHECK(param("Missing") == lookup_status::NOT_FOUND);

        const param_lookup level = runtime.find_param(rig.menu, "Level");
        CHECK(level.status == lookup_status::OK);
        CHECK(level.kind == value_kind::ENUM);
        CHECK(level.direction == member_direction::SHARED);
        CHECK(level.member == RUNTIME_MENU_LEVEL);
        CHECK(level.typeHash != 0);
        CHECK(runtime.find_param(rig.menu, "Heading").typeHash == 0);
        CHECK(runtime.find_element(rig.menu, "Title").type == element_type::LABEL);
        CHECK(runtime.find_element(rig.menu, "Start").type == element_type::BUTTON);
        CHECK(runtime.find_element(rig.menu, "Rows").type == element_type::CONTAINER);

        std::array<element_handle, 2> found = {};
        CHECK(runtime.find_elements(rig.menu, "Start", found) == 1);
        CHECK(found[0] == rig.find("Start"));
        CHECK_FALSE(found[1].is_valid());
        CHECK(runtime.find_elements(rig.menu, "Start", {}) == 1);
        CHECK(runtime.find_elements(rig.menu, "N5", found) == 0);

        CONJURE_REQUIRE_OK(rig.base.runtime.destroy_instance(rig.menu));
        CHECK(element("Title") == lookup_status::INSTANCE_NOT_ALIVE);
        CHECK(param("Level") == lookup_status::INSTANCE_NOT_ALIVE);
    }

    TEST_CASE("ui_exposed - find_instances gives a context's instances of one contract") {
        menu_rig rig = {};
        const ui_runtime &runtime = rig.base.runtime;
        const u64 hash = rig.document.contract_hash();
        const instance_handle hud = rig.base.create();
        const instance_handle second = rig.create();
        const context_id other = rig.base.add_context(runtime_test_half(1));
        const instance_handle elsewhere = rig.base.runtime.create_instance(other, rig.document).value();

        std::array<instance_handle, 3> found = {};
        CHECK(runtime.find_instances(GAME_CONTEXT, hash, found) == 2);
        CHECK(found[0] == rig.menu);
        CHECK(found[1] == second);
        CHECK_FALSE(found[2].is_valid());
        CHECK(runtime.find_instances(GAME_CONTEXT, rig.base.hud.contract_hash(), found) == 1);
        CHECK(found[0] == hud);
        CHECK(runtime.find_instances(other, hash, found) == 1);
        CHECK(found[0] == elsewhere);
        CHECK(runtime.find_instances(GAME_CONTEXT, hash ^ 1u, found) == 0);
        CHECK(runtime.find_instances(static_cast<context_id>(40), hash, found) == 0);

        std::array<instance_handle, 1> first = {};
        CHECK(runtime.find_instances(GAME_CONTEXT, hash, first) == 2);
        CHECK(first[0] == rig.menu);
        CONJURE_REQUIRE_OK(rig.base.runtime.destroy_instance(rig.menu));
        CHECK(runtime.find_instances(GAME_CONTEXT, hash, first) == 1);
        CHECK(first[0] == second);
    }

    TEST_CASE("ui_exposed - a base's facade works on a widget that extends it, by the base's own indices") {
        constexpr std::string_view BASE = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"nextNodeId": 3, "nextMemberId": 5, "contract": {"name": "Row",
"properties": [{"id": 1, "name": "Count", "kind": "INT", "default": 3}], "events": [{"id": 2, "name": "Pressed"}],
"elements": [{"id": 3, "name": "Go", "node": 2, "members": ["visible"]}]},
"root": {"id": 1, "type": "panel", "children": [{"id": 2, "type": "button", "name": "Go",
"layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 100}},
"y": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 100}}}}]},
"routes": [{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Pressed"}]}]})";
        constexpr std::string_view DERIVED = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"extends": "assets://ui/row.ui.json", "nextNodeId": 2, "nextMemberId": 5, "contract": {"name": "SliderRow",
"properties": [{"id": 1, "name": "Value", "kind": "INT", "default": 8}], "events": [{"id": 2, "name": "Changed"}],
"elements": [{"id": 3, "name": "Row", "node": "^1", "members": ["visible"]}]}})";
        runtime_rig rig = {};
        const auto load = [&rig](std::string_view name, std::string_view text) {
            const assets::imported_asset cooked = rig.documents.cook(name, text);
            core::result<ui_document> loaded = rig.documents.load<ui_document>(cooked.payload);
            CONJURE_REQUIRE_OK(loaded);
            return std::move(loaded).value();
        };
        const ui_document base = load("row.ui.json", BASE);
        rig.documents.paths.emplace_back("assets://ui/row.ui.json", core::uuid(0x1002, 1));
        const ui_document derived = load("slider_row.ui.json", DERIVED);
        const u64 hash = base.contract_hash();
        const instance_handle row = rig.runtime.create_instance(GAME_CONTEXT, base).value();
        const instance_handle slider = rig.runtime.create_instance(GAME_CONTEXT, derived).value();
        CHECK(rig.runtime.matches(slider, hash).value());
        CHECK(rig.runtime.matches(slider, derived.contract_hash()).value());
        CHECK_FALSE(rig.runtime.matches(row, derived.contract_hash()).value());
        std::array<instance_handle, 3> found = {};
        CHECK(rig.runtime.find_instances(GAME_CONTEXT, hash, found) == 2);
        CHECK(found[0] == row);
        CHECK(found[1] == slider);
        CHECK(rig.runtime.find_instances(GAME_CONTEXT, derived.contract_hash(), found) == 1);

        // The base counts Count, Go.visible, Pressed; the document Count, Value, Go.visible, Row.visible, Pressed.
        CHECK(rig.runtime.get_value(slider, hash, 0).value().as_int() == 3);
        CHECK(rig.runtime.get_value(slider, hash, 1).value().as_bool());
        CONJURE_CHECK_OK(rig.runtime.set_value(slider, hash, 1, value_view::of_bool(false)));
        CHECK_FALSE(rig.runtime.get_value(slider, derived.contract_hash(), 2).value().as_bool());
        CHECK(rig.runtime.get_value(slider, derived.contract_hash(), 3).value().as_bool());
        CHECK(rig.runtime.get_value(slider, derived.contract_hash(), 1).value().as_int() == 8);
        CONJURE_CHECK_ERROR(rig.runtime.get_value(slider, hash, 3), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(rig.runtime.get_value(row, derived.contract_hash(), 0), ui_error::CONTRACT_MISMATCH);
        CONJURE_CHECK_OK(rig.runtime.set_value(slider, hash, 1, value_view::of_bool(true)));

        // A delivery names the event as its subscriber does.
        subscription_desc desc = {.instance = slider, .event = 2, .contractHash = hash};
        desc.managedSlot = 1;
        const core::result<subscription_handle> first = rig.runtime.subscribe(desc);
        CONJURE_REQUIRE_OK(first);
        desc.event = 1;     // Go.visible, no event
        CONJURE_CHECK_ERROR(rig.runtime.subscribe(desc), ui_error::UNKNOWN_MEMBER);
        desc.contractHash = hash ^ 1u;
        CONJURE_CHECK_ERROR(rig.runtime.subscribe(desc), ui_error::CONTRACT_MISMATCH);
        desc.event = 4;
        desc.contractHash = 0;
        CONJURE_REQUIRE_OK(rig.runtime.subscribe(desc));
        CONJURE_REQUIRE_OK(rig.runtime.show_screen(slider));
        rig.frame();
        rig.click({50.0f, 50.0f});
        REQUIRE(rig.frame() == 2);
        CHECK(rig.records[0].event == 2);
        CHECK(rig.records[1].event == 4);
        CONJURE_REQUIRE_OK(rig.runtime.unsubscribe(first.value()));
        rig.click({50.0f, 50.0f});
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records[0].event == 4);
    }

    TEST_CASE("ui_exposed - the element write queue keeps the last write of each property, up to its bound") {
        using ui::detail::element_member;
        ui::detail::element_write_queue queue(MAX_ELEMENT_WRITES + 1);
        for (u32 node = 0; node < MAX_ELEMENT_WRITES; ++node) {
            CONJURE_REQUIRE_OK(queue.put(static_cast<u16>(node), element_member::VISIBLE, value_view::of_bool(true)));
        }
        CONJURE_CHECK_ERROR(
          queue.put(static_cast<u16>(MAX_ELEMENT_WRITES), element_member::VISIBLE, value_view::of_bool(true)),
          ui_error::QUEUE_FULL
        );
        CONJURE_CHECK_OK(queue.put(7, element_member::VISIBLE, value_view::of_bool(false)));
        CHECK_FALSE(queue.find(7, element_member::VISIBLE)->as_bool());
        CHECK(queue.find(8, element_member::VISIBLE)->as_bool());
        CHECK_FALSE(queue.find(7, element_member::ENABLED).has_value());

        // A text read from the queue stays where it is while the queue grows, and may be written to it.
        ui::detail::element_write_queue texts(40);
        CONJURE_REQUIRE_OK(texts.put(0, element_member::LABEL_TEXT, value_view::of_string("a0")));
        const value_view first = texts.find(0, element_member::LABEL_TEXT).value();
        for (u16 node = 1; node < 40; ++node) {
            const value_view before = texts.find(static_cast<u16>(node - 1), element_member::LABEL_TEXT).value();
            CONJURE_REQUIRE_OK(texts.put(node, element_member::LABEL_TEXT, before));
        }
        CHECK(texts.find(39, element_member::LABEL_TEXT)->as_string() == "a0");
        CHECK(first.as_string() == "a0");
        CHECK(first.bytes().data() == texts.find(0, element_member::LABEL_TEXT)->bytes().data());

        // Once applied, nothing waits and every place is free again.
        paint_rig drawn = {};
        ui::detail::element_tree &tree = drawn.show(screen_json(fixed_node(2, "label", {}, R"("text": "x")")));
        ui::detail::element_write_queue writes(2);
        for (const std::string_view text : {std::string_view("a"), std::string_view("a0")}) {
            CONJURE_REQUIRE_OK(writes.put(1, element_member::LABEL_TEXT, value_view::of_string(text)));
            writes.apply(tree);
            CHECK(tree.elements()[1].text == text);
            CHECK_FALSE(writes.find(1, element_member::LABEL_TEXT).has_value());
        }
    }

    TEST_CASE("ui_exposed - a steady frame that writes elements allocates nothing") {
        menu_rig rig = {};
        const element_handle title = rig.find("Title");
        const element_handle start = rig.find("Start");
        const auto write = [&rig, title, start](bool odd) {
            ui_runtime &runtime = rig.base.runtime;
            const value_view text = value_view::of_string(odd ? "a0x" : "x0a");
            const value_view colour = value_view::of_colour(math::vec4(odd ? 0.25f : 0.75f));
            CHECK(runtime.set_element(title, element_property::LABEL_TEXT, text).has_value());
            CHECK(runtime.set_element(start, element_property::COLOUR, colour).has_value());
            CHECK(runtime.find_element(rig.menu, "Start").status == lookup_status::OK);
            rig.base.frame();
        };
        for (u32 frame = 0; frame < 6; ++frame) {
            write(frame % 2 == 0);
        }
        CONJURE_CHECK_NO_ALLOCATIONS(write(true));
        CONJURE_CHECK_NO_ALLOCATIONS(write(false));
    }
}

TEST_SUITE("ui/push") {

    TEST_CASE("ui_push - an idle frame evaluates nothing") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(hud, RUNTIME_TEST_HEALTH, 2);
        rig.frame();
        const runtime_counters settled = rig.runtime.counters();
        CHECK(settled.bindingsEvaluated == 4);              // the first step 4 evaluated each binding once
        for (u32 frame = 0; frame < 100; ++frame) {
            CHECK(rig.frame() == 0);
        }
        const runtime_counters idle = rig.runtime.counters();
        CHECK(idle.instancesPublished == settled.instancesPublished);
        CHECK(idle.changesPublished == settled.changesPublished);
        CHECK(idle.bindingsEvaluated == settled.bindingsEvaluated);
        CHECK(idle.occurrencesQueued == settled.occurrencesQueued);
        CHECK(idle.layoutsRun == settled.layoutsRun);
        CHECK(idle.paintsRun == settled.paintsRun);
        CHECK(idle.managerOperations == settled.managerOperations);
    }

    TEST_CASE("ui_push - one write evaluates exactly its dependents") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_HEALTH, 2);
        rig.frame();

        // Health feeds the label's text and the bar's ratio: two bindings, one Changed occurrence for its
        // subscriber, and the label grows, so the tree is laid out and painted once.
        const runtime_counters before = rig.runtime.counters();
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 50));
        rig.frame();
        const runtime_counters after = rig.runtime.counters();
        CHECK(after.instancesPublished == before.instancesPublished + 1);
        CHECK(after.changesPublished == before.changesPublished + 1);
        CHECK(after.bindingsEvaluated == before.bindingsEvaluated + 2);
        CHECK(after.occurrencesQueued == before.occurrencesQueued + 1);
        CHECK(after.layoutsRun == before.layoutsRun + 1);
        CHECK(after.paintsRun == before.paintsRun + 1);
        REQUIRE(rig.runtime.take_events(rig.records, rig.payload) == 1);
        CHECK(rig.records[0].event == RUNTIME_TEST_HEALTH);
        CHECK(rig.records[0].method == change_method::SCRIPT);

        // MaxHealth feeds only the ratio, which no one subscribed to; ShowHint feeds the hint and the root's tint.
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_MAX_HEALTH, 200));
        rig.frame();
        CHECK(rig.runtime.counters().bindingsEvaluated == after.bindingsEvaluated + 1);
        CHECK(rig.runtime.counters().occurrencesQueued == after.occurrencesQueued);
        CONJURE_CHECK_OK(
          rig.runtime.set_value(hud, rig.hud.contract_hash(), RUNTIME_TEST_SHOW_HINT, value_view::of_bool(true))
        );
        rig.frame();
        CHECK(rig.runtime.counters().bindingsEvaluated == after.bindingsEvaluated + 3);
    }

    TEST_CASE("ui_push - the health bar is as long as Health over MaxHealth, and lays out only when that changes") {
        runtime_rig rig = {};
        rig.images.known = {{BAR_ID, {.width = 8, .height = 8}}};
        const instance_handle hud = rig.create_shown();
        // The bar: 16 in from both ends of what its bound end leaves of 1920.
        const auto bar = [&rig]() {
            const draw_data &drawn = *rig.runtime.draw_data_of(GAME_CONTEXT);
            for (const draw_command &command : drawn.commands) {
                if (command.material == draw_material::IMAGE && command.texture == BAR_ID) {
                    const u32 first = drawn.indices[command.firstIndex];
                    return math::vec2(drawn.vertices[first].position.x, drawn.vertices[first + 2].position.x);
                }
            }
            return math::vec2(0.0f);
        };
        CHECK(bar() == math::vec2(16.0f, 1904.0f));
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 50));
        rig.frame();
        CHECK(bar() == math::vec2(16.0f, 944.0f));
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_MAX_HEALTH, 200));
        rig.frame();
        CHECK(bar() == math::vec2(16.0f, 464.0f));
        const u64 layouts = rig.runtime.counters().layoutsRun;
        rig.frame();
        rig.frame();
        CHECK(rig.runtime.counters().layoutsRun == layouts);
        // Without health the bar is empty and draws nothing.
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 0));
        rig.frame();
        CHECK(bar() == math::vec2(0.0f));
    }

    TEST_CASE("ui_push - an equal write publishes nothing") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_HEALTH, 2);
        rig.frame();
        const runtime_counters before = rig.runtime.counters();
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 7));
        CONJURE_CHECK_OK(rig.set_int(hud, RUNTIME_TEST_HEALTH, 100));      // back to the published value
        rig.frame();
        CHECK(rig.frame() == 0);
        const runtime_counters after = rig.runtime.counters();
        CHECK(after.changesPublished == before.changesPublished);
        CHECK(after.bindingsEvaluated == before.bindingsEvaluated);
        CHECK(after.occurrencesQueued == before.occurrencesQueued);
        CHECK(after.paintsRun == before.paintsRun);
    }

    TEST_CASE("ui_push - a steady frame allocates nothing") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        rig.subscribe(hud, RUNTIME_TEST_SHOW_HINT, 2);
        const auto toggle = [&rig, hud](bool shown) {
            CHECK(rig.runtime
                    .set_value(hud, rig.hud.contract_hash(), RUNTIME_TEST_SHOW_HINT, value_view::of_bool(shown))
                    .has_value());
            CHECK(rig.runtime.set_value(hud, rig.hud.contract_hash(), RUNTIME_TEST_HEALTH, value_view::of_int(100))
                    .has_value());
            rig.frame();
        };
        for (u32 frame = 0; frame < 4; ++frame) {
            toggle(frame % 2 == 0);
        }
        // A frame that shows the hint (two bindings, a Changed occurrence, a repaint of cached glyphs) and writes an
        // equal Health, and an idle frame.
        CONJURE_CHECK_NO_ALLOCATIONS(toggle(true));
        CONJURE_CHECK_NO_ALLOCATIONS(rig.frame());
    }
}

TEST_SUITE("ui/boundary") {

    TEST_CASE("ui_boundary - a click changes no value and only raises its declared event") {
        runtime_rig rig = {};
        const instance_handle hud = rig.create_shown();
        rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
        const usize properties = rig.hud.program()->contract.properties.size();
        const runtime_counters before = rig.runtime.counters();

        CHECK(rig.click(RUNTIME_TEST_BUTTON));
        CHECK(rig.runtime.game_context().dirty_instances().empty());
        CHECK(rig.runtime.counters().occurrencesQueued == before.occurrencesQueued + 1);
        CHECK(rig.frame() == 1);
        CHECK(rig.records[0].event == RUNTIME_TEST_PAUSE_CLICKED);
        const runtime_counters after = rig.runtime.counters();
        CHECK(after.changesPublished == before.changesPublished);
        CHECK(after.bindingsEvaluated == before.bindingsEvaluated);
        CHECK(after.managerOperations == before.managerOperations);
        CHECK(rig.runtime.active_screen(GAME_CONTEXT) == hud);
        const instance_handle untouched = rig.create();
        for (member_index member = 0; member < properties; ++member) {
            CAPTURE(member);
            CHECK(values_equal(
              rig.runtime.get_value(hud, rig.hud.contract_hash(), member).value(),
              rig.runtime.get_value(untouched, rig.hud.contract_hash(), member).value()
            ));
        }
    }
}

namespace {

    // Two side-by-side stops, with the second chosen first. Indices 0 and 1 are properties, 2 and 3 are events.
    [[nodiscard]] instance_handle focus_menu(runtime_rig &rig, context_id context = GAME_CONTEXT) {
        std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"defaultFocus":3,"nextNodeId":4,"nextMemberId":5,"contract":{"name":"Menu","properties":[
{"id":1,"name":"Shown","kind":"BOOL","default":true},{"id":2,"name":"Active","kind":"BOOL","default":true}],
"events":[{"id":3,"name":"First"},{"id":4,"name":"Second"}]},
"root":{"id":1,"type":"panel","children":[)";
        source += fixed_node(2, "button", {40.0f, 40.0f, 100.0f, 60.0f}, R"("nav":{"down":3})");
        source += ", " + fixed_node(3, "button", {160.0f, 40.0f, 100.0f, 60.0f}, R"("nav":{"up":2})");
        source += R"(]},"bindings":[{"node":3,"prop":"visible","source":"Shown"},
{"node":2,"prop":"enabled","source":"Active"}],"routes":[
{"node":2,"on":"clicked","do":[{"do":"emit","event":"First"}]},
{"node":3,"on":"clicked","do":[{"do":"emit","event":"Second"}]}]})";
        const auto cooked = rig.documents.cook("focus.ui.json", source);
        const auto document = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(document);
        rig.hud = document.value();
        const instance_handle menu = rig.create_shown(context);
        rig.subscribe(menu, 2, 2);
        rig.subscribe(menu, 3, 3);
        return menu;
    }

    using key = platform::key;
    using pad = platform::gamepad_button;
    using edge = platform::button_action;

    bool menu_key(runtime_rig &rig, key code, edge action = edge::PRESS) {
        return rig.runtime.route_event(platform::key_event{.keyCode = code, .action = action});
    }

    bool menu_pad(runtime_rig &rig, u8 player, pad button, edge action = edge::PRESS) {
        return rig.runtime.route_event(platform::gamepad_button_event{player, button, action});
    }

    void check_stop(runtime_rig &rig, member_index expected, u8 player = 0) {
        CHECK(menu_pad(rig, player, pad::A));
        CHECK_FALSE(menu_pad(rig, player, pad::A, edge::RELEASE));
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records.front().event == expected);
        CHECK(rig.records.front().player == player);
    }
}

TEST_SUITE("ui/navigation") {
    TEST_CASE("navigation - each pad keeps its stop and a click moves only player zero") {
        runtime_rig rig = {};
        (void) focus_menu(rig);
        CHECK(rig.runtime.captures_navigation());
        check_stop(rig, 3);
        CHECK(menu_pad(rig, 1, pad::DPAD_LEFT));
        CHECK_FALSE(menu_pad(rig, 1, pad::DPAD_LEFT, edge::RELEASE));
        check_stop(rig, 2, 1);
        check_stop(rig, 3);
        CHECK(menu_key(rig, key::UP));
        check_stop(rig, 2);
        CHECK(menu_key(rig, key::TAB));
        check_stop(rig, 3);
        CHECK(rig.click({60.0f, 50.0f}));
        REQUIRE(rig.frame() == 1);
        CHECK_FALSE(rig.runtime.route_event(pointer_at(175.0f, 60.0f)));
        check_stop(rig, 2);
        CHECK_FALSE(menu_key(rig, key::F));
    }

    TEST_CASE("navigation - losing a stop cancels confirm and repairs focus when a stop returns") {
        runtime_rig rig = {};
        const instance_handle menu = focus_menu(rig);
        const auto stage = [&](member_index member, bool value) {
            const value_view set = value_view::of_bool(value);
            const auto written = rig.runtime.set_value(menu, rig.hud.contract_hash(), member, set);
            CONJURE_REQUIRE_OK(written);
            CHECK(rig.frame() == 0);
        };
        CHECK(menu_key(rig, key::ENTER));
        stage(0, false);
        CHECK_FALSE(menu_key(rig, key::ENTER, edge::RELEASE));
        check_stop(rig, 2);
        stage(1, false);
        CHECK(menu_key(rig, key::SPACE));
        CHECK_FALSE(menu_key(rig, key::SPACE, edge::RELEASE));
        stage(0, true);
        check_stop(rig, 3);
    }

    TEST_CASE("navigation - stick repeat observes hysteresis and only the owning pad") {
        runtime_rig rig = {};
        (void) focus_menu(rig, rig.add_context(runtime_test_half(1)));
        CHECK_FALSE(menu_pad(rig, 0, pad::A));
        const auto stick = [&](f32 x) {
            CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{1, platform::gamepad_axis::LEFT_X, x}));
        };
        stick(-0.49f);
        check_stop(rig, 3, 1);
        stick(-0.55f);
        check_stop(rig, 2, 1);
        stick(-0.40f);
        CHECK(menu_pad(rig, 1, pad::RIGHT_BUMPER));
        CHECK_FALSE(menu_pad(rig, 1, pad::RIGHT_BUMPER, edge::RELEASE));
        rig.runtime.route_tick(0.39f);
        check_stop(rig, 3, 1);
        rig.runtime.route_tick(0.02f);
        check_stop(rig, 2, 1);
        stick(-0.30f);
        CHECK(menu_pad(rig, 1, pad::RIGHT_BUMPER));
        rig.runtime.route_tick(0.5f);
        check_stop(rig, 3, 1);
    }
}

TEST_CASE("navigation - a trapped stack wraps and an explicit null direction stops") {
    runtime_rig rig = {};
    const std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":6,"nextMemberId":4,"contract":{"name":"Scope","events":[
{"id":1,"name":"First"},{"id":2,"name":"Second"},{"id":3,"name":"Outside"}]},
"root":{"id":1,"type":"panel","children":[{"id":2,"type":"stack","axis":"ROW","wrap":true,
"focusScope":{"trap":true,"default":3},"children":[
{"id":3,"type":"button","layout":{"x":{"size":{"mode":"FIXED","value":100}}},"nav":{"right":null}},
{"id":4,"type":"button","layout":{"x":{"size":{"mode":"FIXED","value":100}}}}]},
{"id":5,"type":"button","focusable":false}]},
"routes":[{"node":3,"on":"clicked","do":[{"do":"emit","event":"First"}]},
{"node":4,"on":"clicked","do":[{"do":"emit","event":"Second"}]},
{"node":5,"on":"clicked","do":[{"do":"emit","event":"Outside"}]}]})";
    const auto cooked = rig.documents.cook("scope.ui.json", source);
    const auto document = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(document);
    rig.hud = document.value();
    const auto menu = rig.create_shown();
    rig.subscribe(menu, 0, 1);
    rig.subscribe(menu, 1, 2);
    rig.subscribe(menu, 2, 3);
    check_stop(rig, 0);
    CHECK(menu_key(rig, key::RIGHT));
    check_stop(rig, 0);
    CHECK(menu_key(rig, key::LEFT));
    check_stop(rig, 1);
    CHECK(menu_key(rig, key::TAB));
    check_stop(rig, 0);
    CHECK(rig.click({25.0f, 20.0f}));
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records[0].event == 2);
    check_stop(rig, 0);
}

TEST_CASE("navigation - disconnect and focus loss cancel pad and keyboard confirmation") {
    runtime_rig rig = {};
    (void) focus_menu(rig);
    CHECK(menu_pad(rig, 1, pad::A));
    CHECK(menu_key(rig, key::SPACE));
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_connection_event{1, false}));
    CHECK_FALSE(menu_pad(rig, 1, pad::A, edge::RELEASE));
    CHECK(rig.frame() == 0);
    CHECK_FALSE(menu_key(rig, key::SPACE, edge::RELEASE));
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records[0].player == 0);
    CHECK(menu_key(rig, key::ENTER));
    CHECK_FALSE(rig.runtime.route_event(platform::focus_event{.focused = false}));
    CHECK_FALSE(menu_key(rig, key::ENTER, edge::RELEASE));
    CHECK(rig.frame() == 0);
}

namespace {
    instance_handle make_modal(runtime_rig &rig, bool backend = false, bool blocks = true) {
        std::string source = R"({"format":"conjure.ui","version":1,"kind":"MODAL","nextNodeId":2,
"nextMemberId":2,"contract":{"name":"Options","events":[{"id":1,"name":"Dismiss"}]},
"root":{"id":1,"type":"panel"},)";
        if (!blocks) {
            source += R"("blocksInput":false,)";
        }
        source += backend ? R"("back":{"emit":"Dismiss"}})" : R"("closeOnBack":true})";
        const auto cooked = rig.documents.cook("options.ui.json", source);
        const auto document = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(document);
        rig.hud = document.value();
        return rig.create();
    }
}

TEST_CASE("ui_runtime - only a screen can open at startup and it cannot replace pending work") {
    runtime_rig rig = {};
    const auto screen = rig.create();
    const auto modal = make_modal(rig);
    CONJURE_CHECK_ERROR(rig.runtime.show_start_screen(modal), ui_error::WRONG_PRESENTATION);
    constexpr std::string_view source = R"({"format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,
      "nextMemberId":1,"contract":{"name":"Badge"},"root":{"id":1,"type":"panel"}})";
    const auto cooked = rig.documents.cook("badge.ui.json", source);
    const auto document = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(document);
    rig.hud = document.value();
    const auto widget = rig.create();
    CONJURE_CHECK_ERROR(rig.runtime.show_start_screen(widget), ui_error::WRONG_PRESENTATION);
    CONJURE_REQUIRE_OK(rig.runtime.show_screen(screen));
    CONJURE_CHECK_ERROR(rig.runtime.show_start_screen(screen), ui_error::WRONG_PRESENTATION);
    CHECK_FALSE(rig.runtime.active_screen(GAME_CONTEXT).is_valid());
    rig.frame();
    CHECK(rig.runtime.active_screen(GAME_CONTEXT) == screen);
}

TEST_CASE("menus - a second surface paints the same focus ring and modal stack") {
    runtime_rig rig = {};
    (void) focus_menu(rig);
    REQUIRE(menu_key(rig, key::LEFT));
    rig.frame();
    const auto check = [&]() {
        const draw_data &live = *rig.runtime.draw_data_of(GAME_CONTEXT);
        const auto copy = rig.runtime.paint_surface(GAME_CONTEXT, runtime_test_surface());
        REQUIRE(copy.has_value());
        check_surface_vertices(copy->data, live);
        return live.vertices.size();
    };
    const usize before = check();
    REQUIRE(before > 0);

    // Give the modal its own focus stop as well as a visible background. The ring moves to this layer.
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"MODAL","nextNodeId":3,
      "nextMemberId":2,"contract":{"name":"Options","events":[{"id":1,"name":"Dismiss"}]},
      "closeOnBack":true,"defaultFocus":2,"root":{"id":1,"type":"panel","colour":[0,0,1,0.5],"children":[)";
    source += fixed_node(2, "button", {400.0f, 200.0f, 90.0f, 40.0f});
    source += "]}}";
    const auto cooked = rig.documents.cook("visible.ui.json", source);
    const auto document = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(document);
    rig.hud = document.value();
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(rig.create()));
    rig.frame();
    CHECK(check() > before);
}

TEST_CASE("menus - a projected pop cannot dismiss the opener and Back restores the previous stop") {
    runtime_rig rig = {};
    const auto base = focus_menu(rig);
    CHECK(menu_key(rig, key::LEFT));
    const auto pause = make_modal(rig, true);
    rig.subscribe(pause, 0, 1);
    const auto settings = make_modal(rig);
    CONJURE_CHECK_ERROR(rig.runtime.push_modal(base), ui_error::WRONG_PRESENTATION);
    CONJURE_CHECK_ERROR(rig.runtime.show_screen(pause), ui_error::WRONG_PRESENTATION);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(pause));
    CONJURE_CHECK_ERROR(rig.runtime.push_modal(pause), ui_error::ALREADY_PRESENTED);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(settings));
    CHECK_FALSE(rig.runtime.top_modal(GAME_CONTEXT).is_valid());
    rig.frame();
    CHECK(rig.runtime.top_modal(GAME_CONTEXT) == settings);
    CHECK(rig.runtime.active_screen(GAME_CONTEXT) == base);
    CHECK(menu_key(rig, key::ESCAPE));
    CHECK(menu_key(rig, key::ESCAPE, edge::REPEAT));
    CHECK_FALSE(rig.runtime.pop_modal(settings).value());
    CHECK(rig.frame() == 0);
    CHECK(rig.runtime.top_modal(GAME_CONTEXT) == pause);
    CHECK(menu_key(rig, key::ESCAPE, edge::REPEAT));
    CHECK_FALSE(menu_key(rig, key::ESCAPE, edge::RELEASE));
    CHECK(rig.frame() == 0);
    CHECK(menu_pad(rig, 1, pad::B));
    CHECK(menu_pad(rig, 1, pad::B));
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records[0].instance == pause);
    CHECK(rig.records[0].player == 1);
    CHECK(rig.runtime.top_modal(GAME_CONTEXT) == pause);
    CHECK(rig.runtime.pop_modal(pause).value());
    CHECK_FALSE(rig.runtime.pop_modal(pause).value());
    rig.frame();
    CHECK_FALSE(rig.runtime.top_modal(GAME_CONTEXT).is_valid());
    CHECK_FALSE(menu_pad(rig, 1, pad::B, edge::RELEASE));
    check_stop(rig, 2);
    CHECK_FALSE(menu_key(rig, key::ESCAPE));
}

TEST_CASE("menus - a nonblocking modal passes pointer hits only and hiding a parent closes descendants") {
    runtime_rig rig = {};
    const auto base = rig.create_shown();
    rig.subscribe(base, RUNTIME_TEST_PAUSE_CLICKED, 1);
    const auto options = make_modal(rig, false, false);
    const auto popup = make_modal(rig);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(options));
    rig.frame();
    CHECK(rig.click(RUNTIME_TEST_BUTTON));
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records.front().instance == base);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(popup));
    rig.frame();
    CHECK(rig.click(RUNTIME_TEST_BUTTON));
    CHECK(rig.frame() == 0);
    CHECK(rig.runtime.captures_pointer());
    CONJURE_REQUIRE_OK(rig.runtime.hide(options));
    rig.frame();
    CHECK_FALSE(rig.runtime.top_modal(GAME_CONTEXT).is_valid());
    CHECK(rig.runtime.is_alive(popup));
    CHECK_FALSE(rig.runtime.captures_navigation());
    CONJURE_REQUIRE_OK(rig.runtime.hide(base));
    rig.frame();
    CHECK(rig.runtime.draw_data_of(GAME_CONTEXT)->empty());
}

TEST_CASE("menus - a modal needs an exit and the seventeenth push is refused") {
    runtime_rig rig = {};
    std::vector<ui_diagnostic> problems = {};
    const auto read = parse_ui_contract(R"({"format":"conjure.ui","version":1,"kind":"MODAL","nextNodeId":2,
"nextMemberId":1,"contract":{"name":"NoExit"},"root":{"id":1,"type":"panel"}})", "", problems);
    CHECK_FALSE(read.has_value());
    REQUIRE_FALSE(problems.empty());
    CHECK(problems.front().code == "UI_MODAL_NO_EXIT");
    const auto first = make_modal(rig);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(first));
    for (u32 depth = 1; depth < 16; ++depth) {
        CONJURE_REQUIRE_OK(rig.runtime.push_modal(rig.create()));
    }
    CONJURE_CHECK_ERROR(rig.runtime.push_modal(rig.create()), ui_error::LIMIT_REACHED);
    rig.frame();
    CONJURE_REQUIRE_OK(rig.runtime.destroy_instance(first));
    CHECK_FALSE(rig.runtime.top_modal(GAME_CONTEXT).is_valid());
}

TEST_CASE("menus - the passive HUD routes Start until a modal takes navigation") {
    runtime_rig rig = {};
    const auto menu = make_modal(rig);
    CONJURE_REQUIRE_OK(rig.runtime.register_instance(GAME_CONTEXT, "Options", menu));
    const auto cooked = rig.documents.cook("hud-menu.ui.json", R"({"format":"conjure.ui","version":1,
"kind":"SCREEN","nextNodeId":2,"nextMemberId":1,"contract":{"name":"Round"},"root":{"id":1,"type":"panel"},
"routes":[{"action":"MENU","do":[{"do":"push","instance":"Options"}]}]})");
    const auto hud = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(hud);
    rig.hud = hud.value();
    (void) rig.create_shown();
    CHECK_FALSE(menu_key(rig, key::W));
    CHECK(menu_pad(rig, 2, pad::START));
    CHECK_FALSE(menu_pad(rig, 2, pad::START, edge::RELEASE));
    rig.frame();
    CHECK(rig.runtime.top_modal(GAME_CONTEXT) == menu);
    CHECK_FALSE(menu_pad(rig, 2, pad::START));
    CHECK(menu_pad(rig, 2, pad::B));
    rig.frame();
    CHECK_FALSE(rig.runtime.top_modal(GAME_CONTEXT).is_valid());
    CHECK(menu_pad(rig, 2, pad::B));
    CHECK_FALSE(menu_pad(rig, 2, pad::B, edge::RELEASE));
    CHECK_FALSE(menu_pad(rig, 2, pad::B));
}

namespace {
    instance_handle look_menu(runtime_rig &rig, bool bound) {
        std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":4,"nextMemberId":4,"contract":{"name":"Tabs","properties":[
{"id":1,"name":"Active","kind":"BOOL","default":true},
{"id":2,"name":"Fade","kind":"FLOAT","default":0.25},
{"id":3,"name":"Tint","kind":"COLOUR","default":[1,1,0,1]}]},
"root":{"id":1,"type":"panel","children":[)";
        source += fixed_node(2, "button", {20.0f, 20.0f, 100.0f, 60.0f}, R"("states":{
"disabled":{"fill":"#00ffff","opacity":0.5},"hovered":{"fill":"#ff0000"},
"normal":{"fill":"#ffffff"},"focused":{"fill":"#00ff00","outline":"#123456"},
"selected":{"fill":"#0000ff"},"pressed":{"fill":"#ff00ff","opacity":0.75}})");
        source += ", " + fixed_node(3, "button", {160.0f, 20.0f, 100.0f, 60.0f});
        source += R"(]},"routes":[{"node":2,"on":"clicked","do":[{"do":"set_state","node":2,"state":"selected"}]},
{"node":3,"on":"clicked","do":[{"do":"set_state","node":2,"state":"normal"}]}],
"bindings":[{"node":2,"prop":"enabled","source":"Active"})";
        if (bound) {
            source += R"(,{"node":2,"prop":"colour","source":"Tint"},{"node":2,"prop":"opacity","source":"Fade"})";
        }
        source += "]}";
        const auto cooked = rig.documents.cook("tabs.ui.json", source);
        const auto document = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(document);
        rig.hud = document.value();
        return rig.create_shown();
    }

    u32 first_fill(runtime_rig &rig) {
        const auto &draw = *rig.runtime.draw_data_of(GAME_CONTEXT);
        REQUIRE_FALSE(draw.vertices.empty());
        return draw.vertices.front().colour;
    }
}

TEST_CASE("control states - named fills follow input and selection without another layout") {
    runtime_rig rig = {};
    const auto menu = look_menu(rig, false);
    const auto initial = rig.runtime.counters();
    const auto outlined = [&rig] {
        const auto &vertices = rig.runtime.draw_data_of(GAME_CONTEXT)->vertices;
        return std::any_of(vertices.begin(), vertices.end(), [](const auto &vertex) {
            return vertex.colour == 0xff563412u;
        });
    };
    CHECK(first_fill(rig) == 0xff00ff00u);
    CHECK(outlined());
    CHECK_FALSE(rig.runtime.route_event(pointer_at(0.0f, 0.0f)));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(60.0f, 45.0f)));
    rig.frame();
    CHECK(first_fill(rig) == 0xff0000ffu);
    CHECK_FALSE(outlined());
    CHECK(rig.runtime.counters().paintsRun == initial.paintsRun + 1);
    CHECK_FALSE(rig.runtime.route_event(pointer_at(61.0f, 46.0f)));
    rig.frame();
    rig.frame();
    CHECK(rig.runtime.counters().paintsRun == initial.paintsRun + 1);
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    rig.frame();
    CHECK(first_fill(rig) == 0xbfff00ffu);
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
    rig.frame();
    CHECK(first_fill(rig) == 0xffff0000u);
    CHECK(menu_key(rig, key::ENTER));
    rig.frame();
    CHECK(first_fill(rig) == 0xbfff00ffu);
    CHECK_FALSE(menu_key(rig, key::ENTER, edge::RELEASE));
    rig.frame();
    CHECK(first_fill(rig) == 0xffff0000u);
    CHECK(outlined());
    CHECK(rig.runtime.counters().layoutsRun == initial.layoutsRun);
    const auto active = [&](bool enabled) {
        CONJURE_REQUIRE_OK(rig.runtime.set_value(menu, rig.hud.contract_hash(), 0, value_view::of_bool(enabled)));
        rig.frame();
    };
    active(false);
    CHECK(first_fill(rig) == 0x80ffff00u);
    active(true);
    CHECK(first_fill(rig) == 0xffff0000u);
    CHECK(rig.click({180.0f, 45.0f}));
    rig.frame();
    CHECK(first_fill(rig) == 0xffffffffu);
}

TEST_CASE("control states - bindings outrank both fill and opacity on press") {
    runtime_rig rig = {};
    (void) look_menu(rig, true);
    CHECK(first_fill(rig) == 0x4000ffffu);
    CHECK(menu_pad(rig, 0, pad::A));
    rig.frame();
    CHECK(first_fill(rig) == 0x4000ffffu);
}

namespace {
    instance_handle volume_control(
      runtime_rig &rig,
      std::string_view settings = {},
      std::string_view mode = "TWO_WAY",
      std::string_view direction = "shared",
      math::vec4 place = {20.0f, 20.0f, 220.0f, 20.0f}
    ) {
        std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":3,"nextMemberId":4,"contract":{"name":"Mixer","properties":[
{"id":1,"name":"Volume","kind":"FLOAT","default":0.5,"direction":")";
        source += direction;
        source += R"("}],"events":[{"id":2,"name":"Edited"},{"id":3,"name":"Settled"}]},
"root":{"id":1,"type":"panel","children":[)";
        source += fixed_node(2, "slider", place, settings);
        source += R"(]},"routes":[{"node":2,"on":"user_value_edited","do":[{"do":"emit","event":"Edited"}]},
{"node":2,"on":"value_changed","do":[{"do":"emit","event":"Settled"}]}],
"bindings":[{"node":2,"prop":"value","source":"Volume","mode":")";
        source += mode;
        source += R"("}]})";
        const auto cooked = rig.documents.cook("mixer.ui.json", source);
        const auto loaded = rig.documents.load<ui_document>(cooked.payload);
        CONJURE_REQUIRE_OK(loaded);
        rig.hud = loaded.value();
        return rig.create_shown();
    }

    f32 volume_of(runtime_rig &rig, instance_handle instance) {
        const auto value = rig.runtime.get_value(instance, rig.hud.contract_hash(), 0);
        CONJURE_REQUIRE_OK(value);
        return value.value().as_float();
    }

    constexpr math::vec4 MIXER_RECT = {487.0f, 345.0f, 306.0f, 50.0f};
    constexpr std::string_view MIXER_SIZES = R"("knobWidth":14,"trackHeight":28)";

    // Match a painted rectangle regardless of focus or the order of solid draws.
    std::optional<u32> slider_quad_colour(runtime_rig &rig, math::vec2 topLeft, math::vec2 bottomRight) {
        const auto &vertices = CONJURE_REQUIRE_NOT_NULL(rig.runtime.draw_data_of(GAME_CONTEXT)).vertices;
        for (usize i = 0; i + 3 < vertices.size(); i += 4) {
            if (vertices[i].position == topLeft && vertices[i + 2].position == bottomRight) {
                return vertices[i].colour;
            }
        }
        return std::nullopt;
    }

    bool slider_quad(runtime_rig &rig, math::vec2 topLeft, math::vec2 bottomRight) {
        return slider_quad_colour(rig, topLeft, bottomRight).has_value();
    }
}

TEST_CASE("slider - without a track colour the unfilled bar keeps its grey") {
    runtime_rig rig = {};
    (void) volume_control(rig, MIXER_SIZES, "TWO_WAY", "shared", MIXER_RECT);
    CHECK(slider_quad_colour(rig, {640, 356}, {788, 384}) == 0xff50483fu);
}

TEST_CASE("slider - only the unfilled side takes the track colour even when pressed") {
    runtime_rig rig = {};
    const auto menu = volume_control(
      rig, R"("knobWidth":14,"trackHeight":28,"trackColour":[0.025187,0.031896,0.162029,1],
        "colour":[1,0,0,1],"states":{"pressed":{"fill":"#00ff00"}})", "TWO_WAY", "shared", MIXER_RECT
    );
    CHECK(slider_quad_colour(rig, {492, 356}, {640, 384}) == 0xff0000ffu);
    CHECK(slider_quad_colour(rig, {640, 356}, {788, 384}) == 0xff70322cu);
    CHECK(slider_quad_colour(rig, {633, 350}, {647, 390}) == 0xffffffffu);
    (void) rig.runtime.route_event(pointer_at(640, 370));
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    rig.frame();
    CHECK(slider_quad_colour(rig, {492, 356}, {640, 384}) == 0xff00ff00u);
    CHECK(slider_quad_colour(rig, {640, 356}, {788, 384}) == 0xff70322cu);
    CHECK(volume_of(rig, menu) == 0.5f);
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
}

TEST_CASE("slider - track alpha fades with opacity without opting into new dimensions") {
    runtime_rig rig = {};
    (void) volume_control(rig, R"("trackColour":[0,0,1,0.5],"opacity":0.5)");
    CHECK(slider_quad_colour(rig, {130, 27.5f}, {230, 32.5f}) == 0x40ff0000u);
    CHECK(slider_quad_colour(rig, {120, 20}, {140, 40}) == 0x80ffffffu);
}

TEST_CASE("slider - omitted dimensions keep the square knob and original bar and travel") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, {}, "TWO_WAY", "shared", MIXER_RECT);
    CHECK(slider_quad(rig, {615, 345}, {665, 395}));
    CHECK(slider_quad(rig, {512, 363.75f}, {640, 376.25f}));
    CHECK(slider_quad(rig, {640, 363.75f}, {768, 376.25f}));
    CHECK(rig.click({576, 370}));
    CHECK(volume_of(rig, menu) == 0.25f);
}

TEST_CASE("slider - a sized knob stays inside the bar at both ends") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, MIXER_SIZES, "TWO_WAY", "shared", MIXER_RECT);
    CHECK(slider_quad(rig, {633, 350}, {647, 390}));
    CHECK(slider_quad(rig, {492, 356}, {640, 384}));
    CHECK(slider_quad(rig, {640, 356}, {788, 384}));
    CHECK(rig.click({499, 370}));
    CHECK(volume_of(rig, menu) == 0.0f);
    rig.frame();
    CHECK(slider_quad(rig, {492, 350}, {506, 390}));
    CHECK(rig.click({781, 370}));
    CHECK(volume_of(rig, menu) == 1.0f);
    rig.frame();
    CHECK(slider_quad(rig, {774, 350}, {788, 390}));
}

TEST_CASE("slider - track height alone changes the bar but keeps the knob and travel") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, R"("trackHeight":28)", "TWO_WAY", "shared", MIXER_RECT);
    CHECK(slider_quad(rig, {492, 356}, {640, 384}));
    CHECK(slider_quad(rig, {615, 345}, {665, 395}));
    CHECK(rig.click({704, 370}));
    CHECK(volume_of(rig, menu) == 0.75f);
}

TEST_CASE("slider - knob width alone leaves the original track thickness") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, R"("knobWidth":14)", "TWO_WAY", "shared", MIXER_RECT);
    CHECK(slider_quad(rig, {633, 350}, {647, 390}));
    CHECK(slider_quad(rig, {492, 363.75f}, {640, 376.25f}));
    CHECK(rig.click({569.5f, 370}));
    CHECK(volume_of(rig, menu) == 0.25f);
}

TEST_CASE("slider - a scaled press and drag share the painted endpoints and grab offset") {
    runtime_rig rig = {};
    rig.runtime.set_surface(GAME_CONTEXT, {.min = {0, 0}, .max = {3840, 2160}});
    const auto menu = volume_control(rig, MIXER_SIZES, "TWO_WAY", "shared", MIXER_RECT);
    CHECK(slider_quad(rig, {1266, 700}, {1294, 780}));
    CHECK(slider_quad(rig, {984, 712}, {1280, 768}));
    // Centres run from 998 to 1562. Grab ten pixels right of the middle.
    (void) rig.runtime.route_event(pointer_at(1290, 740));
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK(volume_of(rig, menu) == 0.5f);
    (void) rig.runtime.route_event(pointer_at(1149, 740));
    CHECK(volume_of(rig, menu) == 0.25f);
    (void) rig.runtime.route_event(pointer_at(1008, 740));
    CHECK(volume_of(rig, menu) == 0.0f);
    (void) rig.runtime.route_event(pointer_at(1572, 740));
    CHECK(volume_of(rig, menu) == 1.0f);
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
    CHECK(rig.click({998, 740}));
    CHECK(volume_of(rig, menu) == 0.0f);
    CHECK(rig.click({1562, 740}));
    CHECK(volume_of(rig, menu) == 1.0f);
}

TEST_CASE("slider - oversized dimensions stop at a fifth of the width and the inner height") {
    runtime_rig rig = {};
    const auto menu = volume_control(
      rig, R"("knobWidth":500,"trackHeight":90)", "TWO_WAY", "shared", {20, 20, 200, 50}
    );
    CHECK(slider_quad(rig, {100, 25}, {140, 65}));
    CHECK(slider_quad(rig, {25, 25}, {120, 65}));
    CHECK(rig.click({82.5f, 45}));
    CHECK(volume_of(rig, menu) == 0.25f);
}

TEST_CASE("slider - controls too small for an inset keep the original geometry") {
    runtime_rig rig = {};
    SUBCASE("no inner height") {
        const auto menu = volume_control(rig, MIXER_SIZES, "TWO_WAY", "shared", {20, 20, 100, 10});
        CHECK(slider_quad(rig, {65, 20}, {75, 30}));
        CHECK(slider_quad(rig, {25, 23.75f}, {70, 26.25f}));
        CHECK(rig.click({47.5f, 25}));
        CHECK(volume_of(rig, menu) == 0.25f);
    }
    SUBCASE("no inner width") {
        (void) volume_control(rig, MIXER_SIZES, "TWO_WAY", "shared", {20, 20, 10, 30});
        CHECK(slider_quad(rig, {24, 34}, {26, 36}));
        CHECK(slider_quad(rig, {21, 34.75f}, {25, 35.25f}));
    }
}

TEST_CASE("slider - a pointer-only slider never becomes the first or remembered stop of its scope") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":7,"nextMemberId":5,"contract":{"name":"Sound","properties":[
{"id":1,"name":"Volume","kind":"FLOAT","default":0.5,"direction":"shared"}],"events":[
{"id":2,"name":"Outside"},{"id":3,"name":"First"},{"id":4,"name":"Last"}]},
"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "button", {20.0f, 140.0f, 100.0f, 20.0f});
    source += R"(,{"id":3,"type":"panel","focusScope":{"enter":"LAST"},"children":[)";
    source += fixed_node(4, "slider", {20.0f, 20.0f, 220.0f, 20.0f}, R"("focusable":false)");
    source += "," + fixed_node(5, "button", {20.0f, 60.0f, 100.0f, 20.0f});
    source += "," + fixed_node(6, "button", {20.0f, 100.0f, 100.0f, 20.0f});
    source += R"(]}]},"routes":[{"node":2,"on":"clicked","do":[{"do":"emit","event":"Outside"}]},
{"node":5,"on":"clicked","do":[{"do":"emit","event":"First"}]},
{"node":6,"on":"clicked","do":[{"do":"emit","event":"Last"}]}],
"bindings":[{"node":4,"prop":"value","source":"Volume","mode":"TWO_WAY"}]})";
    const auto cooked = rig.documents.cook("sound.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto menu = rig.create_shown();
    rig.subscribe(menu, 1, 1);
    rig.subscribe(menu, 2, 2);
    rig.subscribe(menu, 3, 3);
    check_stop(rig, 1);
    CHECK(menu_key(rig, key::TAB));
    check_stop(rig, 2);
    CHECK(menu_key(rig, key::TAB));
    check_stop(rig, 3);
    CHECK(rig.click({80.0f, 30.0f}));
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.25f);
    check_stop(rig, 3);
    CHECK(menu_key(rig, key::TAB));
    check_stop(rig, 1);
    CHECK(menu_key(rig, key::TAB));
    check_stop(rig, 3);
}

TEST_CASE("slider - a thumb keeps the grab offset and capture ends on release or Back") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    const auto move = [&rig](f32 x) {
        (void) rig.runtime.route_event(pointer_at(x, 30.0f));
    };
    move(135.0f);
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK(volume_of(rig, menu) == 0.5f);
    move(160.0f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.625f);
    move(400.0f);
    CHECK(volume_of(rig, menu) == 1.0f);
    CHECK(rig.runtime.captures_pointer());
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
    move(80.0f);
    CHECK(volume_of(rig, menu) == 1.0f);
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK(volume_of(rig, menu) == 0.25f);
    CHECK(menu_key(rig, key::ESCAPE));
    move(0.0f);
    CHECK(volume_of(rig, menu) == 0.25f);
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
}

TEST_CASE("slider - default keyboard and pad steps publish one change with both values and the acting player") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    rig.subscribe(menu, 0, 11);
    rig.subscribe(menu, 1, 12);
    rig.subscribe(menu, 2, 13);
    CHECK(menu_key(rig, key::RIGHT));
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.55f);
    CHECK(menu_pad(rig, 2, pad::A));
    CHECK_FALSE(menu_pad(rig, 2, pad::A, edge::RELEASE));
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.60f);
    REQUIRE(rig.frame() == 2);
    CHECK(rig.records[0].managedSlot == 12);
    CHECK(rig.records[0].player == 0);
    CHECK(rig.records[1].managedSlot == 12);
    CHECK(rig.records[1].player == 2);
    REQUIRE(rig.frame() == 2);
    const auto change = std::find_if(rig.records.begin(), rig.records.end(), [](const auto &item) {
        return item.managedSlot == 11;
    });
    REQUIRE(change != rig.records.end());
    CHECK(change->player == 2);
    CHECK(change->method == change_method::DIRECT);
    REQUIRE(change->payloadSize == sizeof(f32) * 2);
    REQUIRE(rig.payload.size() == sizeof(f32) * 2);
    std::array<f32, 2> pair = {};
    std::memcpy(pair.data(), rig.payload.data(), sizeof(pair));
    CHECK(pair[0] == 0.5f);
    CONJURE_CHECK_APPROX(pair[1], 0.60f);
    CHECK(rig.frame() == 0);
}

TEST_CASE("slider - backend correction suppresses publication without undoing the direct edit") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    rig.subscribe(menu, 1, 12);
    rig.subscribe(menu, 2, 13);
    CHECK(menu_key(rig, key::LEFT));
    const auto set = [&](f32 value) {
        CONJURE_REQUIRE_OK(rig.runtime.set_value(menu, rig.hud.contract_hash(), 0, value_view::of_float(value)));
    };
    set(0.5f);
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records[0].managedSlot == 12);
    CHECK(rig.frame() == 0);
    set(2.0f);
    CHECK(rig.frame() == 0);
    CHECK(volume_of(rig, menu) == 2.0f);
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records[0].managedSlot == 13);
    CHECK(rig.records[0].method == change_method::SCRIPT);
    CHECK(menu_key(rig, key::RIGHT));
    CHECK(volume_of(rig, menu) == 2.0f);
    CHECK(menu_key(rig, key::LEFT));
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.95f);
}

TEST_CASE("slider - the last short interval reverses and held steps stop at either end") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, R"("min":-1,"max":1,"step":0.75)", "TWO_WAY", "out");
    CHECK(menu_key(rig, key::RIGHT));
    CHECK(volume_of(rig, menu) == 1.0f);
    CHECK(menu_pad(rig, 0, pad::DPAD_LEFT));
    CHECK(volume_of(rig, menu) == 0.5f);
    rig.runtime.route_tick(0.41f);
    CHECK(volume_of(rig, menu) == -0.25f);
    rig.runtime.route_tick(0.09f);
    CHECK(volume_of(rig, menu) == -1.0f);
    CHECK(menu_key(rig, key::LEFT));
    CHECK(volume_of(rig, menu) == -1.0f);
    CONJURE_CHECK_ERROR(rig.runtime.set_value(menu, rig.hud.contract_hash(), 0, value_view::of_float(1.0f)),
      ui_error::READ_ONLY);
}

TEST_CASE("slider - a one way binding never writes a property from pointer or keyboard input") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, {}, "ONE_WAY", "in");
    rig.subscribe(menu, 1, 12);
    CHECK_FALSE(rig.click({45.0f, 25.0f}));
    (void) menu_key(rig, key::LEFT);
    CHECK(volume_of(rig, menu) == 0.5f);
    CHECK(rig.frame() == 0);
}

TEST_CASE("slider - pointer ties snap upwards and a script value off the grid stays exact") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, R"("step":0.25,"keyStep":0.5)");
    CONJURE_REQUIRE_OK(rig.runtime.set_value(menu, rig.hud.contract_hash(), 0, value_view::of_float(0.3f)));
    rig.frame();
    CHECK(volume_of(rig, menu) == 0.3f);
    CHECK(rig.click({155.0f, 30.0f}));
    CHECK(volume_of(rig, menu) == 0.75f);
    CHECK(menu_key(rig, key::LEFT));
    CHECK(volume_of(rig, menu) == 0.25f);
    CHECK(menu_key(rig, key::RIGHT));
    CHECK(volume_of(rig, menu) == 0.75f);
}

TEST_CASE("slider - a translated track uses its local position and loses its grab on focus loss") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig, R"("renderTransform":{"translate":[30,0]})");
    CHECK_FALSE(rig.runtime.route_event(pointer_at(110.0f, 30.0f)));
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK(volume_of(rig, menu) == 0.25f);
    CHECK_FALSE(rig.runtime.route_event(platform::focus_event{.focused = false}));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(500.0f, 30.0f)));
    CHECK_FALSE(rig.runtime.captures_pointer());
    CHECK(volume_of(rig, menu) == 0.25f);
}

TEST_CASE("slider - a local control publishes once and navigation leaves across its axis") {
    runtime_rig rig = {};
    const auto cooked = rig.documents.cook("local.ui.json", R"({"format":"conjure.ui","version":1,
"kind":"SCREEN","navigation":"CAPTURE","nextNodeId":4,"nextMemberId":3,"contract":{"name":"Local",
"events":[{"id":1,"name":"Settled"},{"id":2,"name":"Leave"}]},
"root":{"id":1,"type":"panel","children":[{"id":2,"type":"slider","nav":{"down":3}},
{"id":3,"type":"button"}]},"routes":[{"node":2,"on":"value_changed","do":[{"do":"emit","event":"Settled"}]},
{"node":3,"on":"clicked","do":[{"do":"emit","event":"Leave"}]}]})");
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto menu = rig.create_shown();
    rig.subscribe(menu, 0, 1);
    rig.subscribe(menu, 1, 2);
    CHECK(menu_key(rig, key::RIGHT));
    CHECK(menu_key(rig, key::RIGHT, edge::REPEAT));
    CHECK(rig.frame() == 0);
    REQUIRE(rig.frame() == 1);
    CHECK(rig.records.front().event == 0);
    CHECK(menu_key(rig, key::DOWN));
    check_stop(rig, 1);
}

namespace {
    // Visit all four neighbours of every stop reached from each starting button. Tab would hide dead ends.
    void check_arrow_routes(const ui::detail::element_tree &tree, ui::detail::focus_map &map) {
        using ui::detail::direction;
        for (const u16 start : map.stops) {
            CAPTURE(start);
            std::vector<u16> reached = {start};
            for (usize index = 0; index < reached.size(); ++index) {
                for (direction way : {direction::UP, direction::DOWN, direction::LEFT, direction::RIGHT}) {
                    map.focus(tree, 0, reached[index]);
                    map.move(tree, 0, way);
                    const u16 next = map.players[0].stop;
                    if (std::find(reached.begin(), reached.end(), next) == reached.end()) {
                        reached.push_back(next);
                    }
                }
            }
            CHECK(reached.size() == map.stops.size());
        }
    }
}

TEST_CASE("navigation - arrows reach every tilted button and overlapping card from every start") {
    // Axis-aligned hit bounds after painting the transform. A tilted panel also moves each button's centre.
    const auto column = [](u16 count, f32 degrees, bool panel, bool middleOnly) {
        std::vector<math::rect> boxes = {};
        const f32 angle = degrees * 0.01745329252f;
        const f32 sine = std::sin(angle);
        const f32 cosine = std::cos(angle);
        const math::vec2 tilted(100.0f * cosine + 20.0f * sine, 20.0f * cosine + 100.0f * sine);
        for (u16 index = 0; index < count; ++index) {
            const f32 y = 48.0f * static_cast<f32>(index);
            const math::vec2 centre = panel ? math::vec2(-y * sine, y * cosine) : math::vec2(0.0f, y);
            const math::vec2 half = middleOnly && index != 1 ? math::vec2(100.0f, 20.0f) : tilted;
            boxes.push_back({centre - half, centre + half});
        }
        return boxes;
    };
    const auto row = [](u16 count, f32 stride, f32 middleScale) {
        std::vector<math::rect> boxes = {};
        for (u16 index = 0; index < count; ++index) {
            const math::vec2 centre(stride * static_cast<f32>(index), 0.0f);
            const math::vec2 half = math::vec2(50.0f, 20.0f) * (index == 1 ? middleScale : 1.0f);
            boxes.push_back({centre - half, centre + half});
        }
        return boxes;
    };
    const auto check = [](const char *layout, const std::vector<math::rect> &bounds) {
        CAPTURE(layout);
        auto program = std::make_shared<ui::detail::ui_program>();
        program->nodes.resize(1 + bounds.size());
        ui::detail::focus_map map = {};
        map.bounds.emplace_back();
        for (const auto &box : bounds) {
            const auto stop = static_cast<u16>(map.bounds.size());
            program->nodes[stop].parent = 0;
            map.stops.push_back(stop);
            map.bounds.push_back(box);
        }
        ui::detail::element_tree tree({}, program);
        check_arrow_routes(tree, map);
    };
    check("middle button tilted", column(3, 8.0f, false, true));
    check("every button tilted", column(5, 3.0f, false, false));
    check("panel tilted 3 degrees", column(5, 3.0f, true, false));
    check("panel tilted 5 degrees", column(5, 5.0f, true, false));
    check("middle button enlarged", row(3, 108.0f, 1.25f));
    check("overlapping cards", row(5, 60.0f, 1.0f));
    check("densely overlapping cards", row(5, 30.0f, 1.0f));
}

TEST_CASE("navigation - edge and cross-axis ranking in all four directions with and without wrap") {
    using ui::detail::direction;
    // Use the actual hit list's coordinate convention, including the bounding box of a rotated control.
    // The starting box spans 0..100 along the axis and 0..60 across. First in tree order loses a tie.
    struct row {
        const char *name;
        math::rect first;
        math::rect second;
        u16 expected = 4;
        bool wrap = false;
        bool nested = false;
    };
    const row cases[] = {
        {"touching grid", {{100, -60}, {200, 0}}, {{100, 0}, {200, 60}}},
        {"grid gap 8", {{108, -68}, {208, -8}}, {{108, 0}, {208, 60}}},
        {"left aligned", {{0, 68}, {160, 128}}, {{140, 0}, {200, 60}}},
        {"centred", {{-29, 68}, {130, 128}}, {{-30, -68}, {130, -8}}, 1},
        {"stretched", {{0, -68}, {100, -8}}, {{0, 68}, {100, 128}}, 1},
        {"tall neighbour", {{0, 68}, {260, 128}}, {{120, 0}, {220, 60}}},
        {"rotated overlap", {{0, 68}, {160, 128}}, {{90, -10}, {170, 70}}},
        {"nested row", {{104, 40}, {164, 100}}, {{104, 0}, {164, 60}}, 4, false, true},
        {"wrap", {{-200, -60}, {-100, 0}}, {{-200, 0}, {-100, 60}}, 4, true},
        {"wrap past column", {{-60, 68}, {100, 128}}, {{-60, -68}, {100, -8}}, 1, true},
    };
    for (direction way : {direction::UP, direction::DOWN, direction::LEFT, direction::RIGHT}) {
        CAPTURE(static_cast<u8>(way));
        const auto orient = [way](math::rect box) {
            if (way == direction::LEFT || way == direction::UP) {
                const f32 end = -box.min.x;
                box.min.x = -box.max.x;
                box.max.x = end;
            }
            if (way == direction::UP || way == direction::DOWN) {
                std::swap(box.min.x, box.min.y);
                std::swap(box.max.x, box.max.y);
            }
            return box;
        };
        for (const auto &item : cases) {
            CAPTURE(item.name);
            auto program = std::make_shared<ui::detail::ui_program>();
            program->nodes.resize(5);
            program->nodes[0].wrapFocus = item.wrap;
            for (u16 index = 1; index < 5; ++index) {
                program->nodes[index].parent = item.nested && index >= 3 ? 2 : 0;
            }
            ui::detail::element_tree tree({}, program);
            ui::detail::focus_map map = {};
            map.stops = {1, 3, 4};
            map.bounds = {{}, orient({{0, 0}, {100, 60}}), {}, orient(item.first), orient(item.second)};
            map.focus(tree, 0, 1);
            map.move(tree, 0, way);
            CHECK(map.players[0].stop == item.expected);
            check_arrow_routes(tree, map);
        }
    }
}

TEST_CASE("navigation - missing authored stops chain then fall back and Tab leaves a wrapping group") {
    using ui::detail::direction;
    auto program = std::make_shared<ui::detail::ui_program>();
    program->nodes.resize(6);
    for (u16 index = 1; index < 6; ++index) {
        program->nodes[index].id = index;
        program->nodes[index].parent = index == 1 || index == 5 ? 0 : 1;
    }
    program->nodes[1].wrapFocus = true;
    const auto right = static_cast<usize>(direction::RIGHT);
    program->nodes[2].nav[right] = 3;
    program->nodes[3].nav[right] = 5;
    ui::detail::element_tree tree({}, program);
    ui::detail::focus_map map = {};
    map.stops = {2, 4, 5};
    map.bounds = {{}, {}, {{0, 0}, {10, 10}}, {}, {{20, 0}, {30, 10}}, {{40, 0}, {50, 10}}};
    const auto move = [&](u16 first, direction way) {
        map.focus(tree, 0, first);
        map.move(tree, 0, way);
        return map.players[0].stop;
    };
    CHECK(move(2, direction::RIGHT) == 5);
    program->nodes[3].nav[right] = ~0u;
    CHECK(move(2, direction::RIGHT) == 2);
    program->nodes[3].nav[right] = 3;
    CHECK(move(2, direction::RIGHT) == 4);
    program->nodes[3].nav[right] = 0;
    CHECK(move(2, direction::RIGHT) == 4);
    CHECK(move(4, direction::RIGHT) == 2);
    CHECK(move(4, direction::NEXT) == 5);
    CHECK(move(2, direction::PREVIOUS) == 5);
}

TEST_CASE("navigation - a display only slider is skipped by arrows and Tab") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":5,"nextMemberId":4,"contract":{"name":"Levels","properties":[
{"id":1,"name":"Level","kind":"FLOAT","default":0.25}],"events":[{"id":2,"name":"Left"},{"id":3,"name":"Right"}]},
"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "button", {10.0f, 10.0f, 60.0f, 30.0f}) + ",";
    source += fixed_node(3, "slider", {80.0f, 10.0f, 100.0f, 30.0f}) + ",";
    source += fixed_node(4, "button", {190.0f, 10.0f, 60.0f, 30.0f});
    source += R"(]},"bindings":[{"node":3,"prop":"value","source":"Level","mode":"ONE_WAY"}],
"routes":[{"node":2,"on":"clicked","do":[{"do":"emit","event":"Left"}]},
{"node":4,"on":"clicked","do":[{"do":"emit","event":"Right"}]}]})";
    const auto cooked = rig.documents.cook("levels.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto menu = rig.create_shown();
    rig.subscribe(menu, 1, 1);
    rig.subscribe(menu, 2, 2);
    CHECK(menu_key(rig, key::RIGHT));
    check_stop(rig, 2);
    CHECK(menu_key(rig, key::LEFT));
    check_stop(rig, 1);
    CHECK(menu_key(rig, key::TAB));
    check_stop(rig, 2);
}

TEST_CASE("navigation - gameplay stick and key holds wait for a new press after showing a menu") {
    runtime_rig rig = {};
    const auto stick = [&](f32 x) {
        CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{0, platform::gamepad_axis::LEFT_X, x}));
    };
    stick(-0.96f);
    CHECK_FALSE(menu_key(rig, key::LEFT));
    const auto menu = focus_menu(rig);
    stick(-0.95f);
    rig.runtime.route_tick(0.6f);
    check_stop(rig, 3);
    CHECK(menu_key(rig, key::LEFT, edge::REPEAT));
    check_stop(rig, 3);
    CHECK_FALSE(menu_key(rig, key::LEFT, edge::RELEASE));
    stick(0.0f);
    rig.runtime.route_tick(0.01f);
    stick(-0.8f);
    check_stop(rig, 2);
    CONJURE_REQUIRE_OK(rig.runtime.hide(menu));
    rig.frame();
    stick(0.0f);
    rig.runtime.route_tick(0.01f);
    CONJURE_REQUIRE_OK(rig.runtime.show_screen(menu));
    rig.frame();
    stick(-0.9f);
    check_stop(rig, 2);
}

TEST_CASE("navigation - one poll picks one axis and a diagonal needs a clear change of direction") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    const auto pair = [&](f32 x, f32 y) {
        using axis = platform::gamepad_axis;
        CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{0, axis::LEFT_X, x}));
        CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{0, axis::LEFT_Y, y}));
        rig.runtime.route_tick(0.01f);
    };
    pair(0.60f, 0.80f);
    CHECK(volume_of(rig, menu) == 0.5f);
    pair(0.71f, 0.70f);
    CHECK(volume_of(rig, menu) == 0.5f);
    pair(0.92f, 0.70f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.55f);
    pair(0.70f, 0.71f);
    pair(0.71f, 0.70f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.55f);
    pair(0.0f, 0.0f);
    pair(0.90f, 0.40f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.60f);
    pair(0.0f, 0.0f);
    rig.runtime.route_tick(0.5f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.60f);
}

TEST_CASE("navigation - releasing a second D-pad direction restarts the first hold delay") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    CHECK(menu_pad(rig, 0, pad::DPAD_RIGHT));
    CHECK(menu_pad(rig, 0, pad::DPAD_DOWN));
    CHECK_FALSE(menu_pad(rig, 0, pad::DPAD_DOWN, edge::RELEASE));
    rig.runtime.route_tick(0.39f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.55f);
    rig.runtime.route_tick(0.02f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.60f);
    CHECK_FALSE(menu_pad(rig, 0, pad::DPAD_RIGHT, edge::RELEASE));
    rig.runtime.route_tick(0.5f);
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.60f);
}

TEST_CASE("navigation - real movement hides focus and a menu opener restores it even during gameplay") {
    runtime_rig rig = {};
    const auto menu = look_menu(rig, false);
    const auto move = [&](f32 x) {
        CHECK_FALSE(rig.runtime.route_event(pointer_at(x, 45.0f)));
        rig.frame();
    };
    move(60.0f);
    CHECK(first_fill(rig) == 0xff00ff00u);
    move(62.0f);
    CHECK(first_fill(rig) == 0xff00ff00u);
    move(75.0f);
    CHECK(first_fill(rig) == 0xff0000ffu);
    CONJURE_REQUIRE_OK(rig.runtime.hide(menu));
    rig.frame();
    SUBCASE("Start opens the screen") {
        CHECK_FALSE(menu_pad(rig, 0, pad::START));
    }
    SUBCASE("Escape opens the screen") {
        CHECK_FALSE(menu_key(rig, key::ESCAPE));
    }
    SUBCASE("another gameplay key opens the screen") {
        CHECK_FALSE(menu_key(rig, key::F));
    }
    CONJURE_REQUIRE_OK(rig.runtime.show_screen(menu));
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
    CHECK_FALSE(rig.runtime.route_event(platform::cursor_enter_event{.entered = true}));
    move(90.0f);
    CHECK(first_fill(rig) == 0xff00ff00u);
    rig.runtime.set_cursor_mode(platform::cursor_mode::DISABLED);
    move(310.0f);
    rig.runtime.set_cursor_mode(platform::cursor_mode::NORMAL);
    move(40.0f);
    CHECK(first_fill(rig) == 0xff00ff00u);
}

TEST_CASE("navigation - a virtual cursor cannot click a HUD or bypass the modal barrier") {
    runtime_rig rig = {};
    const auto hud = rig.create_shown();
    rig.subscribe(hud, RUNTIME_TEST_PAUSE_CLICKED, 1);
    CHECK_FALSE(rig.runtime.route_event(pointer_at(RUNTIME_TEST_BUTTON.x, RUNTIME_TEST_BUTTON.y)));
    REQUIRE(rig.runtime.captures_pointer());
    rig.runtime.set_cursor_mode(platform::cursor_mode::DISABLED);
    CHECK_FALSE(rig.runtime.captures_pointer());
    CHECK_FALSE(rig.click(RUNTIME_TEST_BUTTON));
    CHECK(rig.frame() == 0);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(make_modal(rig)));
    rig.frame();
    CHECK_FALSE(rig.runtime.route_event(pointer_at(-500.0f, -300.0f)));
    CHECK(rig.runtime.captures_pointer());
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK(rig.runtime.route_event(platform::mouse_scroll_event{}));
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
}

TEST_CASE("navigation - a blocking menu covers the gap between unlocking and a pointer report") {
    runtime_rig rig = {};
    rig.runtime.set_cursor_mode(platform::cursor_mode::DISABLED);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(make_modal(rig)));
    rig.frame();
    CHECK_FALSE(rig.runtime.route_event(pointer_at(-100.0f, -100.0f)));
    rig.runtime.set_cursor_mode(platform::cursor_mode::NORMAL);
    CHECK(rig.runtime.captures_pointer());
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
    CHECK(rig.runtime.route_event(platform::mouse_scroll_event{}));
    SUBCASE("a move outside") {
        CHECK_FALSE(rig.runtime.route_event(pointer_at(-1.0f, -1.0f)));
    }
    SUBCASE("a leave without a move") {
        CHECK_FALSE(rig.runtime.route_event(platform::cursor_enter_event{.entered = false}));
    }
    CHECK_FALSE(rig.runtime.captures_pointer());
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(30.0f, 25.0f)));
    CHECK(rig.runtime.captures_pointer());
}

TEST_CASE("navigation - unplugging pad zero leaves the keyboard focus visible beside another player") {
    runtime_rig rig = {};
    (void) look_menu(rig, false);
    CHECK_FALSE(menu_key(rig, key::F));
    CHECK(menu_pad(rig, 1, pad::DPAD_RIGHT));
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_connection_event{0, false}));
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
}

TEST_CASE("navigation - a held arrow makes focus visible again after mouse input") {
    runtime_rig rig = {};
    (void) look_menu(rig, false);
    CHECK(menu_key(rig, key::LEFT));
    CHECK(rig.click({180.0f, 45.0f}));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(190.0f, 45.0f)));
    rig.frame();
    CHECK(first_fill(rig) == 0xffffffffu);
    CHECK(menu_key(rig, key::LEFT, edge::REPEAT));
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
    CHECK_FALSE(menu_key(rig, key::LEFT, edge::RELEASE));
}

TEST_CASE("navigation - a D-pad hold released in gameplay cannot resume when the menu returns") {
    runtime_rig rig = {};
    const auto menu = focus_menu(rig);
    CHECK(menu_pad(rig, 0, pad::DPAD_RIGHT));
    CONJURE_REQUIRE_OK(rig.runtime.hide(menu));
    rig.frame();
    CHECK_FALSE(menu_pad(rig, 0, pad::DPAD_RIGHT, edge::RELEASE));
    CONJURE_REQUIRE_OK(rig.runtime.show_screen(menu));
    rig.frame();
    CHECK(menu_pad(rig, 0, pad::DPAD_LEFT));
    CHECK_FALSE(menu_pad(rig, 0, pad::DPAD_LEFT, edge::RELEASE));
    rig.runtime.route_tick(0.5f);
    check_stop(rig, 2);
}

TEST_CASE("navigation - the first stick push restores focus before any repeat") {
    runtime_rig rig = {};
    (void) look_menu(rig, false);
    CHECK(menu_key(rig, key::RIGHT));
    CHECK_FALSE(menu_key(rig, key::RIGHT, edge::RELEASE));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(60.0f, 45.0f)));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(75.0f, 45.0f)));
    rig.frame();
    CHECK(first_fill(rig) == 0xff0000ffu);
    // The authored focused fill is on the left stop.
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{0, platform::gamepad_axis::LEFT_X, -0.8f}));
    rig.runtime.route_tick(0.01f);
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
}

TEST_CASE("navigation - a repeating arrow from the screen cannot move the modal") {
    runtime_rig rig = {};
    (void) focus_menu(rig);
    CHECK(menu_key(rig, key::LEFT));
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"MODAL","closeOnBack":true,
"defaultFocus":3,"nextNodeId":4,"nextMemberId":3,"contract":{"name":"Dialog","events":[
{"id":1,"name":"First"},{"id":2,"name":"Second"}]},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "button", {40.0f, 40.0f, 100.0f, 60.0f});
    source += "," + fixed_node(3, "button", {160.0f, 40.0f, 100.0f, 60.0f});
    source += R"(]},"routes":[{"node":2,"on":"clicked","do":[{"do":"emit","event":"First"}]},
{"node":3,"on":"clicked","do":[{"do":"emit","event":"Second"}]}]})";
    const auto cooked = rig.documents.cook("dialog.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto modal = rig.create();
    rig.subscribe(modal, 0, 1);
    rig.subscribe(modal, 1, 2);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(modal));
    rig.frame();
    CHECK(menu_key(rig, key::LEFT, edge::REPEAT));
    check_stop(rig, 1);
    CHECK_FALSE(menu_key(rig, key::LEFT, edge::RELEASE));
    CHECK(menu_key(rig, key::LEFT));
    check_stop(rig, 0);
}

TEST_CASE("navigation - a reconnected pad cannot combine a new axis with a stale deflection") {
    runtime_rig rig = {};
    (void) focus_menu(rig);
    using axis = platform::gamepad_axis;
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{1, axis::LEFT_Y, 0.9f}));
    rig.runtime.route_tick(0.01f);
    // The first stop has an explicit Down link to the second.
    CHECK(menu_pad(rig, 1, pad::DPAD_LEFT));
    CHECK_FALSE(menu_pad(rig, 1, pad::DPAD_LEFT, edge::RELEASE));
    check_stop(rig, 2, 1);
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_connection_event{1, false}));
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_connection_event{1, true}));
    CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{1, axis::LEFT_X, 0.3f}));
    rig.runtime.route_tick(0.01f);
    check_stop(rig, 2, 1);
}

TEST_CASE("navigation - a second player acting alone does not also show the idle first stop") {
    runtime_rig rig = {};
    (void) look_menu(rig, false);
    CHECK(first_fill(rig) == 0xff00ff00u);
    SUBCASE("D-pad") {
        CHECK(menu_pad(rig, 1, pad::DPAD_RIGHT));
    }
    SUBCASE("stick") {
        CHECK_FALSE(rig.runtime.route_event(platform::gamepad_axis_event{1, platform::gamepad_axis::LEFT_X, 0.8f}));
        rig.runtime.route_tick(0.01f);
    }
    rig.frame();
    CHECK(first_fill(rig) == 0xffffffffu);
    CHECK_FALSE(menu_key(rig, key::F));
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
}

TEST_CASE("control states - a whole pad click between paints redraws selection on its own") {
    runtime_rig rig = {};
    (void) look_menu(rig, false);
    const auto before = rig.runtime.counters();
    CHECK(menu_pad(rig, 0, pad::A));
    CHECK_FALSE(menu_pad(rig, 0, pad::A, edge::RELEASE));
    rig.frame();
    CHECK(first_fill(rig) == 0xffff0000u);
    CHECK(rig.runtime.counters().layoutsRun == before.layoutsRun);
    CHECK(rig.runtime.counters().paintsRun == before.paintsRun + 1);
}

TEST_CASE("slider - another player can still cancel a drag in their shared menu") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    CHECK_FALSE(rig.runtime.route_event(pointer_at(130.0f, 30.0f)));
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK(menu_pad(rig, 1, pad::B));
    CHECK(menu_pad(rig, 1, pad::B, edge::REPEAT));
    CHECK_FALSE(menu_pad(rig, 1, pad::B, edge::RELEASE));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(400.0f, 30.0f)));
    CHECK_FALSE(rig.runtime.captures_pointer());
    CHECK(volume_of(rig, menu) == 0.5f);
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
}

TEST_CASE("slider - Back or another mouse button releases a passive HUD thumb without hovering its neighbour") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN",
"nextNodeId":4,"nextMemberId":2,"contract":{"name":"Mixer","properties":[
{"id":1,"name":"Volume","kind":"FLOAT","default":0.5,"direction":"shared"}]},
"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "slider", {20.0f, 20.0f, 220.0f, 20.0f});
    source += "," + fixed_node(3, "button", {140.0f, 70.0f, 100.0f, 60.0f},
      R"("states":{"normal":{"fill":"#ffffff"},"hovered":{"fill":"#123456"}})");
    source += R"(]},"bindings":[{"node":2,"prop":"value","source":"Volume","mode":"TWO_WAY"}]})";
    const auto cooked = rig.documents.cook("mixer.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto hud = rig.create_shown();
    const auto hovered = [&rig] {
        const auto &vertices = rig.runtime.draw_data_of(GAME_CONTEXT)->vertices;
        return std::any_of(vertices.begin(), vertices.end(), [](const auto &vertex) {
            return vertex.colour == 0xff563412u;
        });
    };
    CHECK_FALSE(rig.runtime.captures_navigation());
    CHECK_FALSE(rig.runtime.route_event(pointer_at(130.0f, 30.0f)));
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    CHECK_FALSE(rig.runtime.route_event(pointer_at(180.0f, 100.0f)));
    rig.frame();
    CONJURE_CHECK_APPROX(volume_of(rig, hud), 0.75f);
    CHECK_FALSE(hovered());
    SUBCASE("Escape") {
        CHECK(menu_key(rig, key::ESCAPE));
        CHECK(menu_key(rig, key::ESCAPE, edge::REPEAT));
        CHECK_FALSE(menu_key(rig, key::ESCAPE, edge::RELEASE));
    }
    SUBCASE("B") {
        CHECK(menu_pad(rig, 0, pad::B));
        CHECK(menu_pad(rig, 0, pad::B, edge::REPEAT));
        CHECK_FALSE(menu_pad(rig, 0, pad::B, edge::RELEASE));
    }
    SUBCASE("another player's B reaches gameplay and the mouse still owns the drag") {
        CHECK_FALSE(menu_pad(rig, 1, pad::B));
        CHECK_FALSE(menu_pad(rig, 1, pad::B, edge::RELEASE));
        CHECK(rig.runtime.captures_pointer());
        CHECK_FALSE(rig.runtime.route_event(pointer_at(80.0f, 30.0f)));
        CONJURE_CHECK_APPROX(volume_of(rig, hud), 0.25f);
        CHECK_FALSE(rig.runtime.route_event(pointer_at(180.0f, 100.0f)));
        CHECK(menu_pad(rig, 0, pad::B));
        CHECK_FALSE(menu_pad(rig, 0, pad::B, edge::RELEASE));
    }
    SUBCASE("locking the cursor ends the drag before Escape") {
        rig.runtime.set_cursor_mode(platform::cursor_mode::DISABLED);
        CHECK_FALSE(rig.runtime.captures_pointer());
        CHECK_FALSE(menu_key(rig, key::ESCAPE));
        CHECK_FALSE(menu_key(rig, key::ESCAPE, edge::RELEASE));
        rig.runtime.set_cursor_mode(platform::cursor_mode::NORMAL);
        CHECK_FALSE(rig.runtime.route_event(pointer_at(180.0f, 100.0f)));
    }
    SUBCASE("right click") {
        using button = platform::mouse_button;
        CHECK(rig.runtime.route_event(platform::mouse_button_event{button::RIGHT, edge::PRESS}));
        CHECK_FALSE(rig.runtime.route_event(platform::mouse_button_event{button::RIGHT, edge::RELEASE}));
    }
    rig.frame();
    CHECK(hovered());
    CHECK_FALSE(rig.runtime.route_event(pointer_at(80.0f, 30.0f)));
    CHECK_FALSE(rig.runtime.route_event(left_button(edge::RELEASE)));
    CONJURE_CHECK_APPROX(volume_of(rig, hud), 0.75f);
}

TEST_CASE("menus - a screen pop without a live modal leaves a queued push alone") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN",
"nextNodeId":3,"nextMemberId":1,"contract":{"name":"Start"},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "button", {20.0f, 20.0f, 100.0f, 60.0f});
    source += R"(]},"routes":[{"node":2,"on":"clicked","do":[{"do":"pop"}]}]})";
    const auto cooked = rig.documents.cook("start.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    (void) rig.create_shown();
    const auto options = make_modal(rig);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(options));
    CHECK_FALSE(rig.runtime.top_modal(GAME_CONTEXT).is_valid());
    CHECK(rig.click({60.0f, 45.0f}));
    rig.frame();
    CHECK(rig.runtime.top_modal(GAME_CONTEXT) == options);
}

TEST_CASE("menus - two pops in one route close two levels but a second click cannot reach the next one") {
    runtime_rig rig = {};
    const auto first = make_modal(rig);
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(first));
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(rig.create()));
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"MODAL","closeOnBack":true,
"nextNodeId":3,"nextMemberId":1,"contract":{"name":"Nested"},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "button", {20.0f, 20.0f, 100.0f, 60.0f});
    source += R"(]},"routes":[{"node":2,"on":"clicked","do":[{"do":"pop"},{"do":"pop"}]}]})";
    const auto cooked = rig.documents.cook("nested.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    CONJURE_REQUIRE_OK(rig.runtime.push_modal(rig.create()));
    rig.frame();
    CHECK(rig.click({60.0f, 45.0f}));
    CHECK(rig.click({60.0f, 45.0f}));
    rig.frame();
    CHECK(rig.runtime.top_modal(GAME_CONTEXT) == first);
}

namespace {
    // One horizontal slider only. Find its thumb by the quad spanning the thickness of the control.
    // Compare movement, without depending on the presence, colours or thickness of tracks and focus rings.
    f32 thumb_centre(runtime_rig &rig) {
        const auto &vertices = rig.runtime.draw_data_of(GAME_CONTEXT)->vertices;
        f32 widest = 0.0f;
        f32 centre = 0.0f;
        for (usize i = 0; i + 3 < vertices.size(); i += 4) {
            const auto a = vertices[i].position;
            const auto b = vertices[i + 2].position;
            const f32 size = std::min(std::abs(a.x - b.x), std::abs(a.y - b.y));
            if (size > widest) {
                widest = size;
                centre = (a.x + b.x) * 0.5f;
            }
        }
        REQUIRE(widest > 0.0f);
        return centre;
    }
}

TEST_CASE("slider - a script moves the thumb and a NaN returns it to the minimum ready for a step") {
    runtime_rig rig = {};
    const auto menu = volume_control(rig);
    const auto set = [&](f32 level) {
        CONJURE_REQUIRE_OK(rig.runtime.set_value(menu, rig.hud.contract_hash(), 0, value_view::of_float(level)));
        rig.frame();
        for (const auto &vertex : rig.runtime.draw_data_of(GAME_CONTEXT)->vertices) {
            CHECK(std::isfinite(vertex.position.x));
            CHECK(std::isfinite(vertex.position.y));
        }
        return thumb_centre(rig);
    };
    const f32 initial = thumb_centre(rig);
    CHECK(set(0.75f) > initial);
    const f32 low = set(0.0f);
    CHECK(low < initial);
    CHECK(set(std::numeric_limits<f32>::quiet_NaN()) == low);
    CHECK(menu_key(rig, key::RIGHT));
    CONJURE_CHECK_APPROX(volume_of(rig, menu), 0.05f);
    rig.frame();
    CHECK(thumb_centre(rig) > low);
}

TEST_CASE("slider - an unbound thumb receives both steps in a single frame") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":3,"nextMemberId":1,"contract":{"name":"Dial"},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "slider", {20.0f, 20.0f, 220.0f, 20.0f}, R"("value":0.25,"keyStep":0.25)");
    source += "]}}";
    const auto cooked = rig.documents.cook("dial.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    (void) rig.create_shown();
    const f32 before = thumb_centre(rig);
    CHECK(menu_key(rig, key::RIGHT));
    CHECK(menu_key(rig, key::RIGHT, edge::REPEAT));
    rig.frame();
    const f32 after = thumb_centre(rig);
    CHECK(menu_key(rig, key::LEFT));
    rig.frame();
    const f32 middle = thumb_centre(rig);
    CHECK(before < middle);
    CHECK(middle < after);
    CONJURE_CHECK_APPROX(middle, (before + after) * 0.5f);
}

TEST_CASE("control states - setting exposed colour leaves authored hover and press fills active") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN",
"nextNodeId":3,"nextMemberId":2,"contract":{"name":"Actions","elements":[{"id":1,"name":"Go","node":2)";
    SUBCASE("listed member") {
        source += R"(,"members":["colour"])";
    }
    SUBCASE("queued element write") {
        source += R"(,"members":["enabled"])";
    }
    source += R"(}]},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "button", {20.0f, 20.0f, 100.0f, 60.0f},
      R"("states":{"hovered":{"fill":"#00ff00"},"pressed":{"fill":"#0000ff"}})");
    source += "]}}";
    const auto cooked = rig.documents.cook("actions.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto screen = rig.create_shown();
    const auto go = rig.runtime.find_element(screen, "Go");
    REQUIRE(go.status == lookup_status::OK);
    const auto red = value_view::of_colour(math::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CONJURE_REQUIRE_OK(rig.runtime.set_element(go.element, element_property::COLOUR, red));
    rig.frame();
    CHECK(first_fill(rig) == 0xff0000ffu);
    CHECK_FALSE(rig.runtime.route_event(pointer_at(60.0f, 45.0f)));
    rig.frame();
    CHECK(first_fill(rig) == 0xff00ff00u);
    CHECK(rig.runtime.route_event(left_button(edge::PRESS)));
    rig.frame();
    CHECK(first_fill(rig) == 0xffff0000u);
}

TEST_CASE("slider - ratio changes use the owning player and the cause of either input") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"nextNodeId":4,"nextMemberId":4,"contract":{"name":"Meter","properties":[
{"id":1,"name":"Health","kind":"FLOAT","default":0.1},
{"id":2,"name":"MaxHealth","kind":"FLOAT","default":0.5,"direction":"shared"}],
"events":[{"id":3,"name":"Settled"}]},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "slider", {20.0f, 20.0f, 220.0f, 20.0f});
    source += "," + fixed_node(3, "slider", {20.0f, 70.0f, 220.0f, 20.0f});
    source += R"(]},"bindings":[
{"node":2,"prop":"value","source":"Health","convert":[{"ratio":"MaxHealth"}],"mode":"ONE_WAY"},
{"node":3,"prop":"value","source":"MaxHealth","mode":"TWO_WAY"}],
"routes":[{"node":2,"on":"value_changed","do":[{"do":"emit","event":"Settled"}]}]})";
    const auto cooked = rig.documents.cook("meter.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto menu = rig.create_shown(rig.add_context(runtime_test_half(1)));
    rig.subscribe(menu, 2, 1);
    const auto health = [&](f32 level) {
        CONJURE_REQUIRE_OK(rig.runtime.set_value(menu, rig.hud.contract_hash(), 0, value_view::of_float(level)));
    };
    const auto step = [&] {
        CHECK(menu_pad(rig, 1, pad::DPAD_RIGHT));
        CHECK_FALSE(menu_pad(rig, 1, pad::DPAD_RIGHT, edge::RELEASE));
    };
    const auto changed = [&](change_method method) {
        REQUIRE(rig.frame() == 0);
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records.front().event == 2);
        CHECK(rig.records.front().method == method);
        CHECK(rig.records.front().player == 1);
    };
    health(0.25f);
    changed(change_method::SCRIPT);
    step();
    changed(change_method::DIRECT);
    step();
    health(0.125f);
    changed(change_method::INDIRECT);
    CHECK(rig.frame() == 0);
}

TEST_CASE("slider - a shared converted value names its player unless different players contributed") {
    runtime_rig rig = {};
    std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","navigation":"CAPTURE",
"defaultFocus":3,"nextNodeId":5,"nextMemberId":4,"contract":{"name":"Gauge","properties":[
{"id":1,"name":"Amount","kind":"FLOAT","default":0.1,"direction":"shared"},
{"id":2,"name":"Capacity","kind":"FLOAT","default":0.5,"direction":"shared"}],
"events":[{"id":3,"name":"Settled"}]},"root":{"id":1,"type":"panel","children":[)";
    source += fixed_node(2, "slider", {20.0f, 20.0f, 220.0f, 20.0f});
    source += "," + fixed_node(3, "slider", {20.0f, 70.0f, 220.0f, 20.0f});
    source += "," + fixed_node(4, "slider", {20.0f, 120.0f, 220.0f, 20.0f});
    source += R"(]},"bindings":[
{"node":2,"prop":"value","source":"Amount","convert":[{"ratio":"Capacity"}],"mode":"ONE_WAY"},
{"node":3,"prop":"value","source":"Amount","mode":"TWO_WAY"},
{"node":4,"prop":"value","source":"Capacity","mode":"TWO_WAY"}],
"routes":[{"node":2,"on":"value_changed","do":[{"do":"emit","event":"Settled"}]}]})";
    const auto cooked = rig.documents.cook("gauge.ui.json", source);
    const auto loaded = rig.documents.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(loaded);
    rig.hud = loaded.value();
    const auto menu = rig.create_shown();
    rig.subscribe(menu, 2, 1);
    const auto step = [&](u8 player, pad button) {
        CHECK(menu_pad(rig, player, button));
        CHECK_FALSE(menu_pad(rig, player, button, edge::RELEASE));
    };
    const auto changed = [&](u8 player) {
        REQUIRE(rig.frame() == 0);
        REQUIRE(rig.frame() == 1);
        CHECK(rig.records.front().event == 2);
        CHECK(rig.records.front().method == change_method::DIRECT);
        CHECK(rig.records.front().player == player);
    };
    step(1, pad::DPAD_RIGHT);
    changed(1);
    step(1, pad::DPAD_DOWN);
    step(1, pad::DPAD_RIGHT);
    step(0, pad::DPAD_RIGHT);
    changed(PLAYER_ANY);
    step(0, pad::DPAD_RIGHT);
    step(0, pad::DPAD_DOWN);
    step(0, pad::DPAD_RIGHT);
    changed(0);
    step(1, pad::DPAD_RIGHT);
    changed(1);
}
