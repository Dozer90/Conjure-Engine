#include "conjure/testing/doctest.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor_test_support.h"

    #include "conjure/testing/allocation_scope.h"
    #include "conjure/testing/folder_link.h"
    #include "conjure/testing/log_capture.h"
    #include "conjure/testing/temp_directory.h"
    #include "conjure/testing/test_environment.h"

    #include "conjure/assets/asset_database.h"
    #include "conjure/core/clock.h"
    #include "conjure/core/file_lock.h"
    #include "conjure/core/json/document.h"
    #include "conjure/core/reflect/reflect.h"
    #include "conjure/ecs/component.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/editor/command_dispatcher.h"
    #include "conjure/editor/command_registry.h"
    #include "conjure/editor/editor_application.h"
    #include "conjure/editor/editor_context.h"
    #include "conjure/editor/editor_error.h"
    #include "conjure/editor/play_controller.h"
    #include "conjure/editor/protocol/protocol_message.h"
    #include "conjure/engine/application.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/engine/project_scripts.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
    #include "editor/core/script_build.h"

    #include <algorithm>
    #include <array>
    #include <filesystem>
    #include <format>
    #include <fstream>
    #include <optional>
    #include <span>
    #include <string>
    #include <string_view>
    #include <utility>
    #include <vector>

// script_build.h: whether the build of a project's scripts belongs to their files, and what the editor does about it.
// The null host stands in for .NET and a copy of conjure_process_child for dotnet. That one compiles nothing, so a case
// writes the assembly and the classes a build would have written before the build runs. Paths come from
// conjure/engine/project_scripts.h.

namespace script_build_test {
    struct lantern {
        conjure::f32 glow = 1.0f;
    };
}

CONJURE_REFLECT_STRUCT(script_build_test::lantern, "test.script_build_lantern", CONJURE_FIELD(glow));
CONJURE_COMPONENT(script_build_test::lantern, "test.script_build_lantern");

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view SWING_SOURCE = "namespace Game;\npublic class Swing : ConjureScript { }\n";
    constexpr std::string_view SWING_CLASS =
      R"({"classes":[{"name":"Game.Swing","fields":[{"name":"Speed","kind":"FLOAT","default":2.5}]}]})";
    constexpr std::string_view SWING_CLASS_WITH_ANGLE =
      R"({"classes":[{"name":"Game.Swing","fields":[{"name":"Angle","kind":"FLOAT"},)"
      R"({"name":"Speed","kind":"FLOAT","default":2.5}]}]})";
    constexpr std::string_view BUILD_WORKS = "";      // editor_test::use_building_dotnet
    constexpr std::string_view BUILD_FAILS =
      "when build echo-exit 1 Swing.cs(3,1): error CS1002: ; expected [Game.csproj]\necho 10.0.100\n";
    constexpr std::string_view COMPILED = "Scripts compiled in ";
    // A dotnet that leaves a file in the project's folder whatever it is started for.
    constexpr std::string_view LEAVES_A_TRACE = "copy project.cnjr dotnet_ran.txt\n";

    [[nodiscard]] std::filesystem::path script_file(const std::filesystem::path &project, std::string_view name) {
        return project / "assets" / "scripts" / name;
    }

    /// <summary>
    /// The project folder with one script, its project file and the build of both.
    /// </summary>
    void write_compiled_project(const std::filesystem::path &project) {
        editor_test::write_file_with_folders(script_file(project, "Swing.cs"), SWING_SOURCE);
        editor_test::write_file_with_folders(
          engine::game_project_file(project),
          "<Project Sdk=\"Microsoft.NET.Sdk\" />\n"
        );
        editor_test::write_script_build(project, SWING_CLASS);
    }

    /// <summary>
    /// The same with the script saved after the build.
    /// </summary>
    void write_outdated_project(const std::filesystem::path &project) {
        write_compiled_project(project);
        editor_test::write_file_with_folders(script_file(project, "Swing.cs"), std::string(SWING_SOURCE) + "// 2\n");
    }

    /// <summary>
    /// The project whose build used 'reference' with that content's hash.
    /// </summary>
    void write_project_with_reference(
      const std::filesystem::path &project,
      const engine::script_build_input &reference
    ) {
        write_compiled_project(project);
        const std::vector<std::filesystem::path> scripts = {script_file(project, "Swing.cs")};
        engine::script_build_inputs inputs = {};
        inputs.scripts = engine::hash_script_build_inputs(scripts).value();
        inputs.projectFiles = engine::hash_script_build_inputs(engine::find_script_project_files(project)).value();
        inputs.references = {reference};
        CONJURE_REQUIRE_OK(engine::write_script_build_note(
          project,
          engine::built_game_assembly(project, "Debug"),
          inputs
        ));
    }

    /// <summary>
    /// The project whose scripts were compiled with another version of Conjure.
    /// </summary>
    void write_project_of_older_conjure(const std::filesystem::path &project) {
        const std::filesystem::path library = project / "sdk" / "Conjure.Managed.dll";
        editor_test::write_file_with_folders(library, "the new version");
        write_project_with_reference(project, {library, 1});
    }

    [[nodiscard]] editor_test::headless_editor_options window_options(
      void (*layOut)(const std::filesystem::path &) = &write_compiled_project
    ) {
        editor_test::headless_editor_options options = {};
        options.compileScripts = true;
        options.beforeStart = layOut;
        return options;
    }

    /// <summary>
    /// An editor that looks after its project's scripts as a window does, with a clock only the case moves.
    /// </summary>
    struct script_editor {
        testing::temp_directory tools = {};
        core::manual_clock clock = {};
        editor_test::headless_editor editor;
        script_build &scripts;
        scripting::script_runtime &runtime;

        explicit script_editor(
          const editor_test::headless_editor_options &options = window_options(),
          std::string_view dotnet = BUILD_WORKS
        ) :
            editor(options),
            scripts(CONJURE_REQUIRE_NOT_NULL(editor.context().scripts())),
            runtime(CONJURE_REQUIRE_NOT_NULL(editor.context().scripting())) {
            scripts.set_clock(&clock);
            if (dotnet == BUILD_WORKS) {
                editor_test::use_building_dotnet(editor, tools);
                editor_test::write_build_list(editor);
            } else {
                editor_test::use_fake_dotnet(editor, tools, dotnet);
            }
        }

        ~script_editor() {
            scripts.set_clock(nullptr);
        }

        script_editor(const script_editor &) = delete;
        script_editor &operator=(const script_editor &) = delete;

        [[nodiscard]] const std::filesystem::path &project() const {
            return editor.project_directory();
        }

        /// <summary>
        /// Saves a file of assets/scripts/ and has the asset database see it, as the hot reload controller does. The
        /// next build names it.
        /// </summary>
        void save(std::string_view name, std::string_view text) {
            editor_test::write_file_with_folders(script_file(project(), name), text);
            editor_test::write_build_list(editor);
            assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const std::string path = std::format("assets://scripts/{}", name);
            const std::optional<assets::asset_id> known = database.find_by_path(path);
            if (known.has_value()) {
                CONJURE_REQUIRE_OK(database.mark_source_present(*known));   // where it was deleted before
            }
            const core::result<assets::asset_id> id =
              known.has_value() ? core::result<assets::asset_id>(*known) : database.add_file(path);
            CONJURE_REQUIRE_OK(id);
            const std::array<assets::asset_id, 1> ids = {id.value()};
            CONJURE_REQUIRE_OK(database.import(ids, CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs)));
        }

        /// <summary>
        /// Writes a file of assets/scripts/ that the asset database doesn't look at again.
        /// </summary>
        void write(std::string_view name, std::string_view text) const {
            editor_test::write_file_with_folders(script_file(project(), name), text);
        }

        void set_hot_reload(bool enabled) {
            const auto scriptSettings = core::json::object({{"hot_reload", enabled}});
            const auto settings = core::json::object({{"scripting", scriptSettings}});
            (void) editor.ok("project.set_settings", core::json::object({{"settings", settings}}));
        }

        void write_assembly(std::string_view content) const {
            editor_test::write_file_with_folders(engine::built_game_assembly(project(), "Debug"), content);
        }

        /// <summary>
        /// The usual second after the last change goes by.
        /// </summary>
        void wait_a_second() {
            editor.pump(1);
            clock.advance(1.0);
            editor.pump(1);
        }

        [[nodiscard]] bool compiling() {
            return editor.context().script_compile_pending();
        }

        /// <summary>
        /// Frames until no build runs, and one more.
        /// </summary>
        void finish_build() {
            REQUIRE(editor_test::pump_until(editor, [this]() { return !compiling(); }));
            editor.pump(1);
        }

        [[nodiscard]] usize count_lines(core::log_level level, std::string_view part) {
            const std::vector<std::string> lines = editor.log().messages(level);
            return static_cast<usize>(std::ranges::count_if(lines, [part](const std::string &line) {
                return line.find(part) != std::string::npos;
            }));
        }
    };

    [[nodiscard]] core::json::document diagnostic(std::string_view file, std::string_view code) {
        return core::json::object({
          {"file", file}, {"line", 0}, {"column", 0}, {"severity", "error"}, {"code", code}, {"message", "no network"},
        });
    }
}

TEST_SUITE("editor/script_build") {
    /*===========================================================================*/
    /*===========================================================================*/
    // Opening a project

    TEST_CASE("script_build - the current build is loaded before the startup scene, whatever project.json names") {
        const testing::temp_directory project("scripts_at_start");
        const testing::temp_directory userConfig("scripts_at_start_config");
        std::string scripting = "";
        usize namedLines = 0;
        SUBCASE("project.json names no assembly") {}
        SUBCASE("project.json names the scripts' own build") {
            scripting = R"(, "scripting": {"assembly": ".conjure/scripts/bin/Release/Game.dll"})";
        }
        SUBCASE("project.json names another one") {
            scripting = R"(, "scripting": {"assembly": "managed/Other.dll"})";
            namedLines = 1;
            editor_test::write_file_with_folders(project.path() / "managed" / "Other.dll", "another assembly");
            editor_test::write_file_with_folders(
              project.path() / "managed" / "Other.classes.json",
              R"({"classes":[{"name":"Game.Other"}]})"
            );
        }
        editor_test::write_project(
          project.path(),
          "at_start",
          R"("startup_scene": "scenes/main.scene.json")" + scripting
        );
        editor_test::write_file_with_folders(
          project.path() / "assets" / "scenes" / "main.scene.json",
          R"({"format":"conjure.scene","version":1,"name":"main","settings":{},"roots":[],"archive":{"entities":[]}})"
        );
        write_compiled_project(project.path());

        editor_options options = editor_test::scratch_editor_options(userConfig.path());
        options.engineArguments = {"--log-level", "info"};
        options.projectPath = project.path();
        options.trustProject = true;
        options.compileScripts = true;
        const testing::log_capture logs = {};
        const editor_test::info_log_scope infoLines = {};
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        const scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(application.context().scripting());
        CHECK(runtime.classes().find("Game.Swing") != nullptr);
        CHECK(runtime.classes().find("Game.Other") == nullptr);
        CHECK(runtime.assembly_path() == engine::built_game_assembly(project.path(), "Debug"));
        CHECK(application.context().scripts()->state() == script_build_state::CURRENT);
        CHECK(logs.contains(core::log_level::INFO, "Scripts loaded: 1 class from 1 script in assets/."));
        const std::vector<std::string> lines = logs.messages(core::log_level::INFO);
        CHECK(static_cast<usize>(std::ranges::count_if(lines, [](const std::string &line) {
            return line.find(
              "project.cnjr names managed/Other.dll for its scripts. The editor runs the scripts in assets/ and "
              "doesn't load that file."
            ) != std::string::npos;
        })) == namedLines);
        CHECK(logs.contains(core::log_level::INFO, "project.cnjr names ") == (namedLines != 0));
        const auto position = [&lines](std::string_view part) {
            return std::ranges::find_if(lines, [part](const std::string &line) {
                return line.find(part) != std::string::npos;
            });
        };
        const auto loaded = position("Game.dll' loaded: 1 class(es)");
        const auto opened = position("startup scene '");
        REQUIRE(loaded != lines.end());
        REQUIRE(opened != lines.end());
        CHECK(loaded < opened);
        application.shutdown();
    }

    TEST_CASE("script_build - a project without scripts loads nothing project.json names") {
        editor_test::headless_editor_options options = window_options([](const std::filesystem::path &project) {
            editor_test::write_file_with_folders(project / "managed" / "Other.dll", "another assembly");
        });
        options.extraProjectJson = R"("scripting": {"assembly": "managed/Other.dll"})";
        script_editor session(options);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK(session.scripts.state() == script_build_state::NO_SCRIPTS);
        (void) session.editor.ok("play.start");
        (void) session.editor.ok("play.stop");
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - an assembly replaced by hand is not loaded, neither at the start nor by a reload") {
        SUBCASE("at the start") {
            editor_test::headless_editor_options options = window_options([](const std::filesystem::path &project) {
                write_compiled_project(project);
                editor_test::write_file_with_folders(engine::built_game_assembly(project, "Debug"), "by hand");
            });
            options.compileScripts = false;
            script_editor session(options);
            CHECK_FALSE(session.runtime.is_assembly_loaded());
            CHECK(session.scripts.state() == script_build_state::OUTDATED);
            const protocol_response reload = session.editor.send("script.reload");
            REQUIRE_FALSE(reload.ok);
            CHECK(reload.errorCode == protocol_error_code::STALE_STATE);
            CHECK(reload.errorMessage.find("is not the file that was compiled") != std::string::npos);
        }
        SUBCASE("while the project is open") {
            script_editor session{};
            REQUIRE(session.runtime.is_assembly_loaded());
            const std::filesystem::path assembly = session.runtime.assembly_path();
            editor_test::write_file_with_folders(assembly, "by hand");
            // What a native module's reload asks for as well (scripting_module_consumer).
            CONJURE_CHECK_ERROR(session.runtime.reload_game_assembly(assembly), protocol_error_code::STALE_STATE);
            const std::filesystem::path other = session.project() / "Other.dll";
            editor_test::write_file_with_folders(other, "another assembly");
            CONJURE_CHECK_ERROR(session.runtime.reload_game_assembly(other), protocol_error_code::STALE_STATE);
            CHECK(session.runtime.assembly_path() == assembly);
            CHECK(session.runtime.classes().find("Game.Swing") != nullptr);
            CHECK(session.runtime.stats().reloadCount == 0);
        }
    }

    TEST_CASE("script_build - the bytes that run may be loaded again although a script has changed") {
        // A native module's reload: the scripts on screen are this build's, and they come back as they were.
        script_editor session{};
        session.save("Swing.cs", "// changed\n");
        CONJURE_CHECK_OK(session.runtime.reload_game_assembly(session.runtime.assembly_path()));
    }

    TEST_CASE("script_build - a class that is not loaded is known from the last build that was") {
        const testing::temp_directory project("scripts_known");
        editor_test::headless_editor_options options = window_options();
        options.projectFolder = [&project](const testing::temp_directory &) { return project.path(); };
        const u64 swing = scripting::script_name_hash("Game.Swing");
        {
            const script_editor session(options);
            REQUIRE(session.runtime.classes().find(swing) != nullptr);
            CHECK(session.scripts.class_info(swing) == session.runtime.classes().find(swing));
        }
        // One script is broken: nothing compiles, and nothing outdated is loaded.
        options.beforeStart = &write_outdated_project;
        const script_editor session(options);
        CHECK(session.runtime.classes().find(swing) == nullptr);
        const scripting::script_class_info &known = CONJURE_REQUIRE_NOT_NULL(session.scripts.class_info(swing));
        CHECK(known.fullName == "Game.Swing");
        REQUIRE(known.fields.size() == 1);
        CHECK(known.fields[0].name == "Speed");
        CHECK(known.fields[0].kind == scripting::script_field_kind::FLOAT);
        CHECK(known.fields[0].defaultValue.root().as_f64() == doctest::Approx(2.5));
        CHECK(session.scripts.class_info(scripting::script_name_hash("Game.Nothing")) == nullptr);
    }

    TEST_CASE("script_build - a lost class warns once for its objects until it returns") {
        const testing::temp_directory project("lost_script");
        editor_test::headless_editor_options options = window_options();
        options.projectFolder = [&project](const testing::temp_directory &) { return project.path(); };
        const u64 swing = scripting::script_name_hash("Game.Swing");
        {
            script_editor session(options);
            REQUIRE(session.scripts.class_info(swing) != nullptr);
            for (const std::string_view name : {"Cube", "Ball", "Door", "Cabin"}) {
                const std::string guid = session.editor.create_entity(std::string(name));
                for (int entry = 0; entry < 2; ++entry) {
                    (void) session.editor.ok("script.attach", core::json::object({
                      {"entity", guid}, {"className", entry == 0 ? "Game.Swing" : "Game.Other"},
                    }));
                }
            }
            (void) session.editor.ok("scene.save_as", core::json::object({{"path", "scenes/lost.scene.json"}}));
        }
        const std::filesystem::path file = script_file(project.path(), "Swing.cs");
        std::filesystem::rename(file, project.path() / "Swing.cs");
        options.beforeStart = {};
        script_editor session(options);
        const script_section &lost = session.scripts.section(swing, {});
        CHECK(lost.state == engine::script_section_state::MISSING);
        CHECK(lost.name == "Game.Swing");
        CHECK(lost.lastFile == file);
        CHECK(lost.tooltip == "No script in assets/ declares Game.Swing.");
        // The scene opens with the four objects at once, as it does for a person.
        (void) session.editor.ok("scene.open", core::json::object({{"path", "scenes/lost.scene.json"}}));
        session.editor.pump(3);
        constexpr std::string_view WARNING = "Missing Script: Game.Swing on '";
        CHECK(session.count_lines(core::log_level::WARN, WARNING) == 1);
        CHECK(session.count_lines(core::log_level::WARN, "and 3 more objects.") == 1);
        (void) session.editor.create_entity("Unrelated");
        session.editor.pump(2);
        CHECK(session.count_lines(core::log_level::WARN, WARNING) == 1);

        session.save("Swing.cs", SWING_SOURCE);
        session.wait_a_second();
        session.finish_build();
        REQUIRE(session.scripts.section(swing, {}).state == engine::script_section_state::LOADED);
        REQUIRE(std::filesystem::remove(file));
        CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(session.editor.context().asset_database()).scan());
        session.clock.advance(1.0);
        session.wait_a_second();
        session.editor.pump(2);
        CHECK(session.count_lines(core::log_level::WARN, WARNING) == 2);
    }

    TEST_CASE("script_build - a newly attached class waits for the list even during Play") {
        script_editor session{};
        const std::string guid = session.editor.create_entity("Cube");
        SUBCASE("the first frame after the write") {}
        SUBCASE("a write during Play waits until Stop") {
            (void) session.editor.ok("play.start");
        }
        (void) session.editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        (void) session.editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Mover"},
        }));
        session.editor.pump(1);
        const auto &section = session.scripts.section(scripting::script_name_hash("Game.Mover"), "Game.Mover");
        CHECK(section.state == engine::script_section_state::NOT_COMPILED);
        CHECK(session.count_lines(core::log_level::WARN, "Missing Script: Game.Mover") == 0);
        if (!session.editor.context().play().is_editing()) {
            (void) session.editor.ok("play.stop");
        }
    }

    TEST_CASE("script_build - an unread revision postpones the warning and the next look settles the section") {
        script_editor session{};
        const std::string guid = session.editor.create_entity("Cube");
        (void) session.editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Gone"},
        }));
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(session.editor.context().asset_database());
        editor_test::write_file_with_folders(session.project() / "assets" / "Other.txt", "data");
        CONJURE_REQUIRE_OK(database.add_file("assets://Other.txt"));
        const u64 gone = scripting::script_name_hash("Game.Gone");
        CHECK(session.scripts.section(gone, "Game.Gone").state == engine::script_section_state::NOT_COMPILED);
        session.clock.advance(1.0);
        session.editor.pump(2);
        CHECK(session.scripts.section(gone, "Game.Gone").state == engine::script_section_state::MISSING);
        CHECK(session.count_lines(core::log_level::WARN, "Missing Script: Game.Gone") == 1);
    }

    TEST_CASE("script_build - a headless inspection reads new scripts but unrelated assets do not rehash them") {
        editor_test::headless_editor_options options = window_options();
        options.compileScripts = false;
        script_editor session(options);
        SUBCASE("a command can inspect the declaration before the first frame") {
            (void) session.editor.ok("script.create", core::json::object({{"name", "Mover"}}));
            const auto &added = session.scripts.section(scripting::script_name_hash("Game.Mover"), {});
            CHECK(added.lastFile == script_file(session.project(), "Mover.cs"));
            CHECK(added.name == "Game.Mover");
        }
        SUBCASE("the database announces only an unrelated file") {
            assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(session.editor.context().asset_database());
            editor_test::write_file_with_folders(session.project() / "assets" / "Other.txt", "data");
            CONJURE_REQUIRE_OK(database.add_file("assets://Other.txt"));
            // The list still has the old hash. Only a second read of the file would see this change.
            session.write("Swing.cs", "// invisible to the watcher\n");
            (void) session.scripts.section(scripting::script_name_hash("Game.Swing"), {});
            CHECK(session.scripts.state() == script_build_state::CURRENT);
        }
    }

    TEST_CASE("script_build - a move within assets keeps the class and its new path") {
        script_editor session{};
        const u64 swing = scripting::script_name_hash("Game.Swing");
        const std::filesystem::path moved = script_file(session.project(), "Pendulum.cs");
        std::filesystem::rename(script_file(session.project(), "Swing.cs"), moved);
        CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(session.editor.context().asset_database()).scan());
        CHECK_FALSE(session.scripts.require_current().has_value());
        const script_section &section = session.scripts.section(swing, {});
        CHECK(section.state != engine::script_section_state::MISSING);
        CHECK(section.lastFile == moved);
        CHECK(section.name == "Game.Swing");
    }

    TEST_CASE("script_build - changed and excluded declarations keep their names and reasons") {
        script_editor session{};
        session.save("bin/Left.cs", "namespace Game; class Left : Conjure.ScriptBehaviour {}");
        session.save("Swing.cs", std::string(SWING_SOURCE) + "// saved");
        CHECK_FALSE(session.scripts.require_current().has_value());
        const auto &changed = session.scripts.section(scripting::script_name_hash("Game.Swing"), {});
        CHECK(changed.state == engine::script_section_state::CHANGED);
        CHECK(changed.tooltip == "Swing.cs changed.");
        const auto &excluded = session.scripts.section(scripting::script_name_hash("Game.Left"), {});
        CHECK(excluded.name == "Game.Left");
        CHECK(excluded.state == engine::script_section_state::LEFT_OUT);
        CHECK(excluded.lines[0] == "In a bin or obj folder:");
        CHECK(excluded.lines[1] == "not compiled");
        CHECK(excluded.tooltip.find("Left.cs") != std::string::npos);
    }

    TEST_CASE("script_build - stale tooltips keep their explanation and follow Hot reload and Undo") {
        script_editor session{};
        session.save("Swing.cs", std::string(SWING_SOURCE) + "// saved");
        session.save("Door.cs", "namespace Game; public class Door : ConjureScript { }\n");
        REQUIRE_FALSE(session.scripts.require_current().has_value());
        const auto swing = scripting::script_name_hash("Game.Swing");
        const auto door = scripting::script_name_hash("Game.Door");
        const auto check_plain = [&]() {
            CHECK(session.scripts.section(swing, {}).tooltip == "Swing.cs changed.");
            CHECK(session.scripts.section(door, {}).tooltip == "Use Assets > Compile scripts.");
        };
        check_plain();
        session.set_hot_reload(false);
        CHECK(session.scripts.section(swing, {}).tooltip ==
          "Swing.cs changed. Hot reload is off. Choose Compile scripts or Play to use your changes.");
        CHECK(session.scripts.section(door, {}).tooltip ==
          "Use Assets > Compile scripts. Hot reload is off. Choose Compile scripts or Play to use your changes.");
        (void) session.editor.ok("history.undo");
        check_plain();
    }

    TEST_CASE("script_build - twenty unchanged script sections reuse their text") {
        script_editor session{};
        std::vector<std::string> names = {};
        for (usize index = 0; index < 20; ++index) {
            names.push_back(std::format("Game.ALongMissingScriptName{}", index));
        }
        const auto visit = [&]() {
            for (const std::string &name : names) {
                (void) session.scripts.section(scripting::script_name_hash(name), name);
            }
        };
        visit();
        CONJURE_CHECK_NO_ALLOCATIONS(visit());
    }

    TEST_CASE("script_build - a half written script and a failed build never offer Remove") {
        script_editor session(window_options(), BUILD_FAILS);
        const u64 swing = scripting::script_name_hash("Game.Swing");
        std::string_view source = "/* namespace Game; class Swing";
        SUBCASE("the comment is still open") {}
        SUBCASE("the class is being renamed") {
            source = "namespace Game; class Swinging : Conjure.ScriptBehaviour { }";
        }
        session.save("Swing.cs", source);
        CHECK_FALSE(session.scripts.require_current().has_value());
        CHECK(session.scripts.section(swing, {}).state == engine::script_section_state::NOT_COMPILED);
        session.editor.log().allow_errors();
        session.wait_a_second();
        REQUIRE(session.compiling());
        CHECK(session.scripts.section(swing, {}).state == engine::script_section_state::COMPILING);
        session.finish_build();
        const script_section &failed = session.scripts.section(swing, {});
        CHECK(failed.state == engine::script_section_state::FILE_ERROR);
        CHECK(failed.lines[0] == "Swing.cs has an error");
        CHECK(failed.tooltip.find("expected") != std::string::npos);
        const script_section &other = session.scripts.section(scripting::script_name_hash("Other"), "Other");
        CHECK(other.state == engine::script_section_state::BUILD_ERROR);
    }

    TEST_CASE("script_build - a failed Door build leaves a proven deletion repairable with or without a loaded Swing") {
        const testing::temp_directory project("deleted_swing");
        editor_test::headless_editor_options options = window_options([](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(
              script_file(root, "Door.cs"), "namespace Game; class Door { public Swing Target; }"
            );
            write_compiled_project(root);
        });
        options.projectFolder = [&project](const testing::temp_directory &) { return project.path(); };
        bool reopened = false;
        bool unverified = false;
        SUBCASE("only Swing was deleted while loaded") {}
        SUBCASE("only Swing was deleted between sessions") {
            reopened = true;
        }
        SUBCASE("Swing was deleted and Door edited while loaded") {
            unverified = true;
        }
        SUBCASE("Swing was deleted and Door edited between sessions") {
            reopened = true;
            unverified = true;
        }
        const auto remove_file = [&]() {
            REQUIRE(std::filesystem::remove(script_file(project.path(), "Swing.cs")));
            if (unverified) {
                editor_test::write_file_with_folders(
                  script_file(project.path(), "Door.cs"), "namespace Game; class Door { public Swing Another; }"
                );
            }
        };
        const u64 swing = scripting::script_name_hash("Game.Swing");
        if (reopened) {
            {
                const script_editor first(options);
                REQUIRE(first.runtime.classes().find(swing) != nullptr);
            }
            remove_file();
            options.beforeStart = {};
        }
        constexpr std::string_view ERROR_IN_DOOR =
          "when build echo-exit 1 Door.cs(1,42): error CS0246: Swing not found [Game.csproj]\necho 10.0.100\n";
        script_editor session(options, ERROR_IN_DOOR);
        session.editor.log().allow_errors();
        if (!reopened) {
            remove_file();
            CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(session.editor.context().asset_database()).scan());
        }
        const std::string guid = session.editor.create_entity("Cube");
        (void) session.editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Swing"},
        }));
        if (reopened) {
            session.editor.pump(1);
        } else {
            session.wait_a_second();
        }
        REQUIRE(session.compiling());
        session.finish_build();
        REQUIRE(session.scripts.state() == script_build_state::FAILED);
        REQUIRE((session.runtime.classes().find(swing) == nullptr) == reopened);
        const script_section &section = session.scripts.section(swing, "Game.Swing");
        if (unverified) {
            CHECK(section.state == engine::script_section_state::BUILD_ERROR);
            CHECK(section.lines[1] == "Door.cs has an error");
        } else {
            CHECK(section.state == engine::script_section_state::MISSING);
        }
        CHECK(session.count_lines(core::log_level::WARN, "Missing Script: Game.Swing") == (unverified ? 0U : 1U));
    }

    TEST_CASE("script_build - a failed build cannot leave an undeclared compiler only class looking healthy") {
        script_editor session(window_options([](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(script_file(root, "Door.cs"), "class Door {}");
            editor_test::write_script_build(root, SWING_CLASS);
        }), BUILD_FAILS);
        session.editor.log().allow_errors();
        session.save("Door.cs", "class OtherDoor {}");
        session.wait_a_second();
        REQUIRE(session.compiling());
        session.finish_build();
        const u64 swing = scripting::script_name_hash("Game.Swing");
        REQUIRE(session.runtime.classes().find(swing) != nullptr);
        CHECK(session.scripts.section(swing, {}).state == engine::script_section_state::BUILD_ERROR);
    }

    TEST_CASE("script_build - only the loaded build can settle a deletion beside unfinished source") {
        script_editor session(window_options([](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(
              script_file(root, "Door.cs"), "#if false\ndon't use this yet\n#endif\nclass Door {}"
            );
            editor_test::write_file_with_folders(script_file(root, "Swing.cs"), SWING_SOURCE);
            editor_test::write_script_build(root, R"({"classes":[]})");
            REQUIRE(std::filesystem::remove(script_file(root, "Swing.cs")));
        }));
        const u64 swing = scripting::script_name_hash("Game.Swing");
        CHECK(session.scripts.section(swing, "Game.Swing").state == engine::script_section_state::NOT_COMPILED);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        REQUIRE(session.scripts.is_loaded());
        CHECK(session.scripts.section(swing, "Game.Swing").state == engine::script_section_state::MISSING);
    }

    TEST_CASE("script_build - a compiler only class stays known while another file changes") {
        script_editor session(window_options([](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(script_file(root, "Door.cs"), "class Door { }");
            editor_test::write_script_build(root, SWING_CLASS);
        }));
        const u64 swing = scripting::script_name_hash("Game.Swing");
        session.save("Door.cs", "class OtherDoor { }");
        CHECK_FALSE(session.scripts.require_current().has_value());
        CHECK(session.scripts.section(swing, {}).state == engine::script_section_state::LOADED);
        CHECK(session.scripts.section(swing, {}).name == "Game.Swing");
    }

    TEST_CASE("script_build - a good build distinguishes an unusable class from a lost one") {
        script_editor session(window_options([](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(
              script_file(root, "Swing.cs"),
              "namespace Game; public abstract class Swing : Conjure.ScriptBehaviour { }"
            );
            editor_test::write_script_build(root, R"({"classes":[]})");
        }));
        const u64 swing = scripting::script_name_hash("Game.Swing");
        const script_section &section = session.scripts.section(swing, {});
        CHECK(section.name == "Game.Swing");
        CHECK(section.state == engine::script_section_state::UNUSABLE);
        CHECK(section.lines[0] == "Can't be used as a script");
        CHECK(section.tooltip.find("abstract") != std::string::npos);
        session.save("Swing.cs", "namespace Game; public class Door { }");
        session.wait_a_second();
        session.finish_build();
        REQUIRE(session.scripts.is_loaded());
        CHECK(session.scripts.section(swing, "Game.Swing").state == engine::script_section_state::MISSING);
    }

    TEST_CASE("script_build - a project opens on .NET with its classes loaded before the scene and its "
              "component's values in it [dotnet][slow]" * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        const testing::temp_directory project("scripts_on_dotnet");
        editor_test::headless_editor_options options = {};
        options.dotnetHost = true;
        options.withScene = false;
        options.projectFolder = [&project](const testing::temp_directory &) { return project.path(); };
        std::string lamp = "";
        {
            editor_test::headless_editor editor(options);
            editor.context().set_dotnet_executable("dotnet");
            editor_test::write_file_with_folders(
              script_file(project.path(), "Carrier.cs"),
              "using System.Runtime.InteropServices;\nusing Conjure;\n\nnamespace Game;\n\n"
              "[EcsComponent]\n[StructLayout(LayoutKind.Sequential)]\npublic struct Glow\n{\n"
              "    public float Strength;\n}\n\npublic sealed class Carrier : ScriptBehaviour\n{\n}\n"
            );
            CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).scan());
            const protocol_response compiled = editor.send("script.compile");
            REQUIRE_MESSAGE(compiled.ok, compiled.errorMessage << " " << compiled.errorDetails.to_string());
            // Without a window nothing is loaded that nobody asked for.
            editor.pump(3);
            CHECK_FALSE(editor.context().scripting()->is_assembly_loaded());
            (void) editor.ok("script.reload");
            (void) editor.ok("scene.new", core::json::object({
              {"name", "lamps"}, {"path", "scenes/lamps.scene.json"},
            }));
            lamp = editor.create_entity("Lamp");
            (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "Game.Glow"}}));
            (void) editor.ok("component.set", core::json::object({
              {"entity", lamp}, {"path", "Game.Glow.strength"}, {"value", 2.5},
            }));
            (void) editor.ok("scene.save");
        }
        options.extraProjectJson = R"("startup_scene": "scenes/lamps.scene.json")";
        {
            editor_test::headless_editor editor(options);
            CHECK(editor.context().scripts()->state() == script_build_state::CURRENT);
            CHECK(editor.context().scripting()->classes().find("Game.Carrier") != nullptr);
            // A scene opened before the classes were there would keep the component as an unknown one.
            const core::json::document strength = editor.ok("component.get", core::json::object({
              {"entity", lamp}, {"path", "Game.Glow.strength"},
            }));
            CHECK(strength.root()["value"].as_f64() == doctest::Approx(2.5));
        }
        options.beforeStart = [](const std::filesystem::path &folder) {
            editor_test::write_file_with_folders(engine::built_game_assembly(folder, "Debug"), "by hand");
        };
        editor_test::headless_editor editor(options);
        CHECK(editor.context().scripts()->state() == script_build_state::OUTDATED);
        CHECK_FALSE(editor.context().scripting()->is_assembly_loaded());
    }

    TEST_CASE("script_build - the start hashes the scripts once") {
        script_editor session{};
        // Nobody told the asset database, so only another full check would notice.
        session.write("Swing.cs", "// changed\n");
        session.editor.pump(3);
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - nothing of a project is read or loaded before somebody trusts it") {
        script_editor session(window_options([](const std::filesystem::path &) {}));
        const std::filesystem::path other = session.project() / "downloaded";
        editor_test::write_project(other, "downloaded");
        write_compiled_project(other);
        const std::filesystem::path noted = other / ".conjure" / "scripts" / "classes.json";
        editor_context &context = session.editor.context();
        context.set_trust_prompt_enabled(true);
        const core::json::document path = core::json::object({{"path", other.generic_string()}});
        CHECK(session.editor.fail("project.open", path) == protocol_error_code::PROJECT_NOT_TRUSTED);
        REQUIRE(context.trust_prompt().has_value());
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK(session.scripts.scripts().empty());
        CHECK(session.scripts.state() == script_build_state::NO_SCRIPTS);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK_FALSE(std::filesystem::exists(noted));
        (void) session.editor.ok("project.trust", path);
        (void) session.editor.ok("project.open", path);
        session.editor.pump(2);
        const scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(session.editor.context().scripting());
        CHECK(runtime.classes().find("Game.Swing") != nullptr);
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK(std::filesystem::exists(noted));
    }

    TEST_CASE("script_build - in Safe Mode no build is loaded and dotnet is never started, until the project is "
              "trusted") {
        auto options = window_options();
        SUBCASE("the build is current") {}
        SUBCASE("the scripts changed since the build") {
            options = window_options(&write_outdated_project);
        }
        options.safeMode = true;
        script_editor session(options, LEAVES_A_TRACE);
        const std::filesystem::path trace = session.project() / "dotnet_ran.txt";
        CHECK(session.editor.context().safe_mode());
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK(session.runtime.classes().size() == 0);
        // The Inspector names the reason, which is no missing .NET.
        const script_section section = session.scripts.section(scripting::script_name_hash("Game.Swing"), {});
        CHECK(section.state == engine::script_section_state::NO_RUNTIME);
        CHECK(section.name == "Game.Swing");
        CHECK(section.lines[1] == "Safe Mode");
        // Neither what is there, nor Project Settings, nor a saved script, nor the time that passes makes it compile.
        session.clock.advance(5.0);
        session.editor.pump(3);
        (void) session.editor.ok("project.set_settings", core::json::object({{"settings", core::json::object({
          {"scripting", core::json::object({{"debug_symbols", true}})},
        })}}));
        session.save("Swing.cs", "// changed\n");
        session.wait_a_second();
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
        CHECK(session.editor.fail("script.compile") == protocol_error_code::SAFE_MODE);
        CHECK(session.editor.fail("script.reload") == protocol_error_code::SAFE_MODE);
        CHECK(session.editor.fail("play.start") == protocol_error_code::SAFE_MODE);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK_FALSE(std::filesystem::exists(trace));

        // Trusted and opened again it is a project like any other: the same dotnet is started, and compiles nothing.
        session.editor.log().allow_errors();
        const core::json::document path = core::json::object({{"path", session.project().generic_string()}});
        (void) session.editor.ok("project.trust", path);
        auto open = path;
        open.set("discard", true);
        (void) session.editor.ok("project.open", open);
        session.editor.pump(1);
        CHECK_FALSE(session.editor.context().safe_mode());
        (void) session.editor.send("script.compile");
        CHECK(editor_test::pump_until(session.editor, [&trace]() { return std::filesystem::exists(trace); }));
    }

    TEST_CASE("script_build - a change that waits to be compiled is dropped when the project goes to Safe Mode") {
        script_editor session(window_options(), LEAVES_A_TRACE);
        session.save("Swing.cs", "// changed\n");
        session.editor.pump(1);
        REQUIRE_FALSE(session.compiling());
        (void) session.editor.ok("project.open", core::json::object({
          {"path", session.project().generic_string()}, {"discard", true}, {"safeMode", true},
        }));
        session.editor.pump(1);
        REQUIRE(session.editor.context().safe_mode());
        session.wait_a_second();
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(session.editor.context().scripting()).is_assembly_loaded());
        CHECK_FALSE(std::filesystem::exists(session.project() / "dotnet_ran.txt"));
    }

    TEST_CASE("script_build - scripts outside the assets are named at every opening, and not by the builds after it") {
        constexpr std::string_view LINE = "Foo.cs is outside assets, so it isn't compiled.";
        bool isCompiled = false;
        editor_test::headless_editor_options options = {};
        SUBCASE("the build is current") {
            options = window_options([](const std::filesystem::path &project) {
                write_compiled_project(project);
                editor_test::write_file_with_folders(project / "Foo.cs", "// a script\n");
            });
        }
        SUBCASE("there is no script in the assets") {
            options = window_options([](const std::filesystem::path &project) {
                editor_test::write_file_with_folders(project / "Foo.cs", "// a script\n");
            });
        }
        SUBCASE("the editor compiles") {
            isCompiled = true;
            options = window_options([](const std::filesystem::path &project) {
                write_outdated_project(project);
                editor_test::write_file_with_folders(project / "Foo.cs", "// a script\n");
            });
        }
        script_editor session(options);
        CHECK(session.count_lines(core::log_level::WARN, LINE) == 1);
        session.editor.pump(1);
        CHECK(session.compiling() == isCompiled);
        session.finish_build();
        CHECK(session.count_lines(core::log_level::WARN, LINE) == 1);
    }

    TEST_CASE("script_build - what the question about an old project's scripts names is not named again") {
        script_editor session(window_options([](const std::filesystem::path &project) {
            write_compiled_project(project);
            editor_test::write_file_with_folders(project / "scripts" / "Old.cs", "// a script\n");
            editor_test::write_file_with_folders(project / "Foo.cs", "// a script\n");
        }));
        editor_context &context = session.editor.context();
        const testing::log_capture logs = {};
        context.set_script_move_prompt_enabled(true);
        context.look_for_old_scripts();
        REQUIRE(context.script_move_prompt() != nullptr);
        const std::vector<std::string> lines = logs.messages(core::log_level::WARN);
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].find("Foo.cs is outside assets, so it isn't compiled.") != std::string::npos);
        context.dismiss_script_move_prompt();
    }

    TEST_CASE("script_build - the noted classes are written only by an editor that uses them") {
        // Tests and agents run on the null host, which nobody asked to look after the scripts here.
        editor_test::headless_editor_options options = window_options([](const std::filesystem::path &project) {
            write_compiled_project(project);
            editor_test::write_file_with_folders(
              project / ".conjure" / "scripts" / "classes.json",
              R"({"schema_version":1,"assembly":"another","classes":[]})"
            );
        });
        options.compileScripts = false;
        script_editor session(options);
        REQUIRE(session.runtime.is_assembly_loaded());
        const std::filesystem::path noted = session.project() / ".conjure" / "scripts" / "classes.json";
        const std::string before = editor_test::read_text_file(noted);
        CHECK(before.find("another") != std::string::npos);
        (void) session.editor.ok("script.reload");
        CHECK(editor_test::read_text_file(noted) == before);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Compiling without being asked

    TEST_CASE("script_build - Hot reload off accepts the current opening build but waits after an edit") {
        auto options = window_options();
        options.extraProjectJson = R"("scripting":{"hot_reload":false})";
        script_editor session(options);
        REQUIRE(session.runtime.is_assembly_loaded());
        CHECK_FALSE(session.scripts.compiles_by_itself());
        session.save("Swing.cs", "// changed\n");
        session.wait_a_second();
        session.clock.advance(10.0);
        session.editor.pump(2);
        CHECK_FALSE(session.compiling());
        CHECK(session.scripts.state() == script_build_state::OUTDATED);
        CHECK(session.runtime.stats().reloadCount == 0);
    }

    TEST_CASE("script_build - Hot reload on or Undo checks stale sources immediately") {
        auto options = window_options(&write_outdated_project);
        options.extraProjectJson = R"("scripting":{"hot_reload":false})";
        script_editor session(options);
        session.wait_a_second();
        REQUIRE_FALSE(session.compiling());
        REQUIRE_FALSE(session.runtime.is_assembly_loaded());
        session.save("Swing.cs", "// even newer\n");
        session.editor.pump(1);
        CHECK_FALSE(session.compiling());
        session.set_hot_reload(true);
        SUBCASE("switch") {}
        SUBCASE("Undo Off") {
            session.set_hot_reload(false);
            (void) session.editor.ok("history.undo");
        }
        SUBCASE("Undo twice and Redo") {
            session.set_hot_reload(false);
            (void) session.editor.ok("history.undo");
            (void) session.editor.ok("history.undo");
            session.wait_a_second();
            REQUIRE_FALSE(session.compiling());
            session.save("Swing.cs", "// changed again\n");
            session.editor.pump(1);
            (void) session.editor.ok("history.redo");
        }
        session.editor.pump(1);     // no more time has passed
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.is_loaded());
    }

    TEST_CASE("script_build - enabling Hot reload rechecks a saved source before the watcher reports it") {
        auto options = window_options();
        options.extraProjectJson = R"("scripting":{"hot_reload":false})";
        script_editor session(options);
        REQUIRE(session.scripts.is_loaded());
        session.write("Swing.cs", "// saved just now\n");
        session.set_hot_reload(true);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.is_loaded());
    }

    TEST_CASE("script_build - enabling Hot reload cannot start work behind a trust prompt") {
        auto options = window_options(&write_outdated_project);
        options.extraProjectJson = R"("scripting":{"hot_reload":false})";
        script_editor session(options);
        const auto other = session.project() / "downloaded";
        editor_test::write_project(other, "downloaded");
        write_compiled_project(other);
        editor_context &context = session.editor.context();
        context.set_trust_prompt_enabled(true);
        session.set_hot_reload(true);
        SUBCASE("switch") {}
        SUBCASE("Undo Off") {
            session.set_hot_reload(false);
            (void) session.editor.ok("history.undo");
        }
        const auto path = core::json::object({{"path", other.generic_string()}});
        REQUIRE(session.editor.fail("project.open", path) == protocol_error_code::PROJECT_NOT_TRUSTED);
        REQUIRE(context.trust_prompt().has_value());
        session.editor.pump(1);
        CHECK_FALSE(session.compiling());
        session.wait_a_second();
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK_FALSE(std::filesystem::exists(other / ".conjure" / "scripts" / "classes.json"));
    }

    TEST_CASE("script_build - Hot reload batches the first saved scripts even at zero game speed") {
        script_editor session(window_options([](const std::filesystem::path &folder) {
            editor_test::write_file_with_folders(
              engine::game_project_file(folder),
              "<Project Sdk=\"Microsoft.NET.Sdk\" />"
            );
            editor_test::write_script_build(folder, R"({"classes":[]})");   // output for the fake compiler
        }));
        REQUIRE(session.scripts.state() == script_build_state::NO_SCRIPTS);
        session.editor.context().engine().set_time_scale(0.0f);
        const editor_test::info_log_scope infoLines = {};
        for (int batch = 0; batch < 3; ++batch) {
            for (int file = 0; file < 8; ++file) {
                session.save(std::format("Area{}/Room{}.cs", batch, file), "// rooms\n");
            }
            session.editor.pump(1);
            CHECK_FALSE(session.compiling());
            session.clock.advance(0.5);
        }
        session.editor.pump(1);
        CHECK_FALSE(session.compiling());
        session.clock.advance(0.5);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.is_loaded());
        CHECK(session.scripts.scripts().size() == 24);
        CHECK(session.count_lines(core::log_level::INFO, COMPILED) == 1);
    }

    TEST_CASE("script_build - turning off drops an automatic result but keeps a requested build") {
        script_editor session(window_options(&write_outdated_project));
        const editor_test::info_log_scope infoLines = {};
        bool started = false;
        bool requested = false;
        bool cancelled = false;
        SUBCASE("automatic") {
            session.editor.pump(1);
        }
        SUBCASE("Play asked for the build") {
            requested = true;
            session.scripts.request_play([&started]() { started = true; });
            SUBCASE("Play waits") {}
            SUBCASE("Cancel drops Play only") {
                cancelled = true;
                session.scripts.cancel_play();
            }
        }
        SUBCASE("Play joined an automatic build") {
            requested = true;
            session.editor.pump(1);
            session.scripts.request_play([&started]() { started = true; });
        }
        REQUIRE(session.compiling());
        session.set_hot_reload(false);
        REQUIRE(session.compiling());
        session.finish_build();
        session.wait_a_second();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK(session.runtime.is_assembly_loaded() == requested);
        CHECK(started == (requested && !cancelled));
        CHECK(session.count_lines(core::log_level::INFO, COMPILED) == (requested ? 1U : 0U));
        if (!requested) {
            session.set_hot_reload(true);
            session.editor.pump(1);
            CHECK(session.scripts.is_loaded());
            CHECK_FALSE(session.compiling());
        }
    }

    TEST_CASE("script_build - a late automatic failure still reports its error once") {
        script_editor session(window_options(&write_outdated_project), BUILD_FAILS);
        session.editor.log().allow_errors();
        const editor_test::info_log_scope infoLines = {};
        editor_context &context = session.editor.context();
        session.editor.pump(1);
        REQUIRE(session.compiling());
        SUBCASE("a trust question is open") {
            context.set_trust_prompt_enabled(true);
            REQUIRE(context.raise_trust_prompt(session.tools.path()));
        }
        SUBCASE("Hot reload was turned off") {
            session.set_hot_reload(false);
        }
        session.finish_build();
        constexpr std::string_view ERROR_LINE = "Swing.cs(3,1): CS1002: ; expected";
        CHECK(session.count_lines(core::log_level::ERR, ERROR_LINE) == 1);
        CHECK(session.scripts.state() == script_build_state::FAILED);
        if (context.trust_prompt().has_value()) {
            context.dismiss_trust_prompt();
        } else {
            session.set_hot_reload(true);
        }
        session.wait_a_second();
        CHECK_FALSE(session.compiling());
        CHECK(session.count_lines(core::log_level::INFO, "Compiling 1 script") == 1);
        CHECK(session.count_lines(core::log_level::ERR, ERROR_LINE) == 1);
    }

    TEST_CASE("script_build - a late warning arrives immediately and only the load waits") {
        script_editor session(
          window_options(&write_outdated_project),
          "when build build-list build_list.txt echo-exit 0 Swing.cs(3,1): warning CS0169: never used [Game.csproj]\n"
          "echo 10.0.100\n"
        );
        editor_test::write_build_list(session.editor);
        const editor_test::info_log_scope infoLines = {};
        editor_context &context = session.editor.context();
        session.editor.pump(1);
        REQUIRE(session.compiling());
        SUBCASE("a trust question is open") {
            context.set_trust_prompt_enabled(true);
            REQUIRE(context.raise_trust_prompt(session.tools.path()));
        }
        SUBCASE("Hot reload was turned off") {
            session.set_hot_reload(false);
        }
        session.finish_build();
        constexpr std::string_view WARNING_LINE = "Swing.cs(3,1): CS0169: never used";
        CHECK(session.count_lines(core::log_level::WARN, WARNING_LINE) == 1);
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        session.wait_a_second();
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        if (context.trust_prompt().has_value()) {
            context.dismiss_trust_prompt();
        } else {
            session.set_hot_reload(true);
        }
        session.editor.pump(1);
        CHECK(session.scripts.is_loaded());
        session.wait_a_second();
        CHECK_FALSE(session.compiling());
        CHECK(session.count_lines(core::log_level::INFO, "Compiling 1 script") == 1);
        CHECK(session.count_lines(core::log_level::INFO, "Scripts loaded: 1 class") == 1);
        CHECK(session.count_lines(core::log_level::WARN, WARNING_LINE) == 1);
    }

    TEST_CASE("script_build - a busy answer during a question still notices the other editor's build") {
        script_editor session(window_options(&write_outdated_project));
        auto other = core::file_lock::try_acquire(
          session.project() / ".conjure" / "scripts" / "build.lock",
          core::file_lock_open::CREATE
        );
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        session.editor.pump(1);     // the lock refused this build, the answer arrives next tick
        editor_context &context = session.editor.context();
        context.set_trust_prompt_enabled(true);
        REQUIRE(context.raise_trust_prompt(session.tools.path()));
        session.editor.pump(1);
        editor_test::write_script_build(session.project(), SWING_CLASS);
        other.value().release();
        session.wait_a_second();
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        context.dismiss_trust_prompt();
        session.editor.pump(1);
        CHECK_FALSE(session.compiling());
        CHECK(session.scripts.is_loaded());
    }

    TEST_CASE("script_build - Hot reload off leaves an agent's compile and explicit reload separate") {
        script_editor session{};
        session.save("Swing.cs", "// changed\n");
        session.write_assembly("the agent's build");
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        session.set_hot_reload(false);
        REQUIRE(agent.wait().ok);
        session.wait_a_second();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK(session.runtime.stats().reloadCount == 0);
        (void) session.editor.ok("script.reload");
        session.wait_a_second();
        CHECK(session.runtime.stats().reloadCount == 1);
        CHECK(session.scripts.is_loaded());
    }

    TEST_CASE("script_build - Hot reload off stops waiting for another editor's build") {
        script_editor session(window_options(&write_outdated_project));
        auto other = core::file_lock::try_acquire(
          session.project() / ".conjure" / "scripts" / "build.lock",
          core::file_lock_open::CREATE
        );
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        session.editor.pump(2);     // the editor has tried and the lock was held
        session.set_hot_reload(false);
        editor_test::write_script_build(session.project(), SWING_CLASS);
        other.value().release();
        session.wait_a_second();
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK_FALSE(session.compiling());
        session.set_hot_reload(true);
        session.editor.pump(1);
        CHECK(session.scripts.is_loaded());
    }

    TEST_CASE("script_build - a saved script waits through Pause and Stop when Hot reload is off") {
        script_editor session{};
        session.set_hot_reload(false);
        (void) session.editor.ok("play.start");
        session.save("Swing.cs", "// changed in Play\n");
        session.wait_a_second();
        (void) session.editor.ok("play.pause");
        session.wait_a_second();
        CHECK_FALSE(session.compiling());
        CHECK(session.runtime.stats().reloadCount == 0);
        (void) session.editor.ok("play.stop");
        session.wait_a_second();
        CHECK_FALSE(session.compiling());
        CHECK(session.runtime.stats().reloadCount == 0);
        bool started = false;
        session.scripts.request_play([&started]() { started = true; });
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(started);
        CHECK(session.scripts.is_loaded());
    }

    TEST_CASE("script_build - enabling Hot reload and undoing Off in Safe Mode cannot run project code") {
        auto options = window_options();
        options.safeMode = true;
        options.extraProjectJson = R"("scripting":{"hot_reload":false})";
        script_editor session(options, LEAVES_A_TRACE);
        REQUIRE(session.editor.context().safe_mode());
        session.set_hot_reload(true);
        session.wait_a_second();
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        session.set_hot_reload(false);
        session.save("Swing.cs", "// changed\n");
        (void) session.editor.ok("history.undo");
        session.wait_a_second();
        CHECK_FALSE(session.scripts.compiles_by_itself());
        CHECK_FALSE(session.compiling());
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK_FALSE(std::filesystem::exists(session.project() / "dotnet_ran.txt"));
    }

    TEST_CASE("script_build - only a window compiles by itself") {
        CHECK(editor_application::compiles_scripts({}));
        CHECK_FALSE(editor_application::compiles_scripts({.headless = true}));
        CHECK_FALSE(editor_application::compiles_scripts({.execFile = "commands.json"}));
        CHECK_FALSE(editor_application::compiles_scripts({.exportDirectory = "exported"}));
        CHECK_FALSE(editor_application::compiles_scripts({.compileScripts = false}));
        CHECK(editor_application::compiles_scripts({.headless = true, .compileScripts = true}));

        editor_test::headless_editor_options options = window_options(&write_outdated_project);
        options.compileScripts = false;
        script_editor session(options);
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - scripts that changed while the project was closed are compiled when it opens") {
        script_editor session(window_options(&write_outdated_project));
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK(session.scripts.state() == script_build_state::OUTDATED);
        const editor_test::info_log_scope infoLines = {};
        session.editor.pump(1);
        CHECK(session.compiling());
        CHECK(session.scripts.state() == script_build_state::COMPILING);
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK(session.runtime.classes().find("Game.Swing") != nullptr);
        CHECK(session.count_lines(core::log_level::INFO, "1 class loaded.") == 1);
    }

    TEST_CASE("script_build - a saved script is compiled once, a second after the last save") {
        script_editor session{};
        const editor_test::info_log_scope infoLines = {};
        editor_test::write_script_build(session.project(), SWING_CLASS_WITH_ANGLE);
        session.save("Swing.cs", "// one\n");
        session.editor.pump(1);
        CHECK_FALSE(session.compiling());
        // Saved again before the second is over: the wait begins anew.
        session.clock.advance(0.75);
        session.save("Swing.cs", "// two\n");
        session.editor.pump(1);
        session.clock.advance(0.75);
        session.editor.pump(1);
        CHECK_FALSE(session.compiling());
        session.clock.advance(0.25);
        session.editor.pump(1);
        CHECK(session.compiling());
        session.finish_build();
        CHECK(session.count_lines(core::log_level::INFO, COMPILED) == 1);
        const scripting::script_class_info &swing =
          CONJURE_REQUIRE_NOT_NULL(session.runtime.classes().find("Game.Swing"));
        CHECK(swing.fields.size() == 2);        // the new field shows

        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
        CHECK(session.count_lines(core::log_level::INFO, COMPILED) == 1);
    }

    TEST_CASE("script_build - nothing is compiled while the scene plays, and once it is stopped it is") {
        script_editor session{};
        (void) session.editor.ok("play.start");
        session.save("Swing.cs", "// changed in play\n");
        for (int frame = 0; frame < 4; ++frame) {
            session.editor.pump(1);
            CHECK_FALSE(session.compiling());
            session.clock.advance(1.0);
        }
        CHECK(session.scripts.state() == script_build_state::CURRENT);     // nor hashed
        (void) session.editor.ok("play.stop");
        session.editor.pump(1);
        CHECK(session.compiling());
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
    }

    TEST_CASE("script_build - scripts that are again what the build was made of are loaded without another build") {
        script_editor session(window_options(&write_outdated_project), BUILD_FAILS);
        session.editor.log().allow_errors();
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        REQUIRE(session.scripts.state() == script_build_state::FAILED);
        const editor_test::info_log_scope infoLines = {};
        session.save("Swing.cs", SWING_SOURCE);
        session.wait_a_second();
        CHECK_FALSE(session.compiling());
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK(session.runtime.classes().find("Game.Swing") != nullptr);
        CHECK(session.count_lines(
          core::log_level::INFO,
          "Scripts loaded: 1 class from 1 script in assets/."
        ) == 1);
    }

    TEST_CASE("script_build - a build that can't be loaded is tried once") {
        script_editor session(window_options([](const std::filesystem::path &project) {
            write_compiled_project(project);
            editor_test::write_script_build(project, "no JSON");
        }));
        session.editor.log().allow_errors();
        constexpr std::string_view LINE = "The compiled scripts could not be loaded: ";
        REQUIRE(session.count_lines(core::log_level::WARN, LINE) == 1);
        REQUIRE(session.scripts.state() == script_build_state::CURRENT);
        for (int second = 0; second < 3; ++second) {
            session.wait_a_second();
        }
        CHECK(session.count_lines(core::log_level::WARN, LINE) == 1);
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - scripts that do not compile are tried once until a file changes") {
        script_editor session(window_options(&write_outdated_project), BUILD_FAILS);
        session.editor.log().allow_errors();
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::FAILED);
        REQUIRE(session.scripts.errors().size() == 1);
        CHECK(session.scripts.errors()[0].code == "CS1002");
        CHECK(session.count_lines(core::log_level::ERR, "Swing.cs(3,1): CS1002: ; expected") == 1);
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());

        session.save("Swing.cs", "// mended\n");
        session.editor.pump(1);
        session.clock.advance(1.0);
        session.editor.pump(1);
        CHECK(session.scripts.errors().empty());
        CHECK(session.compiling());
        session.finish_build();
    }

    TEST_CASE("script_build - an edit is noticed in a script the asset database does not read") {
        // A .meta copied along with its script carries the other one's uuid, and a damaged one carries none: the
        // database keeps no hash of either script and says nothing when one is edited.
        std::vector<std::string_view> edited = {};
        SUBCASE("the .meta is damaged") {
            // Not assigned from a list: GCC 15 at -O2 reports a write past the end (array-bounds) that cannot happen.
            edited.emplace_back("Broken.cs");
        }
        SUBCASE("the .meta is a copy") {
            // Either of the two may be the one that keeps the uuid.
            edited.emplace_back("Swing.cs");
            edited.emplace_back("Swing copy.cs");
        }
        script_editor session(window_options([](const std::filesystem::path &project) {
            constexpr std::string_view META = R"({"importer":"","importerVersion":1,"schema":1,"settings":{},)"
              R"("subAssets":{},"uuid":"b34c0f12-567a-4b5d-b825-0613ea19a9fc"})";
            editor_test::write_file_with_folders(script_file(project, "Swing.cs.meta"), META);
            editor_test::write_file_with_folders(script_file(project, "Swing copy.cs"), "// a copy\n");
            editor_test::write_file_with_folders(script_file(project, "Swing copy.cs.meta"), META);
            editor_test::write_file_with_folders(script_file(project, "Broken.cs"), "// a script\n");
            editor_test::write_file_with_folders(script_file(project, "Broken.cs.meta"), "no JSON");
            write_compiled_project(project);
        }));
        session.editor.log().allow_errors();
        REQUIRE(session.scripts.state() == script_build_state::CURRENT);
        session.editor.pump(1);
        REQUIRE_FALSE(session.compiling());
        session.clock.advance(1.0);
        for (const std::string_view name : edited) {
            editor_test::write_file_with_folders(script_file(session.project(), name), "// edited\n");
        }
        session.editor.pump(1);
        session.clock.advance(1.0);
        session.editor.pump(1);
        CHECK(session.compiling());
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - while another editor compiles the project it waits, and takes that build if it fits") {
        script_editor session(window_options(&write_outdated_project));
        core::result<core::file_lock> other = core::file_lock::try_acquire(
          session.project() / ".conjure" / "scripts" / "build.lock",
          core::file_lock_open::CREATE
        );
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        const editor_test::info_log_scope infoLines = {};
        SUBCASE("a Play says so") {
            bool started = false;
            session.scripts.request_play([&started]() { started = true; });
            session.editor.pump(2);
            CHECK_FALSE(started);
            CHECK_FALSE(session.scripts.has_waiting_play());
            const std::optional<protocol_response> failure = session.scripts.take_play_failure();
            REQUIRE(failure.has_value());
            CHECK(failure->errorCode == protocol_error_code::BUSY);
        }
        SUBCASE("the other build is of these files") {
            session.editor.pump(2);
            session.clock.advance(1.0);
            session.editor.pump(2);
            CHECK_FALSE(session.compiling());
            CHECK_FALSE(session.runtime.is_assembly_loaded());
            editor_test::write_script_build(session.project(), SWING_CLASS);
            other.value().release();
            session.clock.advance(1.0);
            session.editor.pump(2);
            CHECK_FALSE(session.compiling());
            CHECK(session.runtime.classes().find("Game.Swing") != nullptr);
            CHECK(session.count_lines(core::log_level::INFO, "Compiled by another editor: 1 class loaded.") == 1);
        }
        SUBCASE("the other editor gave up") {
            session.editor.pump(2);
            other.value().release();
            session.clock.advance(1.0);
            session.editor.pump(1);
            CHECK(session.compiling());
            session.finish_build();
            CHECK(session.runtime.is_assembly_loaded());
        }
        CHECK(session.editor.log().count(core::log_level::ERR) == 0);
    }

    TEST_CASE("script_build - an editor that waits for another one's build says nothing twice") {
        const testing::temp_directory project("scripts_wait_quietly");
        write_project_of_older_conjure(project.path());
        core::result<core::file_lock> other = core::file_lock::try_acquire(
          project.path() / ".conjure" / "scripts" / "build.lock",
          core::file_lock_open::CREATE
        );
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        editor_test::headless_editor_options options = window_options([](const std::filesystem::path &) {});
        options.projectFolder = [&project](const testing::temp_directory &) { return project.path(); };
        script_editor session(options);
        // Copied while the project is open, so no opening named it.
        editor_test::write_file_with_folders(project.path() / "Foo.cs", "// a script\n");
        const editor_test::info_log_scope infoLines = {};
        for (int second = 0; second < 4; ++second) {
            session.wait_a_second();
            session.editor.pump(1);
            CHECK_FALSE(session.compiling());
        }
        CHECK(session.count_lines(core::log_level::INFO, "Conjure was updated since your scripts were compiled.") == 1);
        CHECK(session.count_lines(core::log_level::WARN, "Foo.cs is outside assets") == 0);
        other.value().release();
        session.wait_a_second();
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.count_lines(core::log_level::INFO, "Conjure was updated since your scripts were compiled.") == 1);
        CHECK(session.count_lines(core::log_level::WARN, "Foo.cs is outside assets") == 1);
    }

    TEST_CASE("script_build - a script saved with its old text during the build is compiled once more") {
        script_editor session(window_options(&write_outdated_project));
        const std::filesystem::path swing = script_file(session.project(), "Swing.cs");
        const std::string text = editor_test::read_text_file(swing);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        // The build may have read another text in between, so it gets no note.
        editor_test::write_file_with_folders(swing, text);
        session.finish_build();
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        session.clock.advance(1.0);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        SUBCASE("then it is loaded") {
            session.finish_build();
            CHECK(session.scripts.state() == script_build_state::CURRENT);
            CHECK(session.runtime.is_assembly_loaded());
        }
        SUBCASE("a build that always writes it with that text is loaded") {
            editor_test::write_file_with_folders(swing, text);
            session.finish_build();
            CHECK(session.scripts.state() == script_build_state::CURRENT);
            CHECK(session.runtime.is_assembly_loaded());
            session.clock.advance(5.0);
            session.editor.pump(3);
            CHECK_FALSE(session.compiling());
        }
    }

    TEST_CASE("script_build - a script that every build writes anew is compiled three times, then named") {
        constexpr std::string_view SENTENCE = "assets/scripts/BuildInfo.cs is written by every build, so the scripts "
          "can't be loaded. Let the build write it only when its text changes.";
        script_editor session(window_options([](const std::filesystem::path &project) {
            editor_test::write_file_with_folders(script_file(project, "BuildInfo.cs"), "// 0\n");
            write_outdated_project(project);
        }));
        bool started = false;
        const auto press_play = [&]() {
            session.scripts.request_play([&started]() { started = true; });
        };
        bool isPlayWaiting = false;
        SUBCASE("by itself") {}
        SUBCASE("while a Play waits") {
            isPlayWaiting = true;
            press_play();
        }
        int builds = 0;
        for (int second = 1; second <= 6; ++second) {
            if (!session.compiling()) {
                session.editor.pump(1);
            }
            if (session.compiling()) {
                ++builds;
                session.write("BuildInfo.cs", std::format("// {}\n", second));
                session.finish_build();
            }
            session.clock.advance(1.0);
        }
        CHECK(builds == 3);
        CHECK_FALSE(session.compiling());
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK(session.count_lines(core::log_level::WARN, SENTENCE) == 1);
        if (!isPlayWaiting) {
            press_play();
        }
        CHECK_FALSE(session.compiling());
        CHECK_FALSE(started);
        CHECK_FALSE(session.scripts.has_waiting_play());
        const std::optional<protocol_response> failure = session.scripts.take_play_failure();
        REQUIRE(failure.has_value());
        CHECK(failure->errorMessage == SENTENCE);
        CHECK(session.editor.send("play.start").errorMessage == SENTENCE);

        // Once somebody changes something it is compiled again.
        session.save("Swing.cs", "// mended\n");
        session.wait_a_second();
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.runtime.is_assembly_loaded());
    }

    TEST_CASE("script_build - scripts a person saves during one build after the other go on being compiled") {
        script_editor session(window_options([](const std::filesystem::path &project) {
            editor_test::write_file_with_folders(script_file(project, "Door.cs"), "// 0\n");
            write_outdated_project(project);
        }));
        for (int build = 0; build < 5; ++build) {
            CAPTURE(build);
            session.clock.advance(1.0);
            session.editor.pump(1);
            REQUIRE(session.compiling());
            session.write(build % 2 == 0 ? "Door.cs" : "Swing.cs", std::format("// {}\n", build));
            session.finish_build();
        }
        CHECK(session.count_lines(core::log_level::WARN, "is written by every build") == 0);
        session.clock.advance(1.0);
        session.editor.pump(1);
        session.finish_build();
        CHECK(session.runtime.is_assembly_loaded());
    }

    TEST_CASE("script_build - a file besides the scripts that changes during a build means one more") {
        script_editor session(window_options([](const std::filesystem::path &project) {
            const std::filesystem::path stamp = project / "stamp.txt";
            editor_test::write_file_with_folders(stamp, "0");
            write_project_with_reference(
              project,
              engine::hash_script_build_inputs(std::span(&stamp, 1)).value().front()
            );
            editor_test::write_file_with_folders(script_file(project, "Swing.cs"), "// saved since\n");
        }));
        const std::filesystem::path stamp = session.project() / "stamp.txt";
        std::ofstream(session.project() / "build_list.txt", std::ios::binary | std::ios::app)
          << "reference " << stamp.generic_string() << '\n';
        bool isWrittenByTheBuild = false;
        SUBCASE("somebody replaced it once") {}
        SUBCASE("every build writes it anew") {
            isWrittenByTheBuild = true;
        }
        session.editor.pump(1);
        REQUIRE(session.compiling());
        editor_test::write_file_with_folders(stamp, "1");
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::OUTDATED);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        session.wait_a_second();
        REQUIRE(session.compiling());
        if (isWrittenByTheBuild) {
            editor_test::write_file_with_folders(stamp, "2");
        }
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK(session.runtime.is_assembly_loaded());
        session.wait_a_second();
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - a build's warnings are told with their place, and once while they stay the same") {
        script_editor session(
          window_options(&write_outdated_project),
          "when build build-list build_list.txt echo-exit 0 Swing.cs(3,1): warning CS0169: never used [Game.csproj]\n"
          "echo 10.0.100\n"
        );
        editor_test::write_build_list(session.editor);
        constexpr std::string_view LINE = "Swing.cs(3,1): CS0169: never used";
        SUBCASE("the editor's own build") {
            session.editor.pump(1);
        }
        SUBCASE("the build before a Play") {
            session.scripts.request_play([]() {});
        }
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.runtime.is_assembly_loaded());
        CHECK(session.count_lines(core::log_level::WARN, LINE) == 1);
        session.save("Swing.cs", "// another text\n");
        session.wait_a_second();
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.count_lines(core::log_level::WARN, LINE) == 1);
    }

    TEST_CASE("script_build - a build that takes too long says so, with its limit") {
        script_editor session(window_options(&write_outdated_project), "when build sleep 60000\necho 10.0.100\n");
        session.editor.log().allow_errors();
        session.editor.context().dispatcher().set_async_timeout_seconds(10.0);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::FAILED);
        CHECK(session.editor.log().count(core::log_level::ERR) == 1);
        CHECK(session.count_lines(
          core::log_level::ERR,
          "The scripts were not compiled: dotnet build took longer than 9 s and was stopped."
        ) == 1);
    }

    TEST_CASE("script_build - a build that is not used is one line that says why") {
        // This one exits well and names no script it compiled.
        script_editor session(window_options(&write_outdated_project), "when build exit 0\necho 10.0.100\n");
        session.editor.log().allow_errors();
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::FAILED);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        CHECK(session.editor.log().count(core::log_level::ERR) == 1);
        CHECK(session.count_lines(
          core::log_level::ERR,
          "The scripts were not compiled: The build isn't used, because it doesn't say which scripts it compiled: "
        ) == 1);
    }

    TEST_CASE("script_build - nothing is compiled while the window asks whether to move an old project's scripts") {
        script_editor session(window_options([](const std::filesystem::path &project) {
            write_outdated_project(project);
            editor_test::write_file_with_folders(project / "scripts" / "Old.cs", "namespace Game;\nclass Old { }\n");
        }));
        editor_context &context = session.editor.context();
        context.set_script_move_prompt_enabled(true);
        context.look_for_old_scripts();
        REQUIRE(context.script_move_prompt() != nullptr);
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
        context.dismiss_script_move_prompt();
        session.editor.pump(1);
        CHECK(session.compiling());
        session.finish_build();
    }

    TEST_CASE("script_build - an engine whose libraries changed says why it compiles") {
        script_editor session(window_options([](const std::filesystem::path &project) {
            write_project_of_older_conjure(project);
        }));
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        const editor_test::info_log_scope infoLines = {};
        session.editor.pump(1);
        CHECK(session.count_lines(
          core::log_level::INFO,
          "Conjure was updated since your scripts were compiled. Compiling them again."
        ) == 1);
        session.finish_build();
    }

    TEST_CASE("script_build - a restore without network is one message, and the scene stays usable") {
        script_editor session(window_options(&write_outdated_project));
        session.editor.log().allow_errors();
        command_registry &registry = session.editor.context().registry();
        REQUIRE(registry.remove("script.compile"));
        command_descriptor failing = {};
        failing.name = "script.compile";
        failing.flags = command_flags::ASYNC;
        failing.argsSchema = R"({"type":"object","properties":{"configuration":{"type":"string"}}})";
        failing.handler = [](command_invocation &invocation) -> core::result<command_outcome> {
            core::json::document found = core::json::document::array();
            for (int package = 0; package < 4; ++package) {
                found.push_back(diagnostic("Game.csproj", "NU1301"));
            }
            invocation.reply.fail(
              protocol_error_code::COMPILE_FAILED,
              "dotnet build exited with 1",
              core::json::object({{"diagnostics", found}})
            );
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(failing)));
        session.editor.pump(5);
        CHECK(session.editor.log().count(core::log_level::ERR) == 1);
        CHECK(session.count_lines(core::log_level::ERR, "NU1301: no network") == 1);
        (void) session.editor.create_entity("Usable");
    }

    TEST_CASE("script_build - a C# component a load brings asks to open the scene again") {
        script_editor session{};
        // The scene has a component nothing registers yet.
        editor_test::write_file_with_folders(
          session.project() / "assets" / "scenes" / "lamps.scene.json",
          R"({"format":"conjure.scene","version":1,"name":"lamps","settings":{},)"
          R"("roots":["00000000-0000-4000-8000-000000000001"],"archive":{"entities":[{"components":{)"
          R"("conjure.scene.name":{"value":"Lamp"},)"
          R"("conjure.scene.guid":{"value":"00000000-0000-4000-8000-000000000001"},)"
          R"("test.script_build_lantern":{"glow":3.0}}}]}})"
        );
        (void) session.editor.ok("scene.save");
        (void) session.editor.ok("scene.open", core::json::object({{"path", "scenes/lamps.scene.json"}}));
        constexpr std::string_view QUESTION = "Open the scene again to load its C# components.";
        (void) session.editor.ok("script.reload");
        CHECK(session.count_lines(core::log_level::WARN, QUESTION) == 0);
        ecs::component_registry &components =
          CONJURE_REQUIRE_NOT_NULL(session.editor.context().engine_context().components);
        CONJURE_REQUIRE_OK(components.register_component<script_build_test::lantern>());
        (void) session.editor.ok("script.reload");
        CHECK(session.count_lines(core::log_level::WARN, QUESTION) == 1);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Play

    TEST_CASE("script_build - Play waits for the build, then starts on it") {
        script_editor session(window_options(&write_outdated_project));
        int started = 0;
        const auto play = [&]() {
            session.scripts.request_play([&started]() { ++started; });
        };
        play();
        CHECK(started == 0);
        CHECK(session.compiling());
        CHECK(session.scripts.has_waiting_play());
        CHECK_FALSE(session.scripts.shown_play_wait().has_value());
        session.clock.advance(script_build::PANEL_SECONDS);
        CHECK(session.scripts.shown_play_wait() == std::optional<usize>(1));
        SUBCASE("it is asked for once") {
            play();
            session.finish_build();
            CHECK(started == 1);
            CHECK(session.runtime.classes().find("Game.Swing") != nullptr);
            CHECK_FALSE(session.scripts.has_waiting_play());
            // The build is current and loaded: the next one starts at once.
            play();
            CHECK(started == 2);
            CHECK_FALSE(session.compiling());
        }
        SUBCASE("Cancel: it does not start, and the build is loaded all the same") {
            session.scripts.cancel_play();
            CHECK_FALSE(session.scripts.shown_play_wait().has_value());
            CHECK(session.compiling());
            session.finish_build();
            CHECK(started == 0);
            CHECK(session.runtime.is_assembly_loaded());
        }
    }

    TEST_CASE("script_build - Play does not start on scripts that do not compile, and tries them again when asked") {
        script_editor session(window_options(&write_outdated_project), BUILD_FAILS);
        bool started = false;
        for (int attempt = 0; attempt < 2; ++attempt) {
            CAPTURE(attempt);
            session.scripts.request_play([&started]() { started = true; });
            REQUIRE(session.compiling());
            session.finish_build();
            CHECK_FALSE(started);
            CHECK_FALSE(session.scripts.has_waiting_play());
            const std::optional<protocol_response> failure = session.scripts.take_play_failure();
            REQUIRE(failure.has_value());
            CHECK(failure->errorCode == protocol_error_code::COMPILE_FAILED);
            CHECK_FALSE(session.scripts.take_play_failure().has_value());
        }
    }

    TEST_CASE("script_build - Play compiles after a change of the project file alone") {
        script_editor session{};
        editor_test::write_file_with_folders(
          engine::game_project_file(session.project()),
          "<Project Sdk=\"Microsoft.NET.Sdk\"><!-- changed --></Project>\n"
        );
        bool started = false;
        session.scripts.request_play([&started]() { started = true; });
        CHECK(session.compiling());
        CHECK_FALSE(started);
        session.finish_build();
        CHECK(started);
    }

    TEST_CASE("script_build - without the .NET SDK Play starts without scripts, unless old ones are loaded") {
        SUBCASE("nothing is loaded") {
            script_editor session(window_options(&write_outdated_project));
            session.editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
            bool started = false;
            session.scripts.request_play([&started]() { started = true; });
            session.finish_build();
            CHECK(started);
            // play.start says it, so an agent hears it too.
            CHECK(session.count_lines(core::log_level::WARN, "Playing without scripts") == 0);
            (void) session.editor.ok("play.start");
            CHECK(session.count_lines(core::log_level::WARN, "Playing without scripts") == 1);
        }
        SUBCASE("the scripts of before are loaded") {
            script_editor session{};
            session.editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
            session.save("Swing.cs", "// changed\n");
            bool started = false;
            session.scripts.request_play([&started]() { started = true; });
            session.finish_build();
            CHECK_FALSE(started);
            const std::optional<protocol_response> failure = session.scripts.take_play_failure();
            REQUIRE(failure.has_value());
            CHECK(failure->errorCode == protocol_error_code::NOT_AVAILABLE);
            CHECK(failure->errorMessage.starts_with("Scripts changed since they were compiled"));
        }
    }

    TEST_CASE("script_build - errors in the scripts are told although the build before had no .NET SDK") {
        const testing::temp_directory shared("scripts_after_no_sdk");
        script_editor session(window_options(&write_outdated_project), BUILD_FAILS);
        const std::string works = session.editor.context().dotnet_executable();
        session.editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
        int started = 0;
        const auto press_play = [&]() {
            session.scripts.request_play([&started]() { ++started; });
            session.finish_build();
        };
        press_play();
        REQUIRE(started == 1);
        session.editor.context().set_dotnet_executable(works);
        session.save("Swing.cs", "// changed\n");
        std::string_view expected = "";
        SUBCASE("dotnet finds them") {
            expected = "dotnet build exited with 1";
        }
        SUBCASE("the scripts can't be compiled where they are") {
            editor_test::write_file_with_folders(shared.path() / "Tool.cs", "// a script\n");
            REQUIRE(testing::link_folder(shared.path(), session.project() / "assets" / "tools") == "");
            expected = "assets/tools is a link to another folder.";
        }
        press_play();
        CHECK(started == 1);
        const std::optional<protocol_response> failure = session.scripts.take_play_failure();
        REQUIRE(failure.has_value());
        CHECK(failure->errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(failure->errorMessage.starts_with(expected));
    }

    TEST_CASE("script_build - a Play that waits compiles what is there now when a script is mended during the build") {
        script_editor session(window_options(&write_outdated_project), BUILD_FAILS);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        bool started = false;
        session.scripts.request_play([&started]() { started = true; });
        session.write("Swing.cs", "// mended\n");
        const testing::temp_directory tools("scripts_mended");      // the other dotnet still runs
        editor_test::use_building_dotnet(session.editor, tools);
        editor_test::write_build_list(session.editor);
        REQUIRE(editor_test::pump_until(session.editor, [&]() {
            return started || session.scripts.take_play_failure().has_value();
        }));
        CHECK(started);
        CHECK(session.runtime.is_assembly_loaded());
    }

    TEST_CASE("script_build - a Play during a client's build that fails is refused with its errors, without another") {
        script_editor session(window_options(), BUILD_FAILS);
        session.editor.log().allow_errors();
        const editor_test::info_log_scope infoLines = {};
        session.save("Swing.cs", "// broken\n");
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        bool started = false;
        session.scripts.request_play([&started]() { started = true; });
        CHECK(session.scripts.has_waiting_play());
        CHECK(agent.wait().errorCode == protocol_error_code::COMPILE_FAILED);
        session.editor.pump(2);
        CHECK_FALSE(session.compiling());
        CHECK_FALSE(started);
        CHECK_FALSE(session.scripts.has_waiting_play());
        const std::optional<protocol_response> failure = session.scripts.take_play_failure();
        REQUIRE(failure.has_value());
        CHECK(failure->errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(failure->errorDetails.root()["errors"].as_u64() == 1);
        CHECK(session.count_lines(core::log_level::INFO, "Compiling 1 script") == 1);
    }

    TEST_CASE("script_build - the class of a deleted script does not run at the next Play") {
        script_editor session{};
        REQUIRE(session.runtime.classes().find("Game.Swing") != nullptr);
        REQUIRE(std::filesystem::remove(script_file(session.project(), "Swing.cs")));
        SUBCASE("the asset database knows") {
            assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(session.editor.context().asset_database());
            CONJURE_REQUIRE_OK(database.scan());
        }
        SUBCASE("the asset database has not noticed yet") {}
        (void) session.editor.ok("play.start");
        CHECK(session.runtime.classes().size() == 0);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
        (void) session.editor.ok("play.stop");
    }

    TEST_CASE("script_build - play.start says what is in the way instead of waiting") {
        script_editor session{};
        (void) session.editor.ok("play.start");
        (void) session.editor.ok("play.stop");

        session.save("Swing.cs", "// changed\n");
        session.save("Door.cs", "// new\n");
        const protocol_response stale = session.editor.send("play.start");
        REQUIRE_FALSE(stale.ok);
        CHECK(stale.errorCode == protocol_error_code::STALE_STATE);
        CAPTURE(stale.errorMessage);
        CHECK(stale.errorMessage.find("assets/scripts/Swing.cs changed") != std::string::npos);
        CHECK(stale.errorMessage.find("assets/scripts/Door.cs is new") != std::string::npos);
        CHECK(stale.errorMessage.find("run script.compile") != std::string::npos);
        CHECK(session.editor.context().play().is_editing());

        session.write_assembly("the agent's build");
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        CHECK(session.editor.fail("play.start") == protocol_error_code::BUSY);
        const protocol_response compiled = agent.wait();
        REQUIRE_MESSAGE(compiled.ok, compiled.errorMessage);
        // The agent has a second to load its build itself; after that the window does.
        const protocol_response unloaded = session.editor.send("play.start");
        REQUIRE_FALSE(unloaded.ok);
        CHECK(unloaded.errorCode == protocol_error_code::STALE_STATE);
        CHECK(unloaded.errorMessage.find("script.reload") != std::string::npos);
        (void) session.editor.ok("script.reload");
        (void) session.editor.ok("play.start");
    }

    TEST_CASE("script_build - a script no build compiles is compiled for once, and the Console says it is left out") {
        script_editor session{};
        // MSBuild leaves its own output folders out.
        session.save("bin/Left.cs", "namespace Game;\npublic class Left : ConjureScript { }\n");
        session.editor.pump(1);
        session.clock.advance(1.0);
        session.editor.pump(1);
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.count_lines(core::log_level::WARN, "Not compiled: Left.cs") == 1);
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        session.clock.advance(5.0);
        session.editor.pump(3);
        CHECK_FALSE(session.compiling());
        (void) session.editor.ok("play.start");
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // An agent's commands beside the editor's own builds

    TEST_CASE("script_build - an agent's script.compile during the editor's own build waits for it and succeeds") {
        script_editor session(window_options(&write_outdated_project));
        session.editor.pump(1);
        REQUIRE(session.compiling());
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        // One place only.
        CHECK(session.editor.fail("script.compile") == protocol_error_code::BUSY);
        const protocol_response compiled = agent.wait();
        REQUIRE_MESSAGE(compiled.ok, compiled.errorMessage);
        CHECK(compiled.result.root()["succeeded"].as_bool(false));
        CHECK_FALSE(session.compiling());
        // Its place is free again.
        CHECK(session.editor.ok("script.compile").root()["succeeded"].as_bool(false));
    }

    TEST_CASE("script_build - a window loads an agent's build a second later, unless the agent did") {
        script_editor session{};
        session.save("Swing.cs", "// changed\n");
        session.write_assembly("the agent's build");
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        session.clock.advance(5.0);
        REQUIRE(agent.wait().ok);
        session.editor.pump(2);
        CHECK(session.runtime.stats().reloadCount == 0);
        SUBCASE("the agent leaves it") {}
        SUBCASE("the agent loads it") {
            (void) session.editor.ok("script.reload");
            CHECK(session.runtime.stats().reloadCount == 1);
        }
        for (int second = 0; second < 3; ++second) {
            session.wait_a_second();
        }
        CHECK(session.runtime.stats().reloadCount == 1);
        CHECK_FALSE(session.compiling());
    }

    TEST_CASE("script_build - an editor without a window loads no build by itself") {
        editor_test::headless_editor_options options = window_options(&write_outdated_project);
        options.compileScripts = false;
        script_editor session(options);
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        REQUIRE(agent.wait().ok);
        for (int second = 0; second < 3; ++second) {
            session.wait_a_second();
        }
        CHECK(session.scripts.state() == script_build_state::CURRENT);
        CHECK_FALSE(session.runtime.is_assembly_loaded());
    }

    TEST_CASE("script_build - the errors of an agent's build are in the Console of the window once") {
        script_editor session(window_options(), BUILD_FAILS);
        session.editor.log().allow_errors();
        session.save("Swing.cs", "// broken\n");
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        CHECK(agent.wait().errorCode == protocol_error_code::COMPILE_FAILED);
        for (int second = 0; second < 3; ++second) {
            session.wait_a_second();
        }
        CHECK_FALSE(session.compiling());
        CHECK(session.count_lines(core::log_level::ERR, "Swing.cs(3,1): CS1002: ; expected") == 1);
    }

    TEST_CASE("script_build - a script saved with its old text during an agent's build is compiled once more") {
        script_editor session{};
        session.save("Swing.cs", "// changed\n");
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        session.write("Swing.cs", "// changed\n");
        REQUIRE(agent.wait().ok);
        CHECK(session.scripts.state() == script_build_state::OUTDATED);
        session.wait_a_second();
        REQUIRE(session.compiling());
        session.finish_build();
        CHECK(session.scripts.state() == script_build_state::CURRENT);
    }

    TEST_CASE("script_build - leaving stops the dotnet that runs" * doctest::timeout(20)) {
        // This dotnet runs for half a minute unless somebody stops it.
        std::string_view dotnet = "when build report running.txt never.txt\necho 10.0.100\n";
        SUBCASE("it builds") {}
        SUBCASE("it is asked for its SDK") {
            dotnet = "when build exit 1\nreport running.txt never.txt\n";
        }
        script_editor session(window_options(&write_outdated_project), dotnet);
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        REQUIRE(editor_test::pump_until(session.editor, [&session]() {
            return std::filesystem::exists(session.project() / "running.txt");
        }));
        session.editor.context().release_engine_work();
        CHECK(agent.wait().errorCode == protocol_error_code::CANCELLED);
        const core::result<core::file_lock> lock = core::file_lock::try_acquire(
          session.project() / ".conjure" / "scripts" / "build.lock",
          core::file_lock_open::CREATE
        );
        CONJURE_REQUIRE_OK(lock);
        CHECK(lock.value().held());
        CHECK_FALSE(session.scripts.changes().is_current());
    }

    TEST_CASE("script_build - a script.compile that waits is cancelled when the engine stops") {
        script_editor session(window_options(&write_outdated_project));
        session.editor.pump(1);
        REQUIRE(session.compiling());
        editor_test::parked_client agent(session.editor);
        REQUIRE_FALSE(agent.dispatch("script.compile").has_value());
        session.editor.context().release_engine_work();
        CHECK(agent.wait().errorCode == protocol_error_code::CANCELLED);
    }
}
#else
    #include "editor_test_support.h"

using namespace conjure;

TEST_SUITE("editor/script_build") {
    TEST_CASE("script_build - an editor without the scripting module says that a project's scripts don't run") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"assembly": "managed/Game.dll"})";
        editor_test::headless_editor editor(options);
        CHECK(editor.log().contains(core::log_level::WARN, "this build has no scripting module"));
    }
}
#endif
