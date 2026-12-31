#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/scene_autosave.h"

#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/editor_context.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// editor_context::write_scene: every way the editor writes the open scene (Save, Save As, the autosave's copy, a
// recovered scene's Save) says what the scene's text said and no entity shows. The level of these cases holds a copy
// of a prefab whose file is missing, and says one thing about a part inside it. Only the kept text can say that
// again: an editor that wrote from the entities alone lost it with the first save.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view LEVEL = "assets://scenes/level.scene.json";
    constexpr std::string_view OTHER = "assets://scenes/other.scene.json";

    [[nodiscard]] core::uuid part(u64 number) {
        return core::uuid(0x1D00000000000000ull, number);
    }

    // What the level says about the rim of its car's wheel.
    [[nodiscard]] scene::prefab_path rim() {
        scene::prefab_path path = {};
        path.ids = {part(20), part(11), part(2)};
        return path;
    }

    /// <summary>
    /// A version 2 level: a copy (20) of a prefab that no file of the project is, and a value for a part inside it.
    /// </summary>
    [[nodiscard]] std::string level_text() {
        scene::prefab_file file = {};
        file.kind = scene::prefab_file_kind::SCENE;
        file.name = "level";
        scene::file_instance car = {};
        car.guid = part(20);
        car.prefab = core::uuid(0xA55E700000000000ull, 2);
        car.name = "car";
        car.place.order = 1024;
        file.instances.push_back(std::move(car));
        scene::file_change change = {};
        change.part = rim();
        auto value = core::json::document::parse(R"({"test.speed":{"set":{"value":9.0}}})");
        CONJURE_REQUIRE_OK(value);
        change.components = std::move(value).value();
        file.changes.push_back(std::move(change));
        const core::result<std::string> text = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(text);
        return text.value();
    }

    [[nodiscard]] std::filesystem::path scene_file(const editor_test::headless_editor &editor, std::string_view name) {
        return editor.project_directory() / "assets" / "scenes" / (std::string(name) + ".scene.json");
    }

    [[nodiscard]] scene::prefab_file read(const std::filesystem::path &file) {
        const std::string text = editor_test::read_text_file(file);
        const auto parsed = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(parsed);
        // A text from before version 2 is refused here, which is what a save that lost the kept text writes.
        core::result<scene::prefab_file> made = scene::read_prefab_file(parsed.value().root(), "level");
        CONJURE_REQUIRE_OK(made);
        return std::move(made).value();
    }

    /// <summary>
    /// The file still says the one thing about the rim, and holds 'own' parts of its own.
    /// </summary>
    void check_keeps_the_rim(const std::filesystem::path &file, usize own) {
        const scene::prefab_file saved = read(file);
        CHECK(saved.version == scene::NESTED_FORMAT_VERSION);
        CHECK(saved.instances.size() == 1);
        CHECK(saved.entities.size() == own);
        REQUIRE(saved.changes.size() == 1);
        CHECK(saved.changes[0].part == rim());
        CHECK(saved.changes[0].components.root()["test.speed"]["set"]["value"].as_f64() == 9.0);
    }

    /// <summary>
    /// An editor with the level open, as its file says it.
    /// </summary>
    void open_level(editor_test::headless_editor &editor) {
        // The prefab is missing, and the loader says so.
        editor.log().allow_errors();
        editor_test::write_file_with_folders(scene_file(editor, "level"), level_text());
        (void) editor.ok("scene.open", core::json::object({{"path", LEVEL}, {"discard", true}}));
    }

    [[nodiscard]] scene_autosave &begin_session(editor_test::headless_editor &editor) {
        scene_autosave::begin(editor.context());
        return CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(editor.context()));
    }
}

TEST_SUITE("editor/scene_text") {

    TEST_CASE("scene.open - the editor keeps what the scene's text says beside its entities") {
        editor_test::headless_editor editor = {};
        // A scene that was never a file has a text of today that says nothing yet.
        const auto says_nothing = [&editor]() {
            const std::shared_ptr<const scene::scene_text> fresh = editor.context().kept_scene_text();
            REQUIRE(fresh != nullptr);
            CHECK(fresh->file.version == scene::NESTED_FORMAT_VERSION);
            CHECK(fresh->file.entities.empty());
            CHECK(fresh->file.instances.empty());
            CHECK(fresh->file.changes.empty());
        };
        says_nothing();
        open_level(editor);
        const std::shared_ptr<const scene::scene_text> kept = editor.context().kept_scene_text();
        REQUIRE(kept != nullptr);
        CHECK(kept->file.version == scene::NESTED_FORMAT_VERSION);
        REQUIRE(kept->file.changes.size() == 1);
        CHECK(kept->file.changes[0].part == rim());

        SUBCASE("a new scene keeps none of it") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Fresh"}}));
            says_nothing();
        }
        SUBCASE("nor does a closed one") {
            (void) editor.ok("scene.close");
            CHECK(editor.context().kept_scene_text() == nullptr);
        }
    }

    TEST_CASE("scene.save - what a scene says about a copy whose prefab is missing stays in its file") {
        editor_test::headless_editor editor = {};
        open_level(editor);
        (void) editor.create_entity("Lamp");

        SUBCASE("Save") {
            (void) editor.ok("scene.save");
            check_keeps_the_rim(scene_file(editor, "level"), 1);
            // What the save kept is what the next one is written from.
            (void) editor.create_entity("Desk");
            (void) editor.ok("scene.save");
            check_keeps_the_rim(scene_file(editor, "level"), 2);
        }
        SUBCASE("Save As") {
            (void) editor.ok("scene.save_as", core::json::object({{"path", OTHER}}));
            check_keeps_the_rim(scene_file(editor, "other"), 1);
            check_keeps_the_rim(scene_file(editor, "level"), 0);
            (void) editor.create_entity("Desk");
            (void) editor.ok("scene.save");
            check_keeps_the_rim(scene_file(editor, "other"), 2);
        }
    }

    TEST_CASE("scene_autosave - a copy says what the scene's text said, and so does the scene recovered from it") {
        editor_test::headless_editor editor = {};
        open_level(editor);
        scene_autosave &interrupted = begin_session(editor);
        (void) editor.create_entity("Unsaved");
        interrupted.tick(editor.context(), true);
        // Destroyed without retire(), so the file stays and its lock goes, as when the process dies.
        (void) scene_autosave::detach(editor.context());
        (void) editor.ok("scene.open", core::json::object({{"path", LEVEL}, {"discard", true}}));

        scene_autosave &autosave = begin_session(editor);
        const auto &offer = CONJURE_REQUIRE_NOT_NULL(autosave.offer());
        CHECK(offer.format == scene::NESTED_FORMAT_VERSION);
        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        const std::shared_ptr<const scene::scene_text> kept = editor.context().kept_scene_text();
        REQUIRE(kept != nullptr);
        REQUIRE(kept->file.changes.size() == 1);
        CHECK(kept->file.changes[0].part == rim());
        CHECK(kept->file.entities.size() == 1);

        SUBCASE("saved to its file") {
            (void) editor.ok("scene.save");
            check_keeps_the_rim(scene_file(editor, "level"), 1);
            (void) editor.create_entity("Desk");
            (void) editor.ok("scene.save");
            check_keeps_the_rim(scene_file(editor, "level"), 2);
        }
        SUBCASE("saved under a new name") {
            (void) editor.ok("scene.save_as", core::json::object({{"path", OTHER}}));
            check_keeps_the_rim(scene_file(editor, "other"), 1);
            (void) editor.create_entity("Desk");
            (void) editor.ok("scene.save");
            check_keeps_the_rim(scene_file(editor, "other"), 2);
        }
    }

    TEST_CASE("scene_autosave - a copy in another format than the saved file has only its own size") {
        editor_test::headless_editor editor = {};
        // The saved file is from before version 2: written by hand, as the editor writes today's form.
        (void) editor.create_entity("Sky");
        (void) editor.ok("scene.save_as", core::json::object({{"path", LEVEL}}));
        const std::string saved = editor.serialised_scene();
        editor_test::write_file_with_folders(scene_file(editor, "level"), saved);
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        scene_autosave::recovery copy = {};
        copy.path = LEVEL;
        copy.size = saved.size() + 310;

        SUBCASE("the copy is a version 2 text: the two say the same in different ways") {
            copy.format = scene::NESTED_FORMAT_VERSION;
            CHECK(scene_autosave::size_text(editor.context(), copy).find("than the saved file") == std::string::npos);
            copy.size = saved.size();
            CHECK(scene_autosave::size_text(editor.context(), copy).find("the same") == std::string::npos);
        }
        SUBCASE("the copy has the file's format: the sizes are compared") {
            copy.format = scene::SCENE_FORMAT_VERSION;
            CHECK(scene_autosave::size_text(editor.context(), copy).find("310 bytes more") != std::string::npos);
        }
    }

    TEST_CASE("editor - a startup scene the engine loaded is saved with what its text said") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = R"("startup_scene": "scenes/level.scene.json")";
        options.beforeStart = [](const std::filesystem::path &project) {
            editor_test::write_file_with_folders(project / "assets" / "scenes" / "level.scene.json", level_text());
        };
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        REQUIRE(editor.context().has_scene());
        REQUIRE(editor.context().scene_path() == LEVEL);
        // The engine loaded the scene from its asset, which keeps no text: the editor read the file for it.
        const std::shared_ptr<const scene::scene_text> kept = editor.context().kept_scene_text();
        REQUIRE(kept != nullptr);
        CHECK(kept->file.changes.size() == 1);

        (void) editor.create_entity("Lamp");
        (void) editor.ok("scene.save");
        check_keeps_the_rim(scene_file(editor, "level"), 1);
    }
}
