#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The editor.theme.* commands and the theme half of editor_context (docs/design/04_editor.md D18, 3.15, 4.4): list,
// get, set, save and delete through the dispatcher of a headless editor, theme.changed, the UI host's refresh, the
// user settings file, the folder watch driven by tick() and the theme surviving a project.open restart; and the other
// per-user preferences, editor.preferences.get and editor.preferences.set (04b 3.16.2, the code ligatures; F756, the
// limits of the undo history). A fake UI host stands in for the UI layer; every user configuration folder is the
// editor's scratch one.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// Counts the theme refreshes the UI layer would apply.
    /// </summary>
    class refresh_counter final : public editor_ui_host {
        private:
            u32 mThemeRefreshes = 0;

        public:
            refresh_counter() = default;
            ~refresh_counter() override = default;

        public:
            void request_layout_reset() override {}

            void request_theme_refresh() override {
                ++mThemeRefreshes;
            }

            [[nodiscard]] u32 theme_refreshes() const noexcept {
                return mThemeRefreshes;
            }
    };

    /// <summary>
    /// Registers a host for the lifetime of a case and forgets it again, as the UI layer does on detach.
    /// </summary>
    class registered_host {
        private:
            editor_context &mContext;

        public:
            refresh_counter host = {};

        public:
            explicit registered_host(editor_context &context) :
                mContext(context) {
                mContext.set_ui_host(&host);
            }

            ~registered_host() {
                mContext.set_ui_host(nullptr);
            }

            registered_host(const registered_host &) = delete;
            registered_host &operator=(const registered_host &) = delete;
    };

    [[nodiscard]] theme user_theme(std::string_view name, std::string_view prefab = "#5aa2fe") {
        theme value = builtin_themes().front();
        value.name = std::string(name);
        const std::optional<theme_colour> parsed = parse_theme_colour(prefab);
        REQUIRE(parsed.has_value());
        value.colours.prefab = *parsed;
        return value;
    }

    [[nodiscard]] std::filesystem::path themes_folder(editor_test::headless_editor &editor) {
        return editor.context().user_config_directory() / THEME_FOLDER_NAME;
    }

    void write_file(const std::filesystem::path &file, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(file.parent_path(), ignored);
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        REQUIRE_MESSAGE(output.is_open(), file.generic_string());
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    void write_theme(editor_test::headless_editor &editor, std::string_view fileName, const theme &value) {
        write_file(themes_folder(editor) / fileName, serialise_theme(value));
    }

    /// <summary>
    /// Moves a file's write time an hour on, so the watch sees a change whatever the file system's time resolution.
    /// </summary>
    void touch_later(const std::filesystem::path &file) {
        std::error_code error = {};
        const std::filesystem::file_time_type stamp = std::filesystem::last_write_time(file, error);
        REQUIRE_FALSE(error);
        std::filesystem::last_write_time(file, stamp + std::chrono::hours(1), error);
        REQUIRE_FALSE(error);
    }

    [[nodiscard]] std::vector<std::string> theme_events(const editor_test::headless_editor &editor) {
        std::vector<std::string> active = {};
        for (const protocol_event &event : editor.events()) {
            if (event.name == "theme.changed") {
                active.emplace_back(event.data.root()["active"].as_string());
            }
        }
        return active;
    }

    [[nodiscard]] std::optional<editor_user_settings> settings_file(editor_test::headless_editor &editor) {
        const std::filesystem::path file = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        if (!std::filesystem::exists(file)) {
            return std::nullopt;
        }
        core::result<editor_user_settings> parsed = parse_user_settings(editor_test::read_text_file(file));
        REQUIRE(parsed.has_value());
        return std::move(parsed).value();
    }

    [[nodiscard]] std::optional<core::json::value> find_row(const core::json::document &list, std::string_view name) {
        for (const core::json::value entry : list.root()["themes"]) {
            if (entry["name"].as_string() == name) {
                return entry;
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// How many WARN messages hold 'text' (a headless editor may warn about other things while it starts).
    /// </summary>
    [[nodiscard]] usize warnings_about(editor_test::headless_editor &editor, std::string_view text) {
        usize count = 0;
        for (const testing::captured_log_entry &entry : editor.log().entries()) {
            if (entry.level == core::log_level::WARN && entry.text.find(text) != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    std::vector<std::string> undo_labels(editor_test::headless_editor &editor) {
        std::vector<std::string> labels = {};
        for (const undo_entry *entry : editor.context().undo().entries()) {
            labels.push_back(entry->label);
        }
        return labels;
    }

    /// <summary>
    /// The arguments of editor.preferences.set that switch the code ligatures.
    /// </summary>
    [[nodiscard]] core::json::document ligatures(bool enabled) {
        return core::json::object({{"codeLigatures", enabled}});
    }

    [[nodiscard]] core::json::document dim_theme_document(std::string_view name) {
        return core::json::object({
          {"name", name},
          {"colours", core::json::object({{"text", "#5a5f68"}})},
        });
    }
}

TEST_SUITE("editor/commands_theme") {

    /*-------------------------------------------------------------------*/
    // editor.theme.list / editor.theme.get

    TEST_CASE("editor.theme.list - lists the built-ins and the user themes with their problems") {
        editor_test::headless_editor editor = {};
        write_theme(editor, "mine.conjure-theme.json", user_theme("Mine"));
        write_file(themes_folder(editor) / "dim.conjure-theme.json", dim_theme_document("Dim").to_string());
        CHECK(editor.context().rescan_themes());

        const core::json::document list = editor.ok("editor.theme.list");
        CHECK(list.root()["active"].as_string() == "Midnight");
        CHECK(list.root()["requested"].as_string() == "Midnight");
        REQUIRE(list.root()["themes"].size() == builtin_themes().size() + 2);
        const core::json::value first = list.root()["themes"][0];
        CHECK(first["name"].as_string() == "Midnight");
        CHECK(first["builtIn"].as_bool());
        CHECK(first["valid"].as_bool());
        CHECK_FALSE(first.contains("file"));
        CHECK_FALSE(first.contains("problems"));

        const std::optional<core::json::value> mine = find_row(list, "Mine");
        REQUIRE(mine.has_value());
        CHECK_FALSE((*mine)["builtIn"].as_bool(true));
        CHECK((*mine)["valid"].as_bool());
        CHECK((*mine)["file"].as_string() == "mine.conjure-theme.json");
        const std::optional<core::json::value> dim = find_row(list, "Dim");
        REQUIRE(dim.has_value());
        CHECK_FALSE((*dim)["valid"].as_bool(true));
        REQUIRE((*dim)["problems"].size() == 3);
        CHECK((*dim)["problems"][0]["rule"].as_string() == "contrast");
        CHECK((*dim)["problems"][0]["path"].as_string() == "colours.text");
    }

    TEST_CASE("editor.theme.get - a theme document by name, or the active theme") {
        editor_test::headless_editor editor = {};
        const core::json::document ocean = editor.ok("editor.theme.get", core::json::object({{"name", "deep ocean"}}));
        CHECK(ocean.root()["name"].as_string() == "Deep Ocean");
        CHECK(ocean.root()["builtIn"].as_bool());
        CHECK(ocean.root()["valid"].as_bool());
        CHECK(ocean.root()["problems"].size() == 0);
        // The document is a complete theme file: it reads back as the built-in.
        const theme_parse_result parsed = parse_theme(ocean.root()["theme"]);
        REQUIRE(parsed.ok());
        CHECK(parsed.value == *find_builtin_theme("Deep Ocean"));

        const core::json::document active = editor.ok("editor.theme.get");
        CHECK(active.root()["name"].as_string() == "Midnight");
        CHECK(active.root()["theme"]["colours"]["accent"].as_string() == "#4c8dff");

        write_file(themes_folder(editor) / "broken.conjure-theme.json", "{ not json");
        (void) editor.context().rescan_themes();
        const core::json::document broken = editor.ok("editor.theme.get", core::json::object({{"name", "broken"}}));
        CHECK_FALSE(broken.root()["valid"].as_bool(true));
        CHECK(broken.root()["theme"].is_null());
        CHECK(broken.root()["file"].as_string() == "broken.conjure-theme.json");
        CHECK(broken.root()["problems"][0]["rule"].as_string() == "document");

        const protocol_response unknown = editor.send("editor.theme.get", core::json::object({{"name", "Nope"}}));
        REQUIRE_FALSE(unknown.ok);
        CHECK(unknown.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(unknown.errorMessage == "args.name: there is no theme named 'Nope'");
        CHECK(unknown.errorDetails.root()["themes"].size() == builtin_themes().size() + 1);
    }

    /*-------------------------------------------------------------------*/
    // editor.theme.set

    TEST_CASE("editor.theme.set - chooses a theme, saves the choice and announces it") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        const u64 revision = editor.context().revision();
        const usize history = editor.context().undo().size();
        editor.clear_events();

        const core::json::document set = editor.ok("editor.theme.set", core::json::object({{"name", "autumn"}}));
        CHECK(set.root()["active"].as_string() == "Autumn");
        CHECK(set.root()["persisted"].as_bool());
        CHECK(editor.context().themes().active() == *find_builtin_theme("Autumn"));
        CHECK(editor.context().user_settings().activeTheme == "Autumn");
        const std::optional<editor_user_settings> stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK(stored->activeTheme == "Autumn");
        CHECK(theme_events(editor) == std::vector<std::string>{"Autumn"});
        CHECK(registered.host.theme_refreshes() == 1);

        // Choosing the theme that shows changes nothing, so nothing is announced.
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Autumn"}}));
        CHECK(theme_events(editor).size() == 1);
        CHECK(registered.host.theme_refreshes() == 1);
        // Per-user UI state: no revision, no undo entry.
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == history);
    }

    TEST_CASE("editor.theme.set - refuses unknown and invalid themes, and needs the UI") {
        editor_test::headless_editor editor = {};
        write_file(themes_folder(editor) / "dim.conjure-theme.json", dim_theme_document("Dim").to_string());
        (void) editor.context().rescan_themes();

        // Headless: a theme that could be chosen is NOT_AVAILABLE, a wrong argument is still INVALID_ARGS.
        const protocol_error_code headless = editor.fail("editor.theme.set", core::json::object({{"name", "Aurora"}}));
        CHECK(headless == protocol_error_code::NOT_AVAILABLE);
        const protocol_error_code unknown = editor.fail("editor.theme.set", core::json::object({{"name", "Nope"}}));
        CHECK(unknown == protocol_error_code::INVALID_ARGS);

        registered_host registered(editor.context());
        const protocol_response dim = editor.send("editor.theme.set", core::json::object({{"name", "dim"}}));
        REQUIRE_FALSE(dim.ok);
        CHECK(dim.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(dim.errorMessage.starts_with("args.name: the theme 'Dim' cannot be applied: colours.text:"));
        CHECK(dim.errorDetails.root()["problems"].size() == 3);
        CHECK(editor.fail("editor.theme.set", core::json::document::object()) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("editor.theme.set", core::json::object({{"name", "Aurora"}, {"extra", 1}})) ==
              protocol_error_code::INVALID_ARGS);

        CHECK(editor.context().themes().active().name == "Midnight");
        CHECK(registered.host.theme_refreshes() == 0);
        CHECK_FALSE(settings_file(editor).has_value());
    }

    TEST_CASE("editor.theme.set - without a user configuration folder the choice lasts for the session") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        editor.context().set_user_config_directory({});
        const core::json::document set = editor.ok("editor.theme.set", core::json::object({{"name", "Synthwave"}}));
        CHECK(set.root()["active"].as_string() == "Synthwave");
        CHECK_FALSE(set.root()["persisted"].as_bool(true));
        CHECK(editor.context().user_settings().activeTheme == "Synthwave");
        CHECK(registered.host.theme_refreshes() == 1);
    }

    TEST_CASE("editor.theme.set - a settings file that cannot be written keeps the choice for the session") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        editor.clear_events();
        // A folder where the settings file belongs: it can be neither read nor written.
        const std::filesystem::path settings = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(settings, error));

        const core::json::document set = editor.ok("editor.theme.set", core::json::object({{"name", "Autumn"}}));
        CHECK(set.root()["active"].as_string() == "Autumn");
        CHECK_FALSE(set.root()["persisted"].as_bool(true));
        CHECK(editor.context().themes().active() == *find_builtin_theme("Autumn"));
        CHECK(editor.context().user_settings().activeTheme == "Autumn");
        CHECK(warnings_about(editor, "themes: the choice of 'Autumn' could not be saved") == 1);
        CHECK(warnings_about(editor, "it lasts for this session") == 1);
        CHECK(theme_events(editor) == std::vector<std::string>{"Autumn"});
        CHECK(registered.host.theme_refreshes() == 1);
        CHECK(std::filesystem::is_directory(settings));
    }

    /*-------------------------------------------------------------------*/
    // editor.theme.save

    TEST_CASE("editor.theme.save - validates, writes a user theme and lists it") {
        editor_test::headless_editor editor = {};
        editor.clear_events();
        const core::json::document saved = editor.ok(
          "editor.theme.save",
          core::json::object({{"theme", core::json::object({{"name", "Ocean Copy"}, {"base", "Deep Ocean"}})}})
        );
        CHECK(saved.root()["name"].as_string() == "Ocean Copy");
        CHECK(saved.root()["file"].as_string() == "ocean-copy.conjure-theme.json");
        // 'active' is the active theme, as in the other theme commands: here not the saved one.
        CHECK(saved.root()["active"].as_string() == "Midnight");
        // Written complete: the file never depends on its base.
        const std::filesystem::path file = themes_folder(editor) / "ocean-copy.conjure-theme.json";
        const theme_parse_result written = parse_theme(editor_test::read_text_file(file));
        REQUIRE(written.ok());
        // Deep Ocean's roles, deriving the six optional ones the request left out (04b 3.16.2).
        theme_colours expected = find_builtin_theme("Deep Ocean")->colours;
        const theme_derived_roles derived = derive_theme_roles(*find_builtin_theme("Deep Ocean"));
        expected.prefabSoft = derived.prefabSoft;
        expected.prefabLine = derived.prefabLine;
        expected.overlay = derived.overlay;
        expected.statusDim = derived.statusDim;
        expected.frame = derived.frame;
        CHECK(written.value.colours == expected);
        CHECK(written.value.base == "Deep Ocean");
        REQUIRE(editor.context().themes().find("ocean copy") != nullptr);
        // Not the active theme: nothing to announce.
        CHECK(theme_events(editor).empty());

        // A name argument saves a copy under that name.
        const core::json::document copy = editor.ok(
          "editor.theme.save",
          core::json::object({{"theme", editor.ok("editor.theme.get").root()["theme"]}, {"name", "My Midnight"}})
        );
        CHECK(copy.root()["name"].as_string() == "My Midnight");
        CHECK(copy.root()["file"].as_string() == "my-midnight.conjure-theme.json");
        CHECK(editor.context().themes().find("My Midnight")->value.colours == builtin_themes().front().colours);
    }

    TEST_CASE("editor.theme.save - saving the active theme announces its new values") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        CONJURE_REQUIRE_OK(editor.context().themes().save(user_theme("Mine")));
        (void) editor.context().rescan_themes();
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Mine"}}));
        editor.clear_events();
        const u32 refreshes = registered.host.theme_refreshes();

        const core::json::document saved = editor.ok(
          "editor.theme.save",
          core::json::object({{"theme", theme_to_json(user_theme("Mine", "#5aa2f0"))}})
        );
        CHECK(saved.root()["active"].as_string() == "Mine");
        CHECK(theme_events(editor) == std::vector<std::string>{"Mine"});
        CHECK(registered.host.theme_refreshes() == refreshes + 1);
        CHECK(editor.context().themes().active() == user_theme("Mine", "#5aa2f0"));
    }

    TEST_CASE("editor.theme.save - refuses invalid themes, built-in names and a missing folder") {
        editor_test::headless_editor editor = {};

        const protocol_response malformed = editor.send(
          "editor.theme.save",
          core::json::object({
            {"theme", core::json::object({{"name", "Bad"}, {"colours", core::json::object({{"text", "red"}})}})},
          })
        );
        REQUIRE_FALSE(malformed.ok);
        CHECK(malformed.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(malformed.errorMessage.starts_with("args.theme.colours.text: 'red' is not a colour"));
        CHECK(malformed.errorDetails.root()["problems"][0]["path"].as_string() == "args.theme.colours.text");

        const protocol_response dim = editor.send(
          "editor.theme.save",
          core::json::object({{"theme", dim_theme_document("Dim")}})
        );
        REQUIRE_FALSE(dim.ok);
        CHECK(dim.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(dim.errorDetails.root()["problems"].size() == 3);
        CHECK(dim.errorDetails.root()["problems"][0]["rule"].as_string() == "contrast");
        CHECK(dim.errorMessage.find("and 2 more problems") != std::string::npos);

        const protocol_response renamedBadly = editor.send(
          "editor.theme.save",
          core::json::object({{"theme", core::json::object({{"name", "Fine"}})}, {"name", " Spaced"}})
        );
        REQUIRE_FALSE(renamedBadly.ok);
        CHECK(renamedBadly.errorMessage.starts_with("args.name: "));

        const protocol_response builtIn = editor.send(
          "editor.theme.save",
          core::json::object({{"theme", core::json::object({{"name", "aurora"}})}})
        );
        REQUIRE_FALSE(builtIn.ok);
        CHECK(builtIn.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(builtIn.errorMessage.ends_with("built-in themes are read-only; save a copy under another name"));
        CHECK(editor.fail(
          "editor.theme.save",
          core::json::object({{"theme", core::json::object({{"name", "Fine"}})}, {"name", "Midnight"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("editor.theme.save", core::json::document::object()) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("editor.theme.save", core::json::object({{"theme", "Midnight"}})) ==
              protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(themes_folder(editor)));

        editor.context().set_user_config_directory({});
        const core::json::document fine = core::json::object({{"theme", core::json::object({{"name", "Fine"}})}});
        CHECK(editor.fail("editor.theme.save", fine) == protocol_error_code::NOT_AVAILABLE);
    }

    TEST_CASE("regression - editor.theme.save a bad name argument moves only the name problem to args.name") {
        // The whole list used to take the name argument's prefix, so a contrast problem read args.colours.text.
        editor_test::headless_editor editor = {};
        const protocol_response saved = editor.send(
          "editor.theme.save",
          core::json::object({{"theme", dim_theme_document("Fine")}, {"name", " Spaced"}})
        );
        REQUIRE_FALSE(saved.ok);
        CHECK(saved.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(saved.errorMessage.starts_with("args.name: begins or ends with a space"));
        const core::json::value problems = saved.errorDetails.root()["problems"];
        REQUIRE(problems.size() == 4);
        CHECK(problems[0]["rule"].as_string() == "name");
        CHECK(problems[0]["path"].as_string() == "args.name");
        for (usize index = 1; index < problems.size(); ++index) {
            CAPTURE(index);
            CHECK(problems[index]["rule"].as_string() == "contrast");
            CHECK(problems[index]["path"].as_string() == "args.theme.colours.text");
        }

        // Without the name argument the name problem is the theme's own.
        const protocol_response unnamed = editor.send(
          "editor.theme.save",
          core::json::object({{"theme", dim_theme_document(" Spaced")}})
        );
        REQUIRE_FALSE(unnamed.ok);
        CHECK(unnamed.errorMessage.starts_with("args.theme.name: begins or ends with a space"));
        CHECK(unnamed.errorDetails.root()["problems"][1]["path"].as_string() == "args.theme.colours.text");
    }

    /*-------------------------------------------------------------------*/
    // editor.theme.delete

    TEST_CASE("editor.theme.save - a themes folder that cannot be written is an IO_ERROR") {
        editor_test::headless_editor editor = {};
        write_file(themes_folder(editor), "a file where the themes folder should be");
        (void) editor.context().rescan_themes();
        const protocol_response saved = editor.send(
          "editor.theme.save",
          core::json::object({{"theme", core::json::object({{"name", "Nowhere"}})}})
        );
        REQUIRE_FALSE(saved.ok);
        CHECK(saved.errorCode == protocol_error_code::IO_ERROR);
        CHECK(saved.errorMessage.starts_with("the theme 'Nowhere' could not be saved: "));
        CHECK(editor.context().themes().find("Nowhere") == nullptr);
    }

    TEST_CASE("editor.theme.delete - deletes a user theme, and the chosen one gives way to Midnight") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        (void) editor.ok("editor.theme.save", core::json::object({{"theme", theme_to_json(user_theme("Doomed"))}}));
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Doomed"}}));
        REQUIRE(editor.context().themes().active().name == "Doomed");
        editor.clear_events();

        const core::json::document deleted = editor.ok("editor.theme.delete", core::json::object({{"name", "doomed"}}));
        CHECK(deleted.root()["name"].as_string() == "Doomed");
        CHECK(deleted.root()["file"].as_string() == "doomed.conjure-theme.json");
        CHECK(deleted.root()["active"].as_string() == "Midnight");
        CHECK_FALSE(std::filesystem::exists(themes_folder(editor) / "doomed.conjure-theme.json"));
        CHECK(editor.context().user_settings().activeTheme == "Midnight");
        CHECK(settings_file(editor)->activeTheme == "Midnight");
        CHECK(theme_events(editor) == std::vector<std::string>{"Midnight"});

        // Deleting a theme that is not the chosen one leaves the choice alone.
        (void) editor.ok("editor.theme.save", core::json::object({{"theme", theme_to_json(user_theme("Spare"))}}));
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Aurora"}}));
        (void) editor.ok("editor.theme.delete", core::json::object({{"name", "Spare"}}));
        CHECK(editor.context().themes().active().name == "Aurora");
        CHECK(settings_file(editor)->activeTheme == "Aurora");

        CHECK(editor.fail("editor.theme.delete", core::json::object({{"name", "High Contrast"}})) ==
              protocol_error_code::INVALID_ARGS);
        const protocol_response unknown = editor.send("editor.theme.delete", core::json::object({{"name", "Spare"}}));
        REQUIRE_FALSE(unknown.ok);
        CHECK(unknown.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(unknown.errorDetails.root()["themes"].size() == 0);
    }

    TEST_CASE("editor.theme.delete - a theme file that cannot be removed is an IO_ERROR") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        (void) editor.ok("editor.theme.save", core::json::object({{"theme", theme_to_json(user_theme("Stuck"))}}));
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Stuck"}}));
        // A folder that is not empty where the file was, which the library has not listed yet.
        const std::filesystem::path file = themes_folder(editor) / "stuck.conjure-theme.json";
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        write_file(file / "keep.txt", "keeps the folder from being removed");
        editor.clear_events();
        const u32 refreshes = registered.host.theme_refreshes();

        const protocol_response deleted = editor.send("editor.theme.delete", core::json::object({{"name", "stuck"}}));
        REQUIRE_FALSE(deleted.ok);
        CHECK(deleted.errorCode == protocol_error_code::IO_ERROR);
        CHECK(deleted.errorMessage.starts_with("the theme 'Stuck' could not be deleted: "));
        // Nothing changed: the theme is listed, still chosen and still shown.
        CHECK(editor.context().themes().find("Stuck") != nullptr);
        CHECK(editor.context().themes().active().name == "Stuck");
        CHECK(editor.context().user_settings().activeTheme == "Stuck");
        CHECK(settings_file(editor)->activeTheme == "Stuck");
        CHECK(theme_events(editor).empty());
        CHECK(registered.host.theme_refreshes() == refreshes);
        CHECK(std::filesystem::is_directory(file));
    }

    TEST_CASE("editor.theme.delete - the chosen theme gives way to Midnight when the settings cannot be written") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        (void) editor.ok("editor.theme.save", core::json::object({{"theme", theme_to_json(user_theme("Doomed"))}}));
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Doomed"}}));
        REQUIRE(settings_file(editor)->activeTheme == "Doomed");
        // The settings file replaced by a folder: the choice of Midnight cannot be saved.
        const std::filesystem::path settings = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(settings, error));
        REQUIRE(std::filesystem::create_directories(settings, error));
        editor.clear_events();

        const core::json::document deleted = editor.ok("editor.theme.delete", core::json::object({{"name", "doomed"}}));
        CHECK(deleted.root()["active"].as_string() == "Midnight");
        CHECK_FALSE(std::filesystem::exists(themes_folder(editor) / "doomed.conjure-theme.json"));
        CHECK(editor.context().user_settings().activeTheme == "Midnight");
        CHECK(warnings_about(editor, "themes: the choice of 'Midnight' could not be saved") == 1);
        CHECK(theme_events(editor) == std::vector<std::string>{"Midnight"});
        CHECK(std::filesystem::is_directory(settings));
    }

    TEST_CASE("editor.theme commands - are per-user UI state, never edits") {
        command_registry registry = {};
        register_builtin_commands(registry);
        for (const std::string_view name : {
               "editor.theme.list", "editor.theme.get", "editor.theme.set", "editor.theme.save", "editor.theme.delete",
             }) {
            CAPTURE(name);
            const command_descriptor *descriptor = registry.find(name);
            REQUIRE(descriptor != nullptr);
            CHECK(descriptor->flags == command_flags::NONE);
        }

        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        const u64 revision = editor.context().revision();
        const usize history = editor.context().undo().size();
        const bool dirty = editor.context().scene_dirty();
        (void) editor.ok("editor.theme.save", core::json::object({{"theme", theme_to_json(user_theme("Brief"))}}));
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Brief"}}));
        (void) editor.ok("editor.theme.delete", core::json::object({{"name", "Brief"}}));
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == history);
        CHECK(editor.context().scene_dirty() == dirty);
    }

    /*-------------------------------------------------------------------*/
    // editor.preferences.get / editor.preferences.set

    TEST_CASE("editor.preferences - Game offers each device in portrait and landscape with a distinct name") {
        editor_test::headless_editor editor = {};
        const auto read = editor.ok("editor.preferences.get");
        REQUIRE(read.root()["gameShape"].as_string() == "free");
        const auto choices = read.root()["gameShapes"];
        REQUIRE(choices.size() == 40);   // Free, four ratios, three shown pixel sizes, and sixteen pairs.
        const auto check = [&](std::string_view name, u32 width, u32 height, bool pixels) {
            CAPTURE(name);
            usize count = 0;
            for (const auto row : choices) {
                if (row["name"].as_string() == name) {
                    ++count;
                    CHECK(row["width"].as_u64() == width);
                    CHECK(row["height"].as_u64() == height);
                    CHECK(row["pixels"].as_bool() == pixels);
                }
            }
            CHECK(count == 1);
        };
        check("9:16", 9, 16, false);
        check("1920x1080", 1920, 1080, true);
        const auto device = [&](std::string_view name, u32 width, u32 height) {
            check(std::format("{} Portrait", name), width, height, true);
            check(std::format("{} Landscape", name), height, width, true);
        };
        device("iPhone SE (3rd generation)", 750, 1334);
        device("iPhone 17", 1206, 2622);
        device("iPhone Air", 1260, 2736);
        device("iPhone 18 Pro", 1206, 2622);
        device("iPhone 18 Pro Max", 1320, 2868);
        device("iPad mini (A20 Pro)", 1512, 2316);
        device("iPad 11-inch (A16)", 1640, 2360);
        device("iPad Air 11-inch (M4)", 1640, 2360);
        device("iPad Pro 13-inch (M5)", 2064, 2752);
        device("Pixel 11", 1080, 2424);
        device("Pixel 11 Pro", 1280, 2856);
        device("Pixel 11 Pro XL", 1344, 2992);
        device("Galaxy S26", 1080, 2340);
        device("Galaxy S26 Ultra", 1440, 3120);
        device("Galaxy A57 5G", 1080, 2340);
        device("Galaxy Tab S12+", 1752, 2800);
        CHECK_FALSE(settings_file(editor).has_value());
    }

    TEST_CASE("editor.preferences.set - Game previews save locally without changing the project or Undo") {
        editor_test::headless_editor editor = {};
        const auto &config = editor.context().user_config_directory();
        CONJURE_REQUIRE_OK(update_user_settings(config, [](editor_user_settings &settings) {
            settings.codeLigatures = false;
            settings.previews.custom.push_back({"Poster", 4, 5});
        }));
        const u64 revision = editor.context().revision();
        const usize steps = editor.context().undo().size();
        for (const auto name : {"9:16", "iPhone Air Landscape", "free", "1920x1080"}) {
            CAPTURE(name);
            const auto result = editor.ok("editor.preferences.set", core::json::object({{"gameShape", name}}));
            CHECK(result.root()["gameShape"].as_string() == name);
            CHECK(result.root()["persisted"].as_bool());
            const auto saved = settings_file(editor);
            REQUIRE(saved.has_value());
            CHECK(saved->previews.selected == name);
            CHECK_FALSE(saved->codeLigatures);
            REQUIRE(saved->previews.custom.size() == 1);
            CHECK(saved->previews.custom.front().name == "Poster");
        }
        editor.context().user_settings().previews.custom.push_back({"Huge", 65535, 12, true});
        for (const auto name : {"800x600", "Missing", "", "Huge"}) {
            const auto response = editor.send("editor.preferences.set", core::json::object({{"gameShape", name}}));
            REQUIRE_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            if (std::string_view(name) == "Huge") {
                CHECK(response.errorMessage.find("pixels per side") != std::string::npos);
            }
            CHECK(editor.context().user_settings().previews.selected == "1920x1080");
        }
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("editor.preferences.set - a failed preview save lasts for the session and warns") {
        editor_test::headless_editor editor = {};
        const auto file = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(file, error));
        const auto choice = editor.ok("editor.preferences.set", core::json::object({{"gameShape", "4:3"}}));
        CHECK_FALSE(choice.root()["persisted"].as_bool(true));
        CHECK(editor.ok("editor.preferences.get").root()["gameShape"].as_string() == "4:3");
        CHECK(warnings_about(editor, "the Game preview could not be saved") == 1);
        CHECK(std::filesystem::is_directory(file));
    }

    TEST_CASE("editor.preferences.get - the user's preferences as the editor holds them") {
        editor_test::headless_editor editor = {};
        const core::json::document fresh = editor.ok("editor.preferences.get");
        CHECK(fresh.root()["activeTheme"].as_string() == "Midnight");
        CHECK(fresh.root()["uiScale"].as_u64() == DEFAULT_UI_SCALE);
        CHECK(fresh.root()["codeLigatures"].as_bool(false));
        CHECK(fresh.root()["boxSelection"].as_string() == "encompass");
        CHECK(fresh.root()["graphicsBackend"].as_string() == "auto");
        CHECK(fresh.root()["gpuValidation"].as_string() == "off");
        CHECK(fresh.root()["matchGameExposure"].as_bool(false));
        CHECK(fresh.root()["undoSteps"].as_u64() == DEFAULT_UNDO_STEPS);
        CHECK(fresh.root()["undoSizeMib"].as_u64() == DEFAULT_UNDO_SIZE_MIB);
        editor.context().user_settings().uiScale = 150;
        editor.context().user_settings().codeLigatures = false;
        editor.context().user_settings().undoSteps = 200;
        editor.context().user_settings().undoSizeMib = 512;
        const core::json::document changed = editor.ok("editor.preferences.get");
        CHECK(changed.root()["uiScale"].as_u64() == 150);
        CHECK_FALSE(changed.root()["codeLigatures"].as_bool(true));
        CHECK(changed.root()["undoSteps"].as_u64() == 200);
        CHECK(changed.root()["undoSizeMib"].as_u64() == 512);
        // Reading writes nothing.
        CHECK_FALSE(settings_file(editor).has_value());
    }

    TEST_CASE("editor.preferences.set - switches the code ligatures and saves the choice, headless too") {
        editor_test::headless_editor editor = {};
        const u64 revision = editor.context().revision();
        const usize history = editor.context().undo().size();
        editor.clear_events();

        const core::json::document off = editor.ok("editor.preferences.set", ligatures(false));
        CHECK_FALSE(off.root()["codeLigatures"].as_bool(true));
        CHECK(off.root()["persisted"].as_bool(false));
        CHECK(off.root()["activeTheme"].as_string() == "Midnight");
        CHECK(off.root()["uiScale"].as_u64() == DEFAULT_UI_SCALE);
        CHECK_FALSE(editor.context().user_settings().codeLigatures);
        std::optional<editor_user_settings> stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK_FALSE(stored->codeLigatures);

        const core::json::document on = editor.ok("editor.preferences.set", ligatures(true));
        CHECK(on.root()["codeLigatures"].as_bool(false));
        CHECK(editor.context().user_settings().codeLigatures);
        stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK(stored->codeLigatures);
        // Per-user UI state: no revision, no undo entry, no event.
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == history);
        CHECK(editor.events().empty());
    }

    TEST_CASE("editor.preferences.set - without a user configuration folder the choice lasts for the session") {
        editor_test::headless_editor editor = {};
        editor.context().set_user_config_directory({});
        const core::json::document set = editor.ok("editor.preferences.set", ligatures(false));
        CHECK_FALSE(set.root()["codeLigatures"].as_bool(true));
        CHECK_FALSE(set.root()["persisted"].as_bool(true));
        CHECK_FALSE(editor.context().user_settings().codeLigatures);
        CHECK(warnings_about(editor, "code ligatures") == 0);
    }

    TEST_CASE("editor.preferences.set - a settings file that cannot be written keeps the choice for the session") {
        editor_test::headless_editor editor = {};
        // A folder where the settings file belongs: it can be neither read nor written.
        const std::filesystem::path settings = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(settings, error));

        const core::json::document set = editor.ok("editor.preferences.set", ligatures(false));
        CHECK_FALSE(set.root()["codeLigatures"].as_bool(true));
        CHECK_FALSE(set.root()["persisted"].as_bool(true));
        CHECK_FALSE(editor.context().user_settings().codeLigatures);
        CHECK(warnings_about(editor, "code ligatures") == 1);
        CHECK(warnings_about(editor, "preferences: the code ligatures setting could not be saved") == 1);
        CHECK(warnings_about(editor, "it lasts for this session") == 1);
        CHECK(std::filesystem::is_directory(settings));
    }

    TEST_CASE("editor.preferences.set - changing one Inspector default preserves another editor's choices") {
        editor_test::headless_editor editor = {};
        const auto get = [&] { return editor.ok("editor.preferences.get"); };
        CHECK(get().root()["rotationForm"].as_string() == "angles");
        CHECK(get().root()["colourForm"].as_string() == "rgba");
        const auto &config = editor.context().user_config_directory();
        CONJURE_REQUIRE_OK(update_user_settings(config, [](editor_user_settings &settings) {
            settings.rotationForm = "quaternion";
            set_value_form(settings, "theme.colour", "integer");
        }));
        const usize steps = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        for (const std::string_view form : {"rgba255", "hsva", "hex", "integer", "rgba"}) {
            CAPTURE(form);
            const auto result = editor.ok("editor.preferences.set", core::json::object({{"colourForm", form}}));
            CHECK(result.root()["persisted"].as_bool(false));
            CHECK(get().root()["colourForm"].as_string() == form);
            const auto stored = settings_file(editor);
            REQUIRE(stored.has_value());
            CHECK(stored->colourForm == form);
            CHECK(stored->rotationForm == "quaternion");
            const auto themeForm = stored->valueForms.find("theme.colour");
            REQUIRE(themeForm != stored->valueForms.end());
            CHECK(themeForm->second == "integer");
        }
        const auto bad = core::json::object({{"colourForm", "hsva"}, {"rotationForm", "hex"}});
        CHECK(editor.fail("editor.preferences.set", bad) == protocol_error_code::INVALID_ARGS);
        CHECK(get().root()["colourForm"].as_string() == "rgba");
        CHECK(editor.fail("editor.preferences.set", core::json::object({{"colourForm", "angles"}})) ==
              protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().revision() == revision);
    }

    TEST_CASE("editor.preferences.set - both Inspector defaults stay live after one failed save") {
        editor_test::headless_editor editor = {};
        const auto file = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(file, error));
        const auto args = core::json::object({{"rotationForm", "quaternion"}, {"colourForm", "hex"}});
        const auto result = editor.ok("editor.preferences.set", args);
        CHECK_FALSE(result.root()["persisted"].as_bool(true));
        const auto live = editor.ok("editor.preferences.get");
        CHECK(live.root()["rotationForm"].as_string() == "quaternion");
        CHECK(live.root()["colourForm"].as_string() == "hex");
        CHECK(warnings_about(editor, "the default Inspector mode could not be saved") == 1);
        CHECK(std::filesystem::is_directory(file));
    }

    TEST_CASE("editor.preferences.set - precise intersect survives other styles and leaves external edits alone") {
        editor_test::headless_editor editor = {};
        CHECK_FALSE(editor.ok("editor.preferences.get").root()["preciseIntersect"].as_bool(true));
        const auto &config = editor.context().user_config_directory();
        CONJURE_REQUIRE_OK(update_user_settings(config, [](editor_user_settings &settings) {
            settings.rotationForm = "quaternion";
        }));
        const usize steps = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        const auto set = editor.ok("editor.preferences.set", core::json::object({{"preciseIntersect", true}}));
        CHECK(set.root()["persisted"].as_bool());
        CHECK(set.root()["preciseIntersect"].as_bool());
        CHECK(set.root()["boxSelection"].as_string() == "encompass");
        (void) editor.ok("editor.preferences.set", core::json::object({{"boxSelection", "origin"}}));
        CHECK(editor.ok("editor.preferences.get").root()["preciseIntersect"].as_bool());
        const auto stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK(stored->rotationForm == "quaternion");
        CHECK(stored->preciseIntersect);
        CHECK(editor.fail("editor.preferences.set", core::json::object({{"preciseIntersect", 1}})) ==
              protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().size() == steps);
        (void) editor.ok("editor.preferences.set", core::json::object({{"preciseIntersect", false}}));
        const auto off = settings_file(editor);
        REQUIRE(off.has_value());
        CHECK_FALSE(off->preciseIntersect);
    }

    TEST_CASE("editor.preferences.set - precise intersect stays live on a failed save") {
        editor_test::headless_editor editor = {};
        const auto file = editor.context().user_config_directory() / USER_SETTINGS_FILE_NAME;
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(file, error));
        const auto set = editor.ok("editor.preferences.set", core::json::object({{"preciseIntersect", true}}));
        CHECK_FALSE(set.root()["persisted"].as_bool(true));
        CHECK(editor.context().user_settings().preciseIntersect);
        CHECK(warnings_about(editor, "the box selection setting could not be saved") == 1);
        CHECK(std::filesystem::is_directory(file));
    }

    TEST_CASE("editor.preferences.set - chooses what a box selects, and leaves what is not given (#381)") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("editor.preferences.set", ligatures(false));
        const core::json::document box = core::json::object({{"boxSelection", "intersect"}});
        const core::json::document set = editor.ok("editor.preferences.set", box);
        CHECK(set.root()["boxSelection"].as_string() == "intersect");
        CHECK_FALSE(set.root()["codeLigatures"].as_bool(true));
        CHECK(set.root()["persisted"].as_bool(false));
        std::optional<editor_user_settings> stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK(stored->boxSelection == box_selection::INTERSECT);
        CHECK_FALSE(stored->codeLigatures);
        (void) editor.ok(
          "editor.preferences.set",
          core::json::object({{"codeLigatures", true}, {"boxSelection", "origin"}})
        );
        CHECK(editor.context().user_settings().codeLigatures);
        CHECK(editor.context().user_settings().boxSelection == box_selection::ORIGIN);
        CHECK(editor.fail("editor.preferences.set", core::json::object({{"boxSelection", "touch"}})) ==
              protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().user_settings().boxSelection == box_selection::ORIGIN);
    }

    TEST_CASE("editor.preferences.set - graphics choices are saved, and wrong names refused") {
        editor_test::headless_editor editor = {};
        const core::json::document set = editor.ok("editor.preferences.set", core::json::object({
          {"graphicsBackend", "vulkan"}, {"gpuValidation", "debug_layer"}, {"matchGameExposure", false},
        }));
        CHECK(set.root()["graphicsBackend"].as_string() == "vulkan");
        CHECK(set.root()["gpuValidation"].as_string() == "debug_layer");
        CHECK_FALSE(set.root()["matchGameExposure"].as_bool(true));
        CHECK(set.root()["persisted"].as_bool(false));
        // One of them alone leaves the others.
        (void) editor.ok("editor.preferences.set", core::json::object({{"gpuValidation", "gpu_based"}}));
        const std::optional<editor_user_settings> stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK(stored->graphicsBackend == engine::rhi_backend_choice::VULKAN);
        CHECK(stored->gpuValidation == engine::gpu_validation_level::GPU_BASED);
        CHECK_FALSE(stored->matchGameExposure);
        for (const core::json::document &args : {
               core::json::object({{"graphicsBackend", "null"}}),
               core::json::object({{"graphicsBackend", "metal"}}),
               core::json::object({{"gpuValidation", "debug"}}),
               core::json::object({{"matchGameExposure", 1}}),
             }) {
            const std::string text = args.to_string();
            CAPTURE(text);
            CHECK(editor.fail("editor.preferences.set", args) == protocol_error_code::INVALID_ARGS);
        }
        CHECK(settings_file(editor) == stored);
    }

    TEST_CASE("editor.preferences.set - sets the undo limits, saves them and applies them to the running history") {
        editor_test::headless_editor editor = {};
        for (usize index = 0; index < 20; ++index) {
            (void) editor.create_entity("entity" + std::to_string(index));
        }
        std::vector<std::string> steps = undo_labels(editor);
        REQUIRE(steps.size() == 20);
        const core::json::document set = editor.ok("editor.preferences.set", core::json::object({
          {"undoSteps", MIN_UNDO_STEPS}, {"undoSizeMib", 512},
        }));
        CHECK(set.root()["undoSteps"].as_u64() == MIN_UNDO_STEPS);
        CHECK(set.root()["undoSizeMib"].as_u64() == 512);
        CHECK(set.root()["persisted"].as_bool(false));
        CHECK(set.root()["codeLigatures"].as_bool(false));
        // The four oldest went at once.
        steps.erase(steps.begin(), steps.begin() + 4);
        CHECK(undo_labels(editor) == steps);
        CHECK(editor.context().undo().max_depth() == MIN_UNDO_STEPS);
        CHECK(editor.context().undo().size_limit() == 512 * u64{MIB});
        const std::optional<editor_user_settings> stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK(stored->undoSteps == MIN_UNDO_STEPS);
        CHECK(stored->undoSizeMib == 512);
    }

    TEST_CASE("editor.preferences.set - a lower size drops the oldest undo steps at once") {
        editor_test::headless_editor editor = {};
        const std::string text(40 * MIB, 'x');
        for (const std::string_view label : {"first", "second"}) {
            undo_entry entry = {};
            entry.label = std::string(label);
            entry.undo.push_back(command_inverse{
              "entity.rename", core::json::object({{"name", std::string_view(text)}}),
            });
            entry.redo.push_back(command_request{"entity.rename", core::json::document::object()});
            editor.context().undo().push(std::move(entry));
        }
        CHECK(undo_labels(editor) == std::vector<std::string>{"first", "second"});
        (void) editor.ok("editor.preferences.set", core::json::object({{"undoSizeMib", MIN_UNDO_SIZE_MIB}}));
        CHECK(undo_labels(editor) == std::vector<std::string>{"second"});
        CHECK(editor.context().undo().max_depth() == DEFAULT_UNDO_STEPS);
    }

    TEST_CASE("editor.preferences.set - warnUnrecorded is saved and reported, and leaves the undo limits alone") {
        editor_test::headless_editor editor = {};
        CHECK(editor.ok("editor.preferences.get").root()["warnUnrecorded"].as_bool());
        editor.context().undo().set_size_limit(64 * KIB);
        for (const bool warns : {false, true}) {
            CAPTURE(warns);
            const core::json::document set = editor.ok(
              "editor.preferences.set", core::json::object({{"warnUnrecorded", warns}})
            );
            CHECK(set.root()["warnUnrecorded"].as_bool(!warns) == warns);
            CHECK(set.root()["persisted"].as_bool());
            CHECK(editor.context().user_settings().warnUnrecorded == warns);
            const std::optional<editor_user_settings> stored = settings_file(editor);
            REQUIRE(stored.has_value());
            CHECK(stored->warnUnrecorded == warns);
        }
        CHECK(editor.context().undo().size_limit() == 64 * KIB);
        CHECK(editor.fail("editor.preferences.set", core::json::object({{"warnUnrecorded", 0}})) ==
              protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("editor.preferences.set - several preferences change together or not at all") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("editor.preferences.set", core::json::object({
          {"codeLigatures", false}, {"undoSteps", 100}, {"undoSizeMib", MIN_UNDO_SIZE_MIB - 1},
        })) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().user_settings() == editor_user_settings{});
        CHECK(editor.context().undo().max_depth() == DEFAULT_UNDO_STEPS);
        CHECK_FALSE(settings_file(editor).has_value());
        (void) editor.ok("editor.preferences.set", core::json::object({
          {"codeLigatures", false}, {"undoSteps", 100}, {"undoSizeMib", MIN_UNDO_SIZE_MIB},
        }));
        const std::optional<editor_user_settings> stored = settings_file(editor);
        REQUIRE(stored.has_value());
        CHECK_FALSE(stored->codeLigatures);
        CHECK(stored->undoSteps == 100);
        CHECK(stored->undoSizeMib == MIN_UNDO_SIZE_MIB);
    }

    TEST_CASE("editor.preferences.set - refuses unknown members, wrong types, values out of range and an empty object, "
              "and changes nothing then") {
        editor_test::headless_editor editor = {};
        for (const core::json::document &args : {
               core::json::document::object(),
               core::json::object({{"codeLigatures", 0}}),
               core::json::object({{"codeLigatures", false}, {"uiScale", 150}}),
               core::json::object({{"undoSteps", "100"}}),
               core::json::object({{"undoSteps", 100.5}}),
               core::json::object({{"undoSteps", MIN_UNDO_STEPS - 1}}),
               core::json::object({{"undoSteps", MAX_UNDO_STEPS + 1}}),
               core::json::object({{"undoSizeMib", true}}),
               core::json::object({{"undoSizeMib", MIN_UNDO_SIZE_MIB - 1}}),
               core::json::object({{"undoSizeMib", MAX_UNDO_SIZE_MIB + 1}}),
             }) {
            const std::string text = args.to_string();
            CAPTURE(text);
            CHECK(editor.fail("editor.preferences.set", args) == protocol_error_code::INVALID_ARGS);
        }
        CHECK(editor.context().user_settings() == editor_user_settings{});
        CHECK_FALSE(settings_file(editor).has_value());
    }

    TEST_CASE("editor.preferences commands - are per-user UI state, never edits") {
        command_registry registry = {};
        register_builtin_commands(registry);
        for (const std::string_view name : {"editor.preferences.get", "editor.preferences.set"}) {
            CAPTURE(name);
            const command_descriptor *descriptor = registry.find(name);
            REQUIRE(descriptor != nullptr);
            CHECK(descriptor->flags == command_flags::NONE);
        }
    }

    /*-------------------------------------------------------------------*/
    // editor_context

    TEST_CASE("editor_context - the folder watch applies a theme file another program saved") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        write_theme(editor, "live.conjure-theme.json", user_theme("Live"));
        (void) editor.context().rescan_themes();
        (void) editor.ok("editor.theme.set", core::json::object({{"name", "Live"}}));
        editor.clear_events();
        const u32 refreshes = registered.host.theme_refreshes();

        // Saved from a text editor: nothing happens until the watch looks, and it looks every
        // THEME_WATCH_INTERVAL_TICKS ticks (rescan_themes() restarts the count).
        (void) editor.context().rescan_themes();
        const std::filesystem::path file = themes_folder(editor) / "live.conjure-theme.json";
        write_theme(editor, "live.conjure-theme.json", user_theme("Live", "#5aa2f0"));
        touch_later(file);
        editor.pump(editor_context::THEME_WATCH_INTERVAL_TICKS - 1);
        CHECK(theme_events(editor).empty());
        editor.pump(1);
        CHECK(theme_events(editor) == std::vector<std::string>{"Live"});
        CHECK(registered.host.theme_refreshes() == refreshes + 1);
        CHECK(editor.context().themes().active() == user_theme("Live", "#5aa2f0"));

        // A file that appears is listed by the next look.
        write_theme(editor, "new.conjure-theme.json", user_theme("New"));
        editor.pump(editor_context::THEME_WATCH_INTERVAL_TICKS);
        CHECK(editor.context().themes().find("New") != nullptr);
        CHECK(theme_events(editor).size() == 1);
    }

    TEST_CASE("editor_context - an unknown chosen theme falls back to Midnight with one warning") {
        editor_user_settings stored = {};
        stored.activeTheme = "Gone";
        editor_test::headless_editor_options options = {};
        options.userSettingsJson = serialise_user_settings(stored);
        editor_test::headless_editor editor(options);
        CHECK(editor.context().themes().active().name == "Midnight");
        CHECK(editor.context().themes().requested() == "Gone");
        CHECK(editor.context().user_settings().activeTheme == "Gone");
        CHECK(warnings_about(editor, "themes:") == 1);
        CHECK(warnings_about(editor, "no theme named 'Gone'") == 1);
        // Watching the folder does not repeat the warning.
        editor.pump(editor_context::THEME_WATCH_INTERVAL_TICKS * 2);
        CHECK(warnings_about(editor, "themes:") == 1);
        // The file was not rewritten: the choice waits for the theme to come back.
        CHECK(settings_file(editor)->activeTheme == "Gone");
        write_theme(editor, "gone.conjure-theme.json", user_theme("Gone"));
        editor.pump(editor_context::THEME_WATCH_INTERVAL_TICKS);
        CHECK(editor.context().themes().active().name == "Gone");
    }

    TEST_CASE("editor_context - settings loaded at startup set the limits of the undo history") {
        editor_user_settings stored = {};
        stored.undoSteps = 100;
        stored.undoSizeMib = 256;
        editor_test::headless_editor_options options = {};
        options.userSettingsJson = serialise_user_settings(stored);
        editor_test::headless_editor editor(options);
        CHECK(editor.context().undo().max_depth() == 100);
        CHECK(editor.context().undo().size_limit() == 256 * u64{MIB});
    }

    TEST_CASE("editor_context - set_user_settings and set_user_config_directory apply the chosen theme") {
        editor_test::headless_editor editor = {};
        registered_host registered(editor.context());
        editor.clear_events();
        editor_user_settings settings = editor.context().user_settings();
        settings.activeTheme = "Deep Ocean";
        editor.context().set_user_settings(settings);
        CHECK(editor.context().themes().active().name == "Deep Ocean");
        CHECK(theme_events(editor) == std::vector<std::string>{"Deep Ocean"});
        CHECK(registered.host.theme_refreshes() == 1);
        // Nothing changed, nothing announced.
        editor.context().sync_themes();
        CHECK(registered.host.theme_refreshes() == 1);

        const testing::temp_directory other = {};
        const std::string elsewhere = serialise_theme(user_theme("Elsewhere"));
        CONJURE_REQUIRE_OK(other.write_text("themes/elsewhere.conjure-theme.json", elsewhere));
        settings.activeTheme = "Elsewhere";
        editor.context().set_user_settings(settings);
        CHECK(editor.context().themes().active().name == "Midnight");
        editor.context().set_user_config_directory(other.path());
        CHECK(editor.context().themes().directory() == other.path() / THEME_FOLDER_NAME);
        CHECK(editor.context().themes().active().name == "Elsewhere");
        CHECK(theme_events(editor) == std::vector<std::string>{"Deep Ocean", "Midnight", "Elsewhere"});
        CHECK(warnings_about(editor, "no theme named 'Elsewhere'") == 1);
    }

    TEST_CASE("editor_context - the themes survive a project.open restart") {
        editor_test::headless_editor editor = {};
        write_theme(editor, "kept.conjure-theme.json", user_theme("Kept"));
        CHECK(editor.context().rescan_themes());
        editor_user_settings settings = editor.context().user_settings();
        settings.activeTheme = "Kept";
        editor.context().set_user_settings(settings);
        REQUIRE(editor.context().themes().active().name == "Kept");
        const u64 revision = editor.context().themes().revision();

        const std::filesystem::path other = editor.project_directory() / "other_project";
        std::error_code ignored = {};
        std::filesystem::create_directories(other / "assets", ignored);
        CONJURE_REQUIRE_OK(
          core::json::object({{"schema_version", 1}, {"name", "other"}, {"assets_root", "assets"}})
            .write_file(other / "project.cnjr", true)
        );
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "other");
        CHECK(editor.context().themes().active().name == "Kept");
        CHECK(editor.context().themes().revision() == revision);
        CHECK(editor.context().themes().find("Kept") != nullptr);
    }
}
