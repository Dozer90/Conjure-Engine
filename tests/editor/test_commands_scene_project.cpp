#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"
#include "conjure/testing/uninspectable_file.h"

#include "editor_test_support.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/protocol/stdio_transport.h"

#include "conjure/assets/asset_pack.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_abi.h"
#include "conjure/scene/scene_manager.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/physics_world.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "editor/core/scene_view.h"

    #include "conjure/core/math.h"
    #include "conjure/core/math/transform.h"
    #include "conjure/core/uuid.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// scene.* and project.* (docs/design/04_editor.md 4.4).

using namespace conjure;
using namespace conjure::editor;

namespace {
    void check_occupied_link(
      editor_test::headless_editor &editor,
      const core::json::document &args,
      const std::filesystem::path &entry
    ) {
        const auto target = entry.parent_path() / "missing";
        std::error_code error = {};
        std::filesystem::create_directories(entry.parent_path(), error);
        REQUIRE_FALSE(error);
        std::filesystem::create_symlink(target.filename(), entry, error);
        const bool junction = CONJURE_PLATFORM_WINDOWS != 0 && error;
        if (junction) {
            // A Windows account without file symlink rights can still leave a dangling junction.
            REQUIRE(std::filesystem::create_directory(target, error));
            const auto failure = testing::link_folder(target, entry);
            REQUIRE_MESSAGE(failure.empty(), failure);
            REQUIRE(std::filesystem::remove(target, error));
        } else {
            REQUIRE_FALSE(error);
        }
        REQUIRE_FALSE(std::filesystem::exists(entry));
        const auto refusal = editor.send("project.create", args);
        CHECK_FALSE(refusal.ok);
        CHECK(refusal.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refusal.errorMessage.find(entry.filename().generic_string()) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(target));
        const auto kind = core::vfs::native_kind_of(entry);
        CONJURE_REQUIRE_OK(kind);
        CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
        if (junction) {
            REQUIRE(std::filesystem::create_directory(target, error));
            CHECK(std::filesystem::equivalent(entry, target, error));
        } else {
            CHECK(std::filesystem::read_symlink(entry, error) == target.filename());
        }
        CHECK_FALSE(error);
    }

    /// <summary>
    /// project.set_settings arguments that merge 'defaults' into rendering.defaults.
    /// </summary>
    core::json::document defaults_patch(core::json::document defaults) {
        return core::json::object({
          {"settings", core::json::object({{"rendering", core::json::object({{"defaults", std::move(defaults)}})}})},
        });
    }

    /// <summary>
    /// How many WARN lines 'logs' holds about a startup scene the editor does not know: what the Console shows for
    /// each STARTUP_SCENE_UNKNOWN event.
    /// </summary>
    usize unknown_startup_scene_lines(const testing::log_capture &logs) {
        const std::vector<std::string> lines = logs.messages(core::log_level::WARN);
        const auto names = [](const std::string &line) {
            return line.find("is no asset the editor knows") != std::string::npos;
        };
        return static_cast<usize>(std::count_if(lines.begin(), lines.end(), names));
    }

    /// <summary>
    /// project.set_settings arguments that set startup_scene ("" names none).
    /// </summary>
    core::json::document startup_scene_patch(std::string_view scene) {
        return core::json::object({{"settings", core::json::object({{"startup_scene", scene}})}});
    }

    /// <summary>
    /// project.set_settings arguments that set window.width: an edit outside rendering.defaults.
    /// </summary>
    core::json::document window_width_patch(u32 width) {
        return core::json::object({
          {"settings", core::json::object({{"window", core::json::object({{"width", width}})}})},
        });
    }

    /// <summary>
    /// project.set_settings arguments that merge one member of a section of project.json, 'value' as JSON text.
    /// </summary>
    core::json::document member_patch(std::string_view section, std::string_view key, std::string_view value) {
        const core::result<core::json::document> parsed = core::json::document::parse(value);
        REQUIRE_MESSAGE(parsed.has_value(), value);
        core::json::document member = core::json::document::object();
        member.set(key, parsed.value());
        return core::json::object({{"settings", core::json::object({{section, member}})}});
    }

    /// <summary>
    /// project.set_settings arguments in the legacy spelling: rendering.anti_aliasing.msaa, which project::parse
    /// moves into rendering.defaults.anti_aliasing.msaa_sample_count unless the resulting document holds
    /// rendering.defaults.anti_aliasing, and then project.set_settings refuses it.
    /// </summary>
    core::json::document legacy_anti_aliasing_patch(u32 samples) {
        return core::json::object({
          {"settings",
           core::json::object({
             {"rendering", core::json::object({{"anti_aliasing", core::json::object({{"msaa", samples}})}})},
           })},
        });
    }

    // The WARN project::parse logs when a legacy rendering.anti_aliasing meets a rendering.defaults.anti_aliasing.
    constexpr std::string_view LEGACY_DROPPED_WARN =
      "rendering.anti_aliasing is ignored because rendering.defaults.anti_aliasing is set";

    constexpr std::string_view ENGINE_FONT = "engine://fonts/inter/inter.font.json";

    /// <summary>
    /// Options of a headless editor over a copy of the HUD fixture tests/assets/projects/ui_hud (its project.json and
    /// its assets) whose project.json names 'defaultFont' as ui.default_font in place of the fixture's engine font.
    /// </summary>
    editor_test::headless_editor_options hud_fixture_options(std::string_view defaultFont) {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.beforeStart = [font = std::string(defaultFont)](const std::filesystem::path &project) {
            const std::filesystem::path fixture = testing::repo_asset("projects/ui_hud");
            std::error_code copyError = {};
            std::filesystem::copy(
              fixture / "assets",
              project / "assets",
              std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing,
              copyError
            );
            REQUIRE_MESSAGE(!copyError, "copying the ui_hud assets failed: " << copyError.message());
            std::string text = editor_test::read_text_file(fixture / "ui_hud.cnjr");
            const std::string fixtureFont = std::format(R"("default_font": "{}")", ENGINE_FONT);
            const usize at = text.find(fixtureFont);
            REQUIRE(at != std::string::npos);
            text.replace(at, fixtureFont.size(), std::format(R"("default_font": "{}")", font));
            std::ofstream stream(project / "project.cnjr", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << text;
        };
        return options;
    }

    /// <summary>
    /// project.export arguments for a pack and project files only into 'directory', with no managed code.
    /// </summary>
    core::json::document plain_export_args(const std::filesystem::path &directory) {
        return core::json::object({
          {"directory", directory.generic_string()},
          {"copyRuntime", false},
          {"publishManaged", false},
        });
    }

    /// <summary>
    /// The steps the progress events of project.export told this client so far.
    /// </summary>
    std::vector<std::string> told_steps(const editor_test::parked_client &client) {
        std::vector<std::string> steps = {};
        for (const protocol_event &event : client.events()) {
            if (event.name == to_string(editor_event::PROGRESS)) {
                steps.emplace_back(event.data.root()["message"].as_string(""));
            }
        }
        return steps;
    }

    /// <summary>
    /// told_steps() without the progress of anything else.
    /// </summary>
    std::vector<std::string> export_steps(const editor_test::parked_client &client) {
        std::vector<std::string> steps = {};
        for (const protocol_event &event : client.events()) {
            if (event.name == to_string(editor_event::PROGRESS) &&
                event.data.root()["operation"].as_string("") == "project.export") {
                steps.emplace_back(event.data.root()["message"].as_string(""));
            }
        }
        return steps;
    }

    /// <summary>
    /// Pumps the editor, frame by frame, until the client's export has been told to work on 'step'.
    /// </summary>
    void pump_to_step(
      editor_test::headless_editor &editor,
      const editor_test::parked_client &client,
      std::string_view step
    ) {
        for (u32 frame = 0; frame < 20 && !client.reply().has_value(); ++frame) {
            const std::vector<std::string> steps = told_steps(client);
            if (!steps.empty() && steps.back() == step) {
                return;
            }
            editor.pump(1);
        }
        FAIL("the export never came to " << step);
    }

    /// <summary>
    /// project.set_settings arguments that set ui.default_font.
    /// </summary>
    core::json::document default_font_patch(std::string_view font) {
        return core::json::object({
          {"settings", core::json::object({{"ui", core::json::object({{"default_font", font}})}})},
        });
    }

    /// <summary>
    /// True when the pack an export wrote into 'directory' holds the asset 'path'.
    /// </summary>
    bool exported_pack_holds(const std::filesystem::path &directory, std::string_view path) {
        core::vfs::native_file_system files(directory / "cooked", true);
        assets::pack_reader pack = {};
        CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
        return pack.find_by_name(path) != nullptr;
    }

    /// <summary>
    /// The ui settings of the project.json an export wrote into 'directory'.
    /// </summary>
    engine::ui_project_settings exported_ui_settings(const std::filesystem::path &directory) {
        core::result<engine::project> exported = engine::project::load(directory);
        CONJURE_REQUIRE_OK(exported);
        return exported.value().description().ui;
    }
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

using editor_test::live_render_defaults;
using editor_test::rendering_on_disk;

namespace {
    // A project.json whose rendering.defaults the editor loads leniently: the SSAO radius is above its range (10 m),
    // so the editor's startup logs an ERR and keeps the engine default for that leaf.
    constexpr std::string_view LENIENT_DEFAULTS = R"("rendering": {"defaults": {"ssao": {"radius": 99}}})";

    // A project.json with two lenient-load problems: the SSAO radius above its range (10 m) and a shadow distance
    // below its range (1 m). Each fix is taken on its own while the other problem stays (owner Q5 B).
    constexpr std::string_view TWO_PROBLEM_DEFAULTS =
      R"("rendering": {"defaults": {"ssao": {"radius": 99}, "shadows": {"distance": 0}}})";

    /// <summary>
    /// The revision of the live project defaults: it bumps on every push.
    /// </summary>
    u64 defaults_revision(editor_test::headless_editor &editor) {
        const renderer::render_defaults *defaults = editor.context().engine_context().renderDefaults;
        REQUIRE(defaults != nullptr);
        return defaults->revision();
    }

    // A rendering.defaults leaf with a value outside its range; project.set_settings names it as
    // rendering/defaults/<group>/<key>.
    struct bad_default {
        std::string_view group = {};
        std::string_view key = {};
        f64 value = 0.0;
    };

    /// <summary>
    /// project.set_settings arguments that merge one leaf, rendering.defaults.&lt;group&gt;.&lt;key&gt; = 'value'.
    /// </summary>
    core::json::document leaf_patch(std::string_view group, std::string_view key, f64 value) {
        return defaults_patch(core::json::object({{group, core::json::object({{key, value}})}}));
    }

    /// <summary>
    /// Sends project.set_settings with 'args' and checks that it is INVALID_ARGS with the message "&lt;path&gt;:
    /// &lt;reason&gt;" for 'path', and that project.json, the editor's copy, the live defaults and the history are
    /// as they were.
    /// </summary>
    void check_refused(editor_test::headless_editor &editor, core::json::document args, std::string_view path) {
        CAPTURE(path);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string fileBefore = editor_test::read_text_file(file);
        const core::json::document copyBefore = editor.context().project()->to_json();
        const renderer::render_settings liveBefore = live_render_defaults(editor);
        const u64 revisionBefore = defaults_revision(editor);
        const usize undoBefore = editor.context().undo().size();
        const protocol_response response = editor.send("project.set_settings", std::move(args));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          response.errorMessage.find(std::format("{}: ", path)) != std::string::npos,
          response.errorMessage
        );
        CHECK(editor_test::read_text_file(file) == fileBefore);
        CHECK(editor.context().project()->to_json() == copyBefore);
        CHECK(live_render_defaults(editor) == liveBefore);
        CHECK(defaults_revision(editor) == revisionBefore);
        CHECK(editor.context().undo().size() == undoBefore);
    }

    /// <summary>
    /// The "rendering.defaults" member of the project.json on disk, as the file holds it.
    /// </summary>
    core::json::document defaults_on_disk(editor_test::headless_editor &editor) {
        return core::json::document::from_value(rendering_on_disk(editor).root()["defaults"]);
    }

    /// <summary>
    /// project.set_settings arguments that replace the whole project.json with the editor's copy whose
    /// rendering.defaults is 'defaults': the shape of the inverse an undo sends.
    /// </summary>
    core::json::document replace_defaults(editor_test::headless_editor &editor, core::json::document defaults) {
        core::json::document whole = editor.context().project()->to_json();
        whole.set("rendering", core::json::object({{"defaults", std::move(defaults)}}));
        return core::json::object({{"settings", std::move(whole)}, {"replace", true}});
    }

    /// <summary>
    /// The renderer of an offscreen editor.
    /// </summary>
    renderer::renderer &renderer_of(editor_test::headless_editor &editor) {
        renderer::renderer *instance = editor.context().renderer();
        REQUIRE(instance != nullptr);
        return *instance;
    }
}

#endif

TEST_SUITE("editor/commands_scene_project") {

    TEST_CASE("scene.save - the first saved asset becomes startup once without an Undo step") {
        const testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        const editor_test::info_log_scope infoLogging = {};
        (void) editor.create_entity("Mine");
        const auto steps = editor.context().undo().size();
        const auto file = editor.project_directory() / "project.cnjr";
        const auto before = editor_test::read_text_file(file);
        std::string relative = "scenes/test.scene.json";
        SUBCASE("Save") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("Save As with the normalised spelling") {
            relative = "scenes/nested/first.scene.json";
            (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes\\nested//./first"}}));
        }
        SUBCASE("a project path inside the asset directory") {
            relative = "scenes/inside.scene.json";
            (void) editor.ok("scene.save_as", core::json::object({{"path", "project://assets/scenes/inside"}}));
        }
        SUBCASE("a project path outside the asset directory") {
            (void) editor.ok("scene.save_as", core::json::object({{"path", "project://outside"}}));
            CHECK(editor_test::read_text_file(file) == before);
            CHECK(editor.context().project()->description().startupScene.empty());
            (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/test"}}));
        }
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().project()->description().startupScene.generic_string() == relative);
        const auto loaded = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().description().startupScene.generic_string() == relative);
        const auto first = editor_test::read_text_file(file);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/later"}}));
        CHECK(editor_test::read_text_file(file) == first);
        CHECK(editor.context().project()->description().startupScene.generic_string() == relative);
        const auto lines = logs.messages(core::log_level::INFO);
        const auto announces = [&](const std::string &line) {
            return line.find("startup scene") != std::string::npos && line.find(relative) != std::string::npos;
        };
        CHECK(std::count_if(lines.begin(), lines.end(), announces) == 1);
        CHECK(editor.context().undo().size() == steps);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor_test::read_text_file(file) == first);
    }

    TEST_CASE("scene.save - a failed scene write or an existing startup path leaves project.json alone") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("New");
        const auto file = editor.project_directory() / "project.cnjr";
        SUBCASE("failed scene") {
            const auto before = editor_test::read_text_file(file);
            editor_test::write_file_with_folders(editor.project_directory() / "assets/blocked", "mine");
            const auto result = editor.send("scene.save_as", core::json::object({{"path", "blocked/new"}}));
            CHECK_FALSE(result.ok);
            CHECK(editor.context().scene_dirty());
            CHECK(editor.context().project()->description().startupScene.empty());
            CHECK(editor_test::read_text_file(file) == before);
        }
        SUBCASE("selected startup") {
            (void) editor.ok("project.set_settings", startup_scene_patch("scenes/other.scene.json"));
            const auto before = editor_test::read_text_file(file);
            (void) editor.ok("scene.save");
            CHECK(editor.context().project()->description().startupScene == "scenes/other.scene.json");
            CHECK(editor_test::read_text_file(file) == before);
        }
    }

    TEST_CASE("scene.save_as - a project write failure warns once, keeps the save and retries on Save") {
        const testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        const auto steps = editor.context().undo().size();
        const auto root = editor.project_directory();
        const auto file = root / "project.cnjr";
        const auto original = root / "held.json";
        // Refuse atomic replacement on every backend, including accounts that can bypass permissions.
        std::error_code error = {};
        std::filesystem::rename(file, original, error);
        REQUIRE_FALSE(error);
        REQUIRE(std::filesystem::create_directory(file, error));
        const auto result = editor.ok("scene.save_as", core::json::object({{"path", "scenes/first"}}));
        CHECK(result.root()["path"].as_string() == "assets://scenes/first.scene.json");
        CHECK(editor.context().scene_path() == result.root()["path"].as_string());
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().project()->description().startupScene.empty());
        const auto scene = root / "assets/scenes/first.scene.json";
        REQUIRE(std::filesystem::is_regular_file(scene));
        CHECK(editor_test::read_text_file(scene).find("Saved") != std::string::npos);
        const auto lines = logs.messages(core::log_level::WARN);
        const auto names = [](const std::string &line) {
            return line.find("project.cnjr") != std::string::npos && line.find("startup_scene") != std::string::npos;
        };
        CHECK(std::count_if(lines.begin(), lines.end(), names) == 1);
        REQUIRE(std::filesystem::remove(file, error));
        std::filesystem::rename(original, file, error);
        REQUIRE_FALSE(error);
        (void) editor.ok("scene.save");
        const auto loaded = engine::project::load(root);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().description().startupScene == "scenes/first.scene.json");
        CHECK(editor.context().project()->description().startupScene == "scenes/first.scene.json");
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("scene.save - the first startup scene keeps what was changed in project.json outside Conjure") {
        const testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Saved");
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor_test::read_text_file(file);
        auto outside = core::json::document::parse(original);
        CONJURE_REQUIRE_OK(outside);
        const auto warned = [&logs] {
            const auto lines = logs.messages(core::log_level::WARN);
            return std::ranges::count_if(lines, [](const std::string &line) {
                return line.find("startup_scene") != std::string::npos;
            });
        };
        const auto scene = editor.project_directory() / "assets/scenes/first.scene.json";
        const auto save = [&editor] {
            (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/first"}}));
        };
        SUBCASE("another setting and a key Conjure doesn't know") {
            outside.value().set("name", "Renamed outside");
            outside.value().set("studio_note", "mine");
            editor_test::write_file_with_folders(file, outside.value().to_string(true));
            save();
            CHECK(warned() == 0);
            const auto saved = core::json::document::parse(editor_test::read_text_file(file));
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved.value().root()["startup_scene"].as_string() == "scenes/first.scene.json");
            CHECK(saved.value().root()["name"].as_string() == "Renamed outside");
            CHECK(editor_test::read_text_file(file).find("mine") != std::string::npos);
            CHECK(editor.context().project()->description().name == "Renamed outside");
            CHECK(editor.context().project()->description().startupScene == "scenes/first.scene.json");
        }
        SUBCASE("another startup scene") {
            outside.value().set("startup_scene", "scenes/theirs.scene.json");
            const auto theirs = outside.value().to_string(true);
            editor_test::write_file_with_folders(file, theirs);
            save();
            CHECK(warned() == 1);
            CHECK(editor_test::read_text_file(file) == theirs);
            CHECK(editor.context().project()->description().startupScene.empty());
        }
        SUBCASE("a file that is no JSON, and mended later") {
            editor_test::write_file_with_folders(file, "{ \"name\": ");
            save();
            CHECK(warned() == 1);
            CHECK(editor_test::read_text_file(file) == "{ \"name\": ");
            editor_test::write_file_with_folders(file, original);
            (void) editor.ok("scene.save");
            CHECK(editor.context().project()->description().startupScene == "scenes/first.scene.json");
        }
        CHECK(std::filesystem::is_regular_file(scene));
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("scene.new / save / open - round trip through the project's assets") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        const std::string child = editor.create_entity("Child", "Kept");
        (void) editor.ok("component.add", core::json::object({{"entity", child}, {"type", "sprite"}}));
        const u64 hash = editor.world_hash();
        const core::json::document saved = editor.ok("scene.save");
        CHECK(saved.root()["path"].as_string() == "assets://scenes/test.scene.json");
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "scenes" / "test.scene.json"));
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("scene.new", core::json::object({{"name", "empty"}}));
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().undo().size() == 0);
        editor.clear_events();
        const core::json::document opened = editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(opened.root()["entityCount"].as_i64() == 2);
        CHECK(editor.saw_event("scene.loaded"));
        CHECK(editor.world_hash() == hash);
        CHECK(editor.context().scene_path() == "assets://scenes/test.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept/Child"}}));
        CHECK(editor.fail(
          "scene.open",
          core::json::object({{"path", "scenes/missing"}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        const core::json::document scenes = editor.ok("project.list_scenes");
        CHECK(scenes.root()["count"].as_i64() == 1);
        CHECK(scenes.root()["scenes"][0].as_string() == "assets://scenes/test.scene.json");
    }

    TEST_CASE("regression - F756 project.list_scenes leaves out a scene the editor rescued into .conjure") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/kept"}}));
        const std::filesystem::path assets = editor.project_directory() / "assets";
        const std::filesystem::path rescued = assets / ".conjure" / "recovered" / "old.scene.json";
        std::filesystem::create_directories(rescued.parent_path());
        std::filesystem::copy_file(assets / "scenes" / "kept.scene.json", rescued);
        const core::json::document scenes = editor.ok("project.list_scenes");
        REQUIRE(scenes.root()["count"].as_i64() == 1);
        CHECK(scenes.root()["scenes"][0].as_string() == "assets://scenes/kept.scene.json");
    }

    TEST_CASE("scene.open - a malformed scene file answers IO_ERROR and keeps the open scene") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::filesystem::path broken = editor.project_directory() / "assets" / "scenes" / "broken.scene.json";
        {
            std::ofstream output(broken, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << "{ not a scene";
        }
        const std::string pathBefore = editor.context().scene_path();
        const u64 entitiesBefore = editor.scene().world().entity_count();
        editor.log().allow_errors();
        const protocol_response response = editor.send("scene.open", core::json::object({{"path", "scenes/broken"}}));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("broken") != std::string::npos);
        CHECK(editor.context().scene_path() == pathBefore);
        CHECK(editor.scene().world().entity_count() == entitiesBefore);
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
    }

    TEST_CASE("scene.save_as / close - a new path, the dirty guard and discard") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("x");
        const core::json::document savedAs = editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        CHECK(savedAs.root()["path"].as_string() == "assets://scenes/other.scene.json");
        CHECK(editor.context().scene_path() == "assets://scenes/other.scene.json");
        (void) editor.create_entity("dirty");
        CHECK(editor.fail("scene.close") == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().has_scene());
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CHECK_FALSE(editor.context().has_scene());
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.fail("scene.save") == protocol_error_code::SCENE_NOT_OPEN);
    }

    TEST_CASE("regression - code sweep F103 scene.new, scene.open and project.open refuse unsaved changes unless "
      "discard is true") {
        // They replaced a scene with unsaved changes without a word; only scene.close asked for discard.
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        (void) editor.create_entity("Unsaved");
        REQUIRE(editor.context().scene_dirty());
        const std::string path = editor.context().scene_path();
        const usize entries = editor.context().undo().size();

        const std::array<std::pair<std::string_view, core::json::document>, 3> requests = {{
            {"scene.new", core::json::object({{"name", "fresh"}})},
            {"scene.open", core::json::object({{"path", "scenes/test"}})},
            {"project.open", core::json::object({{"path", other.generic_string()}})},
        }};
        for (const auto &[command, args] : requests) {
            CAPTURE(command);
            core::json::document refusedArgs = core::json::document::from_value(args.root());
            const protocol_response refused = editor.send(command, std::move(refusedArgs));
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage == "the scene has unsaved changes: save it or pass discard: true");
            core::json::document keptArgs = core::json::document::from_value(args.root());
            keptArgs.set("discard", false);
            CHECK(editor.fail(command, std::move(keptArgs)) == protocol_error_code::INVALID_ARGS);
            // Nothing changed: the same scene, its change and its history, and no restart waiting.
            CHECK(editor.context().scene_dirty());
            CHECK(editor.context().scene_path() == path);
            (void) editor.ok("entity.get", core::json::object({{"entity", "Unsaved"}}));
            CHECK(editor.context().undo().size() == entries);
            CHECK_FALSE(editor.application().has_pending_project_open());
        }

        // A request that cannot succeed anyway answers its own error first.
        CHECK(editor.fail(
          "scene.open",
          core::json::object({{"path", "scenes/absent"}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", (other / "nowhere").generic_string()}})
        ) == protocol_error_code::PATH_NOT_FOUND);

        // discard: true drops the change.
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}, {"discard", true}}));
        CHECK(editor.context().scene_path() == "assets://scenes/test.scene.json");
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.create_entity("Unsaved again");
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}, {"discard", true}}));
        CHECK(editor.scene().world().entity_count() == 0);
        (void) editor.create_entity("Unsaved in the new scene");
        CHECK(editor.ok(
          "project.open",
          core::json::object({{"path", other.generic_string()}, {"discard", true}})
        ).root()["pending"].as_bool());
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Second");
    }

    TEST_CASE("regression - code sweep F103 a scene with no unsaved changes is replaced without discard, a fresh "
      "untitled one included") {
        // build_grid_sweeper.json and every command file that starts with scene.new on a fresh editor rely on it.
        {
            // One editor at a time: a process holds one window.
            editor_test::headless_editor_options options = {};
            options.withScene = false;
            editor_test::headless_editor bare(options);
            CHECK_FALSE(bare.context().has_scene());
            (void) bare.ok("scene.new", core::json::object({{"name", "first"}}));
            CHECK_FALSE(bare.context().scene_dirty());
            // The untitled scene scene.new made, untouched, is clean too.
            (void) bare.ok("scene.new", core::json::object({{"name", "second"}}));
            CHECK(bare.ok("scene.info").root()["name"].as_string() == "second");
        }
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().has_scene());
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/saved"}}));
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/saved"}}));
        CHECK(editor.scene().world().entity_count() == 1);
        (void) editor.ok("scene.close");
        CHECK_FALSE(editor.context().has_scene());
        (void) editor.ok("scene.new", core::json::object({{"name", "after close"}}));
    }

    TEST_CASE("regression - code sweep F103 editor.quit refuses unsaved changes unless saveChanges or discard is "
      "true") {
        // editor.quit dropped unsaved changes without a word, and with saveChanges on a scene without a file it
        // skipped the save and quit all the same.
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        REQUIRE(editor.context().scene_dirty());
        const protocol_response refused = editor.send("editor.quit", core::json::object({{"exitCode", 4}}));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage.find("unsaved changes") != std::string::npos);
        CHECK(refused.errorMessage.find("discard: true") != std::string::npos);
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK(editor.context().scene_dirty());

        SUBCASE("saveChanges on a scene without a file is refused and the editor keeps running") {
            (void) editor.ok("scene.new", core::json::object({{"name", "untitled"}, {"discard", true}}));
            (void) editor.create_entity("Nowhere to go");
            REQUIRE(editor.context().scene_path().empty());
            const protocol_response noFile = editor.send(
              "editor.quit",
              core::json::object({{"saveChanges", true}, {"discard", true}})
            );
            CHECK_FALSE(noFile.ok);
            CHECK(noFile.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(noFile.errorMessage.find("scene.save_as") != std::string::npos);
            CHECK_FALSE(editor.application().is_quit_requested());
            CHECK(editor.context().scene_dirty());
            // Without saveChanges, discard drops the change and quits.
            (void) editor.ok("editor.quit", core::json::object({{"discard", true}}));
            CHECK(editor.application().is_quit_requested());
        }
        SUBCASE("discard drops the change and quits with the exit code") {
            CHECK(editor.ok(
              "editor.quit",
              core::json::object({{"exitCode", 4}, {"discard", true}})
            ).root()["exitCode"].as_i64() == 4);
            CHECK(editor.application().is_quit_requested());
            CHECK(editor.application().exit_code() == 4);
            // Nothing was written: the scene had no file, and has none.
            CHECK_FALSE(std::filesystem::exists(editor_test::test_scene_file(editor)));
        }
        SUBCASE("saveChanges saves the change and quits") {
            (void) editor.ok("editor.quit", core::json::object({{"saveChanges", true}}));
            CHECK(editor.application().is_quit_requested());
            CHECK(editor_test::read_text_file(editor_test::test_scene_file(editor)).find("Unsaved") !=
              std::string::npos);
        }
    }

    TEST_CASE("scene.info - name, path, entity count and dirty flag") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("a");
        const core::json::document info = editor.ok("scene.info");
        CHECK(info.root()["name"].as_string() == "test_scene");
        CHECK(info.root()["path"].as_string() == "assets://scenes/test.scene.json");
        CHECK(info.root()["entityCount"].as_i64() == 1);
        CHECK(info.root()["dirty"].as_bool());
    }

    TEST_CASE("scene.info - Play reports the active scene separately from the editing file") {
        editor_test::headless_editor editor = {};
        const std::string editPath = "assets://scenes/test.scene.json";
        const std::string gamePath = "assets://scenes/dawn.scene.json";
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "Dawn"}, {"path", gamePath}}));
        (void) editor.create_entity("Horizon");
        (void) editor.ok("scene.save");
        const auto asset = editor.ok("asset.info", core::json::object({{"asset", gamePath}}));
        const auto id = core::uuid::parse(asset.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        (void) editor.ok("scene.open", core::json::object({{"path", editPath}}));
        CHECK_FALSE(editor.ok("scene.info").root().contains("playing"));

        const auto check = [&](std::string_view path, std::string_view name) {
            const auto info = editor.ok("scene.info");
            CHECK(info.root()["path"].as_string() == editPath);
            const auto playing = info.root()["playing"];
            REQUIRE(playing.is_object());
            REQUIRE(playing["path"].is_string());
            REQUIRE(playing["name"].is_string());
            CHECK(playing["path"].as_string() == path);
            CHECK(playing["name"].as_string() == name);
        };
        (void) editor.ok("play.start");
        check(editPath, "test_scene");
        auto &manager = editor.context().scene_manager();
        SUBCASE("a script replaces the scene by asset id") {
            CONJURE_REQUIRE_OK(manager.load(*id, scene::load_mode::REPLACE));
            check(gamePath, "Dawn");
        }
        SUBCASE("while paused the oldest remaining scene wins") {
            (void) editor.ok("play.pause");
            const auto opened = manager.loaded_scenes();
            REQUIRE(opened.size() == 1);
            const auto added = manager.load_file(editor.context().filesystem(), gamePath, scene::load_mode::ADDITIVE);
            CONJURE_REQUIRE_OK(added);
            check(editPath, "test_scene");
            CONJURE_REQUIRE_OK(manager.unload(opened.front().id));
            check(gamePath, "Dawn");
            CONJURE_REQUIRE_OK(manager.unload(added.value()));
            check("", "");
        }
        (void) editor.ok("play.stop");
        const auto restored = editor.ok("scene.info");
        CHECK_FALSE(restored.root().contains("playing"));
        CHECK(restored.root()["path"].as_string() == editPath);
        CHECK(restored.root()["name"].as_string() == "test_scene");
    }

    TEST_CASE("scene.info - the command explains which path belongs to Play") {
        editor_test::headless_editor editor = {};
        const auto schema = editor.ok("editor.schema", core::json::object({{"command", "scene.info"}}));
        const auto summary = schema.root()["summary"].as_string();
        CHECK(summary.find("path") != std::string_view::npos);
        CHECK(summary.find("editing") != std::string_view::npos);
        CHECK(summary.find("playing") != std::string_view::npos);
        CHECK(summary.find("active") != std::string_view::npos);
        const auto fields = schema.root()["result"]["properties"]["playing"]["properties"];
        CHECK(fields["path"]["type"].as_string() == "string");
        CHECK(fields["name"]["type"].as_string() == "string");
    }

    TEST_CASE("scene.query - with, without, fields, limit and offset in hierarchy order") {
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("A");
        const std::string b = editor.create_entity("B");
        const std::string c = editor.create_entity("C", a);
        (void) editor.ok("component.add", core::json::object({{"entity", a}, {"type", "sprite"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", c}, {"type", "sprite"}}));
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", c}, {"position", core::json::array({1.0f, 2.0f, 3.0f})}})
        );
        const core::json::document sprites = editor.ok(
          "scene.query",
          core::json::object({{"with", core::json::array({"sprite"})}})
        );
        REQUIRE(sprites.root()["rows"].size() == 2);
        CHECK(sprites.root()["rows"][0]["guid"].as_string() == a);
        CHECK(sprites.root()["rows"][1]["guid"].as_string() == c);
        CHECK(sprites.root()["rows"][1]["path"].as_string() == "A/C");
        const core::json::document without = editor.ok(
          "scene.query",
          core::json::object({{"without", core::json::array({"sprite"})}})
        );
        REQUIRE(without.root()["rows"].size() == 1);
        CHECK(without.root()["rows"][0]["guid"].as_string() == b);
        const core::json::document fields = editor.ok(
          "scene.query",
          core::json::object({
            {"with", core::json::array({"sprite"})},
            {"fields", core::json::array({"transform.position"})},
            {"limit", 1},
            {"offset", 1},
          })
        );
        REQUIRE(fields.root()["rows"].size() == 1);
        CHECK(fields.root()["rows"][0]["guid"].as_string() == c);
        CHECK(fields.root()["rows"][0]["fields"]["transform.position"][2].as_f32() == doctest::Approx(3.0f));
        CHECK(fields.root()["total"].as_i64() == 2);
        CHECK(editor.fail(
          "scene.query",
          core::json::object({{"with", core::json::array({"nope"})}})
        ) == protocol_error_code::TYPE_NOT_FOUND);
    }

    TEST_CASE("scene.get_hierarchy - respects the depth limit and an explicit root") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        (void) editor.create_entity("Grandchild", child);
        const core::json::document whole = editor.ok("scene.get_hierarchy");
        REQUIRE(whole.root()["roots"].size() == 1);
        CHECK(whole.root()["roots"][0]["name"].as_string() == "Root");
        CHECK(whole.root()["roots"][0]["children"][0]["children"][0]["name"].as_string() == "Grandchild");
        const core::json::document shallow = editor.ok("scene.get_hierarchy", core::json::object({{"depth", 1}}));
        CHECK(shallow.root()["roots"][0]["children"][0]["children"].size() == 0);
        const core::json::document fromChild = editor.ok("scene.get_hierarchy", core::json::object({{"root", child}}));
        REQUIRE(fromChild.root()["roots"].size() == 1);
        CHECK(fromChild.root()["roots"][0]["guid"].as_string() == child);
    }

    TEST_CASE("scene.set_settings - gravity keeps legacy keys and rejects malformed overrides before history") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view key = "conjure.physics.gravity";
        const auto valid = core::json::object({
          {key, core::json::array({600, 800, 0})}, {"gravity", -3}, {"sky", "blue"}
        });
        (void) editor.ok("scene.set_settings", core::json::object({{"settings", valid}}));
        const usize steps = editor.context().undo().size();
        for (const auto invalid : {"0", "[1,2]", "[1,2,3,4]", "[0,false,0]", "[0,1001,0]", "[600,801,0]"}) {
            CAPTURE(invalid);
            const auto number = core::json::document::parse(invalid);
            CONJURE_REQUIRE_OK(number);
            const auto settings = core::json::object({{key, number.value()}});
            CHECK(editor.fail("scene.set_settings", core::json::object({{"settings", settings}}))
              == protocol_error_code::INVALID_ARGS);
            CHECK(editor.context().scene().settings() == valid);
            CHECK(editor.context().undo().size() == steps);
        }
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "Fresh"}}));
        CHECK_FALSE(editor.context().scene().settings().root().contains(key));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}}));
        const auto saved = editor.context().scene().settings().root();
        CHECK(saved[key][1].as_f32() == 800.0f);
        CHECK(saved["gravity"].as_i64() == -3);
        CHECK(saved["sky"].as_string() == "blue");
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("scene.set_settings - clearing gravity follows the live project through Undo and Play") {
        editor_test::headless_editor editor = {};
        auto *world = editor.context().physics();
        REQUIRE(world != nullptr);
        const auto push = [&]() {
            world->push_transforms(1.0f / 60.0f);
            return world->gravity().y;
        };
        constexpr std::string_view key = "conjure.physics.gravity";
        const auto settings = core::json::object({{key, core::json::array({0, -2, 0})}});
        (void) editor.ok("scene.set_settings", core::json::object({{"settings", settings}}));
        (void) editor.ok("scene.save");
        (void) editor.ok("project.set_settings", member_patch("physics", "gravity", "[0,-7,0]"));
        CHECK(push() == -2.0f);
        const auto reset = core::json::object({{key, nullptr}});
        (void) editor.ok("scene.set_settings", core::json::object({{"settings", reset}}));
        CHECK(push() == -7.0f);
        CONJURE_REQUIRE_OK(editor.context().scene_manager().load_file(
          editor.context().filesystem(), editor_test::TEST_SCENE, scene::load_mode::ADDITIVE
        ));
        CHECK(push() == -7.0f);
        (void) editor.ok("history.undo");
        CHECK(push() == -2.0f);
        (void) editor.ok("history.redo");
        CHECK(push() == -7.0f);

        CONJURE_REQUIRE_OK(world->set_gravity(math::vec3(0, -8, 0)));
        CHECK(push() == -8.0f);
        (void) editor.ok("play.start");
        CHECK(push() == -7.0f);
        CONJURE_REQUIRE_OK(world->set_gravity(math::vec3(0, -4, 0)));
        const auto extra = core::json::object({{"sky", "storm"}});
        (void) editor.ok("scene.set_settings", core::json::object({{"settings", extra}}));
        CHECK(push() == -4.0f);
        (void) editor.ok("scene.set_settings", core::json::object({{"settings", settings}}));
        CHECK(push() == -2.0f);
        (void) editor.ok("play.stop");
        CHECK(push() == -7.0f);
        CHECK_FALSE(editor.context().scene().settings().root().contains(key));
    }
#endif

    TEST_CASE("scene.set_settings - merges, replaces and undoes") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "scene.set_settings",
          core::json::object({{"settings", core::json::object({{"gravity", -9.8}, {"sky", "blue"}})}})
        );
        (void) editor.ok(
          "scene.set_settings",
          core::json::object({{"settings", core::json::object({{"sky", "red"}})}})
        );
        core::json::document info = editor.ok("scene.info");
        CHECK(info.root()["settings"]["sky"].as_string() == "red");
        CHECK(info.root()["settings"]["gravity"].as_f64() == doctest::Approx(-9.8));
        (void) editor.ok("history.undo");
        CHECK(editor.ok("scene.info").root()["settings"]["sky"].as_string() == "blue");
        (void) editor.ok(
          "scene.set_settings",
          core::json::object({{"settings", core::json::object({{"only", 1}})}, {"replace", true}})
        );
        info = editor.ok("scene.info");
        CHECK_FALSE(info.root()["settings"].contains("gravity"));
        CHECK(info.root()["settings"]["only"].as_i64() == 1);
        CHECK(editor.fail(
          "scene.set_settings",
          core::json::object({{"settings", 5}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("project.create - a project.json file or dangling link is occupied with or without a scene") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        bool link = false;
        SUBCASE("file") {}
        SUBCASE("link") {
            link = true;
        }
        for (const std::string_view choice : {"", "empty", "simple"}) {
            CAPTURE(choice);
            const auto project = parent.path() / (choice.empty() ? "bare" : std::string(choice));
            const auto file = project / "project.json";
            auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}});
            if (!choice.empty()) {
                args.set("scene", choice);
            }
            if (link) {
                check_occupied_link(editor, args, file);
            } else {
                editor_test::write_file_with_folders(file, "mine");
                const auto refusal = editor.send("project.create", args);
                CHECK_FALSE(refusal.ok);
                CHECK(refusal.errorCode == protocol_error_code::INVALID_ARGS);
                CHECK(refusal.errorMessage.find("already holds a project.json") != std::string::npos);
                CHECK(editor_test::read_text_file(file) == "mine");
            }
            CHECK_FALSE(std::filesystem::exists(project / "assets"));
            CHECK_FALSE(editor.application().has_pending_project_open());
        }
    }

    TEST_CASE("project.create - a dangling .cnjr blocks creation and discovery without affecting an explicit file") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto root = parent.path() / "folder";
        const auto file = root / "Existing.CNJR";
        const auto args = core::json::object({{"path", root.generic_string()}, {"name", "Other"}});
        check_occupied_link(editor, args, file);
        CHECK_FALSE(std::filesystem::exists(root / "assets"));
        editor_test::write_file_with_folders(root / "Good.cnjr", R"({"name":"Good"})");
        const auto result = engine::project::load(root);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.get_error().message().find("Existing.CNJR") != std::string::npos);
        CONJURE_REQUIRE_OK(engine::project::load(root / "Good.cnjr"));
    }

    TEST_CASE("project.create - an existing directory ending in .cnjr remains a folder") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto root = parent.path() / "folder.cnjr";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(root, error));
        const auto args = core::json::object({{"path", root.generic_string()}, {"name", "My Game"}});
        const auto reply = editor.ok("project.create", args);
        CHECK(reply.root()["path"].as_string() == root.generic_string());
        CHECK(reply.root()["projectFile"].as_string() == (root / "My Game.cnjr").generic_string());
        CHECK(std::filesystem::is_regular_file(root / "My Game.cnjr"));
        CHECK_FALSE(editor.application().trust().is_trusted(root));
    }

    TEST_CASE("project.create - an empty folder reached through a link takes a project, and open finds it there") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto real = parent.path() / "real";
        const auto link = parent.path() / "link";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(real, error));
        const auto failure = testing::link_folder(real, link);
        REQUIRE_MESSAGE(failure.empty(), failure);
        const auto args = core::json::object({{"path", link.generic_string()}, {"name", "Game"}, {"scene", "empty"}});
        const auto reply = editor.ok("project.create", args);
        CHECK(reply.root()["projectFile"].as_string() == (link / "Game.cnjr").generic_string());
        CHECK(std::filesystem::is_regular_file(real / "Game.cnjr"));
        CHECK(std::filesystem::is_regular_file(real / "assets/scenes/main.scene.json"));
        editor.trust_project(link);
        (void) editor.ok("project.open", core::json::object({{"path", link.generic_string()}}));
        editor.pump();
        const auto &opened = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        CHECK(opened.file_path() == link / "Game.cnjr");
    }

    TEST_CASE("project.create - a failed creation takes its empty folders away, so that the name can be tried again") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Game";
        const auto args = core::json::object({
          {"path", project.generic_string()}, {"name", "Game"}, {"scene", "empty"},
        });
        std::filesystem::path blocked = {};
        SUBCASE("the folder of the lock is taken") {
            blocked = project / ".conjure";
        }
        SUBCASE("the folder of the scripts is taken") {
            blocked = project / "assets/scripts";
        }
        editor_test::write_file_with_folders(blocked, "mine");
        const auto refusal = editor.send("project.create", args);
        CHECK_FALSE(refusal.ok);
        CHECK(refusal.errorCode == protocol_error_code::IO_ERROR);
        CHECK(editor_test::read_text_file(blocked) == "mine");
        CHECK_FALSE(std::filesystem::exists(project / "assets/scenes"));
        CHECK_FALSE(std::filesystem::exists(project / "assets/prefabs"));
        CHECK_FALSE(std::filesystem::is_directory(project / ".conjure"));
        CHECK_FALSE(std::filesystem::exists(project / "Game.cnjr"));
        // With the obstacle gone the same request goes through.
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(blocked, error));
        (void) editor.ok("project.create", args);
        CHECK(std::filesystem::is_regular_file(project / "Game.cnjr"));
        CHECK(std::filesystem::is_regular_file(project / "assets/scenes/main.scene.json"));
        CHECK(std::filesystem::is_directory(project / "assets/scripts"));
    }

    TEST_CASE("project.create - a chosen file can differ from the title, without taking an occupied name") {
        editor_test::headless_editor editor = {};
        testing::temp_directory parent = {};
        const auto root = parent.path() / "Elsewhere";
        const auto file = root / "Chosen Game.CNJR";
        const auto args = core::json::object({{"path", file.generic_string()}, {"name", "My Game"}});
        const auto reply = editor.ok("project.create", args);
        CHECK(reply.root()["path"].as_string() == root.generic_string());
        CHECK(reply.root()["projectFile"].as_string() == file.generic_string());
        CHECK(std::filesystem::is_regular_file(file));
        CHECK_FALSE(std::filesystem::exists(root / "My Game.cnjr"));
        const auto before = editor_test::read_text_file(file);
        CHECK(editor.fail("project.create", args) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("project.create", core::json::object({
          {"path", root.generic_string()}, {"name", "Different"},
        })) == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK_FALSE(std::filesystem::exists(root / "Different.cnjr"));
        CHECK_FALSE(editor.application().has_pending_project_open());
    }

    TEST_CASE("project.set_settings - both history directions keep the chosen file and leave its sibling alone") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory() / "Two Projects";
        editor_test::write_project(root, "First");
        const auto file = root / "Chosen File.cnjr";
        const std::string before = R"({"schema_version":1,"name":"Second","window":{"width":1111}})";
        editor_test::write_file_with_folders(file, before);
        const auto sibling = editor_test::read_text_file(root / "project.cnjr");
        editor.trust_project(root);
        const auto result = editor.ok("project.open", core::json::object({{"path", file.generic_string()}}));
        CHECK(result.root()["path"].as_string() == root.generic_string());
        CHECK(result.root()["projectFile"].as_string() == file.generic_string());
        editor.pump(1);
        REQUIRE(editor.context().project()->file_path() == file);
        (void) editor.ok("project.set_settings", window_width_patch(1112));
        const auto after = editor_test::read_text_file(file);
        REQUIRE(after != before);
        for (int cycle = 0; cycle < 2; ++cycle) {
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == before);
            CHECK(editor.context().project()->description().window.width == 1111u);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == after);
            CHECK(editor.context().project()->description().window.width == 1112u);
            CHECK(editor.context().project()->file_path() == file);
        }
        CHECK(editor.ok("project.info").root()["projectFile"].as_string() == file.generic_string());
        CHECK(editor.ok("project.save").root()["path"].as_string() == file.generic_string());
        CHECK(editor_test::read_text_file(root / "project.cnjr") == sibling);
        CHECK_FALSE(std::filesystem::exists(root / "Second.cnjr"));
    }

    TEST_CASE("project.save - a renamed file must be reopened before settings or Save can write again") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto file = root / "project.cnjr";
        const auto other = root / "Elsewhere.cnjr";
        const auto before = editor_test::read_text_file(file);
        std::error_code error = {};
        std::filesystem::rename(file, other, error);
        REQUIRE_FALSE(error);
        CHECK(editor.fail("project.save") == protocol_error_code::IO_ERROR);
        CHECK(editor.fail("project.set_settings", core::json::object({
          {"settings", core::json::object({{"name", "Other"}})},
        })) == protocol_error_code::IO_ERROR);
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(editor_test::read_text_file(other) == before);
    }

    TEST_CASE("project.create - a bare project can still use a folder with an unrelated main scene") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Other";
        const auto sceneFile = project / "assets/scenes/main.scene.json";
        editor_test::write_file_with_folders(sceneFile, "unrelated");
        const auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}});
        const auto reply = editor.ok("project.create", args);
        CHECK(reply.root()["startupScene"].as_string().empty());
        CHECK(std::filesystem::is_regular_file(project / "Other.cnjr"));
        CHECK(editor_test::read_text_file(sceneFile) == "unrelated");
        CHECK_FALSE(editor.application().has_pending_project_open());
    }

    TEST_CASE("project.create - an inspection error on project.json refuses even a bare request") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Other";
        const testing::uninspectable_file hidden(project / "project.json");
        REQUIRE_MESSAGE(hidden.failure().empty(), hidden.failure());
        CONJURE_CHECK_ERROR(core::vfs::native_kind_of(project / "project.json"), core::error_code::IO_FAILURE);
        auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}});
        SUBCASE("omitted") {}
        SUBCASE("with a scene") {
            args.set("scene", "empty");
        }
        const auto refusal = editor.send("project.create", args);
        CHECK_FALSE(refusal.ok);
        CHECK(refusal.errorCode == protocol_error_code::IO_ERROR);
        CHECK(refusal.errorMessage.find("project.json") != std::string::npos);
        CHECK_FALSE(editor.application().has_pending_project_open());
    }

    TEST_CASE("project.create - omitted scene stays bare and explicit Empty writes without opening") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        const auto steps = editor.context().undo().size();
        const auto project = parent.path() / "Other";
        const auto file = project / "assets/scenes/main.scene.json";
        auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}});
        SUBCASE("omitted") {
            const auto result = editor.ok("project.create", args);
            CHECK(result.root()["startupScene"].as_string().empty());
            CHECK_FALSE(std::filesystem::exists(file));
        }
        SUBCASE("empty") {
            args.set("scene", "empty");
            const auto result = editor.ok("project.create", args);
            CHECK(result.root()["startupScene"].as_string() == "scenes/main.scene.json");
            CHECK(std::filesystem::is_regular_file(file));
        }
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().scene_path() == "assets://scenes/test.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Unsaved"}}));
        const auto loaded = engine::project::load(project);
        CONJURE_REQUIRE_OK(loaded);
        if (args.root().contains("scene")) {
            CHECK(loaded.value().description().startupScene == "scenes/main.scene.json");
            (void) editor.ok("project.open", core::json::object({
              {"path", project.generic_string()}, {"discard", true},
            }));
            editor.pump();
            CHECK(editor.context().scene_path() == "assets://scenes/main.scene.json");
            CHECK(editor.scene().world().entity_count() == 0);
        } else {
            CHECK(loaded.value().description().startupScene.empty());
        }
    }

    TEST_CASE("project.create - #469 template and scene name the same choice") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Other";
        const auto file = project / "assets/scenes/main.scene.json";
        auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}});
        const auto refused = [&](std::string_view word) {
            const auto refusal = editor.send("project.create", args);
            REQUIRE_FALSE(refusal.ok);
            CHECK(refusal.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refusal.errorMessage.find(word) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(project));
        };
        const auto created = [&] {
            const auto reply = editor.ok("project.create", args);
            CHECK(reply.root()["startupScene"].as_string() == "scenes/main.scene.json");
            CHECK(std::filesystem::is_regular_file(file));
            return editor_test::read_text_file(file);
        };
        SUBCASE("empty") {
            args.set("template", "empty");
            CHECK(created().find("Ground") == std::string::npos);
        }
        SUBCASE("agreeing") {
            args.set("template", "empty");
            args.set("scene", "empty");
            CHECK(created().find("Ground") == std::string::npos);
        }
        SUBCASE("simple") {
            args.set("template", "simple");
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            CHECK(created().find("Ground") != std::string::npos);
#else
            refused("Requires");
#endif
        }
        SUBCASE("conflicting") {
            args.set("template", "simple");
            args.set("scene", "empty");
            refused("args.scene");
        }
        SUBCASE("unknown") {
            args.set("template", "platformer");
            refused("template");
        }
    }

    TEST_CASE("project.create - invalid choice, occupied main scene and failed scene write publish no project") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Other";
        const auto file = project / "assets/scenes/main.scene.json";
        auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}, {"scene", "empty"}});
        SUBCASE("invalid") {
            args.set("scene", "custom");
            CHECK(editor.fail("project.create", args) == protocol_error_code::INVALID_ARGS);
            CHECK_FALSE(std::filesystem::exists(project));
        }
        SUBCASE("occupied") {
            editor_test::write_file_with_folders(file, "mine");
            const auto refusal = editor.send("project.create", args);
            CHECK_FALSE(refusal.ok);
            CHECK(refusal.errorMessage.find("main.scene.json") != std::string::npos);
            CHECK(editor_test::read_text_file(file) == "mine");
            CHECK_FALSE(std::filesystem::exists(project / "assets/prefabs"));
            CHECK_FALSE(std::filesystem::exists(project / "assets/scripts"));
        }
        SUBCASE("write failed") {
            editor_test::write_file_with_folders(file.parent_path(), "a file");
            const auto refusal = editor.send("project.create", args);
            CHECK_FALSE(refusal.ok);
            CHECK(refusal.errorMessage.find("main.scene.json") != std::string::npos);
            CHECK(editor_test::read_text_file(file.parent_path()) == "a file");
        }
        CHECK_FALSE(std::filesystem::exists(project / "project.json"));
        CHECK_FALSE(std::filesystem::exists(project / "Other.cnjr"));
        CHECK_FALSE(editor.application().has_pending_project_open());
    }

    TEST_CASE("project.create - a dangling main scene link is occupied before either scene is written") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Other";
        auto args = core::json::object({{"path", project.generic_string()}, {"name", "Other"}, {"scene", "empty"}});
        SUBCASE("Empty") {}
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("Simple") {
            args.set("scene", "simple");
        }
#endif
        check_occupied_link(editor, args, project / "assets/scenes/main.scene.json");
        CHECK_FALSE(std::filesystem::exists(project / "assets/prefabs"));
        CHECK_FALSE(std::filesystem::exists(project / "assets/scripts"));
        CHECK_FALSE(std::filesystem::exists(project / "project.json"));
        CHECK_FALSE(std::filesystem::exists(project / "Other.cnjr"));
        CHECK_FALSE(editor.application().has_pending_project_open());
    }

    TEST_CASE("project.create - an uninspectable main scene path stops creation before any writes") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Other";
        const auto scenes = project / "assets/scenes";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(scenes.parent_path(), error));
        const testing::uninspectable_file hidden(scenes / "main.scene.json");
        REQUIRE_MESSAGE(hidden.failure().empty(), hidden.failure());
        CONJURE_CHECK_ERROR(core::vfs::native_kind_of(scenes / "main.scene.json"), core::error_code::IO_FAILURE);
        const auto args = core::json::object({
          {"path", project.generic_string()}, {"name", "Other"}, {"scene", "empty"},
        });
        const auto refusal = editor.send("project.create", args);
        CHECK_FALSE(refusal.ok);
        CHECK(refusal.errorCode == protocol_error_code::IO_ERROR);
        CHECK(refusal.errorMessage.find("main.scene.json") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(project / "assets/prefabs"));
        CHECK_FALSE(std::filesystem::exists(project / "assets/scripts"));
        CHECK_FALSE(std::filesystem::exists(project / "project.json"));
        CHECK_FALSE(std::filesystem::exists(project / "Other.cnjr"));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("project.create - missing Simple content leaves the same folder available for Empty") {
        testing::temp_directory parent = {};
        core::vfs::mount_table missingContent = {};
        editor_test::headless_editor editor = {};
        const auto project = parent.path() / "Game";
        auto args = core::json::object({{"path", project.generic_string()}, {"name", "Game"}, {"scene", "simple"}});
        // With no engine mount even the first required mesh is missing. Leave the install untouched.
        auto &files = editor.context().engine_context().filesystem;
        auto *installed = std::exchange(files, &missingContent);
        const auto refusal = editor.send("project.create", args);
        files = installed;
        REQUIRE_FALSE(refusal.ok);
        CHECK(refusal.errorMessage.find("engine://shapes/plane.glb") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(project));

        args.set("scene", "empty");
        const auto created = editor.ok("project.create", args);
        CHECK(created.root()["startupScene"].as_string() == "scenes/main.scene.json");
        CHECK(std::filesystem::is_regular_file(project / "assets/scenes/main.scene.json"));
    }
#endif

    TEST_CASE("project.create - Simple opens on Ground under daylight and cooks only reached starting content") {
        testing::temp_directory parent = {};
        editor_test::headless_editor editor = {};
        const auto path = (parent.path() / "Other").generic_string();
        const auto args = core::json::object({{"path", path}, {"name", "Other"}, {"scene", "simple"}});
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        const auto reply = editor.ok("project.create", args);
        CHECK(reply.root()["startupScene"].as_string() == "scenes/main.scene.json");
        CHECK_FALSE(editor.application().has_pending_project_open());
        (void) editor.ok("project.open", core::json::object({{"path", path}}));
        editor.pump();
        REQUIRE(editor.context().has_scene());
        CHECK(editor.context().scene_path() == "assets://scenes/main.scene.json");
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.scene().roots().size() == 4);
        CHECK(editor.scene().world().entity_count() == 4);
        const auto get = [&](const char *name) {
            return editor.ok("entity.get", core::json::object({{"entity", name}}));
        };
        const auto ground = get("Ground");
        const auto parts = ground.root()["components"];
        CHECK_FALSE(parts.contains("conjure.physics.rigid_body"));
        CHECK(parts["conjure.physics.box_collider"]["offset"][1].as_f32() == doctest::Approx(-0.1f));
        CHECK(parts["conjure.renderer.mesh_renderer"]["mesh"].as_string() == "c305a666-5cc3-5893-8fe5-a9c9331a248e");
        const auto environment = get("Environment");
        const auto sky = environment.root()["components"]["conjure.renderer.environment"];
        CHECK(sky["environment"].as_string() == "0b2304df-d8b4-5612-9ea6-b0cfb4b723a4");
        CHECK(sky["intensity"].as_f32() == doctest::Approx(1.0f));
        const auto camera = get("Camera");
        CHECK(camera.root()["components"]["conjure.renderer.camera"]["isMain"].as_bool());
        const auto guid = core::uuid::parse(camera.root()["guid"].as_string());
        REQUIRE(guid.has_value());
        const auto pose = editor.scene().local_transform_of(editor.scene().find_guid(*guid));
        REQUIRE(pose.has_value());
        CHECK(pose->position.y > 0.0f);
        CHECK(glm::dot(pose->forward(), glm::normalize(-pose->position)) > 0.9999f);
        const auto look = camera.root()["components"]["conjure.renderer.post_process"];
        CHECK(look["overridePostProcess"].as_bool());
        CHECK(look["postProcess"]["exposureCompensation"].as_f32() == doctest::Approx(1.0f));
        CHECK(look["postProcess"]["minEv100"].as_f32() == doctest::Approx(-3.0f));
        const auto sun = get("Sun");
        const auto light = sun.root()["components"]["conjure.renderer.light"]["lightData"];
        CHECK(light["type"].as_string() == "DIRECTIONAL");
        CHECK(light["castsShadows"].as_bool());
        const auto sunGuid = core::uuid::parse(sun.root()["guid"].as_string());
        REQUIRE(sunGuid.has_value());
        const auto sunPose = editor.scene().local_transform_of(editor.scene().find_guid(*sunGuid));
        REQUIRE(sunPose.has_value());
        const auto shines = sunPose->rotation * math::vec3(0.0f, -1.0f, 0.0f);
        CHECK(glm::length(shines - math::vec3(-0.587f, -0.691f, 0.421f)) < 0.001f);
        CHECK(glm::dot(shines, glm::normalize(-sunPose->position)) > 0.9999f);
        const auto output = parent.path() / "game";
        (void) editor.ok("project.export", plain_export_args(output));
        CHECK(exported_pack_holds(output, "engine://shapes/plane.glb#mesh/0"));
        CHECK(exported_pack_holds(output, "engine://shapes/neutral.cmat"));
        CHECK(exported_pack_holds(output, "engine://skies/day.hdr"));
        CHECK_FALSE(exported_pack_holds(output, "engine://shapes/cube.glb#mesh/0"));
        CHECK_FALSE(exported_pack_holds(output, "engine://shapes/cylinder-hull.obj"));
        (void) editor.ok("entity.create", core::json::object({{"kind", "cylinder"}}));
        (void) editor.ok("scene.save");
        const auto changed = parent.path() / "changed";
        (void) editor.ok("project.export", plain_export_args(changed));
        CHECK(exported_pack_holds(changed, "engine://shapes/cylinder.glb#mesh/0"));
        CHECK(exported_pack_holds(changed, "engine://shapes/cylinder-hull.obj"));
#else
        CHECK(editor.fail("project.create", args) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(path));
#endif
    }

    TEST_CASE("project.create - a new game inherits its title without writing a title override") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "new_game";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "New"}}));
        const auto file = core::json::document::parse(editor_test::read_text_file(other / "New.cnjr"));
        CONJURE_REQUIRE_OK(file);
        CHECK_FALSE(file.value().root()["window"].contains("title"));
        const auto loaded = engine::project::load(other);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().description().window.title == "New");
    }

    TEST_CASE("project.create / info / set_settings - a project is written and its settings edited with undo") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "other_project";
        const core::json::document created = editor.ok(
          "project.create",
          core::json::object({{"path", other.generic_string()}, {"name", "Other"}})
        );
        CHECK(created.root()["name"].as_string() == "Other");
        CHECK(std::filesystem::is_regular_file(other / "Other.cnjr"));
        CHECK(std::filesystem::is_directory(other / "assets" / "scenes"));
        CHECK(std::filesystem::is_directory(other / "assets" / "scripts"));
        CHECK_FALSE(std::filesystem::exists(other / "scripts"));
        CHECK(editor.fail(
          "project.create",
          core::json::object({{"path", other.generic_string()}, {"name", "Again"}})
        ) == protocol_error_code::INVALID_ARGS);
        const core::result<engine::project> loaded = engine::project::load(other);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().description().name == "Other");

        const core::json::document info = editor.ok("project.info");
        CHECK(info.root()["name"].as_string() == "editor_test");
        CHECK(info.root()["path"].as_string() == editor.project_directory().generic_string());
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "scenes/test.scene.json"}})}})
        );
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "scenes/test.scene.json");
        CHECK(editor.context().project()->description().startupScene.generic_string() == "scenes/test.scene.json");
        (void) editor.ok("history.undo");
        CHECK(editor.ok("project.info").root()["startupScene"].as_string().empty());
        CHECK(editor.fail(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"schema_version", 99}})}})
        ) == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("project.save");
    }

    TEST_CASE("regression - #405 project.set_settings refuses a value the project would not open with") {
        // The values were saved, and only the next opening refused them: from then on the project was mended by hand.
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string fileBefore = editor_test::read_text_file(file);
        const core::json::document before = editor.context().project()->to_json();
        const usize undoBefore = editor.context().undo().size();
        const auto refused = [&](std::string_view section, std::string_view key, std::string_view value) {
            CAPTURE(section);
            CAPTURE(key);
            const protocol_response response =
              editor.send("project.set_settings", member_patch(section, key, value));
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_MESSAGE(response.errorMessage.find(" would ") != std::string::npos, response.errorMessage);
            CHECK(editor_test::read_text_file(file) == fileBefore);
            CHECK(editor.context().project()->to_json() == before);
            CHECK(editor.context().undo().size() == undoBefore);
        };
        // This editor has no window: its own start would take the first two.
        refused("window", "width", "0");
        refused("rendering", "backend", "\"null\"");
        refused("time", "max_fixed_steps_per_frame", "0");
        refused("time", "time_scale", "-1");
        refused("time", "fixed_hz", "5");
        refused("audio", "master_gain", "-1");
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        refused("physics", "max_bodies", "0");
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        refused("audio", "sample_rate", "1");
        refused("audio", "speed_of_sound", "0");
#endif
        // Both of two settings that need each other, in one request.
        (void) editor.ok("project.set_settings", core::json::object({{"settings", core::json::object({
          {"time", core::json::object({{"fixed_hz", 5}, {"max_frame_delta_seconds", 0.5}})},
        })}}));
    }

    TEST_CASE("project.set_settings - a project that would not open is still edited, mended and undone") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("window": {"width": 0, "height": 0})";
        editor_test::headless_editor editor(options);
        const auto &window = editor.context().project()->description().window;
        // An edit elsewhere keeps the problem the file came with; one that another check refuses is still refused.
        (void) editor.ok("project.set_settings", member_patch("window", "vsync", "false"));
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        CHECK(editor.fail("project.set_settings", member_patch("audio", "speed_of_sound", "0")) ==
              protocol_error_code::INVALID_ARGS);
#endif
        // A setting at a time: the first of the two leaves the window without a height.
        (void) editor.ok("project.set_settings", member_patch("window", "width", "640"));
        (void) editor.ok("project.set_settings", member_patch("window", "height", "480"));
        CHECK(editor.fail("project.set_settings", member_patch("window", "height", "0")) ==
              protocol_error_code::INVALID_ARGS);
        // An undo puts back what was there, whatever it was.
        (void) editor.ok("history.undo");
        CHECK(window.height == 0);
        (void) editor.ok("history.undo");
        CHECK(window.width == 0);
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("project.set_settings - two values that one check refuses are mended in either order") {
        // The check stops at the sample rate, so the speed of sound shows only once the sample rate is mended.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("audio": {"sample_rate": 1, "speed_of_sound": 0})";
        editor_test::headless_editor editor(options);
        // The start says that it goes on without sound: that one error and no other.
        editor.log().allow_errors();
        REQUIRE(editor.log().count(core::log_level::ERR) == 1);
        CHECK(editor.log().contains(core::log_level::ERR, "invalid audio settings, using the null backend"));
        const core::json::document rate = member_patch("audio", "sample_rate", "48000");
        const core::json::document speed = member_patch("audio", "speed_of_sound", "343");
        SUBCASE("the one it names first") {
            (void) editor.ok("project.set_settings", rate);
            (void) editor.ok("project.set_settings", speed);
        }
        SUBCASE("the one it hides first") {
            (void) editor.ok("project.set_settings", speed);
            (void) editor.ok("project.set_settings", rate);
        }
        CHECK(editor.context().project()->startup_problems().empty());
        // Mended, the project keeps both out again.
        CHECK(editor.fail("project.set_settings", member_patch("audio", "speed_of_sound", "0")) ==
              protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("project.set_settings", member_patch("audio", "sample_rate", "1")) ==
              protocol_error_code::INVALID_ARGS);
        CHECK(editor.log().count(core::log_level::ERR) == 1);
    }
#endif

    TEST_CASE("regression - linux port 2 project.info reports a scheme-qualified startup scene with its scheme") {
        // On POSIX the generic form of "assets://levels/main.scene.json" collapses the scheme's "//", which
        // project.info reported as "assets:/levels/main.scene.json".
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "assets://levels/main.scene.json"}})}})
        );
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "assets://levels/main.scene.json");
    }

    TEST_CASE("regression - code sweep F651 project.set_settings saves a startup scene that is no known asset with a "
      "STARTUP_SCENE_UNKNOWN warning") {
        // Before the fix a misspelt startup scene was saved without a word: the next start of the game refused to
        // run and the editor opened an empty scene.
        const testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";

        // A scene the project has raises nothing, relative to the assets root or with its scheme.
        editor.clear_events();
        (void) editor.ok("project.set_settings", startup_scene_patch("scenes/test.scene.json"));
        (void) editor.ok("project.set_settings", startup_scene_patch(editor_test::TEST_SCENE));
        CHECK(editor.warnings("STARTUP_SCENE_UNKNOWN").empty());

        // A misspelt one is still saved, because the scene may be about to be made, and the warning names the
        // asset path the next start looks for.
        editor.clear_events();
        const core::json::document saved =
          editor.ok("project.set_settings", startup_scene_patch("scenes/tset.scene.json"));
        CHECK(saved.root()["startupScene"].as_string() == "scenes/tset.scene.json");
        CHECK(editor_test::read_text_file(file).find("scenes/tset.scene.json") != std::string::npos);
        const std::vector<protocol_event> warnings = editor.warnings("STARTUP_SCENE_UNKNOWN");
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().data.root()["path"].as_string() == "assets://scenes/tset.scene.json");
        CHECK(warnings.front().data.root()["message"].as_string().find("startup scene") != std::string::npos);
        // The Console says the same, for whoever typed the path into the Project Settings window: an event reaches
        // protocol clients only.
        CHECK(logs.contains(core::log_level::WARN, warnings.front().data.root()["message"].as_string()));
        CHECK(unknown_startup_scene_lines(logs) == 1);

        // The same scene spelt another way is no change, and an edit elsewhere leaves the startup scene as it is:
        // neither repeats the warning, nor do their undos.
        editor.clear_events();
        (void) editor.ok("project.set_settings", startup_scene_patch("assets://scenes/tset.scene.json"));
        (void) editor.ok("history.undo");
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        (void) editor.ok("history.undo");
        CHECK(editor.warnings("STARTUP_SCENE_UNKNOWN").empty());

        // A project may name no startup scene at all.
        (void) editor.ok("project.set_settings", startup_scene_patch(""));
        CHECK(editor.warnings("STARTUP_SCENE_UNKNOWN").empty());

        // The undo puts the misspelt scene back and says so again, as the edit that named it did.
        (void) editor.ok("history.undo");
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "scenes/tset.scene.json");
        CHECK(editor.warnings("STARTUP_SCENE_UNKNOWN").size() == 1);

        // So does a redo: back to the scene the project has, then forward to the misspelt one again.
        (void) editor.ok("history.undo");
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == editor_test::TEST_SCENE);
        editor.clear_events();
        (void) editor.ok("history.redo");
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "scenes/tset.scene.json");
        CHECK(editor.warnings("STARTUP_SCENE_UNKNOWN").size() == 1);
        // One line in the Console for each of the three events, and none for the edits that raised no event.
        CHECK(unknown_startup_scene_lines(logs) == 3);

        // An asset the editor knows that is no scene would be refused at the next start in the same way, so it is
        // saved with the same warning, in words that say what it is instead. Here a prefab, which is the likely slip.
        (void) editor.ok("history.undo");
        const std::string crate = editor.create_entity("Crate");
        const std::string prefab(
          editor.ok("prefab.create", core::json::object({{"entity", crate}, {"path", "prefabs/crate"}}))
            .root()["uuid"]
            .as_string()
        );
        const core::json::document info = editor.ok("asset.info", core::json::object({{"asset", prefab}}));
        const std::string prefabPath(info.root()["path"].as_string());
        REQUIRE(info.root()["type"].as_string() == "conjure.scene.prefab");
        REQUIRE(prefabPath.starts_with("assets://"));
        editor.clear_events();
        (void) editor.ok("project.set_settings", startup_scene_patch(prefabPath));
        const std::vector<protocol_event> notAScene = editor.warnings("STARTUP_SCENE_UNKNOWN");
        REQUIRE(notAScene.size() == 1);
        CHECK(notAScene.front().data.root()["path"].as_string() == prefabPath);
        const std::string said(notAScene.front().data.root()["message"].as_string());
        CHECK(said.find("of type 'conjure.scene.prefab', not a scene") != std::string::npos);
        CHECK(logs.contains(core::log_level::WARN, said));
        CHECK(unknown_startup_scene_lines(logs) == 3);
    }

    TEST_CASE("regression - project.create serialises a name with quotes, backslashes and control characters") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "odd_name";
        const std::string name = "Say \"hi\" \\ tab\there";
        const core::json::document created = editor.ok(
          "project.create",
          core::json::object({{"path", other.generic_string()}, {"name", name}})
        );
        CHECK(created.root()["name"].as_string() == name);
        const core::result<engine::project> loaded = engine::project::load(other);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().description().name == name);
    }

    TEST_CASE("project.open - restarts the engine over another project between frames") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        (void) editor.create_entity("gone after the switch");
        // The change is dropped on purpose: since code sweep F103 (the owner's 'prompt' ruling) a dirty scene needs
        // discard: true.
        const core::json::document opened = editor.ok(
          "project.open",
          core::json::object({{"path", other.generic_string()}, {"discard", true}})
        );
        CHECK(opened.root()["pending"].as_bool());
        CHECK(editor.application().has_pending_project_open());
        editor.pump(1);
        CHECK_FALSE(editor.application().has_pending_project_open());
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Second");
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.ok("project.info").root()["name"].as_string() == "Second");
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", (other / "nowhere").generic_string()}})
        ) == protocol_error_code::PATH_NOT_FOUND);
    }

    TEST_CASE("project.close - restarts the engine without a project between frames, and the project opens again") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        editor.clear_events();
        CHECK(editor.ok("project.close").root()["pending"].as_bool());
        CHECK(editor.application().has_pending_project_open());
        // This frame still ends on the open project.
        CHECK(editor.context().project() != nullptr);
        editor.pump(1);
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK(editor.application().startup_problem().empty());
        CHECK(editor.application().options().projectPath.empty());
        CHECK(editor.context().project() == nullptr);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.fail("project.info") == protocol_error_code::PROJECT_NOT_OPEN);
        CHECK(editor.fail("project.close") == protocol_error_code::PROJECT_NOT_OPEN);
        CHECK_FALSE(editor.application().has_pending_project_open());
        (void) editor.ok("project.open", core::json::object({{"path", root.generic_string()}}));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->root_directory() == root);
    }

    TEST_CASE("project.close - refuses unsaved changes without discard, and while the game plays") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Unsaved");
        const auto refused = editor.send("project.close", core::json::document::object());
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage.find("discard: true") != std::string::npos);
        CHECK_FALSE(editor.application().has_pending_project_open());
        const auto discard = core::json::object({{"discard", true}});
        (void) editor.ok("play.start");
        CHECK(editor.fail("project.close", discard) == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.stop");
        CHECK_FALSE(editor.application().has_pending_project_open());
        (void) editor.ok("project.close", discard);
        editor.pump(1);
        CHECK(editor.context().project() == nullptr);
    }

    TEST_CASE("regression - N2 a play session never crosses a project restart") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        (void) editor.create_entity("Old project");
        (void) editor.ok("play.start");
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", other.generic_string()}})
        ) == protocol_error_code::WRONG_PLAY_STATE);
        // A host request does not go through project.open's play-state check: the restart itself leaves play.
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        CHECK_FALSE(editor.application().has_pending_project_open());
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Second");
        CHECK(editor.context().play().is_editing());
        CHECK_FALSE(editor.context().undo().frozen());
        CHECK(editor.context().engine().current_simulation_mode() == engine::simulation_mode::PAUSED);
        CHECK(editor.ok("play.state").root()["state"].as_string() == "editing");
    }

    TEST_CASE("project.export - produces a runnable folder with the cooked content") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Exported");
        (void) editor.ok("scene.save");
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "scenes/test.scene.json"}})}})
        );
        const std::filesystem::path output = editor.project_directory() / "export";
        editor.clear_events();
        const core::json::document result = editor.ok(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })
        );
        CHECK(result.root()["assetCount"].as_i64() >= 1);
        CHECK(result.root()["steps"].size() >= 1);
        CHECK(std::filesystem::is_directory(output));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        CHECK(editor.saw_event("progress"));
        CHECK(editor.fail(
          "project.export",
          core::json::object({{"directory", ""}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("project.export - runtimePath is null when the runtime was not copied and names the copied executable "
      "otherwise") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Exported");
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        const core::json::document plain = editor.ok(
          "project.export",
          core::json::object({
            {"directory", (root / "export_plain").generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })
        );
        CHECK(plain.root()["runtimePath"].is_null());

        // A stand-in distribution directory: both spellings of the runtime executable (the pipeline copies the
        // one of this platform), the shared library and the shader index, without which an export is refused.
        const std::filesystem::path distribution = root / "distribution";
        std::error_code ignored = {};
        std::filesystem::create_directories(distribution / "shaders", ignored);
        const std::array<std::string, 4> names = {
            "conjure_runtime",
            "conjure_runtime.exe",
            core::dynamic_library::decorate_name("conjure_shared"),
            "shaders/index.json",
        };
        for (const std::string &name : names) {
            std::ofstream stream(distribution / name, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "stand-in";
        }
        const std::filesystem::path output = root / "export_runtime";
        const core::json::document copied = editor.ok(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"distributionDirectory", distribution.generic_string()},
            {"checkStartup", false},
            {"publishManaged", false},
          })
        );
        REQUIRE(copied.root()["runtimePath"].is_string());
        const std::filesystem::path runtime = std::filesystem::path(
          std::string(copied.root()["runtimePath"].as_string())
        );
        CHECK(runtime.parent_path() == output);
        CHECK(runtime.stem().generic_string() == "editor_test");
        CHECK(std::filesystem::is_regular_file(runtime));
    }

    TEST_CASE("project.export - a name and graphics choice belong only to the exported game") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory();
        const auto distribution = root / "distribution";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directories(distribution / "shaders", error));
        const std::array<std::string, 3> files = {
          engine::export_pipeline::runtime_executable_name(),
          core::dynamic_library::decorate_name("conjure_shared"),
          "shaders/index.json"
        };
        for (const auto &file : files) {
            std::ofstream stream(distribution / file, std::ios::binary);
            REQUIRE(stream.is_open());
            stream << "stand-in";
        }
        const auto *project = editor.context().project();
        REQUIRE(project != nullptr);
        const auto before = project->to_json().to_string();
        const auto source = editor_test::read_text_file(project->file_path());
        const auto result = editor.ok("project.export", core::json::object({
          {"directory", "exported/"},
          {"name", "Ship: Day"},
          {"graphicsBackend", "vulkan"},
          {"checkStartup", false},
          {"distributionDirectory", distribution.generic_string()},
          {"publishManaged", false}
        }));
        const auto folder = root / "exported" / "Ship Day";
        CHECK(result.root()["directory"].as_string() == folder.generic_string());
        const auto program = std::filesystem::path(std::string(result.root()["runtimePath"].as_string("")));
        CHECK(program.parent_path() == folder);
        CHECK(program.stem() == "Ship Day");
        CHECK(std::filesystem::is_regular_file(program));
        const auto shipped = engine::project::load(folder / "project.json");
        CONJURE_REQUIRE_OK(shipped);
        CHECK(shipped->game_name() == "Ship: Day");
        CHECK(shipped->description().rendering.backend == engine::rhi_backend_choice::VULKAN);
        CHECK(project->to_json().to_string() == before);
        CHECK(editor_test::read_text_file(project->file_path()) == source);
    }

    TEST_CASE("project.export - blank keeps the exact folder and a bad graphics option writes nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        auto args = plain_export_args("out");
        args.set("name", "   ");
        args.set("graphicsBackend", "unknown");
        CHECK(editor.fail("project.export", args) == protocol_error_code::INVALID_ARGS);
        const auto output = editor.project_directory() / "out";
        CHECK_FALSE(std::filesystem::exists(output));
        args.set("graphicsBackend", "auto");
        const auto result = editor.ok("project.export", args);
        CHECK(result.root()["directory"].as_string() == output.generic_string());
        const auto shipped = engine::project::load(output / "project.json");
        CONJURE_REQUIRE_OK(shipped);
        CHECK(shipped->game_name() == editor.context().project()->game_name());
    }

    TEST_CASE("project.export - local timecodes skip existing files and folders in the same second") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto parent = editor.project_directory();
        std::tm local = {};
        local.tm_year = 126;
        local.tm_mon = 11;
        local.tm_mday = 9;
        local.tm_hour = 8;
        local.tm_min = 7;
        local.tm_sec = 6;
        const auto file = parent / "Dash_20261209-080706";
        const auto sibling = parent / "Dash_20261209-080706_2";
        std::ofstream(file) << "keep";
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(sibling, error));
        const auto next = support::timecoded_export_directory(parent, "Dash", local);
        CONJURE_REQUIRE_OK(next);
        CHECK(next.value() == parent / "Dash_20261209-080706_3");
        auto args = plain_export_args("stamped");
        args.set("name", "Dash");
        args.set("appendTimecode", true);
        args.set("overwrite", true);
        const auto one = editor.ok("project.export", args);
        const auto two = editor.ok("project.export", args);
        const auto first = std::filesystem::path(std::string(one.root()["directory"].as_string()));
        const auto second = std::filesystem::path(std::string(two.root()["directory"].as_string()));
        CHECK(first != second);
        for (const auto &path : {first, second}) {
            CHECK(path.parent_path() == parent / "stamped");
            CHECK(path.filename().generic_string().starts_with("Dash_"));
            CHECK(std::filesystem::is_regular_file(path / "project.json"));
        }
        CHECK(editor_test::read_text_file(file) == "keep");
        CHECK(std::filesystem::is_empty(sibling));
    }

    TEST_CASE("project.export - an export during Play leaves the scene and both earlier edits alone") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const auto scene = editor.project_directory() / "assets/scenes/test.scene.json";
        const auto saved = editor_test::read_text_file(scene);
        const u32 initial = editor.context().project()->description().window.width;
        (void) editor.ok("project.set_settings", window_width_patch(1037));
        (void) editor.ok("project.set_settings", window_width_patch(1041));
        const auto edits = editor.context().undo().size();
        REQUIRE(edits >= 2);
        (void) editor.ok("play.start");
        (void) editor.create_entity("Play Only");
        auto args = plain_export_args("during");
        args.set("name", "Play Build");
        args.set("graphicsBackend", "vulkan");
        (void) editor.ok("project.export", args);
        const auto shipped = engine::project::load(editor.project_directory() / "during/Play Build/project.json");
        CONJURE_REQUIRE_OK(shipped);
        CHECK(shipped->description().window.width == 1041u);
        CHECK(editor_test::read_text_file(scene) == saved);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 0);
        CHECK(editor.context().undo().size() == edits);
        (void) editor.ok("history.undo");
        CHECK(editor.context().project()->description().window.width == 1037u);
        (void) editor.ok("history.undo");
        CHECK(editor.context().project()->description().window.width == initial);
    }

    TEST_CASE("project.export - a player that cannot start leaves the previous game untouched by default") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("First");
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory();
        const auto output = root / "game";
        const auto original = editor.ok("project.export", plain_export_args(output));
        CHECK(original.root()["startupCheck"]["status"].as_string() == "noPlayer");
        const auto projectText = editor_test::read_text_file(output / "project.json");
        const auto pack = editor_test::read_text_file(output / "cooked" / "content.cpak");
        REQUIRE_FALSE(pack.empty());
        (void) editor.create_entity("Second");
        (void) editor.ok("scene.save");
        const auto distribution = root / "fake";
        std::error_code error = {};
        std::filesystem::create_directories(distribution / "shaders", error);
        REQUIRE_FALSE(error);
        const std::array<std::string, 3> files = {
          engine::export_pipeline::runtime_executable_name(),
          core::dynamic_library::decorate_name("conjure_shared"),
          "shaders/index.json"
        };
        for (const auto &name : files) {
            std::ofstream stream(distribution / name, std::ios::binary);
            REQUIRE(stream.is_open());
            stream << "stand-in";
        }
        const auto refused = editor.send("project.export", core::json::object({
          {"directory", output.generic_string()},
          {"distributionDirectory", distribution.generic_string()},
          {"overwrite", true},
          {"publishManaged", false}
        }));
        REQUIRE_FALSE(refused.ok);
        CAPTURE(refused.errorMessage);
        const auto check = refused.errorDetails.root()["startupCheck"];
        CHECK(check["status"].as_string() == "failed");
        CHECK_FALSE(check["cause"].as_string().empty());
        CHECK(check["frames"].as_i64(-1) == 0);
        CHECK(check["durationMs"].is_number());
        CHECK(editor_test::read_text_file(output / "project.json") == projectText);
        CHECK(editor_test::read_text_file(output / "cooked" / "content.cpak") == pack);
        CHECK_FALSE(std::filesystem::exists(output / ".conjure_export"));
        CHECK_FALSE(std::filesystem::exists(root / ".conjure" / "export.json"));
    }

#if defined(CONJURE_EDITOR_TEST_RUNTIME_EXECUTABLE)
    TEST_CASE("project.export - startup evidence comes from the copied player unless the client opts out") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"enabled": false})";
        editor_test::headless_editor editor(options);
        (void) editor.create_entity("Game");
        (void) editor.ok("scene.save");
        const std::filesystem::path runtime(CONJURE_EDITOR_TEST_RUNTIME_EXECUTABLE);
        auto args = core::json::object({
          {"directory", "checked"}, {"distributionDirectory", runtime.parent_path().generic_string()}
        });
        const auto result = editor.ok("project.export", args);
        const auto check = result.root()["startupCheck"];
        REQUIRE(check["status"].as_string() == "passed");
        CHECK(check["frames"].as_i64() == 60);
        CHECK(check["exitCode"].as_i64(-1) == 0);
        CHECK(check["scripts"].as_string() == "disabled");
        CHECK(check["cause"].as_string().empty());
        args.set("directory", "unchecked");
        args.set("checkStartup", false);
        const auto skipped = editor.ok("project.export", args);
        CHECK(skipped.root()["startupCheck"]["status"].as_string() == "disabled");
        CHECK(skipped.root()["runtimePath"].is_string());
    }
#endif

    TEST_CASE("project.export - clearing the live default font refuses the HUD and undo exports it again") {
        // The export read the settings the project opened with, so a cleared default font still shipped the engine
        // font, with a note naming it as project.json's.
        editor_test::headless_editor editor(hud_fixture_options(ENGINE_FONT));
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.set_settings", default_font_patch(""));

        const protocol_response refused = editor.send("project.export", plain_export_args(root / "cleared"));
        REQUIRE_FALSE(refused.ok);
        CAPTURE(refused.errorMessage);
        CHECK(refused.errorMessage.find("UI_NO_FONT") != std::string::npos);
        CHECK(refused.errorMessage.find("node 'ScoreLabel'") != std::string::npos);
        CHECK(refused.errorMessage.find("node 'PauseLabel'") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(root / "cleared" / "project.json"));

        (void) editor.ok("history.undo");
        const std::filesystem::path restored = root / "restored";
        (void) editor.ok("project.export", plain_export_args(restored));
        CHECK(exported_pack_holds(restored, ENGINE_FONT));
        CHECK(exported_pack_holds(restored, "assets://ui/hud.ui.json"));
        CHECK(exported_ui_settings(restored).defaultFont == ENGINE_FONT);
    }

    TEST_CASE("project.export - an asset listed with project.set_settings after opening is in the pack") {
        // What the documentation tells a person to ask an agent for: the file is written, listed and exported in one
        // session, and nothing watches the files of a headless editor.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        std::error_code ignored = {};
        std::filesystem::create_directories(root / "assets" / "data", ignored);
        {
            std::ofstream stream(root / "assets" / "data" / "bonus.bytes", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "bonus";
        }
        (void) editor.ok("project.set_settings", startup_scene_patch(editor_test::TEST_SCENE));
        const auto set_list = [&editor](const core::json::document &list) {
            const core::json::document assets = core::json::object({{"always_include", list}});
            (void) editor.ok(
              "project.set_settings",
              core::json::object({{"settings", core::json::object({{"assets", assets}})}})
            );
        };
        core::json::document list = core::json::document::array();
        list.push_back("assets://data/bonus.bytes");
        set_list(list);
        (void) editor.ok("project.export", plain_export_args(root / "with"));
        CHECK(exported_pack_holds(root / "with", "assets://data/bonus.bytes"));

        // Only the list brought it.
        set_list(core::json::document::array());
        (void) editor.ok("project.export", plain_export_args(root / "without"));
        CHECK_FALSE(exported_pack_holds(root / "without", "assets://data/bonus.bytes"));
    }

    TEST_CASE("project.export - a default font set after opening is cooked and written to project.json") {
        // The project opens with no default font, which alone refuses the export: the HUD's labels name no font.
        editor_test::headless_editor editor(hud_fixture_options(""));
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("project.set_settings", default_font_patch(ENGINE_FONT));

        const std::filesystem::path output = root / "exported";
        (void) editor.ok("project.export", plain_export_args(output));
        CHECK(exported_pack_holds(output, ENGINE_FONT));
        const engine::ui_project_settings shipped = exported_ui_settings(output);
        CHECK(shipped.defaultFont == ENGINE_FONT);
        CHECK(shipped.registry == "assets://ui/hud.uiregistry.json");
    }

    TEST_CASE("project.export - the registry made by ui.create ships with the documents and fonts it uses") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const core::json::document created =
          editor.ok("ui.create", core::json::object({{"path", "ui/title"}, {"kind", "SCREEN"}}));
        const std::string registry(created.root()["registry"].as_string());
        REQUIRE_FALSE(registry.empty());
        REQUIRE(created.root()["path"].as_string() == "assets://ui/title.ui.json");
        REQUIRE(created.root()["defaultFont"].as_string() == ENGINE_FONT);

        // The registry always ships. The document and the default font ship only when reached (19 12.8, D65).
        const std::filesystem::path unused = editor.project_directory() / "unused";
        (void) editor.ok("project.export", plain_export_args(unused));
        CHECK(exported_pack_holds(unused, registry));
        CHECK(exported_ui_settings(unused).registry == registry);
        CHECK_FALSE(exported_pack_holds(unused, "assets://ui/title.ui.json"));
        CHECK_FALSE(exported_pack_holds(unused, ENGINE_FONT));
        CHECK(exported_ui_settings(unused).defaultFont.empty());

        const core::json::document edits = core::json::document::parse(R"([
          {"op": "add_node", "parent": "Root", "node": {"type": "label", "name": "TitleLabel"}},
          {"op": "set", "node": "TitleLabel", "prop": "text", "value": "Title"}
        ])").value();
        (void) editor.ok("ui.edit", core::json::object({
          {"path", "assets://ui/title.ui.json"},
          {"expectedRevision", created.root()["documentRevision"].as_string()},
          {"ops", edits},
        }));
        const core::json::document instances = core::json::document::parse(R"([
          {"name": "Title", "asset": "assets://ui/title.ui.json", "create": "STARTUP"}
        ])").value();
        (void) editor.ok("asset.set", core::json::object({
          {"asset", registry}, {"path", "instances"}, {"value", instances},
        }));

        const std::filesystem::path output = editor.project_directory() / "exported";
        (void) editor.ok("project.export", plain_export_args(output));
        CHECK(exported_pack_holds(output, registry));
        CHECK(exported_pack_holds(output, "assets://ui/title.ui.json"));
        CHECK(exported_pack_holds(output, ENGINE_FONT));
        const engine::ui_project_settings shipped = exported_ui_settings(output);
        CHECK(shipped.registry == registry);
        CHECK(shipped.defaultFont == ENGINE_FONT);
    }

    TEST_CASE("project.export - a window edit and its undo each reach the next export") {
        editor_test::headless_editor editor = {};
        const u32 original = editor.context().project()->description().window.width;
        REQUIRE(original != 1013u);
        (void) editor.ok("project.set_settings", window_width_patch(1013));
        const auto check_width = [&](std::string_view folder, u32 width) {
            const std::filesystem::path output = editor.project_directory() / folder;
            (void) editor.ok("project.export", plain_export_args(output));
            const core::result<engine::project> shipped = engine::project::load(output);
            CONJURE_REQUIRE_OK(shipped);
            CHECK(shipped.value().description().window.width == width);
        };
        check_width("edited", 1013);
        (void) editor.ok("history.undo");
        check_width("undone", original);
    }

    TEST_CASE("project.export - an exported game is replaced only with overwrite, and stays when it is refused") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "export_twice";
        (void) editor.ok("project.export", plain_export_args(output));
        {
            std::ofstream stream(output / "cooked" / "mark.bin", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "of the first export";
        }

        const protocol_response refused = editor.send("project.export", plain_export_args(output));

        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CAPTURE(refused.errorMessage);
        CHECK(refused.errorMessage.find("export_twice' holds an exported game") != std::string::npos);
        CHECK(refused.errorMessage.find("overwrite: true") != std::string::npos);
        CHECK(refused.errorMessage.find("--overwrite") != std::string::npos);
        // What the Export panel asks its question by.
        const std::string_view held = refused.errorDetails.root()["exportedGame"].as_string("");
        CHECK(held.ends_with("/export_twice"));
        CHECK(std::filesystem::is_regular_file(output / "cooked" / "mark.bin"));
        core::json::document args = plain_export_args(output);
        args.set("overwrite", false);
        CHECK(editor.fail("project.export", args) == protocol_error_code::INVALID_ARGS);
        args.set("overwrite", true);
        (void) editor.ok("project.export", args);
        CHECK_FALSE(std::filesystem::exists(output / "cooked" / "mark.bin"));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        // The note of a running export is gone with it.
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / ".conjure" / "export.json"));
    }

    TEST_CASE("project.export - the project remembers where it exports to until the export has ended") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path note = editor.project_directory() / ".conjure" / "export.json";
        const std::filesystem::path output = editor.project_directory() / "export_noted";
        std::string noted = {};
        const u32 client = editor.context().events().register_client([&](const protocol_event &event) {
            if (event.name == to_string(editor_event::PROGRESS) && noted.empty()) {
                noted = editor_test::read_text_file(note);
            }
        });
        editor.context().events().set_subscriptions(client, event_bit(editor_event::PROGRESS));
        SUBCASE("an export that succeeds") {
            (void) editor.ok("project.export", plain_export_args(output));
        }
        SUBCASE("an export that fails") {
            // A file named like a folder of the export stops it at its end.
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directories(output, error));
            std::ofstream(output / "cooked") << "x";
            CHECK(editor.fail("project.export", plain_export_args(output)) == protocol_error_code::IO_ERROR);
        }
        editor.context().events().unregister_client(client);
        CAPTURE(noted);
        CHECK(noted.find("export_noted") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(note));
        CHECK_FALSE(std::filesystem::exists(output / ".conjure_export"));
    }

    TEST_CASE("regression - F490 project.export runs over several frames and tells each step before it works on it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "export_frames";
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", plain_export_args(output)).has_value());
        CHECK(told_steps(client) == std::vector<std::string>{"build_game_module"});
        CHECK_FALSE(std::filesystem::exists(output / "project.json"));
        // One frame, one step: the window is drawn with the step's name before the frame that works on it.
        const std::array<std::string_view, 6> next = {
          "cook_assets", "publish_managed", "export_modules", "copy_runtime", "write_project", "done",
        };
        for (const std::string_view step : next) {
            CAPTURE(step);
            CHECK_FALSE(client.reply().has_value());
            const usize before = told_steps(client).size();
            editor.pump(1);
            const std::vector<std::string> steps = told_steps(client);
            REQUIRE(steps.size() == before + 1);
            CHECK(steps.back() == step);
        }
        editor.pump(1);
        REQUIRE(client.reply().has_value());
        CHECK(client.reply()->ok);
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        CHECK(editor.context().frame_task_count() == 0);
    }

    TEST_CASE("project.export - waits for the imports the start put off, and can be cancelled meanwhile") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        (void) editor.ok("scene.save");
        editor.context().imports().set_clock(&busy);
        editor_test::put_off_pictures(editor, 6);
        const std::filesystem::path output = editor.project_directory() / "export_waits";
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", plain_export_args(output)).has_value());
        editor.pump(1);
        REQUIRE(editor.context().imports().running());
        editor.pump(1);
        REQUIRE(editor.context().imports().running());
        // Told once, and no step of the pipeline has begun.
        CHECK(export_steps(client) == std::vector<std::string>{std::string(IMPORT_EXPORT_STEP)});
        CHECK(editor.fail("project.export", plain_export_args(output)) == protocol_error_code::BUSY);
        SUBCASE("it goes on once they are there") {
            CHECK(client.wait().ok);
            CHECK_FALSE(editor.context().imports().running());
            CHECK(std::filesystem::is_regular_file(output / "project.json"));
            const std::vector<std::string> told = export_steps(client);
            // The imports come first, then every step of an export that had none to wait for, once each.
            editor_test::parked_client second(editor);
            const std::filesystem::path plain = editor.project_directory() / "export_plain";
            REQUIRE_FALSE(second.dispatch("project.export", plain_export_args(plain)).has_value());
            CHECK(second.wait().ok);
            std::vector<std::string> expected = export_steps(second);
            expected.insert(expected.begin(), std::string(IMPORT_EXPORT_STEP));
            CHECK(expected.size() > 2);
            CAPTURE(core::str::join(told, ", "));
            CAPTURE(core::str::join(expected, ", "));
            CHECK(told == expected);
        }
        SUBCASE("cancelled") {
            CHECK(editor.ok("project.cancel_export").root()["cancelling"].as_bool());
            const protocol_response cancelled = client.wait();
            CHECK(cancelled.errorCode == protocol_error_code::CANCELLED);
            // Not the name of a step that never began.
            CHECK(cancelled.errorMessage.find("while it waited for the imports") != std::string::npos);
            CHECK(export_steps(client) == std::vector<std::string>{std::string(IMPORT_EXPORT_STEP)});
            CHECK_FALSE(std::filesystem::exists(output));
        }
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("project.export - no timeout answers it, however long it takes") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        editor.context().dispatcher().set_async_timeout_seconds(0.0);
        const protocol_response response =
          editor.send("project.export", plain_export_args(editor.project_directory() / "export_long"));
        editor.context().dispatcher().set_async_timeout_seconds(30.0);
        CAPTURE(response.errorMessage);
        CHECK(response.ok);
    }

    TEST_CASE("project.export - a second export meanwhile is BUSY, and the first one finishes") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", plain_export_args(root / "first")).has_value());
        editor.pump(1);
        const protocol_response second = editor.send("project.export", plain_export_args(root / "second"));
        CHECK_FALSE(second.ok);
        CHECK(second.errorCode == protocol_error_code::BUSY);
        CHECK(second.errorMessage.find("project.cancel_export") != std::string::npos);
        CHECK(client.wait().ok);
        CHECK(std::filesystem::is_regular_file(root / "first" / "project.json"));
        CHECK_FALSE(std::filesystem::exists(root / "second"));
        (void) editor.ok("project.export", plain_export_args(root / "second"));
    }

    TEST_CASE("project.cancel_export - stops the running export and leaves the earlier game as it was") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        CHECK_FALSE(editor.ok("project.cancel_export").root()["cancelling"].as_bool(true));
        const std::filesystem::path output = editor.project_directory() / "export_cancelled";
        (void) editor.ok("project.export", plain_export_args(output));
        {
            std::ofstream stream(output / "cooked" / "mark.bin", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "of the first export";
        }
        const std::string before = editor_test::read_text_file(output / "project.json");
        core::json::document args = plain_export_args(output);
        args.set("overwrite", true);

        const editor_test::info_log_scope infoLogging = {};
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", args).has_value());
        // The assets are cooked by then: the export has written into its own folder.
        pump_to_step(editor, client, "copy_runtime");
        CHECK(std::filesystem::exists(editor.project_directory() / ".conjure" / "export.json"));
        CHECK(editor.ok("project.cancel_export").root()["cancelling"].as_bool());
        const protocol_response cancelled = client.wait();
        CHECK_FALSE(cancelled.ok);
        CHECK(cancelled.errorCode == protocol_error_code::CANCELLED);
        CHECK(cancelled.errorMessage.find("copy_runtime") != std::string::npos);
        // The Console says so too: whoever cancelled it need not be the client that gets the answer.
        CHECK(logs.contains(core::log_level::INFO, "was stopped before it finished"));
        CHECK(editor_test::read_text_file(output / "project.json") == before);
        CHECK(std::filesystem::is_regular_file(output / "cooked" / "mark.bin"));
        CHECK_FALSE(std::filesystem::exists(output / ".conjure_export"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / ".conjure" / "export.json"));
        // Nothing is left of it: there is none to cancel, and the next export runs.
        CHECK_FALSE(editor.ok("project.cancel_export").root()["cancelling"].as_bool(true));
        (void) editor.ok("project.export", args);
        CHECK_FALSE(std::filesystem::exists(output / "cooked" / "mark.bin"));
    }

    TEST_CASE("project.export - goes on without the client that asked for it, and ends with the project") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path output = root / "export_left";
        core::json::document missing = core::json::document::array();
        missing.push_back("assets://data/missing.bytes");
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"assets", core::json::object({{"always_include", missing}})}})},
        }));
        const editor_test::info_log_scope infoLogging = {};
        std::optional<editor_test::parked_client> client(std::in_place, editor);
        REQUIRE_FALSE(client->dispatch("project.export", plain_export_args(output)).has_value());
        pump_to_step(editor, *client, "copy_runtime");
        SUBCASE("the client disconnects") {
            editor.context().dispatcher().cancel_client(client->client_id());
            client.reset();
            for (u32 frame = 0; frame < 20 && editor.context().export_cancel_flag() != nullptr; ++frame) {
                editor.pump(1);
            }
            CHECK(editor.context().export_cancel_flag() == nullptr);
            CHECK(editor.context().frame_task_count() == 0);
            CHECK(std::filesystem::is_regular_file(output / "project.json"));
            // The pipeline's line about the export that worked.
            CHECK(logs.contains(core::log_level::INFO, "module(s) into '"));
            // Its warnings, which nobody gets with an answer.
            CHECK(logs.contains(core::log_level::WARN, "always_include 'assets://data/missing.bytes'"));
        }
        SUBCASE("another project opens") {
            const std::filesystem::path other = root / "other";
            (void) editor.ok(
              "project.create",
              core::json::object({{"path", other.generic_string()}, {"name", "Other"}})
            );
            CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
            const protocol_response dropped = client->wait();
            CHECK(dropped.errorCode == protocol_error_code::CANCELLED);
            CHECK(editor.context().project()->description().name == "Other");
            CHECK_FALSE(std::filesystem::exists(output));
            CHECK_FALSE(std::filesystem::exists(root / ".conjure" / "export.json"));
            CHECK(editor.context().export_cancel_flag() == nullptr);
        }
    }

    TEST_CASE("project.export - an export that runs when the editor quits leaves the folder as it was") {
        testing::log_capture logs = {};
        testing::temp_directory directory("editor_export_quit");
        const std::filesystem::path output = directory.path() / "exported";
        std::optional<editor_test::headless_editor> editor(std::in_place);
        (void) editor->ok("scene.save");
        // No info_log_scope: the editor's end puts back the level of before its start, and a scope that ends after it
        // would leave the editor's own.
        core::log::set_global_level(core::log_level::INFO);
        {
            editor_test::parked_client client(*editor);
            REQUIRE_FALSE(client.dispatch("project.export", plain_export_args(output)).has_value());
            pump_to_step(*editor, client, "copy_runtime");
        }
        editor.reset();
        CHECK(logs.contains(core::log_level::INFO, "was stopped before it finished"));
        CHECK_FALSE(std::filesystem::exists(output));
    }

    TEST_CASE("project.export - a headless run that nobody watches sleeps while a tool runs") {
        // It asked for the tool's end in every frame, and as nothing paces the frames of --exec and --export, that
        // took a whole core from the build it waited for.
        testing::log_capture logs = {};
        testing::temp_directory tools("editor_export_sleeps");
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        CONJURE_REQUIRE_OK(tools.write_text("Boot.csproj", "<Project />\n"));
        editor.context().set_prebuilt_managed_directory(tools.path() / "no_sdk");
        editor.context().set_bootstrap_project(tools.path() / "Boot.csproj");
        const std::string_view version = engine::required_dotnet_sdk_version();
        editor_test::use_fake_dotnet(
          editor,
          tools,
          std::format("when --version echo {}\nwhen publish sleep 1000\nexit 2\n", version)
        );
        editor.context().set_unattended(true);
        core::json::document args = plain_export_args(editor.project_directory() / "export_sleeps");
        args.set("publishManaged", true);
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", args).has_value());
        pump_to_step(editor, client, "publish_managed");
        // The publish starts in one frame and ends in the next. How the export of an empty SDK ends is another matter.
        u32 frames = 0;
        while (editor.context().export_cancel_flag() != nullptr && frames < 1000) {
            editor.pump(1);
            ++frames;
        }
        CHECK(frames <= 10);
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("project.export - a client whose standard input has ended cannot make an export wait for ever") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "export_piped";
        core::json::document args = plain_export_args(output);
        (void) editor.ok("project.export", args);
        args.set("overwrite", true);
        protocol_request request = {};
        request.id = make_id(1);
        request.command = "project.export";
        request.args = std::move(args);
        bool isInFile = false;
        SUBCASE("it sent the export") {}
        SUBCASE("it sent an editor.exec_file whose file exports") {
            isInFile = true;
            const std::filesystem::path file = editor.project_directory() / "export.json";
            {
                std::ofstream commands(file, std::ios::binary | std::ios::trunc);
                REQUIRE(commands.is_open());
                commands << "[" << serialise(request) << "]";
            }
            request.command = "editor.exec_file";
            request.args = core::json::object({{"path", file.generic_string()}});
        }
        // The streams outlive the client: the server's transport reads and writes them until the case closes it.
        std::istringstream input(serialise(request) + "\n");
        std::ostringstream answers = {};
        protocol_server &server = editor.application().server();
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, answers, false)));
        REQUIRE(editor_test::pump_until(editor, [&editor]() {
            return editor.context().export_cancel_flag() != nullptr;
        }));
        std::ifstream game(output / "cooked" / "content.cpak", std::ios::binary);
        REQUIRE(game.is_open());
        REQUIRE(editor_test::pump_until(editor, [&server]() {
            return server.stdio_closed();
        }));
        if (isInFile) {
            CHECK(answers.str().find("\"failed\":1") != std::string::npos);
        } else {
            CHECK(answers.str().find("IO_ERROR") != std::string::npos);
            CHECK(answers.str().find("content.cpak' is in use") != std::string::npos);
        }
        game.close();
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
    }

    TEST_CASE("project.export - an export waits for the earlier game to be closed, and says so once") {
        testing::log_capture logs = {};
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "export_waits";
        (void) editor.ok("project.export", plain_export_args(output));
        core::json::document args = plain_export_args(output);
        args.set("overwrite", true);
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("project.export", args).has_value());
        pump_to_step(editor, client, "write_project");
        std::ifstream game(output / "cooked" / "content.cpak", std::ios::binary);
        REQUIRE(game.is_open());
        editor.pump(5);
        CHECK_FALSE(client.reply().has_value());
        usize asked = 0;
        for (const protocol_event &event : client.events()) {
            if (event.data.root().contains("waitingFor")) {
                ++asked;
                CHECK(event.data.root()["message"].as_string() == "write_project");
                const std::string text(event.data.root()["waitingFor"].as_string());
                CHECK(text.find("content.cpak' is in use: close the program") != std::string::npos);
            }
        }
        CHECK(asked == 1);
        SUBCASE("it finishes by itself once the game is closed") {
            game.close();
            CHECK(client.wait().ok);
        }
        SUBCASE("it can be cancelled") {
            (void) editor.ok("project.cancel_export");
            CHECK(client.wait().errorCode == protocol_error_code::CANCELLED);
            game.close();
        }
        SUBCASE("a run nobody watches fails instead of waiting for ever") {
            editor.context().set_unattended(true);
            const protocol_response failed = client.wait();
            CHECK(failed.errorCode == protocol_error_code::IO_ERROR);
            CHECK(failed.errorMessage.find("content.cpak' is in use") != std::string::npos);
            game.close();
        }
        SUBCASE("without its client and without a window it fails, and the log says why") {
            logs.allow_errors();
            editor.log().allow_errors();
            editor.context().dispatcher().cancel_client(client.client_id());
            editor.pump(1);
            CHECK(editor.context().export_cancel_flag() == nullptr);
            CHECK(logs.contains(core::log_level::ERR, "content.cpak' is in use"));
            game.close();
        }
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        CHECK_FALSE(std::filesystem::exists(output / ".conjure_export"));
    }
#endif

    TEST_CASE("project.export - a changed asset root or module set requires reopening before export") {
        editor_test::headless_editor editor = {};
        std::string_view key = {};
        core::json::document settings = core::json::document::object();
        SUBCASE("the asset database still uses the original folder") {
            key = "assets_root";
            settings.set(key, "elsewhere");
        }
        SUBCASE("the asset database still uses the original folder though the new one exists") {
            // A folder that does not exist fails the comparison with an error; this one is compared on disk.
            key = "assets_root";
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directories(editor.project_directory() / "elsewhere", error));
            settings.set(key, "elsewhere");
        }
        SUBCASE("the module manager has not loaded the new set") {
            key = "modules";
            settings.set(key, core::json::object({{"engine_plugins", false}}));
        }
        (void) editor.ok("project.set_settings", core::json::object({{"settings", settings}}));
        const std::filesystem::path output = editor.project_directory() / "unsafe";
        const protocol_response refused = editor.send("project.export", plain_export_args(output));
        REQUIRE_FALSE(refused.ok);
        // The request is valid: the editor's services cannot carry it out until the project is reopened.
        CHECK(refused.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(refused.errorMessage.find(key) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output));
    }

    TEST_CASE("project.export - another spelling of the asset folder the editor opened needs no reopen") {
        // The check compared lexically normal paths, which keep a trailing separator and the letter case, so
        // "assets/", and "ASSETS" on a volume that ignores case, refused the export with "reopen the project".
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().project()->description().assetsRoot == std::filesystem::path("assets"));
        (void) editor.ok("scene.save");
        std::string spelling = {};
        bool sameFolder = true;
        SUBCASE("a trailing separator") {
            spelling = "assets/";
        }
        SUBCASE("another letter case") {
            spelling = "ASSETS";
            // The same folder exactly when the volume ignores case; otherwise a folder that does not exist.
            std::error_code error = {};
            sameFolder = std::filesystem::exists(editor.project_directory() / spelling, error);
        }
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"assets_root", spelling}})}})
        );
        const std::filesystem::path output = editor.project_directory() / "respelled";
        const protocol_response response = editor.send("project.export", plain_export_args(output));
        CAPTURE(spelling);
        CAPTURE(response.errorMessage);
        CHECK(response.ok == sameFolder);
        if (sameFolder) {
            CHECK(std::filesystem::is_regular_file(output / "project.json"));
            return;
        }
        MESSAGE("the volume tells the two spellings apart: 'ASSETS' is another folder and needs a reopen");
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(response.errorMessage.find("assets_root") != std::string::npos);
    }

    // The cases that publish managed code from the engine source compile only where the editor knows it
    // (CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE, tests/editor/CMakeLists.txt).
#if CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE
    TEST_CASE("regression - follow-up FU-PDB project.export publishes managed code by default for a project that "
      "enables scripting") {
        // project.export named no bootstrap project, so step 3 only warned and no export made through the editor
        // shipped managed code; a headless editor, which runs the null host, did not even ask for it. The exported
        // runtime of such a project starts the .NET host and found no managed directory. The fixture's project
        // leaves scripting at its default (enabled) and its dotnet does not exist: an export that runs step 3 fails
        // there, naming that dotnet, before it writes project.json.
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "exported";
        const protocol_response response = editor.send(
          "project.export",
          core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}})
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorMessage.find("publish_managed") != std::string::npos);
        CHECK(response.errorMessage.find(editor_test::missing_dotnet_executable()) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output / "project.json"));
    }
#endif

    TEST_CASE("regression - follow-up FU-PDB project.export publishes no managed code for a project without scripting "
      "or when told not to") {
        editor_test::headless_editor_options options = {};
        core::json::document args = core::json::object({{"copyRuntime", false}});
        SUBCASE("the project disables scripting") {
            options.extraProjectJson = R"("scripting": {"enabled": false})";
        }
        SUBCASE("publishManaged is false") {
            args.set("publishManaged", false);
        }
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "exported";
        args.set("directory", output.generic_string());
        const core::json::document result = editor.ok("project.export", std::move(args));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        CHECK_FALSE(std::filesystem::exists(output / "managed"));
        CHECK(result.root()["warnings"].size() == 0);
    }

    TEST_CASE("regression - code sweep FU-NOSCRIPTING project.export of a project that enables scripting fails in an "
      "editor run with --no-scripting") {
        // The default of publishManaged also required this editor's scripting, and the pipeline skipped step 3
        // while scripting was disabled, so the export succeeded and shipped a game whose runtime starts the .NET host
        // and finds no managed code. Now the reply carries the pipeline's refusal, which names --no-scripting and
        // the project's scripts, and nothing is written.
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "exported";
        core::json::document args = core::json::object({{"copyRuntime", false}});
        args.set("directory", output.generic_string());
        std::string scriptsNamed = "names no game scripts";
        SUBCASE("the project has game scripts") {
            (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "class Mover {}"));
            const std::u8string text =
              (editor.context().project()->root_directory() / "Game.csproj").generic_u8string();
            scriptsNamed = std::string(text.begin(), text.end());
        }
        SUBCASE("the project has no game scripts") {
        }
        SUBCASE("publishManaged is true and the project has no game scripts") {
            args.set("publishManaged", true);
        }
        const protocol_response response = editor.send("project.export", std::move(args));
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("publish_managed") != std::string::npos);
        CHECK(response.errorMessage.find("--no-scripting") != std::string::npos);
        CHECK(response.errorMessage.find(scriptsNamed) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output));
    }

    TEST_CASE("project.export - an editor run with --no-scripting exports a project without scripting, or when told "
      "not to publish managed code") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        core::json::document args = core::json::object({{"copyRuntime", false}});
        SUBCASE("the project disables scripting") {
            options.extraProjectJson = R"("scripting": {"enabled": false})";
        }
        SUBCASE("publishManaged is false") {
            args.set("publishManaged", false);
        }
        editor_test::headless_editor editor(options);
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "exported";
        args.set("directory", output.generic_string());
        const core::json::document result = editor.ok("project.export", std::move(args));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        CHECK_FALSE(std::filesystem::exists(output / "managed"));
        CHECK(result.root()["warnings"].size() == 0);
    }

#if defined(CONJURE_EDITOR_TEST_MANAGED_EXPORT_DIR)
    TEST_CASE("project.export - a live managed publish mode or debug symbols edit reaches the installed SDK") {
        testing::temp_directory directory("editor_live_publish");
        const std::filesystem::path installed = editor_test::install_managed_export(directory.path() / "editor");
        editor_test::headless_editor editor = {};
        editor.context().set_prebuilt_managed_directory(installed);
        const std::filesystem::path output = directory.path() / "published";
        const core::json::document args =
          core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}});
        SUBCASE("the prebuilt SDK cannot publish self-contained") {
            (void) editor.ok("project.set_settings", core::json::document::parse(
              R"({"settings":{"scripting":{"export_mode":"self-contained"}}})"
            ).value());
            const protocol_response refused = editor.send("project.export", args);
            // Not REQUIRE: doctest finds the next subcase only when a run reaches it, so a fatal failure here would
            // keep the debug symbols subcase from running at all.
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("cannot make a self-contained export") != std::string::npos);
        }
        SUBCASE("the export keeps symbols only while requested") {
            REQUIRE(std::filesystem::is_regular_file(installed / "Conjure.Managed.pdb"));
            (void) editor.ok("project.set_settings", core::json::document::parse(
              R"({"settings":{"scripting":{"debug_symbols":true}}})"
            ).value());
            (void) editor.ok("project.export", args);
            CHECK(std::filesystem::is_regular_file(output / "managed" / "Conjure.Managed.pdb"));
            (void) editor.ok("history.undo");
            core::json::document again = args;
            again.set("overwrite", true);
            (void) editor.ok("project.export", again);
            CHECK_FALSE(std::filesystem::exists(output / "managed" / "Conjure.Managed.pdb"));
        }
    }

    // Compiled only where this build published the export-flavoured SDK (conjure_managed_sdk_export needs the .NET SDK
    // at configure time), so no build registers a case that could only skip.
    TEST_CASE("regression - code sweep OWN-INSTALL project.export of an installed editor copies the prebuilt SDK and "
      "needs no .NET SDK for a project without game scripts") {
        // An editor without the engine's source tree answered NOT_AVAILABLE for every export with managed code. An
        // installed editor carries the export-flavoured SDK in the managed/ folder beside it: the stand-in editor
        // folder holds a copy of what conjure_managed_sdk_export published, and the fixture's dotnet does not exist,
        // so the export succeeds only when it copies that SDK without running dotnet. The SDK keeps
        // Conjure.Managed.xml for IDEs; the export leaves it out (code sweep B3-DL1-EXPORT-XML).
        const std::filesystem::path published = editor_test::managed_export_directory();
        REQUIRE_MESSAGE(!published.empty(), "this build published no export-flavoured SDK");
        testing::temp_directory directory("editor_installed_layout");
        const std::filesystem::path installed = editor_test::install_managed_export(directory.path() / "editor");
        REQUIRE(std::filesystem::is_regular_file(installed / "Conjure.Managed.xml"));
        editor_test::headless_editor editor = {};
        std::filesystem::path bootstrap = {};
        SUBCASE("an editor built without scripting knows no bootstrap project") {
            bootstrap.clear();
        }
        SUBCASE("an installed editor names the bootstrap project of the machine that built it, where nothing lies") {
            bootstrap = directory.path() / "build_machine" / "Conjure.Bootstrap" / "Conjure.Bootstrap.csproj";
        }
        SUBCASE("an editor packaged on the machine that built it finds its bootstrap project, and the SDK still wins") {
            // Publishing the bootstrap from whatever revision that checkout holds now would skip the native API hash
            // check of the prebuilt SDK; the fixture's dotnet does not exist, so a publish would fail the export.
            bootstrap = directory.path() / "build_machine" / "Conjure.Bootstrap" / "Conjure.Bootstrap.csproj";
            std::error_code error = {};
            std::filesystem::create_directories(bootstrap.parent_path(), error);
            REQUIRE_FALSE(error);
            std::ofstream stream(bootstrap, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
        }
        editor.context().set_bootstrap_project(bootstrap);
        editor.context().set_prebuilt_managed_directory(installed);
        (void) editor.ok("scene.save");
        const std::filesystem::path output = directory.path() / "exported";
        const core::json::document result = editor.ok(
          "project.export",
          core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}})
        );
        CAPTURE(result.to_string());
        for (const std::string_view name : {"Conjure.Bootstrap.dll", "Conjure.Bootstrap.runtimeconfig.json",
               "Conjure.Managed.dll"}) {
            CAPTURE(name);
            const std::filesystem::path shipped = output / "managed" / std::filesystem::path(name);
            REQUIRE(std::filesystem::is_regular_file(shipped));
            CHECK(editor_test::read_text_file(shipped) == editor_test::read_text_file(installed / name));
        }
        CHECK_FALSE(std::filesystem::exists(output / "managed" / "conjure_managed_sdk.json"));
        CHECK_FALSE(std::filesystem::exists(output / "managed" / "Conjure.Managed.pdb"));
        CHECK_FALSE(std::filesystem::exists(output / "managed" / "Conjure.Managed.xml"));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
        CHECK(result.root()["warnings"].size() == 0);
    }
#endif

    TEST_CASE("project.export - an editor with neither the engine source nor a prebuilt SDK answers NOT_AVAILABLE") {
        // The reply names what is missing on both sides and how to export without managed code; nothing is written.
        testing::temp_directory directory("editor_no_managed_sdk");
        editor_test::headless_editor editor = {};
        std::filesystem::path bootstrap = directory.path() / "gone" / "Conjure.Bootstrap.csproj";
        std::string sourceNamed = "has no '" + bootstrap.generic_string() + "'";
        const std::filesystem::path managed = directory.path() / "editor" / "managed";
        SUBCASE("the source tree is gone and the managed folder is missing") {
        }
        SUBCASE("the source tree is gone and the managed folder holds a development SDK without the manifest") {
            std::error_code error = {};
            std::filesystem::create_directories(managed, error);
            REQUIRE_FALSE(error);
            std::ofstream stream(managed / "Conjure.Managed.dll", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "development build";
        }
        SUBCASE("the editor was built without scripting") {
            bootstrap.clear();
            sourceNamed = "built without scripting";
        }
        editor.context().set_bootstrap_project(bootstrap);
        editor.context().set_prebuilt_managed_directory(managed);
        (void) editor.ok("scene.save");
        const std::filesystem::path output = directory.path() / "exported";
        const protocol_response response = editor.send(
          "project.export",
          core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}})
        );
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(response.errorMessage.find(sourceNamed) != std::string::npos);
        CHECK(response.errorMessage.find(managed.generic_string()) != std::string::npos);
        CHECK(response.errorMessage.find("conjure_managed_sdk.json") != std::string::npos);
        CHECK(response.errorMessage.find("publishManaged false") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output));
    }

#if defined(CONJURE_EDITOR_TEST_MANAGED_EXPORT_DIR)
    // Compiled only where this build published the export-flavoured SDK (conjure_managed_sdk_export needs the .NET SDK
    // at configure time), so no build registers a case that could only skip.
    TEST_CASE("project.export - an installed editor names the .NET SDK the game's scripts need when none is usable") {
        // Owner decision OWN-INSTALL: the .NET SDK is an optional download that only projects with game scripts
        // need. Without a usable one the reply names the version global.json asks for and Microsoft's download page,
        // for a dotnet that cannot be started and for one that answers --version with an error, as a dotnet without
        // an SDK does (conjure_process_child answers every command with exit code 2).
        const std::filesystem::path published = editor_test::managed_export_directory();
        REQUIRE_MESSAGE(!published.empty(), "this build published no export-flavoured SDK");
        testing::temp_directory directory("editor_installed_no_sdk");
        const std::filesystem::path installed = editor_test::install_managed_export(directory.path() / "editor");
        editor_test::headless_editor editor = {};
        std::string found = "could not be started";
        SUBCASE("a dotnet that cannot be started") {
            found = "could not be started";
        }
        SUBCASE("a dotnet without an SDK") {
            editor.context().set_dotnet_executable(CONJURE_EDITOR_TEST_PROCESS_CHILD);
            found = "--version' exited with 2";
        }
        editor.context().set_bootstrap_project({});
        editor.context().set_prebuilt_managed_directory(installed);
        (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "class Mover {}"));
        (void) editor.ok("scene.save");
        const std::filesystem::path output = directory.path() / "exported";
        const protocol_response response = editor.send(
          "project.export",
          core::json::object({{"directory", output.generic_string()}, {"copyRuntime", false}})
        );
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("publish_managed") != std::string::npos);
        CHECK(response.errorMessage.find(found) != std::string::npos);
        CHECK(response.errorMessage.find(std::string(engine::required_dotnet_sdk_version())) != std::string::npos);
        CHECK(response.errorMessage.find(engine::dotnet_sdk_download_page()) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output / "project.json"));
    }
#endif

#if CONJURE_EDITOR_TEST_HAS_DOTNET && defined(CONJURE_EDITOR_TEST_RUNTIME_EXECUTABLE) && \
  CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE
    TEST_CASE("regression - follow-up FU-PDB and code sweep OWN-INSTALL project.export of a scripted project ships "
      "managed code that the exported runtime runs [dotnet][slow]" * doctest::timeout(1800.0)) {
        // tests/assets/projects/scripted (the project the nightly exports) holds Game.csproj as a byte copy of
        // managed/Conjure.Templates/Game/Game.csproj, which script.create writes, and a startup scene whose one entity
        // carries Game.ExportProbe, which logs a line when it is created. The editor exports a copy with the real
        // dotnet and the runtime of this tree; the exported runtime, started headless with scripting, runs the script
        // from the assemblies the export shipped.
        // ExportProbe uses features of C# 14 (a setter through the field keyword, an extension property): a
        // LangVersion below 14 in the project file fails the export, and the second line shows what they computed.
        // The editor publishes the bootstrap from the engine source it was built from, or, standing in for an
        // installed editor without that source (owner decision OWN-INSTALL), copies the export-flavoured SDK of the
        // managed/ folder of a stand-in editor folder and builds only the game's scripts against it.
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        testing::temp_directory directory = {};
        bool installed = false;
        SUBCASE("from the engine source this editor was built from") {
            installed = false;
        }
        SUBCASE("from the prebuilt SDK of an installed editor") {
            installed = true;
        }
        const std::filesystem::path project = directory.path() / "scripted";
        std::error_code copyError = {};
        std::filesystem::copy(
          std::filesystem::path(CONJURE_EDITOR_TEST_SCRIPTED_PROJECT),
          project,
          std::filesystem::copy_options::recursive,
          copyError
        );
        REQUIRE_MESSAGE(!copyError, "copying the scripted project: " << copyError.message());

        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable("dotnet");
        if (installed) {
            const std::filesystem::path published = editor_test::managed_export_directory();
            REQUIRE_MESSAGE(!published.empty(), "this build published no export-flavoured SDK");
            editor.context().set_bootstrap_project({});
            editor.context().set_prebuilt_managed_directory(
              editor_test::install_managed_export(directory.path() / "editor")
            );
        }
        editor.trust_project(project);
        (void) editor.ok("project.open", core::json::object({{"path", project.generic_string()}}));
        // The engine restarts into the project between frames.
        editor.pump(1);
        REQUIRE_FALSE(editor.application().has_pending_project_open());
        REQUIRE(editor.context().project()->root_directory() == project);
        const std::filesystem::path runtime(CONJURE_EDITOR_TEST_RUNTIME_EXECUTABLE);
        const std::filesystem::path output = directory.path() / "exported";
        const core::json::document result = editor.ok(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"distributionDirectory", runtime.parent_path().generic_string()},
          })
        );
        CAPTURE(result.to_string());
        for (const std::string_view name : {"Conjure.Bootstrap", "Conjure.Managed", "Game"}) {
            CAPTURE(name);
            REQUIRE(std::filesystem::is_regular_file(output / "managed" / (std::string(name) + ".dll")));
            // Code sweep B3-DL1-EXPORT-XML: the IDE documentation stays behind, and the runtime below runs without it.
            CHECK_FALSE(std::filesystem::exists(output / "managed" / (std::string(name) + ".xml")));
        }
        REQUIRE(result.root()["runtimePath"].is_string());

        const std::filesystem::path logFile = directory.path() / "runtime.log";
        core::process_desc run = {};
        run.executable = std::string(result.root()["runtimePath"].as_string());
        run.arguments = {
            "--project", output.generic_string(), "--headless", "--scripting", "--frames", "10",
            "--log-level", "info", "--log-file", logFile.generic_string(),
        };
        run.captureStdout = true;
        run.captureStderr = true;
        run.mergeStderr = true;
        run.timeoutSeconds = 120.0;
        const core::result<core::process_result> ran = core::process::run(run);
        REQUIRE_MESSAGE(ran.has_value(), testing::describe_error(ran));
        CHECK_FALSE(ran.value().timedOut);
        CHECK_MESSAGE(ran.value().exitCode == 0, ran.value().standardOutput);
        const std::string log = editor_test::read_text_file(logFile);
        CHECK_MESSAGE(log.find("ExportProbe ran in the exported game") != std::string::npos, log);
        CHECK_MESSAGE(log.find("ExportProbe C# 14: lives 0, seven squared 49") != std::string::npos, log);
    }
#endif

    TEST_CASE("regression - F029 project.export without a distribution directory warns that the runtime was not "
      "copied") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Exported");
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        const auto runtimeWarnings = [](const core::json::document &result) {
            usize count = 0;
            for (const core::json::value warning : result.root()["warnings"]) {
                if (warning.as_string().find("the runtime executable") != std::string_view::npos) {
                    ++count;
                }
            }
            return count;
        };
        // What conjure_editor --export sends without --distribution.
        const core::json::document plain = editor.ok(
          "project.export",
          core::json::object({{"directory", (root / "export_plain").generic_string()}, {"publishManaged", false}})
        );
        CHECK(runtimeWarnings(plain) == 1);
        CHECK(plain.root()["runtimePath"].is_null());
        // A client that turned the copy off on purpose is not told about it.
        const core::json::document chosen = editor.ok(
          "project.export",
          core::json::object({
            {"directory", (root / "export_chosen").generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })
        );
        CHECK(runtimeWarnings(chosen) == 0);
    }

    TEST_CASE("regression - code sweep F200 F790 project.export tells the client what the runtime step left out") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path distribution = root / "distribution";
        std::error_code ignored = {};
        std::filesystem::create_directories(distribution / "shaders", ignored);
        const auto standIn = [&distribution](std::string_view name) {
            std::ofstream stream(distribution / name, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "stand-in";
        };
        standIn("conjure_runtime");
        standIn("conjure_runtime.exe");
        standIn(core::dynamic_library::decorate_name("conjure_shared"));
        standIn("shaders/index.json");
        const auto exported = [&editor, &root, &distribution](std::string_view folder) {
            return editor.ok(
              "project.export",
              core::json::object({
                {"directory", (root / folder).generic_string()},
                {"distributionDirectory", distribution.generic_string()},
                {"checkStartup", false},
                {"publishManaged", false},
              })
            );
        };
        const auto warned = [](const core::json::document &result, std::string_view text) {
            for (const core::json::value warning : result.root()["warnings"]) {
                if (warning.as_string().find(text) != std::string_view::npos) {
                    return true;
                }
            }
            return false;
        };
        SUBCASE("no notices and only the debug Visual C++ runtime: both are named, and the debug runtime stays") {
            standIn("vcruntime140d.dll");
            const core::json::document result = exported("export_bare");
            CHECK(warned(result, "holds no THIRD_PARTY_NOTICES.txt"));
            CHECK(warned(result, "debug Visual C++ runtime (vcruntime140d.dll)"));
            CHECK_FALSE(std::filesystem::exists(root / "export_bare" / "vcruntime140d.dll"));
            // Only a build that imports the DLL runtime of Microsoft's standard library needs the libraries.
            const bool needsLibraries = CONJURE_PLATFORM_WINDOWS == 1 && CONJURE_STDLIB_MSVC == 1
              && (modules::ABI_SIGNATURE_RUNTIME_FLAGS & modules::ABI_RUNTIME_DYNAMIC_CRT) != 0;
            CHECK(warned(result, "holds no Visual C++ runtime DLL") == needsLibraries);
        }
        SUBCASE("the notices and the redistributable runtime are copied without a word") {
            standIn("THIRD_PARTY_NOTICES.txt");
            standIn("vcruntime140.dll");
            const core::json::document result = exported("export_complete");
            CHECK_FALSE(warned(result, "THIRD_PARTY_NOTICES.txt"));
            CHECK_FALSE(warned(result, "Visual C++"));
            CHECK(std::filesystem::is_regular_file(root / "export_complete" / "THIRD_PARTY_NOTICES.txt"));
            CHECK(std::filesystem::is_regular_file(root / "export_complete" / "vcruntime140.dll"));
        }
    }

    TEST_CASE("regression - #101 project.export without a distribution directory looks for the player/ folder beside "
      "the editor and names it when there is none") {
        // An installed editor carries the Distribution runtime as player/ next to its executable
        // (cmake/ConjurePackaging.cmake) and copies it when the request names no distribution directory; a build tree
        // has none, so the export copies nothing and the warning says where it looked. The copy from an installed
        // editor's player/ is exercised on the unpacked package (tools/package_editor.py smoke test).
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        const std::filesystem::path player = editor.context().engine().engine_directory() / "player";
        REQUIRE_FALSE(std::filesystem::exists(player));
        const std::filesystem::path output = editor.project_directory() / "export_no_player";
        const core::json::document result = editor.ok(
          "project.export",
          core::json::object({{"directory", output.generic_string()}, {"publishManaged", false}})
        );
        CAPTURE(result.to_string());
        CHECK(result.root()["runtimePath"].is_null());
        CHECK_FALSE(std::filesystem::exists(output / engine::export_pipeline::runtime_executable_name()));
        CHECK_FALSE(std::filesystem::exists(output / (CONJURE_PLATFORM_WINDOWS ? "editor_test.exe" : "editor_test")));
        // The folder as the warning writes paths: '/' separators, UTF-8.
        const std::u8string folder = player.generic_u8string();
        const std::string expected = std::format("no player in '{}'", std::string(folder.begin(), folder.end()));
        bool named = false;
        for (const core::json::value warning : result.root()["warnings"]) {
            if (warning.as_string().find(expected) != std::string_view::npos) {
                named = true;
            }
        }
        CHECK(named);
    }

#if CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE
    TEST_CASE("regression - F029 conjure_editor --export forwards --distribution so the runtime is copied") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        std::error_code ignored = {};
        std::filesystem::create_directories(project / "assets", ignored);
        {
            std::ofstream stream(project / "project.cnjr", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << R"({"schema_version": 1, "name": "cli_export", "assets_root": "assets"})";
        }
        const std::filesystem::path distribution = directory.path() / "distribution";
        std::filesystem::create_directories(distribution / "shaders", ignored);
        const std::array<std::string, 4> names = {
            "conjure_runtime",
            "conjure_runtime.exe",
            core::dynamic_library::decorate_name("conjure_shared"),
            "shaders/index.json",
        };
        for (const std::string &name : names) {
            std::ofstream stream(distribution / name, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "stand-in";
        }
        // What --project <dir> --trust-project --export <out> [--distribution <dir>] parse into.
        const std::filesystem::path userConfig = directory.path() / "user_config";
        const auto exportWith = [&project, &userConfig](
          const std::filesystem::path &output,
          const std::filesystem::path &from
        ) {
            editor_options options = editor_test::scratch_editor_options(userConfig);
            options.projectPath = project;
            options.trustProject = true;
            options.exportDirectory = output;
            options.exportDistribution = from;
            options.checkStartup = from.empty();
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            const int code = application.run();
            application.shutdown();
            return code;
        };
        const auto hasRuntime = [](const std::filesystem::path &output) {
            std::error_code error = {};
            for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(output, error)) {
                if (entry.is_regular_file() && entry.path().stem().generic_string() == "cli_export") {
                    return true;
                }
            }
            return false;
        };
        const std::filesystem::path copied = directory.path() / "out";
        CHECK(exportWith(copied, distribution) == 0);
        CHECK(hasRuntime(copied));
        const std::filesystem::path plain = directory.path() / "plain";
        CHECK(exportWith(plain, {}) == 0);
        CHECK(std::filesystem::is_regular_file(plain / "project.json"));
        CHECK_FALSE(hasRuntime(plain));
    }
#endif

    TEST_CASE("regression - F754 scene.save_as stores a backslash path canonically and refuses a path leaving the "
      "mount") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("x");
        const std::string canonical = "assets://scenes/nested/back.scene.json";
        const core::json::document saved = editor.ok(
          "scene.save_as",
          core::json::object({{"path", "scenes\\nested//./back"}})
        );
        CHECK(saved.root()["path"].as_string() == canonical);
        CHECK(editor.context().scene_path() == canonical);
        const std::filesystem::path scenes = editor.project_directory() / "assets" / "scenes";
        CHECK(std::filesystem::is_regular_file(scenes / "nested" / "back.scene.json"));
        const core::json::document opened = editor.ok("scene.open", core::json::object({{"path", canonical}}));
        CHECK(opened.root()["path"].as_string() == canonical);
        CHECK(editor.fail(
          "scene.save_as",
          core::json::object({{"path", "../outside"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().scene_path() == canonical);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "outside.scene.json"));
        CHECK(editor.fail("scene.open", core::json::object({{"path", ".."}})) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "scene.new",
          core::json::object({{"name", "n"}, {"path", "../elsewhere"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().scene_path() == canonical);
        // A blank path is still a new, unsaved scene.
        const core::json::document blank = editor.ok("scene.new", core::json::object({{"name", "n"}, {"path", " "}}));
        CHECK(blank.root()["path"].as_string().empty());
    }

    TEST_CASE("regression - F705 project_file_snapshot sees project.json edits and ignores .conjure") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        const std::map<std::string, std::string> before = editor_test::project_file_snapshot(root);
        CHECK(before.contains("project.cnjr"));
        std::error_code ignored = {};
        std::filesystem::create_directories(root / ".conjure", ignored);
        {
            std::ofstream output(root / ".conjure" / "x", std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << "volatile";
        }
        CHECK(editor_test::project_file_snapshot(root) == before);
        // project::save rewrites the helper's text in its own spelling: the same settings compare equal.
        (void) editor.ok("project.save");
        CHECK(editor_test::project_file_snapshot(root) == before);
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "scenes/test.scene.json"}})}})
        );
        const std::map<std::string, std::string> edited = editor_test::project_file_snapshot(root);
        CHECK(edited != before);
        CHECK(edited.at("project.cnjr") != before.at("project.cnjr"));
        (void) editor.ok("history.undo");
        CHECK(editor_test::project_file_snapshot(root) == before);
    }

    TEST_CASE("project.set_settings - undo writes project.json's earlier bytes back after one edit, two edits and a "
      "redo") {
        // An edit writes the whole file in project::to_json's spelling; its undo wrote that spelling again, so a
        // file kept short by hand came back as every default member after one change and one undo.
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);

        (void) editor.ok("project.set_settings", window_width_patch(1000));
        const std::string once = editor_test::read_text_file(file);
        CHECK(once != original);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == once);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);

        (void) editor.ok("project.set_settings", window_width_patch(1000));
        (void) editor.ok("project.set_settings", default_font_patch(ENGINE_FONT));
        CHECK(editor_test::read_text_file(file) != once);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == once);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor.context().project()->description().window.width != 1000u);
    }

    TEST_CASE("project.set_settings - a project.json edited by hand while the project is open keeps the edit through "
      "undo and redo") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path file = root / "project.cnjr";
        const std::string handEdited = R"({"schema_version": 1, "name": "Edited by hand", "assets_root": "assets"})";
        {
            std::ofstream stream(file, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << handEdited;
        }

        (void) editor.ok("project.set_settings", window_width_patch(1000));
        (void) editor.ok("history.undo");
        const std::string undone = editor_test::read_text_file(file);
        CHECK(undone == handEdited);
        const core::result<engine::project> parsed = engine::project::parse(undone, root);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().description().name == "Edited by hand");
        CHECK(editor.context().project()->to_json() == parsed.value().to_json());
        (void) editor.ok("history.redo");
        const auto redone = engine::project::load(root);
        CONJURE_REQUIRE_OK(redone);
        CHECK(redone.value().description().name == "Edited by hand");
        CHECK(redone.value().description().window.width == 1000u);
        CHECK(editor.context().project()->to_json() == redone.value().to_json());
    }

    TEST_CASE("regression - #394 a conflicting outside setting survives the edit and both history directions") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        std::string_view action = "project.set_settings";
        SUBCASE("before saving a change") {}
        SUBCASE("before undo") {
            (void) editor.ok("project.set_settings", window_width_patch(1000));
            action = "history.undo";
        }
        SUBCASE("before redo") {
            (void) editor.ok("project.set_settings", window_width_patch(1000));
            (void) editor.ok("history.undo");
            action = "history.redo";
        }
        const auto before = editor.context().project()->to_json();
        auto outside = before;
        REQUIRE(outside.set_pointer("/window/width", 1411));
        CONJURE_REQUIRE_OK(outside.write_file(file, true));
        const auto bytes = editor_test::read_text_file(file);
        const testing::log_capture logs = {};
        if (action == "project.set_settings") {
            const auto refused = editor.send(action, window_width_patch(1000));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("project.cnjr") != std::string::npos);
            CHECK(refused.errorMessage.find("width") != std::string::npos);
            CHECK(refused.errorMessage.find('\n') == std::string::npos);
            CHECK(editor.context().undo().size() == 0);
        } else {
            (void) editor.ok(action);
            (void) editor.ok(action == "history.undo" ? "history.redo" : "history.undo");
            CHECK(logs.contains(core::log_level::WARN, "project.cnjr"));
            CHECK(logs.contains(core::log_level::WARN, "width"));
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
        CHECK(editor_test::read_text_file(file) == bytes);
        CHECK(editor.context().project()->to_json() == before);
    }

    TEST_CASE("regression - #394 settings compare the values the project reader sees") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson =
          R"("audio":{"speed_of_sound":343,"groups":[{"name":"music"}]},"rendering":{"gpu_validation":true})";
        editor_test::headless_editor editor(options);
        SUBCASE("whole numbers and abbreviated groups") {
            (void) editor.ok("project.set_settings", member_patch("audio", "speed_of_sound", "350"));
            (void) editor.ok("project.set_settings", member_patch("audio", "groups", R"([{"name":"voice"}])"));
            (void) editor.ok("project.set_settings", member_patch("rendering", "gpu_validation", R"("off")"));
            const auto settings = editor.context().project()->to_json();
            CHECK(settings.root()["audio"]["speed_of_sound"].as_f64() == 350.0);
            CHECK(settings.root()["audio"]["groups"][0]["name"].as_string() == "voice");
            CHECK(settings.root()["rendering"]["gpu_validation"].as_string() == "off");
        }
        SUBCASE("a full replacement can spell known values as the editor does") {
            auto settings = editor.context().project()->to_json();
            settings.set("name", "Edited");
            (void) editor.ok("project.set_settings", core::json::object({{"settings", settings}, {"replace", true}}));
            CHECK(editor.context().project()->to_json() == settings);
        }
        SUBCASE("two consecutive client edits send whole numbers") {
            (void) editor.ok("project.set_settings", member_patch("time", "time_scale", "2"));
            (void) editor.ok("project.set_settings", member_patch("time", "time_scale", "3"));
            auto disk = editor.context().project()->to_json();
            REQUIRE(disk.set_pointer("/window/height", 813));
            CONJURE_REQUIRE_OK(disk.write_file(editor.project_directory() / "project.cnjr", true));
            (void) editor.ok("history.undo");
            const auto settings = editor.context().project()->to_json();
            CHECK(settings.root()["time"]["time_scale"].as_f64() == 2.0);
            CHECK(settings.root()["window"]["height"].as_u64() == 813);
        }
    }

    TEST_CASE("regression - #394 a replacement keeps unknown members of abbreviated audio groups") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("audio":{"groups":[{"name":"music","custom":17}]})";
        editor_test::headless_editor editor(options);
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor_test::read_text_file(file);
        auto settings = core::json::document::parse(original);
        CONJURE_REQUIRE_OK(settings);
        const auto group = settings.value().root()["audio"]["groups"][0];
        REQUIRE_FALSE(group.contains("parent"));
        REQUIRE_FALSE(group.contains("gain"));
        REQUIRE(group["custom"].as_u64() == 17);
        const auto opened = editor.context().project()->to_json();
        const auto &history = editor.context().undo();
        const auto entries = history.size();
        const auto cursor = history.cursor();
        auto requested = settings.value();
        requested.set("name", "Edited");
        // Reach every sibling SUBCASE so doctest can schedule it, even when this path has its own checks.
        bool checkRefusal = true;
        SUBCASE("a different project name keeps the group through undo and redo") {
            (void) editor.ok("project.set_settings", core::json::object({
              {"settings", requested}, {"replace", true}
            }));
            const auto saved = editor_test::read_text_file(file);
            const auto parsed = core::json::document::parse(saved);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().root()["audio"]["groups"][0] == group);
            CHECK(parsed.value().root()["name"].as_string() == "Edited");
            CHECK(editor.context().project()->to_json().root()["name"].as_string() == "Edited");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            CHECK(editor.context().project()->to_json() == opened);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == saved);
            checkRefusal = false;
        }
        SUBCASE("the member is missing") {
            REQUIRE(requested.set_pointer("/audio/groups/0", core::json::object({{"name", "music"}})));
        }
        SUBCASE("the member is changed") {
            REQUIRE(requested.set_pointer("/audio/groups/0/custom", 18));
        }
        if (!checkRefusal) {
            return;
        }
        const auto refused = editor.send("project.set_settings", core::json::object({
          {"settings", requested}, {"replace", true}
        }));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::STALE_STATE);
        CHECK(refused.errorMessage.find("groups") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor.context().project()->to_json() == opened);
        CHECK(history.size() == entries);
        CHECK(history.cursor() == cursor);
    }

    TEST_CASE("regression - #394 a temporary missing or broken project keeps the history step in either direction") {
        bool missing = false;
        SUBCASE("absent") {
            missing = true;
        }
        SUBCASE("partially written") {}
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor.context().project()->description().window.width;
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        for (std::string_view command : {"history.undo", "history.redo"}) {
            const auto previous = editor.context().project()->to_json();
            const auto text = editor_test::read_text_file(file);
            if (missing) {
                std::error_code error = {};
                REQUIRE(std::filesystem::remove(file, error));
                REQUIRE_FALSE(error);
            } else {
                std::ofstream(file) << "{";
            }
            editor_test::check_step_stays(editor, command);
            CHECK(editor.context().project()->to_json() == previous);
            CHECK(std::filesystem::exists(file) == !missing);
            std::ofstream(file, std::ios::binary) << text;
            (void) editor.ok(command);
            CHECK(editor.context().project()->description().window.width ==
              (command == "history.undo" ? original : 1000u));
        }
    }

    TEST_CASE("regression - #394 an unrelated edit keeps a startup problem already on disk") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        auto disk = editor.context().project()->to_json();
        REQUIRE(disk.set_pointer("/window/height", 0));
        CONJURE_REQUIRE_OK(disk.write_file(file, true));
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        CHECK(editor.context().project()->description().window.height == 0);
        CHECK(editor.context().project()->description().window.width == 1000);
        const auto saved = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value().description().window.height == 0);
    }

    TEST_CASE("regression - #394 a settings refusal before writing reports no change to the batch") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor_test::read_text_file(file);
        auto request = window_width_patch(0);
        SUBCASE("invalid startup setting") {}
        SUBCASE("bad exact text") {
            request = core::json::object({
              {"settings", editor.context().project()->to_json()}, {"replace", true}, {"text", "{"}
            });
        }
        const auto child = core::json::object({{"cmd", "project.set_settings"}, {"args", request}});
        const auto response = editor.send("editor.batch", core::json::object({
          {"atomic", true}, {"commands", core::json::array({child})}
        }));
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorDetails.root()["unchanged"].as_bool());
        CHECK(response.errorDetails.root()["batchUnchanged"].as_bool());
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("regression - #394 history adopts an outside value already at the requested endpoint") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor.context().project()->description().window.width;
        auto change = window_width_patch(1000);
        REQUIRE(change.set_pointer("/settings/ui", core::json::object({{"extra", 17}})));
        (void) editor.ok("project.set_settings", change);
        for (std::string_view command : {"history.undo", "history.redo"}) {
            const bool undo = command == "history.undo";
            auto disk = editor.context().project()->to_json();
            REQUIRE(disk.set_pointer("/window/height", undo ? 851 : 852));
            REQUIRE(disk.set_pointer("/ui/other", 23));
            REQUIRE(disk.set_pointer("/window/width", undo ? original : 1000u));
            if (!undo) {
                REQUIRE(disk.set_pointer("/ui/extra", 17));
            }
            CONJURE_REQUIRE_OK(disk.write_file(file, true));
            (void) editor.ok(command);
            CHECK(editor.context().project()->description().window.width == (undo ? original : 1000u));
            CHECK(editor.context().project()->description().window.height == (undo ? 851u : 852u));
            const auto saved = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved.value().root()["ui"].contains("extra") == !undo);
            CHECK(saved.value().root()["ui"]["other"].as_i64() == 23);
        }
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "was not saved"));
    }

    TEST_CASE("regression - #394 repeated project keys keep the first value on a sibling edit") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("window":{"width":800,"width":900,"height":600})";
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().project()->description().window.width == 800);
        (void) editor.ok("project.set_settings", member_patch("window", "height", "700"));
        const auto saved = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved.value().description().window.width == 800);
        CHECK(editor.context().project()->description().window.width == 800);
        CHECK(saved.value().description().window.height == 700);
    }

    TEST_CASE("regression - #394 undo and redo preserve an outside change to a sibling setting") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto original = editor.context().project()->description().window.width;
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        auto outside = editor.context().project()->to_json();
        REQUIRE(outside.set_pointer("/window/height", 851));
        CONJURE_REQUIRE_OK(outside.write_file(root / "project.cnjr", true));
        for (std::string_view action : {"history.undo", "history.redo", "history.undo"}) {
            (void) editor.ok(action);
            const auto disk = engine::project::load(root);
            CONJURE_REQUIRE_OK(disk);
            CHECK(disk.value().description().window.height == 851u);
            CHECK(disk.value().description().window.width == (action == "history.redo" ? 1000u : original));
            CHECK(editor.context().project()->to_json() == disk.value().to_json());
        }
    }

    TEST_CASE("regression - #394 a moved or damaged project and a stale full save stay untouched") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto file = root / "project.cnjr";
        const auto before = editor.context().project()->to_json();
        SUBCASE("moved") {
            std::error_code error = {};
            std::filesystem::rename(file, root / "other.json", error);
            REQUIRE_FALSE(error);
            CHECK_FALSE(editor.send("project.set_settings", window_width_patch(1000)).ok);
            CHECK_FALSE(std::filesystem::exists(file));
        }
        SUBCASE("damaged") {
            std::ofstream(file) << "{";
            CHECK_FALSE(editor.send("project.set_settings", window_width_patch(1000)).ok);
            CHECK(editor_test::read_text_file(file) == "{");
        }
        SUBCASE("the complete project would overwrite an outside name") {
            auto outside = before;
            outside.set("name", "Outside");
            CONJURE_REQUIRE_OK(outside.write_file(file, true));
            const auto bytes = editor_test::read_text_file(file);
            CHECK_FALSE(editor.send("project.save").ok);
            CHECK_FALSE(editor.send("project.set_settings", core::json::object({
              {"settings", before}, {"replace", true}
            })).ok);
            CHECK(editor_test::read_text_file(file) == bytes);
        }
        CHECK(editor.context().project()->to_json() == before);
    }

    TEST_CASE("regression - #394 a settings edit keeps raw values through saves and history") {
        std::string_view action = "project.set_settings";
        SUBCASE("before saving a change") {}
        SUBCASE("before undo") {
            action = "history.undo";
        }
        SUBCASE("before redo") {
            action = "history.redo";
        }
        for (const f64 frequency : {60.0004, 72.0004}) {
            CAPTURE(frequency);
            editor_test::headless_editor editor = {};
            const auto root = editor.project_directory();
            const auto file = root / "project.cnjr";
            const auto width = editor.context().project()->description().window.width;
            if (action != "project.set_settings") {
                (void) editor.ok("project.set_settings", window_width_patch(1000));
            }
            if (action == "history.redo") {
                (void) editor.ok("history.undo");
            }
            auto outside = editor.context().project()->to_json();
            REQUIRE(outside.set_pointer("/time/fixed_hz", frequency));
            REQUIRE(outside.set_pointer("/ui/extra", core::json::object({{"untouched", 73}})));
            CONJURE_REQUIRE_OK(outside.write_file(file, true));
            const auto check = [&](u32 expected) {
                const auto saved = core::json::document::parse_file(file);
                CONJURE_REQUIRE_OK(saved);
                CHECK(saved.value().root()["time"]["fixed_hz"].as_f64() == frequency);
                CHECK(saved.value().root()["ui"]["extra"]["untouched"].as_u64() == 73u);
                CHECK(saved.value().root()["window"]["width"].as_u64() == expected);
                const auto disk = engine::project::load(root);
                CONJURE_REQUIRE_OK(disk);
                CHECK(disk.value().description().time == editor.context().project()->description().time);
            };
            if (action == "project.set_settings") {
                (void) editor.ok(action, window_width_patch(1000));
            } else {
                (void) editor.ok(action);
            }
            check(action == "history.undo" ? width : 1000u);
            (void) editor.ok("project.save");
            check(action == "history.undo" ? width : 1000u);
            (void) editor.ok(action == "history.undo" ? "history.redo" : "history.undo");
            check(action == "history.undo" ? 1000u : width);
        }
    }

    TEST_CASE("regression - #394 a refused complete save or history write identifies the setting") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        protocol_response response = {};
        std::string_view setting = "Name";
        SUBCASE("the name changed before a complete save") {
            auto disk = editor.context().project()->to_json();
            disk.set("name", "Outside");
            CONJURE_REQUIRE_OK(disk.write_file(file, true));
            response = editor.send("project.save");
        }
        SUBCASE("a width undo cannot replace the file") {
            (void) editor.ok("project.set_settings", window_width_patch(1000));
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            response = editor.send("history.undo");
            setting = "width";
        }
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorMessage.find("project.cnjr") != std::string::npos);
        CHECK(response.errorMessage.find(setting) != std::string::npos);
        CHECK(response.errorMessage.find('\n') == std::string::npos);
    }

    TEST_CASE("regression - #394 a raw setting cannot be silently replaced or rounded") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        const auto opened = editor.context().project()->to_json();
        auto disk = opened;
        SUBCASE("a full replacement would drop an unrecognized field") {
            REQUIRE(disk.set_pointer("/ui/extra", 41));
            CONJURE_REQUIRE_OK(disk.write_file(file, true));
            const auto refused = editor.send("project.set_settings", core::json::object({
              {"settings", opened}, {"replace", true}
            }));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("extra") != std::string::npos);
        }
        SUBCASE("a patch asks to overwrite an unrecognized field") {
            REQUIRE(disk.set_pointer("/ui/extra", 41));
            CONJURE_REQUIRE_OK(disk.write_file(file, true));
            const auto patch = core::json::object({{"ui", core::json::object({{"extra", 42}})}});
            const auto refused = editor.send("project.set_settings", core::json::object({{"settings", patch}}));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("extra") != std::string::npos);
        }
        SUBCASE("a rounded value masks an outside change to the same field") {
            REQUIRE(disk.set_pointer("/time/fixed_hz", 60.0004));
            CONJURE_REQUIRE_OK(disk.write_file(file, true));
            const auto patch = core::json::object({{"time", core::json::object({{"fixed_hz", 70}})}});
            const auto refused = editor.send("project.set_settings", core::json::object({{"settings", patch}}));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("project.cnjr") != std::string::npos);
        }
        CHECK(editor_test::read_text_file(file) == disk.to_string(true));
        CHECK(editor.context().project()->to_json() == opened);
    }

    TEST_CASE("project.set_settings - an icon that is no asset path is refused, and the file is left alone") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);
        const usize steps = editor.context().undo().size();
        const auto with_icon = [](const core::json::init_value &icon) {
            return core::json::object({{"settings", core::json::object({{"icon", icon}})}});
        };
        for (const auto &icon : {core::json::init_value("logo.png"), core::json::init_value(7)}) {
            const protocol_response refused = editor.send("project.set_settings", with_icon(icon));
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage.find("args.settings.icon: ") != std::string::npos);
        }
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor.context().undo().size() == steps);
        (void) editor.ok("project.set_settings", with_icon("assets://textures/logo.png"));
        CHECK(editor.context().project()->description().icon == "assets://textures/logo.png");
    }

    TEST_CASE("project.set_settings - a picture inside a model is refused as the icon, and one the file has stays") {
        constexpr std::string_view INSIDE = "assets://models/crate.glb#texture/0";
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::format(R"("icon": "{}")", INSIDE);
        editor_test::headless_editor editor(options);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);
        const protocol_response refused = editor.send("project.set_settings", core::json::object({
          {"settings", core::json::object({{"icon", INSIDE}})}
        }));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage.find("args.settings.icon: ") != std::string::npos);
        CHECK(refused.errorMessage.find(INSIDE) != std::string::npos);
        CHECK(editor_test::read_text_file(file) == original);
        // Another edit is no reason to refuse what the file held before.
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        CHECK(editor.context().project()->description().icon == INSIDE);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("project.set_settings - undo restores the original fixed timestep in memory and on disk") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("time": {"fixed_hz": 60.0004})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);
        const f32 step = editor.context().project()->description().time.fixedDeltaSeconds;
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor.context().project()->description().time.fixedDeltaSeconds == step);
    }

    TEST_CASE("project.set_settings - an edit, its undo and redo log no WARN for what opening project.json reported") {
        // The undo's text is the raw file, and comparing it with the editor's copy parsed it again, which logged
        // "unknown key 'my_tool' preserved in extensions" once per edit and twice per undo, in the Console of every
        // project with such a key. The key is still logged when the project is opened.
        editor_test::headless_editor_options options = {};
        std::string reported = {};
        SUBCASE("an unknown top-level key") {
            options.extraProjectJson = R"("my_tool": {"level": 3})";
            reported = "unknown key 'my_tool' preserved in extensions";
        }
        SUBCASE("an icon that is no asset path, as another tool may have written it") {
            options.extraProjectJson = R"("icon": "logo.png")";
            reported = "icon: 'logo.png' is no asset path";
        }
        SUBCASE("runtime_components in a source project") {
            options.extraProjectJson = R"("runtime_components": [])";
            reported = "runtime_components is read only in an exported (cooked) project";
        }
        testing::log_capture opening = {};
        editor_test::headless_editor editor(options);
        CHECK(opening.contains(core::log_level::WARN, reported));
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);

        testing::log_capture editing = {};
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        const std::string edited = editor_test::read_text_file(file);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == edited);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        for (const std::string &warning : editing.messages(core::log_level::WARN)) {
            FAIL_CHECK("a WARN after the project was opened: ", warning);
        }
        CHECK(editing.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - #394 exact project text keeps raw settings or leaves the file and history alone") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        (void) editor.create_entity("Prior edit");
        (void) editor.ok("history.undo");
        const auto &history = editor.context().undo();
        const auto entries = history.size();
        const auto cursor = history.cursor();
        REQUIRE(cursor < entries);
        const auto opened = editor.context().project()->to_json();
        auto outside = opened;
        REQUIRE(outside.set_pointer("/ui/extra", 41));
        CONJURE_REQUIRE_OK(outside.write_file(file, true));
        const auto before = editor_test::read_text_file(file);

        auto requested = outside;
        REQUIRE(requested.set_pointer("/window/width", 1023));
        auto written = requested;
        SUBCASE("the text omits an outside field") {
            written = opened;
            REQUIRE(written.set_pointer("/window/width", 1023));
        }
        SUBCASE("the text changes an outside field") {
            REQUIRE(written.set_pointer("/ui/extra", 42));
        }
        SUBCASE("the same document with different formatting is saved exactly") {
            const auto text = "\n" + requested.to_string(true) + "\n";
            REQUIRE(text != requested.to_string());
            (void) editor.ok("project.set_settings", core::json::object({
              {"settings", requested}, {"replace", true}, {"text", text}
            }));
            CHECK(editor_test::read_text_file(file) == text);
            CHECK(editor.context().project()->description().window.width == 1023u);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == before);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == text);
            return;
        }

        const auto refused = editor.send("project.set_settings", core::json::object({
          {"settings", requested}, {"replace", true}, {"text", written.to_string()}
        }));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(refused.errorMessage.find("project.cnjr") != std::string::npos);
        CHECK(refused.errorMessage.find("extra") != std::string::npos);
        CHECK(refused.errorMessage.find('\n') == std::string::npos);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.context().project()->to_json() == opened);
        CHECK(history.size() == entries);
        CHECK(history.cursor() == cursor);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("project.set_settings - text that says something other than settings, or comes without replace, is "
      "INVALID_ARGS and writes nothing") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);
        const core::json::document current = editor.context().project()->to_json();
        const std::string other = R"({"schema_version": 1, "name": "Another name", "assets_root": "assets"})";

        // Each subcase names the refusal that must answer it, so one branch cannot stand in for another.
        core::json::document args = core::json::document::object();
        std::string refusal = {};
        SUBCASE("with replace") {
            args = core::json::object({{"settings", current}, {"replace", true}, {"text", other}});
            refusal = "args.text: says something other than args.settings";
        }
        SUBCASE("without replace") {
            args = core::json::object({{"settings", current}, {"text", original}});
            refusal = "args.text: expected a string, sent with replace true";
        }
        SUBCASE("not a string") {
            // Refused by the argument schema ("text" is a string) before the command runs.
            args = core::json::object({{"settings", current}, {"replace", true}, {"text", 7}});
            refusal = "args.text: expected string";
        }
        SUBCASE("malformed JSON") {
            args = core::json::object({{"settings", current}, {"replace", true}, {"text", "{"}});
            refusal = "args.text: parse error at line 1";
        }
        SUBCASE("JSON that is no project") {
            // It parses as JSON but not as a project (no name): the project parse's own refusal.
            args = core::json::object({{"settings", current}, {"replace", true}, {"text", R"({"schema_version": 1})"}});
            refusal = "args.text: project.cnjr name: a non-empty project name is required";
        }
        SUBCASE("different timesteps round to the same fixed_hz") {
            core::json::document requested = current;
            core::json::document written = current;
            REQUIRE(requested.set_pointer("/time/fixed_hz", 60.0004));
            REQUIRE(written.set_pointer("/time/fixed_hz", 60.0003));
            args = core::json::object({{"settings", requested}, {"replace", true}, {"text", written.to_string()}});
            refusal = "args.text: says something other than args.settings";
        }
        SUBCASE("legacy key hidden in the text") {
            core::json::document legacy = current;
            REQUIRE(legacy.merge_patch(legacy_anti_aliasing_patch(1).root()["settings"]));
            args = core::json::object({{"settings", current}, {"replace", true}, {"text", legacy.to_string()}});
            refusal = "args.text: expected project JSON without the legacy rendering.anti_aliasing";
        }
        const protocol_response refused = editor.send("project.set_settings", std::move(args));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CAPTURE(refused.errorMessage);
        CHECK(refused.errorMessage.starts_with(refusal));
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(editor.context().project()->to_json().to_string() == current.to_string());
    }

    TEST_CASE("regression - code sweep F650 project.export refuses the removed config argument") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Exported");
        (void) editor.ok("scene.save");
        const std::filesystem::path output = editor.project_directory() / "export_with_config";
        // Every spelling the argument used to accept is now an unknown argument, whatever its value.
        for (const std::string_view value : std::array<std::string_view, 3>{"development", "distribution", "Bogus"}) {
            CAPTURE(value);
            const protocol_response refused = editor.send(
              "project.export",
              core::json::object({
                {"directory", output.generic_string()},
                {"config", value},
                {"copyRuntime", false},
                {"publishManaged", false},
              })
            );
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage.find("config") != std::string::npos);
        }
        CHECK_FALSE(std::filesystem::exists(output));
        // The same request without it exports.
        (void) editor.ok(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })
        );
        CHECK(std::filesystem::is_regular_file(output / "project.json"));

        // The catalogue no longer advertises it.
        const core::json::document exportSchema = editor.ok(
          "editor.schema",
          core::json::object({{"command", "project.export"}})
        );
        const std::string exportText = exportSchema.to_string();
        CHECK(exportText.find("\"config\"") == std::string::npos);
        CHECK(exportText.find("\"directory\"") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F656 scene.open and project.open answer PATH_NOT_FOUND for a missing file "
      "and IO_ERROR for one that cannot be read") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");

        const protocol_response scene = editor.send("scene.open", core::json::object({{"path", "scenes/absent"}}));
        REQUIRE_FALSE(scene.ok);
        CHECK(scene.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(scene.errorMessage.find("assets://scenes/absent.scene.json") != std::string::npos);
        // The open scene is untouched by the refusal.
        CHECK(editor.context().scene_path() == "assets://scenes/test.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));
        // A folder named like a scene exists and cannot be read as one.
        std::error_code ignored = {};
        REQUIRE(std::filesystem::create_directories(
          editor.project_directory() / "assets" / "scenes" / "folder.scene.json",
          ignored
        ));
        CHECK(editor.fail(
          "scene.open",
          core::json::object({{"path", "scenes/folder"}})
        ) == protocol_error_code::IO_ERROR);
        CHECK(editor.context().scene_path() == "assets://scenes/test.scene.json");
        (void) editor.ok("entity.get", core::json::object({{"entity", "Kept"}}));

        // No directory, and a directory without a project.json: both are a missing path.
        const std::filesystem::path nowhere = editor.project_directory() / "nowhere";
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", nowhere.generic_string()}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        const std::filesystem::path empty = editor.project_directory() / "empty_directory";
        REQUIRE(std::filesystem::create_directories(empty, ignored));
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", empty.generic_string()}})
        ) == protocol_error_code::PATH_NOT_FOUND);

        // A project.json that exists but is not a file the engine can read is IO_ERROR.
        const std::filesystem::path unreadable = editor.project_directory() / "unreadable";
        REQUIRE(std::filesystem::create_directories(unreadable / "project.json", ignored));
        const protocol_response project = editor.send(
          "project.open",
          core::json::object({{"path", unreadable.generic_string()}})
        );
        REQUIRE_FALSE(project.ok);
        CHECK(project.errorCode == protocol_error_code::IO_ERROR);
        CHECK(project.errorMessage.find("project.json") != std::string::npos);
        CHECK_FALSE(editor.application().has_pending_project_open());
        // An unrelated file is neither a project nor a project folder.
        editor_test::write_file_with_folders(editor.project_directory() / "unrelated.txt", "{}");
        const protocol_response notFolder = editor.send(
          "project.open",
          core::json::object({{"path", (editor.project_directory() / "unrelated.txt").generic_string()}})
        );
        REQUIRE_FALSE(notFolder.ok);
        CHECK(notFolder.errorCode == protocol_error_code::IO_ERROR);
        CHECK(notFolder.errorMessage.find("not a directory") != std::string::npos);
        CHECK_FALSE(editor.application().has_pending_project_open());

        // One whose content is wrong is still the request's fault.
        const std::filesystem::path malformed = editor.project_directory() / "malformed";
        REQUIRE(std::filesystem::create_directories(malformed, ignored));
        {
            std::ofstream output(malformed / "project.json", std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << "{ not a project";
        }
        CHECK(editor.fail(
          "project.open",
          core::json::object({{"path", malformed.generic_string()}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep F656 project.export answers PATH_NOT_FOUND for a distribution directory that "
      "is not there") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Exported");
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path output = root / "export_refused";

        const protocol_response missing = editor.send(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"distributionDirectory", (root / "no_such_build").generic_string()},
            {"publishManaged", false},
          })
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(missing.errorMessage.find("no_such_build") != std::string::npos);
        // Refused before the pipeline ran: nothing was cooked or written.
        CHECK_FALSE(std::filesystem::exists(output));

        // A file where the folder is expected exists and cannot be used as one: IO_ERROR.
        const std::filesystem::path file = root / "build.txt";
        {
            std::ofstream stream(file, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "not a folder";
        }
        const protocol_response wrongKind = editor.send(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"distributionDirectory", file.generic_string()},
            {"publishManaged", false},
          })
        );
        REQUIRE_FALSE(wrongKind.ok);
        CHECK(wrongKind.errorCode == protocol_error_code::IO_ERROR);
        CHECK(wrongKind.errorMessage.find("not a directory") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(output));

        // The folder is only needed when the runtime is copied from it.
        (void) editor.ok(
          "project.export",
          core::json::object({
            {"directory", output.generic_string()},
            {"distributionDirectory", (root / "no_such_build").generic_string()},
            {"copyRuntime", false},
            {"publishManaged", false},
          })
        );
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
    }

    TEST_CASE("regression - code sweep F089 scene.save and scene.save_as answer WRONG_PLAY_STATE while playing") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::filesystem::path scenes = editor.project_directory() / "assets" / "scenes";
        const std::string saved = editor_test::read_text_file(scenes / "test.scene.json");

        (void) editor.ok("play.start");
        // The scene now holds play-session state that play.stop discards: it must not reach the file.
        (void) editor.create_entity("Transient");
        const protocol_response save = editor.send("scene.save");
        REQUIRE_FALSE(save.ok);
        CHECK(save.errorCode == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(save.errorDetails.root()["state"].as_string() == "playing");
        (void) editor.ok("play.pause");
        const protocol_response saveAs = editor.send("scene.save_as", core::json::object({{"path", "scenes/played"}}));
        REQUIRE_FALSE(saveAs.ok);
        CHECK(saveAs.errorCode == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(saveAs.errorDetails.root()["state"].as_string() == "paused");
        CHECK(editor_test::read_text_file(scenes / "test.scene.json") == saved);
        CHECK_FALSE(std::filesystem::exists(scenes / "played.scene.json"));
        CHECK(editor.context().scene_path() == "assets://scenes/test.scene.json");

        (void) editor.ok("play.stop");
        (void) editor.ok("scene.save");
        CHECK(editor_test::read_text_file(scenes / "test.scene.json") == saved);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/played"}}));
        CHECK(std::filesystem::is_regular_file(scenes / "played.scene.json"));
    }

    TEST_CASE("regression - code sweep F089 project.set_settings while playing is kept and undone after play.stop") {
        editor_test::headless_editor editor = {};
        const std::map<std::string, std::string> before = editor_test::project_file_snapshot(
          editor.project_directory()
        );
        (void) editor.ok("play.start");
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"startup_scene", "scenes/live.scene.json"}})}})
        );
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.context().play().kept_file_edits() == 1);
        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        // play.stop leaves the project file as the session wrote it.
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "scenes/live.scene.json");
        const core::result<engine::project> onDisk = engine::project::load(editor.project_directory());
        CONJURE_REQUIRE_OK(onDisk);
        CHECK(onDisk.value().description().startupScene.generic_string() == "scenes/live.scene.json");
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);

        (void) editor.ok("history.undo");
        CHECK(editor.ok("project.info").root()["startupScene"].as_string().empty());
        CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
        (void) editor.ok("history.redo");
        CHECK(editor.ok("project.info").root()["startupScene"].as_string() == "scenes/live.scene.json");
    }

    TEST_CASE("regression - code sweep F187 project.export resolves relative directories against the project root") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Exported");
        (void) editor.ok("scene.save");
        const std::filesystem::path root = editor.context().project()->root_directory();

        // The folder the runtime is copied from is checked first, so nothing is written for this half: a relative
        // distributionDirectory that does not exist is looked for in the project, and the answer says where.
        const protocol_response missing = editor.send(
          "project.export",
          core::json::object({
            {"directory", "exported/refused"},
            {"distributionDirectory", "no_such_build"},
            {"publishManaged", false},
          })
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        const std::string expectedBuild = (root / "no_such_build").generic_string();
        CHECK_MESSAGE(missing.errorMessage.find(expectedBuild) != std::string::npos, missing.errorMessage);
        CHECK_FALSE(std::filesystem::exists(root / "exported"));

        const core::json::document result = editor.ok(
          "project.export",
          core::json::object({{"directory", "exported/relative"}, {"copyRuntime", false}, {"publishManaged", false}})
        );
        const std::filesystem::path expected = root / "exported" / "relative";
        // The answer names the folder that was written, so a client need not know the rule to find it.
        CHECK(std::filesystem::path(std::string(result.root()["directory"].as_string())) == expected);
        CHECK(std::filesystem::is_regular_file(expected / "project.json"));
    }

    TEST_CASE("project.set_settings - a project.json that cannot be written is IO_ERROR and leaves the editor's copy, "
              "the file and the live defaults as they were") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string fileBefore = editor_test::read_text_file(file);
        const core::json::document copyBefore = editor.context().project()->to_json();
        const usize undoBefore = editor.context().undo().size();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const renderer::render_settings liveBefore = live_render_defaults(editor);
        const u64 revisionBefore = defaults_revision(editor);
#endif
        core::json::document patch = core::json::document{};
        SUBCASE("an edit outside rendering.defaults") {
            patch = window_width_patch(640);
        }
        SUBCASE("an edit of rendering.defaults") {
            patch =
              defaults_patch(core::json::object({{"post_process", core::json::object({{"bloom_intensity", 0.2}})}}));
        }
        // A folder where the file should be: no platform opens it for writing, whoever runs the test.
        std::error_code removed = {};
        REQUIRE(std::filesystem::remove(file, removed));
        REQUIRE(std::filesystem::create_directory(file, removed));
        const protocol_response response = editor.send("project.set_settings", std::move(patch));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(editor.context().project()->to_json() == copyBefore);
        CHECK(editor.context().undo().size() == undoBefore);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(live_render_defaults(editor) == liveBefore);
        CHECK(defaults_revision(editor) == revisionBefore);
#endif

        // With the file back, the next edit saves from the copy the failure left alone.
        REQUIRE(std::filesystem::remove(file, removed));
        {
            std::ofstream restore(file, std::ios::binary | std::ios::trunc);
            REQUIRE(restore.is_open());
            restore << fileBefore;
        }
        (void) editor.ok("project.set_settings", window_width_patch(777));
        core::result<core::json::document> saved = core::json::document::parse_file(file);
        REQUIRE_MESSAGE(saved.has_value(), testing::describe_error(saved));
        CHECK(saved.value().root()["window"]["width"].as_u64() == 777);
        CHECK(
          core::json::document::from_value(saved.value().root()["rendering"]) ==
          core::json::document::from_value(copyBefore.root()["rendering"])
        );
    }

    TEST_CASE("regression - code sweep F756 the undo and redo of project.set_settings stay for another try when "
              "project.json cannot be replaced") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string original = editor_test::read_text_file(file);
        (void) editor.ok("project.set_settings", window_width_patch(640));
        const std::string edited = editor_test::read_text_file(file);
        REQUIRE(edited != original);
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            editor_test::check_step_stays(editor, "history.undo");
        }
        CHECK(editor_test::read_text_file(file) == edited);
        CHECK(editor.context().project()->to_json().root()["window"]["width"].as_u64() == 640);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        {
            const editor_test::replace_blocker blocker(file);
            editor_test::check_step_stays(editor, "history.redo");
        }
        CHECK(editor_test::read_text_file(file) == original);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == edited);
    }

    TEST_CASE("project.set_settings - a legacy rendering.anti_aliasing beside rendering.defaults.anti_aliasing is "
              "INVALID_ARGS, and an undo over a file that held both still works") {
        // The file holds the pair; project::parse dropped the legacy member when the project opened, so the editor's
        // copy, and with it the inverse an undo sends, never holds it.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson =
          R"("rendering": {"anti_aliasing": {"msaa": 4}, "defaults": {"anti_aliasing": {"msaa_sample_count": 2}}})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string bytes = editor_test::read_text_file(file);
        const usize undoBefore = editor.context().undo().size();

        editor.log().clear();
        const protocol_response refused = editor.send("project.set_settings", legacy_anti_aliasing_patch(8));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          refused.errorMessage.find("rendering.defaults.anti_aliasing") != std::string::npos,
          refused.errorMessage
        );
        CHECK_MESSAGE(refused.errorMessage.find("msaa_sample_count") != std::string::npos, refused.errorMessage);
        // Refused before project::parse, which would have logged the drop.
        for (const std::string &message : editor.log().messages(core::log_level::WARN)) {
            CAPTURE(message);
            CHECK(message.find(LEGACY_DROPPED_WARN) == std::string::npos);
        }
        CHECK(editor_test::read_text_file(file) == bytes);
        CHECK(editor.context().undo().size() == undoBefore);
        const core::json::document copy = editor.context().project()->to_json();
        CHECK(copy.root()["rendering"]["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 2);
        CHECK_FALSE(copy.root()["rendering"].contains("anti_aliasing"));

        const u32 width = editor.context().project()->description().window.width;
        REQUIRE(width != 640);
        (void) editor.ok("project.set_settings", window_width_patch(640));
        CHECK(editor.context().project()->description().window.width == 640);
        // The inverse is a replace with the editor's copy: accepted, as it never holds the pair.
        (void) editor.ok("history.undo");
        CHECK(editor.context().project()->description().window.width == width);
        core::result<core::json::document> onDisk = core::json::document::parse_file(file);
        REQUIRE_MESSAGE(onDisk.has_value(), testing::describe_error(onDisk));
        const core::json::value rendering = onDisk.value().root()["rendering"];
        CHECK(rendering["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 2);
        CHECK_FALSE(rendering.contains("anti_aliasing"));
        (void) editor.ok("history.redo");
        CHECK(editor.context().project()->description().window.width == 640);
    }

    TEST_CASE("project.set_settings - a request that brings a legacy rendering.anti_aliasing together with "
              "rendering.defaults.anti_aliasing is INVALID_ARGS, by merge or replace, while a null legacy leaf is "
              "not") {
        // The project holds neither key: the refusal follows from the document the request produces.
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string bytes = editor_test::read_text_file(file);
        const usize undoBefore = editor.context().undo().size();
        const core::json::document rendering = core::json::object({
          {"anti_aliasing", core::json::object({{"msaa", 4}})},
          {"defaults", core::json::object({{"anti_aliasing", core::json::object({{"msaa_sample_count", 2}})}})},
        });
        core::json::document args = core::json::document{};
        SUBCASE("a merge patch") {
            args = core::json::object({{"settings", core::json::object({{"rendering", rendering}})}});
        }
        SUBCASE("a replace") {
            core::json::document replacement = editor.context().project()->to_json();
            replacement.set("rendering", rendering);
            args = core::json::object({{"settings", replacement}, {"replace", true}});
        }
        const protocol_response refused = editor.send("project.set_settings", std::move(args));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          refused.errorMessage.find("args.settings.rendering.anti_aliasing") != std::string::npos,
          refused.errorMessage
        );
        CHECK(editor_test::read_text_file(file) == bytes);
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK_FALSE(editor.context().project()->to_json().root()["rendering"]["defaults"].contains("anti_aliasing"));

        // A null legacy leaf only removes a key the merged document never held: accepted, the new key saved.
        const core::json::document nullLegacy = core::json::object({
          {"anti_aliasing", nullptr},
          {"defaults", core::json::object({{"anti_aliasing", core::json::object({{"msaa_sample_count", 2}})}})},
        });
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"rendering", nullLegacy}})}})
        );
        core::result<core::json::document> onDisk = core::json::document::parse_file(file);
        REQUIRE_MESSAGE(onDisk.has_value(), testing::describe_error(onDisk));
        CHECK(onDisk.value().root()["rendering"]["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 2);
        CHECK_FALSE(onDisk.value().root()["rendering"].contains("anti_aliasing"));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("regression - #394 an outside renderer problem cannot discard an unrelated width edit") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "project.cnjr";
        const auto original = editor.context().project()->description().window.width;
        (void) editor.ok("project.set_settings", window_width_patch(1000));
        auto disk = editor.context().project()->to_json();
        REQUIRE(disk.set_pointer("/rendering/defaults", core::json::object({
          {"ssao", core::json::object({{"radius", 99}})}
        })));
        CONJURE_REQUIRE_OK(disk.write_file(file, true));
        const bool dirty = editor.context().scene_dirty();
        for (std::string_view command : {"history.undo", "history.redo"}) {
            (void) editor.ok(command);
            CHECK(editor.context().project()->description().window.width ==
              (command == "history.undo" ? original : 1000u));
            CHECK(editor.context().scene_dirty() == dirty);
            CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_i64() == 99);
        }
    }

    TEST_CASE("project.set_settings - rendering.defaults applies live and undo restores it") {
        editor_test::headless_editor editor = {};
        const renderer::render_settings engineDefaults = {};
        const u64 revision = defaults_revision(editor);
        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({{"post_process", core::json::object({{"bloom_intensity", 0.2}})}}))
        );
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.bloomIntensity) == doctest::Approx(0.2));
        CHECK(defaults_revision(editor) > revision);
        CHECK(live_render_defaults(editor).ssao == engineDefaults.ssao);
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor) == engineDefaults);
        (void) editor.ok("history.redo");
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.bloomIntensity) == doctest::Approx(0.2));
        // An edit elsewhere leaves the live defaults alone: nothing is pushed.
        const u64 before = defaults_revision(editor);
        (void) editor.ok("project.set_settings", window_width_patch(800));
        CHECK(defaults_revision(editor) == before);
    }

    TEST_CASE("project.set_settings - a bad default is refused with its slash path, file and live value unchanged") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({{"post_process", core::json::object({{"bloom_intensity", 0.2}})}}))
        );
        const std::string fileBefore = editor_test::read_text_file(editor.project_directory() / "project.cnjr");
        const renderer::render_settings liveBefore = live_render_defaults(editor);
        const usize undoBefore = editor.context().undo().size();
        const std::array<bad_default, 3> bad = {
            bad_default{"ssao", "radius", 99.0},
            bad_default{"shadows", "distance", 0.0},
            bad_default{"anti_aliasing", "msaa_sample_count", 3.0},
        };
        for (const bad_default &entry : bad) {
            CAPTURE(entry.group);
            const protocol_response response = editor.send(
              "project.set_settings",
              defaults_patch(core::json::object({{entry.group, core::json::object({{entry.key, entry.value}})}}))
            );
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            const std::string path = std::format("rendering/defaults/{}/{}", entry.group, entry.key);
            CHECK_MESSAGE(response.errorMessage.find(path) != std::string::npos, response.errorMessage);
            CHECK(editor_test::read_text_file(editor.project_directory() / "project.cnjr") == fileBefore);
            CHECK(live_render_defaults(editor) == liveBefore);
            CHECK(editor.context().undo().size() == undoBefore);
        }
        // The refusal left nothing behind in the editor's copy either: the next edit elsewhere saves the old defaults.
        (void) editor.ok("project.set_settings", window_width_patch(800));
        const core::json::document rendering = rendering_on_disk(editor);
        const core::json::document expected =
          core::json::object({{"post_process", core::json::object({{"bloom_intensity", 0.2}})}});
        CHECK(core::json::document::from_value(rendering.root()["defaults"]) == expected);
        CHECK(editor.context().project()->description().window.width == 800);
    }

    TEST_CASE("project.set_settings - replace:true with bad defaults the opened file did not hold is INVALID_ARGS, "
              "file and live value unchanged") {
        // replace is a public argument, not an undo-only path: it may put back only problems the defaults the project
        // was opened with (none here) held.
        editor_test::headless_editor editor = {};
        const std::string fileBefore = editor_test::read_text_file(editor.project_directory() / "project.cnjr");
        const renderer::render_settings liveBefore = live_render_defaults(editor);
        const core::json::document copyBefore = editor.context().project()->to_json();
        core::json::document whole = editor.context().project()->to_json();
        core::json::document rendering = core::json::object({
          {"defaults", core::json::object({{"ssao", core::json::object({{"radius", 99}})}})},
        });
        whole.set("rendering", rendering);
        const protocol_response response =
          editor.send("project.set_settings", core::json::object({{"settings", whole}, {"replace", true}}));
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          response.errorMessage.find("rendering/defaults/ssao/radius") != std::string::npos,
          response.errorMessage
        );
        CHECK(editor_test::read_text_file(editor.project_directory() / "project.cnjr") == fileBefore);
        CHECK(live_render_defaults(editor) == liveBefore);
        CHECK(editor.context().project()->to_json() == copyBefore);
    }

    TEST_CASE("project.set_settings - a one-leaf edit leaves exactly one key under rendering.defaults") {
        editor_test::headless_editor editor = {};
        // The project settings panel's payload: render_setting_leaf_to_json of one reflected field.
        const core::json::document leaf = renderer::render_setting_leaf_to_json(
          renderer::render_settings_group::POST_PROCESS,
          "tonemap",
          core::json::object({{"value", "AGX"}}).root()["value"]
        );
        (void) editor.ok("project.set_settings", defaults_patch(leaf));
        const core::json::document rendering = rendering_on_disk(editor);
        const core::json::value defaults = rendering.root()["defaults"];
        REQUIRE(defaults.is_object());
        CHECK(defaults.size() == 1);
        REQUIRE(defaults["post_process"].is_object());
        CHECK(defaults["post_process"].size() == 1);
        CHECK(defaults["post_process"]["tonemap"].as_string() == "agx");
        CHECK(live_render_defaults(editor).postProcess.tonemap == renderer::tonemap_operator::AGX);
    }

    TEST_CASE("project.set_settings - a null leaf removes the key and restores the engine default live") {
        editor_test::headless_editor editor = {};
        const renderer::render_settings engineDefaults = {};
        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({
            {"post_process", core::json::object({{"bloom_intensity", 0.2}, {"manual_ev100", 13.0}})},
          }))
        );
        // A merge patch's null removes the member (RFC 7386): the panel's "Use engine default".
        core::json::document removed = core::json::document::object();
        removed.set_null("bloom_intensity");
        (void) editor.ok("project.set_settings", defaults_patch(core::json::object({{"post_process", removed}})));
        CHECK(live_render_defaults(editor).postProcess.bloomIntensity == engineDefaults.postProcess.bloomIntensity);
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.manualEv100) == doctest::Approx(13.0));
        const core::json::document rendering = rendering_on_disk(editor);
        CHECK_FALSE(rendering.root()["defaults"]["post_process"].contains("bloom_intensity"));
        CHECK(rendering.root()["defaults"]["post_process"].contains("manual_ev100"));
        (void) editor.ok("history.undo");
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.bloomIntensity) == doctest::Approx(0.2));
    }

    TEST_CASE("project.set_settings - the anti-aliasing group applies live (renderDefaults msaaSampleCount 4) and undo "
              "returns 1") {
        editor_test::headless_editor editor = {};
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 1);
        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({
            {"anti_aliasing", core::json::object({{"msaa_sample_count", 4}, {"post", "fxaa"}})},
          }))
        );
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 4);
        CHECK(live_render_defaults(editor).antiAliasing.post == renderer::post_anti_aliasing::FXAA);
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 1);
        CHECK(live_render_defaults(editor).antiAliasing.post == renderer::post_anti_aliasing::NONE);
    }

    TEST_CASE("project.set_settings - the legacy rendering.anti_aliasing spelling is validated and pushed from the "
              "parsed project") {
        editor_test::headless_editor editor = {};
        // The parsed project has moved it into rendering.defaults, where the check finds it as a new problem.
        const protocol_response refused = editor.send("project.set_settings", legacy_anti_aliasing_patch(3));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          refused.errorMessage.find("rendering/defaults/anti_aliasing/msaa_sample_count") != std::string::npos,
          refused.errorMessage
        );
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 1);

        (void) editor.ok("project.set_settings", legacy_anti_aliasing_patch(4));
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 4);
        const core::json::document rendering = rendering_on_disk(editor);
        CHECK_FALSE(rendering.root().contains("anti_aliasing"));
        CHECK(rendering.root()["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 4);
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 1);
    }

    TEST_CASE("project.set_settings - an edit outside rendering.defaults succeeds while the file holds a lenient-load "
              "problem") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(LENIENT_DEFAULTS);
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        const renderer::render_settings engineDefaults = {};
        // The editor opened the project with the engine default for the bad leaf.
        CHECK(live_render_defaults(editor).ssao.radius == engineDefaults.ssao.radius);
        const u64 revision = defaults_revision(editor);
        (void) editor.ok("project.set_settings", window_width_patch(800));
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        CHECK(editor.context().project()->description().window.width == 800);
        CHECK(defaults_revision(editor) == revision);
        // The problem stays in the file for its author to fix.
        CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_i64() == 99);
    }

    TEST_CASE("project.set_settings - the undo of a fix that brings a lenient-load problem back succeeds") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(LENIENT_DEFAULTS);
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        const renderer::render_settings engineDefaults = {};
        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({{"ssao", core::json::object({{"radius", 2.0}})}}))
        );
        CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
        // The inverse is a replace that puts back the opened problem, which the live defaults read as at startup.
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor).ssao.radius == engineDefaults.ssao.radius);
        CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_i64() == 99);
        (void) editor.ok("history.redo");
        CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
        // Any other invalid value is still refused.
        const protocol_response other = editor.send(
          "project.set_settings",
          defaults_patch(core::json::object({{"ssao", core::json::object({{"radius", 50.0}})}}))
        );
        CHECK(other.errorCode == protocol_error_code::INVALID_ARGS);
        // A merge that puts back the opened problem is refused, since it sets that leaf; only a replace (an undo) may
        // put it back.
        const protocol_response opened = editor.send(
          "project.set_settings",
          defaults_patch(core::json::object({{"ssao", core::json::object({{"radius", 99}})}}))
        );
        CHECK(opened.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
    }

    TEST_CASE("regression - code sweep R4-NEVER-FAILS-WORSE project.set_settings on a file with two lenient-load "
              "problems takes each fix on its own and never fails worse") {
        // Owner Q5 B changed the behaviour the whole-defaults strict check had: a fix of one problem was refused while
        // the file's other problem stood, and so was the undo of the second fix.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(TWO_PROBLEM_DEFAULTS);
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        const renderer::render_settings engineDefaults = {};
        const core::json::document opened = defaults_on_disk(editor);
        const renderer::render_settings openedLive = live_render_defaults(editor);
        REQUIRE(openedLive.ssao.radius == engineDefaults.ssao.radius);
        REQUIRE(openedLive.shadows.distance == engineDefaults.shadows.distance);

        // A problem a merge leaves in the leaf it sets is refused, though the file already had it.
        check_refused(editor, leaf_patch("ssao", "radius", 50.0), "rendering/defaults/ssao/radius");

        (void) editor.ok("project.set_settings", leaf_patch("ssao", "radius", 2.0));
        CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
        CHECK(live_render_defaults(editor).shadows.distance == engineDefaults.shadows.distance);
        CHECK(rendering_on_disk(editor).root()["defaults"]["shadows"]["distance"].as_f64() == doctest::Approx(0.0));
        CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_f64() == doctest::Approx(2.0));

        // A leaf without a problem is taken while the distance problem stands; one at a new path is refused.
        (void) editor.ok("project.set_settings", leaf_patch("post_process", "bloom_intensity", 0.2));
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.bloomIntensity) == doctest::Approx(0.2));
        check_refused(editor, leaf_patch("ssao", "intensity", 50.0), "rendering/defaults/ssao/intensity");

        (void) editor.ok("project.set_settings", leaf_patch("shadows", "distance", 40.0));
        CHECK(static_cast<f64>(live_render_defaults(editor).shadows.distance) == doctest::Approx(40.0));
        CHECK(renderer::read_render_settings(rendering_on_disk(editor).root()["defaults"]).errors.empty());

        // The undo of the second fix is a replace to the state with one problem left, which the opened file held.
        (void) editor.ok("history.undo");
        CHECK(live_render_defaults(editor).shadows.distance == engineDefaults.shadows.distance);
        CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
        CHECK(rendering_on_disk(editor).root()["defaults"]["shadows"]["distance"].as_f64() == doctest::Approx(0.0));
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(defaults_on_disk(editor) == opened);
        CHECK(live_render_defaults(editor) == openedLive);

        (void) editor.ok("history.redo");
        (void) editor.ok("history.redo");
        (void) editor.ok("history.redo");
        CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.bloomIntensity) == doctest::Approx(0.2));
        CHECK(static_cast<f64>(live_render_defaults(editor).shadows.distance) == doctest::Approx(40.0));
    }

    TEST_CASE("project.set_settings - a group or defaults problem is replaced by an edit beneath it and kept by an "
              "edit of it") {
        editor_test::headless_editor_options options = {};
        SUBCASE("a group that is not an object") {
            options.extraProjectJson = R"("rendering": {"defaults": {"ssao": 5, "shadows": {"distance": 0}}})";
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            // Setting the group keeps its problem in the member the edit sets.
            check_refused(editor, defaults_patch(core::json::object({{"ssao", 6}})), "rendering/defaults/ssao");
            // A leaf beneath it replaces the group with an object; the shadows problem stays where it was.
            (void) editor.ok("project.set_settings", leaf_patch("ssao", "radius", 2.0));
            const core::json::document rendering = rendering_on_disk(editor);
            CHECK(rendering.root()["defaults"]["ssao"].is_object());
            CHECK(rendering.root()["defaults"]["shadows"]["distance"].as_f64() == doctest::Approx(0.0));
            CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
            (void) editor.ok("history.undo");
            CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"].as_i64() == 5);
        }
        SUBCASE("a defaults value that is not an object") {
            options.extraProjectJson = R"("rendering": {"defaults": 7})";
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            const renderer::render_settings engineDefaults = {};
            const core::json::document eight =
              core::json::object({{"rendering", core::json::object({{"defaults", 8}})}});
            check_refused(editor, core::json::object({{"settings", eight}}), "rendering/defaults");
            // A null defaults removes the key: the engine defaults, no problem left.
            (void) editor.ok(
              "project.set_settings",
              core::json::object({
                {"settings", core::json::object({{"rendering", core::json::object({{"defaults", nullptr}})}})},
              })
            );
            CHECK_FALSE(rendering_on_disk(editor).root().contains("defaults"));
            CHECK(live_render_defaults(editor) == engineDefaults);
            (void) editor.ok("history.undo");
            CHECK(rendering_on_disk(editor).root()["defaults"].as_i64() == 7);
            // A leaf merges into a fresh object in place of the 7.
            (void) editor.ok("project.set_settings", leaf_patch("ssao", "radius", 2.0));
            CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_f64() == doctest::Approx(2.0));
            CHECK(static_cast<f64>(live_render_defaults(editor).ssao.radius) == doctest::Approx(2.0));
        }
    }

    TEST_CASE("project.set_settings - an edit beside a kept problem is taken: a sibling leaf in its group, or a member "
              "whose name only begins with the problem's") {
        // An edit overlaps a problem only at the problem's own path, beneath it or holding it: never a sibling in the
        // same group, and a name prefix counts only at a '/' boundary. Unknown keys are never problems.
        editor_test::headless_editor_options options = {};
        SUBCASE("a leaf problem: its group's other leaves and a key beginning with its name") {
            options.extraProjectJson = std::string(TWO_PROBLEM_DEFAULTS);
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            const renderer::render_settings engineDefaults = {};
            (void) editor.ok("project.set_settings", leaf_patch("ssao", "intensity", 1.5));
            CHECK(static_cast<f64>(live_render_defaults(editor).ssao.intensity) == doctest::Approx(1.5));
            CHECK(live_render_defaults(editor).ssao.radius == engineDefaults.ssao.radius);
            CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_f64() == doctest::Approx(99.0));
            (void) editor.ok("project.set_settings", leaf_patch("ssao", "radius_extra", 1.0));
            const core::json::document rendering = rendering_on_disk(editor);
            CHECK(rendering.root()["defaults"]["ssao"]["radius_extra"].as_f64() == doctest::Approx(1.0));
            CHECK(rendering.root()["defaults"]["ssao"]["radius"].as_f64() == doctest::Approx(99.0));
            // The problem's own leaf is still refused while it keeps a problem.
            check_refused(editor, leaf_patch("ssao", "radius", 50.0), "rendering/defaults/ssao/radius");
        }
        SUBCASE("a group problem: a group beginning with its name") {
            options.extraProjectJson = R"("rendering": {"defaults": {"ssao": 5}})";
            editor_test::headless_editor editor(options);
            editor.log().allow_errors();
            (void) editor.ok("project.set_settings", defaults_patch(core::json::object({{"ssao_extra", 1}})));
            const core::json::document rendering = rendering_on_disk(editor);
            CHECK(rendering.root()["defaults"]["ssao_extra"].as_i64() == 1);
            CHECK(rendering.root()["defaults"]["ssao"].as_i64() == 5);
            check_refused(editor, defaults_patch(core::json::object({{"ssao", 6}})), "rendering/defaults/ssao");
        }
    }

    TEST_CASE("project.set_settings - an inverted exposure range is refused only by an edit of the bound its problem "
              "names") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("rendering": {"defaults": {"post_process": {"min_ev100": 10, "max_ev100": 5}}})";
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        // The reader names max_ev100 for the inverted range; min_ev100 8 leaves it inverted at the same path.
        (void) editor.ok("project.set_settings", leaf_patch("post_process", "min_ev100", 8.0));
        const core::json::document rendering = rendering_on_disk(editor);
        CHECK(rendering.root()["defaults"]["post_process"]["min_ev100"].as_f64() == doctest::Approx(8.0));
        check_refused(
          editor,
          leaf_patch("post_process", "max_ev100", 7.0),
          "rendering/defaults/post_process/max_ev100"
        );
        (void) editor.ok("project.set_settings", leaf_patch("post_process", "max_ev100", 12.0));
        CHECK(renderer::read_render_settings(rendering_on_disk(editor).root()["defaults"]).errors.empty());
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.minEv100) == doctest::Approx(8.0));
        CHECK(static_cast<f64>(live_render_defaults(editor).postProcess.maxEv100) == doctest::Approx(12.0));
    }

    TEST_CASE("project.set_settings - an atomic batch that fails after two fixes rolls back to the file as opened") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(TWO_PROBLEM_DEFAULTS);
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        const core::json::document opened = defaults_on_disk(editor);
        const renderer::render_settings openedLive = live_render_defaults(editor);
        const usize undoBefore = editor.context().undo().size();
        const auto child = [](core::json::document args) {
            return core::json::object({{"cmd", "project.set_settings"}, {"args", std::move(args)}});
        };
        editor.log().clear();
        const protocol_response response = editor.send(
          "editor.batch",
          core::json::object({
            {"atomic", true},
            {"commands",
             core::json::array({
               child(leaf_patch("ssao", "radius", 2.0)),
               child(leaf_patch("shadows", "distance", 40.0)),
               child(leaf_patch("ssao", "intensity", 50.0)),
             })},
          })
        );
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorDetails.root()["failedIndex"].as_i64() == 2);
        // Each inverse put back a state whose problems the opened file held: none was refused.
        for (const std::string &message : editor.log().messages(core::log_level::ERR)) {
            CAPTURE(message);
            CHECK(message.find("rollback") == std::string::npos);
        }
        CHECK(defaults_on_disk(editor) == opened);
        CHECK(live_render_defaults(editor) == openedLive);
        CHECK(editor.context().undo().size() == undoBefore);
        const core::json::document copy = editor.context().project()->to_json();
        CHECK(core::json::document::from_value(copy.root()["rendering"]["defaults"]) == opened);
    }

    TEST_CASE("project.set_settings - replace:true may put back a problem the opened file held and nothing else") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = std::string(TWO_PROBLEM_DEFAULTS);
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        const renderer::render_settings engineDefaults = {};
        (void) editor.ok("project.set_settings", leaf_patch("ssao", "radius", 2.0));
        (void) editor.ok("project.set_settings", leaf_patch("shadows", "distance", 40.0));

        (void) editor.ok(
          "project.set_settings",
          replace_defaults(editor, core::json::object({{"ssao", core::json::object({{"radius", 99}})}}))
        );
        CHECK(live_render_defaults(editor).ssao.radius == engineDefaults.ssao.radius);
        CHECK(live_render_defaults(editor).shadows.distance == engineDefaults.shadows.distance);
        CHECK(rendering_on_disk(editor).root()["defaults"]["ssao"]["radius"].as_i64() == 99);

        check_refused(
          editor,
          replace_defaults(
            editor,
            core::json::object({
              {"ssao", core::json::object({{"radius", 99}})},
              {"post_process", core::json::object({{"bloom_intensity", -1.0}})},
            })
          ),
          "rendering/defaults/post_process/bloom_intensity"
        );
    }

    // The anti-aliasing cases below look at the renderer itself, not at renderDefaults: an offscreen editor's frame
    // brings the pushed group to renderer::anti_aliasing() through the next extraction (anti-aliasing design 5).

    TEST_CASE("project.set_settings - anti-aliasing applies live and undo takes it back") {
        editor_test::headless_editor editor(editor_test::offscreen_options({}));
        renderer::renderer &instance = renderer_of(editor);
        REQUIRE((instance.supported_msaa_sample_counts() & 4u) != 0);
        const renderer::anti_aliasing_settings engineDefault = {};
        editor.pump(1);
        REQUIRE(instance.anti_aliasing() == engineDefault);
        scene_view view = {};
        CONJURE_REQUIRE_OK(view.ensure(instance, math::uvec2(64, 64)));

        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({
            {"anti_aliasing", core::json::object({{"msaa_sample_count", 4}, {"post", "fxaa"}})},
          }))
        );
        editor.pump(1);
        const renderer::anti_aliasing_settings edited = {4, renderer::post_anti_aliasing::FXAA, 0.75f};
        CHECK(instance.anti_aliasing() == edited);
        // The device supports 4x, so the frame's views render with the project's count.
        CHECK(editor_test::rendered_msaa_sample_count(editor, view) == 4);

        (void) editor.ok("history.undo");
        editor.pump(1);
        CHECK(instance.anti_aliasing() == engineDefault);
        CHECK(editor_test::rendered_msaa_sample_count(editor, view) == 1);

        (void) editor.ok("history.redo");
        editor.pump(1);
        CHECK(instance.anti_aliasing() == edited);
        // The target belongs to this editor's renderer: it goes before the editor does.
        view.release();
    }

    TEST_CASE("project.set_settings - msaa_sample_count 3 is INVALID_ARGS naming "
              "rendering/defaults/anti_aliasing/msaa_sample_count") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        renderer::renderer &instance = renderer_of(editor);
        editor.pump(1);
        const renderer::anti_aliasing_settings before = instance.anti_aliasing();
        REQUIRE(before.msaaSampleCount == 2);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string fileBefore = editor_test::read_text_file(file);
        const usize undoBefore = editor.context().undo().size();
        // 3 lies inside the reflected [1, 8] but is not a sample count; 0 and 16 lie outside it.
        u32 samples = 0;
        SUBCASE("3") {
            samples = 3;
        }
        SUBCASE("0") {
            samples = 0;
        }
        SUBCASE("16") {
            samples = 16;
        }
        CAPTURE(samples);
        const protocol_response response = editor.send(
          "project.set_settings",
          defaults_patch(core::json::object({
            {"anti_aliasing", core::json::object({{"msaa_sample_count", samples}})},
          }))
        );
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          response.errorMessage.find("rendering/defaults/anti_aliasing/msaa_sample_count") != std::string::npos,
          response.errorMessage
        );
        CHECK(editor_test::read_text_file(file) == fileBefore);
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK(instance.anti_aliasing() == before);
        editor.pump(1);
        CHECK(instance.anti_aliasing() == before);
    }

    TEST_CASE("regression - code sweep W3-AA-L5-EDITOR-LIVE project.set_settings with the legacy "
              "rendering.anti_aliasing spelling applies live") {
        // The push reads the parsed project, which has moved the legacy member into rendering.defaults; the merged
        // document before the parse still holds it under rendering.anti_aliasing, where no renderer reads it.
        editor_test::headless_editor editor(editor_test::offscreen_options({}));
        renderer::renderer &instance = renderer_of(editor);
        editor.pump(1);
        REQUIRE(instance.anti_aliasing().msaaSampleCount == 1);

        (void) editor.ok("project.set_settings", legacy_anti_aliasing_patch(4));
        editor.pump(1);
        CHECK(instance.anti_aliasing().msaaSampleCount == 4);
        // The file is saved with the group in its new home only.
        const core::json::document rendering = rendering_on_disk(editor);
        CHECK(rendering.root()["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 4);
        CHECK_FALSE(rendering.root().contains("anti_aliasing"));

        (void) editor.ok("history.undo");
        editor.pump(1);
        CHECK(instance.anti_aliasing().msaaSampleCount == 1);
    }

    TEST_CASE("project.set_settings - during play changes the project's anti-aliasing below a script override") {
        editor_test::headless_editor editor(editor_test::offscreen_options({}));
        renderer::renderer &instance = renderer_of(editor);
        editor.pump(1);
        (void) editor.ok("play.start");
        // What the setter of a script's Rendering.AntiAliasing does.
        const renderer::anti_aliasing_settings scripted = {8, renderer::post_anti_aliasing::NONE, 0.75f};
        instance.set_anti_aliasing(scripted);

        (void) editor.ok(
          "project.set_settings",
          defaults_patch(core::json::object({{"anti_aliasing", core::json::object({{"msaa_sample_count", 2}})}}))
        );
        editor.pump(1);
        // The project's group changed under the override, which still wins while the session lasts.
        CHECK(live_render_defaults(editor).antiAliasing.msaaSampleCount == 2);
        CHECK(instance.anti_aliasing() == scripted);

        (void) editor.ok("play.stop");
        editor.pump(1);
        // The override ended with the session and the edit, kept by play.stop, renders.
        CHECK(instance.anti_aliasing().msaaSampleCount == 2);
        CHECK(rendering_on_disk(editor).root()["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 2);
    }

    TEST_CASE("regression - code sweep R2-LEGACY-AA-REFUSED project.set_settings with the legacy "
              "rendering.anti_aliasing spelling on a project holding rendering.defaults.anti_aliasing is INVALID_ARGS "
              "naming rendering.defaults.anti_aliasing") {
        // Owner Q2 B changed the behaviour this case pinned (success, the legacy member dropped with a WARN): the
        // request is refused before project::parse, so nothing is saved, recorded or pushed.
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        renderer::renderer &instance = renderer_of(editor);
        editor.pump(1);
        REQUIRE(instance.anti_aliasing().msaaSampleCount == 2);
        const std::filesystem::path file = editor.project_directory() / "project.cnjr";
        const std::string fileBefore = editor_test::read_text_file(file);
        const usize undoBefore = editor.context().undo().size();
        const u64 revision = defaults_revision(editor);

        editor.log().clear();
        const protocol_response refused = editor.send("project.set_settings", legacy_anti_aliasing_patch(4));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK_MESSAGE(
          refused.errorMessage.find("rendering.defaults.anti_aliasing") != std::string::npos,
          refused.errorMessage
        );
        CHECK_MESSAGE(refused.errorMessage.find("msaa_sample_count") != std::string::npos, refused.errorMessage);
        for (const std::string &message : editor.log().messages(core::log_level::WARN)) {
            CAPTURE(message);
            CHECK(message.find(LEGACY_DROPPED_WARN) == std::string::npos);
        }
        CHECK(editor_test::read_text_file(file) == fileBefore);
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK(defaults_revision(editor) == revision);
        editor.pump(1);
        CHECK(instance.anti_aliasing().msaaSampleCount == 2);

        SUBCASE("a patch that also removes rendering.defaults.anti_aliasing migrates") {
            // {"rendering": {"anti_aliasing": {"msaa": 4}, "defaults": {"anti_aliasing": null}}}: the merged document
            // no longer holds the new key, so parse moves the legacy one into it.
            const core::json::document rendering = core::json::object({
              {"anti_aliasing", core::json::object({{"msaa", 4}})},
              {"defaults", core::json::object({{"anti_aliasing", nullptr}})},
            });
            (void) editor.ok(
              "project.set_settings",
              core::json::object({{"settings", core::json::object({{"rendering", rendering}})}})
            );
            editor.pump(1);
            CHECK(instance.anti_aliasing().msaaSampleCount == 4);
            const core::json::document onDisk = rendering_on_disk(editor);
            CHECK(onDisk.root()["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 4);
            CHECK_FALSE(onDisk.root().contains("anti_aliasing"));

            (void) editor.ok("history.undo");
            editor.pump(1);
            CHECK(instance.anti_aliasing().msaaSampleCount == 2);
        }
    }

#endif
}
