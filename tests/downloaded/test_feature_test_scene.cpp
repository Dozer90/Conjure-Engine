#include "conjure/testing/doctest.h"

#include "conjure/testing/binding_exclusions.h"
#include "conjure/testing/headless_engine.h"
#include "conjure/testing/sample_project.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/diagnostics/check_registry.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/gamepad.h"
#include "conjure/platform/key.h"
#include "conjure/scripting/script_runtime.h"

#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// docs/design/08_testing.md 6.1 and 7.2 (D8a, D8b, D8d): samples/feature_test runs 600 frames in a headless engine
// with the real CLR, the sample's Game.dll and the sample plugin, the renderer on the null device, physics and the
// null audio backend, with scripted input (W pressed at frame 10 and released a frame later, a mouse delta at frame 20,
// gamepad 0 connected with A pressed at frame 30 and released a frame later). Then:
// no ERROR was logged; every registered component type that is neither EDITOR_HIDDEN nor TRANSIENT (the set the
// command file authors) and every TRANSIENT, non-EDITOR_HIDDEN type (the ones the runtime adds) is carried by an alive
// entity (D8a); every native entry tests/binding_exclusions.json does not list was called, and none it lists was
// (D8b); every check the scripts reported passed and there are at least 120 of them (D8d).
//
// The only skip is DOWNLOADED_ASSETS. A tree that builds scripting and the sample's Game.dll must also run them, so
// a missing .NET runtime or Game.dll fails the case: a skip there would pass every CI leg that allows [downloaded]
// skips, and docs/design/08_testing.md D12 never allows a [dotnet] one.
//
// The executable links conjure_shared (tests/downloaded/CMakeLists.txt), so the allocation counters see nothing here:
// memory counting is moot and the fixture's memory check is off. The call counters are process-wide; CTest runs each
// case in its own process (--conjure-isolated), so no other case's calls race with or leak into these counts. They
// are reset before the fixture is built, so they also hold the calls of the throwaway application the fixture starts
// and stops once per process before the measured one (headless_engine.cpp, warm_up_process): its start-up makes the
// same calls as the measured start-up, and no feature_test script calls a native entry while it shuts down.

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr u32 RUN_FRAMES = 600;
    constexpr u64 KEY_FRAME = 10;
    constexpr u64 MOUSE_ORIGIN_FRAME = 19;
    constexpr u64 MOUSE_DELTA_FRAME = 20;
    constexpr u64 GAMEPAD_FRAME = 30;
    constexpr u32 GAMEPAD_INDEX = 0;
    constexpr f32 MOUSE_ORIGIN_X = 400.0f;
    constexpr f32 MOUSE_ORIGIN_Y = 300.0f;
    constexpr f32 MOUSE_DELTA_X = 32.0f;
    constexpr f32 MOUSE_DELTA_Y = 16.0f;

    constexpr usize MINIMUM_CHECKS = 120;
    constexpr std::string_view COMPLETE_RECORD = "feature_test.complete";
    constexpr std::string_view PLUGIN_NOT_LOADED_RECORD = "PluginProbe.sample_plugin_not_loaded";

    /// <summary>
    /// A record FeatureCheck.Info reports: it always passes and is never counted as a check. An empty detail matches
    /// any detail; FeatureChecklist.call_count is informational only with the detail the script gives it in a build
    /// without call counters (Distribution) and a real check otherwise.
    /// </summary>
    struct informational_record {
        std::string_view name = {};
        std::string_view detail = {};
    };

    /// <summary>
    /// The informational records. FieldZoo.path_lookups_not_supported only appears in a cooked project without a
    /// path table.
    /// </summary>
    constexpr std::array<informational_record, 5> INFORMATIONAL_RECORDS = {{
        {COMPLETE_RECORD, {}},
        {"feature_test.call_counts", {}},
        {"FeatureChecklist.call_count", "no call counters in this build"},
        {PLUGIN_NOT_LOADED_RECORD, {}},
        {"FieldZoo.path_lookups_not_supported", {}},
    }};

    constexpr std::string_view MISSING_RUNTIME = "scripting is built but the .NET runtime or Game.dll is missing";

    /// <summary>
    /// The headless_engine_options::addSubsystems hook: the scripting bindings, as the runtime and the editor add them.
    /// </summary>
    void add_bindings(engine::application &application) {
        application.add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
    }

    /// <summary>
    /// Stages samples/feature_test with the downloaded assets, the built Game.dll and the sample plugin.
    /// </summary>
    [[nodiscard]] std::filesystem::path stage(const std::filesystem::path &destination) {
        sample_stage_options options = {};
        options.sampleDirectory = std::filesystem::path(CONJURE_DOWNLOADED_FEATURE_TEST_DIR);
        options.destination = destination;
        options.withDownloaded = true;
        options.gameAssembly = std::filesystem::path(CONJURE_DOWNLOADED_FEATURE_TEST_MANAGED_DIR) / "Game.dll";
        options.pluginDirectory = std::filesystem::path(CONJURE_DOWNLOADED_PLUGIN_DIR);
        const core::result<std::filesystem::path> staged = stage_sample_project(options);
        REQUIRE_MESSAGE(staged.has_value(), describe_error(staged));
        return staged.value();
    }

    /// <summary>
    /// The entries of tests/binding_exclusions.json that keep its rules (binding_exclusions.h). Each broken rule (a
    /// stale or repeated name, a missing or multi-line reason, a wrong schema) fails the case, and the entry that
    /// breaks it is left out of the result.
    /// </summary>
    [[nodiscard]] std::vector<binding_exclusion> read_exclusions() {
        const std::filesystem::path path(CONJURE_DOWNLOADED_BINDING_EXCLUSIONS_FILE);
        const core::result<binding_exclusion_list> list = load_binding_exclusions(path);
        REQUIRE_MESSAGE(list.has_value(), describe_error(list));
        for (const std::string &problem : list.value().problems) {
            FAIL_CHECK(path.generic_string(), ": ", problem);
        }
        return list.value().exclusions;
    }

    /// <summary>
    /// The names of the registered component types selected by 'transient' (TRANSIENT or not; EDITOR_HIDDEN types
    /// never) that no alive entity of 'world' carries, joined with ", ".
    /// </summary>
    [[nodiscard]] std::string missing_component_types(const ecs::world &world, bool transient) {
        std::string missing = {};
        for (const ecs::component_info &info : world.registry().types()) {
            if (has_flag(info.flags, ecs::component_flags::EDITOR_HIDDEN) || info.is_transient() != transient) {
                continue;
            }
            bool carried = false;
            for (const ecs::archetype *candidate : world.archetypes()) {
                if (candidate->entity_count() > 0 && candidate->has(info.id)) {
                    carried = true;
                    break;
                }
            }
            if (carried) {
                continue;
            }
            if (!missing.empty()) {
                missing += ", ";
            }
            missing += info.name.view();
        }
        return missing;
    }

    /// <summary>
    /// True when 'record' is one of INFORMATIONAL_RECORDS.
    /// </summary>
    [[nodiscard]] bool is_informational(const engine::diagnostics::check_record &record) noexcept {
        for (const informational_record &informational : INFORMATIONAL_RECORDS) {
            if (record.name == informational.name &&
                (informational.detail.empty() || record.detail == informational.detail)) {
                return true;
            }
        }
        return false;
    }
}

TEST_SUITE("downloaded/feature_test_scene") {

    TEST_CASE(
      "feature_test_scene - 600 frames: every component type present, every binding called, every check passed "
      "[downloaded][scripting]" * doctest::timeout(300)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS);
        REQUIRE_MESSAGE(precondition_holds(precondition::DOTNET_RUNTIME), MISSING_RUNTIME);
        const std::filesystem::path builtAssembly =
          std::filesystem::path(CONJURE_DOWNLOADED_FEATURE_TEST_MANAGED_DIR) / "Game.dll";
        std::error_code assemblyProbe = {};
        REQUIRE_MESSAGE(
          std::filesystem::is_regular_file(builtAssembly, assemblyProbe),
          MISSING_RUNTIME, " (no ", builtAssembly.generic_string(), ")"
        );

        const std::vector<binding_exclusion> exclusions = read_exclusions();
        const temp_directory scratch("feature_test_scene");
        const std::filesystem::path project = stage(scratch.file("project"));
        bindings::reset_call_counters();

        // The project's startup scene (feature_test) loads while the engine starts.
        headless_engine_options options = {};
        options.enableScripting = true;
        options.checkMemory = false;    // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.projectDirectory = &project;
        options.addSubsystems = &add_bindings;
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());
        const scripting::script_runtime *runtime = engine.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->is_assembly_loaded());

        engine.input().tap_key(KEY_FRAME, platform::key::W);
        engine.input().mouse_move(MOUSE_ORIGIN_FRAME, MOUSE_ORIGIN_X, MOUSE_ORIGIN_Y);
        engine.input().mouse_move(MOUSE_DELTA_FRAME, MOUSE_ORIGIN_X + MOUSE_DELTA_X, MOUSE_ORIGIN_Y + MOUSE_DELTA_Y);
        engine.input().gamepad_connection(GAMEPAD_FRAME, GAMEPAD_INDEX, true);
        engine.input().gamepad_button(GAMEPAD_FRAME, GAMEPAD_INDEX, platform::gamepad_button::A);
        engine.step_frames(RUN_FRAMES);

        // D8a: the authored types and the types the runtime adds, each list on its own.
        const std::string missingAuthored = missing_component_types(engine.world(), false);
        const std::string missingTransient = missing_component_types(engine.world(), true);
        CHECK_MESSAGE(missingAuthored.empty(), "component types no alive entity carries: ", missingAuthored);
        CHECK_MESSAGE(
          missingTransient.empty(),
          "TRANSIENT component types no alive entity carries after ", RUN_FRAMES, " frames (an engine finding when ",
          "the runtime never adds one): ", missingTransient
        );

        // D8b: every entry is called unless excluded, and no excluded entry is.
#if CONJURE_DISTRIBUTION
        MESSAGE("Distribution keeps no call counters (call_counters.h): the binding coverage is not checked here");
#else
        std::string uncalled = {};
        for (const bindings::native_entry_descriptor &descriptor : bindings::native_entry_descriptors()) {
            bool excluded = false;
            for (const binding_exclusion &exclusion : exclusions) {
                excluded = excluded || exclusion.id == descriptor.id;
            }
            if (excluded || bindings::call_count(descriptor.id) > 0) {
                continue;
            }
            if (!uncalled.empty()) {
                uncalled += ", ";
            }
            uncalled += bindings::function_name(descriptor.id);
        }
        CHECK_MESSAGE(uncalled.empty(), "native entries never called: ", uncalled);
        for (const binding_exclusion &exclusion : exclusions) {
            CAPTURE(exclusion.function);
            const u32 count = bindings::call_count(exclusion.id);
            CHECK_MESSAGE(
              count == 0,
              "'", exclusion.function, "' was called ", count, " time(s): reachable, remove the exclusion"
            );
        }
#endif

        // D8d: every check passed, enough of them ran, the run completed and the plugin was there.
        const std::vector<engine::diagnostics::check_record> records = engine.checks().records();
        std::string failed = {};
        std::set<std::string_view> checkNames = {};
        bool complete = false;
        bool pluginMissing = false;
        for (const engine::diagnostics::check_record &record : records) {
            complete = complete || record.name == COMPLETE_RECORD;
            pluginMissing = pluginMissing || record.name == PLUGIN_NOT_LOADED_RECORD;
            if (!is_informational(record)) {
                checkNames.insert(record.name);
            }
            if (!record.passed) {
                failed += std::format("\n  {} (frame {}): {}", record.name, record.frame, record.detail);
            }
        }
        CHECK_MESSAGE(engine.checks().all_passed(), "failed checks:", failed);
        CHECK_MESSAGE(
          checkNames.size() >= MINIMUM_CHECKS,
          checkNames.size(), " checks reported, at least ", MINIMUM_CHECKS, " expected"
        );
        CHECK_MESSAGE(complete, "'", COMPLETE_RECORD, "' was never reported: the run did not reach frame ", RUN_FRAMES);
        CHECK_MESSAGE(!pluginMissing, "'", PLUGIN_NOT_LOADED_RECORD, "' was reported although sample_plugin is staged");
    }
}
