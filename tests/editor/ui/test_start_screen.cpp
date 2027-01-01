#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/ui/display_text.h"
#include "editor/ui/example_projects.h"
#include "editor/ui/path_text.h"
#include "editor/ui/project_flow.h"
#include "editor/ui/project_icon.h"
#include "editor/ui/ui_common.h"
#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/picture_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/image.h"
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

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <semaphore>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// start_screen.h: what the editor shows without a project (Recent Projects, New Project, Open Project...), drawn with
// the widget kit.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// The rows of the form's templates (new_project_form), and what a recent project's row has for its texts at
    /// 100 %: the row's 510 px without its padding, the icon and the gap after it.
    /// </summary>
    constexpr std::string_view SIMPLE_KEY = "template_simple";
    constexpr std::string_view EMPTY_KEY = "template_empty";
    constexpr f32 ROW_TEXT_WIDTH = 510.0f - 2.0f * 5.0f - 68.0f - 8.0f;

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
    /// Every item of the last frame with this key, in the order drawn (the recent projects' rows share theirs under the
    /// id scope of their index).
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

    /// <summary>
    /// Presses a key and draws until the keyboard has moved.
    /// </summary>
    void press(editor_test::headless_editor &editor, start_screen &screen, imgui_frame_scope &scope, ImGuiKey key) {
        kit_test::key(key, true);
        draw_frame(editor, screen, scope);
        kit_test::key(key, false);
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
    }

    /// <summary>
    /// Moves the pointer and draws until what it is on shows it.
    /// </summary>
    void point_at(
      editor_test::headless_editor &editor,
      start_screen &screen,
      imgui_frame_scope &scope,
      const math::vec2 &position
    ) {
        scope.set_mouse(position, false);
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, screen, scope);
        }
    }

    /// <summary>
    /// The middle of a recent project's row.
    /// </summary>
    [[nodiscard]] math::vec2 middle_of_row(usize index) {
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        REQUIRE(index < rows.size());
        return rows[index]->bounds.centre();
    }

    /// <summary>
    /// The recent projects' rows that are lit.
    /// </summary>
    [[nodiscard]] std::vector<usize> lit_rows() {
        std::vector<usize> indices = {};
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        for (usize index = 0; index < rows.size(); ++index) {
            if (rows[index]->line == kit::colour_token::ACCENT) {
                CHECK(rows[index]->fill == kit::colour_token::CONTROL);
                indices.push_back(index);
            }
        }
        return indices;
    }

    /// <summary>
    /// True when the keyboard is on a recent project's row and shows it.
    /// </summary>
    [[nodiscard]] bool keyboard_on_row(usize index) {
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        return index < rows.size() && rows[index]->has(kit::item_state_flags::FOCUSED);
    }

    /// <summary>
    /// Makes the projects one, two and three in 'folders' and returns the settings that list them in this order.
    /// </summary>
    [[nodiscard]] std::string three_projects(const testing::temp_directory &folders) {
        for (const char *name : {"one", "two", "three"}) {
            CONJURE_REQUIRE_OK(folders.write_text(
              std::format("{}/{}.cnjr", name, name),
              std::format(R"({{"schema_version": 1, "name": "{}", "assets_root": "assets"}})", name)
            ));
        }
        return settings_listing({
          {(folders.path() / "one").generic_string(), "One"},
          {(folders.path() / "two").generic_string(), "Two"},
          {(folders.path() / "three").generic_string(), "Three"},
        });
    }

    // Invalidate the borrowed ID at the beginning of each operation. A call must already
    // have its own ID, even when the list changes during a click.
    class sample_source final : public example_packs {
        public:
            example_pack row = {
              .id = "grid-sweeper",
              .name = "Grid Sweeper",
              .description = "Pilot a drone across three puzzle boards. Collect the relics and reach the dock.",
              .summary = "A drone puzzle in three flights",
              .picture = "offline.jxl",
              .bytes = 169406
            };
            std::string requested = {};
            u32 downloads = 0;
            u32 cancellations = 0;
            u32 removals = 0;
            bool refuse = false;

            [[nodiscard]] std::span<const example_pack> entries() const noexcept override {
                return {&row, 1};
            }

            [[nodiscard]] u64 revision() const noexcept override {
                return removals;
            }

            void tick() override {}
            void refresh() override {}

            core::result<void> download(std::string_view id) override {
                remember(id);
                ++downloads;
                if (refuse) {
                    return core::make_error(core::error_code::IO_FAILURE, "No connection. Check your network.");
                }
                row.error.clear();
                row.state = example_state::DOWNLOADING;
                return core::result<void>::success();
            }

            void cancel(std::string_view id) override {
                remember(id);
                ++cancellations;
                row.state = example_state::AVAILABLE;
            }

            core::result<void> uninstall(std::string_view id) override {
                remember(id);
                ++removals;
                row.state = example_state::AVAILABLE;
                return core::result<void>::success();
            }

        private:
            void remember(std::string_view id) {
                row.id.front() = '?';
                requested = id;
                row.id.front() = 'g';
            }
    };

    class sample_list final {
        public:
            editor_test::headless_editor editor{without_project()};
            sample_source service = {};
            kit::fixed_text_metrics metrics{};
            kit_test::kit_test_frame frame{math::vec2(1280.0f, 800.0f)};
            recent_icons pictures = {};
            example_projects examples = {};
            std::string selected = {};

            sample_list() {
                // A button draws its label only when the label has a width, and this frame loads no fonts.
                frame.kit().set_metrics(&metrics);
                ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
                draw();
                draw();
            }

            void draw() {
                frame.frame([this] {
                    const f32 scale = frame.kit().tokens().scale;
                    const kit::rect area{{24.0f, 24.0f}, {24.0f + 510.0f * scale, 24.0f}};
                    auto choice = examples.draw(editor.context(), service, pictures, area);
                    if (!choice.empty()) {
                        selected = choice;
                    }
                });
            }

            void click_button(std::string_view key) {
                const auto centre = recorded(key).bounds.centre();
                frame.set_mouse(centre, false);
                draw();
                frame.set_mouse(centre, true);
                draw();
                frame.set_mouse(centre, false);
                draw();
                draw();
            }

            void right_click(const math::vec2 &position) {
                frame.set_mouse(position, false);
                draw();
                ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
                draw();
                ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
                draw();
                draw();
                draw();
            }

            void key_press(ImGuiKey key) {
                kit_test::key(key, true);
                draw();
                kit_test::key(key, false);
                draw();
                draw();
            }
    };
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
        // The path reads as in the project's row.
        const std::string gone = support::native_path_text(present.path() / "gone");
        CHECK(screen.recent_problem().starts_with(std::format("'{}' no longer holds a project.", gone)));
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

    TEST_CASE("start_screen - #469 opening a project whose folder went or came back updates its row") {
        const testing::temp_directory folder = {};
        write_project(folder, "Moved");
        editor_test::headless_editor editor(without_project(settings_listing({
          {folder.path().generic_string(), "Moved"},
        })));
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        const auto says_missing = [] {
            return record().text_of(recorded(start_screen::RECENT_ROW_KEY)).ends_with(" Missing");
        };
        CHECK_FALSE(says_missing());

        // The project goes while the screen is open: the row is as it was until somebody opens it.
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(folder.path() / "project.cnjr", error));
        draw_frame(editor, screen, scope);
        CHECK_FALSE(says_missing());
        click(editor, screen, scope, recorded(start_screen::RECENT_ROW_KEY).id);
        draw_frame(editor, screen, scope);
        CHECK(screen.recent_problem().find("no longer holds a project") != std::string::npos);
        CHECK(says_missing());
        CHECK(recorded(start_screen::RECENT_ROW_KEY).text == kit::colour_token::DISABLED_TEXT);

        // It comes back. Nobody trusts it here, so the open is refused, and the row is no longer dimmed.
        write_project(folder, "Moved");
        click(editor, screen, scope, recorded(start_screen::RECENT_ROW_KEY).id);
        draw_frame(editor, screen, scope);
        CHECK_FALSE(screen.recent_problem().empty());
        CHECK(screen.recent_problem().find("no longer holds a project") == std::string::npos);
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        CHECK_FALSE(says_missing());
        CHECK(recorded(start_screen::RECENT_ROW_KEY).text == kit::colour_token::STRONG);
    }

    TEST_CASE("start_screen - a new project can open even when its location cannot be saved") {
        const testing::temp_directory parent = {};
        const testing::temp_directory directory = {};
        editor_test::headless_editor editor(without_project());
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        start_screen screen = {};
        CONJURE_REQUIRE_OK(screen.create_project(editor.context(), parent.path().generic_string(), "Woods"));
        CHECK(editor.context().host()->has_pending_project_open());
        CHECK(editor.log().contains(core::log_level::WARN, "as the location for new projects."));
        CHECK(editor.log().contains(core::log_level::WARN, "This choice lasts for this session."));
    }

    TEST_CASE("start_screen - a failed recent list save names the project that will return") {
        const testing::temp_directory directory = {};
        const auto gone = directory.file("Gone");
        editor_test::headless_editor editor(without_project(settings_listing({{gone.generic_string(), "Gone"}})));
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        start_screen screen = {};
        CHECK_FALSE(screen.remove_recent(editor.context(), gone).has_value());
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save the recent projects list. "));
        CHECK(editor.log().contains(core::log_level::WARN, "Gone' will be back next time."));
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
        CHECK(recorded(SIMPLE_KEY).bounds.max.y < recorded(EMPTY_KEY).bounds.min.y);
        CHECK(record().text_of(recorded(EMPTY_KEY)) == "Empty A scene with nothing in it");
        usize roots = 0;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        CHECK(record().text_of(recorded(SIMPLE_KEY)) == "Simple Ground, sky, and a camera");
        SUBCASE("default") {
            roots = 4;
        }
        SUBCASE("empty") {
            click(editor, screen, scope, recorded(EMPTY_KEY).id);
        }
#else
        CHECK(recorded(SIMPLE_KEY).has(kit::item_state_flags::DISABLED));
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
        (void) screen.open_project(editor.context(), "");
        (void) screen.create_project(editor.context(), "", "");
        for (int frame = 0; frame < 3; ++frame) {
            draw_frame(editor, screen, scope);
        }
        CHECK(ImGui::FindWindowByName(start_screen::WINDOW_NAME) != nullptr);
        // Each problem is a sentence in the error colour: opening's below the tabs, creating's beside Create.
        const kit::record_item *open = find_text(kit::widget_kind::LABEL, screen.open_problem());
        const kit::record_item *created = find_text(kit::widget_kind::LABEL, screen.new_problem());
        REQUIRE(open != nullptr);
        REQUIRE(created != nullptr);
        CHECK(open->text == kit::colour_token::ERR);
        CHECK(created->text == kit::colour_token::ERR);
        CHECK(open->bounds.min.y > recorded(start_screen::NEW_TAB_KEY).bounds.max.y);
        CHECK(open->bounds.max.y < recorded(field_key(start_screen::NEW_NAME_KEY)).bounds.min.y);
        const kit::rect create = recorded(start_screen::CREATE_KEY).bounds;
        CHECK(created->bounds.max.x < create.min.x);
        CHECK(created->bounds.min.y >= create.min.y);
        CHECK(created->bounds.max.y <= create.max.y);
        // Recent Projects shows the first of them too, and what to do without a project below it.
        const std::string problem = screen.open_problem();
        click(editor, screen, scope, recorded(start_screen::RECENT_TAB_KEY).id);
        const kit::record_item *shown = find_text(kit::widget_kind::LABEL, problem);
        const kit::record_item *hint = find_text(
          kit::widget_kind::LABEL,
          "No recent projects yet. Start one on the New Project tab, or open one with Open Project... above."
        );
        REQUIRE(shown != nullptr);
        REQUIRE(hint != nullptr);
        CHECK(shown->bounds.max.y < hint->bounds.min.y);
        CHECK(find_text(kit::widget_kind::LABEL, screen.new_problem()) == nullptr);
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
        // Its row shows the folder until the file is known.
        CHECK(screen.entries()[0].shownPath == support::native_path_text(folders.file("first")));
        screen.follow_recent(editor.context(), false);
        CHECK(screen.entries()[0].fileText.ends_with("/First.cnjr"));
        CHECK(screen.entries()[0].shownPath == support::native_path_text(folders.file("first/First.cnjr")));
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

    TEST_CASE("start_screen - #469 the wordmark and two tabs in a column centred in the work area") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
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

        // The column is 558 px, centred. The wordmark is centred in it, with the version at its lower right.
        const f32 left = 521.0f;
        const f32 right = left + 558.0f;
        const kit::rect mark = recorded("wordmark").bounds;
        CHECK(mark.min.x == doctest::Approx(left + 23.0f));
        CHECK(mark.min.y == doctest::Approx(80.0f));
        CHECK(mark.width() == doctest::Approx(512.0f));
        const kit::record_item *version = find_text(
          kit::widget_kind::LABEL,
          std::format("v {}", engine::engine_release_version_string())
        );
        REQUIRE(version != nullptr);
        CHECK(version->text == kit::colour_token::FAINT);
        CHECK(version->bounds.max.x == doctest::Approx(mark.max.x - 2.0f));
        CHECK(version->bounds.max.y <= mark.max.y + 2.0f);

        // The tabs start at the column's left and Open Project... ends at its right, in the same places on both tabs.
        const auto check_tabs = [&](std::string_view open, std::string_view closed) {
            CAPTURE(open);
            const kit::record_item &shown = recorded(open);
            const kit::record_item &other = recorded(closed);
            CHECK(shown.line == kit::colour_token::ACCENT);
            CHECK(shown.text == kit::colour_token::STRONG);
            CHECK(other.line == kit::colour_token::CLEAR);
            CHECK(other.text == kit::colour_token::MUTED);
            CHECK(recorded(start_screen::RECENT_TAB_KEY).bounds.min.x == doctest::Approx(left));
            CHECK(recorded(start_screen::RECENT_TAB_KEY).bounds.min.y > mark.max.y);
            CHECK(recorded(start_screen::OPEN_KEY).bounds.max.x == doctest::Approx(right));
        };
        CHECK(record().text_of(recorded(start_screen::RECENT_TAB_KEY)) == "Recent Projects");
        CHECK(record().text_of(recorded(start_screen::NEW_TAB_KEY)) == "New Project");
        check_tabs(start_screen::RECENT_TAB_KEY, start_screen::NEW_TAB_KEY);
        CHECK(all_recorded(start_screen::RECENT_ROW_KEY).size() == 2);
        CHECK(all_recorded(start_screen::CREATE_KEY).empty());
        const kit::rect newTab = recorded(start_screen::NEW_TAB_KEY).bounds;
        const kit::rect openButton = recorded(start_screen::OPEN_KEY).bounds;
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        CHECK(rows[0]->bounds.min.x == doctest::Approx(left + 24.0f));
        CHECK(rows[0]->bounds.max.x == doctest::Approx(right - 24.0f));

        click(editor, screen, scope, recorded(start_screen::NEW_TAB_KEY).id);
        check_tabs(start_screen::NEW_TAB_KEY, start_screen::RECENT_TAB_KEY);
        CHECK(all_recorded(start_screen::RECENT_ROW_KEY).empty());
        CHECK(all_recorded(start_screen::CREATE_KEY).size() == 1);
        CHECK(recorded(start_screen::NEW_TAB_KEY).bounds.min.x == doctest::Approx(newTab.min.x));
        CHECK(recorded(start_screen::NEW_TAB_KEY).bounds.max.x == doctest::Approx(newTab.max.x));
        CHECK(recorded(start_screen::OPEN_KEY).bounds.min.x == doctest::Approx(openButton.min.x));
        CHECK(recorded(start_screen::OPEN_KEY).bounds.min.y == doctest::Approx(openButton.min.y));
        CHECK(recorded(start_screen::CREATE_KEY).bounds.max.x == doctest::Approx(right - 24.0f));
        click(editor, screen, scope, recorded(start_screen::RECENT_TAB_KEY).id);
        check_tabs(start_screen::RECENT_TAB_KEY, start_screen::NEW_TAB_KEY);

        // A narrow work area gives the column what it has, within the margin.
        scope.set_display_size(math::vec2(420.0f, 600.0f));
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        CHECK(recorded(start_screen::RECENT_TAB_KEY).bounds.min.x == doctest::Approx(24.0f));
        CHECK(recorded("wordmark").bounds.width() <= 420.0f - 48.0f);
        CHECK(recorded(start_screen::OPEN_KEY).bounds.max.x <= 420.0f - 24.0f);

        // One too low for the list scrolls, and nothing moves aside for the scrollbar.
        scope.set_display_size(math::vec2(1600.0f, 400.0f));
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        REQUIRE(window->ScrollbarY);
        CHECK(recorded("wordmark").bounds.min.x == doctest::Approx(mark.min.x));
        CHECK(recorded(start_screen::OPEN_KEY).bounds.max.x == doctest::Approx(right));
        CHECK(all_recorded(start_screen::RECENT_ROW_KEY)[0]->bounds.max.x == doctest::Approx(right - 24.0f));
    }

    TEST_CASE("start_screen - #470 in a low window the spaces around the wordmark shrink and Create stays in view") {
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 712.0f));
        editor_test::ui_kit uiKit;
        const auto show = [&](f32 height) {
            scope.set_display_size(math::vec2(1280.0f, height));
            draw_frame(editor, screen, scope);
            draw_frame(editor, screen, scope);
            const ImGuiWindow *window = ImGui::FindWindowByName(start_screen::WINDOW_NAME);
            REQUIRE(window != nullptr);
            CHECK_FALSE(window->ScrollbarY);
            CHECK(recorded(start_screen::CREATE_KEY).bounds.max.y <= height);
        };
        show(712.0f);
        const f32 full = recorded("wordmark").bounds.min.y;
        CHECK(full == doctest::Approx(80.0f));
        const f32 tabs = recorded(start_screen::NEW_TAB_KEY).bounds.min.y - recorded("wordmark").bounds.max.y;
        show(675.0f);
        CHECK(recorded("wordmark").bounds.min.y == doctest::Approx(57.0f));
        show(638.0f);
        CHECK(recorded("wordmark").bounds.min.y == doctest::Approx(34.0f));
        CHECK(
          recorded(start_screen::NEW_TAB_KEY).bounds.min.y - recorded("wordmark").bounds.max.y
            == doctest::Approx(tabs - 28.0f)
        );
    }

    TEST_CASE("start_screen - #469 without a recent project it starts on New Project, with one on Recent Projects") {
        const testing::temp_directory present = {};
        write_project(present, "Present");
        bool any = false;
        SUBCASE("without") {
            any = false;
        }
        SUBCASE("with one") {
            any = true;
        }
        editor_test::headless_editor editor(without_project());
        if (any) {
            editor.context().user_settings().recentProjects.push_back(recent_project{present.path(), "Present"});
        }
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        CHECK(all_recorded(start_screen::RECENT_ROW_KEY).size() == (any ? 1u : 0u));
        CHECK(all_recorded(start_screen::CREATE_KEY).size() == (any ? 0u : 1u));
        // Taking the last one off the list leaves the person where they are.
        editor.context().user_settings().recentProjects.clear();
        draw_frame(editor, screen, scope);
        CHECK(all_recorded(start_screen::CREATE_KEY).size() == (any ? 0u : 1u));
    }

    TEST_CASE("start_screen - #469 a recent project shows its name, its file, and when it was last opened") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        editor_test::headless_editor editor(without_project());
        std::vector<recent_project> &recent = editor.context().user_settings().recentProjects;
        recent.push_back({.root = present.path(), .name = "Dated", .lastOpened = 86400});
        recent.push_back({.root = present.path() / "gone", .name = "Gone", .lastOpened = 86400});
        recent.push_back({.root = present.path(), .name = "Undated"});
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        REQUIRE(rows.size() == 3);
        const auto shown_path = [&](const std::filesystem::path &path) {
            return display::elide_path(
              support::native_path_text(path), ROW_TEXT_WIDTH, kit::type_role::MONO_SMALL, uiKit.kit().metrics()
            );
        };
        const std::string file = shown_path(present.path() / "project.cnjr");
        // Some time after 2 January 1970, in the largest unit.
        const std::string dated(record().text_of(*rows[0]));
        CHECK(dated.starts_with(std::format("Dated {} Last opened ", file)));
        CHECK(dated.ends_with(" years ago"));
        CHECK(rows[0]->text == kit::colour_token::STRONG);
        // One that is gone says so in place of the time, all of it dimmed, and its folder is what is left to show.
        CHECK(record().text_of(*rows[1]) == std::format("Gone {} Missing", shown_path(present.path() / "gone")));
        CHECK(rows[1]->text == kit::colour_token::DISABLED_TEXT);
        CHECK_FALSE(rows[1]->has(kit::item_state_flags::DISABLED));
        // One from before the time was kept shows none.
        CHECK(record().text_of(*rows[2]) == std::format("Undated {}", file));
        // The rows are apart by a hair and as tall as the icon with its padding.
        CHECK(rows[0]->bounds.height() == doctest::Approx(78.0f));
        CHECK(rows[1]->bounds.min.y - rows[0]->bounds.max.y == doctest::Approx(3.0f));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("start_screen - #492 a recent project's row shows the project's own icon, once it is read") {
        testing::temp_directory folders = {};
        CONJURE_REQUIRE_OK(folders.write_text(
          "own/own.cnjr",
          R"({"schema_version": 1, "name": "Own", "assets_root": "assets", "icon": "assets://logo.png"})"
        ));
        std::filesystem::create_directories(folders.file("own/assets"));
        core::image logo(128, 128);
        logo.fill(core::rgba8{10, 200, 30, 255});
        CONJURE_REQUIRE_OK(logo.save_png(folders.file("own/assets/logo.png")));
        CONJURE_REQUIRE_OK(folders.write_text("plain/plain.cnjr", R"({"schema_version": 1, "name": "Plain"})"));
        editor_test::picture_editor editor = {};
        editor.use_window_renderer(true);
        std::vector<recent_project> &recent = editor.context().user_settings().recentProjects;
        recent.push_back({.root = folders.file("plain"), .name = "Plain"});
        recent.push_back({.root = folders.file("own"), .name = "Own"});
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] {
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(editor.context());
                screen.draw(editor.context());
            }
            scope.end_frame();
            editor.end_frame();
        };
        // The tops of what is drawn with a texture of the renderer's, not the font atlas.
        const auto pictures = [] {
            std::vector<f32> tops = {};
            for (const ImDrawList *list : ImGui::GetDrawData()->CmdLists) {
                for (const ImDrawCmd &command : list->CmdBuffer) {
                    if (command.ElemCount == 0 || command.GetTexID() == ImGui::GetIO().Fonts->TexID) {
                        continue;
                    }
                    f32 top = 1e9f;
                    for (u32 offset = 0; offset < command.ElemCount; ++offset) {
                        const ImDrawIdx index = list->IdxBuffer[static_cast<int>(command.IdxOffset + offset)];
                        top = std::min(top, list->VtxBuffer[static_cast<int>(command.VtxOffset + index)].pos.y);
                    }
                    tops.push_back(top);
                }
            }
            return tops;
        };
        // Both have Conjure's icon until a job has read the file and its picture. No frame waits for that.
        draw();
        CHECK(pictures().empty());
        REQUIRE(editor_test::step_until(draw, [&] {
            return !pictures().empty();
        }));
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        REQUIRE(rows.size() == 2);
        const std::vector<f32> tops = pictures();
        REQUIRE(tops.size() == 1);
        CHECK(tops[0] > rows[1]->bounds.min.y);
        CHECK(tops[0] < rows[1]->bounds.max.y);
    }
#endif

    TEST_CASE("start_screen - #469 the pointer or the arrow keys light one recent project, and Enter opens it") {
        const testing::temp_directory folders = {};
        editor_test::headless_editor editor(without_project(three_projects(folders)));
        editor.trust_project(folders.path() / "two");
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        REQUIRE(all_recorded(start_screen::RECENT_ROW_KEY).size() == 3);
        CHECK(lit_rows().empty());
        point_at(editor, screen, scope, middle_of_row(2));
        CHECK(lit_rows() == std::vector<usize>{2});
        point_at(editor, screen, scope, middle_of_row(0));
        CHECK(lit_rows() == std::vector<usize>{0});
        point_at(editor, screen, scope, math::vec2(4.0f, 4.0f));
        CHECK(lit_rows().empty());

        // The keyboard: Tab gets to the list, the arrows go along it, one row lit at a time.
        for (int presses = 0; presses < 8 && !keyboard_on_row(0); ++presses) {
            press(editor, screen, scope, ImGuiKey_Tab);
        }
        REQUIRE(keyboard_on_row(0));
        CHECK(lit_rows() == std::vector<usize>{0});
        press(editor, screen, scope, ImGuiKey_DownArrow);
        REQUIRE(keyboard_on_row(1));
        CHECK(lit_rows() == std::vector<usize>{1});
        // The pointer takes the light and the keyboard with it, and the arrows go on from the row that is lit.
        point_at(editor, screen, scope, middle_of_row(2));
        CHECK(lit_rows() == std::vector<usize>{2});
        CHECK(keyboard_on_row(2));
        press(editor, screen, scope, ImGuiKey_UpArrow);
        REQUIRE(keyboard_on_row(1));
        CHECK(lit_rows() == std::vector<usize>{1});
        press(editor, screen, scope, ImGuiKey_UpArrow);
        REQUIRE(keyboard_on_row(0));
        CHECK(lit_rows() == std::vector<usize>{0});
        press(editor, screen, scope, ImGuiKey_DownArrow);
        REQUIRE(keyboard_on_row(1));
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        press(editor, screen, scope, ImGuiKey_Enter);
        CHECK(screen.recent_problem().empty());
        REQUIRE(editor.context().host()->has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->file_name() == "two.cnjr");
    }

    TEST_CASE("start_screen - #469 Enter opens the recent project that is lit when the pointer chose it") {
        const testing::temp_directory folders = {};
        editor_test::headless_editor editor(without_project(three_projects(folders)));
        // Only this one opens: another one would be refused and say so.
        editor.trust_project(folders.path() / "three");
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        SUBCASE("the pointer alone") {}
        SUBCASE("the pointer after the keyboard was on another one") {
            // It is in the window already: to ImGui a pointer that only now appears has not moved.
            point_at(editor, screen, scope, math::vec2(4.0f, 4.0f));
            press(editor, screen, scope, ImGuiKey_DownArrow);
            press(editor, screen, scope, ImGuiKey_DownArrow);
            REQUIRE(lit_rows() == std::vector<usize>{1});
        }
        SUBCASE("the pointer, back after it left") {
            point_at(editor, screen, scope, middle_of_row(0));
            REQUIRE(lit_rows() == std::vector<usize>{0});
            point_at(editor, screen, scope, math::vec2(4.0f, 4.0f));
            REQUIRE(lit_rows().empty());
            // Nothing is lit, so Enter opens nothing.
            press(editor, screen, scope, ImGuiKey_Enter);
            CHECK(screen.recent_problem().empty());
            REQUIRE_FALSE(editor.context().host()->has_pending_project_open());
        }
        point_at(editor, screen, scope, middle_of_row(2));
        CHECK(lit_rows() == std::vector<usize>{2});
        press(editor, screen, scope, ImGuiKey_Enter);
        CHECK(screen.recent_problem().empty());
        REQUIRE(editor.context().host()->has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->file_name() == "three.cnjr");
    }

    TEST_CASE("start_screen - #469 the first key on a fresh screen lights the project opened last") {
        const testing::temp_directory folders = {};
        editor_test::headless_editor editor(without_project(three_projects(folders)));
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        // Before a key is pressed nothing shows where the keyboard is, and Enter opens nothing.
        CHECK(lit_rows().empty());
        press(editor, screen, scope, ImGuiKey_Enter);
        CHECK(screen.recent_problem().empty());
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        CHECK(lit_rows().empty());
        ImGuiKey first = ImGuiKey_DownArrow;
        SUBCASE("an arrow") {
            first = ImGuiKey_DownArrow;
        }
        SUBCASE("Tab") {
            first = ImGuiKey_Tab;
        }
        press(editor, screen, scope, first);
        CHECK(lit_rows() == std::vector<usize>{0});
        CHECK(keyboard_on_row(0));
        press(editor, screen, scope, ImGuiKey_DownArrow);
        CHECK(lit_rows() == std::vector<usize>{1});
    }

    TEST_CASE("start_screen - #469 a recent project's menu opens it, shows its file, and takes it off the list") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        const std::filesystem::path gone = present.path() / "gone";
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
          {gone.generic_string(), "Gone"},
        })));
        editor.trust_project(present.path());
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        const auto open_menu = [&](usize index) {
            const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
            REQUIRE(index < rows.size());
            scope.set_mouse(rows[index]->bounds.centre(), false);
            draw_frame(editor, screen, scope);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw_frame(editor, screen, scope);
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            for (int frame = 0; frame < 3; ++frame) {
                draw_frame(editor, screen, scope);
            }
            CHECK(record().text_of(recorded(start_screen::MENU_OPEN_KEY)) == "Open");
            CHECK(record().text_of(recorded(start_screen::MENU_SHOW_KEY)) == "Show in Folder");
            CHECK(record().text_of(recorded(start_screen::MENU_REMOVE_KEY)) == "Remove from List");
            // The pointer opened it, so no item is chosen yet, though the row it is on had the keyboard.
            CHECK_FALSE(recorded(start_screen::MENU_OPEN_KEY).has(kit::item_state_flags::FOCUSED));
        };
        const auto enabled = [&](std::string_view key) {
            return !recorded(key).has(kit::item_state_flags::DISABLED);
        };
        const auto choose = [&](std::string_view key) {
            scope.set_mouse(recorded(key).bounds.centre(), false);
            draw_frame(editor, screen, scope);
            scope.set_mouse(recorded(key).bounds.centre(), true);
            draw_frame(editor, screen, scope);
            scope.set_mouse(recorded(key).bounds.centre(), false);
            draw_frame(editor, screen, scope);
            draw_frame(editor, screen, scope);
        };

        // Without a file manager to ask (a session nobody sits at) nothing shows a file.
        open_menu(0);
        CHECK(enabled(start_screen::MENU_OPEN_KEY));
        CHECK_FALSE(enabled(start_screen::MENU_SHOW_KEY));
        CHECK(enabled(start_screen::MENU_REMOVE_KEY));
        kit_test::key(ImGuiKey_Escape, true);
        draw_frame(editor, screen, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw_frame(editor, screen, scope);
        CHECK(record().find(start_screen::MENU_OPEN_KEY) == nullptr);

        std::vector<std::filesystem::path> shown = {};
        editor.context().set_file_opener([&shown](const std::filesystem::path &file, bool showInFolder) {
            CHECK(showInFolder);
            shown.push_back(file);
            return core::result<void>::success();
        });
        open_menu(0);
        choose(start_screen::MENU_SHOW_KEY);
        REQUIRE(shown.size() == 1);
        CHECK(shown[0] == present.path() / "project.cnjr");
        CHECK_FALSE(editor.context().host()->has_pending_project_open());

        // One that is gone can only leave the list.
        open_menu(1);
        CHECK_FALSE(enabled(start_screen::MENU_OPEN_KEY));
        CHECK_FALSE(enabled(start_screen::MENU_SHOW_KEY));
        CHECK(enabled(start_screen::MENU_REMOVE_KEY));
        choose(start_screen::MENU_REMOVE_KEY);
        REQUIRE(editor.context().user_settings().recentProjects.size() == 1);
        CHECK(editor.context().user_settings().recentProjects.front().name == "Present");
        CHECK(all_recorded(start_screen::RECENT_ROW_KEY).size() == 1);

        open_menu(0);
        choose(start_screen::MENU_OPEN_KEY);
        CHECK(screen.recent_problem().empty());
        CHECK(editor.context().host()->has_pending_project_open());
        editor.context().set_file_opener({});
    }

    TEST_CASE("start_screen - #469 Open Project... asks for a .cnjr file and opens it, or says why not") {
        testing::temp_directory project = {};
        write_project(project, "Picked");
        testing::temp_directory listed = {};
        write_project(listed, "Listed");
        editor_test::headless_editor editor(without_project(settings_listing({
          {listed.path().generic_string(), "Listed"},
        })));
        editor.trust_project(project.path());
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // Without the system's dialog there is nothing it could do.
        draw_frame(editor, screen, scope);
        CHECK(recorded(start_screen::OPEN_KEY).has(kit::item_state_flags::DISABLED));
        click(editor, screen, scope, recorded(start_screen::OPEN_KEY).id);
        CHECK(screen.open_problem().empty());

        std::optional<std::string> answer = std::nullopt;
        std::vector<kit::path_kind> asked = {};
        std::vector<std::string> extensions = {};
        uiKit.kit().set_picker({.pick = [&](const kit::path_request &request) {
            asked.push_back(request.kind);
            extensions.emplace_back(request.extensions);
            return answer;
        }});
        draw_frame(editor, screen, scope);
        CHECK_FALSE(recorded(start_screen::OPEN_KEY).has(kit::item_state_flags::DISABLED));
        // A cancel changes nothing.
        click(editor, screen, scope, recorded(start_screen::OPEN_KEY).id);
        CHECK(asked == std::vector<kit::path_kind>{kit::path_kind::OPEN_FILE});
        CHECK(extensions == std::vector<std::string>{"cnjr"});
        CHECK(screen.open_problem().empty());
        CHECK_FALSE(editor.context().host()->has_pending_project_open());

        // A file that is no project: why, right below the tabs, whichever tab is open.
        CONJURE_REQUIRE_OK(project.write_text("notes.txt", "not a project"));
        answer = (project.path() / "notes.txt").generic_string();
        click(editor, screen, scope, recorded(start_screen::OPEN_KEY).id);
        const std::string problem = screen.open_problem();
        CHECK(problem.find("is a file") != std::string::npos);
        for (const std::string_view key : {start_screen::RECENT_TAB_KEY, start_screen::NEW_TAB_KEY}) {
            CAPTURE(key);
            click(editor, screen, scope, recorded(key).id);
            const kit::record_item *shown = find_text(kit::widget_kind::LABEL, problem);
            REQUIRE(shown != nullptr);
            CHECK(shown->text == kit::colour_token::ERR);
            const f32 below = shown->bounds.min.y - recorded(key).bounds.max.y;
            CHECK(below > 0.0f);
            CHECK(below < 20.0f);
        }

        answer = (project.path() / "project.cnjr").generic_string();
        click(editor, screen, scope, recorded(start_screen::OPEN_KEY).id);
        CHECK(screen.open_problem().empty());
        REQUIRE(editor.context().host()->has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Picked");
    }

    TEST_CASE("start_screen - #469 without a file dialog Open Project... says why, and where a path can be typed") {
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        std::string reason = "There is no file picker here.";
        SUBCASE("no picker at all") {}
        SUBCASE("a picker that says why it cannot be used") {
            reason = "No file picker found (zenity or kdialog): type the path, or install one.";
            uiKit.kit().set_picker({
              .pick = [](const kit::path_request &) {
                  return std::optional<std::string>();
              },
              .unavailable = reason,
            });
        }
        draw_frame(editor, screen, scope);
        CHECK(recorded(start_screen::OPEN_KEY).has(kit::item_state_flags::DISABLED));
        scope.set_mouse(recorded(start_screen::OPEN_KEY).bounds.centre(), false);
        // Past ImGui's delay before a tooltip.
        for (int frame = 0; frame < 40; ++frame) {
            draw_frame(editor, screen, scope);
        }
        const std::string told = reason + " File > Open Project... takes a typed path.";
        CHECK(find_text(kit::widget_kind::LABEL, told) != nullptr);
    }

    TEST_CASE("start_screen - #469 New Project starts with the form of File > New Project, and Create makes it") {
        const testing::temp_directory games = {};
        editor_test::headless_editor editor(without_project());
        editor.context().user_settings().newProjectLocation = games.path();
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        const auto field = [](std::string_view key) {
            return std::string(record().text_of(recorded(field_key(key))));
        };
        // What the dialog starts with is a case of the workspace's.
        CHECK(field(start_screen::NEW_NAME_KEY) == "My Game");
        CHECK(support::path_from_utf8(field(start_screen::NEW_FOLDER_KEY)) == games.path());
        click(editor, screen, scope, recorded(start_screen::CREATE_KEY).id);
        CHECK(screen.new_problem().empty());
        CHECK(std::filesystem::is_regular_file(games.path() / "My Game" / "My Game.cnjr"));
        CHECK(editor.context().host()->has_pending_project_open());
    }

    TEST_CASE("start_screen - Create says what is missing, and while a project opens nothing more can be started") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor(without_project());
        editor.context().user_settings().newProjectLocation = parent.path();
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        start_screen screen = {};
        draw_frame(editor, screen, scope);
        // A name and no folder: its own sentence, nothing sent.
        type_into(editor, screen, scope, start_screen::NEW_FOLDER_KEY, " ");
        CHECK(screen.new_problem().find("folder") != std::string::npos);
        type_into(editor, screen, scope, start_screen::NEW_NAME_KEY, "Typed Game");
        click(editor, screen, scope, recorded(start_screen::CREATE_KEY).id);
        CHECK(screen.new_problem().find("folder") != std::string::npos);
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        // The folder typed too: the project is made and opened.
        type_into(editor, screen, scope, start_screen::NEW_FOLDER_KEY, parent.path().generic_string());
        CHECK(screen.new_problem().empty());
        CHECK(std::filesystem::is_regular_file(parent.path() / "Typed Game" / "Typed Game.cnjr"));
        CHECK(editor.context().host()->has_pending_project_open());
        // While the switch is pending the screen says so, and everything else is disabled.
        draw_frame(editor, screen, scope);
        const kit::record_item *opening = find_text(kit::widget_kind::LABEL, "Opening the project...");
        REQUIRE(opening != nullptr);
        CHECK(opening->text == kit::colour_token::MUTED);
        for (const std::string_view key : {
          start_screen::RECENT_TAB_KEY, start_screen::NEW_TAB_KEY, start_screen::OPEN_KEY, start_screen::CREATE_KEY,
          SIMPLE_KEY, EMPTY_KEY,
        }) {
            CAPTURE(key);
            CHECK(recorded(key).has(kit::item_state_flags::DISABLED));
        }
        CHECK(recorded(field_key(start_screen::NEW_NAME_KEY)).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(field_key(start_screen::NEW_FOLDER_KEY)).has(kit::item_state_flags::DISABLED));
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Typed Game");
    }

    TEST_CASE("start_screen - #469 a missing recent project message stays on Recent Projects") {
        testing::temp_directory folder = {};
        editor_test::headless_editor editor(without_project(settings_listing({
          {(folder.path() / "gone").generic_string(), "Gone"},
        })));
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        click(editor, screen, scope, recorded(start_screen::RECENT_ROW_KEY).id);
        draw_frame(editor, screen, scope);
        const std::string problem(screen.recent_problem());
        REQUIRE(problem.find("no longer holds a project") != std::string::npos);
        REQUIRE(find_text(kit::widget_kind::LABEL, problem) != nullptr);

        click(editor, screen, scope, recorded(start_screen::NEW_TAB_KEY).id);
        REQUIRE(record().find(start_screen::CREATE_KEY) != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, problem) == nullptr);
        click(editor, screen, scope, recorded(start_screen::RECENT_TAB_KEY).id);
        CHECK(find_text(kit::widget_kind::LABEL, problem) != nullptr);
    }

    TEST_CASE("start_screen - a click on a recent project opens it, on one that is gone says what to do") {
        testing::temp_directory present = {};
        write_project(present, "Present");
        editor_test::headless_editor editor(without_project(settings_listing({
          {present.path().generic_string(), "Present"},
          {(present.path() / "gone").generic_string(), "Gone"},
        })));
        editor.trust_project(present.path());
        start_screen screen = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        click(editor, screen, scope, all_recorded(start_screen::RECENT_ROW_KEY)[1]->id);
        CHECK(screen.recent_problem().find("no longer holds a project") != std::string::npos);
        CHECK_FALSE(editor.context().host()->has_pending_project_open());
        draw_frame(editor, screen, scope);
        const kit::record_item *problem = find_text(kit::widget_kind::LABEL, screen.recent_problem());
        REQUIRE(problem != nullptr);
        CHECK(problem->text == kit::colour_token::ERR);
        CHECK(problem->bounds.max.y < all_recorded(start_screen::RECENT_ROW_KEY)[0]->bounds.min.y);
        click(editor, screen, scope, all_recorded(start_screen::RECENT_ROW_KEY)[0]->id);
        CHECK(screen.open_problem().empty());
        CHECK(screen.recent_problem().empty());
        REQUIRE(editor.context().host()->has_pending_project_open());
        editor.pump();
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Present");
    }

    TEST_CASE("start_screen - Enter in New's folder creates, as its button does, and Enter in its name does not") {
        testing::temp_directory parent = {};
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
                for (const std::string_view tab : {start_screen::RECENT_TAB_KEY, start_screen::NEW_TAB_KEY}) {
                    CAPTURE(tab);
                    click(editor, screen, scope, recorded(tab).id);
                    CHECK(recorded(tab).line == kit::colour_token::ACCENT);
                    probe.reset();
                    draw_frame(editor, screen, scope);
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.kit_items() > 0);
                    CHECK(uiKit.kit().canary_warnings() == 0);
                }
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
            // The column ends where Open Project... does, and the content 24 px before that.
            CHECK(shown->bounds.max.x <= recorded(start_screen::OPEN_KEY).bounds.max.x - 24.0f + 0.5f);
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
        // The mockup's editor area under the menu bar.
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f - 27.0f));
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        ImGuiWindow *window = ImGui::FindWindowByName(start_screen::WINDOW_NAME);
        REQUIRE(window != nullptr);
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        REQUIRE(rows.size() == MAX_RECENT_PROJECTS);
        const f32 bottom = window->Pos.y + window->Size.y;
        // The last ones lie below the edge, and the scrollbar shows there is more.
        CHECK(rows.back()->bounds.max.y > bottom);
        CHECK(window->ScrollbarY);
        // The wheel brings the last one into view.
        scope.set_mouse(math::vec2(800.0f, 400.0f), false);
        draw_frame(editor, screen, scope);
        for (int notch = 0; notch < 40 && window->Scroll.y < window->ScrollMax.y; ++notch) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, -1.0f);
            draw_frame(editor, screen, scope);
        }
        draw_frame(editor, screen, scope);
        const std::vector<const kit::record_item *> scrolled = all_recorded(start_screen::RECENT_ROW_KEY);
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
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        REQUIRE(metrics.measure(kit::type_role::MONO_SMALL, first).x > ROW_TEXT_WIDTH);
        const std::vector<const kit::record_item *> rows = all_recorded(start_screen::RECENT_ROW_KEY);
        REQUIRE(rows.size() == 2);
        std::vector<std::string> shown = {};
        for (const kit::record_item *row : rows) {
            // Its name, its path and "Missing" for a folder that is not there.
            std::string_view text = record().text_of(*row);
            REQUIRE(text.size() > 12);
            REQUIRE(text.ends_with(" Missing"));
            text.remove_prefix(4);
            text.remove_suffix(8);
            CHECK(metrics.measure(kit::type_role::MONO_SMALL, text).x <= ROW_TEXT_WIDTH);
            shown.emplace_back(text);
        }
        CHECK(shown[0].ends_with("grid_sweeper"));
        CHECK(shown[1].ends_with("asteroids"));
        CHECK(shown[0].find("lane_a4") != std::string::npos);
        CHECK(shown[0].find(display::ELLIPSIS) != std::string::npos);
        CHECK(shown[0] != shown[1]);
        // The entries keep the whole folder.
        CHECK(screen.entries()[0].rootText == first);
    }

    TEST_CASE("start_screen - a missing project's long name ends in its row, above the word that says so") {
        testing::temp_directory present = {};
        const std::string longName(120, 'N');
        editor_test::headless_editor editor(without_project(settings_listing({
          {(present.path() / "gone").generic_string(), longName},
        })));
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 867.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        // With a file dialog Open Project... is on, so the row's texts are the only disabled ones.
        uiKit.kit().set_picker({.pick = [](const kit::path_request &) {
            return std::optional<std::string>();
        }});
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        REQUIRE(screen.entries().size() == 1);
        REQUIRE(screen.entries()[0].missing);
        const kit::record_item &row = recorded(start_screen::RECENT_ROW_KEY);
        const std::string_view text = record().text_of(row);
        CHECK(text.starts_with(longName));
        CHECK(text.ends_with(" Missing"));
        // Every glyph of the row, all of them in the disabled text, lies inside it. Only below the tabs: the version
        // under the wordmark is in Midnight's faint, which is the same colour.
        const ImGuiWindow *window = ImGui::FindWindowByName(start_screen::WINDOW_NAME);
        const theme_colour ink = uiKit.kit().tokens().colour(kit::colour_token::DISABLED_TEXT);
        const math::vec2 far(4000.0f, 4000.0f);
        const kit::rect below{math::vec2(-far.x, recorded("tabs").bounds.max.y), far};
        const kit::rect drawn = editor_test::drawn_in(window, ink, below);
        REQUIRE(drawn.width() > 0.0f);
        CHECK(drawn.min.x >= row.bounds.min.x);
        CHECK(drawn.max.x <= row.bounds.max.x);
        CHECK(drawn.min.y >= row.bounds.min.y);
        CHECK(drawn.max.y <= row.bounds.max.y);
    }

    TEST_CASE("start_screen - #541 three tabs share the row and Ctrl+Tab cycles them in order") {
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 900.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        CHECK(recorded(start_screen::NEW_TAB_KEY).line == kit::colour_token::ACCENT);
        kit_test::key(ImGuiMod_Ctrl, true);
        draw_frame(editor, screen, scope);
        for (const auto key : {
          start_screen::RECENT_TAB_KEY, start_screen::EXAMPLES_TAB_KEY, start_screen::NEW_TAB_KEY
        }) {
            press(editor, screen, scope, ImGuiKey_Tab);
            CHECK(recorded(key).line == kit::colour_token::ACCENT);
        }
        kit_test::key(ImGuiMod_Ctrl, false);
        draw_frame(editor, screen, scope);
        for (const f32 scale : {1.0f, 1.5f, 2.0f}) {
            CAPTURE(scale);
            scope.set_display_size(math::vec2(420.0f, 600.0f));
            uiKit.kit().apply_theme(editor.context().themes().active(), scale);
            draw_frame(editor, screen, scope);
            click(editor, screen, scope, recorded(start_screen::EXAMPLES_TAB_KEY).id);
            const auto &examples = recorded(start_screen::EXAMPLES_TAB_KEY);
            CHECK(record().text_of(examples) == "Example Projects");
            CHECK(examples.line == kit::colour_token::ACCENT);
            CHECK(recorded(start_screen::RECENT_TAB_KEY).bounds.max.x <= examples.bounds.min.x);
            CHECK(examples.bounds.max.x <= recorded(start_screen::NEW_TAB_KEY).bounds.min.x);
            CHECK(recorded(start_screen::NEW_TAB_KEY).bounds.max.x <= recorded(start_screen::OPEN_KEY).bounds.min.x);
            CHECK(recorded(start_screen::OPEN_KEY).bounds.max.x <= 420.0f);
            CHECK(record().find(start_screen::CREATE_KEY) == nullptr);
        }
    }

    TEST_CASE("start_screen - #541 the arrow keys choose the adjacent tab when the strip has focus") {
        editor_test::headless_editor editor(without_project());
        start_screen screen = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 900.0f));
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        draw_frame(editor, screen, scope);
        draw_frame(editor, screen, scope);
        for (usize i = 0; i < 8; ++i) {
            press(editor, screen, scope, ImGuiKey_Tab);
            if (recorded(start_screen::EXAMPLES_TAB_KEY).has(kit::item_state_flags::FOCUSED)) {
                break;
            }
        }
        REQUIRE(recorded(start_screen::EXAMPLES_TAB_KEY).has(kit::item_state_flags::FOCUSED));
        press(editor, screen, scope, ImGuiKey_LeftArrow);
        CHECK(recorded(start_screen::RECENT_TAB_KEY).line == kit::colour_token::ACCENT);
        press(editor, screen, scope, ImGuiKey_RightArrow);
        CHECK(recorded(start_screen::EXAMPLES_TAB_KEY).line == kit::colour_token::ACCENT);
    }

    TEST_CASE("start_screen - #541 download is explicit with a retry and cancel on the same card") {
        sample_list shown;
        auto &source = shown.service;
        REQUIRE(source.downloads == 0);
        CHECK(record().text_of(recorded("example")).find("Grid Sweeper Pilot a drone") != std::string_view::npos);
        CHECK(record().text_of(recorded("example")).find("165.4 KB") != std::string_view::npos);
        CHECK(record().text_of(recorded("download")) == "Download");
        CHECK(recorded("download").fill == kit::colour_token::ACCENT_FILL);
        source.row.disabledReason = "No local archive.";
        shown.draw();
        CHECK(recorded("download").has(kit::item_state_flags::DISABLED));
        shown.click_button("download");
        CHECK(source.downloads == 0);
        source.row.disabledReason.clear();
        source.refuse = true;
        shown.click_button("download");
        REQUIRE(source.downloads == 1);
        CHECK(source.requested == "grid-sweeper");
        const auto *error = find_text(kit::widget_kind::LABEL, "No connection. Check your network.");
        REQUIRE(error != nullptr);
        CHECK(error->text == kit::colour_token::ERR);
        CHECK(error->bounds.max.y < recorded("download").bounds.min.y);
        source.refuse = false;
        shown.click_button("download");
        CHECK(source.downloads == 2);
        CHECK(record().text_of(recorded("example")).find("0%") != std::string_view::npos);
        source.row.received = 72000;
        shown.draw();
        CHECK(record().find("download") == nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, "No connection. Check your network.") == nullptr);
        CHECK(record().text_of(recorded("example")).find("42%") != std::string_view::npos);
        CHECK(record().text_of(recorded("example")).find("Downloading") != std::string_view::npos);
        CHECK(record().text_of(recorded("cancel_download")) == "Cancel");
        source.row.received = source.row.bytes;
        shown.draw();
        CHECK(record().text_of(recorded("example")).find("100%") != std::string_view::npos);
        shown.click_button("cancel_download");
        CHECK(source.cancellations == 1);
        CHECK(source.requested == "grid-sweeper");
        CHECK(record().find("download") != nullptr);
        source.row.error = "The connection was lost.";
        shown.draw();
        REQUIRE(find_text(kit::widget_kind::LABEL, source.row.error) != nullptr);
        CHECK(source.downloads == 2);
    }

    TEST_CASE("start_screen - #541 installed gives New Project or Uninstall from the picture or button") {
        sample_list shown;
        auto &source = shown.service;
        shown.right_click(recorded("example").bounds.centre());
        CHECK(record().find("uninstall") == nullptr);
        source.row.state = example_state::INSTALLED;
        shown.draw();
        REQUIRE(record().text_of(recorded("example")).find("Installed") != std::string_view::npos);
        CHECK(record().text_of(recorded("use_example")) == "New Project...");
        CHECK(recorded("use_example").fill == kit::colour_token::ACCENT_FILL);
        const auto uninstall = [&] {
            CHECK(record().text_of(recorded("uninstall")) == "Uninstall");
            shown.click_button("uninstall");
            CHECK(source.removals == 1);
            CHECK(source.requested == "grid-sweeper");
            CHECK(shown.selected.empty());
            CHECK(record().find("download") != nullptr);
        };
        SUBCASE("start from the installed template") {
            shown.click_button("use_example");
            CHECK(shown.selected == "grid-sweeper");
            CHECK(source.removals == 0);
        }
        SUBCASE("the picture") {
            shown.right_click(recorded("example").bounds.min + math::vec2(20.0f));
            uninstall();
        }
        SUBCASE("the button") {
            shown.right_click(recorded("use_example").bounds.centre());
            uninstall();
        }
        SUBCASE("the copy is in use") {
            source.row.disabledReason = "Another editor is copying this example.";
            shown.right_click(recorded("example").bounds.centre());
            CHECK(recorded("uninstall").has(kit::item_state_flags::DISABLED));
            shown.click_button("uninstall");
            CHECK(source.removals == 0);
        }
    }

    TEST_CASE("start_screen - #541 both keyboard shortcuts open the installed example menu") {
        sample_list shown;
        shown.service.row.state = example_state::INSTALLED;
        shown.draw();
        shown.key_press(ImGuiKey_Tab);
        REQUIRE(recorded("use_example").has(kit::item_state_flags::FOCUSED));
        SUBCASE("Menu") {
            shown.key_press(ImGuiKey_Menu);
        }
        SUBCASE("Shift+F10") {
            kit_test::key(ImGuiMod_Shift, true);
            shown.draw();
            shown.key_press(ImGuiKey_F10);
            kit_test::key(ImGuiMod_Shift, false);
            shown.draw();
        }
        REQUIRE(record().text_of(recorded("uninstall")) == "Uninstall");
        CHECK(shown.service.removals == 0);
    }

    TEST_CASE("start_screen - #541 every steady example state draws without allocating") {
        sample_list shown;
        for (const f32 scale : {1.0f, 1.5f, 2.0f}) {
            shown.frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            for (const auto state : {example_state::AVAILABLE, example_state::DOWNLOADING, example_state::INSTALLED}) {
                shown.service.row.state = state;
                for (usize i = 0; i < 4; ++i) {
                    shown.draw();
                }
                CHECK(recorded("example").bounds.height() == doctest::Approx(158.0f * scale));
                CONJURE_CHECK_NO_ALLOCATIONS(shown.draw());
            }
        }
    }
}
