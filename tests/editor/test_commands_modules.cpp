#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/export_log.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_types.h"

// The two commands start the cmake that the PATH of this process names.
#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if !CONJURE_PLATFORM_WINDOWS
extern char **environ;
#endif

// The C++ add-ons of a game (docs/design/04_editor.md 4.4): module.build and the step of project.export that builds
// them, which start cmake and keep out of each other's way. The other module commands are in
// test_editor_module_consumer.cpp, and the export's own rules for add-ons in tests/engine/test_export.cpp.

using namespace conjure;
using namespace conjure::editor;

namespace {
    using native_text = std::filesystem::path::string_type;

    constexpr std::string_view ADDON_MANIFEST =
      R"({"schema": 1, "name": "native_game", "version": "1.0.0", "engine": "*", "binary": "native_game"})";

    // What the refusal and the warning say about it, whatever the words around it are.
    constexpr std::string_view ADDON_NAME = "native_game";

    /// <summary>
    /// The PATH of this process, only for putting it back.
    /// </summary>
    [[nodiscard]] native_text search_path() {
#if CONJURE_PLATFORM_WINDOWS
        const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
        native_text text(size, L'\0');
        text.resize(GetEnvironmentVariableW(L"PATH", text.data(), size));
        return text;
#else
        constexpr std::string_view NAME = "PATH=";
        for (char **entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
            const std::string_view text(*entry);
            if (text.starts_with(NAME)) {
                return native_text(text.substr(NAME.size()));
            }
        }
        return {};
#endif
    }

    [[nodiscard]] bool set_search_path(const native_text &text) {
#if CONJURE_PLATFORM_WINDOWS
        return SetEnvironmentVariableW(L"PATH", text.c_str()) != FALSE;
#else
        return ::setenv("PATH", text.c_str(), 1) == 0;
#endif
    }

    /// <summary>
    /// The "cmake" of this process until destroyed: a copy of 'program', or none at all. Made before the editor of a
    /// case, whose threads then never see the PATH change.
    /// </summary>
    class fake_cmake {
        private:
            testing::temp_directory mTools = {};
            native_text mPrevious = search_path();

        public:
            fake_cmake() :
                fake_cmake(true) {}

            explicit fake_cmake(
              bool exists,
              const std::filesystem::path &program = std::filesystem::path(CONJURE_EDITOR_TEST_PROCESS_CHILD)
            ) {
                native_text path = mTools.path().native();
                if (exists) {
                    CONJURE_REQUIRE_OK(testing::replaying_copy(mTools, program, "cmake", ""));
#if CONJURE_PLATFORM_WINDOWS
                    path += L";" + mPrevious;
#else
                    path += ":" + mPrevious;
#endif
                }
                REQUIRE(set_search_path(path));
            }

            ~fake_cmake() {
                CHECK(set_search_path(mPrevious));
            }

            fake_cmake(const fake_cmake &) = delete;
            fake_cmake &operator=(const fake_cmake &) = delete;

        public:
            /// <summary>
            /// What a copy of conjure_process_child does from now on, in the words of
            /// tests/core/system/process_child.cpp. It is started as plain "cmake", so it looks for them in its working
            /// directory, which is the project's folder.
            /// </summary>
            static void does(const editor_test::headless_editor &editor, std::string_view what) {
                editor_test::write_file_with_folders(editor.project_directory() / "cmake.replay", what);
            }
    };

    /// <summary>
    /// Simulate starting the editor outside a Developer Command Prompt. Save INCLUDE only for
    /// restoration. Both changes happen while the editor and its threads are absent.
    /// </summary>
    class missing_include final {
        private:
            std::optional<std::string> mBefore = {};

        public:
            missing_include() {
#if CONJURE_PLATFORM_WINDOWS
                char *saved = nullptr;
                usize size = 0;
                REQUIRE(_dupenv_s(&saved, &size, "INCLUDE") == 0);
                if (saved != nullptr) {
                    mBefore = saved;
                    std::free(saved);
                }
                REQUIRE(_putenv_s("INCLUDE", "") == 0);
#else
                constexpr std::string_view NAME = "INCLUDE=";
                for (char **entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
                    const std::string_view text(*entry);
                    if (text.starts_with(NAME)) {
                        mBefore.emplace(text.substr(NAME.size()));
                        break;
                    }
                }
                REQUIRE(::unsetenv("INCLUDE") == 0);
#endif
            }

            ~missing_include() {
                if (mBefore) {
#if CONJURE_PLATFORM_WINDOWS
                    CHECK(_putenv_s("INCLUDE", mBefore->c_str()) == 0);
#else
                    CHECK(::setenv("INCLUDE", mBefore->c_str(), 1) == 0);
#endif
                }
            }

            missing_include(const missing_include &) = delete;
            missing_include &operator=(const missing_include &) = delete;
    };

    /// <summary>
    /// An editor on a project without scripts.
    /// </summary>
    [[nodiscard]] editor_test::headless_editor_options plain_game() {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"enabled": false})";
        return options;
    }

    /// <summary>
    /// The Distribution build of the add-on, relative to the project's folder.
    /// </summary>
    [[nodiscard]] std::filesystem::path addon_binary() {
        const auto manifest = modules::parse_module_manifest(ADDON_MANIFEST, {});
        CONJURE_REQUIRE_OK(manifest);
        return modules::module_binary_path(
          manifest.value(),
          {},
          modules::host_binary_triplet(modules::build_config::DISTRIBUTION)
        );
    }

    /// <summary>
    /// Gives the open project a C++ add-on in its folder, with sources and a Distribution build but no CMake build.
    /// Load the manifest as on project open, without trying to load the fixture's stand-in binary.
    /// </summary>
    void add_addon(editor_test::headless_editor &editor) {
        const std::filesystem::path root = editor.project_directory();
        editor_test::write_file_with_folders(
          root / "module.json", R"({"schema": 1, "name": "native_game", "version": "1.0.0", "engine": "*"})"
        );
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().modules());
        const auto added = manager.add_manifest(root / "module.json");
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        editor_test::write_file_with_folders(root / "module.json", ADDON_MANIFEST);
        editor_test::write_file_with_folders(root / "CMakeLists.txt", "# the add-on's own\n");
        editor_test::write_file_with_folders(root / addon_binary(), "of the last build");
    }

    /// <summary>
    /// add_addon() and what CMake leaves in the folder it was set up in.
    /// </summary>
    void add_configured_addon(editor_test::headless_editor &editor) {
        add_addon(editor);
        editor_test::write_file_with_folders(
          editor.project_directory() / "build" / "CMakeCache.txt",
          "CMAKE_GENERATOR:INTERNAL=Ninja Multi-Config\n"
        );
    }

    /// <summary>
    /// Writes the file of the open project anew, as a person does beside the editor. An empty 'preset' names none.
    /// </summary>
    void name_preset_on_disk(editor_test::headless_editor &editor, std::string_view preset) {
        const engine::project &project = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        const auto read = core::json::document::parse(editor_test::read_text_file(project.file_path()));
        CONJURE_REQUIRE_OK(read);
        core::json::document text = read.value();
        core::json::document extensions = core::json::document::object();
        if (!preset.empty()) {
            extensions.set("build", preset);
        }
        text.set("extensions", extensions);
        editor_test::write_file_with_folders(project.file_path(), text.to_string());
    }

    /// <summary>
    /// project.export arguments for the content, the add-ons, and the project files.
    /// </summary>
    [[nodiscard]] core::json::document export_args(const std::filesystem::path &directory) {
        return core::json::object({{"directory", directory.generic_string()}, {"copyRuntime", false}});
    }

    /// <summary>
    /// module.build arguments that leave the editor's own copy of the add-on alone.
    /// </summary>
    [[nodiscard]] core::json::document build_args() {
        return core::json::object({{"reload", false}});
    }

    [[nodiscard]] std::filesystem::path log_file(const editor_test::headless_editor &editor) {
        return editor.project_directory() / ".conjure" / "logs" / "export.log";
    }

    /// <summary>
    /// How many lines of 'text' end with 'words'.
    /// </summary>
    [[nodiscard]] usize count_lines(std::string_view text, std::string_view words) {
        const std::vector<std::string> lines = editor_test::non_empty_lines(text);
        return static_cast<usize>(std::ranges::count_if(lines, [words](const std::string &line) {
            return line.ends_with(words);
        }));
    }

    /// <summary>
    /// Pumps the editor until its export works on 'step'. Fails the case at once when the export ends without it.
    /// </summary>
    void pump_to_step(editor_test::headless_editor &editor, std::string_view step) {
        REQUIRE(editor_test::pump_until(editor, [&editor, step]() {
            const editor_context &context = editor.context();
            return context.last_export_status().step == step || context.export_cancel_flag() == nullptr;
        }));
        REQUIRE(editor.context().last_export_status().step == step);
    }

    /// <summary>
    /// The steps that the client was told of its export, in order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> export_steps(const editor_test::parked_client &client) {
        std::vector<std::string> steps = {};
        for (const protocol_event &event : client.events()) {
            if (event.name == to_string(editor_event::PROGRESS)
              && event.data.root()["operation"].as_string("") == "project.export") {
                steps.emplace_back(event.data.root()["message"].as_string(""));
            }
        }
        return steps;
    }
}

TEST_SUITE("editor/commands_modules") {
    TEST_CASE("module.build - a missing Ninja build environment explains how to start the editor") {
        const missing_include noTools = {};
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        add_configured_addon(editor);
        bool msbuild = false;
        SUBCASE("Ninja uses the inherited environment") {}
        SUBCASE("Visual Studio sets its own compiler paths") {
            msbuild = true;
        }
        fake_cmake::does(editor, std::format(
          "echo-exit 7 game.cpp(1): fatal error C1083: Cannot open include file: 'string'{}\n",
          msbuild ? " [game.vcxproj]" : ""
        ));
        const auto answer = editor.send("module.build", build_args());
        CHECK(answer.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(answer.errorDetails.root()["exitCode"].as_i64() == 7);
        CHECK(answer.errorDetails.root()["diagnostics"][0]["code"].as_string() == "C1083");
        CHECK((answer.errorMessage.find("Developer Command Prompt") != std::string::npos) == !msbuild);
        CHECK((answer.errorMessage.find("Visual Studio generator") != std::string::npos) == !msbuild);
    }

    TEST_CASE("module.build - is BUSY until a running export has copied the C++ add-ons, and works after that") {
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, "exit 0\n");
        core::json::document args = export_args(editor.project_directory() / "exported");
        SUBCASE("the export builds them") {}
        SUBCASE("the export copies the last build") {
            args.set("buildNativeModule", false);
        }
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", args).has_value());
        CHECK(editor.context().last_export_status().step == "build_game_module");
        CHECK(editor.fail("module.build", build_args()) == protocol_error_code::BUSY);
        pump_to_step(editor, "export_modules");
        CHECK(editor.fail("module.build", build_args()) == protocol_error_code::BUSY);
        pump_to_step(editor, "copy_runtime");
        // The rest of the export needs the add-ons no more.
        const core::json::document built = editor.ok("module.build", build_args());
        CHECK(built.root()["succeeded"].as_bool());
        CHECK(client.wait().ok);
    }

    TEST_CASE("project.export - is refused while module.build runs, writes nothing, and works after that") {
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, "wait-for release.txt\n");
        const std::filesystem::path output = editor.project_directory() / "exported";
        core::json::document args = export_args(output);
        SUBCASE("an export that builds the add-ons") {}
        SUBCASE("an export that copies the last build") {
            args.set("buildNativeModule", false);
        }
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("module.build", build_args()).has_value());
        editor.pump(1);
        editor_test::parked_client exporter(editor);
        const std::optional<protocol_response> refused = exporter.dispatch("project.export", args);
        REQUIRE(refused.has_value());
        CHECK(refused->errorCode == protocol_error_code::IO_ERROR);
        CHECK_FALSE(std::filesystem::exists(output));
        CHECK_FALSE(std::filesystem::exists(log_file(editor)));
        CHECK(editor.context().last_export_status().number == 0);
        CHECK(editor.context().export_cancel_flag() == nullptr);
        // Two builds at once would spoil each other's files too.
        CHECK(editor.fail("module.build", build_args()) == protocol_error_code::BUSY);
        CHECK_FALSE(client.reply().has_value());
        editor_test::write_file_with_folders(editor.project_directory() / "release.txt", "");
        CHECK(client.wait().ok);
        (void) editor.ok("project.export", args);
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
    }

    TEST_CASE("project.export - builds the C++ add-on unless it is told not to, and then warns that it did not") {
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, "copy module.json cmake_ran.txt\n");
        const std::filesystem::path root = editor.project_directory();
        core::json::document args = export_args(root / "exported");
        bool builds = true;
        SUBCASE("without a word about it") {}
        SUBCASE("told to") {
            args.set("buildNativeModule", true);
        }
        SUBCASE("told not to") {
            args.set("buildNativeModule", false);
            builds = false;
        }
        const core::json::document result = editor.ok("project.export", args);
        CHECK(std::filesystem::exists(root / "cmake_ran.txt") == builds);
        const export_status &status = editor.context().last_export_status();
        CHECK(status.buildsModule == builds);
        const std::string log = editor_test::read_text_file(log_file(editor));
        CAPTURE(log);
        // Its line at the step's start, and the answer at the start of the file.
        const std::string title(export_step_title("build_game_module"));
        CHECK(count_lines(log, "] " + title) == (builds ? 1 : 0));
        CHECK(log.find(std::format("\n{}: {}\n", title, builds ? "yes" : "no")) != std::string::npos);
        CHECK(result.root()["warnings"].size() == (builds ? 0 : 1));
        REQUIRE(status.warnings.size() == (builds ? 0 : 1));
        for (const export_warning &warning : status.warnings) {
            CHECK(warning.step == "export_modules");
            CHECK(warning.text.find(ADDON_NAME) != std::string::npos);
            CHECK(count_lines(log, warning.text) == 1);
        }
    }

    TEST_CASE("project.export - a C++ add-on whose build is not set up is refused by name, and nothing changes") {
        // CMake is never asked: there is none.
        const fake_cmake none(false);
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.export", export_args(root / "first"));
        (void) editor.ok("project.export", export_args(root / "second"));
        const std::filesystem::path earlier = root / ".conjure" / "logs" / "export_previous.log";
        const std::string first = editor_test::read_text_file(earlier);
        const std::string second = editor_test::read_text_file(log_file(editor));
        add_addon(editor);
        core::json::document args = export_args(root / "first");
        args.set("overwrite", true);
        const protocol_response refused = editor.send("project.export", args);
        CHECK(refused.errorCode == protocol_error_code::IO_ERROR);
        CHECK(refused.errorMessage.find(ADDON_NAME) != std::string::npos);
        CHECK(editor_test::read_text_file(earlier) == first);
        CHECK(editor_test::read_text_file(log_file(editor)) == second);
        CHECK(std::filesystem::is_regular_file(root / "first" / "project.json"));
        CHECK(editor_test::read_text_file(root / addon_binary()) == "of the last build");
        // A client that takes the last build as it is gets its export.
        args.set("buildNativeModule", false);
        (void) editor.ok("project.export", args);
    }

    TEST_CASE("module.build and project.export - follow the build preset that the project file names now") {
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        // No CMake build of its own, so without a preset there is nothing to run.
        add_addon(editor);
        const std::filesystem::path binary = editor.project_directory() / addon_binary();
        fake_cmake::does(editor, std::format("copy module.json {}\n", addon_binary().generic_string()));
        const std::filesystem::path output = editor.project_directory() / "exported";
        CHECK(editor.fail("module.build", build_args()) == protocol_error_code::NOT_AVAILABLE);
        CHECK(editor.fail("project.export", export_args(output)) == protocol_error_code::IO_ERROR);

        name_preset_on_disk(editor, "everything");
        CHECK(editor.ok("module.build", build_args()).root()["succeeded"].as_bool());
        CHECK(editor_test::read_text_file(binary) == ADDON_MANIFEST);
        editor_test::write_file_with_folders(binary, "of the last build");
        (void) editor.ok("project.export", export_args(output));
        CHECK(editor.context().last_export_status().buildsModule);
        CHECK(editor_test::read_text_file(binary) == ADDON_MANIFEST);

        name_preset_on_disk(editor, "");
        CHECK(editor.fail("module.build", build_args()) == protocol_error_code::NOT_AVAILABLE);
        core::json::document args = export_args(output);
        args.set("overwrite", true);
        CHECK(editor.fail("project.export", args) == protocol_error_code::IO_ERROR);
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
    }

    TEST_CASE("module.build and project.export - go by the preset of the start while the project file is unreadable") {
        const fake_cmake cmake = {};
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"enabled": false}, "extensions": {"build": "everything"})";
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        // No CMake build of its own, so without the preset there is nothing to run.
        add_addon(editor);
        fake_cmake::does(editor, std::format("copy module.json {}\n", addon_binary().generic_string()));
        const engine::project &project = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        const std::filesystem::path file = project.file_path();
        SUBCASE("half of it is there") {
            editor_test::write_file_with_folders(file, "{\"name\": ");
        }
        SUBCASE("it is gone") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(file, error));
        }
        CHECK(editor.ok("module.build", build_args()).root()["succeeded"].as_bool());
        (void) editor.ok("project.export", export_args(editor.project_directory() / "exported"));
        CHECK(editor.context().last_export_status().buildsModule);
    }

    TEST_CASE("module.build and project.export - tell cmake the same, also in a folder with letters outside ASCII") {
        // This one writes down what it is told, a line for each start, and ends well.
        const fake_cmake cmake(true, std::filesystem::path(CONJURE_EDITOR_TEST_TOOL_STUB));
        editor_test::headless_editor_options options = plain_game();
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.unicode(); };
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        core::json::document args = build_args();
        args.set("config", "Distribution");
        (void) editor.ok("module.build", args);
        // Relative to the project: Windows cannot turn every folder into the text of these arguments.
        (void) editor.ok("project.export", export_args("exported"));
        const std::vector<std::string> told = editor_test::non_empty_lines(
          editor_test::read_text_file(editor.project_directory() / "export_stub_calls.txt")
        );
        REQUIRE(told.size() == 2);
        CHECK(told[0].find("--config Distribution") != std::string::npos);
        CHECK(told[1] == told[0]);
    }

    TEST_CASE("project.export - its log file has a tool's whole output, each line once, whatever the log shows") {
        constexpr u32 LINES = 250;
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, std::format("trickle {} 0\n", LINES));
        // The end of the editor puts back the level of before its start.
        bool isHidden = true;
        SUBCASE("a log from warnings up") {}
        SUBCASE("a log of everything") {
            core::log::set_global_level(core::log_level::INFO);
            isHidden = false;
        }
        // What the window shows in the output of the step, as the Console does not have it.
        std::vector<std::string> told = {};
        u64 toldNumber = 0;
        editor.context().set_export_line_sink([&](u64 number, core::log_level level, std::string_view line) {
            CHECK(level == core::log_level::INFO);
            toldNumber = number;
            told.emplace_back(line);
        });
        (void) editor.ok("project.export", export_args(editor.project_directory() / "exported"));
        editor.context().set_export_line_sink({});
        const std::string log = editor_test::read_text_file(log_file(editor));
        for (u32 line = 0; line < LINES; ++line) {
            const std::string text = std::format("line{}", line);
            CAPTURE(text);
            // At INFO the engine says who it is, "export: ", before the line.
            CHECK(count_lines(log, (isHidden ? "] " : "] export: ") + text) == 1);
            CHECK(editor.log().contains(core::log_level::INFO, text) != isHidden);
        }
        REQUIRE(told.size() == (isHidden ? LINES : 0));
        if (isHidden) {
            CHECK(told.front() == "line0");
            CHECK(told.back() == std::format("line{}", LINES - 1));
            CHECK(toldNumber == editor.context().last_export_status().number);
        }
    }

    TEST_CASE("project.export - its log file names the step that builds the C++ add-on while cmake still runs") {
        const fake_cmake cmake = {};
        editor_test::headless_editor editor(plain_game());
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, "wait-for release.txt\n");
        const std::filesystem::path output = editor.project_directory() / "exported";
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", export_args(output)).has_value());
        editor.pump(2);
        CHECK(editor.context().last_export_status().step == "build_game_module");
        const std::string title(export_step_title("build_game_module"));
        CHECK(editor_test::read_text_file(log_file(editor)).ends_with("] " + title + "\n"));
        SUBCASE("it ends well") {
            editor_test::write_file_with_folders(editor.project_directory() / "release.txt", "");
            CHECK(client.wait().ok);
            CHECK(editor_test::read_text_file(log_file(editor)).find("] " + title + ": ") != std::string::npos);
        }
        SUBCASE("somebody stops it") {
            (void) editor.ok("project.cancel_export");
            CHECK(client.wait().errorCode == protocol_error_code::CANCELLED);
            const std::string log = editor_test::read_text_file(log_file(editor));
            CHECK(log.find("] " + title + " stopped after ") != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(output));
            // Nobody holds the add-ons any more.
            fake_cmake::does(editor, "exit 0\n");
            (void) editor.ok("module.build", build_args());
        }
    }

    TEST_CASE("project.export - a cmake that fails stops it, and the log file has its words and the cause at the end") {
        editor_test::headless_editor_options options = plain_game();
        bool exists = true;
        SUBCASE("a build with an error") {}
        SUBCASE("this computer has no cmake") {
            exists = false;
        }
        const fake_cmake cmake(exists);
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.export", export_args(root / "exported"));
        editor_test::write_file_with_folders(root / "exported" / "cooked" / "mark.bin", "of the first export");
        const std::string earlier = editor_test::read_text_file(log_file(editor));
        add_configured_addon(editor);
        // One line that is no UTF-8, as a tool writes in the code page of the system.
        fake_cmake::does(editor, "echo-exit 7 game.cpp gr\xE4n\n");
        core::json::document args = export_args(root / "exported");
        args.set("overwrite", true);
        const protocol_response failed = editor.send("project.export", args);
        CHECK(failed.errorCode == protocol_error_code::IO_ERROR);
        const std::string log = editor_test::read_text_file(log_file(editor));
        CAPTURE(log);
        CHECK(core::str::is_valid_utf8(log));
        if (exists) {
            CHECK(count_lines(log, "] game.cpp gr?n") == 1);
        }
        CHECK(log.find("] " + std::string(export_step_title("build_game_module")) + " failed after ") !=
          std::string::npos);
        REQUIRE_FALSE(failed.errorMessage.empty());
        CHECK(log.ends_with(failed.errorMessage + "\n"));
        CHECK_FALSE(editor.context().last_export_status().stopped);
        // The game and the log file of the export before are still there.
        CHECK(std::filesystem::is_regular_file(root / "exported" / "cooked" / "mark.bin"));
        CHECK(editor_test::read_text_file(root / ".conjure" / "logs" / "export_previous.log") == earlier);
        CHECK(editor_test::read_text_file(root / addon_binary()) == "of the last build");
        // Nobody holds the add-ons any more: a build tries, and fails in its own way.
        const auto expected = exists ? protocol_error_code::COMPILE_FAILED : protocol_error_code::NOT_AVAILABLE;
        CHECK(editor.fail("module.build", build_args()) == expected);
        CHECK(editor.fail("module.build", build_args()) == expected);
    }

    TEST_CASE("project.export - does not wait for the imports before it builds the C++ add-ons") {
        const fake_cmake cmake = {};
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor_options options = editor_test::one_worker_options();
        options.extraProjectJson = plain_game().extraProjectJson;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, "wait-for release.txt\n");
        editor.context().imports().set_clock(&busy);
        editor_test::put_off_pictures(editor, 6);
        editor.pump(1);
        REQUIRE(editor.context().imports().running());
        const std::filesystem::path root = editor.project_directory();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", export_args(root / "exported")).has_value());
        CHECK(editor.context().last_export_status().step == "build_game_module");
        // The imports end while cmake runs, so no step has to wait for them any more.
        REQUIRE(editor_test::pump_until(editor, [&editor]() { return !editor.context().imports().running(); }));
        editor.context().imports().set_clock(nullptr);
        CHECK(editor.context().last_export_status().step == "build_game_module");
        editor_test::write_file_with_folders(root / "release.txt", "");
        CHECK(client.wait().ok);
        const std::vector<std::string> steps = export_steps(client);
        CAPTURE(core::str::join(steps, ", "));
        CHECK(std::ranges::count(steps, "build_game_module") == 1);
        CHECK(std::ranges::count(steps, IMPORT_EXPORT_STEP) == 0);
    }

    TEST_CASE("project.export - waits for the imports once the C++ add-ons are built, and can be stopped there") {
        const fake_cmake cmake = {};
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor_options options = editor_test::one_worker_options();
        options.extraProjectJson = plain_game().extraProjectJson;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        add_configured_addon(editor);
        fake_cmake::does(editor, "exit 0\n");
        // An export that nobody watches waits for cmake inside one frame, however long that takes. With two imports in
        // a frame, most of them are still left then.
        editor.context().set_unattended(true);
        editor.context().imports().set_clock(&busy);
        editor_test::put_off_pictures(editor, 20);
        const std::filesystem::path output = editor.project_directory() / "exported";
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", export_args(output)).has_value());
        pump_to_step(editor, IMPORT_EXPORT_STEP);
        REQUIRE(editor.context().imports().running());
        // The add-ons are not copied yet.
        CHECK(editor.fail("module.build", build_args()) == protocol_error_code::BUSY);
        SUBCASE("it goes on once they are there") {
            CHECK(client.wait().ok);
            CHECK_FALSE(editor.context().imports().running());
            const std::vector<std::string> steps = export_steps(client);
            CAPTURE(core::str::join(steps, ", "));
            REQUIRE(steps.size() > 3);
            CHECK(steps[0] == "build_game_module");
            CHECK(steps[1] == IMPORT_EXPORT_STEP);
            CHECK(steps[2] == "cook_assets");
            CHECK(std::ranges::count(steps, IMPORT_EXPORT_STEP) == 1);
        }
        SUBCASE("somebody stops it") {
            (void) editor.ok("project.cancel_export");
            CHECK(client.wait().errorCode == protocol_error_code::CANCELLED);
            CHECK(editor.context().last_export_status().stopped);
            CHECK(editor.context().last_export_status().step == IMPORT_EXPORT_STEP);
            CHECK_FALSE(std::filesystem::exists(output));
            // Nobody holds the add-ons any more.
            (void) editor.ok("module.build", build_args());
        }
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("module.build - says what is missing when the project's folder has no C++ add-on with a binary") {
        const fake_cmake none(false);
        editor_test::headless_editor editor(plain_game());
        const protocol_response missing = editor.send("module.build", build_args());
        CHECK(missing.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(missing.errorMessage.find("module.json") != std::string::npos);
        // A module of content alone.
        editor_test::write_file_with_folders(
          editor.project_directory() / "module.json",
          R"({"schema": 1, "name": "pictures_only", "version": "1.0.0", "engine": "*"})"
        );
        const protocol_response content = editor.send("module.build", build_args());
        CHECK(content.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(content.errorMessage.find("pictures_only") != std::string::npos);
    }
}
