#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/frame_stats.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "editor/core/scene_view.h"

    #include "conjure/core/math.h"
    #include "conjure/renderer/renderer.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// builtin_commands.h: the catalogue of docs/design/04_editor.md 4.4 is registered completely and consistently.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view EXPECTED_COMMANDS[] = {
        "session.hello", "session.subscribe", "session.ping",
        "editor.schema", "editor.state", "editor.batch", "editor.begin_transaction", "editor.end_transaction",
        "editor.wait_frames", "editor.exec_file", "editor.quit", "editor.layout.reset",
        "editor.theme.list", "editor.theme.get", "editor.theme.set", "editor.theme.save", "editor.theme.delete",
        "editor.preferences.get", "editor.preferences.set",
        "history.undo", "history.redo", "history.list", "history.clear",
        "console.read", "console.clear",
        "project.create", "project.open", "project.close", "project.save", "project.info", "project.list_scenes",
        "project.set_settings", "project.move_scripts",
        "project.export", "project.cancel_export", "project.trust", "project.revoke_trust", "project.trust_state",
        "scene.new", "scene.open", "scene.save", "scene.save_as", "scene.close", "scene.info", "scene.query",
        "scene.get_hierarchy", "scene.set_settings", "scene.restore_text",
        "entity.create", "entity.create_many", "entity.destroy", "entity.destroy_many", "entity.restore",
        "entity.duplicate", "entity.rename", "entity.set_parent", "entity.set_enabled", "entity.set_transform",
        "entity.get", "entity.find", "entity.bounds", "entity.copy", "entity.paste",
        "component.add", "component.remove", "component.set", "component.set_many", "component.set_enabled",
        "component.get", "component.expect", "component.list",
        "asset.import", "asset.importers", "asset.list", "asset.info", "asset.create_folder", "asset.delete",
        "asset.delete_folder", "asset.move", "asset.duplicate", "asset.reimport",
        "asset.create_material", "asset.set", "asset.restore", "asset.unload_unused",
        "prefab.open", "prefab.save", "prefab.close", "prefab.changes",
        "prefab.create", "prefab.instantiate", "prefab.apply", "prefab.revert", "prefab.unpack",
        "prefab.restore_files",
        "ui.create", "ui.get", "ui.edit", "ui.registry.edit", "ui.generate",
        "script.create", "script.read", "script.write", "script.delete", "script.list", "script.compile",
        "script.open", "script.reload", "script.gc", "script.attach", "script.relink",
        "play.start", "play.stop", "play.pause", "play.resume", "play.step", "play.state",
        "play.persist", "play.unpersist", "play.persisted",
        "input.inject", "input.clear",
        "view.screenshot", "view.set_camera", "view.get_camera", "view.focus", "view.pick", "view.mode",
        "view.set_mode", "view.debug_draw", "view.set_debug_view", "view.debug_view",
        "render.resolved_settings",
        "physics.raycast", "physics.overlap_sphere",
        "selection.get", "selection.set", "selection.box", "selection.clear",
        "reflection.components", "reflection.type", "reflection.asset_types",
        "module.list", "module.discover", "module.load", "module.unload", "module.reload", "module.build",
        "profiler.frame_stats",
    };

    /// <summary>
    /// profiler.frame_stats' four managed keys are integers equal to the latest sample's figures.
    /// </summary>
    void check_managed_figures(const core::json::value &root, const engine::frame_sample &latest) {
        const std::array<std::pair<std::string_view, u64>, 4> expected = {{
            {"managedAllocatedBytes", latest.managedAllocatedBytes},
            {"managedHeapBytes", latest.managedHeapBytes},
            {"managedCollections", latest.managedCollections},
            {"managedFullCollections", latest.managedFullCollections},
        }};
        for (const std::pair<std::string_view, u64> &figure : expected) {
            CAPTURE(figure.first);
            CHECK(root[figure.first].is_integer());
            CHECK(root[figure.first].as_u64(~u64{0}) == figure.second);
        }
    }
}

TEST_SUITE("editor/builtin_commands") {

    TEST_CASE("register_builtin_commands - every command of the catalogue is registered") {
        command_registry registry = {};
        register_builtin_commands(registry);
        usize expected = 0;
        for (const std::string_view name : EXPECTED_COMMANDS) {
            ++expected;
            CHECK_MESSAGE(registry.find(name) != nullptr, name);
        }
        CHECK(registry.size() == expected);
        CHECK(builtin_command_count() == expected);
    }

    TEST_CASE("register_builtin_commands - every command has a summary, a compiled schema and consistent flags") {
        command_registry registry = {};
        register_builtin_commands(registry);
        for (const command_descriptor *descriptor : registry.descriptors()) {
            CHECK_MESSAGE(!descriptor->summary.empty(), descriptor->name);
            CHECK_MESSAGE(registry.args_schema(descriptor->name) != nullptr, descriptor->name);
            CHECK_MESSAGE(descriptor->owner == "editor", descriptor->name);
            CHECK_MESSAGE(static_cast<bool>(descriptor->handler), descriptor->name);
            if (has_command_flag(*descriptor, command_flags::ASYNC)) {
                CHECK_MESSAGE(
                  has_command_flag(*descriptor, command_flags::NOT_IN_BATCH) !=
                    has_command_flag(*descriptor, command_flags::SYNC_IN_BATCH),
                  descriptor->name
                );
            }
            if (has_command_flag(*descriptor, command_flags::NO_UNDO)) {
                CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::MUTATES), descriptor->name);
            }
            if (has_command_flag(*descriptor, command_flags::ON_DISK)) {
                CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::MUTATES), descriptor->name);
                CHECK_MESSAGE(!has_command_flag(*descriptor, command_flags::NO_UNDO), descriptor->name);
            }
            CHECK_MESSAGE(
              !(has_command_flag(
                *descriptor,
                command_flags::EDITING_ONLY
              ) && has_command_flag(*descriptor, command_flags::PLAYING_ONLY)),
              descriptor->name
            );
            const core::json::document description = registry.describe(*descriptor);
            CHECK(description.root()["args"].is_object());
            CHECK(description.root()["result"].is_object());
        }
    }

    TEST_CASE("register_builtin_commands - the asynchronous commands are exactly the ones the design lists") {
        command_registry registry = {};
        register_builtin_commands(registry);
        const std::array<std::string_view, 13> asynchronous = {
            "asset.duplicate",
            "entity.bounds",
            "editor.wait_frames", "editor.exec_file", "project.export", "script.compile", "play.step",
            "view.screenshot",
            "module.build",
            "prefab.create", "prefab.instantiate", "prefab.apply", "prefab.revert",
        };
        for (const command_descriptor *descriptor : registry.descriptors()) {
            bool expected = false;
            for (const std::string_view name : asynchronous) {
                expected = expected || name == descriptor->name;
            }
            CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::ASYNC) == expected, descriptor->name);
        }
    }

    TEST_CASE("regression - code sweep F736 the prefab commands that load their prefab are asynchronous and stay "
              "batchable") {
        command_registry registry = {};
        register_builtin_commands(registry);
        const std::array<std::string_view, 5> batchable = {
            "entity.bounds",
            "prefab.create", "prefab.instantiate", "prefab.apply", "prefab.revert",
        };
        for (const command_descriptor *descriptor : registry.descriptors()) {
            bool expected = false;
            for (const std::string_view name : batchable) {
                expected = expected || name == descriptor->name;
            }
            CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::SYNC_IN_BATCH) == expected, descriptor->name);
            if (expected) {
                CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::ASYNC), descriptor->name);
                if (descriptor->name == "entity.bounds") {
                    CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::READ_ONLY), descriptor->name);
                    CHECK_MESSAGE(!has_command_flag(*descriptor, command_flags::MUTATES), descriptor->name);
                } else {
                    CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::MUTATES), descriptor->name);
                }
                CHECK_MESSAGE(!has_command_flag(*descriptor, command_flags::NOT_IN_BATCH), descriptor->name);
            }
        }
    }

    TEST_CASE("register_builtin_commands - the commands that delete are flagged, and no other one") {
        command_registry registry = {};
        register_builtin_commands(registry);
        const std::array<std::string_view, 6> deleting = {
            "asset.delete", "asset.delete_folder", "component.remove", "entity.destroy", "entity.destroy_many",
            "script.delete",
        };
        usize found = 0;
        for (const command_descriptor *descriptor : registry.descriptors()) {
            const bool expected = std::find(deleting.begin(), deleting.end(), descriptor->name) != deleting.end();
            found += expected ? 1 : 0;
            CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::DELETES) == expected, descriptor->name);
        }
        CHECK(found == deleting.size());
    }

    TEST_CASE("register_builtin_commands - the commands that run the project's code are flagged, and no other one") {
        command_registry registry = {};
        register_builtin_commands(registry);
        // Safe Mode refuses exactly these. A new command that starts a script, a native module, or a build of the
        // project belongs here. module.discover only reads manifests.
        const std::array<std::string_view, 7> running = {
            "module.build", "module.load", "module.reload", "play.start", "project.export", "script.compile",
            "script.reload",
        };
        usize found = 0;
        for (const command_descriptor *descriptor : registry.descriptors()) {
            const bool expected = std::find(running.begin(), running.end(), descriptor->name) != running.end();
            found += expected ? 1 : 0;
            const bool flagged = has_command_flag(*descriptor, command_flags::RUNS_PROJECT_CODE);
            CHECK_MESSAGE(flagged == expected, descriptor->name);
        }
        CHECK(found == running.size());
    }

    TEST_CASE("regression - code sweep F089 the on_disk commands are exactly the undoable file edits") {
        command_registry registry = {};
        register_builtin_commands(registry);
        // Every undoable command whose effect lives in the project's files and whose inverse and replay touch no
        // scene state. prefab.create is not one: its inverse unpacks an entity (it is editing-only instead).
        // prefab.restore_files is one: History's step for the files a change of a prefab wrote. The rows it holds
        // for the open scene's text it brings only while that scene is edited, and it marks the scene itself.
        const std::array<std::string_view, 21> onDisk = {
            "asset.import", "asset.create_folder", "asset.delete", "asset.delete_folder", "asset.create_material",
            "asset.set", "asset.restore", "asset.reimport", "prefab.apply", "project.set_settings", "script.create",
            "script.write", "script.delete", "ui.create", "ui.edit", "ui.generate", "project.move_scripts",
            "asset.move", "asset.duplicate", "ui.registry.edit", "prefab.restore_files",
        };
        for (const command_descriptor *descriptor : registry.descriptors()) {
            bool expected = false;
            for (const std::string_view name : onDisk) {
                expected = expected || name == descriptor->name;
            }
            CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::ON_DISK) == expected, descriptor->name);
            if (expected) {
                // Usable while playing: that is where the flag matters.
                CHECK_MESSAGE(!has_command_flag(*descriptor, command_flags::EDITING_ONLY), descriptor->name);
            }
        }
        for (const std::string_view name : onDisk) {
            CHECK_MESSAGE(registry.find(name) != nullptr, name);
        }
    }

    TEST_CASE("regression - code sweep F089 prefab.create, scene.save and scene.save_as are editing-state commands") {
        command_registry registry = {};
        register_builtin_commands(registry);
        const std::array<std::string_view, 3> editingOnly = {"prefab.create", "scene.save", "scene.save_as"};
        for (const std::string_view name : editingOnly) {
            const command_descriptor *descriptor = registry.find(name);
            REQUIRE_MESSAGE(descriptor != nullptr, name);
            CHECK_MESSAGE(has_command_flag(*descriptor, command_flags::EDITING_ONLY), name);
            CHECK_MESSAGE(!has_command_flag(*descriptor, command_flags::ON_DISK), name);
        }
    }

    TEST_CASE("builtin_command_count - matches a fresh registration and is idempotent") {
        CHECK(builtin_command_count() == builtin_command_count());
        command_registry registry = {};
        register_builtin_commands(registry);
        CHECK(registry.size() == builtin_command_count());
    }

    TEST_CASE("console.read - every entry carries the moment its line was logged, in milliseconds since the epoch") {
        editor_test::headless_editor editor = {};
        console_buffer &console = editor.context().console();
        const std::chrono::system_clock::time_point logged(std::chrono::milliseconds(1'700'000'000'118));
        console.push(core::log_level::WARN, "timed", "a timed line", logged);
        const core::json::document read =
          editor.ok("console.read", core::json::object({{"minLevel", "trace"}, {"category", "timed"}}));
        REQUIRE(read.root()["entries"].size() == 1);
        const core::json::value entry = read.root()["entries"][0];
        CHECK(entry["timeMs"].as_i64() == 1'700'000'000'118);
        CHECK(entry["message"].as_string() == "a timed line");
    }

    TEST_CASE("console.read - minLevel filters by level, and off or an unknown name is INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        const u32 client = editor.client_id();
        console_buffer &console = editor.context().console();
        console.push(core::log_level::INFO, "f209", "info line");
        console.push(core::log_level::WARN, "f209", "warn line");
        console.push(core::log_level::FATAL, "f209", "fatal line");

        const core::json::document all =
          editor.ok("console.read", core::json::object({{"minLevel", "trace"}, {"category", "f209"}}));
        CHECK(all.root()["entries"].size() == 3);
        const core::json::document warnings =
          editor.ok("console.read", core::json::object({{"minLevel", "warn"}, {"category", "f209"}}));
        REQUIRE(warnings.root()["entries"].size() == 2);
        CHECK(warnings.root()["entries"][0]["message"].as_string() == "warn line");
        CHECK(warnings.root()["entries"][0]["level"].as_string() == "WARN");
        const core::json::document fatal =
          editor.ok("console.read", core::json::object({{"minLevel", "fatal"}, {"category", "f209"}}));
        REQUIRE(fatal.root()["entries"].size() == 1);
        CHECK(fatal.root()["entries"][0]["message"].as_string() == "fatal line");

        // OFF is a level no line has, so it is not a filter: refused like a name that is no level at all.
        constexpr std::array<std::string_view, 4> REFUSED = {"off", "OFF", "loud", ""};
        for (const std::string_view name : REFUSED) {
            CAPTURE(name);
            CHECK(
              editor.fail("console.read", core::json::object({{"minLevel", name}})) == protocol_error_code::INVALID_ARGS
            );
        }

        // The handler refuses them itself, whatever the schema in front of it does: a caller that reaches it
        // without the dispatcher gets the same answer.
        const command_descriptor *descriptor = editor.context().registry().find("console.read");
        REQUIRE(descriptor != nullptr);
        for (const std::string_view name : REFUSED) {
            CAPTURE(name);
            const core::json::document args = core::json::object({{"minLevel", name}});
            const core::json::value root = args.root();
            command_invocation invocation{editor.context(), root, client, {}, core::json::document::object()};
            const core::result<command_outcome> outcome = descriptor->handler(invocation);
            CONJURE_CHECK_ERROR(outcome, protocol_error_code::INVALID_ARGS);
            if (!outcome.has_value()) {
                CHECK(outcome.get_error().message().find("args.minLevel") != std::string::npos);
            }
        }

        // The handler reads the name case-insensitively, as parse_log_level does.
        const core::json::document upperArgs = core::json::object({{"minLevel", "FATAL"}, {"category", "f209"}});
        const core::json::value upperRoot = upperArgs.root();
        command_invocation upper{editor.context(), upperRoot, client, {}, core::json::document::object()};
        const core::result<command_outcome> upperOutcome = descriptor->handler(upper);
        CONJURE_REQUIRE_OK(upperOutcome);
        CHECK(upperOutcome.value().result.root()["entries"].size() == 1);
    }

    TEST_CASE("session.subscribe - minLogLevel sets the client's level, and off or an unknown name is INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        event_broadcaster &events = editor.context().events();
        const u32 client = editor.client_id();

        (void) editor.ok(
          "session.subscribe",
          core::json::object({{"events", core::json::array({"log"})}, {"minLogLevel", "error"}})
        );
        CHECK(events.min_log_level(client) == core::log_level::ERR);
        const u64 subscribed = events.subscriptions(client);
        CHECK((subscribed & event_bit(editor_event::LOG)) != 0);

        // OFF is no level of a log event: refused like an unknown name, and nothing of the request is applied.
        constexpr std::array<std::string_view, 4> REFUSED = {"off", "OFF", "loud", ""};
        for (const std::string_view name : REFUSED) {
            CAPTURE(name);
            CHECK(editor.fail(
              "session.subscribe",
              core::json::object({{"events", core::json::document::array()}, {"minLogLevel", name}})
            ) == protocol_error_code::INVALID_ARGS);
        }

        const command_descriptor *descriptor = editor.context().registry().find("session.subscribe");
        REQUIRE(descriptor != nullptr);
        for (const std::string_view name : REFUSED) {
            CAPTURE(name);
            const core::json::document args =
              core::json::object({{"events", core::json::document::array()}, {"minLogLevel", name}});
            const core::json::value root = args.root();
            command_invocation invocation{editor.context(), root, client, {}, core::json::document::object()};
            const core::result<command_outcome> outcome = descriptor->handler(invocation);
            CONJURE_CHECK_ERROR(outcome, protocol_error_code::INVALID_ARGS);
            if (!outcome.has_value()) {
                CHECK(outcome.get_error().message().find("args.minLogLevel") != std::string::npos);
            }
        }
        CHECK(events.min_log_level(client) == core::log_level::ERR);
        CHECK(events.subscriptions(client) == subscribed);

        // The handler reads the name case-insensitively, as parse_log_level does.
        const core::json::document upperArgs =
          core::json::object({{"events", core::json::array({"log"})}, {"minLogLevel", "FATAL"}});
        const core::json::value upperRoot = upperArgs.root();
        command_invocation upper{editor.context(), upperRoot, client, {}, core::json::document::object()};
        CONJURE_REQUIRE_OK(descriptor->handler(upper));
        CHECK(events.min_log_level(client) == core::log_level::FATAL);
    }

    TEST_CASE("profiler.frame_stats - systems lists the scheduler's systems and phases the per-phase times, gpuMs null "
      "on the null device") {
        editor_test::headless_editor editor = {};
        editor.pump(2);
        const core::json::document stats = editor.ok("profiler.frame_stats");
        const core::json::value root = stats.root();
        CHECK(root["gpuMs"].is_null());

        const core::json::value phases = root["phases"];
        REQUIRE(phases.size() == ecs::SYSTEM_PHASE_COUNT);
        for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
            CAPTURE(phase);
            CHECK(phases[phase]["name"].as_string() == ecs::to_string(static_cast<ecs::system_phase>(phase)));
            CHECK(phases[phase]["ms"].is_number());
            CHECK(phases[phase]["averageMs"].is_number());
        }

        const ecs::scheduler *scheduler = editor.context().engine_context().scheduler;
        REQUIRE(scheduler != nullptr);
        std::vector<std::string> expected = {};
        for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
            for (const ecs::system_timing &timing : scheduler->last_timings(static_cast<ecs::system_phase>(phase))) {
                expected.push_back(timing.name.to_string());
            }
        }
        REQUIRE_FALSE(expected.empty());
        const core::json::value systems = root["systems"];
        REQUIRE(systems.size() == expected.size());
        for (usize index = 0; index < expected.size(); ++index) {
            CAPTURE(index);
            CHECK(systems[index]["name"].as_string() == expected[index]);
            CHECK_FALSE(systems[index]["phase"].as_string().empty());
            CHECK(systems[index]["ms"].as_f64(-1.0) >= 0.0);
        }
    }

    TEST_CASE("profiler.frame_stats - the managed figures are the latest sample's") {
        editor_test::headless_editor editor = {};
        editor.pump(2);
        const core::json::document stats = editor.ok("profiler.frame_stats");
        const engine::frame_sample &latest = editor.context().engine().stats().latest();
        check_managed_figures(stats.root(), latest);
        // The default headless editor's null host is never ready (and a build without scripting has none): all 0.
        CHECK(latest.managedAllocatedBytes == 0);
        CHECK(latest.managedHeapBytes == 0);
        CHECK(latest.managedCollections == 0);
        CHECK(latest.managedFullCollections == 0);
    }

    TEST_CASE("regression - code sweep F726 profiler.frame_stats leaves the frame pacer's sleep out of its CPU times") {
        // Before the fix cpuMs, averageCpuMs and history were whole frames, the pacer's sleep included: in a paced
        // headless session a game that used a third of a millisecond read as 16.7 ms, whatever it did.
        testing::log_capture log = {};
        // An engine paced as a headless session that serves the protocol is, on a manual clock. Nothing advances
        // that clock inside a frame, so the pacer sleeps it on by a whole period after every frame.
        core::manual_clock clock(100.0);
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        desc.config.pacing.paceForcedDelta = true;
        f64 sleepMilliseconds = 1000.0 / 60.0;
        SUBCASE("at 60 frames a second the sleep is longer than the frame, and no CPU time is left of it") {}
        SUBCASE("at a rate whose sleep is shorter than a frame, the values are each frame's own") {
            // A period of a microsecond: the values below are then above 0 and differ from frame to frame, so a
            // wrong divisor or a history in the wrong order shows.
            desc.config.pacing.targetHz = 1'000'000;
            sleepMilliseconds = 0.001;
        }
        desc.clockOverride = &clock;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        // Declared after the application so it is destroyed first, and CHECKs only from here on, so the engine
        // always shuts down before the context goes (as test_commands_view.cpp does it).
        editor_context context(application, nullptr, editor_display_mode::HEADLESS);
        constexpr usize FRAMES = 4;
        for (usize frame = 0; frame < FRAMES; ++frame) {
            CONJURE_CHECK_OK(application.step_frame());
        }
        const engine::frame_stats &stats = application.stats();
        CHECK(stats.sample_count() == FRAMES);
        // A frame's CPU time is its whole time less the sleep, and never below 0. The frame is timed on the real
        // clock and the sleep on the manual one, so the expected values come from the samples themselves and no
        // check depends on how fast this machine is.
        const auto cpuOf = [](const engine::frame_sample &sample) {
            return static_cast<f64>(std::max(sample.frameMilliseconds - sample.pacerSleepMilliseconds, 0.0f));
        };
        const engine::frame_sample &latest = stats.latest();
        // Within a thousandth of the sleep itself (no scale: the short sleep is far below 1).
        CHECK(latest.pacerSleepMilliseconds == doctest::Approx(sleepMilliseconds).epsilon(0.001).scale(0.0));
        CHECK(latest.frameMilliseconds > 0.0f);

        protocol_request request = {};
        request.id = make_id(1);
        request.command = "profiler.frame_stats";
        request.args = core::json::object({{"frames", FRAMES}});
        const std::optional<protocol_response> reply = context.dispatcher().dispatch(request);
        CHECK(reply.has_value());
        if (reply.has_value() && stats.sample_count() == FRAMES) {
            CHECK(reply->ok);
            const core::json::value root = reply->result.root();
            CHECK(root["pacerSleepMs"].as_f64() == doctest::Approx(static_cast<f64>(latest.pacerSleepMilliseconds)));
            CHECK(root["cpuMs"].as_f64() == doctest::Approx(cpuOf(latest)));
            f64 total = 0.0;
            for (usize age = 0; age < FRAMES; ++age) {
                total += cpuOf(stats.sample_at(age));
            }
            CHECK(root["averageCpuMs"].as_f64() == doctest::Approx(total / static_cast<f64>(FRAMES)));
            // The history is oldest first.
            const core::json::value history = root["history"];
            CHECK(history.size() == FRAMES);
            for (usize index = 0; index < std::min<usize>(history.size(), FRAMES); ++index) {
                CAPTURE(index);
                CHECK(history[index].as_f64() == doctest::Approx(cpuOf(stats.sample_at(FRAMES - 1 - index))));
            }
        }
        application.shutdown();
    }

    TEST_CASE("profiler.frame_stats - the managed figures read 0 without scripting") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting() == nullptr);
        editor.pump(2);
        const core::json::document stats = editor.ok("profiler.frame_stats");
        const core::json::value root = stats.root();
        for (const std::string_view key :
          {"managedAllocatedBytes", "managedHeapBytes", "managedCollections", "managedFullCollections"}) {
            CAPTURE(key);
            CHECK(root[key].is_integer());
            CHECK(root[key].as_u64(~u64{0}) == 0);
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("profiler.frame_stats - with a ready .NET host the managed heap reads its size [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        REQUIRE(editor.context().scripting() != nullptr);
        REQUIRE(editor.context().scripting()->is_assembly_loaded());
        editor.pump(3);
        const core::json::document stats = editor.ok("profiler.frame_stats");
        const engine::frame_sample &latest = editor.context().engine().stats().latest();
        check_managed_figures(stats.root(), latest);
        // The heap holds at least the loaded assemblies' objects; the null host's 0 would fail here.
        CHECK(latest.managedHeapBytes > 0);
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("regression - code sweep F612 profiler.frame_stats reports what the renderer's frame left out") {
        testing::log_capture logs = {};
        // The editor's own headless start has no renderer; --offscreen gives it one (on the null device unless
        // --software-adapter is given, engine_config::validate).
        editor_options options = {};
        options.headless = true;
        options.offscreen = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--log-level", "warn"};
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        REQUIRE(application.context().renderer() != nullptr);
        CONJURE_REQUIRE_OK(application.pump_frame());
        command_request request = {};
        request.name = "profiler.frame_stats";
        const core::result<core::json::document> stats = application.context().dispatcher().execute(request);
        CONJURE_REQUIRE_OK(stats);
        const core::json::value counters = stats.value().root()["renderer"];
        REQUIRE(counters.is_object());
        // A log line says when a clamp starts; only these counters follow it while it lasts.
        CHECK(counters["viewsRendered"].is_number());
        for (const std::string_view counter : {"viewsSkipped", "lightsDropped", "spritesDropped"}) {
            CAPTURE(counter);
            CHECK(counters[counter].is_number());
            CHECK(counters[counter].as_i64(-1) == 0);
        }
        // No game UI in this session: no list drawn, none refused, no picture given to the game UI alone.
        for (const std::string_view counter : {"uiListsDrawn", "uiListsRefused", "uiCommandsRefused", "uiOnlyViews"}) {
            CAPTURE(counter);
            CHECK(counters[counter].is_number());
            CHECK(counters[counter].as_i64(-1) == 0);
        }
        application.shutdown();
    }

    TEST_CASE("profiler.frame_stats - renderer.msaaSampleCount is the sample count the frame's views rendered with") {
        editor_test::headless_editor editor(
          editor_test::offscreen_options(R"("rendering": {"defaults": {"anti_aliasing": {"msaa_sample_count": 4}}})")
        );
        renderer::renderer *instance = editor.context().renderer();
        REQUIRE(instance != nullptr);
        REQUIRE((instance->supported_msaa_sample_counts() & 4u) != 0);

        // A headless editor draws no panel: until a view is submitted, no view renders and the count reads 1.
        editor.pump(1);
        const core::json::document idle = editor.ok("profiler.frame_stats");
        const core::json::value idleCounters = idle.root()["renderer"];
        REQUIRE(idleCounters.is_object());
        CHECK(idleCounters["viewsRendered"].as_i64(-1) == 0);
        CHECK(idleCounters["msaaSampleCount"].as_i64(-1) == 1);

        scene_view view = {};
        CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(64, 64)));
        const i64 rendered = editor_test::rendered_msaa_sample_count(editor, view);
        CHECK(rendered == 4);
        CHECK(rendered == static_cast<i64>(instance->stats().msaaSampleCount));
        // The target belongs to this editor's renderer: it goes before the editor does.
        view.release();
    }
#endif
}
