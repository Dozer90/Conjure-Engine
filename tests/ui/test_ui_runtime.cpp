#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/truetype_builder.h"
#include "text_test_support.h"
#include "ui_paint_support.h"
#include "ui_test_support.h"

#include "conjure/ui/draw_data.h"
#include "conjure/ui/ui_runtime.h"

#include "conjure/core/error.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <stop_token>
#include <string>
#include <vector>

// The game UI runtime (docs/design/19_ui_system.md 4, 8.5, 8.6, 8.8, 10.10, 16.4) driven through its frame steps on
// the HUD fixture: ShowScreen presents at the next step 3, a click on the button raises its declared event for the
// next step 2, subscriptions are fanned out at step 2 and released with their instance, values check the facade's
// contract hash, and the push rule holds: an idle frame evaluates nothing, a write evaluates exactly its dependents
// and an equal write publishes nothing.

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
            [[nodiscard]] instance_handle create() {
                const core::result<instance_handle> created = runtime.create_instance(GAME_CONTEXT, hud);
                REQUIRE(created.has_value());
                return created.value();
            }

            instance_handle create_shown() {
                const instance_handle instance = create();
                REQUIRE(runtime.show_screen(instance).has_value());
                frame();
                return instance;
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
        CHECK(delivery.player == PLAYER_ANY);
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
            });
            helper.join();
        }
        CHECK(wrongThread.load() == 7);
        CHECK(rig.runtime.is_alive(hud));
        CHECK(rig.runtime.game_context().dirty_instances().empty());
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
