#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/commands/prefab_draft.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>

using namespace conjure;

namespace prefab_draft_test {

    constexpr std::string_view SAVE = "test.save_draft";

    [[nodiscard]] scene::prefab_file part(std::string_view name, u64 number) {
        scene::prefab_file file = {};
        file.name = name;
        scene::file_entity root = {};
        root.guid = core::uuid(1, number);
        root.components = core::json::object({{"conjure.scene.name", core::json::object({{"value", name}})}});
        file.entities.push_back(std::move(root));
        return file;
    }

    [[nodiscard]] core::uuid import_file(editor_test::headless_editor &host, const scene::prefab_file &file) {
        const std::string path = file.name + ".prefab.json";
        const auto written = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(written);
        editor_test::write_file_with_folders(host.project_directory() / "assets" / path, "  " + written.value());
        const auto imported = host.ok("asset.import", core::json::object({{"source", path}}));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        return *id;
    }

    [[nodiscard]] scene::prefab_file containing(std::string_view name, u64 number, const core::uuid &inner) {
        auto file = part(name, number);
        scene::file_instance copy = {};
        copy.guid = core::uuid(1, number + 1);
        copy.prefab = inner;
        copy.name = "Copy";
        copy.place.parent.ids.push_back(file.entities.front().guid);
        copy.place.order = scene::ORDER_STEP;
        file.instances.push_back(std::move(copy));
        return file;
    }

    struct document {
        ecs::world world;
        scene::scene source;
        scene::prefab_draft draft = {};
        ecs::entity root = {};

        document(editor::editor_context &context, const core::uuid &id) :
            world(context.components()),
            source(world, context.assets()) {
            auto opened = editor::support::open_prefab_draft(context, id);
            CONJURE_REQUIRE_OK(opened);
            draft = std::move(opened).value();
            source.set_name(draft.kept.file.name);
            CONJURE_REQUIRE_OK(source.instantiate_archive(
              draft.tree->archive, 1, {.guids = scene::guid_policy::KEEP}, std::span(&root, 1)
            ));
        }
    };

    // Exercise the project dispatcher and its actual history commands before the workspace exposes Save.
    struct wheel_editor {
        editor_test::headless_editor host;
        editor::editor_context &context = host.context();
        std::filesystem::path path = host.project_directory() / "assets/Wheel.prefab.json";
        core::uuid id = import_file(host, part("Wheel", 10));
        std::string before = editor_test::read_text_file(path);
        document wheel{context, id};

        explicit wheel_editor(bool withScene = true) :
            host({.withScene = withScene}) {
            editor::command_descriptor save = {};
            save.name = SAVE;
            save.flags = editor::command_flags::MUTATES | editor::command_flags::ON_DISK;
            save.handler = [this](editor::command_invocation &invocation) {
                return editor::support::save_prefab_draft(invocation, wheel.source, wheel.draft);
            };
            CONJURE_REQUIRE_OK(context.registry().add(std::move(save)));
        }

        void rename(std::string_view name) {
            CONJURE_REQUIRE_OK(wheel.source.set_name(wheel.root, core::string_id(name)));
        }

        [[nodiscard]] std::string save(std::string_view name) {
            rename(name);
            (void) host.ok(SAVE);
            const auto bytes = editor_test::read_text_file(path);
            CHECK(bytes == wheel.draft.bytes);
            const auto parsed = core::json::document::parse(bytes);
            CONJURE_REQUIRE_OK(parsed);
            const auto written = scene::read_prefab_file(parsed.value().root(), "Wheel");
            CONJURE_REQUIRE_OK(written);
            REQUIRE(written.value().entities.size() == 1);
            const auto &root = written.value().entities.front();
            CHECK(root.guid == core::uuid(1, 10));
            CHECK(root.components.root()["conjure.scene.name"]["value"].as_string() == name);
            return bytes;
        }
    };
}

TEST_SUITE("editor/prefab_draft") {
    using namespace prefab_draft_test;

    TEST_CASE("prefab draft - two saves without a level undo and redo the exact files independently") {
        wheel_editor edit(false);
        const auto count = edit.context.undo().size();
        CHECK(edit.before == edit.wheel.draft.bytes);
        (void) edit.host.ok(SAVE);
        CHECK(edit.context.undo().size() == count);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        const auto first = edit.save("One");
        const auto second = edit.save("Two");
        (void) edit.host.ok(SAVE);
        CHECK(edit.context.undo().size() == count + 2);
        edit.rename("Unpublished");
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == first);
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(edit.path) == first);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(edit.path) == second);
        CHECK(edit.wheel.source.name_of(edit.wheel.root).view() == "Unpublished");
        CHECK_FALSE(edit.context.has_scene());
    }

    TEST_CASE("prefab draft - save after a move follows the asset and leaves the dirty scene alone") {
        wheel_editor edit;
        const auto guid = core::uuid::parse(edit.host.create_entity("Unsaved")).value();
        edit.context.selection().set(std::span(&guid, 1));
        edit.context.selection().rebuild(edit.context.scene());
        const auto moves = core::json::array({core::json::object({
          {"from", "assets://Wheel.prefab.json"}, {"to", "assets://Tyre.prefab.json"}
        })});
        (void) edit.host.ok("asset.move", core::json::object({{"moves", moves}}));
        const auto original = edit.path;
        edit.path = original.parent_path() / "Tyre.prefab.json";
        const auto before = edit.context.write_scene();
        CONJURE_REQUIRE_OK(before);
        const auto count = edit.context.undo().size();
        (void) edit.save("Tyre");
        CHECK_FALSE(std::filesystem::exists(original));
        CHECK(edit.context.undo().size() == count + 1);
        CHECK(edit.context.unsaved_file_lines().empty());
        CHECK(edit.context.scene_dirty());
        CHECK(edit.context.write_scene().value() == before.value());
        CHECK(edit.context.selection().contains(guid));
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        CHECK(edit.context.write_scene().value() == before.value());
        CHECK(edit.context.scene_dirty());
    }

    TEST_CASE("prefab draft - stale bytes, a replacement or a generated model cannot be overwritten") {
        wheel_editor edit;
        edit.rename("My edit");
        const auto count = edit.context.undo().size();
        std::string expected = edit.before;
        auto code = editor::protocol_error_code::STALE_STATE;
        SUBCASE("the source changed without a watcher tick") {
            expected += "\n";
            editor_test::write_file_with_folders(edit.path, expected);
        }
        SUBCASE("identical bytes now belong to a different asset") {
            auto meta = edit.context.asset_database()->read_meta(edit.id);
            CONJURE_REQUIRE_OK(meta);
            meta.value().id = core::uuid(2, 55);
            auto sidecar = edit.path;
            sidecar += ".meta";
            editor_test::write_file_with_folders(sidecar, assets::serialize_asset_meta(meta.value()));
        }
        SUBCASE("the model took ownership after opening") {
            auto &database = CONJURE_REQUIRE_NOT_NULL(edit.context.asset_database());
            auto meta = database.read_meta(edit.id);
            CONJURE_REQUIRE_OK(meta);
            meta.value().unknown.set("modelPrefab", core::json::object({{"prefab", edit.id.to_string()}}));
            CONJURE_REQUIRE_OK(database.write_meta(edit.id, meta.value()));
            code = editor::protocol_error_code::NOT_AVAILABLE;
        }
        CHECK(edit.host.fail(SAVE) == code);
        CHECK(editor_test::read_text_file(edit.path) == expected);
        CHECK(edit.wheel.draft.bytes == edit.before);
        CHECK(edit.wheel.source.name_of(edit.wheel.root).view() == "My edit");
        CHECK(edit.context.undo().size() == count);
    }

    TEST_CASE("prefab draft - Save refuses an unrecordable source even with permission to skip Undo") {
        wheel_editor edit;
        edit.rename("Oversize");
        edit.context.undo().set_size_limit(64);
        const auto count = edit.context.undo().size();
        editor::protocol_request request = {};
        request.command = SAVE;
        request.args = core::json::document::object();
        request.clientId = edit.host.client_id();
        request.allowUnrecorded = true;
        const auto refused = edit.context.dispatcher().dispatch(request);
        REQUIRE(refused.has_value());
        CHECK_FALSE(refused->ok);
        CHECK(refused->errorCode == editor::protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        CHECK(edit.wheel.draft.bytes == edit.before);
        CHECK(edit.context.undo().size() == count);
    }

    TEST_CASE("prefab draft - Save checks for a new cycle in a dependency before the watcher sees it") {
        wheel_editor edit;
        const auto carId = import_file(edit.host, containing("Car", 20, edit.id));
        document car(edit.context, carId);
        const auto before = car.draft.bytes;
        CONJURE_REQUIRE_OK(car.source.set_name(car.root, core::string_id("Van")));
        const auto changed = scene::write_prefab_file(containing("Wheel", 10, carId));
        CONJURE_REQUIRE_OK(changed);
        editor_test::write_file_with_folders(edit.path, changed.value());
        const auto count = edit.context.undo().size();
        const auto args = core::json::document::object();
        const auto values = args.root();
        editor::command_invocation request{edit.context, values, 0, {}, core::json::document::object()};
        const auto result = editor::support::save_prefab_draft(request, car.source, car.draft);
        REQUIRE_FALSE(result.has_value());
        CONJURE_CHECK_ERROR(result, editor::protocol_error_code::INVALID_ARGS);
        CHECK(result.get_error().message().find("itself") != std::string_view::npos);
        CHECK(car.draft.bytes == before);
        CHECK(editor_test::read_text_file(edit.path.parent_path() / "Car.prefab.json") == before);
        CHECK(edit.context.undo().size() == count);
    }

    TEST_CASE("prefab draft - an older saved holder converts in the same step without taking unsaved edits") {
        wheel_editor edit;
        (void) edit.host.ok("prefab.instantiate", core::json::object({{"prefab", edit.id.to_string()}}));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(edit.context.scene(), out));
        const auto holder = edit.path.parent_path() / "Old.scene.json";
        const std::string older = out.finish();
        editor_test::write_file_with_folders(holder, older);
        (void) edit.host.ok("asset.import", core::json::object({{"source", "Old.scene.json"}}));
        (void) edit.host.create_entity("Not on disk");
        const auto count = edit.context.undo().size();
        const auto after = edit.save("New");
        const auto converted = editor_test::read_text_file(holder);
        const auto parsed = core::json::document::parse(converted);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION);
        CHECK(converted.find("Not on disk") == std::string::npos);
        CHECK(edit.context.undo().size() == count + 1);
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(holder) == older);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(holder) == converted);
        CHECK(editor_test::read_text_file(edit.path) == after);
    }
}
