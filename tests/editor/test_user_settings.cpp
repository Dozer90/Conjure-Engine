#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/editor/user_settings.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// user_settings.h (docs/design/04_editor.md D12, 3.15): editor_settings.json in the user configuration folder. Every
// folder is a temp_directory; roots are absolute paths below it (they need not exist).

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// A path from UTF-8 text, through char8_t so the narrow code page plays no part.
    /// </summary>
    [[nodiscard]] std::filesystem::path utf8_path(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    /// <summary>
    /// The generic (forward-slash) spelling of a path as UTF-8 bytes.
    /// </summary>
    [[nodiscard]] std::string generic_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// The bytes of a file, or "" when it cannot be opened.
    /// </summary>
    [[nodiscard]] std::string read_bytes(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        std::stringstream buffer = {};
        buffer << stream.rdbuf();
        return buffer.str();
    }

    /// <summary>
    /// A settings document with the given recent roots, as text.
    /// </summary>
    [[nodiscard]] std::string settings_text(std::string_view theme, const std::vector<std::filesystem::path> &roots) {
        core::json::document projects = core::json::document::array();
        for (const std::filesystem::path &root : roots) {
            projects.push_back(core::json::object({
              {"root", std::string_view(generic_utf8(root))},
              {"name", std::string_view(generic_utf8(root.filename()))},
            }));
        }
        core::json::document document = core::json::object({{"schema_version", 1}, {"activeTheme", theme}});
        document.set("recentProjects", projects);
        return document.to_string(true);
    }

    /// <summary>
    /// The entries of a folder (names only), sorted.
    /// </summary>
    [[nodiscard]] std::vector<std::string> folder_entries(const std::filesystem::path &folder) {
        std::vector<std::string> names = {};
        std::error_code error = {};
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(folder, error)) {
            names.push_back(generic_utf8(entry.path().filename()));
        }
        std::sort(names.begin(), names.end());
        return names;
    }
}

TEST_SUITE("editor/user_settings") {

    TEST_CASE("editor_user_settings - the defaults are the Midnight theme and no recent projects") {
        const editor_user_settings settings = {};
        CHECK(settings.activeTheme == "Midnight");
        CHECK(settings.activeTheme == DEFAULT_THEME_NAME);
        CHECK(settings.recentProjects.empty());
        // 04b 3.16.2: the UI at 100 % and the code font's ligatures on.
        CHECK(settings.uiScale == 100);
        CHECK(settings.uiScale == DEFAULT_UI_SCALE);
        CHECK(settings.codeLigatures);
        CHECK(settings.warnUnrecorded);
        CHECK(settings.undoSteps == 1024);
        CHECK(settings.undoSizeMib == 4096);
        CHECK(MAX_RECENT_PROJECTS == 10);
        CHECK(USER_SETTINGS_FILE_NAME == "editor_settings.json");
        CHECK(USER_SETTINGS_BACKUP_FILE_NAME == "editor_settings.json.bak");
    }

    TEST_CASE("user settings - two editors can change separate axis options without overwriting each other") {
        const testing::temp_directory directory = {};
        const auto defaults = load_user_settings(directory.path()).settings;
        CHECK(defaults.smoothViewChange);
        CHECK(defaults.orthoOnAxisSelect);
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &state) {
            state.smoothViewChange = false;
        }));
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &state) {
            state.orthoOnAxisSelect = false;
        }));
        const auto options = load_user_settings(directory.path()).settings;
        CHECK_FALSE(options.smoothViewChange);
        CHECK_FALSE(options.orthoOnAxisSelect);
    }

    TEST_CASE("user settings - remembered sprite clips survive other editors and forget only the reset picture") {
        const testing::temp_directory directory = {};
        CHECK(load_user_settings(directory.path()).settings.spriteClips.empty());
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.spriteClips["hill/fox"] = "Jump";
            settings.spriteClips["hill/bird"] = "Fly high";
        }));
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.smoothViewChange = false;
        }));
        const auto read = load_user_settings(directory.path()).settings;
        REQUIRE(read.spriteClips.size() == 2);
        CHECK(read.spriteClips.at("hill/fox") == "Jump");
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.spriteClips.erase("hill/fox");
        }));
        const auto next = load_user_settings(directory.path()).settings;
        CHECK_FALSE(next.smoothViewChange);
        REQUIRE(next.spriteClips.size() == 1);
        CHECK(next.spriteClips.at("hill/bird") == "Fly high");
    }

    TEST_CASE("user settings - Scene icon size and distance travel together across editors") {
        const testing::temp_directory directory = {};
        const auto defaults = load_user_settings(directory.path()).settings;
        CHECK(defaults.sameSizeIcons);
        CHECK(defaults.sceneIconSize == 100);
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &state) {
            state.sameSizeIcons = false;
        }));
        for (const u32 percent : {25u, 300u}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [percent](editor_user_settings &state) {
                state.sceneIconSize = percent;
            }));
            const auto settings = load_user_settings(directory.path()).settings;
            CHECK_FALSE(settings.sameSizeIcons);
            CHECK(settings.sceneIconSize == percent);
        }
    }

    TEST_CASE("normalise_recent_root - lexically normal without a trailing separator") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path() / "Games" / "Sweeper";
        CHECK(normalise_recent_root(root) == root.lexically_normal());
        CHECK(normalise_recent_root(directory.path() / "Games" / "." / "Sweeper" / "") == root.lexically_normal());
        const std::filesystem::path dotted = directory.path() / "Games" / "Other" / ".." / "Sweeper";
        CHECK(normalise_recent_root(dotted) == root.lexically_normal());
        CHECK(generic_utf8(normalise_recent_root(root / "")).ends_with("/Games/Sweeper"));
        // A bare root keeps its separator: without it, it would be another path.
        const std::filesystem::path bare = directory.path().root_path();
        CHECK(normalise_recent_root(bare) == bare.lexically_normal());
    }

    TEST_CASE("same_recent_root - spellings of one folder name one project") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path() / "CaseProject";
        CONJURE_REQUIRE_OK(directory.write_text("CaseProject/project.json", "{}"));
        CHECK(same_recent_root(root, root));
        CHECK(same_recent_root(root, directory.path() / "CaseProject" / ""));
        CHECK(same_recent_root(root, directory.path() / "x" / ".." / "CaseProject"));
        CHECK_FALSE(same_recent_root(root, directory.path() / "OtherProject"));
        // Missing folders are compared by spelling only.
        CHECK_FALSE(same_recent_root(directory.path() / "missing_a", directory.path() / "missing_b"));
        // Another case is the same folder exactly when the volume ignores case.
        const std::filesystem::path otherCase = directory.path() / "caseproject";
        std::error_code error = {};
        const bool volumeIgnoresCase = std::filesystem::exists(otherCase, error);
        CHECK(same_recent_root(root, otherCase) == volumeIgnoresCase);

        // A link differs from the folder beyond letter case: two projects, decided without a look at the disk (a
        // folder on a share that is offline would block that look for the network's timeout).
        const std::filesystem::path link = directory.path() / "LinkProject";
        std::error_code linkError = {};
        std::filesystem::create_directory_symlink(root, link, linkError);
        if (linkError) {
            MESSAGE("the OS refused a directory symlink (" << linkError.message() << "): the link half is skipped");
            return;
        }
        REQUIRE(std::filesystem::equivalent(root, link, error));
        CHECK_FALSE(same_recent_root(root, link));
    }

    TEST_CASE("add_recent_project - puts the project in front of the older ones") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "first", "First"));
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "second", "Second"));
        REQUIRE(settings.recentProjects.size() == 2);
        CHECK(settings.recentProjects[0].name == "Second");
        CHECK(settings.recentProjects[0].root == (directory.path() / "second").lexically_normal());
        CHECK(settings.recentProjects[1].name == "First");
        // The theme is not touched.
        CHECK(settings.activeTheme == "Midnight");
    }

    TEST_CASE("add_recent_project - a project already listed moves to the front without a duplicate") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "a", "A"));
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "b", "B"));
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "c", "C"));
        // Another spelling of "a", with a renamed project: one entry, in front, with the new name.
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "." / "a" / "", "A renamed"));
        REQUIRE(settings.recentProjects.size() == 3);
        CHECK(settings.recentProjects[0].name == "A renamed");
        CHECK(settings.recentProjects[0].root == (directory.path() / "a").lexically_normal());
        CHECK(settings.recentProjects[1].name == "C");
        CHECK(settings.recentProjects[2].name == "B");
        // Recording the front entry again changes nothing.
        const editor_user_settings before = settings;
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "a", "A renamed"));
        CHECK(settings == before);
    }

    TEST_CASE("add_recent_project - the list keeps the ten most recent projects") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        for (usize index = 0; index < MAX_RECENT_PROJECTS + 3; ++index) {
            CAPTURE(index);
            CONJURE_REQUIRE_OK(add_recent_project(
              settings,
              directory.path() / std::format("project_{}", index),
              std::format("Project {}", index)
            ));
            CHECK(settings.recentProjects.size() <= MAX_RECENT_PROJECTS);
        }
        REQUIRE(settings.recentProjects.size() == MAX_RECENT_PROJECTS);
        CHECK(settings.recentProjects.front().name == "Project 12");
        CHECK(settings.recentProjects.back().name == "Project 3");
        // An old entry that is opened again comes back to the front and the oldest falls off.
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "project_0", "Project 0"));
        CHECK(settings.recentProjects.size() == MAX_RECENT_PROJECTS);
        CHECK(settings.recentProjects.front().name == "Project 0");
        CHECK(settings.recentProjects.back().name == "Project 4");
    }

    TEST_CASE("add_recent_project - an empty name becomes the folder's name") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "Grid Sweeper", ""));
        REQUIRE(settings.recentProjects.size() == 1);
        CHECK(settings.recentProjects[0].name == "Grid Sweeper");
    }

    TEST_CASE("add_recent_project - a project keeps the later of its two times") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path() / "game";
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, root, "Game"));
        CHECK(settings.recentProjects.front().lastOpened == 0);
        struct step {
            i64 openedAt = 0;
            i64 kept = 0;
        };
        for (const step &opened : {step{500, 500}, step{200, 500}, step{0, 500}, step{-3, 500}, step{501, 501}}) {
            CAPTURE(opened.openedAt);
            CONJURE_REQUIRE_OK(add_recent_project(settings, root, "Game", opened.openedAt));
            REQUIRE(settings.recentProjects.size() == 1);
            CHECK(settings.recentProjects.front().lastOpened == opened.kept);
        }
        // Another project's time is its own.
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "other", "Other", 7));
        CHECK(settings.recentProjects.front().lastOpened == 7);
        CHECK(settings.recentProjects.back().lastOpened == 501);
    }

    TEST_CASE("add_recent_project - an empty or relative root is INVALID_ARGUMENT and changes nothing") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "kept", "Kept"));
        const editor_user_settings before = settings;
        CONJURE_CHECK_ERROR(add_recent_project(settings, {}, "Empty"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(
          add_recent_project(settings, utf8_path("projects/relative"), "Relative"),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(settings == before);
    }

    TEST_CASE("game_previews - custom ratios and pixels round trip and missing choices fall back to free") {
        editor_user_settings settings = {};
        auto &menu = settings.previews;
        menu.custom = {{"Poster", 4, 5}, {"TV", 720, 576, true}};
        menu.hidden = {"9:16", "TV"};
        menu.selected = "Poster";
        const auto loaded = parse_user_settings(serialise_user_settings(settings));
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().previews == menu);
        for (const auto name : {"9:16", "TV", "Deleted"}) {
            CAPTURE(name);
            menu.selected = name;
            const auto removed = parse_user_settings(serialise_user_settings(settings));
            CONJURE_REQUIRE_OK(removed);
            CHECK(removed.value().previews.selected == "free");
        }
        const auto damaged = parse_user_settings(
          R"({"gamePreviews":{"selected":"Broken","custom":[{"name":"Broken","width":0,"height":1,"pixels":true},)"
          R"({"name":"Bad","width":-1,"height":2,"pixels":false},{"name":"TV","width":1,"height":1,"pixels":true},)"
          R"({"name":"tv","width":2,"height":2,"pixels":true}]}})"
        );
        CONJURE_REQUIRE_OK(damaged);
        CHECK(damaged.value().previews.selected == "free");
        REQUIRE(damaged.value().previews.custom.size() == 1);
        CHECK(damaged.value().previews.custom.front().name == "TV");
    }

    TEST_CASE("parse_user_settings - reads every member") {
        const testing::temp_directory directory = {};
        const std::filesystem::path first = directory.path() / "first";
        const std::filesystem::path second = directory.path() / "second";
        const core::result<editor_user_settings> parsed = parse_user_settings(settings_text("Autumn", {first, second}));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().activeTheme == "Autumn");
        REQUIRE(parsed.value().recentProjects.size() == 2);
        CHECK(parsed.value().recentProjects[0].root == first.lexically_normal());
        CHECK(parsed.value().recentProjects[0].name == "first");
        CHECK(parsed.value().recentProjects[1].root == second.lexically_normal());
    }

    TEST_CASE("parse_user_settings - missing members keep their defaults and unknown members are ignored") {
        const core::result<editor_user_settings> empty = parse_user_settings("{}");
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value() == editor_user_settings{});

        const core::result<editor_user_settings> themeOnly = parse_user_settings(
          R"({"activeTheme": "Aurora", "futureScale": 1.25, "future": {"anything": [1, 2]}})"
        );
        CONJURE_REQUIRE_OK(themeOnly);
        CHECK(themeOnly.value().activeTheme == "Aurora");
        CHECK(themeOnly.value().recentProjects.empty());
        CHECK(themeOnly.value().uiScale == DEFAULT_UI_SCALE);
        CHECK(themeOnly.value().codeLigatures);
    }

    TEST_CASE("parse_user_settings - reads the UI scale and the code ligatures switch") {
        const core::result<editor_user_settings> parsed = parse_user_settings(
          R"({"activeTheme": "Aurora", "uiScale": 150, "codeLigatures": false})"
        );
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().uiScale == 150);
        CHECK_FALSE(parsed.value().codeLigatures);
        for (const u32 percent : {MIN_UI_SCALE, MAX_UI_SCALE}) {
            CAPTURE(percent);
            const core::result<editor_user_settings> edge =
              parse_user_settings(std::format(R"({{"uiScale": {}}})", percent));
            CONJURE_REQUIRE_OK(edge);
            CHECK(edge.value().uiScale == percent);
        }
    }

    TEST_CASE("parse_user_settings - reads the undo limits, their ends included") {
        const core::result<editor_user_settings> parsed = parse_user_settings(
          R"({"undoSteps": 200, "undoSizeMib": 512})"
        );
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().undoSteps == 200);
        CHECK(parsed.value().undoSizeMib == 512);
        for (const u32 steps : {MIN_UNDO_STEPS, MAX_UNDO_STEPS}) {
            CAPTURE(steps);
            const auto edge = parse_user_settings(std::format(R"({{"undoSteps": {}}})", steps));
            CONJURE_REQUIRE_OK(edge);
            CHECK(edge.value().undoSteps == steps);
            CHECK(edge.value().undoSizeMib == DEFAULT_UNDO_SIZE_MIB);
        }
        for (const u32 mib : {MIN_UNDO_SIZE_MIB, MAX_UNDO_SIZE_MIB}) {
            CAPTURE(mib);
            const auto edge = parse_user_settings(std::format(R"({{"undoSizeMib": {}}})", mib));
            CONJURE_REQUIRE_OK(edge);
            CHECK(edge.value().undoSizeMib == mib);
        }
    }

    TEST_CASE("parse_user_settings - duplicates and entries past the cap are put in canonical form") {
        const testing::temp_directory directory = {};
        std::vector<std::filesystem::path> roots = {};
        roots.push_back(directory.path() / "a");
        roots.push_back(directory.path() / "b");
        roots.push_back(directory.path() / "." / "a");
        for (usize index = 0; index < MAX_RECENT_PROJECTS; ++index) {
            roots.push_back(directory.path() / std::format("extra_{}", index));
        }
        const core::result<editor_user_settings> parsed = parse_user_settings(settings_text("Midnight", roots));
        CONJURE_REQUIRE_OK(parsed);
        const std::vector<recent_project> &projects = parsed.value().recentProjects;
        REQUIRE(projects.size() == MAX_RECENT_PROJECTS);
        // The first spelling of "a" is the most recent; its older duplicate is dropped, the oldest extras fall off.
        CHECK(projects[0].root == (directory.path() / "a").lexically_normal());
        CHECK(projects[1].root == (directory.path() / "b").lexically_normal());
        CHECK(projects[2].root == (directory.path() / "extra_0").lexically_normal());
        CHECK(projects[9].root == (directory.path() / "extra_7").lexically_normal());
    }

    TEST_CASE("parse_user_settings - compares the spellings of the roots and never asks the disk") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("CaseProject/project.json", "{}"));
        const std::filesystem::path root = directory.path() / "CaseProject";
        const std::filesystem::path otherCase = directory.path() / "caseproject";
        std::error_code error = {};
        const bool volumeIgnoresCase = std::filesystem::exists(otherCase, error);

        // Only the disk could call these one folder, so a file holding both keeps both: a load never waits on a
        // drive or share that is offline.
        const core::result<editor_user_settings> parsed = parse_user_settings(
          settings_text("Midnight", {otherCase, root})
        );
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed.value().recentProjects.size() == 2);
        CHECK(parsed.value().recentProjects[0].root == otherCase.lexically_normal());
        CHECK(parsed.value().recentProjects[1].root == root.lexically_normal());

        // Recording one of them asks the disk about the other.
        editor_user_settings recorded = parsed.value();
        CONJURE_REQUIRE_OK(add_recent_project(recorded, root, "CaseProject"));
        CHECK(recorded.recentProjects.size() == (volumeIgnoresCase ? 1 : 2));
        CHECK(recorded.recentProjects.front().root == root.lexically_normal());
    }

    TEST_CASE("parse_user_settings - text that is not JSON is PARSE_FAILURE") {
        for (const std::string_view text : {"", "{", "not json", "{\"activeTheme\": \"Midnight\",}"}) {
            CAPTURE(text);
            CONJURE_CHECK_ERROR(parse_user_settings(text), core::error_code::PARSE_FAILURE);
        }
    }

    TEST_CASE("parse_user_settings - a member of the wrong type or value is INVALID_ARGUMENT naming it") {
        struct bad_file {
            std::string_view text = {};
            std::string_view member = {};
        };
        const std::array<bad_file, 23> files = {{
          {R"({"warnUnrecorded": "no"})", "warnUnrecorded"},
          {R"([1, 2])", "object"},
          {R"("Midnight")", "object"},
          {R"({"schema_version": 2})", "schema_version"},
          {R"({"schema_version": "1"})", "schema_version"},
          {R"({"activeTheme": 5})", "activeTheme"},
          {R"({"activeTheme": ""})", "activeTheme"},
          {R"({"uiScale": 1.25})", "uiScale"},
          {R"({"uiScale": 49})", "uiScale"},
          {R"({"uiScale": 301})", "uiScale"},
          {R"({"uiScale": "150"})", "uiScale"},
          {R"({"codeLigatures": 1})", "codeLigatures"},
          {R"({"undoSteps": 15})", "undoSteps"},
          {R"({"undoSteps": 10001})", "undoSteps"},
          {R"({"undoSteps": 99.5})", "undoSteps"},
          {R"({"undoSizeMib": 63})", "undoSizeMib"},
          {R"({"undoSizeMib": 65537})", "undoSizeMib"},
          {R"({"undoSizeMib": "512"})", "undoSizeMib"},
          {R"({"recentProjects": {}})", "recentProjects"},
          {R"({"recentProjects": [5]})", "recentProjects[0]"},
          {R"({"recentProjects": [{"root": "x"}]})", "recentProjects[0]"},
          {R"({"recentProjects": [{"root": 3, "name": "x"}]})", "recentProjects[0]"},
          {R"({"recentProjects": [{"root": "relative/folder", "name": "x"}]})", "recentProjects[0].root"},
        }};
        for (const bad_file &file : files) {
            CAPTURE(file.text);
            const core::result<editor_user_settings> parsed = parse_user_settings(file.text);
            CONJURE_CHECK_ERROR(parsed, core::error_code::INVALID_ARGUMENT);
            if (!parsed.has_value()) {
                CHECK(parsed.get_error().message().find(file.member) != std::string::npos);
            }
        }
    }

    TEST_CASE("serialise_user_settings - round trips through parse_user_settings, unicode included") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        settings.activeTheme = "Deep Ocean";
        settings.uiScale = 125;
        settings.codeLigatures = false;
        settings.undoSteps = 300;
        settings.undoSizeMib = 1024;
        settings.warnUnrecorded = false;
        // A German folder name with an umlaut and a Cyrillic one, in UTF-8 bytes.
        const std::filesystem::path unicodeRoot = directory.path() / utf8_path("Spiel von J\xC3\xBCrgen");
        const std::filesystem::path cyrillicRoot = directory.path() / utf8_path("\xD0\xB8\xD0\xB3\xD1\x80\xD0\xB0");
        CONJURE_REQUIRE_OK(add_recent_project(settings, cyrillicRoot, "\xD0\x98\xD0\xB3\xD1\x80\xD0\xB0"));
        CONJURE_REQUIRE_OK(add_recent_project(settings, unicodeRoot, ""));
        const std::string text = serialise_user_settings(settings);
        // The file stores UTF-8 and forward slashes.
        CHECK(text.find("Spiel von J\xC3\xBCrgen") != std::string::npos);
        CHECK(text.find('\\') == std::string::npos);
        CHECK(text.find("\"schema_version\": 1") != std::string::npos);
        CHECK(text.find("\"uiScale\": 125") != std::string::npos);
        CHECK(text.find("\"codeLigatures\": false") != std::string::npos);
        CHECK(text.find("\"undoSteps\": 300") != std::string::npos);
        CHECK(text.find("\"undoSizeMib\": 1024") != std::string::npos);
        CHECK(text.find("\"warnUnrecorded\": false") != std::string::npos);
        const core::result<editor_user_settings> parsed = parse_user_settings(text);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == settings);
        CHECK(parsed.value().recentProjects[0].name == "Spiel von J\xC3\xBCrgen");
    }

    TEST_CASE("parse_user_settings - columnWidths keeps its good entries and drops each bad one on its own (#352)") {
        testing::log_capture logs = {};
        const std::string text = std::format(
          R"({{"activeTheme": "Dusk", "columnWidths": {{"inspector:Transform": 120.5, "table:assets/Type": 4096,
          "text": "wide", "zero": 0, "negative": -3, "huge": 4097, "": 50, "{}": 60}}}})",
          std::string(MAX_COLUMN_WIDTH_KEY + 1, 'k')
        );
        const core::result<editor_user_settings> parsed = parse_user_settings(text);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().columnWidths ==
              std::map<std::string, f32, std::less<>>{{"inspector:Transform", 120.5f}, {"table:assets/Type", 4096.0f}});
        // A member that is no object is dropped alone; the other settings stay usable.
        const auto notObject = parse_user_settings(R"({"activeTheme": "Dusk", "columnWidths": [1]})");
        CONJURE_REQUIRE_OK(notObject);
        CHECK(notObject.value().columnWidths.empty());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("user settings - a bad Inspector default falls back independently of the other form") {
        const auto rotation = parse_user_settings(
          R"({"activeTheme":"Dusk","rotationForm":"quaternion","colourForm":"xyz"})"
        );
        CONJURE_REQUIRE_OK(rotation);
        CHECK(rotation.value().rotationForm == "quaternion");
        CHECK(rotation.value().colourForm == "rgba");
        const auto colour = parse_user_settings(
          R"({"activeTheme":"Dusk","rotationForm":"hsva","colourForm":"rgba255"})"
        );
        CONJURE_REQUIRE_OK(colour);
        CHECK(colour.value().colourForm == "rgba255");
        CHECK(colour.value().rotationForm == "angles");
        const auto missing = parse_user_settings(R"({"activeTheme":"Dusk"})");
        CONJURE_REQUIRE_OK(missing);
        CHECK(missing.value().colourForm == "rgba");
        CHECK(missing.value().rotationForm == "angles");
    }

    TEST_CASE("user settings - #430 valueForms keeps its good entries, set_value_form forgets one for an empty form") {
        testing::log_capture logs = {};
        const std::string text = std::format(
          R"({{"activeTheme": "Dusk", "valueForms": {{"a.rotation": "quaternion", "b.rotation": 4, "c.rotation": "",
          "": "quaternion", "{}": "quaternion", "d.rotation": "{}"}}}})",
          std::string(MAX_VALUE_FORM_KEY + 1, 'k'),
          std::string(MAX_VALUE_FORM + 1, 'f')
        );
        const core::result<editor_user_settings> parsed = parse_user_settings(text);
        CONJURE_REQUIRE_OK(parsed);
        const std::map<std::string, std::string, std::less<>> kept = {{"a.rotation", "quaternion"}};
        CHECK(parsed.value().valueForms == kept);
        const auto notObject = parse_user_settings(R"({"activeTheme": "Dusk", "valueForms": [1]})");
        CONJURE_REQUIRE_OK(notObject);
        CHECK(notObject.value().valueForms.empty());
        CHECK(logs.count(core::log_level::WARN) == 0);

        editor_user_settings settings = {};
        CHECK(serialise_user_settings(settings).find("valueForms") == std::string::npos);
        set_value_form(settings, "a.rotation", "quaternion");
        const core::result<editor_user_settings> again = parse_user_settings(serialise_user_settings(settings));
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().valueForms == kept);
        set_value_form(settings, "a.rotation", "");
        CHECK(settings.valueForms.empty());
    }

    TEST_CASE("user settings - assetsView is written once chosen, a view of a newer editor leaves the list (#183)") {
        testing::log_capture logs = {};
        editor_user_settings settings = {};
        CHECK(settings.assetsView == assets_view::LIST);
        CHECK(serialise_user_settings(settings).find("assetsView") == std::string::npos);
        settings.assetsView = assets_view::TILES;
        const std::string text = serialise_user_settings(settings);
        CHECK(text.find("\"assetsView\": \"tiles\"") != std::string::npos);
        const core::result<editor_user_settings> parsed = parse_user_settings(text);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == settings);
        for (const std::string_view other : {"\"gallery\"", "3", "null"}) {
            CAPTURE(other);
            const auto unknown = parse_user_settings(std::format("{{\"uiScale\": 125, \"assetsView\": {}}}", other));
            CONJURE_REQUIRE_OK(unknown);
            CHECK(unknown.value().assetsView == assets_view::LIST);
            CHECK(unknown.value().uiScale == 125);
        }
        CHECK(to_string(static_cast<assets_view>(9)).empty());
        CHECK(logs.count(core::log_level::WARN) == 0);
        // Back to the list: the file says so, rather than keep the old choice.
        const testing::temp_directory directory = {};
        for (const assets_view view : {assets_view::TILES, assets_view::LIST}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [view](editor_user_settings &stored) {
                stored.assetsView = view;
            }));
            CHECK(load_user_settings(directory.path()).settings.assetsView == view);
        }
    }

    TEST_CASE("user_settings - #276 Console levels include none and reject out-of-range and fractional masks") {
        const auto parsed = parse_user_settings(R"({"consoleLevels":0,"groupDuplicates":false})");
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().consoleLevels == 0);
        CHECK_FALSE(parsed.value().groupDuplicates);
        const auto saved = parse_user_settings(serialise_user_settings(parsed.value()));
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value() == parsed.value());
        for (const auto text : {"-1", "64", "1.5", "false"}) {
            const auto invalid = parse_user_settings(std::string("{\"consoleLevels\":") + text + "}");
            CONJURE_REQUIRE_OK(invalid);
            CHECK(invalid.value().consoleLevels == 0b111100u);
            CHECK(invalid.value().groupDuplicates);
        }
    }

    TEST_CASE("user_settings - the lock of a scale is off until it is chosen, and is remembered (#553)") {
        CHECK_FALSE(editor_user_settings{}.scaleLock);
        CHECK(serialise_user_settings(editor_user_settings{}).find("scaleLock") == std::string::npos);
        const auto unknown = parse_user_settings(R"({"scaleLock":"future"})");
        CONJURE_REQUIRE_OK(unknown);
        CHECK_FALSE(unknown.value().scaleLock);
        const testing::temp_directory directory = {};
        for (const bool locked : {true, false}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [locked](editor_user_settings &settings) {
                settings.scaleLock = locked;
            }));
            CHECK(load_user_settings(directory.path()).settings.scaleLock == locked);
        }
    }

    TEST_CASE("user_settings - picture tabs remember the background and frame choices separately") {
        const testing::temp_directory directory = {};
        const auto initial = load_user_settings(directory.path()).settings;
        CHECK(initial.pictureChecker);
        CHECK(initial.pictureFrames);
        for (const bool frames : {false, true}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [frames](editor_user_settings &settings) {
                settings.pictureFrames = frames;
                settings.pictureChecker = !frames;
            }));
            const auto saved = load_user_settings(directory.path()).settings;
            CHECK(saved.pictureChecker != frames);
            CHECK(saved.pictureFrames == frames);
        }
    }

    TEST_CASE("user_settings - #495 Game comes forward by default and remembers an explicit opt-out") {
        CHECK(editor_user_settings{}.showOnPlay);
        const auto unknown = parse_user_settings(R"({"showOnPlay":"future"})");
        CONJURE_REQUIRE_OK(unknown);
        CHECK(unknown.value().showOnPlay);
        const testing::temp_directory directory = {};
        for (const bool show : {false, true}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [show](editor_user_settings &settings) {
                settings.showOnPlay = show;
            }));
            CHECK(load_user_settings(directory.path()).settings.showOnPlay == show);
        }
    }

    TEST_CASE("user_settings - checking the exported game defaults on and persists just this preference") {
        CHECK(editor_user_settings{}.checkGameStartup);
        const auto unknown = parse_user_settings(R"({"checkGameStartup":"future"})");
        CONJURE_REQUIRE_OK(unknown);
        CHECK(unknown.value().checkGameStartup);
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.showOnPlay = false;
        }));
        for (const bool check : {false, true}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [check](editor_user_settings &settings) {
                settings.checkGameStartup = check;
            }));
            const auto settings = load_user_settings(directory.path()).settings;
            CHECK(settings.checkGameStartup == check);
            CHECK_FALSE(settings.showOnPlay);
        }
    }

    TEST_CASE("user_settings - export targets are optional and independent of startup checks and other hosts") {
        CHECK(serialise_user_settings({}).find("exportTargets") == std::string::npos);
        const auto malformed = parse_user_settings(R"({"exportTargets":{"bad":false},"checkGameStartup":false})");
        CONJURE_REQUIRE_OK(malformed);
        CHECK(malformed.value().exportTargets.empty());
        CHECK_FALSE(malformed.value().checkGameStartup);
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.exportTargets["windows:C:/Demo"] = "d3d12";
            settings.exportTargets["linux:/home/demo"] = "vulkan";
        }));
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.checkGameStartup = false;
        }));
        auto saved = load_user_settings(directory.path()).settings;
        REQUIRE(saved.exportTargets.size() == 2);
        CHECK(saved.exportTargets["windows:C:/Demo"] == "d3d12");
        CHECK(saved.exportTargets["linux:/home/demo"] == "vulkan");
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.exportTargets.erase("windows:C:/Demo");
        }));
        saved = load_user_settings(directory.path()).settings;
        CHECK_FALSE(saved.checkGameStartup);
        REQUIRE(saved.exportTargets.size() == 1);
        CHECK(saved.exportTargets["linux:/home/demo"] == "vulkan");
    }

    TEST_CASE("user_settings - compiling the scripts after Generate UI defaults on and persists just this preference") {
        CHECK(editor_user_settings{}.recompileScriptsAfterUi);
        CHECK(serialise_user_settings({}).find("recompileScriptsAfterUi") == std::string::npos);
        const auto unknown = parse_user_settings(R"({"recompileScriptsAfterUi":"future"})");
        CONJURE_REQUIRE_OK(unknown);
        CHECK(unknown.value().recompileScriptsAfterUi);
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.checkGameStartup = false;
        }));
        for (const bool compile : {false, true}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [compile](editor_user_settings &settings) {
                settings.recompileScriptsAfterUi = compile;
            }));
            const auto settings = load_user_settings(directory.path()).settings;
            CHECK(settings.recompileScriptsAfterUi == compile);
            CHECK_FALSE(settings.checkGameStartup);
        }
    }

    TEST_CASE("regression - #435 matching the game exposure is on unless explicitly turned off") {
        const editor_user_settings defaults = {};
        CHECK(defaults.matchGameExposure);
        CHECK(serialise_user_settings(defaults).find("matchGameExposure") == std::string::npos);
        const auto unknown = parse_user_settings(R"({"matchGameExposure": "future", "uiScale": 125})");
        CONJURE_REQUIRE_OK(unknown);
        CHECK(unknown.value().matchGameExposure);
        CHECK(unknown.value().uiScale == 125);
        const testing::temp_directory directory = {};
        for (const bool match : {false, true}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [match](editor_user_settings &settings) {
                settings.matchGameExposure = match;
            }));
            CHECK(load_user_settings(directory.path()).settings.matchGameExposure == match);
        }
    }

    TEST_CASE("user_settings - unknown graphics values fall back alone") {
        testing::log_capture logs = {};
        const editor_user_settings defaults = {};
        CHECK(defaults.graphicsBackend == engine::rhi_backend_choice::AUTO);
        CHECK(defaults.gpuValidation == engine::gpu_validation_level::OFF);
        const std::string text = serialise_user_settings(defaults);
        CHECK(text.find("graphicsBackend") == std::string::npos);
        CHECK(text.find("gpuValidation") == std::string::npos);
        for (const auto backend : {engine::rhi_backend_choice::D3D12, engine::rhi_backend_choice::VULKAN}) {
            editor_user_settings chosen = {};
            chosen.graphicsBackend = backend;
            chosen.gpuValidation = engine::gpu_validation_level::GPU_BASED;
            const auto parsed = parse_user_settings(serialise_user_settings(chosen));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == chosen);
        }
        for (const std::string_view other : {"\"metal\"", "\"null\"", "\"Vulkan\"", "3", "null"}) {
            CAPTURE(other);
            const auto wrongBackend = parse_user_settings(std::format(
              R"({{"uiScale": 125, "graphicsBackend": {}, "gpuValidation": "debug_layer"}})", other
            ));
            CONJURE_REQUIRE_OK(wrongBackend);
            CHECK(wrongBackend.value().graphicsBackend == engine::rhi_backend_choice::AUTO);
            CHECK(wrongBackend.value().gpuValidation == engine::gpu_validation_level::DEBUG_LAYER);
            CHECK(wrongBackend.value().uiScale == 125);
            const auto wrongValidation = parse_user_settings(std::format(
              R"({{"graphicsBackend": "vulkan", "gpuValidation": {}}})", other
            ));
            CONJURE_REQUIRE_OK(wrongValidation);
            CHECK(wrongValidation.value().graphicsBackend == engine::rhi_backend_choice::VULKAN);
            CHECK(wrongValidation.value().gpuValidation == engine::gpu_validation_level::OFF);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        // The null device is no choice a person makes, so a save refuses what a load would drop.
        const testing::temp_directory directory = {};
        editor_user_settings null = {};
        null.graphicsBackend = engine::rhi_backend_choice::NULL_DEVICE;
        CHECK_FALSE(save_user_settings(directory.path(), null).has_value());
    }

    TEST_CASE("peek_user_settings - gives what a load gives, without its warnings") {
        const testing::temp_directory directory = {};
        CHECK(peek_user_settings({}) == editor_user_settings{});
        CHECK(peek_user_settings(directory.path()) == editor_user_settings{});
        CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.graphicsBackend = engine::rhi_backend_choice::VULKAN;
        }));
        CHECK(peek_user_settings(directory.path()).graphicsBackend == engine::rhi_backend_choice::VULKAN);
        testing::log_capture logs = {};
        std::ofstream(directory.path() / USER_SETTINGS_FILE_NAME, std::ios::binary | std::ios::trunc) << "{ broken";
        CHECK(peek_user_settings(directory.path()) == editor_user_settings{});
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("user settings - boxSelection is encompass until another is chosen, and written from then on (#381)") {
        testing::log_capture logs = {};
        editor_user_settings settings = {};
        CHECK(settings.boxSelection == box_selection::ENCOMPASS);
        CHECK(serialise_user_settings(settings).find("boxSelection") == std::string::npos);
        for (const box_selection style : {box_selection::INTERSECT, box_selection::ORIGIN}) {
            settings.boxSelection = style;
            CHECK(parse_box_selection(to_string(style)) == style);
            const core::result<editor_user_settings> parsed = parse_user_settings(serialise_user_settings(settings));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == settings);
        }
        for (const std::string_view other : {"\"touch\"", "3", "null"}) {
            CAPTURE(other);
            const auto unknown = parse_user_settings(std::format("{{\"uiScale\": 125, \"boxSelection\": {}}}", other));
            CONJURE_REQUIRE_OK(unknown);
            CHECK(unknown.value().boxSelection == box_selection::ENCOMPASS);
            CHECK(unknown.value().uiScale == 125);
        }
        CHECK(to_string(static_cast<box_selection>(9)).empty());
        CHECK_FALSE(parse_box_selection("").has_value());
        CHECK(logs.count(core::log_level::WARN) == 0);
        // Back to the default: the file says so, rather than keep the old choice.
        const testing::temp_directory directory = {};
        for (const box_selection style : {box_selection::ORIGIN, box_selection::ENCOMPASS}) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [style](editor_user_settings &stored) {
                stored.boxSelection = style;
            }));
            CHECK(load_user_settings(directory.path()).settings.boxSelection == style);
        }
    }

    TEST_CASE("user settings - #469 lastOpened round trips, and a value that is no time is not known") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "old", "Old"));
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "new", "New", 1798459200));
        const std::string text = serialise_user_settings(settings);
        const core::result<editor_user_settings> parsed = parse_user_settings(text);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == settings);
        // A project whose time nobody knows has no member for it, as in the files of older editors.
        const core::result<core::json::document> document = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(document);
        CHECK(document.value().root()["recentProjects"][0]["lastOpened"].as_i64() == 1798459200);
        CHECK_FALSE(document.value().root()["recentProjects"][1].contains("lastOpened"));

        const std::string root = generic_utf8(directory.path() / "game");
        for (const std::string_view other : {"-5", "\"yesterday\"", "1.5", "null", "18446744073709551615"}) {
            CAPTURE(other);
            const auto unknown = parse_user_settings(std::format(
              "{{\"recentProjects\": [{{\"root\": \"{}\", \"name\": \"Game\", \"lastOpened\": {}}}]}}",
              root,
              other
            ));
            CONJURE_REQUIRE_OK(unknown);
            REQUIRE(unknown.value().recentProjects.size() == 1);
            CHECK(unknown.value().recentProjects.front().lastOpened == 0);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("parse_user_settings - #469 the entry a duplicate leaves has the later time") {
        const testing::temp_directory directory = {};
        const std::string root = generic_utf8(directory.path() / "game");
        const auto parsed = parse_user_settings(std::format(
          "{{\"recentProjects\": [{{\"root\": \"{0}\", \"name\": \"Now\", \"lastOpened\": 20}}, "
          "{{\"root\": \"{0}/\", \"name\": \"Before\", \"lastOpened\": 30}}]}}",
          root
        ));
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed.value().recentProjects.size() == 1);
        CHECK(parsed.value().recentProjects.front().name == "Now");
        CHECK(parsed.value().recentProjects.front().lastOpened == 30);
    }

    TEST_CASE("user settings - #469 newProjectLocation is written once there is one, and only a full path counts") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        CHECK(serialise_user_settings(settings).find("newProjectLocation") == std::string::npos);
        settings.newProjectLocation = (directory.path() / utf8_path("Mes jeux \xC3\xA9t\xC3\xA9")).lexically_normal();
        const core::result<editor_user_settings> parsed = parse_user_settings(serialise_user_settings(settings));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == settings);
        for (const std::string_view other : {"\"games\"", "\"\"", "4", "null"}) {
            CAPTURE(other);
            const auto unknown = parse_user_settings(
              std::format("{{\"uiScale\": 125, \"newProjectLocation\": {}}}", other)
            );
            CONJURE_REQUIRE_OK(unknown);
            CHECK(unknown.value().newProjectLocation.empty());
            CHECK(unknown.value().uiScale == 125);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("update_user_settings - two editors keep each other's widths, the last writer wins on a key (#352)") {
        const testing::temp_directory directory = {};
        const auto write = [&directory](std::string_view key, std::optional<f32> width) {
            CONJURE_REQUIRE_OK(update_user_settings(directory.path(), [key, width](editor_user_settings &settings) {
                set_column_width(settings, key, width);
            }));
        };
        write("inspector:Transform", 100.0f);  // the first editor
        write("table:assets/Type", 200.0f);    // the second, which never loaded the first's width
        write("inspector:Transform", 140.0f);  // the second again: the last writer wins
        CHECK(load_user_settings(directory.path()).settings.columnWidths ==
              std::map<std::string, f32, std::less<>>{{"inspector:Transform", 140.0f}, {"table:assets/Type", 200.0f}});
    }

    TEST_CASE("load_user_settings - a missing folder or file gives the defaults without a message") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        const user_settings_load missingFile = load_user_settings(directory.path());
        CHECK(missingFile.state == user_settings_state::MISSING);
        CHECK(missingFile.settings == editor_user_settings{});
        CHECK(missingFile.problem.empty());
        const user_settings_load missingFolder = load_user_settings(directory.path() / "not" / "there");
        CHECK(missingFolder.state == user_settings_state::MISSING);
        const user_settings_load noFolder = load_user_settings({});
        CHECK(noFolder.state == user_settings_state::MISSING);
        CHECK(noFolder.settings == editor_user_settings{});
        CHECK(logs.count(core::log_level::WARN) == 0);
        // Loading writes nothing.
        CHECK(folder_entries(directory.path()).empty());
    }

    TEST_CASE("load_user_settings - reads the file save_user_settings wrote") {
        const testing::temp_directory directory = {};
        editor_user_settings settings = {};
        settings.activeTheme = "Synthwave";
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "one", "One"));
        CONJURE_REQUIRE_OK(save_user_settings(directory.path(), settings));
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::LOADED);
        CHECK(loaded.settings == settings);
        CHECK(loaded.problem.empty());
    }

    TEST_CASE("load_user_settings - a malformed file gives one WARN and the defaults and is left as it is") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        const std::string_view broken = "{\"activeTheme\": \"Autumn\", ";
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_FILE_NAME, broken));
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::INVALID);
        CHECK(loaded.settings == editor_user_settings{});
        CHECK_FALSE(loaded.problem.empty());
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "editor_settings.json.bak"));
        CHECK(read_bytes(directory.file(USER_SETTINGS_FILE_NAME)) == broken);
    }

    TEST_CASE("load_user_settings - a wrong-typed file gives one WARN and the defaults") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_FILE_NAME, R"({"activeTheme": ["Autumn"]})"));
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::INVALID);
        CHECK(loaded.settings == editor_user_settings{});
        CHECK(loaded.problem.find("activeTheme") != std::string::npos);
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("load_user_settings - a file that cannot be read gives one WARN and the defaults") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        // A folder where the file belongs: it exists, and reading it fails.
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME), error));
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::UNREADABLE);
        CHECK(loaded.settings == editor_user_settings{});
        CHECK_FALSE(loaded.problem.empty());
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("save_user_settings - creates the folder and writes pretty UTF-8 JSON atomically") {
        const testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "nested" / "Conjure";
        editor_user_settings settings = {};
        CONJURE_REQUIRE_OK(add_recent_project(settings, directory.path() / "game", "Game"));
        CONJURE_REQUIRE_OK(save_user_settings(folder, settings));
        // Only the file: the temporary sibling of the atomic write is gone.
        CHECK(folder_entries(folder) == std::vector<std::string>{"editor_settings.json"});
        const std::string text = read_bytes(folder / USER_SETTINGS_FILE_NAME);
        CHECK(text.find("\n    \"activeTheme\": \"Midnight\"") != std::string::npos);
        CHECK(text.ends_with("\n"));
        const core::result<editor_user_settings> parsed = parse_user_settings(text);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == settings);
    }

    TEST_CASE("save_user_settings - copies a malformed file to editor_settings.json.bak before writing") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        const std::string_view broken = "{ this is not json";
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_FILE_NAME, broken));
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_BACKUP_FILE_NAME, "an older backup"));
        editor_user_settings settings = {};
        settings.activeTheme = "Aurora";
        CONJURE_REQUIRE_OK(save_user_settings(directory.path(), settings));
        // The broken file survives, byte for byte, as the backup (replacing the older one).
        CHECK(read_bytes(directory.file(USER_SETTINGS_BACKUP_FILE_NAME)) == broken);
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::LOADED);
        CHECK(loaded.settings.activeTheme == "Aurora");
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "copied to editor_settings.json.bak"));
        const std::vector<std::string> expected = {"editor_settings.json", "editor_settings.json.bak"};
        CHECK(folder_entries(directory.path()) == expected);
    }

    TEST_CASE("update_user_settings - the backup holds the bytes the save judged, not a file another editor wrote "
      "meanwhile") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        // A hand edit with a byte order mark and a trailing comma: unusable, and kept byte for byte.
        const std::string_view broken = "\xEF\xBB\xBF{\"activeTheme\": \"Autumn\",}";
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_FILE_NAME, broken));
        editor_user_settings usable = {};
        usable.activeTheme = "Aurora";
        const std::string usableText = serialise_user_settings(usable);

        // The change runs between the read and the save: another editor that judged the same file has just put it
        // aside and saved usable settings in its place.
        const core::result<editor_user_settings> updated = update_user_settings(
          directory.path(),
          [&directory, broken, &usableText](editor_user_settings &settings) {
              CHECK(directory.write_text(USER_SETTINGS_BACKUP_FILE_NAME, broken).has_value());
              CHECK(directory.write_text(USER_SETTINGS_FILE_NAME, usableText).has_value());
              settings.activeTheme = "Synthwave";
          }
        );
        CONJURE_REQUIRE_OK(updated);
        // The user's original is still the backup; of the two changes the last one wins.
        CHECK(read_bytes(directory.file(USER_SETTINGS_BACKUP_FILE_NAME)) == broken);
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::LOADED);
        CHECK(loaded.settings.activeTheme == "Synthwave");
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("load_user_settings - a file that starts with a UTF-8 byte order mark is read") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_FILE_NAME, "\xEF\xBB\xBF{\"activeTheme\": \"Autumn\"}"));
        const user_settings_load loaded = load_user_settings(directory.path());
        CHECK(loaded.state == user_settings_state::LOADED);
        CHECK(loaded.settings.activeTheme == "Autumn");
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("save_user_settings - keeps the members this version does not know") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(
          USER_SETTINGS_FILE_NAME,
          R"({"schema_version": 1, "futureScale": 1.5, "activeTheme": "Autumn", "future": {"list": [1, 2]}})"
        ));
        editor_user_settings settings = {};
        settings.activeTheme = "Aurora";
        CONJURE_REQUIRE_OK(save_user_settings(directory.path(), settings));
        const core::result<core::json::document> document = core::json::document::parse_file(
          directory.file(USER_SETTINGS_FILE_NAME)
        );
        CONJURE_REQUIRE_OK(document);
        CHECK(document.value().root()["futureScale"].as_f64() == doctest::Approx(1.5));
        CHECK(document.value().root()["uiScale"].as_i64() == 100);
        CHECK(document.value().root()["codeLigatures"].as_bool());
        CHECK(document.value().root()["future"]["list"].size() == 2);
        CHECK(document.value().root()["activeTheme"].as_string() == "Aurora");
        CHECK(document.value().root()["recentProjects"].is_array());
        // No backup: the file was usable.
        CHECK_FALSE(std::filesystem::exists(directory.file(USER_SETTINGS_BACKUP_FILE_NAME)));
    }

    TEST_CASE("user_settings - saving another preference preserves unknown Game preview entries") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(
          USER_SETTINGS_FILE_NAME,
          R"({"gamePreviews":{"selected":"Folded","hidden":["4:3","Wide"],"hinge":17,)"
          R"("custom":[{"name":"Poster","width":4,"height":5,"pixels":false,"inset":9}]}})"
        ));
        const auto updated = update_user_settings(directory.path(), [](editor_user_settings &settings) {
            settings.showOnPlay = false;
        });
        CONJURE_REQUIRE_OK(updated);
        CHECK(updated.value().previews.selected == "free");
        const auto document = core::json::document::parse_file(directory.file(USER_SETTINGS_FILE_NAME));
        CONJURE_REQUIRE_OK(document);
        const auto root = document.value().root();
        CHECK_FALSE(root["showOnPlay"].as_bool(true));
        const auto menu = root["gamePreviews"];
        CHECK(menu["selected"].as_string() == "Folded");
        REQUIRE(menu["hidden"].size() == 2);
        CHECK(menu["hidden"][1].as_string() == "Wide");
        CHECK(menu["hinge"].as_i64() == 17);
        CHECK(menu["custom"][0]["inset"].as_i64() == 9);
    }

    TEST_CASE("save_user_settings - a file that cannot be read is not written over") {
        const testing::temp_directory directory = {};
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME), error));
        CHECK_FALSE(save_user_settings(directory.path(), editor_user_settings{}).has_value());
        CHECK(std::filesystem::is_directory(directory.file(USER_SETTINGS_FILE_NAME)));
        CHECK_FALSE(std::filesystem::exists(directory.file(USER_SETTINGS_BACKUP_FILE_NAME)));
    }

    TEST_CASE("save_user_settings - settings it could not read back are INVALID_ARGUMENT, nothing written") {
        const testing::temp_directory directory = {};
        editor_user_settings noTheme = {};
        noTheme.activeTheme.clear();
        CONJURE_CHECK_ERROR(save_user_settings(directory.path(), noTheme), core::error_code::INVALID_ARGUMENT);
        editor_user_settings relative = {};
        relative.recentProjects.push_back({utf8_path("relative/project"), "Relative"});
        CONJURE_CHECK_ERROR(save_user_settings(directory.path(), relative), core::error_code::INVALID_ARGUMENT);
        editor_user_settings relativeLocation = {};
        relativeLocation.newProjectLocation = utf8_path("relative/games");
        CONJURE_CHECK_ERROR(
          save_user_settings(directory.path(), relativeLocation),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(save_user_settings({}, editor_user_settings{}), core::error_code::INVALID_ARGUMENT);
        for (const u32 percent : {MIN_UI_SCALE - 1, MAX_UI_SCALE + 1}) {
            CAPTURE(percent);
            editor_user_settings scaled = {};
            scaled.uiScale = percent;
            CONJURE_CHECK_ERROR(save_user_settings(directory.path(), scaled), core::error_code::INVALID_ARGUMENT);
        }
        for (const u32 steps : {MIN_UNDO_STEPS - 1, MAX_UNDO_STEPS + 1}) {
            CAPTURE(steps);
            editor_user_settings limited = {};
            limited.undoSteps = steps;
            CONJURE_CHECK_ERROR(save_user_settings(directory.path(), limited), core::error_code::INVALID_ARGUMENT);
        }
        for (const u32 mib : {MIN_UNDO_SIZE_MIB - 1, MAX_UNDO_SIZE_MIB + 1}) {
            CAPTURE(mib);
            editor_user_settings limited = {};
            limited.undoSizeMib = mib;
            CONJURE_CHECK_ERROR(save_user_settings(directory.path(), limited), core::error_code::INVALID_ARGUMENT);
        }
        CHECK(folder_entries(directory.path()).empty());
    }

    TEST_CASE("update_user_settings - changes what the file holds at the moment of the change") {
        const testing::temp_directory directory = {};
        // Another editor saved a theme after this one started; this one changes the recent list only.
        editor_user_settings other = {};
        other.activeTheme = "High contrast";
        other.undoSteps = 64;
        other.undoSizeMib = 256;
        CONJURE_REQUIRE_OK(save_user_settings(directory.path(), other));
        const core::result<editor_user_settings> updated = update_user_settings(
          directory.path(),
          [&directory](editor_user_settings &settings) {
              CHECK(settings.activeTheme == "High contrast");
              CHECK(add_recent_project(settings, directory.path() / "mine", "Mine").has_value());
          }
        );
        CONJURE_REQUIRE_OK(updated);
        CHECK(updated.value().activeTheme == "High contrast");
        CHECK(updated.value().undoSteps == 64);
        CHECK(updated.value().undoSizeMib == 256);
        REQUIRE(updated.value().recentProjects.size() == 1);
        CHECK(load_user_settings(directory.path()).settings == updated.value());
    }

    TEST_CASE("record_recent_project - keeps the entries another editor recorded meanwhile") {
        const testing::temp_directory directory = {};
        const std::filesystem::path config = directory.path() / "config";
        // Two editors share the folder; each records its project without having reloaded the file.
        CONJURE_REQUIRE_OK(record_recent_project(config, directory.path() / "first", "First", 11));
        const core::result<editor_user_settings> second = record_recent_project(
          config,
          directory.path() / "second",
          "Second",
          22
        );
        CONJURE_REQUIRE_OK(second);
        REQUIRE(second.value().recentProjects.size() == 2);
        CHECK(second.value().recentProjects[0].name == "Second");
        CHECK(second.value().recentProjects[0].lastOpened == 22);
        CHECK(second.value().recentProjects[1].name == "First");
        CHECK(second.value().recentProjects[1].lastOpened == 11);
        CHECK(load_user_settings(config).settings == second.value());
    }

    TEST_CASE("record_recent_project - a root outside ASCII round trips through the file") {
        const testing::temp_directory directory = {};
        const std::string_view folder = "\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0 J\xC3\xBCrgen";
        const std::filesystem::path root = directory.path() / utf8_path(folder);
        CONJURE_REQUIRE_OK(record_recent_project(directory.path(), root, "J\xC3\xBCrgen's game"));
        const std::string text = read_bytes(directory.file(USER_SETTINGS_FILE_NAME));
        CHECK(text.find(folder) != std::string::npos);
        const user_settings_load loaded = load_user_settings(directory.path());
        REQUIRE(loaded.settings.recentProjects.size() == 1);
        CHECK(loaded.settings.recentProjects[0].root == root.lexically_normal());
        CHECK(loaded.settings.recentProjects[0].name == "J\xC3\xBCrgen's game");
    }

    TEST_CASE("record_recent_project - a relative root is INVALID_ARGUMENT and writes nothing") {
        const testing::temp_directory directory = {};
        CONJURE_CHECK_ERROR(
          record_recent_project(directory.path(), utf8_path("relative/game"), "Game"),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(folder_entries(directory.path()).empty());
    }

    TEST_CASE("record_recent_project - a malformed file is copied aside and the project recorded") {
        testing::log_capture logs = {};
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text(USER_SETTINGS_FILE_NAME, R"({"recentProjects": "oops"})"));
        const core::result<editor_user_settings> recorded = record_recent_project(
          directory.path(),
          directory.path() / "game",
          "Game"
        );
        CONJURE_REQUIRE_OK(recorded);
        CHECK(recorded.value().activeTheme == "Midnight");
        REQUIRE(recorded.value().recentProjects.size() == 1);
        CHECK(read_bytes(directory.file(USER_SETTINGS_BACKUP_FILE_NAME)) == R"({"recentProjects": "oops"})");
        CHECK(load_user_settings(directory.path()).state == user_settings_state::LOADED);
        CHECK(logs.count(core::log_level::WARN) == 1);
    }
}
