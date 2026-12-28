#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"
#include "conjure/testing/test_environment.h"
#include "integration_engine_support.h"

#include "ui/capability_table.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/engine_context.h"
#include "conjure/platform/event.h"
#include "conjure/platform/null_backend.h"
#include "conjure/ui/context.h"
#include "conjure/ui/contract.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/instance.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/bindings/bindings_subsystem.h"
    #include "conjure/core/process.h"
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/null_script_host.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The proposal's acceptance criteria as docs/design/19_ui_system.md 2.1 names them, on the Grid Sweeper-shaped HUD of
// tests/assets/projects/ui_hud booted on headless_engine with the renderer on the null device: the halves this build
// implements. 01: the capability table admits everything the fixture's document asks for and nothing gameplay, and a
// click that runs the document's route leaves the world as it was. 03: the facade's typed handle and the dynamic
// handle read each other's writes before publication. 04: the registry's two STARTUP instances of the one document
// keep their own values, pictures and subscriptions. 08: writes staged between two frames publish as one group in the
// next step 3 and one step-4 pass evaluates every binding they touch once. 19: a step-1 click whose step-2 handler
// writes a property shows that value in the same frame's draw data, matched vertex for vertex against the second
// instance holding the value; once through the null script host's hook and once through the fixture's C# handler.
// The extraction into render_scene::uiLists is a copy of these draw data (tests/engine/test_ui_subsystem.cpp).

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view ACCEPTANCE_DOCUMENT = "assets://ui/hud.ui.json";

    // ScoreHud.ContractHash of the fixture's ScoreProbe.cs, the typed facade the [dotnet] case compiles.
    constexpr u64 ACCEPTANCE_CONTRACT_HASH = 0x4D3EF2EDB0EBCF21ULL;

    /// <summary>
    /// Copies tests/assets/projects/ui_hud into 'directory'/ui_hud and returns that path: the asset scan writes .meta
    /// files and a cache next to the sources, so the fixture is never opened in place.
    /// </summary>
    [[nodiscard]] std::filesystem::path acceptance_copy_fixture(const temp_directory &directory) {
        const std::filesystem::path target = directory.path() / "ui_hud";
        std::error_code status = {};
        std::filesystem::copy(repo_asset("projects/ui_hud"), target, std::filesystem::copy_options::recursive, status);
        REQUIRE_MESSAGE(!status, "copying the ui_hud project failed: " << status.message());
        return target;
    }

    /// <summary>
    /// The fixture's runtime: the renderer on the null device and, where the build has scripting, the null script
    /// host, whose hook stands in for Game code's handlers.
    /// </summary>
    [[nodiscard]] headless_engine_options acceptance_options(const std::filesystem::path &project) {
        headless_engine_options options = integration_test::renderer_options();
        options.projectDirectory = &project;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        options.enableScripting = true;
        options.useNullScriptHost = true;
#endif
        return options;
    }

    /// <summary>
    /// Copies the fixture for the null script host: beside project.json's managed/Game.dll, which no case builds,
    /// the host's classes file names the one class the startup scene uses, so the assembly "loads" and the scene's
    /// script resolves with no .NET runtime.
    /// </summary>
    [[nodiscard]] std::filesystem::path acceptance_copy_for_null_host(const temp_directory &directory) {
        const std::filesystem::path project = acceptance_copy_fixture(directory);
        integration_test::write_file(
          project / "managed" / "Game.classes.json",
          R"({"classes": [{"name": "Game.ScoreProbe", "callbacks": ["CREATE", "DESTROY"]}]})"
        );
        return project;
    }

    /// <summary>
    /// One frame's paint of the GAME context, copied.
    /// </summary>
    struct acceptance_picture {
        std::vector<ui::draw_vertex> vertices = {};
        std::vector<u32> indices = {};
        std::vector<ui::draw_command> commands = {};
        std::vector<ui::text_effect> effects = {};
        math::urect viewport = {};
    };

    [[nodiscard]] acceptance_picture acceptance_copy_picture(const ui::draw_data &drawn) {
        return acceptance_picture{drawn.vertices, drawn.indices, drawn.commands, drawn.effects, drawn.viewport};
    }

    [[nodiscard]] bool acceptance_same_commands(const ui::draw_command &left, const ui::draw_command &right) {
        return left.clip == right.clip && left.texture == right.texture && left.glyphs == right.glyphs
          && left.firstIndex == right.firstIndex && left.indexCount == right.indexCount
          && left.material == right.material && left.effect == right.effect;
    }

    /// <summary>
    /// True when two pictures hold the same viewport, the same vertices byte for byte, the same indices, commands and
    /// text effects.
    /// </summary>
    [[nodiscard]] bool acceptance_same(const acceptance_picture &left, const acceptance_picture &right) {
        static_assert(sizeof(ui::draw_vertex) == 24, "draw_vertex has no padding to compare");
        if (left.viewport != right.viewport || left.vertices.size() != right.vertices.size()
            || left.indices != right.indices || left.effects != right.effects
            || left.commands.size() != right.commands.size()) {
            return false;
        }
        if (!left.vertices.empty()
            && std::memcmp(left.vertices.data(), right.vertices.data(), left.vertices.size() * sizeof(ui::draw_vertex))
                 != 0) {
            return false;
        }
        for (usize index = 0; index < left.commands.size(); ++index) {
            if (!acceptance_same_commands(left.commands[index], right.commands[index])) {
                return false;
            }
        }
        return true;
    }

    /// <summary>
    /// The fixture booted, with its document loaded and the members the cases address. Holding the document's handle
    /// keeps the asset resident for the run.
    /// </summary>
    class acceptance_rig {
        public:
            temp_directory directory;
            std::filesystem::path project;
            headless_engine engine;
            assets::asset_handle document = {};
            u64 contractHash = 0;
            ui::member_index score = ui::NO_MEMBER;
            ui::member_index maxScore = ui::NO_MEMBER;
            ui::member_index paused = ui::NO_MEMBER;
            ui::member_index pauseRequested = ui::NO_MEMBER;
            ui::instance_handle hud = {};
            ui::instance_handle second = {};

        public:
            explicit acceptance_rig(std::string_view name) :
                directory(name),
                project(acceptance_copy_for_null_host(directory)),
                engine(acceptance_options(project)) {
                load_members();
            }

            acceptance_rig(const acceptance_rig &) = delete;
            acceptance_rig &operator=(const acceptance_rig &) = delete;

        public:
            [[nodiscard]] ui::ui_runtime &runtime() {
                return CONJURE_REQUIRE_NOT_NULL(engine.context().ui);
            }

            /// <summary>
            /// The value Game code reads from 'instance' through the facade's typed handle (an INT or a BOOL member).
            /// </summary>
            [[nodiscard]] ui::value_view read(ui::instance_handle instance, ui::member_index member) {
                const core::result<ui::value_view> value = runtime().get_value(instance, contractHash, member);
                CONJURE_REQUIRE_OK(value);
                return value.value();
            }

            void write(ui::instance_handle instance, ui::member_index member, const ui::value_view &value) {
                CONJURE_REQUIRE_OK(runtime().set_value(instance, contractHash, member, value));
            }

            /// <summary>
            /// Shows 'instance' as the screen and steps until a frame paints nothing new (at most eight), so every
            /// glyph it uses is in the pool and the next frame's paint depends only on its values.
            /// </summary>
            void show_and_settle(ui::instance_handle instance) {
                CONJURE_REQUIRE_OK(runtime().show_screen(instance));
                engine.step_frames(1);
                u64 paints = runtime().counters().paintsRun;
                for (u32 frame = 0; frame < 8; ++frame) {
                    engine.step_frames(1);
                    const u64 now = runtime().counters().paintsRun;
                    if (now == paints) {
                        return;
                    }
                    paints = now;
                }
                FAIL("the HUD kept repainting for eight frames");
            }

            /// <summary>
            /// The GAME context's draw data of the last frame.
            /// </summary>
            [[nodiscard]] acceptance_picture picture() {
                return acceptance_copy_picture(CONJURE_REQUIRE_NOT_NULL(runtime().draw_data_of(ui::GAME_CONTEXT)));
            }

            /// <summary>
            /// Queues a move onto the centre of PauseButton as the window's input of the next frame. The button sits 48
            /// reference pixels in from the surface's right edge and 40 below its top, 64 square; the surface's scale
            /// maps reference pixels onto it.
            /// </summary>
            void point_at_pause_button() {
                ui::ui_context &context = runtime().game_context();
                const math::rect surface = context.surface();
                const f32 scale = context.scale();
                const math::vec2 centre(surface.max.x - 80.0f * scale, surface.min.y + 72.0f * scale);
                platform::null_backend &window = engine.window();
                REQUIRE(window.framebuffer_size() == window.window_size());
                window.push_event(platform::event(platform::mouse_move_event{.position = centre}));
            }

            /// <summary>
            /// Queues the pointer's leaving the window.
            /// </summary>
            void take_pointer_away() {
                engine.window().push_event(platform::event(platform::cursor_enter_event{.entered = false}));
            }

            /// <summary>
            /// Queues point_at_pause_button's move and a left press and release there, all of the next frame.
            /// </summary>
            void click_pause_button() {
                point_at_pause_button();
                platform::null_backend &window = engine.window();
                for (const platform::button_action action :
                     {platform::button_action::PRESS, platform::button_action::RELEASE}) {
                    platform::mouse_button_event event = {};
                    event.button = platform::mouse_button::LEFT;
                    event.action = action;
                    window.push_event(platform::event(event));
                }
            }

        private:
            void load_members() {
                assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(engine.context().assets);
                const std::optional<assets::asset_id> id = assets.find(ACCEPTANCE_DOCUMENT);
                REQUIRE(id.has_value());
                core::result<assets::asset_handle> loaded = assets.load_blocking(*id);
                CONJURE_REQUIRE_OK(loaded);
                document = std::move(loaded).value();
                const ui::ui_document &hudDocument = CONJURE_REQUIRE_NOT_NULL(document.get<ui::ui_document>());
                contractHash = hudDocument.contract_hash();
                const ui::contract &contract = hudDocument.contract();
                const auto property = [&contract](std::string_view name) {
                    const ui::contract_property *found = contract.find_property(name);
                    REQUIRE_MESSAGE(found != nullptr, name);
                    return found->index;
                };
                score = property("Score");
                maxScore = property("MaxScore");
                paused = property("Paused");
                const ui::contract_event *event = contract.find_event("PauseRequested");
                REQUIRE(event != nullptr);
                pauseRequested = event->index;
                hud = runtime().find_registered(ui::GAME_CONTEXT, "Hud");
                second = runtime().find_registered(ui::GAME_CONTEXT, "SecondHud");
                REQUIRE(hud.is_valid());
                REQUIRE(second.is_valid());
            }
    };

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// Removes the null script host's UI event hook when the case leaves, a failed REQUIRE included, so no hook
    /// outlives the locals it captures.
    /// </summary>
    class acceptance_hook_reset {
        public:
            explicit acceptance_hook_reset(scripting::null_script_host &host) :
                mHost(host) {
            }

            ~acceptance_hook_reset() {
                mHost.set_ui_event_hook({});
            }

            acceptance_hook_reset(const acceptance_hook_reset &) = delete;
            acceptance_hook_reset &operator=(const acceptance_hook_reset &) = delete;

        private:
            scripting::null_script_host &mHost;
    };
#endif

    // What a route may do (9.2): raise a declared event, or change what is presented, namely which screens and menus
    // are shown (16.4) and which state an element has (15.2).
    constexpr std::array<std::string_view, 7> ACCEPTANCE_ACTION_NAMES = {
      "emit",
      "show",
      "push",
      "hide",
      "pop",
      "back",
      "set_state",
    };

    // Gameplay a document must never reach: world, entity, component, scene, physics, input and C# member names.
    constexpr std::array<std::string_view, 10> ACCEPTANCE_GAMEPLAY_NAMES = {
      "spawn",
      "destroy",
      "set_component",
      "add_component",
      "load_scene",
      "query_world",
      "raycast",
      "apply_force",
      "call_method",
      "set_input_map",
    };

    /// <summary>
    /// One capability a document asks for, its name copied out of the parsed text.
    /// </summary>
    struct acceptance_asked {
        ui::detail::capability_kind kind = ui::detail::capability_kind::ACTION;
        std::string name = {};
    };

    /// <summary>
    /// Every capability the fixture's document asks for: each route's event and actions, each binding's converters.
    /// </summary>
    [[nodiscard]] std::vector<acceptance_asked> acceptance_document_capabilities() {
        const std::string text = integration_test::read_file(repo_asset("projects/ui_hud/assets/ui/hud.ui.json"));
        core::result<core::json::document> parsed = core::json::parse(text);
        CONJURE_REQUIRE_OK(parsed);
        const core::json::value root = parsed.value().root();
        std::vector<acceptance_asked> asked = {};
        for (const core::json::value route : root["routes"]) {
            asked.push_back({ui::detail::capability_kind::ELEMENT_EVENT, std::string(route["on"].as_string())});
            for (const core::json::value action : route["do"]) {
                asked.push_back({ui::detail::capability_kind::ACTION, std::string(action["do"].as_string())});
            }
        }
        for (const core::json::value binding : root["bindings"]) {
            for (const core::json::value converter : binding["convert"]) {
                for (const auto [key, item] : converter.members()) {
                    static_cast<void>(item);
                    asked.push_back({ui::detail::capability_kind::CONVERTER, std::string(key)});
                }
            }
        }
        return asked;
    }

#if defined(CONJURE_INTEGRATION_TEST_HAS_DOTNET) && CONJURE_INTEGRATION_TEST_HAS_DOTNET
    /// <summary>
    /// The headless_engine_options::addSubsystems hook: the scripting bindings, as the runtime and the editor add
    /// them. They fill the native table's ui_* entries the fixture's script calls.
    /// </summary>
    void acceptance_add_bindings(engine::application &application) {
        application.add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
    }
#endif
}

TEST_SUITE("integration/ui_acceptance") {

    TEST_CASE("ui_acceptance - 01 frontend has no gameplay capability and creates elements from templates") {
        // The table is closed (test_capabilities.cpp diffs it against the approved list); every row is an action,
        // converter, element event or presentation service, and nothing the fixture's document asks for lies outside
        // it.
        const std::vector<acceptance_asked> asked = acceptance_document_capabilities();
        REQUIRE(asked.size() == 5);
        for (const acceptance_asked &capability : asked) {
            CAPTURE(capability.name);
            CHECK(ui::detail::admits(capability.kind, capability.name));
        }
        // The table's actions raise a declared event or change the presentation, and its services are presentation's
        // own; no gameplay operation is admitted under any kind.
        for (const ui::detail::capability &row : ui::detail::CAPABILITY_TABLE) {
            CAPTURE(row.name);
            if (row.kind == ui::detail::capability_kind::ACTION) {
                CHECK(std::ranges::find(ACCEPTANCE_ACTION_NAMES, row.name) != ACCEPTANCE_ACTION_NAMES.end());
            } else if (row.kind == ui::detail::capability_kind::SERVICE) {
                CHECK((row.name == "document_assets" || row.name == "glyph_lookup"));
            }
        }
        for (const ui::detail::capability_kind kind :
             {ui::detail::capability_kind::ACTION,
              ui::detail::capability_kind::CONVERTER,
              ui::detail::capability_kind::ELEMENT_EVENT,
              ui::detail::capability_kind::SERVICE}) {
            for (const std::string_view name : ACCEPTANCE_GAMEPLAY_NAMES) {
                CAPTURE(name);
                CHECK_FALSE(ui::detail::admits(kind, name));
            }
        }

        acceptance_rig rig("ui_acceptance_01");
        // Both registrations are instances of the one document: shown with the same values they paint the same
        // elements, so each was built from the document's tree.
        rig.show_and_settle(rig.second);
        const acceptance_picture second = rig.picture();
        rig.show_and_settle(rig.hud);
        const acceptance_picture first = rig.picture();
        CHECK_FALSE(first.commands.empty());
        CHECK(acceptance_same(first, second));

        // A click runs the button's route, whose only effect is a queued PauseRequested for Game code: the world,
        // its entities and the frontend's values stay as they were.
        const u64 worldBefore = rig.engine.world_hash();
        const usize entitiesBefore = rig.engine.world().entity_count();
        const u64 queuedBefore = rig.runtime().counters().occurrencesQueued;
        rig.click_pause_button();
        rig.engine.step_frames(1);
        rig.engine.step_frames(1);
        CHECK(rig.runtime().counters().occurrencesQueued == queuedBefore + 1);
        CHECK(rig.engine.world_hash() == worldBefore);
        CHECK(rig.engine.world().entity_count() == entitiesBefore);
        CHECK_FALSE(rig.read(rig.hud, rig.paused).as_bool());
        // The button is drawn lighter while the pointer is over it. Nothing else changed, so the first picture is back
        // when the pointer has left.
        rig.take_pointer_away();
        rig.engine.step_frames(1);
        CHECK(acceptance_same(rig.picture(), first));
    }

    TEST_CASE("ui_acceptance - 03 typed and dynamic handles share one value under read-your-writes") {
        acceptance_rig rig("ui_acceptance_03");
        CHECK(rig.contractHash == ACCEPTANCE_CONTRACT_HASH);
        // The C# facade the [dotnet] case compiles pins the same hash.
        const std::string probe =
          integration_test::read_file(repo_asset("projects/ui_hud/assets/scripts/ScoreProbe.cs"));
        CHECK(probe.find(std::format("ContractHash = 0x{:X}UL;", ACCEPTANCE_CONTRACT_HASH)) != std::string::npos);
        ui::ui_context &context = rig.runtime().game_context();
        rig.show_and_settle(rig.hud);
        const acceptance_picture before = rig.picture();

        // A typed write is the dynamic handle's next read, and the other way round, before step 3 publishes either.
        rig.write(rig.hud, rig.score, ui::value_view::of_int(41));
        core::result<ui::value_view> dynamic = context.read(rig.hud, rig.score);
        CONJURE_REQUIRE_OK(dynamic);
        CHECK(dynamic.value().as_int() == 41);
        const ui::change_cause cause = {.method = ui::change_method::SCRIPT};
        CONJURE_REQUIRE_OK(
          context.stage(rig.hud, rig.score, ui::value_view::of_int(42), ui::change_origin::BACKEND, cause)
        );
        CHECK(rig.read(rig.hud, rig.score).as_int() == 42);
        const ui::ui_instance &instance = CONJURE_REQUIRE_NOT_NULL(context.find(rig.hud));
        CHECK(instance.store().read_published(rig.score).as_int() == 0);
        CHECK(acceptance_same(rig.picture(), before));

        // A facade of another contract reaches nothing.
        CONJURE_CHECK_ERROR(
          rig.runtime().set_value(rig.hud, rig.contractHash ^ 1u, rig.score, ui::value_view::of_int(7)),
          ui::ui_error::CONTRACT_MISMATCH
        );
        CHECK(rig.read(rig.hud, rig.score).as_int() == 42);

        // Step 3 publishes the one value both handles wrote last.
        rig.engine.step_frames(1);
        CHECK(instance.store().read_published(rig.score).as_int() == 42);
        dynamic = context.read(rig.hud, rig.score);
        CONJURE_REQUIRE_OK(dynamic);
        CHECK(dynamic.value().as_int() == 42);
        CHECK_FALSE(acceptance_same(rig.picture(), before));
    }

    TEST_CASE("ui_acceptance - 04 two instances keep independent values, visuals and subscriptions") {
        acceptance_rig rig("ui_acceptance_04");
        CHECK(rig.hud != rig.second);
        rig.write(rig.hud, rig.score, ui::value_view::of_int(150));
        CHECK(rig.read(rig.hud, rig.score).as_int() == 150);
        CHECK(rig.read(rig.second, rig.score).as_int() == 0);

        rig.show_and_settle(rig.hud);
        const acceptance_picture hudPicture = rig.picture();
        rig.show_and_settle(rig.second);
        const acceptance_picture secondPicture = rig.picture();
        CHECK_FALSE(acceptance_same(hudPicture, secondPicture));
        CHECK(rig.read(rig.second, rig.score).as_int() == 0);

        // Once the second holds the same value, its picture is the first's: the difference was the value alone.
        rig.write(rig.second, rig.score, ui::value_view::of_int(150));
        rig.engine.step_frames(1);
        CHECK(acceptance_same(rig.picture(), hudPicture));

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // A subscription to Score's Changed event on each instance: a write to one reaches only its own.
        scripting::script_runtime &scripts = CONJURE_REQUIRE_NOT_NULL(rig.engine.context().scripting);
        auto &host = static_cast<scripting::null_script_host &>(scripts.host());
        std::vector<conjure_ui_event_record> seen = {};
        const acceptance_hook_reset resetHook(host);
        host.set_ui_event_hook([&seen](const conjure_ui_event_record &record, std::span<const u8>) {
            seen.push_back(record);
            return conjure_ui_event_status::DELIVERED;
        });
        ui::subscription_desc onHud = {
          .instance = rig.hud, .event = rig.score, .managedSlot = 1, .managedGeneration = 1
        };
        ui::subscription_desc onSecond = onHud;
        onSecond.instance = rig.second;
        onSecond.managedSlot = 2;
        CONJURE_REQUIRE_OK(rig.runtime().subscribe(onHud));
        CONJURE_REQUIRE_OK(rig.runtime().subscribe(onSecond));
        rig.write(rig.second, rig.score, ui::value_view::of_int(160));
        rig.engine.step_frames(2);
        REQUIRE(seen.size() == 1);
        CHECK(seen[0].instance == rig.second.to_u64());
        CHECK(seen[0].subscription == 2);
        seen.clear();
        rig.write(rig.hud, rig.score, ui::value_view::of_int(170));
        rig.engine.step_frames(2);
        REQUIRE(seen.size() == 1);
        CHECK(seen[0].instance == rig.hud.to_u64());
        CHECK(seen[0].subscription == 1);
#endif
    }

    TEST_CASE("ui_acceptance - 08 step-2 writes publish as one group and one reaction pass sees them all") {
        acceptance_rig rig("ui_acceptance_08");
        rig.show_and_settle(rig.hud);
        const acceptance_picture before = rig.picture();
        const ui::runtime_counters start = rig.runtime().counters();

        // Three related writes staged before the next frame's step 3, as Game code's step 2 stages them: staging runs
        // no frontend code and changes no picture.
        rig.write(rig.hud, rig.score, ui::value_view::of_int(50));
        rig.write(rig.hud, rig.maxScore, ui::value_view::of_int(100));
        rig.write(rig.hud, rig.paused, ui::value_view::of_bool(true));
        const ui::runtime_counters staged = rig.runtime().counters();
        CHECK(staged.instancesPublished == start.instancesPublished);
        CHECK(staged.bindingsEvaluated == start.bindingsEvaluated);
        CHECK(staged.paintsRun == start.paintsRun);
        CHECK(acceptance_same(rig.picture(), before));

        // The next step 3 publishes the three as one instance's group, and step 4 evaluates each binding they touch
        // once: the label from Score, the bar from Score and MaxScore together, the pause label from Paused.
        rig.engine.step_frames(1);
        const ui::runtime_counters published = rig.runtime().counters();
        CHECK(published.instancesPublished == start.instancesPublished + 1);
        CHECK(published.changesPublished == start.changesPublished + 3);
        CHECK(published.bindingsEvaluated == start.bindingsEvaluated + 3);
        CHECK(published.paintsRun == start.paintsRun + 1);

        // The frame painted the three values together: the second instance holding them paints the same picture.
        const acceptance_picture grouped = rig.picture();
        rig.write(rig.second, rig.score, ui::value_view::of_int(50));
        rig.write(rig.second, rig.maxScore, ui::value_view::of_int(100));
        rig.write(rig.second, rig.paused, ui::value_view::of_bool(true));
        rig.show_and_settle(rig.second);
        CHECK(acceptance_same(rig.picture(), grouped));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("ui_acceptance - 19 every step-1 interaction whose handler writes a property renders in the same frame") {
        acceptance_rig rig("ui_acceptance_19");
        // The reference: the second instance holding the value the handler will write, shown first so that every
        // glyph the written text needs is already in the pool. The click leaves the pointer over the button, which
        // draws it lighter, so the reference is what the second instance looks like under the pointer.
        rig.write(rig.second, rig.paused, ui::value_view::of_bool(true));
        rig.show_and_settle(rig.second);
        const acceptance_picture unpointed = rig.picture();
        rig.point_at_pause_button();
        rig.engine.step_frames(1);
        const acceptance_picture reference = rig.picture();
        CHECK_FALSE(acceptance_same(reference, unpointed));
        rig.take_pointer_away();
        rig.show_and_settle(rig.hud);
        const acceptance_picture idle = rig.picture();
        REQUIRE_FALSE(acceptance_same(idle, reference));

        // The handler Game code subscribed to PauseRequested writes Paused while step 2a dispatches the click.
        scripting::script_runtime &scripts = CONJURE_REQUIRE_NOT_NULL(rig.engine.context().scripting);
        auto &host = static_cast<scripting::null_script_host &>(scripts.host());
        u32 handled = 0;
        ui::ui_runtime &runtime = rig.runtime();
        core::result<void> written = core::result<void>::success();
        const acceptance_hook_reset resetHook(host);
        const auto pause = [&](const conjure_ui_event_record &record, std::span<const u8>) {
            if (record.instance == rig.hud.to_u64() && record.member == rig.pauseRequested) {
                ++handled;
                if (written.has_value()) {
                    written = runtime.set_value(rig.hud, rig.contractHash, rig.paused, ui::value_view::of_bool(true));
                }
            }
            return conjure_ui_event_status::DELIVERED;
        };
        host.set_ui_event_hook(pause);
        ui::subscription_desc subscription = {};
        subscription.instance = rig.hud;
        subscription.event = rig.pauseRequested;
        subscription.managedSlot = 1;
        subscription.managedGeneration = 1;
        CONJURE_REQUIRE_OK(rig.runtime().subscribe(subscription));

        // The click is input of the next frame (step 1); that same frame's draw data hold the written value.
        rig.click_pause_button();
        rig.engine.step_frames(1);
        CONJURE_REQUIRE_OK(written);
        CHECK(handled == 1);
        CHECK(rig.read(rig.hud, rig.paused).as_bool());
        CHECK(acceptance_same(rig.picture(), reference));
        rig.engine.step_frames(1);
        CONJURE_REQUIRE_OK(written);
        CHECK(handled == 1);
        CHECK(acceptance_same(rig.picture(), reference));
    }
#endif

#if defined(CONJURE_INTEGRATION_TEST_HAS_DOTNET) && CONJURE_INTEGRATION_TEST_HAS_DOTNET
    TEST_CASE("ui_acceptance - 19 a C# handler's write renders in the frame of the click that raised it [dotnet][slow]"
              * doctest::timeout(600)) {
        // The fixture's scripts are built with the real dotnet, against the managed SDK this tree built, into the
        // copy's managed/Game.dll (project.json's assembly). ScoreProbe writes Score = 120 in OnCreate and its
        // PauseRequested handler writes Paused.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("ui_acceptance_19_dotnet");
        const std::filesystem::path project = acceptance_copy_fixture(directory);
        REQUIRE_MESSAGE(
          std::filesystem::is_regular_file(project / "Game.csproj"),
          "tests/assets/projects/ui_hud/Game.csproj is missing"
        );
        const std::filesystem::path assembly = project / "managed" / "Game.dll";
        core::process_desc build = {};
        build.executable = CONJURE_INTEGRATION_TEST_DOTNET;
        build.arguments = {
            "build",
            (project / "Game.csproj").generic_string(),
            "-c",
            "Release",
            "-o",
            assembly.parent_path().generic_string(),
            "--artifacts-path",
            (directory.path() / "artifacts").generic_string(),
            "--nologo",
            "-p:ConjureManagedDir=" + std::string(CONJURE_INTEGRATION_MANAGED_SDK_DIR),
        };
        // From the source root, so that the SDK global.json pins builds the scripts.
        build.workingDirectory = std::filesystem::path(CONJURE_INTEGRATION_SOURCE_DIR);
        build.environment = {{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}};
        build.mergeStderr = true;
        build.timeoutSeconds = 360.0;
        const core::result<core::process_result> built = core::process::run(build);
        CONJURE_REQUIRE_OK(built);
        REQUIRE_FALSE(built.value().timedOut);
        REQUIRE_MESSAGE(built.value().exitCode == 0, built.value().standardOutput);
        REQUIRE(std::filesystem::is_regular_file(assembly));

        headless_engine_options options = integration_test::renderer_options();
        options.projectDirectory = &project;
        options.enableScripting = true;
        options.useNullScriptHost = false;
        options.gameAssembly = &assembly;
        options.checkMemory = false;
        options.addSubsystems = &acceptance_add_bindings;
        headless_engine engine(options);
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(engine.context().ui);
        const ui::instance_handle hud = runtime.find_registered(ui::GAME_CONTEXT, "Hud");
        const ui::instance_handle second = runtime.find_registered(ui::GAME_CONTEXT, "SecondHud");
        REQUIRE(hud.is_valid());
        REQUIRE(second.is_valid());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(engine.context().assets);
        const std::optional<assets::asset_id> documentId = assets.find(ACCEPTANCE_DOCUMENT);
        REQUIRE(documentId.has_value());
        const core::result<assets::asset_handle> document = assets.load_blocking(*documentId);
        CONJURE_REQUIRE_OK(document);
        const ui::contract &contract = CONJURE_REQUIRE_NOT_NULL(document.value().get<ui::ui_document>()).contract();
        const ui::member_index score = CONJURE_REQUIRE_NOT_NULL(contract.find_property("Score")).index;
        const ui::member_index paused = CONJURE_REQUIRE_NOT_NULL(contract.find_property("Paused")).index;
        const ui::ui_context &context = runtime.game_context();
        engine.step_frames(1);
        const core::result<ui::value_view> written = context.read(hud, score);
        CONJURE_REQUIRE_OK(written);
        CHECK(written.value().as_int() == 120);
        CHECK(runtime.active_screen(ui::GAME_CONTEXT) == hud);

        // The reference: the second instance holding the values the script and its handler write.
        const auto picture = [&runtime]() {
            return acceptance_copy_picture(CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(ui::GAME_CONTEXT)));
        };
        const auto settle = [&engine, &runtime](ui::instance_handle instance) {
            CONJURE_REQUIRE_OK(runtime.show_screen(instance));
            for (u32 frame = 0; frame < 8; ++frame) {
                engine.step_frames(1);
            }
        };
        const ui::change_cause cause = {.method = ui::change_method::SCRIPT};
        ui::ui_context &writable = runtime.game_context();
        CONJURE_REQUIRE_OK(
          writable.stage(second, score, ui::value_view::of_int(120), ui::change_origin::BACKEND, cause)
        );
        CONJURE_REQUIRE_OK(
          writable.stage(second, paused, ui::value_view::of_bool(true), ui::change_origin::BACKEND, cause)
        );
        settle(second);
        // Under the pointer, where the click leaves it: the button is drawn lighter there.
        const math::rect surface = context.surface();
        const f32 scale = context.scale();
        const math::vec2 centre(surface.max.x - 80.0f * scale, surface.min.y + 72.0f * scale);
        platform::null_backend &window = engine.window();
        window.push_event(platform::event(platform::mouse_move_event{.position = centre}));
        engine.step_frames(1);
        const acceptance_picture reference = picture();
        window.push_event(platform::event(platform::cursor_enter_event{.entered = false}));
        settle(hud);
        REQUIRE_FALSE(acceptance_same(picture(), reference));

        window.push_event(platform::event(platform::mouse_move_event{.position = centre}));
        for (const platform::button_action action :
             {platform::button_action::PRESS, platform::button_action::RELEASE}) {
            platform::mouse_button_event event = {};
            event.button = platform::mouse_button::LEFT;
            event.action = action;
            window.push_event(platform::event(event));
        }
        engine.step_frames(1);
        const core::result<ui::value_view> handled = context.read(hud, paused);
        CONJURE_REQUIRE_OK(handled);
        CHECK(handled.value().as_bool());
        CHECK(acceptance_same(picture(), reference));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif
}
