#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"

#include <chrono>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// theme_library.h (docs/design/04_editor.md 3.15): the built-in and user themes, the active theme with its fallback
// and its revision, the folder watch, and saving and deleting user themes. Every folder is a temp_directory; the
// watch is driven by explicit rescan() calls and explicit file times, never by waiting.

using namespace conjure;
using namespace conjure::editor;

namespace {
    [[nodiscard]] const theme &midnight() {
        REQUIRE_FALSE(builtin_themes().empty());
        return builtin_themes().front();
    }

    [[nodiscard]] theme_colour colour(std::string_view text) {
        const std::optional<theme_colour> parsed = parse_theme_colour(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }

    /// <summary>
    /// Midnight under another name, with one colour changed so the themes differ.
    /// </summary>
    [[nodiscard]] theme user_theme(std::string_view name, std::string_view prefab = "#5aa2fe") {
        theme value = midnight();
        value.name = std::string(name);
        value.colours.prefab = colour(prefab);
        return value;
    }

    /// <summary>
    /// A theme that parses but breaks the contrast rule.
    /// </summary>
    [[nodiscard]] theme dim_theme(std::string_view name) {
        theme value = user_theme(name);
        value.colours.text = colour("#5a5f68");
        return value;
    }

    void write_theme(const testing::temp_directory &folder, std::string_view fileName, const theme &value) {
        CONJURE_REQUIRE_OK(folder.write_text(fileName, serialise_theme(value)));
    }

    /// <summary>
    /// Moves a file's write time an hour on: a change the watch sees whatever the file system's time resolution.
    /// </summary>
    void touch_later(const std::filesystem::path &file) {
        std::error_code error = {};
        const std::filesystem::file_time_type stamp = std::filesystem::last_write_time(file, error);
        REQUIRE_FALSE(error);
        std::filesystem::last_write_time(file, stamp + std::chrono::hours(1), error);
        REQUIRE_FALSE(error);
    }

    [[nodiscard]] usize user_theme_count(const theme_library &library) {
        usize count = 0;
        for (const theme_entry &entry : library.entries()) {
            count += entry.builtIn ? 0 : 1;
        }
        return count;
    }
}

TEST_SUITE("editor/theme_library") {

    TEST_CASE("theme_library - starts with the built-ins, Midnight requested and active") {
        testing::log_capture logs = {};
        theme_library library = {};
        REQUIRE(library.entries().size() == builtin_themes().size());
        for (usize index = 0; index < library.entries().size(); ++index) {
            const theme_entry &entry = library.entries()[index];
            CAPTURE(entry.name);
            CHECK(entry.builtIn);
            CHECK(entry.parsed);
            CHECK(entry.valid());
            CHECK(entry.fileName.empty());
            CHECK(entry.value == builtin_themes()[index]);
        }
        CHECK(library.requested() == DEFAULT_THEME_NAME);
        CHECK(library.active() == midnight());
        CHECK(library.revision() == 0);
        CHECK(library.directory().empty());
        // Without a folder there is nothing to watch.
        CHECK_FALSE(library.rescan());
        library.reload();
        CHECK(library.entries().size() == builtin_themes().size());
        CHECK(logs.count() == 0);
    }

    TEST_CASE("theme_library - moves keep the themes") {
        const testing::temp_directory folder = {};
        write_theme(folder, "moved.conjure-theme.json", user_theme("Moved"));
        theme_library library = {};
        library.set_directory(folder.path());
        library.request("Moved");
        theme_library moved(std::move(library));
        CHECK(moved.active().name == "Moved");
        CHECK(moved.find("moved") != nullptr);
        theme_library assigned = {};
        assigned = std::move(moved);
        CHECK(assigned.active().name == "Moved");
        CHECK(assigned.revision() == 1);
    }

    TEST_CASE("theme_library - lists the user themes of its folder, valid or with their problems") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        write_theme(folder, "valid.conjure-theme.json", user_theme("Valid One"));
        write_theme(folder, "invalid.conjure-theme.json", dim_theme("Dim"));
        CONJURE_REQUIRE_OK(folder.write_text("broken.conjure-theme.json", "{ not json"));
        CONJURE_REQUIRE_OK(folder.write_text("notes.txt", "not a theme"));
        CONJURE_REQUIRE_OK(folder.write_text(".conjure-theme.json", "{}"));
        std::error_code ignored = {};
        std::filesystem::create_directories(folder.file("nested.conjure-theme.json"), ignored);

        theme_library library = {};
        library.set_directory(folder.path());
        CHECK(library.directory() == folder.path());
        // Built-ins first, then the files in name order; other files, nameless files and folders are not themes.
        REQUIRE(user_theme_count(library) == 3);
        const std::span<const theme_entry> entries = library.entries();
        const theme_entry &broken = entries[entries.size() - 3];
        const theme_entry &dim = entries[entries.size() - 2];
        const theme_entry &valid = entries[entries.size() - 1];

        CHECK(broken.fileName == "broken.conjure-theme.json");
        CHECK(broken.name == "broken");
        CHECK_FALSE(broken.parsed);
        CHECK_FALSE(broken.valid());
        REQUIRE(broken.problems.size() == 1);
        CHECK(broken.problems.front().rule == theme_rule::DOCUMENT);

        CHECK(dim.name == "Dim");
        CHECK(dim.parsed);
        CHECK_FALSE(dim.valid());
        CHECK(dim.problems.front().rule == theme_rule::CONTRAST);

        CHECK(valid.name == "Valid One");
        CHECK(valid.fileName == "valid.conjure-theme.json");
        CHECK(valid.valid());
        CHECK(valid.value == user_theme("Valid One"));
        CHECK(library.find("VALID ONE") == &valid);
        CHECK(library.find("Nope") == nullptr);
        // Listing invalid themes is no reason to warn: only applying one is.
        CHECK(logs.count() == 0);
    }

    TEST_CASE("theme_library - one name is one theme") {
        const testing::temp_directory folder = {};
        write_theme(folder, "a.conjure-theme.json", user_theme("Twin", "#5aa2f0"));
        write_theme(folder, "b.conjure-theme.json", user_theme("twin", "#5aa2f1"));
        theme_library library = {};
        library.set_directory(folder.path());
        const theme_entry *first = library.find("TWIN");
        REQUIRE(first != nullptr);
        CHECK(first->fileName == "a.conjure-theme.json");
        CHECK(first->valid());
        const theme_entry &second = library.entries().back();
        CHECK(second.fileName == "b.conjure-theme.json");
        CHECK_FALSE(second.valid());
        REQUIRE(second.problems.size() == 1);
        CHECK(second.problems.front().rule == theme_rule::NAME);
        CHECK(second.problems.front().message.find("a.conjure-theme.json") != std::string::npos);
    }

    TEST_CASE("theme_library - a requested theme applies when valid and falls back to Midnight with one warning") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        write_theme(folder, "valid.conjure-theme.json", user_theme("Valid One"));
        write_theme(folder, "dim.conjure-theme.json", dim_theme("Dim"));
        theme_library library = {};
        library.set_directory(folder.path());

        library.request("valid one");
        CHECK(library.requested() == "valid one");
        CHECK(library.active() == user_theme("Valid One"));
        CHECK(library.revision() == 1);
        // Asking again changes nothing.
        library.request("Valid One");
        CHECK(library.revision() == 1);

        library.request("Nope");
        CHECK(library.active() == midnight());
        CHECK(library.revision() == 2);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "no theme named 'Nope'"));
        // The same fallback is warned about once, however often it is resolved.
        library.request("Nope");
        library.reload();
        CHECK(logs.count(core::log_level::WARN) == 1);

        library.request("Dim");
        CHECK(library.active() == midnight());
        CHECK(library.revision() == 2);
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(logs.contains(core::log_level::WARN, "theme 'Dim' (dim.conjure-theme.json) cannot be applied"));

        library.request("");
        CHECK(library.requested() == DEFAULT_THEME_NAME);
        CHECK(library.active() == midnight());
        library.request("Synthwave");
        CHECK(library.active() == *find_builtin_theme("Synthwave"));
        CHECK(library.revision() == 3);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("theme_library - a theme whose file turns invalid keeps its last valid version") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        const std::filesystem::path file = folder.file("live.conjure-theme.json");
        write_theme(folder, "live.conjure-theme.json", user_theme("Live"));
        theme_library library = {};
        library.set_directory(folder.path());
        library.request("Live");
        REQUIRE(library.active() == user_theme("Live"));
        const u64 revision = library.revision();

        // A half-typed edit: the file no longer parses.
        CONJURE_REQUIRE_OK(folder.write_text("live.conjure-theme.json", "{\"name\": \"Live\", \"colours\": {"));
        touch_later(file);
        CHECK(library.rescan());
        CHECK_FALSE(library.find("Live")->valid());
        CHECK(library.active() == user_theme("Live"));
        CHECK(library.revision() == revision);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "its last valid version stays"));

        // Fixed, with new values: those apply.
        write_theme(folder, "live.conjure-theme.json", user_theme("Live", "#5aa2f2"));
        touch_later(file);
        CHECK(library.rescan());
        CHECK(library.active() == user_theme("Live", "#5aa2f2"));
        CHECK(library.revision() == revision + 1);
        CHECK(logs.count(core::log_level::WARN) == 1);

        // Another theme in between: an invalid file of a theme that is not showing falls back to Midnight.
        library.request("Aurora");
        CONJURE_REQUIRE_OK(folder.write_text("live.conjure-theme.json", "[]"));
        touch_later(file);
        CHECK(library.rescan());
        library.request("Live");
        CHECK(library.active() == midnight());
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("regression - theme_library a theme whose file stem is not its name keeps its last valid version") {
        // A file that no longer parses is listed under its stem; "Ocean Copy" lives in ocean-copy.conjure-theme.json,
        // so finding the broken file by the theme's name failed and the editor flashed to Midnight mid-edit.
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        theme_library library = {};
        library.set_directory(folder.path());
        const core::result<std::string> saved = library.save(user_theme("Ocean Copy"));
        CONJURE_REQUIRE_OK(saved);
        REQUIRE(saved.value() == "ocean-copy.conjure-theme.json");
        const std::filesystem::path file = folder.file(saved.value());
        library.request("Ocean Copy");
        REQUIRE(library.active() == user_theme("Ocean Copy"));
        const u64 revision = library.revision();

        // A half-typed edit.
        CONJURE_REQUIRE_OK(folder.write_text(saved.value(), "{\"name\": \"Ocean Copy\", \"colours\": {"));
        touch_later(file);
        CHECK(library.rescan());
        CHECK(library.find("Ocean Copy") == nullptr);
        REQUIRE(library.find("ocean-copy") != nullptr);
        CHECK_FALSE(library.find("ocean-copy")->valid());
        CHECK(library.active() == user_theme("Ocean Copy"));
        CHECK(library.revision() == revision);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "theme 'Ocean Copy' (ocean-copy.conjure-theme.json) cannot be"));
        CHECK(logs.contains(core::log_level::WARN, "its last valid version stays"));

        // Fixed, with new values: those apply.
        write_theme(folder, saved.value(), user_theme("Ocean Copy", "#5aa2f2"));
        touch_later(file);
        CHECK(library.rescan());
        CHECK(library.active() == user_theme("Ocean Copy", "#5aa2f2"));
        CHECK(library.revision() == revision + 1);
        CHECK(logs.count(core::log_level::WARN) == 1);

        // A file that now names another theme holds that theme, valid or not: the requested one is gone.
        write_theme(folder, saved.value(), dim_theme("Renamed"));
        touch_later(file);
        CHECK(library.rescan());
        CHECK(library.active() == midnight());
        CHECK(library.revision() == revision + 2);
        CHECK(logs.contains(core::log_level::WARN, "no theme named 'Ocean Copy'"));
    }

    TEST_CASE("theme_library - rescan sees theme files appear, change and vanish") {
        const testing::temp_directory folder = {};
        const std::filesystem::path themes = folder.path() / "themes";
        theme_library library = {};
        // The folder does not exist yet: no user themes, and nothing changes until it does.
        library.set_directory(themes);
        CHECK(user_theme_count(library) == 0);
        CHECK_FALSE(library.rescan());

        const std::string watched = serialise_theme(user_theme("Watched"));
        CONJURE_REQUIRE_OK(folder.write_text("themes/watched.conjure-theme.json", watched));
        CHECK(library.rescan());
        REQUIRE(library.find("Watched") != nullptr);
        CHECK_FALSE(library.rescan());

        library.request("Watched");
        const u64 revision = library.revision();
        CONJURE_REQUIRE_OK(
          folder.write_text("themes/watched.conjure-theme.json", serialise_theme(user_theme("Watched", "#5aa2f3")))
        );
        touch_later(themes / "watched.conjure-theme.json");
        CHECK(library.rescan());
        CHECK(library.active().colours.prefab == colour("#5aa2f3"));
        CHECK(library.revision() == revision + 1);

        // Files that are no themes do not count as a change.
        CONJURE_REQUIRE_OK(folder.write_text("themes/readme.txt", "notes"));
        CHECK_FALSE(library.rescan());

        std::error_code error = {};
        std::filesystem::remove(themes / "watched.conjure-theme.json", error);
        REQUIRE_FALSE(error);
        testing::log_capture logs = {};
        CHECK(library.rescan());
        CHECK(library.find("Watched") == nullptr);
        // The chosen theme vanished from under the editor: Midnight, with the warning, and the choice is kept.
        CHECK(library.active() == midnight());
        CHECK(library.requested() == "Watched");
        CHECK(logs.contains(core::log_level::WARN, "no theme named 'Watched'"));
    }

    TEST_CASE("theme_library - save creates the folder, keeps a theme's file and numbers collisions") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        const std::filesystem::path themes = folder.path() / "themes";
        theme_library library = {};
        library.set_directory(themes);

        const core::result<std::string> first = library.save(user_theme("Ocean Copy"));
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value() == "ocean-copy.conjure-theme.json");
        CHECK(std::filesystem::is_regular_file(themes / first.value()));
        REQUIRE(library.find("Ocean Copy") != nullptr);

        // Saved again under its name in another letter case: the same file, the new values and spelling.
        const core::result<std::string> again = library.save(user_theme("OCEAN COPY", "#5aa2f4"));
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == first.value());
        CHECK(user_theme_count(library) == 1);
        CHECK(library.find("ocean copy")->value == user_theme("OCEAN COPY", "#5aa2f4"));

        // Another name that makes the same file name gets the next free number.
        const core::result<std::string> other = library.save(user_theme("Ocean-Copy"));
        CONJURE_REQUIRE_OK(other);
        CHECK(other.value() == "ocean-copy-2.conjure-theme.json");
        CHECK(user_theme_count(library) == 2);

        // A file another editor wrote since the last listing is not overwritten either.
        CONJURE_REQUIRE_OK(folder.write_text("themes/stray.conjure-theme.json", "{}"));
        const core::result<std::string> stray = library.save(user_theme("Stray"));
        CONJURE_REQUIRE_OK(stray);
        CHECK(stray.value() == "stray-2.conjure-theme.json");

        // Saving the active theme with new values changes the active theme.
        library.request("Stray");
        const u64 revision = library.revision();
        CONJURE_REQUIRE_OK(library.save(user_theme("Stray", "#5aa2f5")));
        CHECK(library.active().colours.prefab == colour("#5aa2f5"));
        CHECK(library.revision() == revision + 1);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - theme_library save never replaces a file listed under its stem") {
        // A file that names no theme is listed under its stem, and that stem used to count as a theme of the same
        // name: saving "Sunset" replaced a half-typed "Sunset Glow" in sunset.conjure-theme.json.
        const testing::temp_directory folder = {};
        const std::string halfTyped = "{\"name\": \"Sunset Glow\", \"colours\": {";
        CONJURE_REQUIRE_OK(folder.write_text("sunset.conjure-theme.json", halfTyped));
        CONJURE_REQUIRE_OK(folder.write_text("stray.conjure-theme.json", "{}"));
        theme_library library = {};
        library.set_directory(folder.path());
        REQUIRE(library.find("sunset") != nullptr);
        REQUIRE(library.find("stray") != nullptr);
        CHECK(library.find("sunset")->value.name.empty());
        CHECK(library.find("stray")->value.name.empty());

        const core::result<std::string> sunset = library.save(user_theme("Sunset"));
        CONJURE_REQUIRE_OK(sunset);
        CHECK(sunset.value() == "sunset-2.conjure-theme.json");
        CHECK(editor_test::read_text_file(folder.file("sunset.conjure-theme.json")) == halfTyped);
        const core::result<std::string> stray = library.save(user_theme("STRAY"));
        CONJURE_REQUIRE_OK(stray);
        CHECK(stray.value() == "stray-2.conjure-theme.json");
        CHECK(editor_test::read_text_file(folder.file("stray.conjure-theme.json")) == "{}");

        // Saved again, a theme keeps the file that names it.
        const core::result<std::string> again = library.save(user_theme("Sunset", "#5aa2f6"));
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == sunset.value());
        CHECK(editor_test::read_text_file(folder.file("sunset.conjure-theme.json")) == halfTyped);
    }

    TEST_CASE("theme_library - save refuses invalid themes and works only with a folder") {
        const testing::temp_directory folder = {};
        theme_library library = {};
        CONJURE_CHECK_ERROR(library.save(user_theme("Nowhere")), core::error_code::INVALID_STATE);

        library.set_directory(folder.path());
        const core::result<std::string> dim = library.save(dim_theme("Dim"));
        CONJURE_CHECK_ERROR(dim, core::error_code::INVALID_ARGUMENT);
        CHECK(dim.get_error().message().find("colours.text") != std::string::npos);
        CHECK(dim.get_error().message().find("(and 2 more)") != std::string::npos);
        CONJURE_CHECK_ERROR(library.save(user_theme("")), core::error_code::INVALID_ARGUMENT);
        CHECK(std::filesystem::is_empty(folder.path()));
        CHECK(user_theme_count(library) == 0);
    }

    TEST_CASE("theme_library - a themes folder that cannot be written fails the save and changes nothing") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        // A file where the folder should be: the folder lists nothing, and nothing can be written into it.
        CONJURE_REQUIRE_OK(folder.write_text("themes", "not a folder"));
        theme_library library = {};
        library.set_directory(folder.file("themes"));
        CHECK(user_theme_count(library) == 0);
        CHECK_FALSE(library.rescan());
        const core::result<std::string> saved = library.save(user_theme("Nowhere"));
        REQUIRE_FALSE(saved.has_value());
        CHECK_FALSE(saved.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK_FALSE(saved.get_error().is(core::error_code::INVALID_STATE));
        CHECK(user_theme_count(library) == 0);
        CHECK(library.active() == midnight());
    }

    TEST_CASE("theme_library - remove deletes a user theme, and a requested one gives way to Midnight") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        theme_library library = {};
        library.set_directory(folder.path());
        CONJURE_REQUIRE_OK(library.save(user_theme("Gone")));
        CONJURE_REQUIRE_OK(library.save(user_theme("Kept")));
        library.request("Gone");
        REQUIRE(library.active().name == "Gone");
        const u64 revision = library.revision();

        const core::result<std::string> removed = library.remove("GONE");
        CONJURE_REQUIRE_OK(removed);
        CHECK(removed.value() == "gone.conjure-theme.json");
        CHECK_FALSE(std::filesystem::exists(folder.file("gone.conjure-theme.json")));
        CHECK(library.find("Gone") == nullptr);
        CHECK(library.requested() == DEFAULT_THEME_NAME);
        CHECK(library.active() == midnight());
        CHECK(library.revision() == revision + 1);
        // What was asked for is no fallback: no warning.
        CHECK(logs.count(core::log_level::WARN) == 0);

        CONJURE_CHECK_ERROR(library.remove("Gone"), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(library.remove("Deep Ocean"), core::error_code::INVALID_ARGUMENT);

        // A file someone else deleted already counts as deleted.
        std::error_code error = {};
        std::filesystem::remove(folder.file("kept.conjure-theme.json"), error);
        REQUIRE_FALSE(error);
        const core::result<std::string> stale = library.remove("Kept");
        CONJURE_REQUIRE_OK(stale);
        CHECK(user_theme_count(library) == 0);
    }

    TEST_CASE("theme_library - remove passes on the error of a file that cannot be removed and changes nothing") {
        testing::log_capture logs = {};
        const testing::temp_directory folder = {};
        theme_library library = {};
        library.set_directory(folder.path());
        CONJURE_REQUIRE_OK(library.save(user_theme("Stuck")));
        library.request("Stuck");
        REQUIRE(library.active().name == "Stuck");
        const u64 revision = library.revision();
        // A folder that is not empty where the file was, which the library has not listed yet.
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(folder.file("stuck.conjure-theme.json"), error));
        CONJURE_REQUIRE_OK(folder.write_text("stuck.conjure-theme.json/keep.txt", "keeps the folder"));

        const core::result<std::string> removed = library.remove("Stuck");
        REQUIRE_FALSE(removed.has_value());
        CHECK_FALSE(removed.get_error().is(core::error_code::NOT_FOUND));
        CHECK(library.find("Stuck") != nullptr);
        CHECK(library.requested() == "Stuck");
        CHECK(library.active().name == "Stuck");
        CHECK(library.revision() == revision);
        CHECK(std::filesystem::is_directory(folder.file("stuck.conjure-theme.json")));
    }
}
