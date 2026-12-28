#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/temp_directory.h"
#include "integration_engine_support.h"

#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/scene/scene.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// docs/design/08_testing.md 6.1 test_module_plugin: a project whose modules.search_paths names the built
// sample_plugin fixture loads it at startup; entities carrying its plugin_counter component are counted by its
// system for 60 frames; unloading the module removes the component type and leaves no ERROR behind. This
// executable links conjure_shared (LINK_ENGINE_SHARED) because the plugin does: one engine copy in the process.
// In such an executable the allocation counters see nothing (cmake/ConjureTesting.cmake), so this scenario has no
// leak gate; the leak coverage of a module load and unload lives in tests/modules over the static engine.
//
// The issue #354 cases use a second fixture, posting_plugin, whose code queues main-thread tasks as it activates and
// as it deactivates: an unload or a full reload in a running session drops the tasks whose code is in the library
// it closes, and no others, and a managed-only reload drops none. A third fixture, failing_entry_plugin, queues
// tasks in its entry and then fails: the library of a load that failed closes too, and its tasks go the same way.
//
// The code sweep F073 cases use subsystem_plugin, built as two modules that each hand the engine a subsystem, one
// from its entry and one from its onActivated. A module cannot add a subsystem yet (issue #351): the module fails to
// load, and the engine destroys the object after the plugin's last code has run, while the plugin's library is mapped.

using namespace conjure;
using namespace conjure::testing;

#ifndef CONJURE_INTEGRATION_MODULE_DIR
    #define CONJURE_INTEGRATION_MODULE_DIR ""
#endif
#ifndef CONJURE_INTEGRATION_POSTING_MODULE_DIR
    #define CONJURE_INTEGRATION_POSTING_MODULE_DIR ""
#endif
#ifndef CONJURE_INTEGRATION_FAILING_MODULE_DIR
    #define CONJURE_INTEGRATION_FAILING_MODULE_DIR ""
#endif
#ifndef CONJURE_INTEGRATION_SUBSYSTEM_ENTRY_MODULE_DIR
    #define CONJURE_INTEGRATION_SUBSYSTEM_ENTRY_MODULE_DIR ""
#endif
#ifndef CONJURE_INTEGRATION_SUBSYSTEM_ACTIVATED_MODULE_DIR
    #define CONJURE_INTEGRATION_SUBSYSTEM_ACTIVATED_MODULE_DIR ""
#endif

namespace {
    constexpr std::string_view PLUGIN_NAME = "sample_plugin";
    constexpr core::string_id COUNTER_NAME("integration.plugin_counter");
    constexpr u32 FRAMES = 60;
    constexpr u32 ENTITY_COUNT = 3;

    // posting_plugin (tests/integration/fixtures/posting_plugin): the tasks it queues as it activates and as it
    // deactivates, and the start of the WARN line each one writes when it runs. Of the deactivation tasks two go
    // to the application's queue and three to core's, and the sixth is queued, on core's, by the destructor of an
    // object one of those holds.
    constexpr std::string_view POSTING_PLUGIN_NAME = "posting_plugin";
    constexpr std::string_view RAN_AT_ACTIVATION = "ran a task queued at activation";
    constexpr std::string_view RAN_AT_DEACTIVATION = "ran a task queued at deactivation";
    constexpr u32 ACTIVATION_TASKS = 2;
    constexpr u32 ACTIVATION_TASKS_ON_CORE = 1;
    constexpr u32 DEACTIVATION_TASKS = 6;
    constexpr u32 DEACTIVATION_TASKS_ON_CORE = 3;

    // failing_entry_plugin (tests/integration/fixtures/failing_entry_plugin): its entry queues three tasks and
    // fails. The start of the WARN line each one would write if it ran.
    constexpr std::string_view FAILING_PLUGIN_NAME = "failing_entry_plugin";
    constexpr std::string_view RAN_BY_FAILED_ENTRY = "ran a task queued by the failed entry";

    // subsystem_plugin (tests/integration/fixtures/subsystem_plugin), built as two modules: the part of each WARN
    // line its code writes that names the moment.
    constexpr std::string_view SUBSYSTEM_ENTRY_PLUGIN_NAME = "subsystem_entry_plugin";
    constexpr std::string_view SUBSYSTEM_ACTIVATED_PLUGIN_NAME = "subsystem_activated_plugin";
    constexpr std::string_view SUBSYSTEM_DESTROYED = "the plugin's subsystem was destroyed";
    constexpr std::string_view SUBSYSTEM_CALL_RETURNED = "add_subsystem returned to the plugin";
    constexpr std::string_view SUBSYSTEM_STARTED = "the plugin's subsystem started";
    constexpr std::string_view SUBSYSTEM_SHUT_DOWN = "the plugin's subsystem shut down";
    constexpr std::string_view SUBSYSTEM_PLUGIN_DEACTIVATED = "the plugin deactivated and read plugin_subsystem";
    constexpr std::string_view SUBSYSTEM_REFUSAL = "adds an engine subsystem, which a module cannot do yet";

    /// <summary>
    /// A project whose module search path is the directory the build placed a fixture plugin in. The path is
    /// written through the JSON writer, so whatever characters the build directory holds are escaped. The plugin
    /// is one the project requires unless 'required' says otherwise: an engine does not start without a required
    /// module, and starts without an optional one that failed to load.
    /// </summary>
    void write_host_project(
      const std::filesystem::path &directory,
      const std::filesystem::path &moduleRoot = std::filesystem::path(CONJURE_INTEGRATION_MODULE_DIR),
      std::string_view pluginName = PLUGIN_NAME,
      bool required = true
    ) {
        REQUIRE_FALSE(moduleRoot.empty());
        core::json::writer modules = {};
        modules.begin_object();
        modules.key("search_paths");
        modules.begin_array();
        modules.value(std::string_view(moduleRoot.generic_string()));
        modules.end_array();
        modules.key("engine_plugins");
        modules.value(false);
        modules.key("required");
        modules.begin_array();
        if (required) {
            modules.value(pluginName);
        }
        modules.end_array();
        modules.end_object();
        const std::string project =
          integration_test::project_json("plugin_host", {}, "\"modules\": " + modules.finish());
        integration_test::write_file(directory / "project.cnjr", project);
    }

    [[nodiscard]] u32 counter_of(const ecs::world &world, ecs::entity entity, ecs::component_id id) {
        const void *raw = world.get_raw(entity, id);
        REQUIRE(raw != nullptr);
        u32 value = 0;
        std::memcpy(&value, raw, sizeof(value));
        return value;
    }

    /// <summary>
    /// The options of a headless engine on a project, written to 'directory', that loads posting_plugin.
    /// </summary>
    [[nodiscard]] headless_engine_options posting_host_options(const temp_directory &directory) {
        write_host_project(
          directory.path(),
          std::filesystem::path(CONJURE_INTEGRATION_POSTING_MODULE_DIR),
          POSTING_PLUGIN_NAME
        );
        headless_engine_options options = integration_test::quiet_options();
        options.projectDirectory = &directory.path();
        options.checkMemory = false;   // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        return options;
    }

    [[nodiscard]] modules::module_id loaded_posting_plugin(headless_engine &engine) {
        modules::module_manager *manager = engine.context().modules;
        REQUIRE(manager != nullptr);
        const modules::module_id plugin = manager->registry().find(core::string_id(POSTING_PLUGIN_NAME));
        REQUIRE(manager->registry().is_valid(plugin));
        REQUIRE(manager->registry().state(plugin) == modules::module_state::LOADED);
        return plugin;
    }

    /// <summary>
    /// How many of the plugin's tasks that were queued at the moment 'ranAt' names have run so far.
    /// </summary>
    [[nodiscard]] u32 tasks_run(headless_engine &engine, std::string_view ranAt) {
        u32 count = 0;
        for (const std::string &message : engine.logs().messages(core::log_level::WARN)) {
            if (message.find(ranAt) != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// What the code of subsystem_plugin has said so far, in order: of each of its WARN lines, the part that
    /// names the moment.
    /// </summary>
    [[nodiscard]] std::vector<std::string_view> subsystem_plugin_lines(headless_engine &engine) {
        constexpr std::array<std::string_view, 5> KNOWN = {
          SUBSYSTEM_DESTROYED,
          SUBSYSTEM_CALL_RETURNED,
          SUBSYSTEM_STARTED,
          SUBSYSTEM_SHUT_DOWN,
          SUBSYSTEM_PLUGIN_DEACTIVATED,
        };
        std::vector<std::string_view> said = {};
        for (const std::string &message : engine.logs().messages(core::log_level::WARN)) {
            for (const std::string_view known : KNOWN) {
                if (message.find(known) != std::string::npos) {
                    said.push_back(known);
                }
            }
        }
        return said;
    }

    /// <summary>
    /// Queues one task of the test's own on each of the engine's two queues; each adds one to 'runCount'.
    /// </summary>
    void post_host_tasks(headless_engine &engine, u32 &runCount) {
        engine.application().post_to_main_thread([&runCount] { ++runCount; });
        core::jobs::post_to_main_thread([&runCount] { ++runCount; });
    }
}

TEST_SUITE("integration/module_plugin") {

    TEST_CASE("module_plugin - sample_plugin loads, counts 60 frames on its component and unloads cleanly") {
        temp_directory directory("integration_module_plugin");
        write_host_project(directory.path());
        headless_engine_options options = integration_test::quiet_options();
        options.projectDirectory = &directory.path();
        options.checkMemory = false;   // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        headless_engine engine(options);

        modules::module_manager *manager = engine.context().modules;
        REQUIRE(manager != nullptr);
        const modules::module_id plugin = manager->registry().find(core::string_id(PLUGIN_NAME));
        REQUIRE(manager->registry().is_valid(plugin));
        REQUIRE(manager->registry().state(plugin) == modules::module_state::LOADED);

        ecs::component_registry &registry = *engine.context().components;
        const ecs::component_id counterId = registry.find(COUNTER_NAME);
        REQUIRE(counterId.is_valid());
        CHECK(registry.info(counterId).size == sizeof(u32));

        std::array<ecs::entity, ENTITY_COUNT> counted = {};
        const std::array<std::byte, sizeof(u32)> zero = {};
        for (ecs::entity &entity : counted) {
            entity = integration_test::create_at(engine.active_scene(), "Counted", math::vec3(0.0f));
            CONJURE_REQUIRE_OK(engine.world().add_raw(entity, counterId, zero));
        }

        engine.step_frames(FRAMES);
        for (const ecs::entity entity : counted) {
            CHECK(counter_of(engine.world(), entity, counterId) == FRAMES);
        }

        // Unloading strips every instance of the component; the entities survive, and the type keeps its id so a
        // reload finds the same component_id (engine/src/engine/README.md: ids are stable per name).
        CONJURE_REQUIRE_OK(manager->unload(plugin, modules::unload_policy::REMOVE_INSTANCES));
        // An unload retires the id's generation; the record is found again by name.
        const modules::module_id unloaded = manager->registry().find(core::string_id(PLUGIN_NAME));
        REQUIRE(manager->registry().is_valid(unloaded));
        CHECK(manager->registry().state(unloaded) == modules::module_state::UNLOADED);
        for (const ecs::entity entity : counted) {
            CHECK(engine.world().is_alive(entity));
            CHECK_FALSE(engine.world().has_raw(entity, counterId));
        }
        engine.step_frames(5);
        CHECK(engine.world().entity_count() == ENTITY_COUNT);
        for (const ecs::entity entity : counted) {
            CHECK_FALSE(engine.world().has_raw(entity, counterId));
        }
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }

    TEST_CASE("module_plugin - Safe Mode keeps the plugin closed and its component's data in the scene") {
        temp_directory directory("integration_module_plugin_safe");
        write_host_project(directory.path());
        headless_engine_options options = integration_test::quiet_options();
        options.projectDirectory = &directory.path();
        options.checkMemory = false;   // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.safeMode = true;
        headless_engine engine(options);

        modules::module_manager *manager = engine.context().modules;
        REQUIRE(manager != nullptr);
        const modules::module_id plugin = manager->registry().find(core::string_id(PLUGIN_NAME));
        REQUIRE(manager->registry().is_valid(plugin));
        CHECK(manager->registry().state(plugin) == modules::module_state::DISCOVERED);
        CHECK_FALSE(engine.context().components->find(COUNTER_NAME).is_valid());

        constexpr std::string_view COUNTED = R"("integration.plugin_counter":{"count":41})";
        CONJURE_REQUIRE_OK(engine.load_scene_json(std::string(
          R"({"format":"conjure.scene","version":1,"name":"counted","settings":{},)"
          R"("roots":["00000000-0000-4000-8000-000000000001"],"archive":{"entities":[{"components":{)"
          R"("conjure.scene.name":{"value":"Counted"},)"
          R"("conjure.scene.guid":{"value":"00000000-0000-4000-8000-000000000001"},)"
        ) + std::string(COUNTED) + "}}]}}"));
        engine.step_frames(FRAMES);
        CHECK(integration_test::serialise_scene(engine.active_scene()).find(COUNTED) != std::string::npos);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - issue #354: unloading a plugin in a running session drops its queued tasks only") {
        temp_directory directory("integration_posting_unload");
        headless_engine engine(posting_host_options(directory));
        const modules::module_id plugin = loaded_posting_plugin(engine);

        // While the plugin is loaded its tasks run like any others: the two it queued as it activated.
        engine.step_frames(1);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == ACTIVATION_TASKS);

        u32 hostTasksRun = 0;
        post_host_tasks(engine, hostTasksRun);
        const usize queuedOnCore = core::jobs::main_thread_queue_size();

        // The plugin queues six tasks as it deactivates. Their code is in the library the unload closes, so they
        // go before it closes, the one a dropped task's destructor queues included; the test's own stay queued.
        CONJURE_REQUIRE_OK(engine.context().modules->unload(plugin, modules::unload_policy::REMOVE_INSTANCES));
        CHECK(core::jobs::main_thread_queue_size() == queuedOnCore);

        engine.step_frames(2);
        CHECK(hostTasksRun == 2);
        CHECK(tasks_run(engine, RAN_AT_DEACTIVATION) == 0);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == ACTIVATION_TASKS);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - issue #354: a full reload drops the closed library's tasks, the new library's run") {
        temp_directory directory("integration_posting_reload");
        headless_engine engine(posting_host_options(directory));
        const modules::module_id plugin = loaded_posting_plugin(engine);
        engine.step_frames(1);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == ACTIVATION_TASKS);

        u32 hostTasksRun = 0;
        post_host_tasks(engine, hostTasksRun);
        const usize queuedOnCore = core::jobs::main_thread_queue_size();

        // What the editor does when a build lands: the library closes and loads again,
        // with frames going on. The tasks of the closed library go; the reloaded one queues its two as it
        // activates, and those run.
        CONJURE_REQUIRE_OK(engine.context().modules->reload(plugin, modules::reload_scope::FULL));
        CHECK(core::jobs::main_thread_queue_size() == queuedOnCore + ACTIVATION_TASKS_ON_CORE);

        engine.step_frames(2);
        CHECK(hostTasksRun == 2);
        CHECK(tasks_run(engine, RAN_AT_DEACTIVATION) == 0);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == 2 * ACTIVATION_TASKS);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - issue #354: a load that fails after the entry ran drops the tasks its entry queued") {
        temp_directory directory("integration_failing_entry");
        headless_engine_options options = posting_host_options(directory);
        options.allowErrors = true;   // the failed load is an ERROR line of the module manager
        headless_engine engine(options);
        (void) loaded_posting_plugin(engine);

        // No frame has run: the two tasks posting_plugin queued as it activated wait beside two of the test's own.
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == 0);
        u32 hostTasksRun = 0;
        post_host_tasks(engine, hostTasksRun);
        const usize queuedOnCore = core::jobs::main_thread_queue_size();

        // The entry of failing_entry_plugin queues three tasks and fails. The manager closes the library of a
        // module that never loaded, and those three go before it closes. The tasks of the plugin that stays
        // loaded and the test's own are other code: they stay queued, and they run.
        modules::module_manager &manager = *engine.context().modules;
        const std::filesystem::path manifest = std::filesystem::path(CONJURE_INTEGRATION_FAILING_MODULE_DIR)
                                             / FAILING_PLUGIN_NAME / modules::MODULE_MANIFEST_FILE_NAME;
        const core::result<modules::module_id> failing = manager.add_manifest(manifest);
        CONJURE_REQUIRE_OK(failing);
        CONJURE_CHECK_ERROR(manager.load(failing.value()), modules::module_error::ENTRY_FAILED);
        CHECK(manager.registry().state(failing.value()) == modules::module_state::FAILED);
        CHECK(core::jobs::main_thread_queue_size() == queuedOnCore);

        engine.step_frames(2);
        CHECK(hostTasksRun == 2);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == ACTIVATION_TASKS);
        CHECK(tasks_run(engine, RAN_BY_FAILED_ENTRY) == 0);
        CHECK(engine.logs().count(core::log_level::ERR) == 1);
    }

    TEST_CASE("regression - code sweep F073 a plugin that adds an engine subsystem as the engine starts fails to "
              "load, and the engine runs and stops without it") {
        std::filesystem::path moduleRoot = {};
        std::string_view pluginName = {};
        // The subsystem is destroyed once the plugin has run its last code, and none of its other code runs.
        std::vector<std::string_view> said = {SUBSYSTEM_CALL_RETURNED, SUBSYSTEM_DESTROYED};
        SUBCASE("from its entry") {
            moduleRoot = std::filesystem::path(CONJURE_INTEGRATION_SUBSYSTEM_ENTRY_MODULE_DIR);
            pluginName = SUBSYSTEM_ENTRY_PLUGIN_NAME;
        }
        SUBCASE("from its onActivated") {
            moduleRoot = std::filesystem::path(CONJURE_INTEGRATION_SUBSYSTEM_ACTIVATED_MODULE_DIR);
            pluginName = SUBSYSTEM_ACTIVATED_PLUGIN_NAME;
            // It had activated, so it is taken out as an unload takes a module out, and may still use the subsystem.
            said = {SUBSYSTEM_CALL_RETURNED, SUBSYSTEM_PLUGIN_DEACTIVATED, SUBSYSTEM_DESTROYED};
        }
        temp_directory directory("integration_subsystem_startup");
        write_host_project(directory.path(), moduleRoot, pluginName, false);
        headless_engine_options options = integration_test::quiet_options();
        options.projectDirectory = &directory.path();
        options.checkMemory = false;   // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.allowErrors = true;    // the refused load is an ERROR line of the module manager
        headless_engine engine(options);

        modules::module_manager *manager = engine.context().modules;
        REQUIRE(manager != nullptr);
        const modules::module_id plugin = manager->registry().find(core::string_id(pluginName));
        REQUIRE(manager->registry().is_valid(plugin));
        CHECK(manager->registry().state(plugin) == modules::module_state::FAILED);
        const std::string reason = manager->registry().last_error(plugin).message();
        CHECK(reason.find(pluginName) != std::string::npos);
        CHECK(reason.find(SUBSYSTEM_REFUSAL) != std::string::npos);
        CHECK(reason.find("#351") != std::string::npos);
        CHECK(subsystem_plugin_lines(engine) == said);
        CHECK(engine.logs().count(core::log_level::ERR) == 1);

        // The engine runs without the plugin and stops: no code of the closed library is called on the way out.
        engine.step_frames(3);
        engine.application().shutdown();
        CHECK(subsystem_plugin_lines(engine) == said);
        CHECK(engine.logs().count(core::log_level::ERR) == 1);
    }

    TEST_CASE("regression - code sweep F073 a plugin loaded in a running session that adds an engine subsystem "
              "fails to load, and the session goes on") {
        std::filesystem::path moduleRoot = {};
        std::string_view pluginName = {};
        std::vector<std::string_view> said = {SUBSYSTEM_CALL_RETURNED, SUBSYSTEM_DESTROYED};
        SUBCASE("from its entry") {
            moduleRoot = std::filesystem::path(CONJURE_INTEGRATION_SUBSYSTEM_ENTRY_MODULE_DIR);
            pluginName = SUBSYSTEM_ENTRY_PLUGIN_NAME;
        }
        SUBCASE("from its onActivated") {
            moduleRoot = std::filesystem::path(CONJURE_INTEGRATION_SUBSYSTEM_ACTIVATED_MODULE_DIR);
            pluginName = SUBSYSTEM_ACTIVATED_PLUGIN_NAME;
            said = {SUBSYSTEM_CALL_RETURNED, SUBSYSTEM_PLUGIN_DEACTIVATED, SUBSYSTEM_DESTROYED};
        }
        REQUIRE_FALSE(moduleRoot.empty());
        temp_directory directory("integration_subsystem_running");
        write_host_project(directory.path());
        headless_engine_options options = integration_test::quiet_options();
        options.projectDirectory = &directory.path();
        options.checkMemory = false;   // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.allowErrors = true;    // the refused load is an ERROR line of the module manager
        headless_engine engine(options);
        engine.step_frames(1);

        modules::module_manager *manager = engine.context().modules;
        REQUIRE(manager != nullptr);
        const std::filesystem::path manifest = moduleRoot / pluginName / modules::MODULE_MANIFEST_FILE_NAME;
        const core::result<modules::module_id> added = manager->add_manifest(manifest);
        CONJURE_REQUIRE_OK(added);
        const usize subsystemsBefore = engine.application().subsystems().size();

        const core::result<void> loaded = manager->load(added.value());

        CONJURE_CHECK_ERROR(loaded, modules::module_error::ENTRY_FAILED);
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.get_error().message().find(pluginName) != std::string::npos);
        CHECK(loaded.get_error().message().find(SUBSYSTEM_REFUSAL) != std::string::npos);
        REQUIRE(manager->registry().is_valid(added.value()));
        CHECK(manager->registry().state(added.value()) == modules::module_state::FAILED);
        CHECK(engine.application().subsystems().size() == subsystemsBefore);
        CHECK(subsystem_plugin_lines(engine) == said);

        // The session goes on with the plugin it had, and stops.
        const modules::module_id sample = manager->registry().find(core::string_id(PLUGIN_NAME));
        REQUIRE(manager->registry().is_valid(sample));
        CHECK(manager->registry().state(sample) == modules::module_state::LOADED);
        engine.step_frames(3);
        engine.application().shutdown();
        CHECK(subsystem_plugin_lines(engine) == said);
        CHECK(engine.logs().count(core::log_level::ERR) == 1);
    }

    TEST_CASE("module_plugin - a managed-only reload keeps the plugin's library and every task it queued") {
        temp_directory directory("integration_posting_managed_reload");
        headless_engine engine(posting_host_options(directory));
        const modules::module_id plugin = loaded_posting_plugin(engine);
        engine.step_frames(1);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == ACTIVATION_TASKS);

        u32 hostTasksRun = 0;
        post_host_tasks(engine, hostTasksRun);
        const usize queuedOnCore = core::jobs::main_thread_queue_size();

        // The module deactivates and activates again, but its library stays loaded: nothing is dropped (issue
        // #354 drops tasks only where a library closes), and the next frames run all of them.
        CONJURE_REQUIRE_OK(engine.context().modules->reload(plugin, modules::reload_scope::MANAGED_ONLY));
        CHECK(
          core::jobs::main_thread_queue_size() == queuedOnCore + DEACTIVATION_TASKS_ON_CORE + ACTIVATION_TASKS_ON_CORE
        );

        engine.step_frames(2);
        CHECK(hostTasksRun == 2);
        CHECK(tasks_run(engine, RAN_AT_DEACTIVATION) == DEACTIVATION_TASKS);
        CHECK(tasks_run(engine, RAN_AT_ACTIVATION) == 2 * ACTIVATION_TASKS);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }
}
