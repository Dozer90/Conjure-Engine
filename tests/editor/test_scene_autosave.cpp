#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/commands/asset_duplicate.h"
#include "editor/core/scene_autosave.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/exit_code.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"

#include <atomic>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// scene_autosave.h: when a copy of unsaved work is written, what a crash leaves behind, and what may open or remove it.
// The editor only makes one in a windowed session, so every case begins it by hand.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view LEVEL = "assets://scenes/level.scene.json";
    constexpr std::string_view OTHER = "assets://scenes/other.scene.json";
    constexpr std::string_view RECOVERED = "assets://scenes/level_recovered.scene.json";

    [[nodiscard]] std::filesystem::path autosave_folder(const std::filesystem::path &project) {
        return project / ".conjure" / "autosave";
    }

    [[nodiscard]] std::vector<std::filesystem::path> copies_in(const std::filesystem::path &project) {
        std::vector<std::filesystem::path> files = {};
        std::error_code missing = {};
        for (const auto &entry : std::filesystem::directory_iterator(autosave_folder(project), missing)) {
            if (entry.path().extension() == ".snapshot") {
                files.push_back(entry.path());
            }
        }
        return files;
    }

    /// <summary>
    /// The file of the scene assets://scenes/'name'.scene.json.
    /// </summary>
    [[nodiscard]] std::filesystem::path scene_file(const editor_test::headless_editor &editor, std::string_view name) {
        return editor.project_directory() / "assets" / "scenes" / (std::string(name) + ".scene.json");
    }

    [[nodiscard]] core::vfs::native_file_identity identity_of(const std::filesystem::path &file) {
        const auto identity = core::vfs::identify_native_file(file);
        CONJURE_REQUIRE_OK(identity);
        return identity.value();
    }

    [[nodiscard]] scene_autosave &begin_session(editor_test::headless_editor &editor) {
        scene_autosave::begin(editor.context());
        return CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(editor.context()));
    }

    void open_scene(editor_test::headless_editor &editor, std::string_view path) {
        (void) editor.ok("scene.open", core::json::object({{"path", path}, {"discard", true}}));
    }

    void save_scene_as(editor_test::headless_editor &editor, std::string_view path) {
        (void) editor.ok("scene.save_as", core::json::object({{"path", path}}));
    }

    /// <summary>
    /// Leaves what a crash leaves: LEVEL as saved, open and clean, and a copy of it that also has 'entity' and that
    /// nobody holds.
    /// </summary>
    void leave_copy(editor_test::headless_editor &editor, std::string_view entity) {
        save_scene_as(editor, LEVEL);
        scene_autosave &interrupted = begin_session(editor);
        (void) editor.create_entity(entity);
        interrupted.tick(editor.context(), true);
        // Destroyed without retire(), so the file stays and its lock goes, as when the process dies.
        (void) scene_autosave::detach(editor.context());
        REQUIRE(copies_in(editor.project_directory()).size() == 1);
        open_scene(editor, LEVEL);
    }

    /// <summary>
    /// leave_copy() with the entity "Unsaved", and then a session in which that copy is the open, unsaved scene.
    /// </summary>
    [[nodiscard]] scene_autosave &recover(editor_test::headless_editor &editor) {
        leave_copy(editor, "Unsaved");
        scene_autosave &autosave = begin_session(editor);
        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        return autosave;
    }

    /// <summary>
    /// What puts the saved scene back when a recovered one is left: scene.open, with its refusal as the error.
    /// </summary>
    [[nodiscard]] core::result<void> open_saved(editor_test::headless_editor &editor, std::string_view path) {
        const auto reply = editor.send("scene.open", core::json::object({{"path", path}, {"discard", true}}));
        if (!reply.ok) {
            return core::make_error(reply.errorCode, reply.errorMessage);
        }
        return core::status::success();
    }

    /// <summary>
    /// The .meta file beside 'file'.
    /// </summary>
    [[nodiscard]] std::filesystem::path meta_of(std::filesystem::path file) {
        file += ".meta";
        return file;
    }

    /// <summary>
    /// Leaves 'path' as an asset whose file is gone. The open scene is OTHER then.
    /// </summary>
    void leave_missing_scene(editor_test::headless_editor &editor, std::string_view path, std::string_view name) {
        save_scene_as(editor, path);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path(path);
        REQUIRE(id.has_value());
        save_scene_as(editor, OTHER);
        const auto file = scene_file(editor, name);
        REQUIRE(std::filesystem::remove(file));
        REQUIRE(std::filesystem::remove(meta_of(file)));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
    }

    [[nodiscard]] bool has_entity(editor_test::headless_editor &editor, std::string_view name) {
        std::vector<ecs::entity> found = {};
        editor.scene().find_by_name(core::string_id(name), found);
        return !found.empty();
    }

    /// <summary>
    /// Changes a word of a copy's description and renews the sum before it, as if the copy had been written so.
    /// </summary>
    void rewrite_copy(const std::filesystem::path &copy, std::string_view word, std::string_view other) {
        auto text = editor_test::read_text_file(copy);
        text.erase(0, text.find('\n') + 1);
        const auto at = text.find(word);
        REQUIRE(at < text.find('\n'));
        text.replace(at, word.size(), other);
        const auto sum = std::format("{}-{:016x}\n", text.size(), core::hash::fnv1a64(text));
        editor_test::write_file_with_folders(copy, sum + text);
    }

    /// <summary>
    /// The path scripts read as Scene.ActivePath.
    /// </summary>
    [[nodiscard]] std::string loaded_path(editor_test::headless_editor &editor) {
        const auto loaded = editor.context().scene_manager().loaded_scenes();
        REQUIRE(loaded.size() == 1);
        return loaded.front().path;
    }
}

TEST_SUITE("editor/scene_autosave") {
    TEST_CASE("scene_autosave - a copy left by a crash opens as unsaved changes and goes with the next save") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        scene_autosave &autosave = begin_session(editor);
        const auto &offer = CONJURE_REQUIRE_NOT_NULL(autosave.offer());
        CHECK(offer.path == LEVEL);
        CHECK_FALSE(has_entity(editor, "Unsaved"));

        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        CHECK(autosave.offer() == nullptr);
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().scene_path() == LEVEL);
        CHECK(copies_in(editor.project_directory()).size() == 1);

        (void) editor.ok("scene.save");
        CHECK(copies_in(editor.project_directory()).empty());
    }

    TEST_CASE("scene_autosave - recovery respects a local edit and keeps an interrupted client label") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        auto &context = editor.context();
        auto &history = context.undo();
        auto &autosave = begin_session(editor);
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Keep Me"}}));
        SUBCASE("An open client group") {
            REQUIRE(history.has_open_transaction());
        }
        SUBCASE("The person intervened and saved") {
            protocol_request request = {};
            request.command = "entity.create";
            request.args = core::json::object({{"name", "Local"}});
            REQUIRE(context.dispatcher().dispatch(request)->ok);
            REQUIRE_FALSE(history.has_open_transaction());
            (void) editor.ok("scene.save");
        }
        SUBCASE("The person's own transaction still blocks recovery") {
            CONJURE_REQUIRE_OK(history.begin_transaction("Drag", 0));
            CHECK_FALSE(autosave.open_copy(context).has_value());
            CHECK_FALSE(has_entity(editor, "Unsaved"));
            REQUIRE(autosave.offer() != nullptr);
            CONJURE_REQUIRE_OK(context.end_transaction(0));
        }
        CONJURE_REQUIRE_OK(autosave.open_copy(context));
        CHECK(has_entity(editor, "Unsaved"));
        CHECK_FALSE(history.has_open_transaction());
        (void) editor.create_entity("After");
        (void) editor.ok("editor.end_transaction");
        REQUIRE(history.size() == 1);
        CHECK(history.entries().front()->label == "Keep Me");
    }

    TEST_CASE("regression - #459 a copy that still waits stays when the editor quits") {
        const testing::temp_directory project("scene_autosave_quit");
        editor_test::headless_editor_options options = {};
        options.projectFolder = [&project](const testing::temp_directory &) {
            return project.path();
        };
        {
            editor_test::headless_editor editor(options);
            leave_copy(editor, "Unsaved");
            scene_autosave &autosave = begin_session(editor);
            REQUIRE(autosave.offer() != nullptr);
            editor.application().request_quit(0);
            // Opened now, it would be the open scene, whose copy a quit removes.
            CHECK_FALSE(autosave.open_copy(editor.context()).has_value());
            CHECK(autosave.offer() != nullptr);
            CHECK_FALSE(editor.context().scene_dirty());
        }
        CHECK(copies_in(project.path()).size() == 1);
    }

    TEST_CASE("regression - #459 a copy nobody has answered for is offered again when the same project opens again") {
        const testing::temp_directory project("scene_autosave_again");
        {
            editor_test::headless_editor_options options = {};
            options.projectFolder = [&project](const testing::temp_directory &) {
                return project.path();
            };
            editor_test::headless_editor crashed(options);
            leave_copy(crashed, "Unsaved");
        }
        testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        // Run by a person, so that it looks for copies by itself. Without its window nothing opens one unasked.
        editor_options options = editor_test::scratch_editor_options(userConfig.path());
        options.headless = false;
        options.engineArguments.emplace_back("--headless");
        options.projectPath = project.path();
        options.trustProject = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        const auto offered = [&application] {
            const auto &autosave = CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(application.context()));
            return autosave.offer() != nullptr && autosave.offer()->path == LEVEL;
        };
        REQUIRE(offered());
        CONJURE_REQUIRE_OK(application.request_open_project(project.path()));
        CONJURE_REQUIRE_OK(application.pump_frame());
        REQUIRE_FALSE(application.has_pending_project_open());
        CHECK(application.startup_problem().empty());
        CHECK(offered());
        CHECK(copies_in(project.path()).size() == 1);
        application.shutdown();
    }

    TEST_CASE("regression - #459 the copy is on disk before Play starts any code") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        REQUIRE(jobs.worker_count() == 1);
        scene_autosave &autosave = begin_session(editor);
        (void) editor.create_entity("Unsaved");
        jobs.wait_idle();

        // With its only worker parked, nobody writes the copy unless the start of Play waits for it.
        struct release_worker {
            core::jobs::job_system &jobs;
            std::atomic<bool> &release;

            ~release_worker() {
                release.store(true);
                jobs.wait_idle();
            }
        };
        std::atomic<bool> parked = false;
        std::atomic<bool> release = false;
        {
            const release_worker guard{jobs, release};
            (void) jobs.schedule([&] {
                parked.store(true);
                (void) testing::spin_until_polls([&] { return release.load(); });
            });
            REQUIRE(testing::spin_until_polls([&] { return parked.load(); }));
            autosave.tick(editor.context(), true);
            CHECK(copies_in(editor.project_directory()).size() == 1);
            CHECK_FALSE(release.load());
        }
    }

    TEST_CASE("regression - #459 a copy may open by itself only into the untouched scene of the start") {
        editor_test::headless_editor editor = {};
        save_scene_as(editor, LEVEL);
        SUBCASE("an edit ends it, also once saved") {
            const scene_autosave &autosave = begin_session(editor);
            CHECK(autosave.untouched(editor.context()));
            (void) editor.create_entity("Mine");
            CHECK_FALSE(autosave.untouched(editor.context()));
            (void) editor.ok("scene.save");
            CHECK_FALSE(autosave.untouched(editor.context()));
        }
        SUBCASE("another scene ends it") {
            const scene_autosave &autosave = begin_session(editor);
            open_scene(editor, LEVEL);
            CHECK_FALSE(autosave.untouched(editor.context()));
        }
    }

    TEST_CASE("regression - #459 a recovered scene reports its own path to scripts") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        SUBCASE("the original is as it was") {
            CONJURE_REQUIRE_OK(begin_session(editor).open_copy(editor.context()));
            CHECK(loaded_path(editor) == LEVEL);
        }
        SUBCASE("the original changed, so the scene has no file until Save As") {
            const auto original = editor.project_directory() / "assets" / "scenes" / "level.scene.json";
            editor_test::write_file_with_folders(original, editor_test::read_text_file(original) + "\n");
            CONJURE_REQUIRE_OK(begin_session(editor).open_copy(editor.context()));
            CHECK(editor.context().scene_path().empty());
            CHECK(loaded_path(editor).empty());
            save_scene_as(editor, OTHER);
            CHECK(loaded_path(editor) == OTHER);
        }
        // Its records are a loaded scene's like any other.
        const auto loaded = editor.context().scene_manager().loaded_scenes();
        CONJURE_REQUIRE_OK(editor.context().scene_manager().unload(loaded.front().id));
        CHECK_FALSE(has_entity(editor, "Unsaved"));
    }

    TEST_CASE("regression - Save As changes the path the loaded scene reports to scripts") {
        editor_test::headless_editor editor = {};
        save_scene_as(editor, LEVEL);
        open_scene(editor, LEVEL);
        REQUIRE(loaded_path(editor) == LEVEL);
        save_scene_as(editor, OTHER);
        CHECK(loaded_path(editor) == OTHER);
    }

    TEST_CASE("regression - #459 a copy deleted from outside is written again") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = begin_session(editor);
        (void) editor.create_entity("First");
        autosave.tick(editor.context(), true);
        const auto written = copies_in(editor.project_directory());
        REQUIRE(written.size() == 1);

        REQUIRE(std::filesystem::remove(written.front()));
        // Windows keeps the lock file, which is in use, and with it the folder.
        std::error_code inUse = {};
        (void) std::filesystem::remove_all(autosave_folder(editor.project_directory()), inUse);
        (void) editor.create_entity("Second");
        autosave.tick(editor.context(), true);
        CHECK(copies_in(editor.project_directory()).size() == 1);

        SUBCASE("a save still removes it") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("a save also works once it is gone again") {
            for (const auto &copy : copies_in(editor.project_directory())) {
                REQUIRE(std::filesystem::remove(copy));
            }
            (void) editor.ok("scene.save");
        }
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("regression - #459 a copy deleted alone, with its folder still there, is written again") {
        // Without the folder the next write begins a session of its own, which expects no earlier copy.
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = begin_session(editor);
        (void) editor.create_entity("First");
        autosave.tick(editor.context(), true);
        const auto written = copies_in(editor.project_directory());
        REQUIRE(written.size() == 1);
        REQUIRE(std::filesystem::remove(written.front()));
        REQUIRE(std::filesystem::is_directory(autosave_folder(editor.project_directory())));
        (void) editor.create_entity("Second");
        autosave.tick(editor.context(), true);
        CHECK(copies_in(editor.project_directory()) == written);
    }

    TEST_CASE("regression - #459 a group of changes a program keeps open does not stop the copies") {
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(context.engine_context().jobs);
        context.imports().set_clock(&clock);
        scene_autosave &autosave = begin_session(editor);
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Of a program"}}));
        (void) editor.create_entity("Unsaved");
        SUBCASE("Play writes one at once") {
            autosave.tick(context, true);
        }
        SUBCASE("a due copy waits for the end of the group once") {
            autosave.tick(context);
            clock.advance(61.0);
            autosave.tick(context);
            jobs.wait_idle();
            CHECK(copies_in(editor.project_directory()).empty());
            clock.advance(60.0);
            autosave.tick(context);
            jobs.wait_idle();
        }
        CHECK(copies_in(editor.project_directory()).size() == 1);
        (void) editor.ok("editor.end_transaction");
        context.imports().set_clock(nullptr);
    }

    TEST_CASE("scene_autosave - a copy follows an edit by a minute, and the next one needs another edit") {
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        editor.context().imports().set_clock(&clock);
        scene_autosave &autosave = begin_session(editor);
        const auto advance = [&](f64 seconds) {
            clock.advance(seconds);
            autosave.tick(editor.context());
            CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs).wait_idle();
        };
        advance(200.0);
        CHECK(copies_in(editor.project_directory()).empty());

        (void) editor.create_entity("First");
        advance(0.0);
        advance(59.0);
        CHECK(copies_in(editor.project_directory()).empty());
        advance(1.0);
        const auto written = copies_in(editor.project_directory());
        REQUIRE(written.size() == 1);
        CHECK(editor_test::read_text_file(written.front()).find("First") != std::string::npos);

        // The next edit waits for a minute of its own, also while something is dragged, and replaces the same copy.
        (void) editor.create_entity("Second");
        const auto first = identity_of(written.front());
        advance(59.0);
        autosave.set_dragging(true);
        advance(1.0);
        CHECK(identity_of(written.front()).same_file_and_time(first));
        autosave.set_dragging(false);
        advance(0.0);
        CHECK(copies_in(editor.project_directory()) == written);
        CHECK(editor_test::read_text_file(written.front()).find("Second") != std::string::npos);

        const auto second = identity_of(written.front());
        advance(300.0);
        CHECK(identity_of(written.front()).same_file_and_time(second));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("scene_autosave - a write that fails keeps the last copy, and a later one replaces it") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = begin_session(editor);
        (void) editor.create_entity("First");
        autosave.tick(editor.context(), true);
        const auto written = copies_in(editor.project_directory());
        REQUIRE(written.size() == 1);
        const auto before = editor_test::read_text_file(written.front());

        (void) editor.create_entity("Second");
        {
            const editor_test::replace_blocker blocker(written.front());
            if (blocker.active()) {
                autosave.tick(editor.context(), true);
                CHECK(editor_test::read_text_file(written.front()) == before);
            }
        }
        autosave.tick(editor.context(), true);
        CHECK(copies_in(editor.project_directory()) == written);
        CHECK(editor_test::read_text_file(written.front()).find("Second") != std::string::npos);
    }

    TEST_CASE("scene_autosave - a copy another editor still holds is not offered") {
        editor_test::headless_editor editor = {};
        scene_autosave &running = begin_session(editor);
        (void) editor.create_entity("Unsaved");
        running.tick(editor.context(), true);
        {
            const scene_autosave second(editor.context());
            CHECK(second.offer() == nullptr);
        }
        CHECK(copies_in(editor.project_directory()).size() == 1);

        // The first editor ends without a word, which frees its lock.
        (void) scene_autosave::detach(editor.context());
        const scene_autosave next(editor.context());
        CHECK(next.offer() != nullptr);
    }

    TEST_CASE("scene_autosave - a damaged copy is kept and never offered") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        const auto copy = copies_in(editor.project_directory()).front();
        auto text = editor_test::read_text_file(copy);
        SUBCASE("cut off") {
            text.resize(text.size() / 2);
        }
        SUBCASE("one letter altered") {
            text[text.rfind("Unsaved")] = 'u';
        }
        SUBCASE("empty") {
            text.clear();
        }
        editor_test::write_file_with_folders(copy, text);

        const scene_autosave next(editor.context());
        CHECK(next.offer() == nullptr);
        CHECK(editor_test::read_text_file(copy) == text);
    }

    TEST_CASE("regression - #459 a copy from before the project's file was renamed is still offered") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        const auto copy = copies_in(editor.project_directory()).front();
        const auto offered = [&editor] {
            const scene_autosave next(editor.context());
            return next.offer() != nullptr;
        };
        SUBCASE("nothing has the old name now") {
            rewrite_copy(copy, "project.cnjr", "Earlier.cnjr");
            CHECK(offered());
        }
        SUBCASE("only the letter case changed") {
            rewrite_copy(copy, "project.cnjr", "Project.cnjr");
            CHECK(offered());
        }
        SUBCASE("a project with that name is in the folder, so the copy is that one's") {
            rewrite_copy(copy, "project.cnjr", "Another.cnjr");
            const auto another = editor.project_directory() / "Another.cnjr";
            editor_test::write_file_with_folders(another, R"({"name":"Another"})");
            CHECK_FALSE(offered());
            REQUIRE(std::filesystem::remove(another));
            CHECK(offered());
        }
        CHECK(copies_in(editor.project_directory()).size() == 1);
    }

    TEST_CASE("regression - #459 a copy of another computer is not offered, and the Console names its file") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        const auto copy = copies_in(editor.project_directory()).front();
        rewrite_copy(copy, CONJURE_PLATFORM_NAME, "Elsewhere");
        const auto before = editor_test::read_text_file(copy);
        const scene_autosave next(editor.context());
        CHECK(next.offer() == nullptr);
        CHECK(editor.log().contains(core::log_level::WARN, copy.filename().string()));
        CHECK(editor_test::read_text_file(copy) == before);
    }

    TEST_CASE("scene_autosave - a copy is not opened over unsaved changes") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        scene_autosave &autosave = begin_session(editor);
        (void) editor.create_entity("Newer");
        CHECK_FALSE(autosave.open_copy(editor.context()).has_value());
        CHECK(autosave.offer() != nullptr);
        CHECK(has_entity(editor, "Newer"));
        CHECK_FALSE(has_entity(editor, "Unsaved"));
        CHECK(copies_in(editor.project_directory()).size() == 1);
    }

    TEST_CASE("scene_autosave - a scene file changed since the copy is never overwritten by it") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        scene_autosave &autosave = begin_session(editor);
        const auto file = scene_file(editor, "level");
        const auto changed = editor_test::read_text_file(file) + "\n";
        editor_test::write_file_with_folders(file, changed);

        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(editor.context().scene_dirty());
        CHECK_FALSE(editor.send("scene.save").ok);
        CHECK_FALSE(editor.send("scene.save_as", core::json::object({{"path", LEVEL}})).ok);
        CHECK(editor_test::read_text_file(file) == changed);
        CHECK(copies_in(editor.project_directory()).size() == 1);

        // Another name keeps both.
        save_scene_as(editor, OTHER);
        CHECK(editor_test::read_text_file(scene_file(editor, "other")).find("Unsaved") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == changed);
        CHECK(copies_in(editor.project_directory()).empty());
    }

    TEST_CASE("scene_autosave - Save refuses when the scene's file changed after the copy was opened") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        CONJURE_REQUIRE_OK(begin_session(editor).open_copy(editor.context()));
        REQUIRE(editor.context().scene_path() == LEVEL);
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto asset = database.find_by_path(LEVEL);
        REQUIRE(asset.has_value());
        const auto file = scene_file(editor, "level");
        const auto changed = editor_test::read_text_file(file) + "\n";
        bool deleted = false;
        SUBCASE("another program wrote it") {
            editor_test::write_file_with_folders(file, changed);
        }
        SUBCASE("another program deleted it") {
            REQUIRE(std::filesystem::remove(file));
            deleted = true;
        }

        const auto refused = editor.send("scene.save");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::IO_ERROR);
        CHECK(std::filesystem::exists(file) == !deleted);
        if (!deleted) {
            CHECK(editor_test::read_text_file(file) == changed);
        }
        // Nothing of the work is lost: it is open and unsaved, without the path it can't have, and its copy is there.
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().scene_path().empty());
        CHECK(copies_in(editor.project_directory()).size() == 1);
        if (deleted) {
            // Nobody has its own name now, so it can have it back, and stays the same asset.
            save_scene_as(editor, LEVEL);
            CHECK(editor.context().scene_path() == LEVEL);
            CHECK(editor_test::read_text_file(file).find("Unsaved") != std::string::npos);
            CHECK(database.find_by_path(LEVEL) == asset);
            CHECK(copies_in(editor.project_directory()).empty());
        }
    }

    TEST_CASE("regression - #459 a recovered scene is saved to its file after a command of the editor rewrote it") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        scene_autosave &autosave = begin_session(editor);
        const auto file = scene_file(editor, "level");
        const auto before = editor_test::read_text_file(file);
        const auto after = before + "\n";
        std::string_view told = before;
        bool saved = true;
        SUBCASE("only the editor wrote it") {}
        SUBCASE("another program had changed it first") {
            told = "something else";
            saved = false;
        }
        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        editor_test::write_file_with_folders(file, after);
        autosave.source_rewritten(LEVEL, told, after);
        CHECK(editor.send("scene.save").ok == saved);
        CHECK((editor_test::read_text_file(file) == after) == !saved);
    }

    TEST_CASE("regression - #459 a copy finds the scene's file again after a command of the editor rewrote it") {
        editor_test::headless_editor editor = {};
        save_scene_as(editor, LEVEL);
        scene_autosave &autosave = begin_session(editor);
        std::string_view path = LEVEL;
        auto file = scene_file(editor, "level");
        SUBCASE("under the name it was opened by") {}
        SUBCASE("renamed since then") {
            auto moves = core::json::document::array();
            moves.push_back(core::json::object({{"from", LEVEL}, {"to", OTHER}}));
            (void) editor.ok("asset.move", core::json::object({{"moves", moves}}));
            path = OTHER;
            file = scene_file(editor, "other");
        }
        REQUIRE(editor.context().scene_path() == path);
        (void) editor.create_entity("Unsaved");
        autosave.tick(editor.context(), true);
        const auto before = editor_test::read_text_file(file);
        const auto after = before + "\n";
        editor_test::write_file_with_folders(file, after);
        autosave.source_rewritten(path, before, after);
        // No edit follows, and still the copy has to learn about the file.
        autosave.tick(editor.context(), true);
        (void) scene_autosave::detach(editor.context());
        open_scene(editor, path);
        CONJURE_REQUIRE_OK(begin_session(editor).open_copy(editor.context()));
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(editor.context().scene_path() == path);
    }

    TEST_CASE("scene_autosave - a deleted scene comes back under its own name and stays the same asset") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto asset = database.find_by_path(LEVEL);
        REQUIRE(asset.has_value());
        const auto file = scene_file(editor, "level");
        auto meta = file;
        meta += ".meta";
        REQUIRE(std::filesystem::remove(file));
        SUBCASE("its .meta file is still there") {}
        SUBCASE("its .meta file is gone too") {
            REQUIRE(std::filesystem::remove(meta));
        }

        CONJURE_REQUIRE_OK(begin_session(editor).open_copy(editor.context()));
        CHECK(editor.context().scene_path().empty());
        save_scene_as(editor, LEVEL);
        CHECK(editor_test::read_text_file(file).find("Unsaved") != std::string::npos);
        CHECK(editor_test::read_text_file(meta).find(asset->to_string()) != std::string::npos);
        CHECK(database.find_by_path(LEVEL) == asset);
        CHECK(copies_in(editor.project_directory()).empty());
    }

    TEST_CASE("scene_autosave - a scene that was never saved comes back without a path and takes no other's") {
        editor_test::headless_editor editor = {};
        save_scene_as(editor, LEVEL);
        const auto before = editor_test::read_text_file(scene_file(editor, "level"));
        (void) editor.ok("scene.new", core::json::object({{"name", "Draft"}}));
        scene_autosave &interrupted = begin_session(editor);
        (void) editor.create_entity("Unsaved");
        interrupted.tick(editor.context(), true);
        (void) scene_autosave::detach(editor.context());
        open_scene(editor, LEVEL);

        scene_autosave &autosave = begin_session(editor);
        const auto &offer = CONJURE_REQUIRE_NOT_NULL(autosave.offer());
        CHECK(offer.path.empty());
        CHECK(offer.name == "Draft");
        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().scene_path().empty());
        CHECK_FALSE(editor.send("scene.save_as", core::json::object({{"path", LEVEL}})).ok);
        CHECK(editor_test::read_text_file(scene_file(editor, "level")) == before);
        save_scene_as(editor, OTHER);
        CHECK(editor.context().scene_path() == OTHER);
        CHECK(copies_in(editor.project_directory()).empty());
    }

    TEST_CASE("scene_autosave - discard removes a copy for good, and later keeps it for the next start") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        bool kept = false;
        {
            scene_autosave next(editor.context());
            REQUIRE(next.offer() != nullptr);
            SUBCASE("discard") {
                CONJURE_REQUIRE_OK(next.discard_copy());
                CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
            }
            SUBCASE("later") {
                next.later();
                kept = true;
            }
            CHECK(next.offer() == nullptr);
        }
        CHECK(copies_in(editor.project_directory()).empty() == !kept);
        const scene_autosave again(editor.context());
        CHECK((again.offer() != nullptr) == kept);
    }

    TEST_CASE("scene_autosave - saving a scene, or leaving it on purpose, removes its copy and the lock") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = begin_session(editor);
        (void) editor.create_entity("Unsaved");
        autosave.tick(editor.context(), true);
        REQUIRE(copies_in(editor.project_directory()).size() == 1);
        SUBCASE("saved") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("another scene") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        }
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("scene_autosave - Undo back to the saved scene removes its copy, and Redo gets a new one") {
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        editor.context().imports().set_clock(&clock);
        (void) editor.ok("scene.save");
        scene_autosave &autosave = begin_session(editor);
        const auto advance = [&](f64 seconds) {
            clock.advance(seconds);
            autosave.tick(editor.context());
            CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs).wait_idle();
        };
        (void) editor.create_entity("Undone");
        advance(0.0);
        advance(60.0);
        REQUIRE(copies_in(editor.project_directory()).size() == 1);
        (void) editor.ok("history.undo");
        REQUIRE_FALSE(editor.context().scene_dirty());
        advance(0.0);
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));

        // What comes back with Redo is unsaved again and waits for a minute of its own.
        advance(200.0);
        (void) editor.ok("history.redo");
        REQUIRE(editor.context().scene_dirty());
        advance(0.0);
        advance(59.0);
        CHECK(copies_in(editor.project_directory()).empty());
        advance(1.0);
        REQUIRE(copies_in(editor.project_directory()).size() == 1);
        // The new copy still knows which file it belongs to.
        (void) scene_autosave::detach(editor.context());
        scene_autosave &next = begin_session(editor);
        CHECK(CONJURE_REQUIRE_NOT_NULL(next.offer()).path == editor.context().scene_path());
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("scene_autosave - a normal quit removes the open scene's copy, and any other end keeps it") {
        const testing::temp_directory project("scene_autosave_end");
        editor_test::headless_editor_options options = {};
        options.projectFolder = [&project](const testing::temp_directory &) {
            return project.path();
        };
        std::optional<engine::exit_code> quit = {};
        SUBCASE("a quit") {
            quit = engine::exit_code::OK;
        }
        SUBCASE("a quit after an error") {
            quit = engine::exit_code::RUNTIME_FAILURE;
        }
        SUBCASE("an end nobody asked for") {}
        {
            editor_test::headless_editor editor(options);
            scene_autosave &autosave = begin_session(editor);
            (void) editor.create_entity("Unsaved");
            autosave.tick(editor.context(), true);
            REQUIRE(copies_in(project.path()).size() == 1);
            if (quit.has_value()) {
                editor.application().request_quit(static_cast<int>(*quit));
            }
        }
        CHECK(copies_in(project.path()).empty() == (quit == engine::exit_code::OK));
    }

    TEST_CASE("scene_autosave - leaving a recovered scene opens the saved one and keeps the copy for the next start") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = recover(editor);
        editor_context &context = editor.context();
        const auto copy = copies_in(editor.project_directory()).front();
        const auto written = identity_of(copy);
        const auto saved = editor_test::read_text_file(scene_file(editor, "level"));
        std::string_view newest = "Unsaved";
        bool rewritten = true;
        // Windows keeps the lock file, which is in use, and with it the folder.
        std::error_code inUse = {};
        SUBCASE("nothing changed since it opened") {
            rewritten = false;
        }
        SUBCASE("a connected program changed the scene") {
            (void) editor.create_entity("Newer");
            newest = "Newer";
        }
        SUBCASE("the copy was deleted") {
            REQUIRE(std::filesystem::remove(copy));
        }
        SUBCASE("the copy's lock was deleted") {
            auto lock = copy;
            lock.replace_extension(".lock");
            rewritten = std::filesystem::remove(lock, inUse);
        }
        SUBCASE("the whole folder was deleted") {
            REQUIRE(std::filesystem::remove(copy));
            (void) std::filesystem::remove_all(autosave_folder(editor.project_directory()), inUse);
        }

        CONJURE_REQUIRE_OK(autosave.leave_copy(context, [&editor] { return open_saved(editor, LEVEL); }));
        CHECK(context.scene_path() == LEVEL);
        CHECK_FALSE(context.scene_dirty());
        CHECK_FALSE(has_entity(editor, "Unsaved"));
        CHECK(editor_test::read_text_file(scene_file(editor, "level")) == saved);
        // This session doesn't ask about it again.
        CHECK(autosave.offer() == nullptr);
        REQUIRE(copies_in(editor.project_directory()).size() == 1);
        if (!rewritten) {
            CHECK(identity_of(copy).same_file_and_time(written));
        }

        (void) scene_autosave::detach(context);
        scene_autosave &next = begin_session(editor);
        CHECK(CONJURE_REQUIRE_NOT_NULL(next.offer()).path == LEVEL);
        CONJURE_REQUIRE_OK(next.open_copy(context));
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(has_entity(editor, newest));
        CHECK(context.scene_path() == LEVEL);
    }

    TEST_CASE("scene_autosave - a copy left for later stays as it is beside the copies that follow") {
        const testing::temp_directory project("scene_autosave_waiting");
        editor_test::headless_editor_options options = {};
        options.projectFolder = [&project](const testing::temp_directory &) {
            return project.path();
        };
        std::filesystem::path waiting = {};
        std::string before = {};
        usize left = 1;
        {
            editor_test::headless_editor editor(options);
            scene_autosave &autosave = recover(editor);
            waiting = copies_in(project.path()).front();
            before = editor_test::read_text_file(waiting);
            CONJURE_REQUIRE_OK(autosave.leave_copy(editor.context(), [&editor] { return open_saved(editor, LEVEL); }));
            (void) editor.create_entity("Newer");
            autosave.tick(editor.context(), true);
            REQUIRE(copies_in(project.path()).size() == 2);
            SUBCASE("a crash leaves both, and both are offered") {
                left = 2;
                (void) scene_autosave::detach(editor.context());
                scene_autosave &next = begin_session(editor);
                const u64 first = CONJURE_REQUIRE_NOT_NULL(next.offer()).size;
                next.later();
                CHECK(CONJURE_REQUIRE_NOT_NULL(next.offer()).size != first);
                next.later();
                CHECK(next.offer() == nullptr);
            }
            SUBCASE("a save and a normal quit") {
                (void) editor.ok("scene.save");
                CHECK(copies_in(project.path()).size() == 1);
                editor.application().request_quit(0);
            }
            SUBCASE("a normal quit without a save") {
                editor.application().request_quit(0);
            }
        }
        CHECK(copies_in(project.path()).size() == left);
        CHECK(editor_test::read_text_file(waiting) == before);
    }

    TEST_CASE("scene_autosave - leaving a recovered scene that has no saved file keeps its copy too") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const auto open_empty = [&editor]() -> core::result<void> {
            (void) editor.ok("scene.new", core::json::object({{"name", "Untitled"}, {"discard", true}}));
            return core::status::success();
        };
        std::string_view original = "";
        SUBCASE("it was never saved") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Draft"}, {"discard", true}}));
            scene_autosave &interrupted = begin_session(editor);
            (void) editor.create_entity("Unsaved");
            interrupted.tick(context, true);
            (void) scene_autosave::detach(context);
        }
        SUBCASE("its file is gone") {
            leave_copy(editor, "Unsaved");
            REQUIRE(std::filesystem::remove(scene_file(editor, "level")));
            original = LEVEL;
        }
        CONJURE_REQUIRE_OK(open_empty());
        scene_autosave &autosave = begin_session(editor);
        CONJURE_REQUIRE_OK(autosave.open_copy(context));
        CHECK(autosave.original() == original);
        REQUIRE(context.scene_path().empty());
        // With another change the copy is written once more, and it still has to say whose scene it is.
        (void) editor.create_entity("Newer");

        CONJURE_REQUIRE_OK(autosave.leave_copy(context, open_empty));
        CHECK_FALSE(has_entity(editor, "Unsaved"));
        CHECK_FALSE(context.scene_dirty());
        CHECK(copies_in(editor.project_directory()).size() == 1);
        (void) scene_autosave::detach(context);
        scene_autosave &next = begin_session(editor);
        CHECK(CONJURE_REQUIRE_NOT_NULL(next.offer()).path == original);
        CONJURE_REQUIRE_OK(next.open_copy(context));
        CHECK(has_entity(editor, "Newer"));
    }

    TEST_CASE("scene_autosave - a recovered scene stays open while its copy can't be kept") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = recover(editor);
        const auto copy = copies_in(editor.project_directory()).front();
        bool opened = false;
        const auto leave = [&] {
            return autosave.leave_copy(editor.context(), [&] {
                opened = true;
                return open_saved(editor, LEVEL);
            });
        };
        const auto check_refused = [&](const std::string &content) {
            CHECK_FALSE(leave().has_value());
            CHECK_FALSE(opened);
            CHECK(has_entity(editor, "Unsaved"));
            CHECK(editor.context().scene_dirty());
            CHECK(editor.context().scene_path() == LEVEL);
            CHECK(editor_test::read_text_file(copy) == content);
        };
        SUBCASE("another program changed the copy") {
            const auto changed = editor_test::read_text_file(copy) + " ";
            editor_test::write_file_with_folders(copy, changed);
            check_refused(changed);
        }
        SUBCASE("the last change can't be written, until the second try") {
            (void) editor.create_entity("Newer");
            {
                const editor_test::replace_blocker blocker(copy);
                if (blocker.active()) {
                    check_refused(editor_test::read_text_file(copy));
                }
            }
            CONJURE_REQUIRE_OK(leave());
            CHECK_FALSE(has_entity(editor, "Newer"));
            CHECK(editor_test::read_text_file(copy).find("Newer") != std::string::npos);
        }
    }

    TEST_CASE("scene_autosave - a recovered scene stays open with its copy when the saved one doesn't open") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = recover(editor);
        SUBCASE("its file is gone") {}
        SUBCASE("a merge left its marks in the file") {
            editor.log().allow_errors();
            editor_test::write_file_with_folders(scene_file(editor, "other"), "<<<<<<< ours\n");
        }
        const auto left = autosave.leave_copy(editor.context(), [&editor] { return open_saved(editor, OTHER); });
        CHECK_FALSE(left.has_value());
        CHECK(has_entity(editor, "Unsaved"));
        CHECK(editor.context().scene_dirty());
        CHECK(editor.context().scene_path() == LEVEL);
        {
            // The copy still belongs to this session.
            const scene_autosave second(editor.context());
            CHECK(second.offer() == nullptr);
        }
        CHECK(copies_in(editor.project_directory()).size() == 1);
        (void) editor.ok("scene.save");
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("scene_autosave - a running game or half a change holds the recovered scene until it is over") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = recover(editor);
        editor_context &context = editor.context();
        CONJURE_CHECK_OK(scene_autosave::can_replace_scene(context));
        std::string_view end = {};
        SUBCASE("a running game") {
            (void) editor.ok("play.start");
            end = "play.stop";
        }
        SUBCASE("a group of changes a program keeps open") {
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Of a program"}}));
            (void) editor.create_entity("Half");
            end = "editor.end_transaction";
        }
        CHECK_FALSE(scene_autosave::can_replace_scene(context).has_value());
        bool opened = false;
        const auto left = autosave.leave_copy(context, [&opened]() -> core::result<void> {
            opened = true;
            return core::status::success();
        });
        CHECK_FALSE(left.has_value());
        CHECK_FALSE(opened);
        CHECK(has_entity(editor, "Unsaved"));

        (void) editor.ok(end);
        CONJURE_CHECK_OK(scene_autosave::can_replace_scene(context));
        CONJURE_REQUIRE_OK(autosave.leave_copy(context, [&editor] { return open_saved(editor, LEVEL); }));
        CHECK_FALSE(has_entity(editor, "Unsaved"));
        CHECK(copies_in(editor.project_directory()).size() == 1);
    }

    TEST_CASE("scene_autosave - a recovered scene that was saved meanwhile gets no new copy when it is left") {
        editor_test::headless_editor editor = {};
        scene_autosave &autosave = recover(editor);
        (void) editor.ok("scene.save");
        CONJURE_REQUIRE_OK(autosave.leave_copy(editor.context(), [&editor] { return open_saved(editor, LEVEL); }));
        CHECK(has_entity(editor, "Unsaved"));
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("scene_autosave - a recovered scene saved under a new name leaves its original as it was") {
        editor_test::headless_editor editor = {};
        (void) recover(editor);
        const auto files = editor_test::project_file_snapshot(editor.project_directory());
        save_scene_as(editor, RECOVERED);
        CHECK(editor.context().scene_path() == RECOVERED);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(has_entity(editor, "Unsaved"));
        const auto saved = editor_test::read_text_file(scene_file(editor, "level_recovered"));
        CHECK(saved.find("Unsaved") != std::string::npos);
        auto now = editor_test::project_file_snapshot(editor.project_directory());
        CHECK(now.erase("assets/scenes/level_recovered.scene.json") == 1);
        CHECK(now.erase("assets/scenes/level_recovered.scene.json.meta") == 1);
        CHECK(now == files);
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("scene_autosave - a copy put off or saved under a new name leaves the open scene alone") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        save_scene_as(editor, OTHER);
        (void) editor.create_entity("Mine");
        editor_context &context = editor.context();
        scene_autosave &autosave = begin_session(editor);
        REQUIRE(autosave.offer() != nullptr);
        const auto copy = copies_in(editor.project_directory()).front();
        const auto content = editor_test::read_text_file(copy);
        const auto files = editor_test::project_file_snapshot(editor.project_directory());
        const auto shown = editor.serialised_scene();
        SUBCASE("put off") {
            autosave.later();
            CHECK(editor_test::read_text_file(copy) == content);
            CHECK(editor_test::project_file_snapshot(editor.project_directory()) == files);
            const scene_autosave next(context);
            CHECK(next.offer() != nullptr);
        }
        SUBCASE("saved") {
            std::string path(RECOVERED);
            CONJURE_REQUIRE_OK(autosave.save_copy(context, path));
            CHECK(path == RECOVERED);
            const auto saved = editor_test::read_text_file(scene_file(editor, "level_recovered"));
            CHECK(saved.find("Unsaved") != std::string::npos);
            CHECK(content.ends_with("\n" + saved));
            const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
            CHECK(database.find_by_path(RECOVERED).has_value());
            CHECK(autosave.offer() == nullptr);
            CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
            // Only the new scene and its .meta file came, so the original is as it was, byte for byte.
            auto now = editor_test::project_file_snapshot(editor.project_directory());
            CHECK(now.erase("assets/scenes/level_recovered.scene.json") == 1);
            CHECK(now.erase("assets/scenes/level_recovered.scene.json.meta") == 1);
            CHECK(now == files);
        }
        CHECK(editor.serialised_scene() == shown);
        CHECK(context.scene_path() == OTHER);
        CHECK(context.scene_dirty());
        (void) editor.ok("history.undo");
        CHECK_FALSE(has_entity(editor, "Mine"));
    }

    TEST_CASE("scene_autosave - a copy can be saved while no scene is open, and none opens") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        (void) editor.ok("scene.close");
        scene_autosave &autosave = begin_session(editor);
        std::string path(RECOVERED);
        CONJURE_REQUIRE_OK(autosave.save_copy(editor.context(), path));
        CHECK_FALSE(editor.context().has_scene());
        const auto saved = editor_test::read_text_file(scene_file(editor, "level_recovered"));
        CHECK(saved.find("Unsaved") != std::string::npos);
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("scene_autosave - a copy that can't be saved under a name changes no file and is still offered") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        const auto target = scene_file(editor, "level_recovered");
        std::string path(RECOVERED);
        bool changes = false;
        SUBCASE("a file has the name") {
            editor_test::write_file_with_folders(target, "mine");
        }
        SUBCASE("a .meta file has it") {
            editor_test::write_file_with_folders(meta_of(target), "mine");
        }
        SUBCASE("an asset whose file is missing has it") {
            leave_missing_scene(editor, RECOVERED, "level_recovered");
        }
        SUBCASE("the scene it was made from still has a file") {
            save_scene_as(editor, OTHER);
            path = LEVEL;
        }
        SUBCASE("the open scene has it, without a file yet") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Level"}, {"path", RECOVERED}}));
        }
        SUBCASE("the open scene has it in another letter case") {
            constexpr std::string_view SPELLED = "assets://scenes/Level_Recovered.scene.json";
            (void) editor.ok("scene.new", core::json::object({{"name", "Level"}, {"path", SPELLED}}));
        }
        SUBCASE("it is not a scene's name") {
            path = "assets://scenes/level_recovered.txt";
        }
        SUBCASE("another program changed the copy meanwhile") {
            changes = true;
        }
        scene_autosave &autosave = begin_session(editor);
        REQUIRE(autosave.offer() != nullptr);
        const auto copy = copies_in(editor.project_directory()).front();
        if (changes) {
            editor_test::write_file_with_folders(copy, editor_test::read_text_file(copy) + " ");
        }
        const auto content = editor_test::read_text_file(copy);
        const auto files = editor_test::project_file_snapshot(editor.project_directory());
        CHECK_FALSE(autosave.save_copy(editor.context(), path).has_value());
        CHECK(editor_test::project_file_snapshot(editor.project_directory()) == files);
        CHECK(autosave.offer() != nullptr);
        REQUIRE(copies_in(editor.project_directory()).size() == 1);
        CHECK(editor_test::read_text_file(copy) == content);
    }

    TEST_CASE("scene_autosave - a copy saved under the name of its deleted scene stays the same asset") {
        editor_test::headless_editor editor = {};
        leave_copy(editor, "Unsaved");
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto asset = database.find_by_path(LEVEL);
        REQUIRE(asset.has_value());
        save_scene_as(editor, OTHER);
        const auto file = scene_file(editor, "level");
        REQUIRE(std::filesystem::remove(file));
        SUBCASE("its .meta file is still there") {}
        SUBCASE("its .meta file is gone too") {
            REQUIRE(std::filesystem::remove(meta_of(file)));
        }
        std::string path(LEVEL);
        CONJURE_REQUIRE_OK(begin_session(editor).save_copy(editor.context(), path));
        CHECK(editor_test::read_text_file(file).find("Unsaved") != std::string::npos);
        CHECK(editor_test::read_text_file(meta_of(file)).find(asset->to_string()) != std::string::npos);
        CHECK(database.find_by_path(LEVEL) == asset);
        CHECK(editor.context().scene_path() == OTHER);
        CHECK(std::filesystem::is_empty(autosave_folder(editor.project_directory())));
    }

    TEST_CASE("scene_autosave - the free name for a recovered scene passes over every name in use") {
        editor_test::headless_editor editor = {};
        save_scene_as(editor, LEVEL);
        const auto take = [&editor](std::string_view name) {
            editor_test::write_file_with_folders(scene_file(editor, name), "mine");
        };
        std::string stem = "scenes/level_recovered";
        std::string_view expected = "scenes/level_recovered 2.scene.json";
        SUBCASE("nothing has it") {
            expected = "scenes/level_recovered.scene.json";
        }
        SUBCASE("a file has it") {
            take("level_recovered");
        }
        SUBCASE("a file has it in another letter case") {
            take("Level_Recovered");
        }
        SUBCASE("only a .meta file has it") {
            editor_test::write_file_with_folders(meta_of(scene_file(editor, "level_recovered")), "mine");
        }
        SUBCASE("an asset whose file is missing has it") {
            leave_missing_scene(editor, RECOVERED, "level_recovered");
        }
        SUBCASE("the next name is in use as well") {
            take("level_recovered");
            take("level_recovered 2");
            expected = "scenes/level_recovered 3.scene.json";
        }
        SUBCASE("the scene has a number already") {
            stem = "scenes/level_recovered 2";
            take("level_recovered 2");
            expected = "scenes/level_recovered 3.scene.json";
        }
        SUBCASE("its folder isn't there yet") {
            stem = "fresh/level_recovered";
            expected = "fresh/level_recovered.scene.json";
        }
        const auto name = duplicating::first_free_name(editor.context(), stem, ".scene.json");
        CONJURE_REQUIRE_OK(name);
        CHECK(name.value() == expected);
    }

    TEST_CASE("scene_autosave - the size of a copy is compared with what Save would write") {
        editor_test::headless_editor editor = {};
        const auto sprite = editor.create_entity("Sky");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"layer", 1}})}
        }));
        save_scene_as(editor, LEVEL);
        const auto file = scene_file(editor, "level");
        const auto text = editor_test::read_text_file(file);
        scene_autosave::recovery copy = {};
        copy.path = LEVEL;
        copy.size = text.size();
        const auto says = [&](std::string_view words) {
            const auto answer = scene_autosave::size_text(editor.context(), copy);
            CAPTURE(answer);
            CHECK(answer.find(words) != std::string::npos);
        };
        SUBCASE("larger") {
            copy.size += 310;
            says("310 bytes more");
        }
        SUBCASE("smaller") {
            copy.size -= 1;
            says("1 byte less");
        }
        SUBCASE("equal") {
            says("the same");
        }
        SUBCASE("the open scene has a change that its file doesn't have") {
            (void) editor.create_entity("Mine");
            says("the same");
        }
        SUBCASE("another program wrote the file with line breaks, and another scene is open") {
            (void) editor.create_entity("Mine");
            save_scene_as(editor, OTHER);
            const auto parsed = core::json::document::parse(text);
            CONJURE_REQUIRE_OK(parsed);
            std::string lines = {};
            for (const char letter : parsed.value().to_string(true)) {
                if (letter == '\n') {
                    lines += '\r';
                }
                lines += letter;
            }
            REQUIRE(lines.size() > text.size());
            editor_test::write_file_with_folders(file, lines);
            says("the same");
        }
        SUBCASE("the file is older than a field of a component") {
            constexpr std::string_view FIELD = R"(,"order":0)";
            auto older = text;
            const auto at = older.find(FIELD);
            REQUIRE(at != std::string::npos);
            older.erase(at, FIELD.size());
            editor_test::write_file_with_folders(file, older);
            // Save keeps what the file says about a component nobody changed, so it would write the file without
            // the field: the copy has it, open or closed.
            open_scene(editor, LEVEL);
            says("10 bytes more");
            (void) editor.ok("scene.close");
            says("10 bytes more");
        }
    }

    TEST_CASE("scene_autosave - a copy without a saved file has only its own size") {
        editor_test::headless_editor editor = {};
        scene_autosave::recovery copy = {};
        copy.size = 100;
        SUBCASE("the scene was never saved") {}
        SUBCASE("the scene's file is gone") {
            save_scene_as(editor, LEVEL);
            REQUIRE(std::filesystem::remove(scene_file(editor, "level")));
            copy.path = LEVEL;
        }
        CHECK(scene_autosave::size_text(editor.context(), copy) == "100 bytes");
    }
}
