#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/ui/display_text.h"
#include "editor/ui/path_text.h"
#include "editor/ui/project_flow.h"
#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/start_screen.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/project.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <semaphore>
#include <string>
#include <string_view>
#include <vector>

// start_screen.h: what the editor shows without a project (recent projects, Open, New), drawn with the widget kit.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    void write_project(const testing::temp_directory &directory, std::string_view name) {
        CONJURE_REQUIRE_OK(directory.write_text(
          "project.cnjr",
          std::format(R"({{"schema_version": 1, "name": "{}", "assets_root": "assets"}})", name)
        ));
    }

    /// <summary>
    /// editor_settings.json listing these roots as recent projects, most recent first.
    /// </summary>
    [[nodiscard]] std::string settings_listing(std::initializer_list<std::pair<std::string, std::string>> projects) {
        core::json::document recent = core::json::document::array();
        for (const auto &[root, name] : projects) {
            recent.push_back(core::json::object({{"root", root}, {"name", name}}));
        }
        return core::json::object({
          {"schema_version", 1},
          {"activeTheme", "Midnight"},
          {"recentProjects", recent},
        }).to_string(true);
    }

    [[nodiscard]] editor_test::headless_editor_options without_project(std::string userSettingsJson = "") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.userSettingsJson = std::move(userSettingsJson);
        return options;
    }

    /// <summary>
    /// Keeps the only worker of a job system busy, as a drive that doesn't answer does, until release() or the end of
    /// the scope. Both wait until every job has run.
    /// </summary>
    class parked_worker final {
        private:
            core::jobs::job_system &mJobs;
            std::binary_semaphore mEntered{0};
            std::binary_semaphore mRelease{0};
            bool mParked = true;

        public:
            explicit parked_worker(core::jobs::job_system &jobs) :
                mJobs(jobs) {
                REQUIRE(mJobs.worker_count() == 1);
                mJobs.wait_idle();
                (void) mJobs.schedule([this] {
                    mEntered.release();
                    mRelease.acquire();
                });
                mEntered.acquire();
            }

            ~parked_worker() {
                release();
            }

            parked_worker(const parked_worker &) = delete;
            parked_worker &operator=(const parked_worker &) = delete;

        public:
            void release() {
                if (mParked) {
                    mParked = false;
                    mRelease.release();
                    mJobs.wait_idle();
                }
            }
    };

    /// <summary>
    /// One frame of the screen, in a kit frame when the test has a kit context (as the workspace draws it).
    /// </summary>
    void draw_frame(editor_test::headless_editor &editor, start_screen &screen, imgui_frame_scope &scope) {
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            screen.draw(editor.context());
        }
        scope.end_frame();
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// Every item of the last frame with this key, in the order drawn (a recent project's buttons share their keys
    /// under the id scope of its index).
    /// </summary>
    [[nodiscard]] std::vector<const kit::record_item *> all_recorded(std::string_view key) {
        std::vector<const kit::record_item *> items = {};
        for (const kit::record_item &item : record().items()) {
            if (record().key_of(item) == key) {
                items.push_back(&item);
            }
        }
        return items;
    }

    [[nodiscard]] const kit::record_item &recorded(std::string_view key) {
        const kit::record_item *item = record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    [[nodiscard]] const kit::record_item *find_text(kit::widget_kind kind, std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind && record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::string field_key(std::string_view key) {
        return "##" + std::string(key);
    }

    /// <summary>
    /// Clicks a widget of the screen the way keyboard navigation does: activated now, pressed in the next frame.
    /// </summary>
    void click(editor_test::headless_editor &editor, start_screen &screen, imgui_frame_scope &scope, u32 id) {
        ImGui::ActivateItemByID(id);
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
    }

    /// <summary>
    /// Types 'text' into one of the screen's fields over what it holds, and commits it with Enter.
    /// </summary>
    void type_into(
      editor_test::headless_editor &editor,
      start_screen &screen,
      imgui_frame_scope &scope,
      std::string_view key,
      const std::string &text
    ) {
        ImGui::ActivateItemByID(recorded(field_key(key)).id);
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        kit_test::type_text(text.c_str());
        draw_frame(editor, screen, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw_frame(editor, screen, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw_frame(editor, screen, scope);
    }
}

TEST_SUITE("editor/ui/start_screen") {

    TEST_CASE("start_screen - lists the recent projects and marks the ones that are gone") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        const std::string presentRoot = present.path().generic_string();
        const std::string goneRoot = (present.path() / "gone").generic_string();
        editor_test::headless_editor editor(without_project(settings_listing({
          {presentRoot, "Present"},
          {goneRoot, "Gone"},
        })));
        REQUIRE(editor.context().user_settings().recentProjects.size() == 2);
        start_screen screen = {};
        CHECK(screen.entries().empty());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        REQUIRE(screen.entries().size() == 2);
        CHECK(screen.entries()[0].name == "Present");
        CHECK(screen.entries()[0].rootText == presentRoot);
        CHECK_FALSE(screen.entries()[0].missing);
        CHECK(screen.entries()[1].name == "Gone");
        CHECK(screen.entries()[1].missing);
        const ImGuiWindow *window = ImGui::FindWindowByName(start_screen::WINDOW_NAME);
        REQUIRE(window != nullptr);
        CHECK((window->Flags & ImGuiWindowFlags_NoDocking) != 0);

        // The list follows the settings without a refresh call; the disk is read again only then.
        editor.context().user_settings().recentProjects.pop_back();
        draw_frame(editor, screen, scope);
        CHECK(screen.entries().size() == 1);
        // A project folder that comes back is found by refresh().
        editor.context().user_settings().recentProjects.push_back(recent_project{present.path() / "gone", "Gone"});
        draw_frame(editor, screen, scope);
        REQUIRE(screen.entries().size() == 2);
        CHECK(screen.entries()[1].missing);
        std::filesystem::create_directories(present.path() / "gone");
        {
            std::ofstream file(present.path() / "gone" / "project.cnjr", std::ios::binary | std::ios::trunc);
            REQUIRE(file.is_open());
            file << R"({"schema_version": 1, "name": "Gone", "assets_root": "assets"})";
        }
        screen.refresh(editor.context());
        CHECK_FALSE(screen.entries()[1].missing);
    }

    TEST_CASE("start_screen - opening a recent project switches to it, a missing one says what to do") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
          {(present.path() / "gone").generic_string(), "Gone"},
        })));
        start_screen screen = {};
        screen.refresh(editor.context());
        CONJURE_CHECK_ERROR(screen.open_recent(editor.context(), 5), core::error_code::OUT_OF_RANGE);
        CONJURE_CHECK_ERROR(screen.open_recent(editor.context(), 1), core::error_code::NOT_FOUND);
        CHECK(screen.recent_problem().find("no longer holds a project") != std::string::npos);
        editor.trust_project(present.path());
        CONJURE_REQUIRE_OK(screen.open_recent(editor.context(), 0));
        CHECK(screen.recent_problem().empty());
        REQUIRE(editor.context().host() != nullptr);
        CHECK(editor.context().host()->has_pending_project_open());
        // While the switch is pending the screen still draws (busy).
        imgui_frame_scope scope{};
        draw_frame(editor, screen, scope);
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Present");
    }

    TEST_CASE("start_screen - a recent project can be removed from the list and from the settings file") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        const std::filesystem::path gone = present.path() / "gone";
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
          {gone.generic_string(), "Gone"},
        })));
        start_screen screen = {};
        CONJURE_REQUIRE_OK(screen.remove_recent(editor.context(), gone));
        REQUIRE(editor.context().user_settings().recentProjects.size() == 1);
        CHECK(editor.context().user_settings().recentProjects.front().name == "Present");
        const user_settings_load reloaded = load_user_settings(editor.user_config_directory());
        CHECK(reloaded.state == user_settings_state::LOADED);
        REQUIRE(reloaded.settings.recentProjects.size() == 1);
        CHECK(reloaded.settings.recentProjects.front().name == "Present");
        CONJURE_CHECK_ERROR(screen.remove_recent(editor.context(), gone), core::error_code::NOT_FOUND);
        screen.refresh(editor.context());
        CHECK(screen.entries().size() == 1);
    }
    TEST_CASE("start_screen - Recent resolves a renamed file and requires a choice between siblings") {
        testing::temp_directory folder = {};
        const auto root = folder.path().generic_string();
        CONJURE_REQUIRE_OK(folder.write_text("Original.cnjr", R"({"name":"First"})"));
        editor_test::headless_editor editor(without_project(settings_listing({{root, "First"}})));
        editor.trust_project(folder.path());
        start_screen screen = {};
        screen.refresh(editor.context());
        REQUIRE(screen.entries().size() == 1);
        CHECK(screen.entries()[0].fileText == root + "/Original.cnjr");
        std::error_code error = {};
        std::filesystem::rename(folder.file("Original.cnjr"), folder.file("Renamed.cnjr"), error);
        REQUIRE_FALSE(error);
        screen.refresh(editor.context());
        CHECK(screen.entries()[0].fileText == root + "/Renamed.cnjr");
        CONJURE_REQUIRE_OK(folder.write_text("Other.cnjr", R"({"name":"Second"})"));
        CHECK_FALSE(screen.open_recent(editor.context(), 0).has_value());
        CHECK_FALSE(editor.application().has_pending_project_open());
        screen.refresh(editor.context());
        CHECK(screen.entries()[0].ambiguous);
        CHECK_FALSE(screen.entries()[0].missing);
        CONJURE_REQUIRE_OK(screen.open_project(editor.context(), root + "/Other.cnjr"));
        editor.pump();
        const auto &opened = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        CHECK(opened.description().name == "Second");
        CHECK(opened.file_name() == "Other.cnjr");
    }


    TEST_CASE("start_screen - Open checks the folder before it sends project.open") {
        testing::temp_directory project = {};
        write_project(project, "Opened");
        testing::temp_directory empty = {};
        CONJURE_REQUIRE_OK(empty.write_text("notes.txt", "not a project"));
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        CONJURE_CHECK_ERROR(screen.open_project(editor.context(), ""), core::error_code::INVALID_ARGUMENT);
        CHECK_FALSE(screen.open_problem().empty());
        CONJURE_CHECK_ERROR(screen.open_project(editor.context(), "   "), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(screen.open_project(editor.context(), "relative/game"), core::error_code::INVALID_ARGUMENT);
        CHECK(screen.open_problem().find("full path") != std::string::npos);
        CONJURE_CHECK_ERROR(
          screen.open_project(editor.context(), (empty.path() / "missing").generic_string()),
          core::error_code::NOT_FOUND
        );
        CHECK(screen.open_problem().find("does not exist") != std::string::npos);
        CONJURE_CHECK_ERROR(
          screen.open_project(editor.context(), empty.path().generic_string()),
          core::error_code::NOT_FOUND
        );
        CHECK(screen.open_problem().find(".cnjr") != std::string::npos);
        CONJURE_CHECK_ERROR(
          screen.open_project(editor.context(), (empty.path() / "notes.txt").generic_string()),
          core::error_code::INVALID_ARGUMENT
        );
        CHECK(screen.open_problem().find("is a file") != std::string::npos);
        CHECK_FALSE(editor.context().host()->has_pending_project_open());

        // A path pasted with quotes, naming the project.json itself, still opens the project's folder.
        editor.trust_project(project.path());
        const std::string pasted = std::format("  \"{}\"  ", (project.path() / "project.cnjr").generic_string());
        CONJURE_REQUIRE_OK(screen.open_project(editor.context(), pasted));
        CHECK(screen.open_problem().empty());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Opened");
    }

    TEST_CASE("start_screen - New checks the name and the folder, creates the project and opens it") {
        testing::temp_directory parent = {};
        CONJURE_REQUIRE_OK(parent.write_text("taken/file.txt", "in the way"));
        CONJURE_REQUIRE_OK(parent.write_text("a file", "not a folder"));
        testing::temp_directory existing = {};
        write_project(existing, "Existing");
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        const std::string folder = parent.path().generic_string();
        CONJURE_CHECK_ERROR(screen.create_project(editor.context(), folder, ""), core::error_code::INVALID_ARGUMENT);
        CHECK(screen.new_problem().find("name") != std::string::npos);
        CONJURE_CHECK_ERROR(screen.create_project(editor.context(), folder, "a:b"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(
          screen.create_project(editor.context(), folder, "trailing."),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(screen.create_project(editor.context(), "", "Game"), core::error_code::INVALID_ARGUMENT);
        CONJURE_CHECK_ERROR(
          screen.create_project(editor.context(), "relative", "Game"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          screen.create_project(editor.context(), (parent.path() / "missing").generic_string(), "Game"),
          core::error_code::NOT_FOUND
        );
        CONJURE_CHECK_ERROR(
          screen.create_project(editor.context(), (parent.path() / "a file").generic_string(), "Game"),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(screen.create_project(editor.context(), folder, "taken"), core::error_code::ALREADY_EXISTS);
        CONJURE_CHECK_ERROR(
          screen.create_project(editor.context(), folder, "a file"),
          core::error_code::ALREADY_EXISTS
        );
        CONJURE_CHECK_ERROR(
          screen.create_project(
            editor.context(),
            existing.path().parent_path().generic_string(),
            existing.path().filename().generic_string()
          ),
          core::error_code::ALREADY_EXISTS
        );
        CHECK(screen.new_problem().find("already holds a project") != std::string::npos);
        CHECK_FALSE(editor.context().host()->has_pending_project_open());

        CONJURE_REQUIRE_OK(screen.create_project(editor.context(), folder, "  Grid Sweeper "));
        CHECK(screen.new_problem().empty());
        CHECK(std::filesystem::is_regular_file(parent.path() / "Grid Sweeper" / "Grid Sweeper.cnjr"));
        CHECK(std::filesystem::is_directory(parent.path() / "Grid Sweeper" / "assets" / "scenes"));
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Grid Sweeper");
    }

    TEST_CASE("start_screen - New opens Simple by default and Empty on request with no project mounted") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor(without_project());
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        start_screen screen = {};
        draw_frame(editor, screen, scope);
        CHECK(recorded("scene_simple").bounds.max.y < recorded("scene_empty").bounds.min.y);
        CHECK(find_text(kit::widget_kind::LABEL, "Ground, a sun, a sky, and a camera.") != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, "A scene with no objects.") != nullptr);
        usize roots = 0;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("default") {
            roots = 4;
        }
        SUBCASE("empty") {
            click(editor, screen, scope, recorded("scene_empty").id);
        }
#else
        CHECK(recorded("scene_simple").has(kit::item_state_flags::DISABLED));
#endif
        type_into(editor, screen, scope, start_screen::NEW_NAME_KEY, "New Game");
        type_into(editor, screen, scope, start_screen::NEW_FOLDER_KEY, parent.path().generic_string());
        click(editor, screen, scope, recorded(start_screen::CREATE_KEY).id);
        REQUIRE(editor.application().has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().has_scene());
        CHECK(editor.context().scene_path() == "assets://scenes/main.scene.json");
        CHECK(editor.scene().roots().size() == roots);
    }

    TEST_CASE("start_screen - an empty folder of the project's name is used for the new project") {
        testing::temp_directory parent = {};
        std::filesystem::create_directories(parent.path() / "Empty Game");
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        // The project is written into the folder that was there. A folder the editor did not make is somebody else's,
        // so the project is not trusted without a question and its open is refused until somebody answers for it
        // (04_editor.md D27).
        const std::filesystem::path made = parent.path() / "Empty Game";
        SUBCASE("in a window the trust question is the answer: no problem line under it") {
            editor.context().set_trust_prompt_enabled(true);
            CONJURE_CHECK_OK(screen.create_project(editor.context(), parent.path().generic_string(), "Empty Game"));
            CHECK(screen.new_problem().empty());
            REQUIRE(editor.context().trust_prompt().has_value());
            const core::result<std::string> asked = project_trust::project_key(*editor.context().trust_prompt());
            const core::result<std::string> expected = project_trust::project_key(made);
            CONJURE_REQUIRE_OK(asked);
            CONJURE_REQUIRE_OK(expected);
            CHECK(asked.value() == expected.value());
        }
        SUBCASE("where nobody can be asked the refusal is the problem line") {
            CONJURE_CHECK_ERROR(
              screen.create_project(editor.context(), parent.path().generic_string(), "Empty Game"),
              protocol_error_code::PROJECT_NOT_TRUSTED
            );
            CHECK_FALSE(screen.new_problem().empty());
            CHECK_FALSE(editor.context().trust_prompt().has_value());
        }
        CHECK(std::filesystem::is_regular_file(made / "Empty Game.cnjr"));
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
    }

    TEST_CASE("regression - an untrusted project opened from the start screen is asked about, not reported") {
        // Opening a project nobody answered for from the typed folder or the recent list raised the trust question
        // and also kept PROJECT_NOT_TRUSTED as the problem line under it. In a window the question is the answer.
        testing::temp_directory folder = {};
        CONJURE_REQUIRE_OK(folder.write_text(
          "project.cnjr",
          R"({"schema_version": 1, "name": "downloaded", "assets_root": "assets"})"
        ));
        editor_test::headless_editor editor(without_project());
        editor.context().set_trust_prompt_enabled(true);
        recent_project entry = {};
        entry.root = folder.path();
        entry.name = "downloaded";
        editor.context().user_settings().recentProjects.push_back(entry);
        start_screen screen = {};
        screen.refresh(editor.context());
        REQUIRE(screen.entries().size() == 1);
        SUBCASE("typed") {
            CONJURE_CHECK_OK(screen.open_project(editor.context(), folder.path().generic_string()));
            CHECK(screen.open_problem().empty());
        }
        SUBCASE("from the recent list") {
            CONJURE_CHECK_OK(screen.open_recent(editor.context(), 0));
            CHECK(screen.recent_problem().empty());
        }
        CHECK(editor.context().trust_prompt().has_value());
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        // Trust and open is what opens it.
        editor.trust_project(folder.path());
        CONJURE_CHECK_OK(screen.open_project(editor.context(), folder.path().generic_string()));
        CHECK(editor.context().host()->has_pending_project_open());
    }

    TEST_CASE("start_screen - draws with an empty list, with problems and outside a frame") {
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        screen.draw(editor.context());
        CHECK(screen.entries().empty());
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        // An editor started without --project has no startup problem to show.
        CHECK(screen.open_problem().empty());
        CHECK(find_text(kit::widget_kind::LABEL, "No recent projects yet: every project you open is listed here.") !=
          nullptr);
        (void) screen.open_project(editor.context(), "");
        (void) screen.create_project(editor.context(), "", "");
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, screen, scope);
        }
        CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) != nullptr);
        // Each problem is a sentence in the error colour under its section.
        const kit::record_item *open = find_text(kit::widget_kind::LABEL, screen.open_problem());
        const kit::record_item *created = find_text(kit::widget_kind::LABEL, screen.new_problem());
        REQUIRE(open != nullptr);
        REQUIRE(created != nullptr);
        CHECK(open->text == kit::colour_token::ERR);
        CHECK(created->text == kit::colour_token::ERR);
        CHECK(open->bounds.min.y > recorded(start_screen::OPEN_KEY).bounds.max.y);
        CHECK(created->bounds.min.y > recorded(start_screen::CREATE_KEY).bounds.max.y);
    }

    TEST_CASE("start_screen - draws nothing without a kit context, but still takes the startup problem") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "nowhere";
        options.fallBackToStartScreen = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        {
            start_screen screen = {};
            imgui_frame_scope scope{};
            scope.begin_frame();
            screen.draw(application.context());
            scope.end_frame();
            CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) == nullptr);
            CHECK(screen.open_problem() == application.startup_problem());
        }
        application.shutdown();
    }

    TEST_CASE("start_screen - the host's problem is taken again after the question about renaming an old project") {
        // The rename runs after the frame of the answer. When it fails the editor stays on this screen, and only the
        // host knows why.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("old/project.json", R"({"name":"Older Game"})"));
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "nowhere";
        options.fallBackToStartScreen = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        {
            editor_context &context = application.context();
            context.set_trust_prompt_enabled(true);
            start_screen screen = {};
            imgui_frame_scope scope{};
            const auto draw = [&]() {
                scope.begin_frame();
                screen.draw(context);
                scope.end_frame();
            };
            draw();
            REQUIRE_FALSE(application.startup_problem().empty());
            CHECK(screen.open_problem() == application.startup_problem());
            CONJURE_REQUIRE_OK(screen.open_project(context, (directory.path() / "old").generic_string()));
            REQUIRE(context.rename_prompt() != nullptr);
            draw();
            CHECK(screen.open_problem().empty());
            context.dismiss_trust_prompt();
            draw();
            CHECK(screen.open_problem() == application.startup_problem());
            // Once: the next attempt's own outcome stays.
            CHECK_FALSE(screen.open_project(context, "relative/path").has_value());
            draw();
            CHECK(screen.open_problem().find("full path") != std::string::npos);
        }
        application.shutdown();
    }

    TEST_CASE("start_screen - a recent project behind a link is listed with its file and opens") {
        testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("real/Game.cnjr", R"({"name":"Linked"})"));
        const auto link = directory.path() / "link";
        const std::string refused = testing::link_folder(directory.path() / "real", link);
        REQUIRE_MESSAGE(refused.empty(), "cannot link a folder: " << refused);
        editor_test::headless_editor editor(without_project(settings_listing({{link.generic_string(), "Linked"}})));
        editor.trust_project(link);
        start_screen screen = {};
        screen.refresh(editor.context());
        REQUIRE(screen.entries().size() == 1);
        CHECK(screen.entries()[0].fileText == (link / "Game.cnjr").generic_string());
        CONJURE_REQUIRE_OK(screen.open_recent(editor.context(), 0));
        editor.pump();
        CHECK(CONJURE_REQUIRE_NOT_NULL(editor.context().project()).description().name == "Linked");
    }

    TEST_CASE("start_screen - only one recent project's folder is looked into at a time") {
        // The engine waits for its jobs when a project opens or the editor quits, so with every folder on a drive that
        // is away a person would wait for each of them in turn.
        testing::temp_directory folders = {};
        CONJURE_REQUIRE_OK(folders.write_text("first/First.cnjr", R"({"name":"First"})"));
        CONJURE_REQUIRE_OK(folders.write_text("second/Second.cnjr", R"({"name":"Second"})"));
        editor_test::headless_editor_options options = without_project(settings_listing({
          {folders.file("first").generic_string(), "First"},
          {folders.file("second").generic_string(), "Second"},
        }));
        options.engineArguments = {"--jobs", "1"};
        editor_test::headless_editor editor(options);
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        jobs.wait_idle();
        std::binary_semaphore entered{0};
        std::binary_semaphore release{0};
        (void) jobs.schedule([&] {
            entered.release();
            release.acquire();
        });
        entered.acquire();
        start_screen screen = {};
        screen.refresh(editor.context());
        release.release();
        jobs.wait_idle();
        REQUIRE(screen.entries().size() == 2);
        CHECK(screen.entries()[0].fileText.empty());
        screen.follow_recent(editor.context(), false);
        CHECK(screen.entries()[0].fileText.ends_with("/First.cnjr"));
        CHECK(screen.entries()[1].fileText.empty());
        jobs.wait_idle();
        screen.follow_recent(editor.context(), false);
        CHECK(screen.entries()[1].fileText.ends_with("/Second.cnjr"));
    }

    TEST_CASE("recent_files - a folder that does not answer is looked into once, however often the list opens") {
        testing::temp_directory folders = {};
        CONJURE_REQUIRE_OK(folders.write_text("first/First.cnjr", R"({"name":"First"})"));
        editor_test::headless_editor_options options = without_project(settings_listing({
          {folders.file("first").generic_string(), "First"},
        }));
        options.engineArguments = {"--jobs", "1"};
        editor_test::headless_editor editor(options);
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        project_flow::recent_files files = {};
        parked_worker worker(jobs);
        const u64 before = jobs.stats().scheduled;
        files.ask(editor.context());
        files.ask(editor.context());
        CHECK(jobs.stats().scheduled == before + 1);
        worker.release();
        CHECK(files.update(editor.context()));
        REQUIRE(files.files().size() == 1);
        CHECK(files.files()[0].path.ends_with("/First.cnjr"));
    }

    TEST_CASE("recent_files - a wait on the main thread never looks into a folder") {
        testing::temp_directory folders = {};
        CONJURE_REQUIRE_OK(folders.write_text("first/First.cnjr", R"({"name":"First"})"));
        editor_test::headless_editor_options options = without_project(settings_listing({
          {folders.file("first").generic_string(), "First"},
        }));
        options.engineArguments = {"--jobs", "1"};
        editor_test::headless_editor editor(options);
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        project_flow::recent_files files = {};
        parked_worker worker(jobs);
        files.ask(editor.context());
        bool ran = false;
        // The worker is busy, so this thread runs the job itself, and with it whatever else a frame may take.
        jobs.wait(jobs.schedule([&ran] { ran = true; }));
        CHECK(ran);
        (void) files.update(editor.context());
        REQUIRE(files.files().size() == 1);
        CHECK(files.files()[0].path.empty());
        worker.release();
        CHECK(files.update(editor.context()));
        CHECK(files.files()[0].path.ends_with("/First.cnjr"));
    }

    TEST_CASE("start_screen - a column of kit widgets centred in the work area: Open, New, then the recent projects") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        const std::string presentRoot = present.path().generic_string();
        editor_test::headless_editor editor(without_project(settings_listing({
          {presentRoot, "Present"},
          {(present.path() / "gone").generic_string(), "Gone"},
        })));
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        const ImGuiWindow *window = ImGui::FindWindowByName(start_screen::WINDOW_NAME);
        REQUIRE(window != nullptr);
        CHECK((window->Flags & ImGuiWindowFlags_NoDocking) != 0);
        CHECK((window->Flags & ImGuiWindowFlags_NoBringToFrontOnFocus) != 0);

        // The version, the hint, then each section under its heading, top to bottom.
        const kit::record_item *version = find_text(
          kit::widget_kind::LABEL,
          std::format("Conjure {}", engine::engine_release_version_string())
        );
        REQUIRE(version != nullptr);
        CHECK(version->role == kit::type_role::TITLE);
        const kit::record_item *openHeading = find_text(kit::widget_kind::LABEL, "Open a project");
        const kit::record_item *newHeading = find_text(kit::widget_kind::LABEL, "New project");
        const kit::record_item *recentHeading = find_text(kit::widget_kind::LABEL, "Recent projects");
        REQUIRE(openHeading != nullptr);
        REQUIRE(newHeading != nullptr);
        REQUIRE(recentHeading != nullptr);
        CHECK(openHeading->role == kit::type_role::HEADING);
        CHECK(openHeading->text == kit::colour_token::STRONG);
        const kit::record_item *hint = find_text(
          kit::widget_kind::LABEL,
          "Choose a .cnjr file, or enter its folder."
        );
        REQUIRE(hint != nullptr);
        CHECK(hint->text == kit::colour_token::MUTED);
        CHECK(hint->role == kit::type_role::BODY);
        CHECK(version->bounds.max.y <= openHeading->bounds.min.y);
        CHECK(recorded(start_screen::OPEN_KEY).bounds.max.y <= newHeading->bounds.min.y);
        CHECK(recorded(start_screen::CREATE_KEY).bounds.max.y <= recentHeading->bounds.min.y);
        // The column is 560 px, centred: the path fields and their "..." buttons (#316) fill it.
        const kit::rect path = recorded(field_key(start_screen::OPEN_PATH_KEY)).bounds;
        const kit::rect column{path.min, math::vec2(path.min.x + 560.0f, path.max.y)};
        CHECK(path.min.x == doctest::Approx(520.0f));
        const std::vector<const kit::record_item *> picks = all_recorded("pick");
        REQUIRE(picks.size() == 2);
        CHECK(path.max.x + uiKit.kit().tokens().px(kit::metric::GAP_ROW) == doctest::Approx(picks[0]->bounds.min.x));
        CHECK(picks[0]->bounds.max.x == doctest::Approx(column.max.x));
        CHECK(picks[0]->has(kit::item_state_flags::DISABLED));
        CHECK(recorded(field_key(start_screen::OPEN_PATH_KEY)).role == kit::type_role::MONO);
        CHECK(recorded(field_key(start_screen::NEW_FOLDER_KEY)).bounds.width() == doctest::Approx(path.width()));

        // Each recent project: its name, its folder, Open (disabled for a missing one) and Remove side by side.
        const std::vector<const kit::record_item *> opens = all_recorded(start_screen::RECENT_OPEN_KEY);
        const std::vector<const kit::record_item *> removes = all_recorded(start_screen::RECENT_REMOVE_KEY);
        REQUIRE(opens.size() == 2);
        REQUIRE(removes.size() == 2);
        CHECK_FALSE(opens[0]->has(kit::item_state_flags::DISABLED));
        CHECK(opens[1]->has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(removes[1]->has(kit::item_state_flags::DISABLED));
        CHECK(opens[0]->id != opens[1]->id);
        CHECK(removes[0]->bounds.min.y == doctest::Approx(opens[0]->bounds.min.y));
        CHECK(removes[0]->bounds.min.x > opens[0]->bounds.max.x);
        // The folder in the column's width, its end kept (display::elide_path).
        const std::string shownRoot =
          display::elide_path(
            presentRoot + "/project.cnjr", column.width(), kit::type_role::MONO_SMALL, uiKit.kit().metrics()
          );
        const kit::record_item *root = find_text(kit::widget_kind::LABEL, shownRoot);
        REQUIRE(root != nullptr);
        CHECK(root->role == kit::type_role::MONO_SMALL);
        CHECK(root->text == kit::colour_token::MUTED);
        CHECK(root->bounds.max.x <= column.max.x + 0.5f);
        const kit::record_item *missing = find_text(kit::widget_kind::LABEL, "(missing)");
        REQUIRE(missing != nullptr);
        CHECK(missing->text == kit::colour_token::FAINT);

        // A narrow work area gives the column what it has, within the margin.
        scope.set_display_size(math::vec2(400.0f, 600.0f));
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        CHECK(recorded(field_key(start_screen::OPEN_PATH_KEY)).bounds.min.x == doctest::Approx(24.0f));
        CHECK(recorded(field_key(start_screen::OPEN_PATH_KEY)).bounds.width() <= 400.0f - 48.0f);
    }

    TEST_CASE("start_screen - Open, Create and a recent project's Open and Remove act when pressed") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        testing::temp_directory parent = {};
        const std::filesystem::path gone = present.path() / "gone";
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
          {gone.generic_string(), "Gone"},
        })));
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        {
            // Remove takes the project off the list (and the settings file).
            start_screen screen = {};
            draw_frame(editor, screen, scope);
            REQUIRE(all_recorded(start_screen::RECENT_REMOVE_KEY).size() == 2);
            click(editor, screen, scope, all_recorded(start_screen::RECENT_REMOVE_KEY)[1]->id);
            REQUIRE(editor.context().user_settings().recentProjects.size() == 1);
            CHECK(editor.context().user_settings().recentProjects.front().name == "Present");
            draw_frame(editor, screen, scope);
            CHECK(all_recorded(start_screen::RECENT_OPEN_KEY).size() == 1);
        }
        {
            // Open with nothing typed: the sentence, nothing sent.
            start_screen screen = {};
            draw_frame(editor, screen, scope);
            click(editor, screen, scope, recorded(start_screen::OPEN_KEY).id);
            CHECK(screen.open_problem().find("Enter a .cnjr") != std::string::npos);
            CHECK_FALSE(editor.context().host()->has_pending_project_open());
            // Create with a name typed and no folder: its own sentence.
            type_into(editor, screen, scope, start_screen::NEW_NAME_KEY, "Typed Game");
            click(editor, screen, scope, recorded(start_screen::CREATE_KEY).id);
            CHECK(screen.new_problem().find("folder") != std::string::npos);
            CHECK_FALSE(editor.context().host()->has_pending_project_open());
            // The folder typed too: the project is made and opened.
            type_into(editor, screen, scope, start_screen::NEW_FOLDER_KEY, parent.path().generic_string());
            click(editor, screen, scope, recorded(start_screen::CREATE_KEY).id);
            CHECK(screen.new_problem().empty());
            CHECK(std::filesystem::is_regular_file(parent.path() / "Typed Game" / "Typed Game.cnjr"));
            CHECK(editor.context().host()->has_pending_project_open());
            // While the switch is pending the screen says so, and nothing more can be started: the sections are
            // disabled, their sentences in the disabled text.
            draw_frame(editor, screen, scope);
            CHECK(find_text(kit::widget_kind::LABEL, "Opening the project...") != nullptr);
            const kit::record_item *hint = find_text(
              kit::widget_kind::LABEL,
              "The project gets a folder of its own, named after it, inside that folder."
            );
            REQUIRE(hint != nullptr);
            CHECK(hint->text == kit::colour_token::DISABLED_TEXT);
            for (const std::string_view key : {start_screen::OPEN_KEY, start_screen::CREATE_KEY}) {
                CAPTURE(key);
                CHECK(recorded(key).has(kit::item_state_flags::DISABLED));
            }
            CHECK(recorded(field_key(start_screen::OPEN_PATH_KEY)).has(kit::item_state_flags::DISABLED));
            CHECK(all_recorded(start_screen::RECENT_OPEN_KEY)[0]->has(kit::item_state_flags::DISABLED));
            editor.pump();
            REQUIRE(editor.context().project() != nullptr);
            CHECK(editor.context().project()->description().name == "Typed Game");
        }
    }

    TEST_CASE("start_screen - a recent project's Open and the typed Open open the project") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        testing::temp_directory typed = {};
        write_project(typed, "Typed");
        for (const bool fromList : {true, false}) {
            CAPTURE(fromList);
            editor_test::headless_editor editor(without_project(settings_listing({
              {present.path().generic_string(), "Present"},
            })));
            editor.trust_project(fromList ? present.path() : typed.path());
            start_screen screen = {};
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, screen, scope);
            if (fromList) {
                click(editor, screen, scope, all_recorded(start_screen::RECENT_OPEN_KEY)[0]->id);
            } else {
                type_into(editor, screen, scope, start_screen::OPEN_PATH_KEY, typed.path().generic_string());
                click(editor, screen, scope, recorded(start_screen::OPEN_KEY).id);
            }
            CHECK(screen.open_problem().empty());
            CHECK(screen.recent_problem().empty());
            REQUIRE(editor.context().host()->has_pending_project_open());
            editor.pump();
            REQUIRE(editor.context().project() != nullptr);
            CHECK(editor.context().project()->description().name == (fromList ? "Present" : "Typed"));
        }
    }

    TEST_CASE("start_screen - Enter in Open's path opens and Enter in New's folder creates, as their buttons do") {
        testing::temp_directory typed = {};
        write_project(typed, "Typed");
        testing::temp_directory parent = {};
        {
            editor_test::headless_editor editor(without_project());
            editor.trust_project(typed.path());
            start_screen screen = {};
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, screen, scope);
            // Enter on a path that does not resolve: the sentence, nothing sent.
            type_into(editor, screen, scope, start_screen::OPEN_PATH_KEY, "relative/game");
            CHECK(screen.open_problem().find("full path") != std::string::npos);
            CHECK_FALSE(editor.context().host()->has_pending_project_open());
            // Enter on the project's folder opens it.
            type_into(editor, screen, scope, start_screen::OPEN_PATH_KEY, typed.path().generic_string());
            CHECK(screen.open_problem().empty());
            REQUIRE(editor.context().host()->has_pending_project_open());
            editor.pump();
            REQUIRE(editor.context().project() != nullptr);
            CHECK(editor.context().project()->description().name == "Typed");
        }
        {
            editor_test::headless_editor editor(without_project());
            start_screen screen = {};
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            draw_frame(editor, screen, scope);
            // Enter in the Name field, which the Folder field follows, starts nothing.
            type_into(editor, screen, scope, start_screen::NEW_NAME_KEY, "Entered Game");
            CHECK(screen.new_problem().empty());
            CHECK_FALSE(editor.context().host()->has_pending_project_open());
            // Enter in the Folder field creates the project and opens it.
            type_into(editor, screen, scope, start_screen::NEW_FOLDER_KEY, parent.path().generic_string());
            CHECK(screen.new_problem().empty());
            CHECK(std::filesystem::is_regular_file(parent.path() / "Entered Game" / "Entered Game.cnjr"));
            CHECK(editor.context().host()->has_pending_project_open());
        }
    }

    TEST_CASE("start_screen - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
          {(present.path() / "gone").generic_string(), "Gone"},
        })));
        start_screen screen = {};
        (void) screen.open_project(editor.context(), "relative/path");
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw_frame(editor, screen, scope);
                probe.reset();
                draw_frame(editor, screen, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
    }

    TEST_CASE("start_screen - the first draw shows why --project could not be opened, until the next Open") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "nowhere";
        options.fallBackToStartScreen = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        const std::string problem = application.startup_problem();
        REQUIRE_FALSE(problem.empty());
        CHECK(problem.find("nowhere") != std::string::npos);
        {
            start_screen screen = {};
            imgui_frame_scope scope{};
            editor_test::ui_kit uiKit;
            // Outside a frame nothing is drawn and nothing taken.
            screen.draw(application.context());
            CHECK(screen.open_problem().empty());
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(application.context());
                screen.draw(application.context());
            }
            scope.end_frame();
            CHECK(screen.open_problem() == problem);
            // The screen says it, wrapped in the error colour across the column.
            const kit::record_item *shown = find_text(kit::widget_kind::LABEL, problem);
            REQUIRE(shown != nullptr);
            CHECK(shown->text == kit::colour_token::ERR);
            // The column runs from the Open field to the end of its "..." button.
            const std::vector<const kit::record_item *> picks = all_recorded("pick");
            REQUIRE_FALSE(picks.empty());
            const f32 columnStart = recorded(field_key(start_screen::OPEN_PATH_KEY)).bounds.min.x;
            const f32 columnWidth = picks[0]->bounds.max.x - columnStart;
            CHECK(shown->bounds.width() <= columnWidth + 0.5f);
            // An Open attempt says its own outcome, and later frames keep it.
            CONJURE_CHECK_ERROR(screen.open_project(application.context(), ""), core::error_code::INVALID_ARGUMENT);
            const std::string attempt = screen.open_problem();
            CHECK(attempt != problem);
            scope.begin_frame();
            screen.draw(application.context());
            scope.end_frame();
            CHECK(screen.open_problem() == attempt);
        }
        application.shutdown();
    }

    TEST_CASE("start_screen - with all ten recent projects the column scrolls, and its scrollbar shows that it does") {
        // As many as the settings keep (MAX_RECENT_PROJECTS), each a folder that holds its project.
        testing::temp_directory folders = {};
        core::json::document recent = core::json::document::array();
        for (usize index = 0; index < MAX_RECENT_PROJECTS; ++index) {
            const std::string name = std::format("Project {}", index);
            const std::string folder = std::format("project_{}", index);
            CONJURE_REQUIRE_OK(folders.write_text(
              folder + "/project.cnjr",
              std::format(R"({{"schema_version": 1, "name": "{}", "assets_root": "assets"}})", name)
            ));
            recent.push_back(core::json::object({
              {"root", (folders.path() / folder).generic_string()},
              {"name", name},
            }));
        }
        const std::string settings = core::json::object({
          {"schema_version", 1},
          {"activeTheme", "Midnight"},
          {"recentProjects", recent},
        }).to_string(true);
        editor_test::headless_editor editor(without_project(settings));
        REQUIRE(editor.context().user_settings().recentProjects.size() == MAX_RECENT_PROJECTS);
        start_screen screen = {};
        // The mockup's editor area under the menu bar and the status bar.
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f - 27.0f - 24.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        ImGuiWindow *window = ImGui::FindWindowByName(start_screen::WINDOW_NAME);
        REQUIRE(window != nullptr);
        const std::vector<const kit::record_item *> removes = all_recorded(start_screen::RECENT_REMOVE_KEY);
        REQUIRE(removes.size() == MAX_RECENT_PROJECTS);
        const f32 bottom = window->Pos.y + window->Size.y;
        // The last ones lie below the edge, and the scrollbar shows there is more.
        CHECK(removes.back()->bounds.max.y > bottom);
        CHECK(window->ScrollbarY);
        // The wheel brings the last one into view.
        scope.set_mouse(math::vec2(800.0f, 400.0f), false);
        draw_frame(editor, screen, scope);
        for (int notch = 0; notch < 40 && window->Scroll.y < window->ScrollMax.y; ++notch) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, -1.0f);
            draw_frame(editor, screen, scope);
        }
        draw_frame(editor, screen, scope);
        const std::vector<const kit::record_item *> scrolled = all_recorded(start_screen::RECENT_REMOVE_KEY);
        REQUIRE(scrolled.size() == MAX_RECENT_PROJECTS);
        CHECK(scrolled.back()->bounds.max.y <= bottom);
        CHECK(scrolled.back()->has(kit::item_state_flags::VISIBLE));
    }

    TEST_CASE("start_screen - a recent folder keeps the end that tells two projects apart, its start giving way") {
        // The phase 2 checkpoint's images: every recent path ended "...build/lane_a4/t...", cut at its end, so the
        // folders that tell the projects apart never showed (3.16.12).
        testing::temp_directory base = {};
        const std::string common = (base.path() / std::string(90, 'p') / "build" / "lane_a4").generic_string();
        const std::string first = common + "/grid_sweeper";
        const std::string second = common + "/asteroids";
        editor_test::headless_editor editor(without_project(settings_listing({{first, "One"}, {second, "Two"}})));
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        const kit::rect column = recorded(field_key(start_screen::OPEN_PATH_KEY)).bounds;
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        REQUIRE(metrics.measure(kit::type_role::MONO_SMALL, first).x > column.width());
        std::vector<std::string> shown = {};
        for (const kit::record_item &item : uiKit.kit().record().items()) {
            const std::string_view text = uiKit.kit().record().text_of(item);
            if (item.kind == kit::widget_kind::LABEL && item.role == kit::type_role::MONO_SMALL) {
                CHECK(item.bounds.max.x <= column.max.x + 0.5f);
                CHECK(metrics.measure(kit::type_role::MONO_SMALL, text).x <= column.width());
                shown.emplace_back(text);
            }
        }
        REQUIRE(shown.size() == 2);
        CHECK(shown[0].ends_with("/lane_a4/grid_sweeper"));
        CHECK(shown[1].ends_with("/lane_a4/asteroids"));
        CHECK(shown[0].find(display::ELLIPSIS) != std::string::npos);
        CHECK(shown[0] != shown[1]);
        // The entries keep the whole folder.
        CHECK(screen.entries()[0].rootText == first);
    }

    TEST_CASE("start_screen - a missing project's note stays in the column, its long name giving way to it") {
        testing::temp_directory present = {};
        const std::string longName(120, 'N');
        editor_test::headless_editor editor(without_project(settings_listing({
          {(present.path() / "gone").generic_string(), longName},
        })));
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        REQUIRE(screen.entries().size() == 1);
        REQUIRE(screen.entries()[0].missing);
        const kit::record_item *missing = find_text(kit::widget_kind::LABEL, "(missing)");
        const kit::record_item *name = find_text(kit::widget_kind::LABEL, longName);
        REQUIRE(missing != nullptr);
        REQUIRE(name != nullptr);
        // The column runs from the Open field to the end of its "..." button; the name ends in an ellipsis before
        // the note, which ends in it.
        const std::vector<const kit::record_item *> picks = all_recorded("pick");
        REQUIRE_FALSE(picks.empty());
        const kit::rect field = recorded(field_key(start_screen::OPEN_PATH_KEY)).bounds;
        const kit::rect column{field.min, math::vec2(picks[0]->bounds.max.x, field.max.y)};
        CHECK(missing->bounds.max.x <= column.max.x + 0.5f);
        CHECK(name->bounds.max.x <= missing->bounds.min.x);
        CHECK(name->bounds.min.x == doctest::Approx(column.min.x));
    }
}
