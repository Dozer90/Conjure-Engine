#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/commands/command_support.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/export.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The real executable (docs/design/08_testing.md 6.3 item 8, label process): conjure_editor --headless --exec runs
// the Grid Sweeper file into a scratch project and saves the same scene the in-process runner produces. On Windows
// CONJURE_EDITOR_EXECUTABLE is the editor's console twin conjure_editor_cli, the program a terminal or a script runs,
// and CONJURE_EDITOR_GUI_EXECUTABLE the GUI editor the shortcuts start (04_editor.md D29); elsewhere both name
// conjure_editor.

#ifndef CONJURE_EDITOR_EXECUTABLE
    #define CONJURE_EDITOR_EXECUTABLE ""
#endif
#ifndef CONJURE_EDITOR_GUI_EXECUTABLE
    #define CONJURE_EDITOR_GUI_EXECUTABLE ""
#endif

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view TRUST_STORE_FLAG = "--trust-store";

    /// <summary>
    /// A project written by hand, which the editor trusts only when the run says so (--trust-project).
    /// </summary>
    void write_project(const std::filesystem::path &directory) {
        editor_test::write_project(directory, "process_test");
    }

    /// <summary>
    /// The path as UTF-8 bytes, the way the editor's command line expects it on every platform.
    /// </summary>
    std::string path_argument(const std::filesystem::path &path) {
        const std::u8string generic = path.generic_u8string();
        return std::string(generic.begin(), generic.end());
    }

    /// <summary>
    /// Runs the conjure_editor at 'executable'. The executable remembers trusted projects in the per-user trust store
    /// unless --trust-store names another file, so every run that names none gets a store of its own in a scratch
    /// folder: no case reads or writes the store of whoever runs the tests. A case that opens a project passes
    /// --trust-project itself (04_editor.md D27). Every run also gets a --user-config folder of its own, so it never
    /// reads the user's real settings.
    /// </summary>
    core::process_result run_editor_at(
      const std::string &executable,
      const std::vector<std::string> &arguments,
      f64 timeoutSeconds = 600.0,
      const std::filesystem::path &workingDirectory = {},
      std::vector<std::pair<std::string, std::string>> environment = {}
    ) {
        const testing::temp_directory trustStore = {};
        const testing::temp_directory userConfig = {};
        core::process_desc desc = {};
        desc.executable = executable;
        desc.arguments = arguments;
        if (std::find(arguments.begin(), arguments.end(), TRUST_STORE_FLAG) == arguments.end()) {
            desc.arguments.emplace_back(TRUST_STORE_FLAG);
            desc.arguments.push_back(path_argument(trustStore.file("trusted_projects.json")));
        }
        desc.arguments.emplace_back("--user-config");
        desc.arguments.push_back(path_argument(userConfig.path()));
        desc.timeoutSeconds = timeoutSeconds;
        desc.workingDirectory = workingDirectory;
        desc.environment = std::move(environment);
        core::result<core::process_result> result = core::process::run(desc);
        REQUIRE_MESSAGE(result.has_value(), testing::describe_error(result));
        return std::move(result).value();
    }

    /// <summary>
    /// Runs the conjure_editor this build made (run_editor_at()).
    /// </summary>
    core::process_result run_editor(
      const std::vector<std::string> &arguments,
      f64 timeoutSeconds = 600.0,
      const std::filesystem::path &workingDirectory = {}
    ) {
        return run_editor_at(CONJURE_EDITOR_EXECUTABLE, arguments, timeoutSeconds, workingDirectory);
    }

    /// <summary>
    /// Copies the conjure_editor this build made into 'folder' with the libraries it loads (conjure_shared, and
    /// nethost.dll where the build links it), as an installed editor lies, and returns the copy's path. The editor
    /// takes player/ from its own folder (application::engine_directory()), so only a copy can have a player/ that
    /// a case writes.
    /// </summary>
    std::filesystem::path copy_editor(const std::filesystem::path &folder) {
        const std::filesystem::path built = std::filesystem::path(std::string_view(CONJURE_EDITOR_EXECUTABLE));
        const std::filesystem::path source = built.parent_path();
        std::vector<std::filesystem::path> names = {
          built.filename(),
          std::filesystem::path(core::dynamic_library::decorate_name("conjure_shared")),
        };
        std::error_code probe = {};
        if (std::filesystem::is_regular_file(source / "nethost.dll", probe)) {
            names.emplace_back("nethost.dll");
        }
        std::filesystem::create_directories(folder);
        for (const std::filesystem::path &name : names) {
            std::error_code copyError = {};
            std::filesystem::copy_file(source / name, folder / name, copyError);
            REQUIRE_MESSAGE(!copyError, "cannot copy " << path_argument(source / name) << ": " << copyError.message());
        }
        return folder / built.filename();
    }

    void write_text(const std::filesystem::path &path, std::string_view text) {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << text;
    }

    /// <summary>
    /// A player folder at 'folder' that holds every entry support::player_entries() names, each a stand-in: an export
    /// only copies them.
    /// </summary>
    void write_player(const std::filesystem::path &folder) {
        for (const std::string &entry : support::player_entries()) {
            std::filesystem::create_directories((folder / entry).parent_path());
            write_text(folder / entry, "stand-in");
        }
    }

    /// <summary>
    /// The hint a bad argument prints, which names the executable that runs: on Windows the console twin,
    /// conjure_editor_cli (04_editor.md D29).
    /// </summary>
    std::string help_hint() {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        return std::format("'{} --help'", std::filesystem::path(executable).stem().string());
    }

    /// <summary>
    /// The 'count' bytes of 'bytes' from 'at' as a little-endian number.
    /// </summary>
    u32 little_endian(std::string_view bytes, usize at, usize count) {
        u32 value = 0;
        for (usize index = 0; index < count; ++index) {
            value |= static_cast<u32>(static_cast<unsigned char>(bytes[at + index])) << (8U * index);
        }
        return value;
    }

    /// <summary>
    /// The Subsystem field of the Windows executable at 'path' (2 a GUI program, 3 a console one): the u16 at offset
    /// 68 of the optional header, which follows the PE signature and the 20-byte file header, in PE32 and PE32+
    /// alike. 0 when the file is no PE image.
    /// </summary>
    u32 pe_subsystem(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        std::string dos(64, '\0');
        if (!stream.read(dos.data(), static_cast<std::streamsize>(dos.size())) || !dos.starts_with("MZ")) {
            return 0;
        }
        std::string header(4 + 20 + 70, '\0');
        stream.seekg(static_cast<std::streamoff>(little_endian(dos, 0x3C, 4)));
        if (!stream.read(header.data(), static_cast<std::streamsize>(header.size()))
            || std::string_view(header).substr(0, 4) != std::string_view("PE\0\0", 4)) {
            return 0;
        }
        return little_endian(header, 4 + 20 + 68, 2);
    }

    /// <summary>
    /// The lines of standard output that are neither a protocol response nor a protocol event (empty = clean).
    /// </summary>
    std::string non_protocol_lines(const std::string &output) {
        std::string stray = {};
        for (const std::string_view line : core::str::split_lines(output)) {
            if (line.empty() || parse_response(line).has_value() || parse_event(line).has_value()) {
                continue;
            }
            stray += line;
            stray += '\n';
        }
        return stray;
    }
}

TEST_SUITE("editor/editor_process") {

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #424 editor_process an editor without a .NET runtime keeps a script's entity reference "
      "[process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        // The project names a game assembly, as every one with scripts does.
        editor_test::write_project(
          project,
          "process_test",
          R"("scripting": {"assembly": "scripts/bin/Debug/Game.dll"})"
        );
        // Its scripts are compiled, so an editor that took the stand-in for .NET would load them.
        write_text(project / "Game.csproj", "<Project />\n");
        std::filesystem::create_directories(project / "assets" / "scripts");
        write_text(project / "assets" / "scripts" / "Follower.cs", "// a script\n");
        editor_test::write_script_build(project, R"({"classes":[{"name":"Game.Follower"}]})");
        // Holder's script refers to Target, the archive's entity 2. Without Spare it is entity 1.
        const std::filesystem::path scene = project / "assets" / "scenes" / "kept.scene.json";
        std::filesystem::create_directories(scene.parent_path());
        write_text(scene, std::format(
          R"({{"format":"conjure.scene","version":1,"name":"kept","settings":{{}},"roots":[)"
          R"("00000000-0000-4000-8000-000000000001","00000000-0000-4000-8000-000000000002",)"
          R"("00000000-0000-4000-8000-000000000003"],"archive":{{"entities":[)"
          R"({{"components":{{"conjure.scene.name":{{"value":"Spare"}},)"
          R"("conjure.scene.guid":{{"value":"00000000-0000-4000-8000-000000000001"}}}}}},)"
          R"({{"components":{{"conjure.scene.name":{{"value":"Holder"}},)"
          R"("conjure.scene.guid":{{"value":"00000000-0000-4000-8000-000000000002"}},)"
          R"("conjure.scripting.script_component":{{"scripts":[{{"class":"Game.Follower","fields":{{"Target":{}}}}}]}})"
          R"(}}}},)"
          R"({{"components":{{"conjure.scene.name":{{"value":"Target"}},)"
          R"("conjure.scene.guid":{{"value":"00000000-0000-4000-8000-000000000003"}}}}}}]}}}})",
          ecs::entity::archive_local(2).to_u64()
        ));
        const std::filesystem::path commands = directory.path() / "keep.json";
        write_text(commands, R"([{"cmd":"scene.open","args":{"path":"scenes/kept"}},)"
          R"({"cmd":"entity.destroy","args":{"entity":"00000000-0000-4000-8000-000000000001"}},)"
          R"({"cmd":"play.start"},{"cmd":"play.stop"},{"cmd":"scene.save"}])");
        // The .NET host is pointed at an empty directory, which is all a machine without .NET is to it.
        const std::filesystem::path emptyRoot = directory.path() / "no_dotnet";
        std::filesystem::create_directories(emptyRoot);
        const std::u8string native = emptyRoot.u8string();
        const std::string root(native.begin(), native.end());
        const auto run_commands = [&](const std::filesystem::path &file) {
            return run_editor_at(
              executable,
              {
                "--headless", "--dotnet", "--project", path_argument(project), "--trust-project",
                "--exec", path_argument(file), "--ai-port", "0",
              },
              600.0,
              {},
              {{"DOTNET_ROOT", root}, {"DOTNET_ROOT_X64", root}, {"DOTNET_ROOT_ARM64", root}}
            );
        };
        const core::process_result result = run_commands(commands);
        REQUIRE_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        if (result.standardError.find("no .NET runtime found: scripts can't run") != std::string::npos) {
            // What stands in for .NET loads no game assembly and never claims to have.
            CHECK_MESSAGE(result.standardError.find("Game.dll") == std::string::npos, result.standardError);
            // Play does not ask, class by class, for an assembly that can't be loaded here.
            CHECK_MESSAGE(
              result.standardError.find("is not in the loaded assembly") == std::string::npos,
              result.standardError
            );
            const std::filesystem::path reload = directory.path() / "reload.json";
            write_text(reload, R"([{"cmd":"script.reload"}])");
            const core::process_result refused = run_commands(reload);
            CHECK(refused.exitCode != 0);
            CHECK(refused.standardOutput.find("the scripting runtime is not running") != std::string::npos);
        } else {
            MESSAGE(
              "the .NET host of this machine found a runtime although DOTNET_ROOT names an empty directory; "
              "the editor without a runtime could not be exercised here"
            );
        }

        const core::json::document saved =
          core::json::document::parse(editor_test::read_text_file(scene)).value();
        const core::json::document own = editor_test::own_entities(saved.root());
        const core::json::value entities = own.root();
        REQUIRE(entities.size() == 2);
        const core::json::value holder = entities[0]["components"];
        REQUIRE(holder["conjure.scene.name"]["value"].as_string() == "Holder");
        REQUIRE(entities[1]["components"]["conjure.scene.name"]["value"].as_string() == "Target");
        const core::json::value script = holder["conjure.scripting.script_component"]["scripts"][0];
        CHECK(script["class"].as_string() == "Game.Follower");
        CHECK(editor_test::own_entity_named_by(saved.root(), script["fields"]["Target"].as_u64()) == 1);
    }

    TEST_CASE("editor_process - conjure_editor builds Grid Sweeper headless and saves the same scene as the in-process "
      "run [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        REQUIRE_MESSAGE(std::filesystem::is_regular_file(executable), executable);
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        const std::filesystem::path commands = editor_test::fixture_directory() / "build_grid_sweeper.json";
        const std::filesystem::path output = directory.path() / "responses.ndjson";
        const core::process_result result = run_editor({
          "--headless", "--project", project.generic_string(), "--trust-project", "--exec", commands.generic_string(),
          "--out", output.generic_string(), "--ai-port", "0", "--log-level", "warn",
        });
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        CHECK_FALSE(result.timedOut);
        REQUIRE(std::filesystem::is_regular_file(output));
        usize responses = 0;
        const std::string outputText = editor_test::read_text_file(output);
        for (const std::string_view line : core::str::split_lines(outputText)) {
            const core::result<protocol_response> response = parse_response(line);
            if (response.has_value()) {
                ++responses;
                CHECK_MESSAGE(response.value().ok, line);
            }
        }
        CHECK(responses > 10);
        const std::filesystem::path saved = project / "assets" / "scenes" / "grid_sweeper.scene.json";
        REQUIRE(std::filesystem::is_regular_file(saved));

        // The same file in process: the fixed guids make the saved scenes identical.
        editor_test::headless_editor editor = {};
        const core::result<std::vector<protocol_request>> requests =
          headless_runner::parse_command_file(editor_test::read_text_file(commands));
        CONJURE_REQUIRE_OK(requests);
        std::ostringstream out = {};
        headless_runner runner = {};
        REQUIRE(runner.run_requests(editor.application(), requests.value(), out, false).failed == 0);
        const std::string inProcess = editor_test::read_text_file(
          editor.project_directory() / "assets" / "scenes" / "grid_sweeper.scene.json"
        );
        CHECK(editor_test::read_text_file(saved) == inProcess);
    }
#endif

    TEST_CASE("regression - #295 editor_process the Windows editor opens no console window and its console twin "
      "is the program a shell waits for [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        const std::string gui = CONJURE_EDITOR_GUI_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        REQUIRE_MESSAGE(!gui.empty(), "the GUI editor's path was not configured");
        if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
            // No console window to hide: the editor is one executable, and the build makes no twin.
            CHECK_FALSE(std::filesystem::exists(std::filesystem::path(gui).parent_path() / "conjure_editor_cli"));
            return;
        }
        constexpr u32 SUBSYSTEM_GUI = 2;
        constexpr u32 SUBSYSTEM_CONSOLE = 3;
        CHECK(std::filesystem::path(gui).stem() == "conjure_editor");
        CHECK(std::filesystem::path(executable).stem() == "conjure_editor_cli");
        CHECK(pe_subsystem(std::filesystem::path(gui)) == SUBSYSTEM_GUI);
        CHECK(pe_subsystem(std::filesystem::path(executable)) == SUBSYSTEM_CONSOLE);

        // Both run the same editor and talk through the streams a program redirects: the protocol on standard
        // output, the log on standard error. The docs pictures and the soak drive the GUI editor so, over pipes.
        testing::temp_directory directory = {};
        const std::filesystem::path hello = directory.path() / "hello.json";
        write_text(hello, R"([{"id":1,"cmd":"session.hello","args":{"clientName":"editor_process"}}])");
        for (const std::string &program : {gui, executable}) {
            CAPTURE(program);
            const core::process_result result =
              run_editor_at(program, {"--headless", "--ai-port", "0", "--exec", path_argument(hello)});
            CHECK_FALSE(result.timedOut);
            CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
            CHECK(result.standardOutput.find("\"engineVersion\"") != std::string::npos);
            CHECK_MESSAGE(result.standardError.find("[INFO ]") != std::string::npos, result.standardError);
        }

        // The twin's usage line names the twin, so a line copied from it into a script starts the program a shell
        // waits for. (F079 holds its help hint to its name.)
        const core::process_result help = run_editor({"--help"});
        CHECK(help.exitCode == 0);
        CHECK_MESSAGE(help.standardOutput.starts_with("conjure_editor_cli [options]"), help.standardOutput);
    }

    TEST_CASE("editor_process - a bad flag exits 3 with the usage and a missing project exits 2 [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const core::process_result badFlag = run_editor({"--headless", "--out", "x.ndjson"});
        CHECK(badFlag.exitCode == static_cast<int>(engine::exit_code::BAD_ARGUMENTS));
        CHECK(badFlag.standardError.find("--exec") != std::string::npos);
        const core::process_result missingProject = run_editor({
          "--headless", "--project", (
            directory.path() / "nowhere"
          ).generic_string(), "--ai-port", "0", "--exec", "none.json",
        });
        // 04_editor.md 3.1, 3.11: a startup or project failure is 2 (engine::exit_code has no value of its own
        // for it; INIT_FAILURE is 1, which the editor uses for a failed command).
        CHECK_MESSAGE(missingProject.exitCode == 2, missingProject.standardError);
        CHECK(missingProject.standardError.find("PROJECT_NOT_FOUND") != std::string::npos);
        const core::process_result help = run_editor({"--help"});
        CHECK(help.exitCode == 0);
        CHECK(help.standardOutput.find("--ai-port") != std::string::npos);
    }

    TEST_CASE("regression - F079 editor_process bad arguments exit 3 and project settings that do not validate exit 2 "
      "[process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        constexpr int BAD_ARGUMENTS_EXIT = static_cast<int>(engine::exit_code::BAD_ARGUMENTS);
        const std::string helpHint = help_hint();
        // Every run names a command file that does not exist: startup fails before it is read, and a regression
        // that let startup pass ends at the unreadable file instead of looping frames until the timeout.
        SUBCASE("an option neither the editor nor the engine knows") {
            const core::process_result result = run_editor({
              "--headless", "--bogus-flag", "--ai-port", "0", "--exec", "x.json",
            });
            CHECK_MESSAGE(result.exitCode == BAD_ARGUMENTS_EXIT, result.standardError);
            CHECK(result.standardError.find("--bogus-flag") != std::string::npos);
            CHECK(result.standardError.find(helpHint) != std::string::npos);
        }
        SUBCASE("an unknown option is named before a missing project is noticed") {
            const core::process_result result = run_editor({
              "--headless", "--project", path_argument(directory.path() / "nowhere"), "--bogus-flag", "--ai-port", "0",
              "--exec", "x.json",
            });
            CHECK_MESSAGE(result.exitCode == BAD_ARGUMENTS_EXIT, result.standardError);
            CHECK(result.standardError.find("--bogus-flag") != std::string::npos);
            CHECK(result.standardError.find("PROJECT_NOT_FOUND") == std::string::npos);
        }
        SUBCASE("an engine flag value that does not parse") {
            const core::process_result result = run_editor({
              "--headless", "--frames", "abc", "--ai-port", "0", "--exec", "x.json",
            });
            CHECK_MESSAGE(result.exitCode == BAD_ARGUMENTS_EXIT, result.standardError);
            CHECK(result.standardError.find("--frames") != std::string::npos);
        }
        SUBCASE("an engine flag that makes the merged configuration invalid") {
            // Above core::jobs::MAX_WORKER_COUNT; the project alone validates.
            const core::process_result result = run_editor({
              "--headless", "--project", path_argument(project), "--jobs", "100000", "--ai-port", "0", "--exec",
              "x.json",
            });
            CHECK_MESSAGE(result.exitCode == BAD_ARGUMENTS_EXIT, result.standardError);
            CHECK(result.standardError.find("INVALID_CONFIG") != std::string::npos);
            CHECK(result.standardError.find(helpHint) != std::string::npos);
        }
        SUBCASE("project settings that do not validate are the project's fault") {
            // A frame delta cap below the fixed step fails validate() with or without any flag.
            write_text(
              project / "project.cnjr",
              "{\n  \"schema_version\": 1,\n  \"name\": \"process_test\",\n  \"assets_root\": \"assets\",\n"
              "  \"time\": { \"fixed_hz\": 60, \"max_frame_delta_seconds\": 0.001 }\n}\n"
            );
            const core::process_result result = run_editor({
              "--headless", "--project", path_argument(project), "--ai-port", "0", "--exec", "x.json",
            });
            CHECK_MESSAGE(result.exitCode == 2, result.standardError);
            CHECK(result.standardError.find("INVALID_CONFIG") != std::string::npos);
            CHECK(result.standardError.find("maxFrameDeltaSeconds") != std::string::npos);
            CHECK(result.standardError.find(helpHint) == std::string::npos);
        }
    }

    TEST_CASE("regression - F037 editor_process a project path outside the active code page opens [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        // Latin-1 (ü), Greek (λ) and CJK (日本) characters: no single legacy code page holds them all.
        const std::filesystem::path project =
          directory.path() / std::filesystem::path(std::u8string_view(u8"projekt_ü_λ_日本"));
        write_project(project);
        const std::filesystem::path commands = directory.path() / "commands.json";
        write_text(
          commands,
          R"([{"cmd":"scene.new","args":{"name":"s","path":"scenes/utf8"}},{"cmd":"scene.save"}])"
        );
        const core::process_result result = run_editor({
          "--headless", "--project", path_argument(project), "--trust-project", "--exec", path_argument(commands),
          "--ai-port", "0", "--log-level", "warn",
        });
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        CHECK(result.standardError.find("PROJECT_NOT_FOUND") == std::string::npos);
        CHECK(std::filesystem::is_regular_file(project / "assets" / "scenes" / "utf8.scene.json"));
    }

    TEST_CASE("regression - code sweep F190 editor_process a project in a folder past MAX_PATH opens and saves "
      "[process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        const testing::temp_directory directory = {};
        const std::filesystem::path project = directory.deep();
        write_project(project);
        const std::filesystem::path commands = directory.path() / "commands.json";
        write_text(
          commands,
          R"([{"cmd":"scene.new","args":{"name":"s","path":"scenes/deep"}},{"cmd":"scene.save"}])"
        );
        const core::process_result result = run_editor({
          "--headless", "--project", path_argument(project), "--trust-project", "--exec", path_argument(commands),
          "--ai-port", "0", "--log-level", "warn",
        });
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        // The prefix may be written with either slash, and doubled in JSON: '?' stands in each of them, and in no path.
        CHECK(result.standardOutput.find('?') == std::string::npos);
        CHECK(result.standardError.find('?') == std::string::npos);
        const std::filesystem::path scene = project / "assets" / "scenes" / "deep.scene.json";
        CHECK(std::filesystem::is_regular_file(testing::extended_length_path(scene)));
    }

    TEST_CASE("regression - F083 editor_process a bare --exec writes only protocol lines to stdout [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        const std::filesystem::path commands = directory.path() / "state.json";
        write_text(commands, R"([{"cmd":"editor.state"},{"cmd":"scene.new","args":{"name":"s"}}])");
        // No --log-level: the engine's INFO lines are produced and must all reach standard error.
        const core::process_result result = run_editor({
          "--headless", "--project", path_argument(project), "--trust-project", "--exec", path_argument(commands),
          "--ai-port", "0",
        });
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        CHECK(result.standardOutput.find("\"ok\":true") != std::string::npos);
        const std::string stray = non_protocol_lines(result.standardOutput);
        CHECK_MESSAGE(stray.empty(), stray);
        CHECK(result.standardError.find("[INFO ]") != std::string::npos);
    }

    TEST_CASE("regression - F158 editor_process a headless --ai-stdio session exits 0 once stdin ends [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        // The child's standard input is the null device, so the input ends at once. Before the fix the editor
        // kept running until the timeout killed it.
        const core::process_result result = run_editor(
          {"--headless", "--project", path_argument(project), "--trust-project", "--ai-stdio"},
          120.0
        );
        CHECK_FALSE(result.timedOut);
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        const std::string stray = non_protocol_lines(result.standardOutput);
        CHECK_MESSAGE(stray.empty(), stray);
        CHECK(result.standardError.find("standard input closed") != std::string::npos);
    }

    TEST_CASE(
      "regression - code sweep F659 editor_process an unusable --exec file exits 3 before the engine starts [process]"
    ) {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        constexpr int BAD_ARGUMENTS_EXIT = static_cast<int>(engine::exit_code::BAD_ARGUMENTS);
        // No --log-level: a started engine would announce itself on standard error, and it leaves its asset cache
        // under .conjure/ in the project.
        constexpr std::string_view ENGINE_RUNNING = " running (";
        SUBCASE("a file that does not exist") {
            const core::process_result result = run_editor({
              "--headless", "--project", path_argument(project), "--ai-port", "0", "--exec",
              path_argument(directory.path() / "nope.json"),
            });
            CHECK_MESSAGE(result.exitCode == BAD_ARGUMENTS_EXIT, result.standardError);
            CHECK(result.standardError.find("--exec: cannot read") != std::string::npos);
            CHECK(result.standardError.find("nope.json") != std::string::npos);
            CHECK(result.standardError.find(help_hint()) != std::string::npos);
            CHECK(result.standardError.find(ENGINE_RUNNING) == std::string::npos);
            CHECK(result.standardOutput.empty());
            CHECK_FALSE(std::filesystem::exists(project / ".conjure"));
        }
        SUBCASE("a file that does not parse") {
            const std::filesystem::path commands = directory.path() / "broken.json";
            write_text(commands, "[{\"cmd\":\"editor.state\"},");
            const core::process_result result = run_editor({
              "--headless", "--project", path_argument(project), "--ai-port", "0", "--exec", path_argument(commands),
            });
            CHECK_MESSAGE(result.exitCode == BAD_ARGUMENTS_EXIT, result.standardError);
            CHECK(result.standardError.find("--exec: cannot parse") != std::string::npos);
            CHECK(result.standardError.find("broken.json") != std::string::npos);
            CHECK(result.standardError.find(ENGINE_RUNNING) == std::string::npos);
            CHECK(result.standardOutput.empty());
            CHECK_FALSE(std::filesystem::exists(project / ".conjure"));
        }
        SUBCASE("a file that parses starts the engine, which is what the two checks above look for") {
            const std::filesystem::path commands = directory.path() / "state.json";
            write_text(commands, R"([{"cmd":"editor.state"}])");
            const core::process_result result = run_editor({
              "--headless", "--project", path_argument(project), "--trust-project", "--ai-port", "0", "--exec",
              path_argument(commands),
            });
            CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
            CHECK(result.standardError.find(ENGINE_RUNNING) != std::string::npos);
            CHECK(std::filesystem::is_directory(project / ".conjure"));
        }
    }

    TEST_CASE(
      "regression - code sweep F659 editor_process a broken startup scene is the first output line and the run "
      "still exits 0 [process]"
    ) {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        write_text(
          project / "project.cnjr",
          "{\n  \"schema_version\": 1,\n  \"name\": \"process_test\",\n  \"assets_root\": \"assets\",\n"
          "  \"startup_scene\": \"scenes/main.scene.json\"\n}\n"
        );
        std::error_code ignored = {};
        std::filesystem::create_directories(project / "assets" / "scenes", ignored);
        // A scene file that does not parse: the import fails and the editor starts over an empty world.
        write_text(project / "assets" / "scenes" / "main.scene.json", "{\"version\": 1, \"entities\": [");
        const std::filesystem::path commands = directory.path() / "state.json";
        write_text(commands, R"([{"cmd":"editor.state"},{"cmd":"scene.new","args":{"name":"fresh"}}])");
        const core::process_result result = run_editor({
          "--headless", "--project", path_argument(project), "--trust-project", "--exec", path_argument(commands),
          "--ai-port", "0", "--log-level", "warn",
        });
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        const std::vector<std::string> lines = editor_test::non_empty_lines(result.standardOutput);
        REQUIRE(lines.size() >= 3);
        const core::result<protocol_event> warning = parse_event(lines.front());
        REQUIRE_MESSAGE(warning.has_value(), lines.front());
        CHECK(warning.value().name == "warning");
        CHECK(warning.value().data.root()["code"].as_string() == "STARTUP_SCENE_FAILED");
        CHECK(warning.value().data.root()["message"].as_string().find("scenes/main.scene.json") != std::string::npos);
        usize okResponses = 0;
        for (const std::string &line : lines) {
            const core::result<protocol_response> response = parse_response(line);
            if (response.has_value() && response.value().ok) {
                ++okResponses;
            }
        }
        CHECK(okResponses == 2);
        const std::string stray = non_protocol_lines(result.standardOutput);
        CHECK_MESSAGE(stray.empty(), stray);
    }

    TEST_CASE("editor_process - a failing command file exits 1 and names the failing index [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        const std::filesystem::path commands = directory.path() / "failing.json";
        {
            std::ofstream stream(commands, std::ios::binary | std::ios::trunc);
            stream << R"([{"cmd":"scene.new","args":{"name":"s"}},{"cmd":"entity.destroy","args":{"entity":"Nobody"}},)"
            R"({"cmd":"entity.create","args":{"name":"never"}}])";
        }
        const core::process_result result = run_editor({
          "--headless", "--project", project.generic_string(), "--trust-project", "--exec", commands.generic_string(),
          "--ai-port", "0", "--log-level", "warn",
        });
        CHECK(result.exitCode == 1);
        CHECK(result.standardOutput.find("ENTITY_NOT_FOUND") != std::string::npos);
        CHECK(result.standardOutput.find("\"never\"") == std::string::npos);
        const core::process_result keepGoing = run_editor({
          "--headless", "--project", project.generic_string(), "--trust-project", "--exec", commands.generic_string(),
          "--ai-port", "0", "--keep-going", "--log-level", "warn",
        });
        CHECK(keepGoing.exitCode == 1);
        CHECK(keepGoing.standardOutput.find("\"id\":2,\"ok\":true") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F187 editor_process --export with a relative directory exports into the "
      "working directory [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        const std::filesystem::path workingDirectory = directory.path() / "started_here";
        // Without scripting: a project that enables it gets its managed code published (follow-up FU-PDB), which
        // runs dotnet, and this case is about where the export lands.
        editor_test::write_project(project, "process_test", R"("scripting": {"enabled": false})");
        std::filesystem::create_directories(workingDirectory);
        // project.export reads a relative directory against the project root; a path typed on a command line is
        // relative to where the command was typed, and --export must keep meaning that.
        const core::process_result result = run_editor(
          {
            "--headless", "--project", path_argument(project), "--trust-project", "--export", "exported",
            "--ai-port", "0", "--log-level", "warn",
          },
          600.0,
          workingDirectory
        );
        CHECK_FALSE(result.timedOut);
        CHECK_MESSAGE(result.exitCode == 0, result.standardOutput << result.standardError);
        CHECK(std::filesystem::is_regular_file(workingDirectory / "exported" / "project.json"));
        CHECK_FALSE(std::filesystem::exists(project / "exported"));
    }

    TEST_CASE("regression - code sweep F187 editor_process a headless run does not open a project nobody answered "
      "for and exits 2 [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "downloaded";
        write_project(project);
        const std::filesystem::path commands = directory.path() / "state.json";
        write_text(commands, R"([{"cmd":"editor.state"}])");
        // No --log-level: a started engine would announce itself on standard error, and it leaves its asset cache
        // under .conjure/ in the project.
        constexpr std::string_view ENGINE_RUNNING = " running (";
        std::vector<std::string> arguments = {"--headless", "--project", path_argument(project), "--ai-port", "0"};
        SUBCASE("--exec") {
            arguments.emplace_back("--exec");
            arguments.push_back(path_argument(commands));
        }
        SUBCASE("--export") {
            arguments.emplace_back("--export");
            arguments.push_back(path_argument(directory.path() / "exported"));
        }
        SUBCASE("a server on standard input and output") {
            arguments.emplace_back("--ai-stdio");
        }
        const core::process_result result = run_editor(arguments, 120.0);
        CHECK_FALSE(result.timedOut);
        // 04_editor.md 3.11: a startup or project failure is 2, not the 3 of a bad argument.
        CHECK_MESSAGE(result.exitCode == 2, result.standardOutput << result.standardError);
        CHECK(result.standardError.find("PROJECT_NOT_TRUSTED") != std::string::npos);
        CHECK(result.standardError.find("--trust-project") != std::string::npos);
        CHECK(result.standardError.find(help_hint()) == std::string::npos);
        CHECK(result.standardError.find(ENGINE_RUNNING) == std::string::npos);
        CHECK(result.standardOutput.empty());
        CHECK_FALSE(std::filesystem::exists(project / ".conjure"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "exported"));
    }

    TEST_CASE("regression - code sweep F187 editor_process project.trust is remembered in the trust store for later "
      "runs and project.revoke_trust ends that [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        if (!editor_test::owner_only_files_available(directory.path())) {
            return;
        }
        const std::filesystem::path project = directory.path() / "project";
        write_project(project);
        const std::string store = path_argument(directory.path() / "state" / "trusted_projects.json");
        const std::string projectArgument = path_argument(project);
        const std::filesystem::path state = directory.path() / "state.json";
        write_text(state, R"([{"cmd":"project.trust_state"}])");
        const std::vector<std::string> open = {
            "--headless", "--project", projectArgument, "--exec", path_argument(state), "--ai-port", "0",
            "--log-level", "warn", std::string(TRUST_STORE_FLAG), store,
        };

        // Not answered yet: the store does not even exist.
        CHECK(run_editor(open).exitCode == 2);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "state"));

        // A run without a project gives the answer: the explicit command, never the opening itself.
        const std::filesystem::path trust = directory.path() / "trust.json";
        write_text(trust, std::format(R"([{{"cmd":"project.trust","args":{{"path":"{}"}}}}])", projectArgument));
        const core::process_result trusted = run_editor({
          "--headless", "--exec", path_argument(trust), "--ai-port", "0", "--log-level", "warn",
          std::string(TRUST_STORE_FLAG), store,
        });
        CHECK_MESSAGE(trusted.exitCode == 0, trusted.standardOutput << trusted.standardError);
        CHECK(trusted.standardOutput.find("\"state\":\"remembered\"") != std::string::npos);
        const std::filesystem::path storeFile = directory.path() / "state" / "trusted_projects.json";
        REQUIRE(std::filesystem::is_regular_file(storeFile));
        const core::result<bool> ownerOnly = core::vfs::is_private_file(storeFile);
        CONJURE_REQUIRE_OK(ownerOnly);
        CHECK(ownerOnly.value());
        // The answer lies outside the project: nothing was written into its folder.
        CHECK_FALSE(std::filesystem::exists(project / ".conjure"));

        // The same command line that was refused now opens the project and reports the remembered answer.
        const core::process_result opened = run_editor(open);
        CHECK_MESSAGE(opened.exitCode == 0, opened.standardOutput << opened.standardError);
        CHECK(opened.standardOutput.find("\"state\":\"remembered\"") != std::string::npos);

        const std::filesystem::path revoke = directory.path() / "revoke.json";
        write_text(
          revoke,
          std::format(R"([{{"cmd":"project.revoke_trust","args":{{"path":"{}"}}}}])", projectArgument)
        );
        const core::process_result revoked = run_editor({
          "--headless", "--exec", path_argument(revoke), "--ai-port", "0", "--log-level", "warn",
          std::string(TRUST_STORE_FLAG), store,
        });
        CHECK_MESSAGE(revoked.exitCode == 0, revoked.standardOutput << revoked.standardError);
        CHECK(revoked.standardOutput.find("\"revoked\":true") != std::string::npos);
        const core::process_result refused = run_editor(open);
        CHECK_MESSAGE(refused.exitCode == 2, refused.standardOutput << refused.standardError);
        CHECK(refused.standardError.find("PROJECT_NOT_TRUSTED") != std::string::npos);
    }

    TEST_CASE("regression - #101 editor_process an installed editor whose player/ lacks the runtime refuses the "
      "export before writing, unless the export names a distribution directory or copies no runtime [process]") {
        const std::string executable = CONJURE_EDITOR_EXECUTABLE;
        REQUIRE_MESSAGE(!executable.empty(), "the conjure_editor executable path was not configured");
        testing::temp_directory directory = {};
        const std::filesystem::path installed = directory.path() / "installed";
        const std::string installedEditor = path_argument(copy_editor(installed));
        const std::string runtimeName = engine::export_pipeline::runtime_executable_name();
        write_player(installed / "player");
        REQUIRE(std::filesystem::remove(installed / "player" / runtimeName));
        const std::filesystem::path complete = directory.path() / "complete_player";
        write_player(complete);
        const std::filesystem::path project = directory.path() / "project";
        // Without scripting: a project that enables it gets its managed code published, which runs dotnet, and this
        // case is about the player the export takes.
        editor_test::write_project(project, "process_test", R"("scripting": {"enabled": false})");
        const std::vector<std::string> opened = {
          "--headless", "--project", path_argument(project), "--trust-project", "--ai-port", "0", "--log-level", "warn",
        };

        // The default player/ is incomplete: the export fails before anything is cooked and names the missing file.
        const std::filesystem::path refusedDirectory = directory.path() / "refused";
        std::vector<std::string> refuse = opened;
        refuse.insert(refuse.end(), {"--export", path_argument(refusedDirectory)});
        const core::process_result refused = run_editor_at(installedEditor, refuse);
        CHECK_FALSE(refused.timedOut);
        CHECK_MESSAGE(refused.exitCode != 0, refused.standardOutput << refused.standardError);
        CHECK_MESSAGE(
          refused.standardError.find("has no " + runtimeName) != std::string::npos,
          refused.standardOutput << refused.standardError
        );
        CHECK_FALSE(std::filesystem::exists(refusedDirectory / "project.json"));
        CHECK_FALSE(std::filesystem::exists(refusedDirectory / runtimeName));
        const std::string program = CONJURE_PLATFORM_WINDOWS ? "process_test.exe" : "process_test";
        CHECK_FALSE(std::filesystem::exists(refusedDirectory / program));

        // A named distribution directory is taken instead of player/, and the game gets its runtime.
        const std::filesystem::path namedDirectory = directory.path() / "named";
        std::vector<std::string> named = opened;
        named.insert(
          named.end(),
          {"--export", path_argument(namedDirectory), "--distribution", path_argument(complete), "--no-check-startup"}
        );
        const core::process_result fromNamed = run_editor_at(installedEditor, named);
        CHECK_FALSE(fromNamed.timedOut);
        CHECK_MESSAGE(fromNamed.exitCode == 0, fromNamed.standardOutput << fromNamed.standardError);
        CHECK(std::filesystem::is_regular_file(namedDirectory / "project.json"));
        CHECK(std::filesystem::is_regular_file(namedDirectory / program));

        // copyRuntime false never looks at player/: the game is exported without a runtime.
        const std::filesystem::path bareDirectory = directory.path() / "bare";
        const std::filesystem::path commands = directory.path() / "export_without_runtime.json";
        write_text(
          commands,
          std::format(
            R"([{{"cmd":"project.export","args":{{"directory":"{}","copyRuntime":false}}}}])",
            path_argument(bareDirectory)
          )
        );
        std::vector<std::string> bare = opened;
        bare.insert(bare.end(), {"--exec", path_argument(commands)});
        const core::process_result withoutRuntime = run_editor_at(installedEditor, bare);
        CHECK_FALSE(withoutRuntime.timedOut);
        CHECK_MESSAGE(withoutRuntime.exitCode == 0, withoutRuntime.standardOutput << withoutRuntime.standardError);
        CHECK(std::filesystem::is_regular_file(bareDirectory / "project.json"));
        CHECK_FALSE(std::filesystem::exists(bareDirectory / runtimeName));
        CHECK_FALSE(std::filesystem::exists(bareDirectory / program));
    }
}
