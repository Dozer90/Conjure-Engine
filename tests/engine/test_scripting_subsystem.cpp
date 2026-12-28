#include "conjure/testing/doctest.h"

#include "conjure/testing/fake_ui_router.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/project.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/key.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/null_script_host.h"
#include "conjure/scripting/script_assets.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_host.h"
#include "conjure/scripting/script_runtime.h"
#include "engine/subsystems/scripting_subsystem.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
    #include "conjure/physics/contact_events.h"
    #include "conjure/physics/physics_world.h"
#endif

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// scripting_subsystem (docs/design/06_engine_loop.md 3.4 steps 14 and 17, D12, R27, R29): the runtime over the
// null host, the frame block written every frame from engine_time and the input snapshot, the contact to
// collision conversion and its STAY gate, the error paths of a missing runtime, and the headless opt-in: a headless
// run of a scripted project starts the runtime only with --scripting and says so when it does not. Inactive
// scripts sleep (code sweep W3-CS-L4): the subsystem hands the scene's two activity tags to the runtime, so
// scene::set_enabled reaches the scripts of a whole subtree.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    [[nodiscard]] scripting_subsystem *find_scripting_subsystem(application &app) {
        for (const std::unique_ptr<engine_subsystem> &subsystem : app.subsystems()) {
            if (subsystem->name() == "scripting") {
                return dynamic_cast<scripting_subsystem *>(subsystem.get());
            }
        }
        return nullptr;
    }

    [[nodiscard]] engine_config null_host_config() {
        engine_config config = engine_test::inline_config();
        config.scripting.enabled = true;
        config.scripting.required = true;
        config.scripting.useNullHost = true;
        config.scripting.hotReload = false;
        return config;
    }

    constexpr std::string_view HEADLESS_HINT = "unless --scripting is given";
    constexpr std::string_view PLAIN_DISABLED = "scripting: disabled by configuration";

    constexpr std::string_view SLEEPER = "Game.Sleeper";
    constexpr std::string_view BUMPER = "Game.Bumper";

    /// <summary>
    /// The null host behind the application's runtime (null_host_config).
    /// </summary>
    [[nodiscard]] scripting::null_script_host &null_host_of(scripting::script_runtime &runtime) {
        REQUIRE(runtime.host().backend() == scripting::script_backend::NULL_HOST);
        return static_cast<scripting::null_script_host &>(runtime.host());
    }

    /// <summary>
    /// A fake class for the null host with the given callbacks and no fields.
    /// </summary>
    [[nodiscard]] scripting::script_class_info fake_class(
      std::string_view fullName,
      std::initializer_list<scripting::script_callback> callbacks
    ) {
        scripting::script_class_info info = {};
        info.fullName = std::string(fullName);
        info.hash = scripting::script_name_hash(fullName);
        for (const scripting::script_callback callback : callbacks) {
            info.callbackMask = static_cast<u16>(info.callbackMask | scripting::callback_bit(callback));
        }
        return info;
    }

    /// <summary>
    /// Game.Sleeper: UPDATE, ENABLE and DISABLE.
    /// </summary>
    [[nodiscard]] scripting::script_class_info sleeper_class() {
        return fake_class(
          SLEEPER,
          {scripting::script_callback::UPDATE, scripting::script_callback::ENABLE, scripting::script_callback::DISABLE}
        );
    }

    /// <summary>
    /// Adds one script of the class to the entity (default fields); the instance exists after the next flush.
    /// </summary>
    [[nodiscard]] scripting::script_entry_id add_fake_script(
      scripting::script_runtime &runtime,
      ecs::entity entity,
      std::string_view fullName
    ) {
        const scripting::script_entry_id id = runtime.add_script(entity, scripting::script_name_hash(fullName), {});
        REQUIRE(id.is_valid());
        return id;
    }

    /// <summary>
    /// The scene as scene_serializer::save_scene writes it.
    /// </summary>
    [[nodiscard]] std::string saved_scene(const scene::scene &source) {
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(source, out));
        return out.finish();
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    /// <summary>
    /// A root entity with a box collider and a rigid body at 'position': static ground 20 x 1 x 20, or a dynamic
    /// unit box that never sleeps. The physics subsystem creates the body at the next frame.
    /// </summary>
    [[nodiscard]] ecs::entity spawn_box(
      scene::scene &target,
      std::string_view name,
      const math::vec3 &position,
      bool staticGround
    ) {
        const core::result<ecs::entity> created = target.create_entity(core::string_id(name));
        CONJURE_REQUIRE_OK(created);
        scene::local_transform pose = {};
        pose.position = position;
        CONJURE_REQUIRE_OK(target.set_local_transform(created.value(), pose));
        physics::rigid_body body = {};
        physics::box_collider shape = {};
        if (staticGround) {
            body.motionType = physics::motion_type::STATIC;
            shape.halfExtents = math::vec3(10.0f, 0.5f, 10.0f);
        } else {
            body.flags = physics::rigid_body_flags::NONE;
        }
        CONJURE_REQUIRE_OK(target.world().add<physics::rigid_body>(created.value(), body));
        CONJURE_REQUIRE_OK(target.world().add<physics::box_collider>(created.value(), shape));
        return created.value();
    }

    /// <summary>
    /// The COLLISION_STAY events among 'events'.
    /// </summary>
    [[nodiscard]] usize count_stays(std::span<const scripting::collision_event> events) {
        usize stays = 0;
        for (const scripting::collision_event &event : events) {
            if (event.kind == scripting::collision_kind::COLLISION_STAY) {
                ++stays;
            }
        }
        return stays;
    }
#endif

    /// <summary>
    /// One archive entity of a scene file carrying one Game.Sleeper script: a name, a guid and, for a child, the
    /// archive index of its parent.
    /// </summary>
    [[nodiscard]] std::string scripted_archive_entity(std::string_view name, u32 guidIndex, i32 parentIndex) {
        const u64 sleeperHash = scripting::script_name_hash(SLEEPER);
        std::string text = std::format(
          "{{\"components\":{{\"conjure.scene.name\":{{\"value\":\"{}\"}},"
          "\"conjure.scene.guid\":{{\"value\":\"00000000-0000-4000-8000-{:012x}\"}},"
          "\"conjure.scripting.script_component\":{{\"scripts\":[{{\"class\":\"{}\",\"hash\":{},\"fields\":{{}}}}]}}",
          name,
          guidIndex,
          SLEEPER,
          sleeperHash
        );
        if (parentIndex >= 0) {
            text += std::format(",\"conjure.scene.parent\":{{\"value\":{},\"siblingIndex\":0}}", parentIndex);
        }
        return text + "}}";
    }

    /// <summary>
    /// A scene file with a scripted root and a scripted child, both named after 'prefix' (guids from 'guidBase').
    /// </summary>
    [[nodiscard]] std::string scripted_scene_text(std::string_view prefix, u32 guidBase) {
        const std::string root = std::string(prefix) + "Root";
        const std::string child = std::string(prefix) + "Child";
        return std::format(
          "{{\"format\":\"conjure.scene\",\"version\":1,\"name\":\"{}\",\"settings\":{{}},"
          "\"roots\":[\"00000000-0000-4000-8000-{:012x}\"],\"archive\":{{\"entities\":[{},{}]}}}}",
          prefix,
          guidBase,
          scripted_archive_entity(root, guidBase, -1),
          scripted_archive_entity(child, guidBase + 1, 0)
        );
    }

    /// <summary>
    /// The managed slots of the live Sleeper instances of a loaded scene's entities (root, then child).
    /// </summary>
    [[nodiscard]] std::vector<i32> live_slots_of(
      scripting::script_runtime &runtime,
      const scene::scene &active,
      std::string_view prefix
    ) {
        std::vector<i32> slots = {};
        for (const std::string_view suffix : {std::string_view("Root"), std::string_view("Child")}) {
            std::vector<ecs::entity> found = {};
            active.find_by_name(core::string_id(std::string(prefix) + std::string(suffix)), found);
            REQUIRE(found.size() == 1);
            const std::vector<scripting::script_entry_id> ids = runtime.scripts_of(found[0]);
            REQUIRE(ids.size() == 1);
            const scripting::script_entry *entry = runtime.entry(ids[0]);
            REQUIRE(entry != nullptr);
            REQUIRE(entry->is_live());
            slots.push_back(entry->managedSlot);
        }
        return slots;
    }

    /// <summary>
    /// How many destroy records of the null host name the slot.
    /// </summary>
    [[nodiscard]] usize destroys_of(const scripting::null_script_host &host, i32 slot) {
        using destroy_record = scripting::null_host_recorder::destroy_record;
        const std::vector<destroy_record> &destroys = host.recorder().destroys();
        return static_cast<usize>(std::count_if(destroys.begin(), destroys.end(), [slot](const destroy_record &record) {
            return record.slot == slot && record.callOnDestroy;
        }));
    }

    /// <summary>
    /// The descriptor conjure_runtime would build for the arguments, over a base that picks the null script
    /// host (the merge never touches useNullHost), so the cases run where no .NET runtime is installed.
    /// </summary>
    [[nodiscard]] application_desc null_host_desc(const std::vector<std::string_view> &arguments) {
        engine_config base = engine_config::defaults();
        base.scripting.useNullHost = true;
        core::result<application_desc> desc =
          application_desc::from_command_line(std::span<const std::string_view>(arguments), base);
        CONJURE_REQUIRE_OK(desc);
        return std::move(desc).value();
    }
}

TEST_SUITE("engine/scripting_subsystem") {

    TEST_CASE("scripting_subsystem - the null host runtime initialises and writes the frame block every frame") {
        log_capture logs = {};
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().scripting != nullptr);
        CHECK(app.context().scripting->status() == scripting::script_host_status::READY);
        CHECK(app.context().scripting->mode() == scripting::script_mode::PLAY);
        CHECK(app.context().components->find(core::string_id("conjure.scripting.script_component")).is_valid());
        scripting_subsystem *subsystem = find_scripting_subsystem(app);
        REQUIRE(subsystem != nullptr);
        CHECK(subsystem->is_initialised());

        const u32 systemsBefore = app.context().scheduler->system_count();
        CHECK(systemsBefore >= 6);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem->frame_blocks_written() == 2);
        const conjure_frame_block &block = app.context().scripting->frame_block();
        CHECK(block.frame_index == 2);
        CHECK(block.delta_time == app.time().deltaTime);
        CHECK(block.fixed_delta_time == app.time().fixedDeltaTime);
        CHECK(block.time_scale == 1.0f);
        CHECK(block.in_play_mode == 1);
        app.shutdown();
        CHECK(app.context().scripting == nullptr);
    }

    TEST_CASE("regression - code sweep F459 each fixed step of a frame sees its own fixed_step_index") {
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scripting::script_runtime *runtime = app.context().scripting;
        REQUIRE(runtime != nullptr);
        scripting::null_script_host &host = null_host_of(*runtime);
        host.add_fake_class(sleeper_class());
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));
        const core::result<ecs::entity> entity = app.context().scenes->active().create_entity(core::string_id("e"));
        CONJURE_REQUIRE_OK(entity);
        static_cast<void>(add_fake_script(*runtime, entity.value(), SLEEPER));
        CONJURE_REQUIRE_OK(app.step_frame());

        struct seen_block {
            scripting::script_phase phase = scripting::script_phase::COUNT;
            f32 deltaTime = 0.0f;
            u32 fixedStepIndex = 0;
        };
        std::vector<seen_block> seen = {};
        host.set_phase_hook([runtime, &seen](scripting::script_phase phase, f32) {
            const conjure_frame_block &block = runtime->frame_block();
            seen.push_back({phase, block.delta_time, block.fixed_step_index});
        });
        const u32 first = static_cast<u32>(app.time().fixedStepIndex);
        app.step_fixed(2);
        CONJURE_REQUIRE_OK(app.step_frame());
        host.set_phase_hook({});
        REQUIRE(app.time().fixedStepsThisFrame == 2);

        REQUIRE(seen.size() == 4);
        CHECK(seen[0].phase == scripting::script_phase::FIXED_UPDATE);
        CHECK(seen[0].fixedStepIndex == first);
        CHECK(seen[0].deltaTime == app.time().fixedDeltaTime);
        CHECK(seen[1].phase == scripting::script_phase::FIXED_UPDATE);
        CHECK(seen[1].fixedStepIndex == first + 1);
        CHECK(seen[1].deltaTime == app.time().fixedDeltaTime);
        CHECK(seen[2].phase == scripting::script_phase::UPDATE);
        CHECK(seen[2].fixedStepIndex == first + 2);
        CHECK(seen[2].deltaTime == app.time().deltaTime);
        CHECK(seen[3].phase == scripting::script_phase::LATE_UPDATE);
        CHECK(seen[3].fixedStepIndex == first + 2);
        CHECK(seen[3].deltaTime == app.time().deltaTime);
        app.shutdown();
    }

    TEST_CASE("scripting_subsystem - fixed input waits for a real step and respects the gameplay boundary") {
        std::vector<conjure_input_block> steps = {};
        fake_ui_router router = {};
        engine_config config = null_host_config();
        config.time.fixedDeltaSeconds = 0.03125f;
        config.time.maxFixedStepsPerFrame = 2;
        application app(engine_test::make_desc(config));
        app.set_ui_event_router(&router);
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.current_ui_event_router() == &router);
        scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().scripting);
        scripting::null_script_host &host = null_host_of(runtime);
        host.add_fake_class(sleeper_class());
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        const auto entity = app.context().scenes->active().create_entity(core::string_id("player"));
        CONJURE_REQUIRE_OK(entity);
        static_cast<void>(add_fake_script(runtime, entity.value(), SLEEPER));
        CONJURE_REQUIRE_OK(app.step_frame());
        router.clear();
        host.set_phase_hook([&](scripting::script_phase phase, f32) {
            if (phase == scripting::script_phase::FIXED_UPDATE) {
                steps.push_back(runtime.frame_block().input);
            }
        });
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        platform::null_backend &events = CONJURE_REQUIRE_NOT_NULL(window.as_null());
        const auto tap = [&](platform::key code) {
            for (const auto action : {platform::button_action::PRESS, platform::button_action::RELEASE}) {
                events.push_event(platform::event(platform::key_event{.keyCode = code, .action = action}));
            }
        };
        constexpr u64 SPACE = u64{1} << static_cast<u32>(platform::key::SPACE);
        const auto queue = [&]() {
            tap(platform::key::SPACE);
            CONJURE_REQUIRE_OK(app.step_frame(0.0));
            REQUIRE(steps.empty());
            REQUIRE(runtime.frame_block().input.keys_pressed[0] == SPACE);
            REQUIRE(runtime.frame_block().input.keys_released[0] == SPACE);
        };
        const auto expectCleared = [&]() {
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
            REQUIRE(steps.size() == 1);
            CHECK(steps[0].keys_pressed[0] == 0);
            CHECK(steps[0].keys_released[0] == 0);
        };

        SUBCASE("Pause discards a waiting tap and a tap while paused") {
            queue();
            app.set_simulation_mode(simulation_mode::PAUSED);
            tap(platform::key::SPACE);
            CONJURE_REQUIRE_OK(app.step_frame());
            app.set_simulation_mode(simulation_mode::RUNNING);
            expectCleared();
        }
        SUBCASE("zero scale discards a waiting tap and a tap at zero scale") {
            queue();
            CONJURE_REQUIRE_OK(app.request_time_scale(0.0f));
            tap(platform::key::SPACE);
            CONJURE_REQUIRE_OK(app.step_frame(0.03125));
            CHECK(runtime.frame_block().input.keys_pressed[0] == SPACE);
            CONJURE_REQUIRE_OK(app.request_time_scale(1.0f));
            expectCleared();
        }
        SUBCASE("Step immediately after Pause sees only fresh input") {
            queue();
            app.set_simulation_mode(simulation_mode::PAUSED);
            tap(platform::key::A);
            expectCleared();
            CHECK(steps[0].keys_pressed[1] != 0);
            CHECK(steps[0].keys_released[1] != 0);
        }
        SUBCASE("restoring the scale before another frame cannot revive old input") {
            queue();
            app.set_time_scale(0.0f);
            app.set_time_scale(1.0f);
            expectCleared();
        }
        SUBCASE("focus loss clears pending presses even when focus returns in the same pump") {
            queue();
            tap(platform::key::SPACE);
            events.simulate_focus(false);
            events.simulate_focus(true);
            expectCleared();
        }
        SUBCASE("Play does not inherit edges from a previous Play or Edit") {
            queue();
            runtime.set_mode(scripting::script_mode::EDIT);
            tap(platform::key::SPACE);
            CONJURE_REQUIRE_OK(app.step_frame(0.0));
            runtime.set_mode(scripting::script_mode::PLAY);
            expectCleared();
        }
        SUBCASE("a game UI press is excluded while an earlier gameplay tap survives") {
            queue();
            router.mConsumeAll = true;
            tap(platform::key::A);
            CONJURE_REQUIRE_OK(app.step_frame(0.0));
            router.mConsumeAll = false;
            app.step_fixed(1);
            CONJURE_REQUIRE_OK(app.step_frame());
            REQUIRE(steps.size() == 1);
            CHECK(steps[0].keys_pressed[0] == SPACE);
            CHECK(steps[0].keys_released[0] == SPACE);
            CHECK(steps[0].keys_pressed[1] == 0);
            CHECK(steps[0].keys_released[1] == 0);
        }
        SUBCASE("a capped frame consumes once and leaves movement and wheel on the frame clock") {
            platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
            input.inject(platform::mouse_move_event{.position = math::vec2(10.0f, 10.0f)});
            input.inject(platform::mouse_scroll_event{.offset = math::vec2(0.0f, 7.0f)});
            queue();
            input.inject(platform::mouse_move_event{.position = math::vec2(14.0f, 8.0f)});
            input.inject(platform::mouse_scroll_event{.offset = math::vec2(0.0f, 2.0f)});
            CONJURE_REQUIRE_OK(app.step_frame(0.125));
            REQUIRE(app.time().droppedFixedTime);
            REQUIRE(steps.size() == 2);
            CHECK(steps[0].keys_pressed[0] == SPACE);
            CHECK(steps[0].keys_released[0] == SPACE);
            CHECK(steps[1].keys_pressed[0] == 0);
            CHECK(steps[1].keys_released[0] == 0);
            for (const auto &step : steps) {
                CHECK(step.mouse_dx == 4.0f);
                CHECK(step.mouse_dy == -2.0f);
                CHECK(step.scroll_y == 2.0f);
            }
            steps.clear();
            expectCleared();
        }
    }

    TEST_CASE("scripting_subsystem - the editor starts the runtime in EDIT mode") {
        engine_config config = null_host_config();
        config.editor = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().scripting != nullptr);
        CHECK(app.context().scripting->mode() == scripting::script_mode::EDIT);
        app.shutdown();
    }

    TEST_CASE("regression - #424 an editor whose .NET does not start keeps the scripts of a scene it saves") {
        // An empty managed folder starts no .NET, whether this machine has a runtime or not.
        temp_directory directory("engine_editor_without_dotnet");
        log_capture logs = {};
        engine_config config = null_host_config();
        config.editor = true;
        config.scripting.required = false;
        config.scripting.useNullHost = false;
        config.scripting.managedDirectory = directory.path();
        config.scripting.gameAssembly = directory.path() / "Game.dll";
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().scripting != nullptr);
        CHECK(logs.contains(core::log_level::WARN, "scripts can't run"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Game.dll"));
        CHECK_FALSE(app.context().scripting->is_assembly_loaded());

        scene::scene_manager &scenes = *app.context().scenes;
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file("scenes/kept.scene.json", scripted_scene_text("Kept", 10)));
        const core::result<scene::scene_id> kept =
          scenes.load_file(files, "scenes/kept.scene.json", scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(kept);
        CONJURE_REQUIRE_OK(app.step_frame());
        const std::string saved = saved_scene(scenes.active());
        CHECK(saved.find(std::format("\"class\":\"{}\"", SLEEPER)) != std::string::npos);
        app.shutdown();
        CHECK(app.context().scripting == nullptr);

        // The game runs without its scripts, as before.
        config.editor = false;
        application game(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(game.initialise());
        CHECK(game.context().scripting == nullptr);
        game.shutdown();
    }

    TEST_CASE("scripting_subsystem - Safe Mode starts no .NET, loads no assembly, and keeps the script components") {
        log_capture logs = {};
        engine_config config = null_host_config();
        config.editor = true;
        config.runsProjectCode = false;
        config.scripting.hotReload = true;
        config.scripting.gameAssembly = "Scripts/bin/Game.dll";
        SUBCASE("asked for the real host") {
            config.scripting.useNullHost = false;
        }
        SUBCASE("asked for the null host") {
        }
        application app(engine_test::make_desc(config));
        // The assembly is not there, and the configuration requires it: the start would fail if it were looked for.
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().scripting != nullptr);
        CHECK(app.context().scripting->backend() == scripting::script_backend::NULL_HOST);
        CHECK_FALSE(app.context().scripting->is_assembly_loaded());
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Game.dll"));

        scene::scene_manager &scenes = *app.context().scenes;
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file("scenes/kept.scene.json", scripted_scene_text("Kept", 10)));
        CONJURE_REQUIRE_OK(scenes.load_file(files, "scenes/kept.scene.json", scene::load_mode::ADDITIVE));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.context().scripting->is_assembly_loaded());
        CHECK(saved_scene(scenes.active()).find(std::format("\"class\":\"{}\"", SLEEPER)) != std::string::npos);
        app.shutdown();
    }

    TEST_CASE("scripting_subsystem - a missing game assembly is fatal when required and a warning otherwise") {
        log_capture logs = {};
        logs.allow_errors();
        engine_config config = null_host_config();
        config.scripting.gameAssembly = "Scripts/bin/Missing.dll";
        application strict(engine_test::make_desc(config));
        CONJURE_CHECK_ERROR(strict.initialise(), engine_error::SCRIPT_ASSEMBLY_LOAD_FAILED);
        CHECK(strict.state() == application_state::CREATED);

        config.scripting.required = false;
        application lenient(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(lenient.initialise());
        CHECK(lenient.context().scripting != nullptr);
        CHECK(logs.contains(core::log_level::WARN, "Missing.dll"));
        lenient.shutdown();
    }

    TEST_CASE("scripting_subsystem - headless_holds_scripts_back names only a headless run of a scripted project") {
        // A scripted project enables scripting and names the game assembly its scripts come from.
        const auto parsed = [](std::string_view scriptingMember) {
            std::string text = R"({"schema_version": 1, "name": "probe")";
            text += scriptingMember;
            text += "}";
            core::result<project> loaded = project::parse(text, std::filesystem::path("."));
            CONJURE_REQUIRE_OK(loaded);
            return std::move(loaded).value();
        };
        const project scripted = parsed(R"(, "scripting": {"enabled": true, "assembly": "Scripts/bin/Game.dll"})");
        const project scriptedByDefault = parsed(R"(, "scripting": {"assembly": "Scripts/bin/Game.dll"})");
        const project unscripted = parsed(R"(, "scripting": {"enabled": false, "assembly": "Scripts/bin/Game.dll"})");
        // Neighbours with no script to hold back: scripting enabled without an assembly, and a project.json
        // without a "scripting" section, which enables scripting by default.
        const project enabledOnly = parsed(R"(, "scripting": {"enabled": true})");
        const project bare = parsed("");
        REQUIRE(bare.description().scripting.enabled);
        REQUIRE(bare.description().scripting.gameAssembly.empty());

        const engine_config headless = engine_config::headless_defaults();
        REQUIRE_FALSE(headless.scripting.enabled);
        CHECK(scripting_subsystem::headless_holds_scripts_back(headless, &scripted));
        CHECK(scripting_subsystem::headless_holds_scripts_back(headless, &scriptedByDefault));
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(headless, &unscripted));
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(headless, &enabledOnly));
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(headless, &bare));
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(headless, nullptr));

        engine_config optedIn = headless;
        optedIn.scripting.enabled = true;
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(optedIn, &scripted));

        engine_config windowed = engine_config::defaults();
        windowed.scripting.enabled = false;
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(windowed, &scripted));

        // The editor's headless mode picks its own script host, so a disabled one there was asked for.
        engine_config editorHeadless = headless;
        editorHeadless.editor = true;
        CHECK_FALSE(scripting_subsystem::headless_holds_scripts_back(editorHeadless, &scripted));
    }

    TEST_CASE("regression - code sweep F075 a headless run of a scripted project starts the runtime with --scripting") {
        // The whole path of `conjure_runtime --project <dir> --headless [--scripting]` short of the process: the
        // merge, then the application. Without the flag in the merge no headless run ever had a script runtime.
        log_capture logs = {};
        temp_directory directory("engine_headless_scripting");
        // The scripted project names a game assembly; the null host loads any file that exists under that name.
        const project scripted = engine_test::write_project(
          directory.path() / "scripted",
          "scripted",
          {},
          R"("scripting": {"enabled": true, "assembly": "Scripts/bin/Game.dll", "hot_reload": false}, )"
          R"("modules": {"engine_plugins": false})"
        );
        CONJURE_REQUIRE_OK(directory.write_text("scripted/Scripts/bin/Game.dll", "stand-in assembly"));
        REQUIRE(scripted.description().scripting.enabled);
        const project unscripted = engine_test::write_project(
          directory.path() / "unscripted",
          "unscripted",
          {},
          R"("scripting": {"enabled": false}, "modules": {"engine_plugins": false})"
        );
        REQUIRE_FALSE(unscripted.description().scripting.enabled);
        // No "scripting" section at all: scripting is enabled by default and there is no script to run.
        const project bare =
          engine_test::write_project(directory.path() / "bare", "bare", {}, R"("modules": {"engine_plugins": false})");
        REQUIRE(bare.description().scripting.enabled);
        const std::string scriptedArgument = (directory.path() / "scripted").string();
        const std::string unscriptedArgument = (directory.path() / "unscripted").string();
        const std::string bareArgument = (directory.path() / "bare").string();

        SUBCASE("--headless --scripting constructs the runtime and writes its frame block") {
            application app(
              null_host_desc({"--project", scriptedArgument, "--headless", "--scripting", "--jobs", "0"})
            );
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE(app.context().scripting != nullptr);
            CHECK(app.context().scripting->status() == scripting::script_host_status::READY);
            CHECK(app.context().scripting->mode() == scripting::script_mode::PLAY);
            scripting_subsystem *subsystem = find_scripting_subsystem(app);
            REQUIRE(subsystem != nullptr);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(subsystem->frame_blocks_written() == 1);
            app.shutdown();
            CHECK_FALSE(logs.contains(HEADLESS_HINT));
            CHECK_FALSE(logs.contains(PLAIN_DISABLED));
        }
        SUBCASE("plain --headless starts without it and the INFO line names the flag") {
            application app(null_host_desc({"--project", scriptedArgument, "--headless", "--jobs", "0"}));
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(app.context().scripting == nullptr);
            CONJURE_REQUIRE_OK(app.step_frame());
            app.shutdown();
            CHECK(logs.contains(core::log_level::INFO, HEADLESS_HINT));
            CHECK_FALSE(logs.contains(PLAIN_DISABLED));
        }
        SUBCASE("a project that disables scripting gets the plain line, and --scripting still wins over it") {
            application off(null_host_desc({"--project", unscriptedArgument, "--headless", "--jobs", "0"}));
            CONJURE_REQUIRE_OK(off.initialise());
            CHECK(off.context().scripting == nullptr);
            off.shutdown();
            CHECK(logs.contains(core::log_level::INFO, PLAIN_DISABLED));
            CHECK_FALSE(logs.contains(HEADLESS_HINT));

            application on(
              null_host_desc({"--project", unscriptedArgument, "--headless", "--scripting", "--jobs", "0"})
            );
            CONJURE_REQUIRE_OK(on.initialise());
            CHECK(on.context().scripting != nullptr);
            on.shutdown();
        }
        SUBCASE("a project without a scripting section has no script to hold back and gets the plain line") {
            application app(null_host_desc({"--project", bareArgument, "--headless", "--jobs", "0"}));
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(app.context().scripting == nullptr);
            app.shutdown();
            CHECK(logs.contains(core::log_level::INFO, PLAIN_DISABLED));
            CHECK_FALSE(logs.contains(HEADLESS_HINT));
        }
    }

    TEST_CASE("regression - #424 a .cs file under assets is a script asset, whether scripts run or not") {
        // It was a file no importer reads, so the Assets panel had no name for it and an import refused it. A run
        // without scripts knows it as well, so a script is never a stray there.
        log_capture logs = {};
        const temp_directory directory("engine_script_asset");
        const project loaded = engine_test::write_project(directory.path() / "project", "scripts");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/enemies/Slime.cs", "class Slime {}\n"));
        application_desc desc = engine_test::make_desc(null_host_config());
        desc.config.projectPath = loaded.root_directory();
        desc.project = loaded;
        bool runs = true;
        SUBCASE("with scripting") {}
        SUBCASE("without scripting") {
            desc.config.scripting.enabled = false;
            desc.config.scripting.required = false;
            runs = false;
        }
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK((app.context().scripting != nullptr) == runs);
        REQUIRE(app.context().assetDatabase != nullptr);
        assets::asset_database &database = *app.context().assetDatabase;
        const std::optional<assets::asset_id> id = database.find_by_path("assets://enemies/Slime.cs");
        REQUIRE(id.has_value());
        const std::optional<assets::asset_record> record = database.find(*id);
        REQUIRE(record.has_value());
        CHECK(record->status == assets::asset_record_status::OK);
        CHECK(record->importerId == scripting::SCRIPT_SOURCE_IMPORTER_ID);
        const std::array<assets::asset_id, 1> script = {*id};
        CONJURE_REQUIRE_OK(database.import(script, *app.context().jobs));
        CHECK(database.type_of(*id) == assets::make_asset_type_id(scripting::SCRIPT_SOURCE_TYPE_NAME));
        CHECK(database.types().find(scripting::SCRIPT_SOURCE_TYPE_NAME) != nullptr);
        app.shutdown();
    }

    TEST_CASE("scripting_subsystem - write_frame_block copies time and input") {
        conjure_frame_block block = {};
        engine_time time = {};
        time.time = 12.5;
        time.unscaledTime = 13.0;
        time.deltaTime = 0.02f;
        time.fixedDeltaTime = 0.01f;
        time.timeScale = 0.5f;
        time.frameIndex = 77;
        time.fixedStepIndex = 154;
        platform::input_state input = {};
        input.keysDown.words[1] = 0x5;
        input.keysPressed.words[0] = 0x8;
        input.mousePosition = math::vec2(3.0f, 4.0f);
        input.mouseDelta = math::vec2(-1.0f, 2.0f);
        input.scrollDelta = math::vec2(0.0f, 1.0f);
        input.mouseButtonsDown = 1;
        input.mouseButtonsPressed = 1;
        input.gamepads[2].connected = true;
        input.gamepads[2].buttonsDown = 0x10;
        input.gamepads[2].axes[3] = 0.75f;

        scripting_subsystem::write_frame_block(block, time, input, game_screen{});
        CHECK(block.time_seconds == 12.5);
        CHECK(block.unscaled_time_seconds == 13.0);
        CHECK(block.delta_time == 0.02f);
        CHECK(block.fixed_delta_time == 0.01f);
        CHECK(block.time_scale == 0.5f);
        CHECK(block.frame_index == 77);
        CHECK(block.fixed_step_index == 154);
        CHECK(block.input.keys_down[1] == 0x5);
        CHECK(block.input.keys_pressed[0] == 0x8);
        CHECK(block.input.keys_released[0] == 0);
        CHECK(block.input.mouse_x == 3.0f);
        CHECK(block.input.mouse_y == 4.0f);
        CHECK(block.input.mouse_dx == -1.0f);
        CHECK(block.input.mouse_dy == 2.0f);
        CHECK(block.input.scroll_y == 1.0f);
        CHECK(block.input.mouse_buttons_down == 1);
        CHECK(block.input.gamepads[2].connected == 1);
        CHECK(block.input.gamepads[2].buttons_down == 0x10);
        CHECK(block.input.gamepads[2].axes[3] == 0.75f);
        CHECK(block.input.gamepads[0].connected == 0);
    }

    TEST_CASE("regression - code sweep W3-CS-L4 the subsystem gives the runtime scene.disabled and scene.inactive") {
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scripting::script_runtime *runtime = app.context().scripting;
        REQUIRE(runtime != nullptr);
        const ecs::component_id disabledTag = app.context().components->id_of<scene::disabled>();
        const ecs::component_id inactiveTag = app.context().components->id_of<scene::inactive>();
        REQUIRE(disabledTag.is_valid());
        REQUIRE(inactiveTag.is_valid());
        const std::span<const ecs::component_id> tags = runtime->activity_tags();
        REQUIRE(tags.size() == 2);
        CHECK(tags[0] == disabledTag);
        CHECK(tags[1] == inactiveTag);
        app.shutdown();
    }

    TEST_CASE("scripting_subsystem - scene::set_enabled in PLAY tells a scripted child once") {
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scripting::script_runtime *runtime = app.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->mode() == scripting::script_mode::PLAY);
        scripting::null_script_host &host = null_host_of(*runtime);
        host.add_fake_class(sleeper_class());
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));

        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> parent = active.create_entity(core::string_id("parent"));
        CONJURE_REQUIRE_OK(parent);
        const core::result<ecs::entity> child = active.create_entity(core::string_id("child"), parent.value());
        CONJURE_REQUIRE_OK(child);
        const scripting::script_entry_id id = add_fake_script(*runtime, child.value(), SLEEPER);
        CONJURE_REQUIRE_OK(app.step_frame());
        const scripting::script_entry *entry = runtime->entry(id);
        REQUIRE(entry != nullptr);
        REQUIRE(entry->is_live());
        const i32 slot = entry->managedSlot;
        CHECK(host.is_slot_active(slot));
        host.reset_recorder();

        // The parent carries no script: the scene's inactive tag on the child is what reaches the runtime.
        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), false));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(host.recorder().activities().size() == 1);
        CHECK(host.recorder().activities()[0].slot == slot);
        CHECK_FALSE(host.recorder().activities()[0].active);
        CHECK(host.recorder().activities()[0].changed);
        CHECK(runtime->entry(id)->has_flag(scripting::script_entry_flags::INACTIVE));
        CHECK_FALSE(host.is_slot_active(slot));

        CONJURE_REQUIRE_OK(active.set_enabled(parent.value(), true));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(host.recorder().activities().size() == 2);
        CHECK(host.recorder().activities()[1].slot == slot);
        CHECK(host.recorder().activities()[1].active);
        CHECK(host.recorder().activities()[1].changed);
        CHECK_FALSE(runtime->entry(id)->has_flag(scripting::script_entry_flags::INACTIVE));
        CHECK(host.is_slot_active(slot));
        app.shutdown();
    }

    TEST_CASE("scripting_subsystem - the saved scene of a disabled scripted entity is unchanged by a Play session") {
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scripting::script_runtime *runtime = app.context().scripting;
        REQUIRE(runtime != nullptr);
        null_host_of(*runtime).add_fake_class(sleeper_class());
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));
        runtime->set_mode(scripting::script_mode::EDIT);

        scene::scene &active = app.context().scenes->active();
        const core::result<ecs::entity> entity = active.create_entity(core::string_id("sleeper"));
        CONJURE_REQUIRE_OK(entity);
        const scripting::script_entry_id id = add_fake_script(*runtime, entity.value(), SLEEPER);
        const std::string before = saved_scene(active);
        REQUIRE(before.find("Game.Sleeper") != std::string::npos);

        // Disabled and enabled again during Play: the scene saved after Play is byte-identical.
        runtime->set_mode(scripting::script_mode::PLAY);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(active.set_enabled(entity.value(), false));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(runtime->entry(id)->has_flag(scripting::script_entry_flags::INACTIVE));
        CONJURE_REQUIRE_OK(active.set_enabled(entity.value(), true));
        CONJURE_REQUIRE_OK(app.step_frame());
        runtime->set_mode(scripting::script_mode::EDIT);
        CHECK(saved_scene(active) == before);

        // Play stopped while the entity is disabled, then enabled again in EDIT mode: the same bytes.
        runtime->set_mode(scripting::script_mode::PLAY);
        CONJURE_REQUIRE_OK(active.set_enabled(entity.value(), false));
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(runtime->entry(id)->has_flag(scripting::script_entry_flags::INACTIVE));
        runtime->set_mode(scripting::script_mode::EDIT);
        CONJURE_REQUIRE_OK(active.set_enabled(entity.value(), true));
        CHECK(saved_scene(active) == before);
        app.shutdown();
    }

    TEST_CASE("regression - code sweep W5-FEATURE-TEST-G an additive unload destroys only that scene's scripts") {
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scripting::script_runtime *runtime = app.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->mode() == scripting::script_mode::PLAY);
        scripting::null_script_host &host = null_host_of(*runtime);
        host.add_fake_class(sleeper_class());
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));

        scene::scene_manager &scenes = *app.context().scenes;
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file("scenes/kept.scene.json", scripted_scene_text("Kept", 10)));
        CONJURE_REQUIRE_OK(files.write_text_file("scenes/dropped.scene.json", scripted_scene_text("Dropped", 20)));
        const core::result<scene::scene_id> kept =
          scenes.load_file(files, "scenes/kept.scene.json", scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(kept);
        const core::result<scene::scene_id> dropped =
          scenes.load_file(files, "scenes/dropped.scene.json", scene::load_mode::ADDITIVE);
        CONJURE_REQUIRE_OK(dropped);
        CONJURE_REQUIRE_OK(app.step_frame());
        const std::vector<i32> keptSlots = live_slots_of(*runtime, scenes.active(), "Kept");
        const std::vector<i32> droppedSlots = live_slots_of(*runtime, scenes.active(), "Dropped");
        host.reset_recorder();

        // OnDestroy must see its entity alive (R29), whichever path destroys the instance.
        ecs::world &world = *app.context().world;
        usize deadInOnDestroy = 0;
        host.set_destroy_hook([&](i32 slot) {
            if (!world.is_alive(ecs::entity::from_u64(host.slot_entity(slot)))) {
                ++deadInOnDestroy;
            }
        });

        SUBCASE("the other scene's instances survive and keep ticking; each unloaded one gets OnDestroy once") {
            CONJURE_REQUIRE_OK(scenes.unload(dropped.value()));
            for (const i32 slot : droppedSlots) {
                CAPTURE(slot);
                CHECK(destroys_of(host, slot) == 1);
            }
            for (const i32 slot : keptSlots) {
                CAPTURE(slot);
                CHECK(destroys_of(host, slot) == 0);
                CHECK(host.is_slot_live(slot));
            }
            const u32 updatesBefore = host.slot_phase_count(keptSlots[0], scripting::script_phase::UPDATE);
            CONJURE_REQUIRE_OK(app.step_frame());
            CONJURE_REQUIRE_OK(app.step_frame());
            for (const i32 slot : keptSlots) {
                CAPTURE(slot);
                CHECK(host.slot_phase_count(slot, scripting::script_phase::UPDATE) == updatesBefore + 2);
            }
            // The scene's entities are gone and no second OnDestroy followed at a later flush.
            CHECK(host.recorder().destroys().size() == droppedSlots.size());
            CHECK(live_slots_of(*runtime, scenes.active(), "Kept") == keptSlots);
        }
        SUBCASE("unloading the last scene destroys every instance") {
            CONJURE_REQUIRE_OK(scenes.unload(dropped.value()));
            CONJURE_REQUIRE_OK(scenes.unload(kept.value()));
            for (const i32 slot : keptSlots) {
                CAPTURE(slot);
                CHECK(destroys_of(host, slot) == 1);
            }
            CHECK(host.live_slot_count() == 0);
        }
        SUBCASE("an entity of no scene record keeps its instance when the last record unloads") {
            // Entities scripts spawn at run time and an unsaved scene's authored entities belong to no record
            // (SCENE_ID_AUTHORED): the last record's unload must leave their instances running.
            const core::result<ecs::entity> spawned = scenes.active().create_entity(core::string_id("Spawned"));
            CONJURE_REQUIRE_OK(spawned);
            const scripting::script_entry_id spawnedId = add_fake_script(*runtime, spawned.value(), SLEEPER);
            CONJURE_REQUIRE_OK(app.step_frame());
            const scripting::script_entry *spawnedEntry = runtime->entry(spawnedId);
            REQUIRE(spawnedEntry != nullptr);
            REQUIRE(spawnedEntry->is_live());
            const i32 spawnedSlot = spawnedEntry->managedSlot;
            host.reset_recorder();
            CONJURE_REQUIRE_OK(scenes.unload(dropped.value()));
            CONJURE_REQUIRE_OK(scenes.unload(kept.value()));
            CHECK(scenes.loaded_scenes().empty());
            for (const i32 slot : keptSlots) {
                CAPTURE(slot);
                CHECK(destroys_of(host, slot) == 1);
            }
            CHECK(destroys_of(host, spawnedSlot) == 0);
            CHECK(host.is_slot_live(spawnedSlot));
            const u32 updatesBefore = host.slot_phase_count(spawnedSlot, scripting::script_phase::UPDATE);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(host.slot_phase_count(spawnedSlot, scripting::script_phase::UPDATE) == updatesBefore + 1);
            // unload_all's final pass over the remaining entities still ends it, once.
            scenes.unload_all();
            CHECK(destroys_of(host, spawnedSlot) == 1);
            CHECK(host.live_slot_count() == 0);
        }
        SUBCASE("an instance spawned under the last scene's root goes with that scene") {
            std::vector<ecs::entity> roots = {};
            scenes.active().find_by_name(core::string_id("KeptRoot"), roots);
            REQUIRE(roots.size() == 1);
            const core::result<ecs::entity> spawned =
              scenes.active().create_entity(core::string_id("SpawnedChild"), roots[0]);
            CONJURE_REQUIRE_OK(spawned);
            const scripting::script_entry_id spawnedId = add_fake_script(*runtime, spawned.value(), SLEEPER);
            CONJURE_REQUIRE_OK(app.step_frame());
            const scripting::script_entry *spawnedEntry = runtime->entry(spawnedId);
            REQUIRE(spawnedEntry != nullptr);
            REQUIRE(spawnedEntry->is_live());
            const i32 spawnedSlot = spawnedEntry->managedSlot;
            CONJURE_REQUIRE_OK(scenes.unload(dropped.value()));
            CHECK(host.is_slot_live(spawnedSlot));
            CONJURE_REQUIRE_OK(scenes.unload(kept.value()));
            CHECK(destroys_of(host, spawnedSlot) == 1);
            CHECK(host.live_slot_count() == 0);
        }
        SUBCASE("unload_all destroys every instance once") {
            scenes.unload_all();
            for (const i32 slot : droppedSlots) {
                CAPTURE(slot);
                CHECK(destroys_of(host, slot) == 1);
            }
            for (const i32 slot : keptSlots) {
                CAPTURE(slot);
                CHECK(destroys_of(host, slot) == 1);
            }
            CHECK(host.live_slot_count() == 0);
        }
        SUBCASE("leaving play still destroys every instance") {
            runtime->set_mode(scripting::script_mode::EDIT);
            CHECK(host.recorder().destroys().size() == keptSlots.size() + droppedSlots.size());
            CHECK(host.live_slot_count() == 0);
        }
        CHECK(deadInOnDestroy == 0);
        host.set_destroy_hook({});
        app.shutdown();
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("scripting_subsystem - convert_contacts maps the four kinds and drops STAY without includeStay") {
        std::vector<physics::contact_event> contacts(5);
        contacts[0].kind = physics::contact_kind::ENTER;
        contacts[0].a.index = 1;
        contacts[0].b.index = 2;
        contacts[0].impulse = 3.0f;
        contacts[0].point = math::vec3(1.0f, 2.0f, 3.0f);
        contacts[1].kind = physics::contact_kind::STAY;
        contacts[2].kind = physics::contact_kind::EXIT;
        contacts[3].kind = physics::contact_kind::TRIGGER_ENTER;
        contacts[4].kind = physics::contact_kind::TRIGGER_EXIT;
        std::vector<scripting::collision_event> events(2);      // replaced, not appended to
        scripting_subsystem::convert_contacts(contacts, events, false);
        REQUIRE(events.size() == 4);
        CHECK(events[0].kind == scripting::collision_kind::COLLISION_ENTER);
        CHECK(events[0].a.index == 1);
        CHECK(events[0].b.index == 2);
        CHECK(events[0].impulse == 3.0f);
        CHECK(events[0].point == math::vec3(1.0f, 2.0f, 3.0f));
        CHECK(events[1].kind == scripting::collision_kind::COLLISION_EXIT);
        CHECK(events[2].kind == scripting::collision_kind::TRIGGER_ENTER);
        CHECK(events[3].kind == scripting::collision_kind::TRIGGER_EXIT);
    }

    TEST_CASE("scripting_subsystem - convert_contacts maps STAY to COLLISION_STAY with impulse 0 when asked") {
        std::vector<physics::contact_event> contacts(2);
        contacts[0].kind = physics::contact_kind::STAY;
        contacts[0].a.index = 4;
        contacts[0].b.index = 7;
        contacts[0].impulse = 9.0f;
        contacts[0].point = math::vec3(1.0f, 2.0f, 3.0f);
        contacts[0].normal = math::vec3(0.0f, 1.0f, 0.0f);
        contacts[1].kind = physics::contact_kind::ENTER;
        contacts[1].impulse = 5.0f;
        std::vector<scripting::collision_event> events = {};
        scripting_subsystem::convert_contacts(contacts, events, true);
        REQUIRE(events.size() == 2);
        CHECK(events[0].kind == scripting::collision_kind::COLLISION_STAY);
        CHECK(events[0].impulse == 0.0f);
        CHECK(events[0].a.index == 4);
        CHECK(events[0].b.index == 7);
        CHECK(events[0].point == math::vec3(1.0f, 2.0f, 3.0f));
        CHECK(events[0].normal == math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(events[1].kind == scripting::collision_kind::COLLISION_ENTER);
        CHECK(events[1].impulse == 5.0f);
    }

    TEST_CASE(
      "regression - code sweep W3-CS-L4 the collision source converts STAY only while a class overrides OnCollisionStay"
    ) {
        application app(engine_test::make_desc(null_host_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scripting::script_runtime *runtime = app.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(app.context().physics != nullptr);
        const scripting_subsystem *subsystem = find_scripting_subsystem(app);
        REQUIRE(subsystem != nullptr);
        scripting::null_script_host &host = null_host_of(*runtime);
        host.add_fake_class(fake_class(BUMPER, {scripting::script_callback::COLLISION_ENTER}));
        CONJURE_REQUIRE_OK(runtime->load_game_assembly({}));
        REQUIRE_FALSE(runtime->any_class_has(scripting::script_callback::COLLISION_STAY));

        // A box resting on static ground, kept awake so the pair reports a STAY every fixed step; both are scripted.
        scene::scene &active = app.context().scenes->active();
        const ecs::entity ground = spawn_box(active, "ground", math::vec3(0.0f, -0.5f, 0.0f), true);
        const ecs::entity box = spawn_box(active, "box", math::vec3(0.0f, 0.5f, 0.0f), false);
        static_cast<void>(add_fake_script(*runtime, ground, BUMPER));
        static_cast<void>(add_fake_script(*runtime, box, BUMPER));

        constexpr u32 FRAMES = 30;
        usize physicsStays = 0;
        usize convertedStays = 0;
        for (u32 frame = 0; frame < FRAMES; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
            for (const physics::contact_event &contact : app.context().physics->contact_events()) {
                if (contact.kind == physics::contact_kind::STAY) {
                    ++physicsStays;
                }
            }
            convertedStays += count_stays(subsystem->last_collisions());
        }
        REQUIRE(physicsStays > 0);          // the gate below had something to drop
        CHECK(convertedStays == 0);

        // A class that overrides OnCollisionStay arrives with a reload: from the next fixed step one STAY per pair
        // per participant per step reaches the scripts, with impulse 0.
        REQUIRE(host.remove_fake_class(scripting::script_name_hash(BUMPER)));
        host.add_fake_class(fake_class(
          BUMPER,
          {scripting::script_callback::COLLISION_ENTER, scripting::script_callback::COLLISION_STAY}
        ));
        CONJURE_REQUIRE_OK(runtime->reload_game_assembly({}));
        REQUIRE(runtime->any_class_has(scripting::script_callback::COLLISION_STAY));
        host.reset_recorder();
        const u64 firstStep = app.time().fixedStepIndex;
        for (u32 frame = 0; frame < FRAMES; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(count_stays(subsystem->last_collisions()) <= 1);
            for (const scripting::collision_event &event : subsystem->last_collisions()) {
                CHECK(event.impulse == 0.0f);
            }
        }
        const u64 fixedSteps = app.time().fixedStepIndex - firstStep;
        REQUIRE(fixedSteps > 0);
        u64 stayRecords = 0;
        for (const scripting::null_host_recorder::collision_record &record : host.recorder().collisions()) {
            if (record.kind == scripting::collision_kind::COLLISION_STAY) {
                ++stayRecords;
                CHECK(record.impulse == 0.0f);
            }
        }
        CHECK(stayRecords == 2 * fixedSteps);
        app.shutdown();
    }
#endif
}
