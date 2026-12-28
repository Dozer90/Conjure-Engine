#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/ui/project_flow.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/user_settings.h"
#include "conjure/platform/user_directories.h"

#include <filesystem>
#include <semaphore>
#include <string_view>
#include <system_error>

// editor/ui/project_flow.h: where a new project is offered, and what making one leaves behind for the next (#469). The
// checks of a typed path and the switch to a project are the start screen's and the workspace's tests.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    [[nodiscard]] editor_test::headless_editor_options without_project() {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        return options;
    }
}

TEST_SUITE("editor/ui/project_flow") {

    TEST_CASE("default_location - #469 the last new project's folder, then beside the project opened last") {
        const testing::temp_directory last = {};
        const testing::temp_directory games = {};
        editor_test::headless_editor editor(without_project());
        editor_user_settings &settings = editor.context().user_settings();
        // The parent is what counts: a recent project whose own folder is gone still says where projects are kept.
        settings.recentProjects.push_back(recent_project{games.path() / "gone", "Gone"});
        CHECK(project_flow::default_location(editor.context()) == games.path());
        settings.newProjectLocation = last.path();
        CHECK(project_flow::default_location(editor.context()) == last.path());
        settings.newProjectLocation = last.path() / "deleted";
        CHECK(project_flow::default_location(editor.context()) == games.path());
        settings.newProjectLocation = std::filesystem::path("relative");
        CHECK(project_flow::default_location(editor.context()) == games.path());
    }

    TEST_CASE("default_location - #469 with nothing to go by it is the person's own folder, or none") {
        editor_test::headless_editor editor(without_project());
        // A machine may name no such folder, or one that is not there: then nothing is offered.
        const core::result<std::filesystem::path> own = platform::user_documents_directory();
        std::error_code ignored = {};
        const bool there = own.has_value() && std::filesystem::is_directory(own.value(), ignored);
        const std::filesystem::path expected = there ? own.value() : std::filesystem::path();
        CHECK(project_flow::default_location(editor.context()) == expected);
        editor.context().user_settings().recentProjects.push_back(
          recent_project{std::filesystem::path("/nowhere/at/all/game").make_preferred(), "Elsewhere"}
        );
        CHECK(project_flow::default_location(editor.context()) == expected);
    }

    TEST_CASE("default_location - #469 beside the open project before a recent one, after the last new one's folder") {
        const testing::temp_directory games = {};
        const testing::temp_directory last = {};
        editor_test::headless_editor editor = {};
        editor_user_settings &settings = editor.context().user_settings();
        settings.recentProjects.push_back(recent_project{games.path() / "other", "Other"});
        const std::filesystem::path beside = editor.project_directory().parent_path();
        CHECK(std::filesystem::equivalent(project_flow::default_location(editor.context()), beside));
        settings.newProjectLocation = last.path();
        CHECK(project_flow::default_location(editor.context()) == last.path());
    }

    TEST_CASE("default_location - #469 a drive that does not answer holds nobody up, its folder is not offered") {
        const testing::temp_directory last = {};
        editor_test::headless_editor_options options = editor_test::one_worker_options();
        SUBCASE("without a project nothing is left to offer") {
            options.withProject = false;
        }
        SUBCASE("with one its parent is offered") {
            options.withProject = true;
        }
        editor_test::headless_editor editor(options);
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        REQUIRE(jobs.worker_count() == 1);
        jobs.wait_idle();
        editor.context().user_settings().newProjectLocation = last.path();
        // The only worker is busy, which stands for a drive that takes its time.
        std::binary_semaphore entered{0};
        std::binary_semaphore release{0};
        (void) jobs.schedule([&] {
            entered.release();
            release.acquire();
        });
        entered.acquire();
        const std::filesystem::path offered = project_flow::default_location(editor.context());
        release.release();
        jobs.wait_idle();
        if (options.withProject) {
            CHECK(std::filesystem::equivalent(offered, editor.project_directory().parent_path()));
        } else {
            CHECK(offered.empty());
        }
        // The drive answers again.
        CHECK(project_flow::default_location(editor.context()) == last.path());
    }

    TEST_CASE("create_project - #469 the next new project is offered the folder this one went into") {
        const testing::temp_directory games = {};
        CONJURE_REQUIRE_OK(games.write_text("taken", "a file in the way"));
        editor_test::headless_editor editor(without_project());
        const auto create = [&](std::string_view name) {
            return project_flow::create_project(
              editor.context(),
              games.path() / name,
              name,
              project_flow::project_template::EMPTY
            );
        };
        // A project that was not made leaves nothing behind.
        CHECK_FALSE(create("taken").has_value());
        CHECK(editor.context().user_settings().newProjectLocation.empty());
        CHECK(load_user_settings(editor.user_config_directory()).settings.newProjectLocation.empty());

        CONJURE_REQUIRE_OK(create("Made"));
        CHECK(editor.context().user_settings().newProjectLocation == games.path());
        const user_settings_load saved = load_user_settings(editor.user_config_directory());
        CHECK(saved.state == user_settings_state::LOADED);
        CHECK(saved.settings.newProjectLocation == games.path());
        // The switch to the project starts a new session, which still knows.
        editor.pump();
        REQUIRE(editor.context().has_project());
        CHECK(project_flow::default_location(editor.context()) == games.path());
    }
}
