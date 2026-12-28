#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"

#include "conjure/core/error.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/ui/context.h"

#include <array>
#include <atomic>
#include <limits>
#include <stop_token>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

namespace {

    constexpr member_index CONTEXT_TEST_SCORE = 0;
    constexpr member_index CONTEXT_TEST_TITLE = 1;
    constexpr member_index CONTEXT_TEST_VOLUME = 2;     // OUTPUT

    const std::array<member_layout, 3> CONTEXT_TEST_MEMBERS = {
      member_layout{.defaultValue = value_view::of_int(0)},
      member_layout{.defaultValue = value_view::of_string("Title")},
      member_layout{.defaultValue = value_view::of_float(0.5f), .direction = member_direction::OUTPUT},
    };

    instance_desc context_test_desc() {
        return {.document = assets::asset_id(1, 2), .contractHash = 7, .members = CONTEXT_TEST_MEMBERS};
    }

    class context_test_sink final : public change_sink {
        public:
            std::vector<published_change> changes = {};

        public:
            void on_published(const published_change &change) override {
                changes.push_back(change);
            }
    };

    instance_handle context_test_create(ui_context &context) {
        core::result<instance_handle> created = context.create_instance(context_test_desc());
        REQUIRE(created.has_value());
        return created.value();
    }

    core::result<void> context_test_backend(
      ui_context &context,
      instance_handle instance,
      member_index member,
      const value_view &value
    ) {
        return context.stage(instance, member, value, change_origin::BACKEND, {});
    }

    /// <summary>
    /// A sink that breaks the rule: it writes back to the context and creates an instance from inside publish.
    /// </summary>
    class context_test_reentrant_sink final : public change_sink {
        public:
            ui_context *context = nullptr;
            core::result<void> staged = core::result<void>::success();
            bool created = true;

        public:
            void on_published(const published_change &change) override {
                const value_view text = value_view::of_string("x");
                staged = context_test_backend(*context, change.instance, CONTEXT_TEST_TITLE, text);
                created = context->create_instance(context_test_desc()).has_value();
            }
    };
}

TEST_SUITE("ui/context") {

    TEST_CASE("ui_context - created instances are alive and their handles name the context") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        CHECK(hud.is_valid());
        CHECK(hud.context() == GAME_CONTEXT);
        CHECK(context.is_alive(hud));
        CHECK(context.instance_count() == 1);
        const ui_instance &instance = CONJURE_REQUIRE_NOT_NULL(context.find(hud));
        CHECK(instance.contract_hash() == 7);
        CHECK(instance.context() == GAME_CONTEXT);
    }

    TEST_CASE("ui_context - a destroyed instance's handle stays dead when its slot is reused") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle first = context_test_create(context);
        CONJURE_REQUIRE_OK(context.destroy_instance(first));
        CHECK_FALSE(context.is_alive(first));
        CHECK(context.find(first) == nullptr);
        CONJURE_CHECK_ERROR(context.destroy_instance(first), ui_error::INSTANCE_NOT_ALIVE);
        CONJURE_CHECK_ERROR(context_test_backend(context, first, CONTEXT_TEST_SCORE, value_view::of_int(1)),
          ui_error::INSTANCE_NOT_ALIVE);
        CONJURE_CHECK_ERROR(context.read(first, CONTEXT_TEST_SCORE), ui_error::INSTANCE_NOT_ALIVE);

        const instance_handle second = context_test_create(context);
        CHECK(second.slot() == first.slot());
        CHECK(second.generation != first.generation);
        CHECK(context.is_alive(second));
        CHECK_FALSE(context.is_alive(first));
    }

    TEST_CASE("ui_context - handles of another context, forged handles and the null handle are never alive") {
        ui_context game(GAME_CONTEXT, {});
        ui_context other(static_cast<context_id>(2), {});
        const instance_handle inGame = context_test_create(game);
        const instance_handle inOther = context_test_create(other);
        CHECK(inGame.slot() == inOther.slot());
        CHECK(inGame.generation == inOther.generation);
        CHECK_FALSE(game.is_alive(inOther));
        CHECK_FALSE(other.is_alive(inGame));
        CHECK_FALSE(game.is_alive({}));
        CHECK_FALSE(game.is_alive({.index = inGame.index, .generation = inGame.generation + 1}));
        CHECK_FALSE(game.is_alive({.index = inGame.index + 1, .generation = inGame.generation}));
        CHECK_FALSE(game.is_alive(instance_handle::from_u64(~0ull)));
        CONJURE_CHECK_ERROR(game.destroy_instance(inOther), ui_error::INSTANCE_NOT_ALIVE);
        CHECK(other.is_alive(inOther));
    }

    TEST_CASE("ui_context - the 4097th live instance is refused with LIMIT_REACHED") {
        ui_context context(GAME_CONTEXT, {});
        const instance_desc empty = {.document = assets::asset_id(1, 1)};
        instance_handle last = {};
        for (u32 count = 0; count < MAX_INSTANCES_PER_CONTEXT; ++count) {
            core::result<instance_handle> created = context.create_instance(empty);
            REQUIRE(created.has_value());
            last = created.value();
        }
        CHECK(context.instance_count() == MAX_INSTANCES_PER_CONTEXT);
        CONJURE_CHECK_ERROR(context.create_instance(empty), ui_error::LIMIT_REACHED);
        CONJURE_REQUIRE_OK(context.destroy_instance(last));
        CONJURE_CHECK_OK(context.create_instance(empty));
        context.destroy_all_instances();
        CHECK(context.instance_count() == 0);
    }

    TEST_CASE("ui_context - registrations name live instances and refuse a taken name") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle gameplay = context_test_create(context);
        const instance_handle pause = context_test_create(context);
        CONJURE_REQUIRE_OK(context.register_instance("Gameplay", gameplay));
        CONJURE_REQUIRE_OK(context.register_instance("Hud", gameplay));
        CHECK(context.find_registered("Gameplay") == gameplay);
        CHECK(context.find_registered("Hud") == gameplay);
        CHECK_FALSE(context.find_registered("Pause").is_valid());

        CONJURE_CHECK_ERROR(context.register_instance("Gameplay", pause), ui_error::ALREADY_REGISTERED);
        CHECK(context.find_registered("Gameplay") == gameplay);
        CONJURE_CHECK_ERROR(context.register_instance("", pause), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(context.register_instance("Pause", {}), ui_error::INSTANCE_NOT_ALIVE);

    }

    TEST_CASE("ui_context - destroying an instance drops its registrations") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle gameplay = context_test_create(context);
        const instance_handle pause = context_test_create(context);
        CONJURE_REQUIRE_OK(context.register_instance("Gameplay", gameplay));
        CONJURE_REQUIRE_OK(context.register_instance("Pause", pause));
        CONJURE_REQUIRE_OK(context.destroy_instance(gameplay));
        CHECK_FALSE(context.find_registered("Gameplay").is_valid());
        CHECK(context.find_registered("Pause") == pause);
        CONJURE_CHECK_OK(context.register_instance("Gameplay", pause));
    }

    TEST_CASE("ui_context - a read returns the staged value at once, the frontend sees it after publication") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_TITLE, value_view::of_string("Wave 2")));
        const core::result<value_view> staged = context.read(hud, CONTEXT_TEST_TITLE);
        REQUIRE(staged.has_value());
        CHECK(staged.value().as_string() == "Wave 2");
        const ui_instance &instance = CONJURE_REQUIRE_NOT_NULL(context.find(hud));
        CHECK(instance.store().read_published(CONTEXT_TEST_TITLE).as_string() == "Title");
        CONJURE_CHECK_ERROR(context.read(hud, 9), ui_error::UNKNOWN_MEMBER);
        CONJURE_CHECK_ERROR(context_test_backend(context, hud, CONTEXT_TEST_VOLUME, value_view::of_float(1.0f)),
          ui_error::READ_ONLY);

        context_test_sink sink = {};
        CHECK(context.publish(1, sink) == 1);
        CHECK(instance.store().read_published(CONTEXT_TEST_TITLE).as_string() == "Wave 2");
    }

    TEST_CASE("ui_context - publication visits the dirty instances in the order of their first write") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle first = context_test_create(context);
        const instance_handle second = context_test_create(context);
        const instance_handle untouched = context_test_create(context);
        CONJURE_REQUIRE_OK(context_test_backend(context, second, CONTEXT_TEST_SCORE, value_view::of_int(1)));
        CONJURE_REQUIRE_OK(context_test_backend(context, first, CONTEXT_TEST_SCORE, value_view::of_int(2)));
        CONJURE_REQUIRE_OK(context_test_backend(context, second, CONTEXT_TEST_TITLE, value_view::of_string("B")));
        REQUIRE(context.dirty_instances().size() == 2);
        CHECK(context.dirty_instances()[0] == second);
        CHECK(context.dirty_instances()[1] == first);

        context_test_sink sink = {};
        CHECK(context.publish(1, sink) == 3);
        CHECK(context.dirty_instances().empty());
        REQUIRE(sink.changes.size() == 3);
        CHECK(sink.changes[0].instance == second);
        CHECK(sink.changes[1].instance == second);
        CHECK(sink.changes[2].instance == first);
        for (const published_change &change : sink.changes) {
            CHECK(change.instance != untouched);
        }
    }

    TEST_CASE("ui_context - an idle frame visits no instance") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        ui_instance &instance = CONJURE_REQUIRE_NOT_NULL(context.find(hud));
        // A frontend write leaves CHANGED set until the instance's next publication: if the idle frame visited the
        // instance, the flag would clear.
        CONJURE_REQUIRE_OK(instance.store().write_frontend(1, CONTEXT_TEST_VOLUME, value_view::of_float(0.9f), {}));
        context_test_sink sink = {};
        CHECK(context.publish(1, sink) == 0);
        CHECK(sink.changes.empty());
        CHECK(instance.store().flags(CONTEXT_TEST_VOLUME) == member_flags::CHANGED);
    }

    TEST_CASE("ui_context - a value staged straight into a store does not keep the instance off the dirty list") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        ui_instance &instance = CONJURE_REQUIRE_NOT_NULL(context.find(hud));
        CONJURE_REQUIRE_OK(instance.store().stage(CONTEXT_TEST_SCORE, value_view::of_int(3), change_origin::BACKEND,
          {}));
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_TITLE, value_view::of_string("New")));
        REQUIRE(context.dirty_instances().size() == 1);
        CHECK(context.dirty_instances()[0] == hud);
        context_test_sink sink = {};
        CHECK(context.publish(1, sink) == 2);
        CHECK(context.dirty_instances().empty());

        // The next frame's first write lists the instance again.
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_SCORE, value_view::of_int(4)));
        CHECK(context.dirty_instances().size() == 1);
        CHECK(context.publish(2, sink) == 1);
    }

    TEST_CASE("ui_context - a write to an instance destroyed before publication is dropped") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle doomed = context_test_create(context);
        const instance_handle kept = context_test_create(context);
        CONJURE_REQUIRE_OK(context_test_backend(context, doomed, CONTEXT_TEST_SCORE, value_view::of_int(1)));
        CONJURE_REQUIRE_OK(context_test_backend(context, kept, CONTEXT_TEST_SCORE, value_view::of_int(2)));
        CONJURE_REQUIRE_OK(context.destroy_instance(doomed));
        context_test_sink sink = {};
        CHECK(context.publish(1, sink) == 1);
        REQUIRE(sink.changes.size() == 1);
        CHECK(sink.changes[0].instance == kept);
    }

    TEST_CASE("ui_context - step-2 writes publish as one group in one publication") {
        // Acceptance 8's publication half: related writes of step 2, across members and instances, stay invisible
        // to the frontend until step 3 publishes them all together.
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        const instance_handle scoreboard = context_test_create(context);
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_SCORE, value_view::of_int(100)));
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_TITLE, value_view::of_string("Win")));
        CONJURE_REQUIRE_OK(context_test_backend(context, scoreboard, CONTEXT_TEST_SCORE, value_view::of_int(100)));
        const ui_instance &hudInstance = CONJURE_REQUIRE_NOT_NULL(context.find(hud));
        const ui_instance &boardInstance = CONJURE_REQUIRE_NOT_NULL(context.find(scoreboard));
        CHECK(hudInstance.store().read_published(CONTEXT_TEST_SCORE).as_int() == 0);
        CHECK(hudInstance.store().read_published(CONTEXT_TEST_TITLE).as_string() == "Title");
        CHECK(boardInstance.store().read_published(CONTEXT_TEST_SCORE).as_int() == 0);

        context_test_sink sink = {};
        CHECK(context.publish(4, sink) == 3);
        CHECK(sink.changes.size() == 3);
        CHECK(hudInstance.store().read_published(CONTEXT_TEST_SCORE).as_int() == 100);
        CHECK(hudInstance.store().read_published(CONTEXT_TEST_TITLE).as_string() == "Win");
        CHECK(boardInstance.store().read_published(CONTEXT_TEST_SCORE).as_int() == 100);
        CHECK(hudInstance.store().last_change_frame(CONTEXT_TEST_SCORE) == 4);
        CHECK(boardInstance.store().last_change_frame(CONTEXT_TEST_SCORE) == 4);
    }

    TEST_CASE("ui_context - a sink that stages or creates inside publish asserts and is refused") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        context_test_reentrant_sink sink = {};
        sink.context = &context;
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_SCORE, value_view::of_int(1)));
        u32 changed = 0;
        {
            // Both calls assert, then refuse; only the asserts depend on the build.
#if CONJURE_ASSERTS_ENABLED
            testing::expect_assert asserts = {};
#endif
            changed = context.publish(1, sink);
#if CONJURE_ASSERTS_ENABLED
            CHECK(asserts.count() == 2);
#endif
        }
        CHECK(changed == 1);
        CONJURE_CHECK_ERROR(sink.staged, core::error_code::INVALID_STATE);
        CHECK_FALSE(sink.created);
        CHECK(context.instance_count() == 1);
        CHECK(context.dirty_instances().empty());

        // After publish the same calls are accepted again.
        CONJURE_CHECK_OK(context_test_backend(context, hud, CONTEXT_TEST_TITLE, value_view::of_string("y")));
        CHECK(context.dirty_instances().size() == 1);
    }

    TEST_CASE("ui_context - a steady frame of staging and publishing allocates nothing") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        const instance_handle board = context_test_create(context);
        context_test_sink sink = {};
        sink.changes.reserve(32);
        CONJURE_REQUIRE_OK(context_test_backend(context, hud, CONTEXT_TEST_SCORE, value_view::of_int(1)));
        CONJURE_REQUIRE_OK(context_test_backend(context, board, CONTEXT_TEST_SCORE, value_view::of_int(1)));
        CHECK(context.publish(1, sink) == 2);
        sink.changes.clear();
        CONJURE_CHECK_NO_ALLOCATIONS({
            for (i32 frame = 0; frame < 8; ++frame) {
                (void)context_test_backend(context, hud, CONTEXT_TEST_SCORE, value_view::of_int(frame + 2));
                (void)context_test_backend(context, board, CONTEXT_TEST_SCORE, value_view::of_int(frame + 2));
                (void)context.publish(static_cast<u64>(frame) + 2, sink);
            }
        });
        CHECK(sink.changes.size() == 16);
    }

    TEST_CASE("ui_context - calls from a thread that does not own the context fail with WRONG_THREAD") {
        ui_context context(GAME_CONTEXT, {});
        const instance_handle hud = context_test_create(context);
        std::atomic<u32> wrongThread = 0;
        {
            core::jobs::dedicated_thread helper("ui-context-test", [&](std::stop_token) {
                const auto count = [&wrongThread](bool refused) {
                    if (refused) {
                        ++wrongThread;
                    }
                };
                count(testing::has_error(context.create_instance(context_test_desc()), ui_error::WRONG_THREAD));
                count(testing::has_error(context_test_backend(context, hud, CONTEXT_TEST_SCORE, value_view::of_int(1)),
                  ui_error::WRONG_THREAD));
                count(testing::has_error(context.read(hud, CONTEXT_TEST_SCORE), ui_error::WRONG_THREAD));
                count(testing::has_error(context.register_instance("Hud", hud), ui_error::WRONG_THREAD));
                count(testing::has_error(context.destroy_instance(hud), ui_error::WRONG_THREAD));
                count(!context.is_owner_thread());
            });
            helper.join();
        }
        CHECK(wrongThread.load() == 6);
        CHECK(context.is_owner_thread());
        CHECK(context.is_alive(hud));
        CHECK(context.instance_count() == 1);
        CHECK(context.dirty_instances().empty());
        CHECK_FALSE(context.find_registered("Hud").is_valid());
    }

    TEST_CASE("ui_context - an empty surface keeps the last non-empty one for layout") {
        ui_context context(GAME_CONTEXT, {});
        CHECK(context.surface_is_empty());
        CHECK_FALSE(context.has_layout_surface());
        CHECK(context.scale() == 0.0f);

        const math::rect full = {.min = math::vec2(0.0f), .max = math::vec2(1920.0f, 1080.0f)};
        context.set_surface(full);
        CHECK(context.has_layout_surface());
        CHECK(context.layout_surface().max == full.max);
        CHECK(context.scale() == 1.0f);

        context.set_surface({});
        CHECK(context.surface_is_empty());
        CHECK(context.has_layout_surface());
        CHECK(context.layout_surface().max == full.max);
        CHECK(context.scale() == 1.0f);
    }

    TEST_CASE("ui_context - MATCH_MIN scales by the smaller axis ratio") {
        ui_context context(GAME_CONTEXT, {});
        context.set_surface({.min = math::vec2(0.0f), .max = math::vec2(3840.0f, 1080.0f)});
        CHECK(context.scale() == 1.0f);
        context.set_surface({.min = math::vec2(0.0f), .max = math::vec2(960.0f, 1080.0f)});
        CHECK(context.scale() == 0.5f);
        context.set_surface({.min = math::vec2(100.0f, 100.0f), .max = math::vec2(3940.0f, 2260.0f)});
        CHECK(context.scale() == 2.0f);
    }

    TEST_CASE("ui_context - MATCH_HEIGHT scales by the height alone, PHYSICAL by the OS scale alone") {
        struct policy_row {
            math::vec2 surface = math::vec2(0.0f);
            f32 matchMin = 0.0f;
            f32 matchHeight = 0.0f;
        };
        const std::array<policy_row, 4> rows = {{
          {{1920.0f, 1080.0f}, 1.0f, 1.0f},
          {{3840.0f, 1080.0f}, 1.0f, 1.0f},         // 32:9: the width grows, the height stays
          {{1440.0f, 1080.0f}, 0.75f, 1.0f},        // 4:3
          {{1280.0f, 540.0f}, 0.5f, 0.5f},
        }};
        for (const policy_row &row : rows) {
            CAPTURE(row.surface.x);
            CAPTURE(row.surface.y);
            context_desc desc = {};
            desc.surface = {.min = {10.0f, 20.0f}, .max = math::vec2(10.0f, 20.0f) + row.surface};
            CHECK(ui_context(GAME_CONTEXT, desc).scale() == doctest::Approx(row.matchMin));
            desc.scalePolicy = scale_policy::MATCH_HEIGHT;
            CHECK(ui_context(GAME_CONTEXT, desc).scale() == doctest::Approx(row.matchHeight));
            desc.scalePolicy = scale_policy::PHYSICAL;
            CHECK(ui_context(GAME_CONTEXT, desc).scale() == 1.0f);
            desc.contentScale = 1.5f;
            CHECK(ui_context(GAME_CONTEXT, desc).scale() == 1.5f);
        }

        context_desc desc = {};
        desc.scalePolicy = scale_policy::PHYSICAL;
        ui_context context(GAME_CONTEXT, desc);
        CHECK(context.scale() == 0.0f);         // no surface yet
        context.set_surface({.min = math::vec2(0.0f), .max = math::vec2(800.0f, 600.0f)});
        context.set_content_scale(1.25f);
        CHECK(context.scale() == 1.25f);
        for (const f32 refused : {0.0f, -2.0f, std::numeric_limits<f32>::quiet_NaN(),
                                  std::numeric_limits<f32>::infinity()}) {
            context.set_content_scale(refused);
            context.set_scaling(scale_policy::MATCH_MIN, math::vec2(1920.0f, refused));
            CHECK(context.scale() == 1.25f);
        }
    }

    TEST_CASE("ui_context - a safe area keeps no inset below 0") {
        context_desc desc = {};
        desc.safeArea = {.left = 8.0f, .top = -4.0f};
        ui_context context(GAME_CONTEXT, desc);
        CHECK(context.desc().safeArea == insets{.left = 8.0f});
        context.set_safe_area({.top = 5.0f, .right = std::numeric_limits<f32>::quiet_NaN(), .bottom = 6.0f});
        CHECK(context.desc().safeArea == insets{.top = 5.0f, .bottom = 6.0f});
    }

    TEST_CASE("ui_context - reset starts over: the instances are gone, and so is the old surface") {
        ui_context context(GAME_CONTEXT, {});
        context.set_surface({.min = math::vec2(0.0f), .max = math::vec2(1920.0f, 1080.0f)});
        const core::result<instance_handle> before = context.create_instance({});
        CONJURE_REQUIRE_OK(before);
        CONJURE_REQUIRE_OK(context.register_instance("Hud", before.value()));

        context_desc desc = {};
        desc.owningPlayer = 2;
        context.reset(desc);
        CHECK(context.desc().owningPlayer == 2);
        CHECK(context.instance_count() == 0);
        CHECK_FALSE(context.find_registered("Hud").is_valid());
        CHECK_FALSE(context.has_layout_surface());
        CHECK(context.scale() == 0.0f);
        const core::result<instance_handle> after = context.create_instance({});
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value().slot() == before.value().slot());
        CHECK_FALSE(context.is_alive(before.value()));
        CHECK(context.is_alive(after.value()));
    }

    TEST_CASE("ui_context - a context created with a surface uses it at once") {
        context_desc desc = {};
        desc.surface = {.min = math::vec2(0.0f), .max = math::vec2(1280.0f, 720.0f)};
        const ui_context context(GAME_CONTEXT, desc);
        CHECK(context.has_layout_surface());
        CHECK(context.id() == GAME_CONTEXT);
        CHECK(context.desc().owningPlayer == PLAYER_ANY);
        CHECK(context.desc().scalePolicy == scale_policy::MATCH_MIN);
        CHECK(context.scale() == doctest::Approx(1280.0f / 1920.0f));
    }
}
