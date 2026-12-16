#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_subsystem.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/scene/register.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Startup and shutdown order (docs/design/06_engine_loop.md 3.4, 3.5, D7): the built-in adapters start in
// the documented order, user subsystems follow in push order, post_startup and register_systems run after
// every startup, a failure unwinds in reverse, shutdown is idempotent. A subsystem that cannot register its
// systems stops startup (code sweep F078), and a startup module that took an engine system's name is named in the
// error (#215, 01_ecs.md D13).

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    [[nodiscard]] usize index_of(const std::vector<std::string> &log, std::string_view entry) {
        const auto found = std::find(log.begin(), log.end(), entry);
        REQUIRE(found != log.end());
        return static_cast<usize>(found - log.begin());
    }

    [[nodiscard]] std::vector<std::string> subsystem_names(const application &app) {
        std::vector<std::string> names = {};
        for (const std::unique_ptr<engine_subsystem> &subsystem : app.subsystems()) {
            names.emplace_back(subsystem->name());
        }
        return names;
    }

    [[nodiscard]] bool mentions(const core::error &error, std::string_view text) {
        return error.message().find(text) != std::string::npos;
    }

    /// <summary>
    /// The scene's four systems with their phases (scene/register.cpp).
    /// </summary>
    [[nodiscard]] std::array<std::pair<ecs::system_phase, std::string_view>, 4> scene_systems() {
        return {{
          {ecs::system_phase::FRAME_BEGIN, scene::SYSTEM_APPLY_PENDING_LOADS},
          {ecs::system_phase::TRANSFORM, scene::SYSTEM_APPLY_HIERARCHY_CHANGES},
          {ecs::system_phase::TRANSFORM, scene::SYSTEM_PROPAGATE_TRANSFORMS},
          {ecs::system_phase::FRAME_END, scene::SYSTEM_DESTROY_PENDING},
        }};
    }

    void do_nothing(ecs::system_context &) {}

    /// <summary>
    /// A user subsystem that adds one EXCLUSIVE system of the given name at step 18 and returns the scheduler's
    /// answer.
    /// </summary>
    class name_taker_subsystem final : public engine_subsystem {
        private:
            ecs::system_phase mPhase = ecs::system_phase::UPDATE;
            std::string_view mSystemName = {};

        public:
            name_taker_subsystem(ecs::system_phase phase, std::string_view systemName) :
                mPhase(phase),
                mSystemName(systemName) {}

            ~name_taker_subsystem() override = default;

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "name_taker";
            }

            [[nodiscard]] core::result<void> startup(engine_context &) override {
                return core::result<void>::success();
            }

            [[nodiscard]] core::result<void> register_systems(ecs::scheduler &scheduler, engine_context &) override {
                ecs::system_desc desc = {};
                desc.name = core::string_id(mSystemName);
                desc.phase = mPhase;
                desc.flags = ecs::system_flags::EXCLUSIVE;
                desc.run = &do_nothing;
                CONJURE_TRY(scheduler.add_system(std::move(desc)));
                return core::result<void>::success();
            }

            void shutdown(engine_context &) override {}
    };

    /// <summary>
    /// The static module test.name_thief: one EXCLUSIVE FRAME_END system named like the scene's
    /// destroy_pending system.
    /// </summary>
    modules::module_entry_status name_thief_entry(modules::module_context &context) {
        ecs::system_extension_desc system = {};
        system.name = scene::SYSTEM_DESTROY_PENDING.data();
        system.phase = ecs::system_phase::FRAME_END;
        system.flags = ecs::system_flags::EXCLUSIVE;
        system.run = &do_nothing;
        context.registrar().register_extension(system);
        return modules::module_entry_status::OK;
    }

    constexpr std::string_view NAME_THIEF = "test.name_thief";

    CONJURE_DECLARE_STATIC_MODULE(
      name_thief,
      R"({"schema": 1, "name": "test.name_thief", "version": "1.0.0", "kind": "plugin", "engine": "*"})",
      name_thief_entry
    )

    /// <summary>
    /// A user subsystem that loads test.name_thief through the module manager while startup runs (step 16),
    /// before the engine registers its own systems at step 18: the module keeps the name, as a module loaded at
    /// startup step 15 would.
    /// </summary>
    class name_thief_loader final : public engine_subsystem {
        public:
            name_thief_loader() = default;
            ~name_thief_loader() override = default;

        public:
            [[nodiscard]] std::string_view name() const noexcept override {
                return "name_thief_loader";
            }

            [[nodiscard]] core::result<void> startup(engine_context &context) override {
                if (context.modules == nullptr) {
                    return core::error(core::error_code::INVALID_ARGUMENT, "the modules subsystem did not start");
                }
                const core::result<modules::module_id> added =
                  context.modules->add_static_module(conjure_static_module_name_thief());
                if (!added.has_value()) {
                    return added.get_error();
                }
                return context.modules->load(added.value());
            }

            void shutdown(engine_context &) override {}
    };
}

TEST_SUITE("engine/startup_order") {

    TEST_CASE("startup_order - the built-in adapters start in the documented order") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        const std::vector<std::string> names = subsystem_names(app);
        REQUIRE(names.size() >= 6);
        CHECK(names[0] == "platform");
        CHECK(names[1] == "rhi");
        CHECK(names[2] == "assets");
        CHECK(names[3] == "ecs");
        CHECK(names[4] == "scene");
        CHECK(names.back() == "modules");
        const auto position = [&names](std::string_view name) {
            return static_cast<usize>(std::find(names.begin(), names.end(), name) - names.begin());
        };
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        CHECK(position("audio") == 5);
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        CHECK(position("physics") > position("scene"));
        CHECK(position("physics") < position("modules"));
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(position("renderer") > position("scene"));
        CHECK(position("renderer") < position("modules"));
        // The game UI starts right after the renderer, whose picture it draws on (docs/design/19_ui_system.md 17.3).
        CHECK(position("ui") == position("renderer") + 1);
#endif
        CHECK(position("ui") > position("scene"));
        CHECK(position("ui") < position("modules"));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(position("scripting") < position("modules"));
        CHECK(position("scripting") > position("scene"));
        // Before scripting, so post_startup creates the game's UI before any script's OnCreate.
        CHECK(position("ui") < position("scripting"));
#endif
        app.shutdown();
    }

    TEST_CASE("startup_order - probe subsystems record the documented order") {
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("one", log));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("two", log));
        CONJURE_REQUIRE_OK(app.initialise());

        const std::vector<std::string> names = subsystem_names(app);
        REQUIRE(names.size() >= 2);
        CHECK(names[names.size() - 2] == "one");
        CHECK(names[names.size() - 1] == "two");

        // Startups in push order, then every post_startup, then every register_systems.
        CHECK(index_of(log, "one.startup") < index_of(log, "two.startup"));
        CHECK(index_of(log, "two.startup") < index_of(log, "one.post_startup"));
        CHECK(index_of(log, "one.post_startup") < index_of(log, "two.post_startup"));
        CHECK(index_of(log, "two.post_startup") < index_of(log, "one.register_systems"));
        CHECK(index_of(log, "one.register_systems") < index_of(log, "two.register_systems"));

        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(index_of(log, "one.begin_frame") < index_of(log, "two.begin_frame"));
        CHECK(index_of(log, "two.end_frame") < index_of(log, "one.end_frame"));

        app.shutdown();
        CHECK(index_of(log, "two.shutdown") < index_of(log, "one.shutdown"));
        CHECK(std::count(log.begin(), log.end(), "one.shutdown") == 1);
    }

    TEST_CASE("startup_order - the third probe failing unwinds the two before it in reverse") {
        log_capture logs = {};
        logs.allow_errors();
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("one", log));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("two", log));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("three", log, true));
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::LAYER_ATTACH_FAILED);
        CHECK(app.state() == application_state::CREATED);
        CHECK(app.subsystems().empty());
        CHECK(app.context().world == nullptr);
        CHECK(app.context().jobs == nullptr);

        const std::vector<std::string> expected = {
            "one.startup", "two.startup", "three.startup", "three.shutdown", "two.shutdown", "one.shutdown"
        };
        CHECK(log == expected);
        CHECK(engine_test::filter_log(log, "one.post_startup").empty());
        CHECK(logs.contains(core::log_level::ERR, "startup failed"));
    }

    TEST_CASE("startup_order - a post_startup failure unwinds every started subsystem") {
        log_capture logs = {};
        logs.allow_errors();
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("one", log));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("two", log, false, true));
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::SCRIPT_RUNTIME_NOT_FOUND);
        CHECK(app.state() == application_state::CREATED);
        CHECK(index_of(log, "two.post_startup") < index_of(log, "two.shutdown"));
        CHECK(index_of(log, "two.shutdown") < index_of(log, "one.shutdown"));
        CHECK(engine_test::filter_log(log, "one.register_systems").empty());
    }

    TEST_CASE("startup_order - user subsystems survive a failed initialise and start on the next attempt") {
        log_capture logs = {};
        logs.allow_errors();
        std::vector<std::string> log = {};
        engine_config broken = engine_test::inline_config();
        broken.rendering.enabled = true;
        broken.rendering.backend = rhi_backend_choice::NULL_DEVICE;
        broken.rendering.shaderDirectory = "nowhere/shaders";
        application_desc desc = engine_test::make_desc(broken);
        application app(std::move(desc));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("user", log));
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::RENDERER_INIT_FAILED);
        CHECK(app.state() == application_state::CREATED);
        CHECK(engine_test::filter_log(log, "user.startup").empty());
        CHECK(engine_test::filter_log(log, "user.destroyed").empty());
#else
        CONJURE_REQUIRE_OK(app.initialise());
        app.shutdown();
#endif
        log.clear();
        // The failing piece is a configuration matter; the object itself is reusable.
        engine_config fixed = engine_test::inline_config();
        application again(engine_test::make_desc(fixed));
        again.add_subsystem(std::make_unique<engine_test::probe_subsystem>("user2", log));
        CONJURE_REQUIRE_OK(again.initialise());
        CHECK_FALSE(engine_test::filter_log(log, "user2.startup").empty());
        again.shutdown();
    }

    TEST_CASE("startup_order - shutdown is idempotent and the destructor finishes a running application") {
        std::vector<std::string> log = {};
        {
            application app(engine_test::make_desc(engine_test::inline_config()));
            app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("probe", log));
            CONJURE_REQUIRE_OK(app.initialise());
            app.shutdown();
            app.shutdown();
            CHECK(std::count(log.begin(), log.end(), "probe.shutdown") == 1);
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(std::count(log.begin(), log.end(), "probe.startup") == 2);
        }
        CHECK(std::count(log.begin(), log.end(), "probe.shutdown") == 2);
        CHECK(std::count(log.begin(), log.end(), "probe.destroyed") == 1);
    }

    TEST_CASE("regression - review finding 1: a step-20 failure detaches the layers attached at step 19") {
        log_capture logs = {};
        logs.allow_errors();
        std::vector<std::string> log = {};
        temp_directory directory("engine_step20_detach");
        project loaded = engine_test::write_project(directory.path(), "noscene", "scenes/missing.scene.json");
        engine_config config = engine_test::inline_config();
        config.projectPath = loaded.root_directory();
        loaded.apply_to(config);
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        application app(std::move(desc));
        app.layers().push_layer(std::make_unique<engine_test::probe_layer>("L", log));

        CONJURE_CHECK_ERROR(app.initialise(), engine_error::STARTUP_SCENE_FAILED);
        CHECK(app.state() == application_state::CREATED);
        CHECK_FALSE(app.layers().is_attached());
        const std::vector<std::string> expected = {"L.attach", "L.detach"};
        CHECK(log == expected);

        // The object is reusable: the next attempt attaches (and, failing the same way, detaches) again instead
        // of hitting the attached-twice guard with dangling context pointers.
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::STARTUP_SCENE_FAILED);
        CHECK_FALSE(app.layers().is_attached());
        CHECK(std::count(log.begin(), log.end(), "L.attach") == 2);
        CHECK(std::count(log.begin(), log.end(), "L.detach") == 2);
    }

    TEST_CASE("regression - code sweep F078 a subsystem that cannot register its systems stops initialise") {
        log_capture logs = {};
        logs.allow_errors();
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("one", log));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("two", log, false, false, true));
        const core::result<void> started = app.initialise();
        CONJURE_CHECK_ERROR(started, engine_error::SCHEDULER_CONFLICT);
        REQUIRE_FALSE(started.has_value());
        CHECK(mentions(started.get_error(), "subsystem 'two'"));
        CHECK(mentions(started.get_error(), "two refused to register its systems"));
        CHECK(app.state() == application_state::CREATED);
        CHECK(app.subsystems().empty());
        CHECK(app.context().scheduler == nullptr);

        // Registration stopped at the failure and every started subsystem unwound in reverse.
        CHECK(index_of(log, "one.register_systems") < index_of(log, "two.register_systems"));
        CHECK(index_of(log, "two.register_systems") < index_of(log, "two.shutdown"));
        CHECK(index_of(log, "two.shutdown") < index_of(log, "one.shutdown"));
        CHECK(logs.contains(core::log_level::ERR, "startup failed"));
    }

    TEST_CASE("regression - code sweep F078 a user subsystem that takes an engine system's name fails initialise") {
        log_capture logs = {};
        logs.allow_errors();
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(
          std::make_unique<name_taker_subsystem>(ecs::system_phase::FRAME_END, scene::SYSTEM_DESTROY_PENDING)
        );
        const core::result<void> started = app.initialise();
        CONJURE_CHECK_ERROR(started, engine_error::SCHEDULER_CONFLICT);
        REQUIRE_FALSE(started.has_value());
        // User subsystems register after the engine's: the engine holds the name, the user subsystem is refused, and
        // no module is blamed.
        CHECK(mentions(started.get_error(), "subsystem 'name_taker'"));
        CHECK(mentions(started.get_error(), scene::SYSTEM_DESTROY_PENDING));
        CHECK_FALSE(mentions(started.get_error(), "module '"));
        CHECK(app.state() == application_state::CREATED);
    }

    TEST_CASE("regression - #215 a startup module that takes an engine system's name stops startup naming both") {
        {
            log_capture logs = {};
            logs.allow_errors();
            application app(engine_test::make_desc(engine_test::inline_config()));
            app.add_subsystem(std::make_unique<name_thief_loader>());
            const core::result<void> started = app.initialise();
            CONJURE_CHECK_ERROR(started, engine_error::SCHEDULER_CONFLICT);
            REQUIRE_FALSE(started.has_value());
            CHECK(mentions(started.get_error(), "subsystem 'scene'"));
            CHECK(mentions(started.get_error(), std::string("module '") + std::string(NAME_THIEF) + "'"));
            CHECK(mentions(started.get_error(), std::string("'") + std::string(scene::SYSTEM_DESTROY_PENDING) + "'"));
            CHECK(mentions(started.get_error(), "FRAME_END"));
            CHECK(app.state() == application_state::CREATED);
            CHECK(app.context().scheduler == nullptr);
            CHECK(app.context().modules == nullptr);

            // The unwind left no module, consumer record or scheduler entry behind: the same object starts again
            // from scratch and is refused the same way, not with 'already loaded' or a stale holder.
            const core::result<void> again = app.initialise();
            CONJURE_CHECK_ERROR(again, engine_error::SCHEDULER_CONFLICT);
            REQUIRE_FALSE(again.has_value());
            CHECK(again.get_error().message() == started.get_error().message());
            CHECK(app.state() == application_state::CREATED);
            CHECK(app.context().scheduler == nullptr);
            CHECK(app.context().modules == nullptr);
        }

        // The control: a start without the module holds every engine system under its own name.
        application clean(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(clean.initialise());
        ecs::scheduler &scheduler = CONJURE_REQUIRE_NOT_NULL(clean.context().scheduler);
        for (const auto &[phase, name] : scene_systems()) {
            CAPTURE(name);
            CHECK(scheduler.find_system(phase, core::string_id(name)).is_valid());
        }
        const modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(clean.context().modules);
        CHECK_FALSE(manager.registry().find(core::string_id(NAME_THIEF)).is_valid());
        CONJURE_REQUIRE_OK(clean.step_frame());
        clean.shutdown();
    }

    TEST_CASE("startup_order - initialise twice is ALREADY_INITIALISED without disturbing the running instance") {
        std::vector<std::string> log = {};
        application app(engine_test::make_desc(engine_test::inline_config()));
        app.add_subsystem(std::make_unique<engine_test::probe_subsystem>("probe", log));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_CHECK_ERROR(app.initialise(), engine_error::ALREADY_INITIALISED);
        CHECK(app.state() == application_state::RUNNING);
        CHECK(std::count(log.begin(), log.end(), "probe.startup") == 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        app.shutdown();
    }
}
