#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/export_log.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/export.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The log file that an export leaves in the project (export_log.h), as the class writes it and through project.export,
// and what editor_context::last_export_status() says of the export. The titles of the steps come from
// export_step_title() here, so a new wording of one changes no case.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view MISSING_ASSET = "assets://data/missing.bytes";

    [[nodiscard]] std::filesystem::path logs_folder(const std::filesystem::path &project) {
        return project / ".conjure" / "logs";
    }

    [[nodiscard]] std::filesystem::path log_file(const std::filesystem::path &project) {
        return logs_folder(project) / "export.log";
    }

    /// <summary>
    /// The log file of the export before the last one.
    /// </summary>
    [[nodiscard]] std::filesystem::path earlier_log_file(const std::filesystem::path &project) {
        return logs_folder(project) / "export_previous.log";
    }

    /// <summary>
    /// What an export holds while it writes its log file.
    /// </summary>
    [[nodiscard]] std::filesystem::path lock_file(const std::filesystem::path &project) {
        return logs_folder(project) / "export.lock";
    }

    /// <summary>
    /// The steps with work in a game that has no scripts, no modules, and no C++ add-ons.
    /// </summary>
    [[nodiscard]] std::vector<std::string_view> steps_of_a_plain_game() {
        return {"cook_assets", "copy_runtime", "write_project"};
    }

    [[nodiscard]] std::string title(std::string_view step) {
        return std::string(export_step_title(step));
    }

    /// <summary>
    /// A line below the start of a log file: "12:34:56.789 [INFO ] [export] text".
    /// </summary>
    struct logged_line {
        std::string level = "";
        std::string category = "";
        std::string text = "";
    };

    /// <summary>
    /// The lines below the start of 'file', which an empty line ends. Fails the case for a line without time, level, or
    /// category.
    /// </summary>
    [[nodiscard]] std::vector<logged_line> logged_lines(const std::filesystem::path &file) {
        const std::string text = editor_test::read_text_file(file);
        const usize start = text.find("\n\n");
        REQUIRE_MESSAGE(start != std::string::npos, text);
        std::vector<logged_line> lines = {};
        for (const std::string &line : editor_test::non_empty_lines(std::string_view(text).substr(start))) {
            const usize level = line.find(" [");
            REQUIRE_MESSAGE(level != std::string::npos, line);
            const usize category = line.find("] [", level);
            REQUIRE_MESSAGE(category != std::string::npos, line);
            const usize words = line.find("] ", category + 3);
            REQUIRE_MESSAGE(words != std::string::npos, line);
            lines.push_back({
              .level = std::string(core::str::trim(std::string_view(line).substr(level + 2, category - level - 2))),
              .category = line.substr(category + 3, words - category - 3),
              .text = line.substr(words + 2)
            });
        }
        return lines;
    }

    /// <summary>
    /// What the export itself wrote into 'file', in order. The number of seconds at the end of a line is cut off. The
    /// warnings are left out: whether the export or the engine says one depends on the level of the log.
    /// </summary>
    [[nodiscard]] std::vector<std::string> own_lines(const std::filesystem::path &file) {
        std::vector<std::string> lines = {};
        for (logged_line &line : logged_lines(file)) {
            if (line.category != "export" || line.level == core::to_string(core::log_level::WARN)) {
                continue;
            }
            if (line.text.ends_with(" s")) {
                line.text.erase(line.text.rfind(' ', line.text.size() - 3) + 1);
            }
            lines.push_back(std::move(line.text));
        }
        return lines;
    }

    /// <summary>
    /// How many lines of 'file' hold 'words'.
    /// </summary>
    [[nodiscard]] usize count_lines(const std::filesystem::path &file, std::string_view words) {
        const std::vector<logged_line> lines = logged_lines(file);
        return static_cast<usize>(std::ranges::count_if(lines, [words](const logged_line &line) {
            return line.text.find(words) != std::string::npos;
        }));
    }

    /// <summary>
    /// An editor on a project without scripts, whose export warns of an asset that is not there.
    /// </summary>
    [[nodiscard]] editor_test::headless_editor_options game_with_a_warning() {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::format(
          R"("scripting": {{"enabled": false}}, "assets": {{"always_include": ["{}"]}})",
          MISSING_ASSET
        );
        return options;
    }

    /// <summary>
    /// project.export arguments for the content and the project files alone.
    /// </summary>
    [[nodiscard]] core::json::document export_args(const std::filesystem::path &directory) {
        return core::json::object({{"directory", directory.generic_string()}, {"copyRuntime", false}});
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
}

TEST_SUITE("editor/export_log") {
    TEST_CASE("export_log - the file of the export before becomes export_previous.log, and an older one goes") {
        const testing::temp_directory project = {};
        const std::filesystem::path &root = project.path();
        editor_test::write_file_with_folders(log_file(root), "of the export before\n");
        editor_test::write_file_with_folders(earlier_log_file(root), "of an older one\n");
        export_log second(steps_of_a_plain_game());
        second.open(root, "Project: Second\n");
        CHECK(second.problem().empty());
        CHECK(second.file() == log_file(root));
        CHECK(editor_test::read_text_file(earlier_log_file(root)) == "of the export before\n");
        second.begin_step("cook_assets");
        second.end(core::log_level::INFO, "Export finished.");
        const std::string kept = editor_test::read_text_file(log_file(root));
        CHECK(kept.find("Project: Second\n") != std::string::npos);
        CHECK(kept.find("of the export before") == std::string::npos);

        export_log third(steps_of_a_plain_game());
        third.open(root, "Project: Third\n");
        third.end(core::log_level::INFO, "Export finished.");
        CHECK(editor_test::read_text_file(earlier_log_file(root)) == kept);
        CHECK(editor_test::read_text_file(log_file(root)).find("Project: Third\n") != std::string::npos);
    }

    TEST_CASE("export_log - another export of the project gets no file, and leaves those of the first one alone") {
        testing::log_capture logs = {};
        const testing::temp_directory project = {};
        const std::filesystem::path &root = project.path();
        editor_test::write_file_with_folders(earlier_log_file(root), "of the export before\n");
        export_log first(steps_of_a_plain_game());
        first.open(root, "Project: First\n");
        first.begin_step("cook_assets");
        const std::string before = editor_test::read_text_file(log_file(root));
        {
            export_log second(steps_of_a_plain_game());
            second.open(root, "Project: Second\n");
            CHECK(second.file().empty());
            REQUIRE_FALSE(second.problem().empty());
            CHECK(logs.contains(core::log_level::WARN, second.problem()));
            second.begin_step("cook_assets");
            second.end(core::log_level::INFO, "Export finished.");
        }
        CHECK(editor_test::read_text_file(log_file(root)) == before);
        CHECK(editor_test::read_text_file(earlier_log_file(root)) == "of the export before\n");
        // The second one did not take the lock of the first one along.
        {
            export_log third(steps_of_a_plain_game());
            third.open(root, "Project: Third\n");
            CHECK(third.file().empty());
        }
        first.end(core::log_level::INFO, "Export finished.");
        CHECK(editor_test::read_text_file(log_file(root)).starts_with(before));
        CHECK(own_lines(log_file(root)).back() == "Export finished.");
        // It holds nothing once it has ended, although the object is still there.
        CHECK_FALSE(std::filesystem::exists(lock_file(root)));
        export_log next(steps_of_a_plain_game());
        next.open(root, "Project: Next\n");
        CHECK(next.problem().empty());
        CHECK(next.file() == log_file(root));
    }

    TEST_CASE("export_log - a file that cannot be written says why, and the export can go on telling its log") {
        testing::log_capture logs = {};
        const testing::temp_directory project = {};
        const std::filesystem::path &root = project.path();
        export_log broken(steps_of_a_plain_game());
        SUBCASE("a file has the name of its folder") {
            editor_test::write_file_with_folders(logs_folder(root), "mine");
            broken.open(root, "Project: First\n");
            CHECK(broken.file().empty());
            CHECK(editor_test::read_text_file(logs_folder(root)) == "mine");
        }
        SUBCASE("it cannot be opened any more in the middle") {
            broken.open(root, "Project: First\n");
            CHECK(broken.problem().empty());
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(log_file(root), error));
            REQUIRE(std::filesystem::create_directory(log_file(root), error));
            broken.begin_step("cook_assets");
        }
        REQUIRE_FALSE(broken.problem().empty());
        CHECK(logs.contains(core::log_level::WARN, broken.problem()));
        const std::string problem = broken.problem();
        broken.begin_step("write_project");
        broken.write(core::log_level::INFO, "a line");
        broken.stop_step(core::log_level::ERR, "failed");
        broken.end(core::log_level::ERR, "Export failed.");
        CHECK(broken.problem() == problem);
        CHECK_FALSE(std::filesystem::exists(lock_file(root)));
    }

    TEST_CASE("export_log - .conjure/.gitignore comes back when it is gone") {
        const testing::temp_directory project = {};
        const std::filesystem::path state = project.path() / ".conjure";
        SUBCASE("with its folder") {}
        SUBCASE("alone") {
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directory(state, error));
        }
        export_log running(steps_of_a_plain_game());
        running.open(project.path(), "Project: First\n");
        CHECK(running.problem().empty());
        CHECK(editor_test::read_text_file(state / ".gitignore") == "*\n");
    }

    TEST_CASE("export_log - each step with work stands there once with its time, and those without work do not") {
        const testing::temp_directory project = {};
        export_log running(steps_of_a_plain_game());
        // The first step is told before the export knows that it was not refused.
        running.begin_step("build_game_module");
        running.open(project.path(), "Project: First\n");
        running.begin_step(IMPORT_EXPORT_STEP);
        running.begin_step("cook_assets");
        running.begin_step("publish_managed");
        running.begin_step("export_modules");
        running.begin_step("write_project");
        running.begin_step("check_startup");
        running.begin_step("done");
        running.end(core::log_level::INFO, "Export finished.");
        // The imports and the pack are one step to a person.
        const std::vector<std::string> expected = {
            title("cook_assets"),
            title("cook_assets") + ": ",
            title("write_project"),
            title("write_project") + ": ",
            title("check_startup"),
            title("check_startup") + ": ",
            "Export finished.",
        };
        const std::vector<std::string> written = own_lines(log_file(project.path()));
        CAPTURE(core::str::join(written, " | "));
        CHECK(written == expected);
    }

    TEST_CASE("export_log - every step has a title, and what follows the last one has none") {
        for (const std::string_view step : engine::export_pipeline::STEP_NAMES) {
            CAPTURE(step);
            CHECK_FALSE(export_step_title(step).empty());
        }
        CHECK_FALSE(export_step_title("check_startup").empty());
        CHECK(export_step_title(IMPORT_EXPORT_STEP) == export_step_title("cook_assets"));
        CHECK(export_step_title("done").empty());
    }

    TEST_CASE("export_log - the step that runs stands in the file before it ends, with all that was logged before it") {
        const testing::temp_directory project = {};
        const std::filesystem::path file = log_file(project.path());
        export_log running(steps_of_a_plain_game());
        SUBCASE("a step that was told before there was a file") {
            running.begin_step("cook_assets");
            CONJURE_LOG_WARN(LOG_EDITOR, "said before the file");
            running.open(project.path(), "Project: First\n");
            CHECK(own_lines(file) == std::vector<std::string>{title("cook_assets")});
            CHECK(count_lines(file, "said before the file") == 1);
        }
        SUBCASE("the next one") {
            running.open(project.path(), "Project: First\n");
            running.begin_step("cook_assets");
            CONJURE_LOG_WARN(LOG_EDITOR, "said while it cooks");
            running.begin_step("write_project");
            const std::vector<std::string> written = own_lines(file);
            REQUIRE_FALSE(written.empty());
            CHECK(written.back() == title("write_project"));
            CHECK(count_lines(file, "said while it cooks") == 1);
        }
    }

    TEST_CASE("export_log - a warning stands there once, however it came, and other lines as often as they were said") {
        const testing::temp_directory project = {};
        const std::filesystem::path file = log_file(project.path());
        export_log running(steps_of_a_plain_game());
        running.open(project.path(), "Project: First\n");
        CONJURE_LOG_WARN(LOG_EDITOR, "export: {}", "the picture is missing");
        CONJURE_LOG_WARN(LOG_EDITOR, "the picture is missing");
        running.write(core::log_level::WARN, "the picture is missing");
        running.write(core::log_level::WARN, "the sound is missing");
        running.write(core::log_level::INFO, "compiled a file");
        running.write(core::log_level::INFO, "compiled a file");
        running.end(core::log_level::INFO, "Export finished.");
        CHECK(count_lines(file, "the picture is missing") == 1);
        CHECK(count_lines(file, "the sound is missing") == 1);
        CHECK(count_lines(file, "compiled a file") == 2);
    }

    TEST_CASE("export_log - each line of a message has the time and the level of the message") {
        const testing::temp_directory project = {};
        export_log running(steps_of_a_plain_game());
        running.open(project.path(), "Project: First\n");
        running.end(core::log_level::ERR, "Export failed: the tool said\nfirst\nsecond");
        const std::vector<logged_line> lines = logged_lines(log_file(project.path()));
        REQUIRE(lines.size() == 3);
        CHECK(lines[0].text == "Export failed: the tool said");
        CHECK(lines[1].text == "first");
        CHECK(lines[2].text == "second");
        for (const logged_line &line : lines) {
            CHECK(line.level == core::to_string(core::log_level::ERR));
        }
    }

    TEST_CASE("project.export - its log file has each step with its time, every warning once, and the result") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        // The end of the editor puts back the level of before its start.
        SUBCASE("a log from warnings up") {}
        SUBCASE("a log of everything") {
            core::log::set_global_level(core::log_level::INFO);
        }
        SUBCASE("a log that hides the warnings") {
            core::log::set_global_level(core::log_level::ERR);
        }
        const std::filesystem::path root = editor.project_directory();
        const core::json::document result = editor.ok("project.export", export_args(root / "exported"));
        const std::filesystem::path file = log_file(root);
        const std::string text = editor_test::read_text_file(file);
        CAPTURE(text);
        const std::string start = text.substr(0, text.find("\n\n") + 1);
        CHECK(start.find(std::format("Engine Version: {}\n", engine::engine_release_version_string())) !=
          std::string::npos);
        CHECK(start.find("/exported\n") != std::string::npos);
        // The game has no C++ add-on, and the export would build one.
        CHECK(start.find(std::format("\n{}: no\n", title("build_game_module"))) != std::string::npos);
        const std::vector<std::string> expected = {
            title("cook_assets"),
            title("cook_assets") + ": ",
            title("copy_runtime"),
            title("copy_runtime") + ": ",
            title("write_project"),
            title("write_project") + ": ",
            std::format(
              "Export finished: {} asset(s), {} byte(s) in ",
              result.root()["assetCount"].as_i64(),
              result.root()["bytes"].as_i64()
            ),
        };
        CHECK(own_lines(file) == expected);
        CHECK(count_lines(file, MISSING_ASSET) == 1);
        CHECK_FALSE(std::filesystem::exists(earlier_log_file(root)));
        CHECK_FALSE(std::filesystem::exists(lock_file(root)));
    }

    TEST_CASE("project.export - its log file names no step that this export leaves out") {
        editor_test::headless_editor editor;
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        core::json::document args = export_args(root / "exported");
        args.set("publishManaged", false);
        args.set("checkStartup", true);
        (void) editor.ok("project.export", args);
        const std::string text = editor_test::read_text_file(log_file(root));
        CAPTURE(text);
        // The scripts stay out, and without a player there is nothing to start.
        CHECK(text.find("\nBuild Scripts: no") != std::string::npos);
        CHECK(text.find("\nCheck Game Startup: no\n") != std::string::npos);
        const std::vector<std::string> lines = own_lines(log_file(root));
        CHECK(std::ranges::find(lines, title("cook_assets")) != lines.end());
        CHECK(std::ranges::find(lines, title("publish_managed")) == lines.end());
    }

    TEST_CASE("project.export - the log file of one that failed names the step and ends with the cause") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        // A file named like a folder of the export stops it at its end.
        editor_test::write_file_with_folders(root / "exported" / "cooked", "mine");
        const protocol_response failed = editor.send("project.export", export_args(root / "exported"));
        CHECK(failed.errorCode == protocol_error_code::IO_ERROR);
        REQUIRE_FALSE(failed.errorMessage.empty());
        const std::filesystem::path file = log_file(root);
        const std::vector<std::string> expected = {
            title("cook_assets"),
            title("cook_assets") + ": ",
            title("copy_runtime"),
            title("copy_runtime") + ": ",
            title("write_project"),
            title("write_project") + " failed after ",
            "Export failed: " + failed.errorMessage,
        };
        const std::vector<std::string> written = own_lines(file);
        CAPTURE(core::str::join(written, " | "));
        CHECK(written == expected);
        CHECK(logged_lines(file).back().level == core::to_string(core::log_level::ERR));
        CHECK(count_lines(file, MISSING_ASSET) == 1);
        const export_status &status = editor.context().last_export_status();
        CHECK(status.logFile == file);
        CHECK_FALSE(status.stopped);
        CHECK_FALSE(std::filesystem::exists(lock_file(root)));
        CHECK(editor_test::read_text_file(root / "exported" / "cooked") == "mine");
    }

    TEST_CASE("project.export - its log file has what a tool printed once, whatever the level of the log") {
        // A log from warnings up kept the output of dotnet and cmake out of the file as well.
        const testing::temp_directory tools = {};
        editor_test::headless_editor editor;
        (void) editor.ok("scene.save");
        CONJURE_REQUIRE_OK(tools.write_text("Boot.csproj", "<Project />\n"));
        editor.context().set_prebuilt_managed_directory(tools.path() / "no_sdk");
        editor.context().set_bootstrap_project(tools.path() / "Boot.csproj");
        const std::string words = "The tool says why.";
        editor_test::use_fake_dotnet(
          editor,
          tools,
          std::format("when --version echo {}\necho-exit 1 {}\n", engine::required_dotnet_sdk_version(), words)
        );
        // The end of the editor puts back the level of before its start.
        SUBCASE("a log from warnings up") {}
        SUBCASE("a log of everything") {
            core::log::set_global_level(core::log_level::INFO);
        }
        SUBCASE("a log from errors up") {
            core::log::set_global_level(core::log_level::ERR);
        }
        const std::filesystem::path root = editor.project_directory();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", export_args(root / "exported")).has_value());
        const protocol_response failed = client.wait();
        REQUIRE_FALSE(failed.ok);
        CAPTURE(failed.errorMessage);
        CHECK(failed.errorMessage.find("exited with 1") != std::string::npos);
        const std::vector<logged_line> lines = logged_lines(log_file(root));
        const auto is_output = [&words](const logged_line &line) {
            return line.text == words || line.text == "export: " + words;
        };
        CHECK(std::ranges::count_if(lines, is_output) == 1);
        // In its place: while the step ran.
        const std::string step = title("publish_managed");
        const auto began = std::ranges::find(lines, step, &logged_line::text);
        const auto said = std::ranges::find_if(lines, is_output);
        const auto ended = std::ranges::find_if(lines, [&step](const logged_line &line) {
            return line.text.starts_with(step + " failed after ");
        });
        REQUIRE(ended != lines.end());
        CHECK(began < said);
        CHECK(said < ended);
    }

    TEST_CASE("project.export - the log file of one that was stopped says so, and calls it no failure") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", export_args(root / "exported")).has_value());
        pump_to_step(editor, "copy_runtime");
        SUBCASE("project.cancel_export") {
            (void) editor.ok("project.cancel_export");
        }
        SUBCASE("another project opens") {
            const std::filesystem::path other = root / "other";
            (void) editor.ok(
              "project.create",
              core::json::object({{"path", other.generic_string()}, {"name", "Other"}})
            );
            CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        }
        const protocol_response stopped = client.wait();
        CHECK(stopped.errorCode == protocol_error_code::CANCELLED);
        const export_status &status = editor.context().last_export_status();
        CHECK(status.stopped);
        const std::filesystem::path file = log_file(root);
        const std::vector<std::string> written = own_lines(file);
        CAPTURE(core::str::join(written, " | "));
        REQUIRE(written.size() > 2);
        CHECK(written[written.size() - 2] == title(status.step) + " stopped after ");
        CHECK(written.back() == "Export stopped: " + stopped.errorMessage);
        CHECK(count_lines(file, " failed") == 0);
        CHECK(count_lines(file, MISSING_ASSET) == 1);
        CHECK_FALSE(std::filesystem::exists(lock_file(root)));
    }

    TEST_CASE("project.export - a refused one leaves both log files, and what is known of the last export, alone") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.export", export_args(root / "first"));
        const std::string first = editor_test::read_text_file(log_file(root));
        (void) editor.ok("project.export", export_args(root / "second"));
        const std::string second = editor_test::read_text_file(log_file(root));
        CHECK(second != first);
        CHECK(editor_test::read_text_file(earlier_log_file(root)) == first);
        const u64 number = editor.context().last_export_status().number;
        // The folder holds an exported game, and nobody said that it may go.
        CHECK_FALSE(editor.send("project.export", export_args(root / "second")).ok);
        CHECK(editor_test::read_text_file(log_file(root)) == second);
        CHECK(editor_test::read_text_file(earlier_log_file(root)) == first);
        const export_status &status = editor.context().last_export_status();
        CHECK(status.number == number);
        CHECK(status.step == "done");
        CHECK(status.logFile == log_file(root));
    }

    TEST_CASE("project.export - goes on without its log file, and says why there is none") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.export", export_args(root / "first"));
        (void) editor.ok("project.export", export_args(root / "second"));
        const std::string first = editor_test::read_text_file(earlier_log_file(root));
        const std::string second = editor_test::read_text_file(log_file(root));
        core::file_lock other = {};
        SUBCASE("another editor exports the same project") {
            core::result<core::file_lock> taken =
              core::file_lock::try_acquire(lock_file(root), core::file_lock_open::CREATE);
            CONJURE_REQUIRE_OK(taken);
            other = std::move(taken).value();
            REQUIRE(other.held());
        }
        SUBCASE("a file has the name of its folder") {
            std::error_code error = {};
            std::filesystem::remove_all(logs_folder(root), error);
            REQUIRE_FALSE(error);
            editor_test::write_file_with_folders(logs_folder(root), "mine");
        }
        (void) editor.ok("project.export", export_args(root / "third"));
        CHECK(std::filesystem::is_regular_file(root / "third" / "project.json"));
        const export_status &status = editor.context().last_export_status();
        CHECK(status.step == "done");
        CHECK(status.logFile.empty());
        REQUIRE_FALSE(status.logProblem.empty());
        CHECK(editor.log().contains(core::log_level::WARN, status.logProblem));
        if (other.held()) {
            CHECK(editor_test::read_text_file(earlier_log_file(root)) == first);
            CHECK(editor_test::read_text_file(log_file(root)) == second);
            CHECK(std::filesystem::exists(lock_file(root)));
            // The next one has a file again.
            other.release();
            (void) editor.ok("project.export", export_args(root / "fourth"));
            CHECK(editor.context().last_export_status().logProblem.empty());
            CHECK(editor_test::read_text_file(earlier_log_file(root)) == second);
        }
    }

    TEST_CASE("project.export - its log file names the step that runs, and a second export changes nothing of it") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", export_args(root / "first")).has_value());
        pump_to_step(editor, "write_project");
        const std::vector<std::string> written = own_lines(log_file(root));
        REQUIRE_FALSE(written.empty());
        CHECK(written.back() == title("write_project"));
        CHECK(std::filesystem::exists(lock_file(root)));
        const std::string before = editor_test::read_text_file(log_file(root));
        const u64 number = editor.context().last_export_status().number;
        CHECK(editor.fail("project.export", export_args(root / "second")) == protocol_error_code::BUSY);
        CHECK(editor.context().last_export_status().number == number);
        CHECK(editor_test::read_text_file(log_file(root)) == before);
        CHECK_FALSE(std::filesystem::exists(earlier_log_file(root)));
        CHECK(client.wait().ok);
        CHECK(editor_test::read_text_file(log_file(root)).starts_with(before));
        CHECK_FALSE(std::filesystem::exists(root / "second"));
    }

    TEST_CASE("project.export - its log file is in the project and not in the exported game") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.export", export_args(root / "exported"));
        CHECK(std::filesystem::is_regular_file(log_file(root)));
        std::vector<std::string> names = {};
        std::error_code error = {};
        const std::filesystem::recursive_directory_iterator game(root / "exported", error);
        REQUIRE_FALSE(error);
        for (const std::filesystem::directory_entry &entry : game) {
            names.push_back(entry.path().filename().generic_string());
        }
        CAPTURE(core::str::join(names, ", "));
        CHECK(std::ranges::find(names, "project.json") != names.end());
        CHECK(std::ranges::find(names, "export.log") == names.end());
        CHECK(std::ranges::find(names, ".conjure") == names.end());
    }

    TEST_CASE("project.export - each one that starts has its own number, and the one before it is still known") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        editor_test::write_file_with_folders(root / "first" / "cooked", "a file that stops it at its end");
        CHECK(editor.fail("project.export", export_args(root / "first")) == protocol_error_code::IO_ERROR);
        const u64 first = editor.context().last_export_status().number;
        CHECK(first > 0);
        (void) editor.ok("project.export", export_args(root / "second"));
        const export_status &second = editor.context().last_export_status();
        CHECK(second.number == first + 1);
        CHECK(second.step == "done");
        CHECK(second.logFile == log_file(root));
        CHECK(second.logProblem.empty());
        CHECK_FALSE(second.buildsModule);
        const export_status &earlier = CONJURE_REQUIRE_NOT_NULL(editor.context().export_status_of(first));
        CHECK(earlier.step == "write_project");
        CHECK(earlier.warnings.empty());
        CHECK(editor.context().export_status_of(second.number) == &second);
        CHECK(editor.context().export_status_of(second.number + 1) == nullptr);
    }

    TEST_CASE("project.export - its warnings come with their steps, and stand in the log file once") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        // This editor came without a player, and nobody said that the game goes without one.
        const auto args = core::json::object({{"directory", (root / "exported").generic_string()}});
        const core::json::document result = editor.ok("project.export", args);
        CHECK(result.root()["warnings"].size() == 2);
        const std::vector<export_warning> &warnings = editor.context().last_export_status().warnings;
        REQUIRE(warnings.size() == 2);
        CHECK(warnings[0].step == "cook_assets");
        CHECK(warnings[0].text.find(MISSING_ASSET) != std::string::npos);
        CHECK(warnings[1].step == "copy_runtime");
        REQUIRE_FALSE(warnings[1].text.empty());
        for (const export_warning &warning : warnings) {
            CAPTURE(warning.text);
            CHECK(count_lines(log_file(root), warning.text) == 1);
        }
    }

    TEST_CASE("project.export - its status says from the start whether the game will be started once") {
        editor_test::headless_editor editor(game_with_a_warning());
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path player = root / "player";
        const std::array<std::string, 4> names = {
            "conjure_runtime",
            "conjure_runtime.exe",
            core::dynamic_library::decorate_name("conjure_shared"),
            "shaders/index.json",
        };
        for (const std::string &name : names) {
            editor_test::write_file_with_folders(player / name, "stand-in");
        }
        core::json::document args = core::json::object({
          {"directory", (root / "exported").generic_string()},
          {"distributionDirectory", player.generic_string()},
        });
        bool expected = false;
        SUBCASE("a game with its player") {
            expected = true;
        }
        SUBCASE("without a player there is nothing to start") {
            args.set("copyRuntime", false);
        }
        SUBCASE("the client opts out") {
            args.set("checkStartup", false);
        }
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", args).has_value());
        CHECK(editor.context().last_export_status().checksStartup == expected);
        // Before it would start the stand-in.
        (void) editor.ok("project.cancel_export");
        CHECK(client.wait().errorCode == protocol_error_code::CANCELLED);
    }
}
