#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/commands/prefab_draft.h"
#include "editor/core/commands/prefab_files.h"
#include "editor/core/commands/script_files.h"
#include "editor/core/commands/starting_objects.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/prefab_view.h"
#include "editor/core/scene_autosave.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/scene_assets.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
#endif

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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
        editor::scene_assets assets = {};
        editor::selection_set selection = {};
        editor::draft_watch watch = {};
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
            watch = context.prefab_following().watch_draft(draft);
            source.set_name(draft.kept.file.name);
            const auto made = source.instantiate_archive(
              draft.tree->archive, 1, {.guids = scene::guid_policy::KEEP}, std::span(&root, 1)
            );
            CONJURE_REQUIRE_OK(made);
            assets.attach(context.assets(), context.asset_database());
            assets.hold(made.value().assetIds);
        }

        [[nodiscard]] bool follow(editor::prefab_follow &following) {
            const auto result = following.tick_draft(watch, draft, source, assets, selection);
            CONJURE_REQUIRE_OK(result);
            return result.value();
        }
    };

    [[nodiscard]] core::json::document local(
      editor::editor_context &context,
      std::string_view name,
      core::json::document args = core::json::document::object(),
      bool expected = true
    ) {
        auto &front = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const editor::prefab_target target(context, front.address());
        REQUIRE(static_cast<bool>(target));
        editor::protocol_request request = {};
        request.command = name;
        request.args = std::move(args);
        auto result = context.dispatcher().dispatch(request);
        REQUIRE(result.has_value());
        CAPTURE(name);
        REQUIRE(result->ok == expected);
        return std::move(result->result);
    }

    [[nodiscard]] core::json::document named(std::string_view id, std::string_view name) {
        return core::json::object({{"entity", id}, {"name", name}});
    }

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

        void add_rim() {
            CONJURE_REQUIRE_OK(wheel.source.create_entity(core::string_id("Rim"), wheel.root));
            (void) host.ok(SAVE);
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

    [[nodiscard]] editor::protocol_response send_to(
      wheel_editor &edit,
      u64 token,
      std::string_view name,
      core::json::document args = core::json::document::object()
    ) {
        editor::protocol_request request = {};
        request.command = name;
        request.document = token;
        request.args = std::move(args);
        auto parsed = editor::parse_request(editor::serialise(request));
        CONJURE_REQUIRE_OK(parsed);
        REQUIRE(parsed.value().document == token);
        parsed.value().clientId = edit.host.client_id();
        auto response = edit.context.dispatcher().dispatch(parsed.value());
        REQUIRE(response.has_value());
        CAPTURE(name);
        CAPTURE(response->errorMessage);
        return std::move(*response);
    }

    TEST_CASE("prefab agents - a document is a positive wire token beside cmd, never a batch child override") {
        for (const auto invalid : {"null", "0", "-4", "2.5", "true", R"("2")"}) {
            CAPTURE(invalid);
            const auto line = std::string(R"({"cmd":"entity.create","document":)") + invalid + "}";
            CONJURE_CHECK_ERROR(editor::parse_request(line), editor::protocol_error_code::INVALID_REQUEST);
        }
        wheel_editor edit;
        const auto id = core::uuid(1, 10).to_string();
        const auto opened = edit.host.ok("prefab.open", core::json::object({{"prefab", edit.id.to_string()}}));
        const auto token = opened.root()["document"].as_u64();
        REQUIRE(token > 0);
        const auto state = edit.host.ok("editor.state");
        CHECK(state.root()["document"].as_u64() == token);
        CHECK(state.root()["prefab"]["uuid"].as_string() == edit.id.to_string());
        CHECK(state.root()["prefab"]["name"].as_string() == "Wheel");
        CHECK_FALSE(state.root()["prefab"]["dirty"].as_bool(true));
        const auto rename = core::json::object({{"cmd", "entity.rename"}, {"args", named(id, "Tyre")}});
        const auto batch = core::json::object({{"commands", core::json::array({rename})}});
        CHECK(edit.host.fail("editor.batch", batch) == editor::protocol_error_code::BUSY);
        auto misdirected = rename;
        misdirected.set("document", token + 1);
        CHECK_FALSE(send_to(edit, token, "editor.batch", core::json::object({
          {"commands", core::json::array({rename, misdirected})}
        })).ok);
        auto &view = CONJURE_REQUIRE_NOT_NULL(edit.context.viewed_prefab());
        CHECK(view.scene.name_of(view.root).view() == "Wheel");
        CHECK_FALSE(view.dirty);
        CHECK_FALSE(send_to(edit, token, "scene.save").ok);
        CHECK_FALSE(send_to(edit, token, "asset.import", core::json::object({{"source", "Wheel.prefab.json"}})).ok);
        CHECK_FALSE(send_to(edit, token, "editor.begin_transaction", core::json::object({{"label", "x"}})).ok);
        REQUIRE(send_to(edit, token, "editor.batch", batch).ok);
        CHECK(view.scene.name_of(view.root).view() == "Tyre");
        REQUIRE(send_to(edit, token, "history.undo").ok);
        CHECK_FALSE(view.dirty);
        REQUIRE(send_to(edit, token, "history.redo").ok);
        CHECK(view.dirty);
        CHECK_FALSE(view.humanEdits);
        CHECK(edit.host.fail("prefab.save") == editor::protocol_error_code::STALE_STATE);
        CHECK_FALSE(send_to(edit, token, "prefab.close").ok);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        const auto steps = edit.context.undo().size();
        REQUIRE(send_to(edit, token, "prefab.save").ok);
        CHECK_FALSE(view.dirty);
        CHECK(edit.context.undo().size() == steps + 1);
        CHECK(editor_test::read_text_file(edit.path) != edit.before);
        REQUIRE(send_to(edit, token, "prefab.close").ok);
        CHECK_FALSE(edit.context.viewed_prefab());
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
    }

    TEST_CASE("prefab agents - inner Apply uses project history while Revert stays in the outer draft") {
        wheel_editor edit;
        edit.add_rim();
        const auto parked = edit.host.create_entity("Parked");
        const auto car = import_file(edit.host, containing("Car", 20, edit.id));
        const auto path = edit.host.project_directory() / "assets/Car.prefab.json";
        const auto carBefore = editor_test::read_text_file(path);
        const auto wheelBefore = editor_test::read_text_file(edit.path);
        const auto steps = edit.context.undo().size();
        CONJURE_REQUIRE_OK(edit.context.open_prefab(car));
        auto &view = CONJURE_REQUIRE_NOT_NULL(edit.context.viewed_prefab());
        const auto token = view.token;
        const auto copies = view.scene.tree().children_of(view.root);
        REQUIRE(copies.size() == 1);
        const auto root = copies.front();
        const auto parts = view.scene.tree().children_of(root);
        REQUIRE(parts.size() == 1);
        const auto rim = parts.front();
        const auto wheel = view.scene.guid_of(root).value().to_string();
        const auto inner = core::json::object({{"entity", wheel}});
        const auto rename = named(view.scene.guid_of(rim).value().to_string(), "Brass");
        REQUIRE(send_to(edit, token, "entity.rename", rename).ok);
        const auto shown = send_to(edit, token, "prefab.changes", inner);
        REQUIRE(shown.ok);
        auto row = inner;
        for (const auto line : shown.result.root()["changes"]) {
            if (line["copy"].as_string() == "Brass") {
                row.set("change", line["key"]);
            }
        }
        REQUIRE(row.root().contains("change"));
        const auto draftSteps = view.history.size();
        CHECK_FALSE(edit.host.send("prefab.apply", row).ok);
        CHECK_FALSE(edit.host.send("prefab.revert", row).ok);
        REQUIRE(send_to(edit, token, "prefab.revert", row).ok);
        CHECK(view.history.size() == draftSteps + 1);
        CHECK(view.scene.name_of(rim).view() == "Rim");
        CHECK(edit.context.undo().size() == steps);
        CHECK(editor_test::read_text_file(edit.path) == wheelBefore);
        REQUIRE(send_to(edit, token, "history.undo").ok);
        CHECK(view.scene.name_of(rim).view() == "Brass");
        const auto cursor = view.history.cursor();
        SUBCASE("single row") {
            REQUIRE(send_to(edit, token, "prefab.apply", row).ok);
        }
        SUBCASE("all changes on this wheel") {
            REQUIRE(send_to(edit, token, "prefab.apply", inner).ok);
        }
        CHECK(view.history.cursor() == cursor);
        CHECK(edit.context.undo().size() == steps + 1);
        CHECK(view.scene.name_of(rim).view() == "Brass");
        CHECK(view.scene.name_of(root).view() == "Copy");
        CHECK(view.dirty);
        const auto joined = send_to(edit, token, "prefab.changes", inner);
        REQUIRE(joined.ok);
        CHECK(joined.result.root()["overrides"].as_u64(99) == 0);
        const auto published = editor_test::read_text_file(edit.path);
        CHECK(published.find("Brass") != std::string::npos);
        CHECK(published.find("Copy") == std::string::npos);
        CHECK(editor_test::read_text_file(path) == carBefore);
        REQUIRE(send_to(edit, token, "prefab.close", core::json::object({{"discard", true}})).ok);
        CHECK(editor_test::read_text_file(edit.path) == published);
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == wheelBefore);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(edit.path) == published);
        CHECK(editor_test::read_text_file(path) == carBefore);
        const auto level = edit.host.ok("entity.get", core::json::object({{"entity", parked}}));
        CHECK(level.root()["name"].as_string() == "Parked");
    }

    TEST_CASE("prefab agents - a failed inner row import restores the source and closed level before retry") {
        wheel_editor edit;
        edit.add_rim();
        auto &context = edit.context;
        (void) edit.host.ok("prefab.instantiate", core::json::object({{"prefab", edit.id.to_string()}}));
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(context.scene(), out));
        const auto holder = edit.path.parent_path() / "Old.scene.json";
        const auto older = out.finish();
        editor_test::write_file_with_folders(holder, older);
        (void) edit.host.ok("asset.import", core::json::object({{"source", "Old.scene.json"}}));
        const auto car = import_file(edit.host, containing("Car", 20, edit.id));
        const auto parent = edit.path.parent_path() / "Car.prefab.json";
        const auto carBefore = editor_test::read_text_file(parent);
        const auto wheelBefore = editor_test::read_text_file(edit.path);
        const auto steps = context.undo().cursor();
        CONJURE_REQUIRE_OK(context.open_prefab(car));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto token = view.token;
        const auto wheels = view.scene.tree().children_of(view.root);
        REQUIRE(wheels.size() == 1);
        const auto wheel = wheels.front();
        const auto parts = view.scene.tree().children_of(wheel);
        REQUIRE(parts.size() == 1);
        const auto rim = parts.front();
        const auto rename = named(view.scene.guid_of(rim).value().to_string(), "Brass");
        REQUIRE(send_to(edit, token, "entity.rename", rename).ok);
        const auto draftSteps = view.history.cursor();
        auto args = core::json::object({{"entity", view.scene.guid_of(wheel).value().to_string()}});
        const auto list = send_to(edit, token, "prefab.changes", args);
        REQUIRE(list.ok);
        const auto row = list.result.root()["changes"][0];
        REQUIRE(row["copy"].as_string() == "Brass");
        args.set("change", row["key"]);

        // The old level and Wheel have both been replaced when the cache refuses the import.
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        auto &files = cache.vfs();
        const auto blocked = cache.blob_path(edit.id);
        CONJURE_REQUIRE_OK(files.remove(blocked));
        CONJURE_REQUIRE_OK(files.create_directories(blocked));
        edit.host.log().allow_errors();
        const auto refused = send_to(edit, token, "prefab.apply", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == editor::protocol_error_code::IO_ERROR);
        CHECK_FALSE(database.last_import(edit.id).failure.empty());
        CHECK(editor_test::read_text_file(holder) == older);
        CHECK(editor_test::read_text_file(edit.path) == wheelBefore);
        CHECK(editor_test::read_text_file(parent) == carBefore);
        CHECK(view.history.cursor() == draftSteps);
        CHECK(view.scene.name_of(rim).view() == "Brass");
        CHECK(context.undo().cursor() == steps);

        CONJURE_REQUIRE_OK(files.remove(blocked));
        CONJURE_REQUIRE_OK(editor::filing::import_files(context, std::span(&edit.id, 1)));
        CHECK(database.last_import(edit.id).failure.empty());
        REQUIRE(send_to(edit, token, "prefab.apply", args).ok);
        const auto converted = editor_test::read_text_file(holder);
        const auto saved = editor_test::read_text_file(edit.path);
        CHECK(converted != older);
        CHECK(saved.find("Brass") != std::string::npos);
        CHECK(editor_test::read_text_file(parent) == carBefore);
        CHECK(view.history.cursor() == draftSteps);
        CHECK(context.undo().cursor() == steps + 1);
        REQUIRE(send_to(edit, token, "prefab.close", core::json::object({{"discard", true}})).ok);
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(holder) == older);
        CHECK(editor_test::read_text_file(edit.path) == wheelBefore);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(holder) == converted);
        CHECK(editor_test::read_text_file(edit.path) == saved);
        CHECK(editor_test::read_text_file(parent) == carBefore);
    }

    TEST_CASE("prefab agents - neither a parked nor an expired token can change the foreground or the level") {
        wheel_editor edit;
        const auto spare = import_file(edit.host, part("Spare", 22));
        const auto level = edit.host.create_entity("Parked");
        const auto open = core::json::object({{"prefab", edit.id.to_string()}});
        const auto outer = edit.host.ok("prefab.open", open).root()["document"].as_u64();
        const auto child = core::json::object({{"prefab", spare.to_string()}});
        CHECK(edit.host.fail("prefab.open", child) == editor::protocol_error_code::STALE_STATE);
        const auto nested = send_to(edit, outer, "prefab.open", child);
        REQUIRE(nested.ok);
        const auto inner = nested.result.root()["document"].as_u64();
        REQUIRE(inner != outer);
        const auto stale = editor::protocol_error_code::STALE_STATE;
        CHECK(send_to(edit, outer, "entity.create").errorCode == stale);
        CHECK(send_to(edit, outer, "prefab.close", core::json::object({{"discard", true}})).errorCode == stale);
        CHECK(edit.context.prefab_depth() == 2);
        REQUIRE(send_to(edit, inner, "prefab.close").ok);
        CHECK(send_to(edit, inner, "prefab.save").errorCode == stale);
        REQUIRE(send_to(edit, outer, "prefab.close").ok);
        CHECK(send_to(edit, outer, "entity.rename", named(level, "Changed")).errorCode == stale);
        CHECK(edit.host.ok("entity.get", core::json::object({{"entity", level}})).root()["name"].as_string() ==
          "Parked");
        const auto reopened = edit.host.ok("prefab.open", open);
        CHECK(reopened.root()["document"].as_u64() != outer);
        CHECK(send_to(edit, outer, "entity.create").errorCode == stale);
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(edit.context.viewed_prefab()).dirty);
    }

    TEST_CASE("prefab agents - only a person can save their edits and a dirty close needs explicit discard") {
        wheel_editor edit(false);
        auto &context = edit.context;
        const auto id = core::uuid(1, 10).to_string();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto token = view.token;
        (void) local(context, "entity.rename", named(id, "By hand"));
        REQUIRE(view.humanEdits);
        const auto busy = editor::protocol_error_code::BUSY;
        CHECK(send_to(edit, token, "history.undo").errorCode == busy);
        REQUIRE(send_to(edit, token, "entity.rename", named(id, "More")).ok);
        CHECK(send_to(edit, token, "history.undo", core::json::object({{"count", 2}})).errorCode == busy);
        CHECK(view.scene.name_of(view.root).view() == "More");
        REQUIRE(send_to(edit, token, "history.undo").ok);
        CHECK(view.scene.name_of(view.root).view() == "By hand");
        CHECK(send_to(edit, token, "prefab.save").errorCode == busy);
        CHECK(send_to(edit, token, "prefab.close").errorCode == busy);
        CHECK(send_to(edit, token, "prefab.close", core::json::object({{"discard", false}})).errorCode == busy);
        REQUIRE(context.viewed_prefab() == &view);
        CHECK(view.humanEdits);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        SUBCASE("explicit discard leaves the file") {
            REQUIRE(send_to(edit, token, "prefab.close", core::json::object({{"discard", true}})).ok);
            CHECK_FALSE(context.viewed_prefab());
            CHECK(editor_test::read_text_file(edit.path) == edit.before);
        }
        SUBCASE("a person's save releases the protection for later independent edits") {
            CONJURE_REQUIRE_OK(editor::support::save_view(context, view.address()));
            CHECK_FALSE(view.humanEdits);
            CHECK(send_to(edit, token, "history.undo").errorCode == busy);
            REQUIRE(send_to(edit, token, "entity.rename", named(id, "Later")).ok);
            REQUIRE(send_to(edit, token, "prefab.save").ok);
            CHECK_FALSE(view.dirty);
        }
    }

    TEST_CASE("prefab edit - matching handles address the draft only inside its current local target") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto level = edit.host.create_entity("Level");
        const auto entity = context.scene().find_guid(core::uuid::parse(level).value());
        const auto before = context.revision();
        const auto steps = context.undo().size();
        const auto id = core::uuid(1, 10).to_string();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        REQUIRE(entity == view.root);
        const auto old = view.address();
        (void) local(context, "entity.rename", named(id, "Only in here"));
        CHECK(view.scene.name_of(view.root).view() == "Only in here");
        CHECK(view.dirty);
        CHECK(view.history.size() == 1);
        CHECK(context.scene().name_of(entity).view() == "Level");
        CHECK(context.revision() == before);
        CHECK(context.undo().size() == steps);
        CHECK(edit.host.fail("entity.rename", named(level, "Elsewhere")) == editor::protocol_error_code::BUSY);
        const auto read = edit.host.ok("entity.get", core::json::object({{"entity", level}}));
        CHECK(read.root()["name"].as_string() == "Level");
        CHECK_FALSE(static_cast<bool>(editor::prefab_target(context, old)));
        auto wrong = view.address();
        wrong.id = core::uuid(5, 9);
        CHECK_FALSE(static_cast<bool>(editor::prefab_target(context, wrong)));
        wrong = view.address();
        ++wrong.token;
        CHECK_FALSE(static_cast<bool>(editor::prefab_target(context, wrong)));
        {
            const editor::prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            CHECK(&context.undo() == &view.history);
        }
        CHECK(&context.undo() != &view.history);
        (void) local(context, "play.start", {}, false);
        (void) local(context, "scene.save", {}, false);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("prefab agents - only local history can take back a Locate and discard leaves the imported file") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto level = edit.host.create_entity("Level");
        const auto root = core::uuid(1, 10).to_string();
        const auto source = edit.host.project_directory() / "outside" / "Swing.cs";
        const auto copy = edit.host.project_directory() / "assets" / "enemies" / "Swing.cs";
        constexpr std::string_view SOURCE = "namespace Game; class Swinger : Conjure.ScriptBehaviour {}";
        editor_test::write_file_with_folders(source, SOURCE);
        const auto attach = [](std::string_view guid) {
            return core::json::object({{"entity", guid}, {"className", "Game.Swing"}});
        };
        const auto read = [](std::string_view guid) {
            return core::json::object({{"entity", guid}, {"path", "script"}});
        };
        (void) edit.host.ok("script.attach", attach(level));
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        (void) local(context, "script.attach", attach(root));
        const auto before = view.history.size();
        {
            const editor::prefab_target target(context, view.address());
            REQUIRE(static_cast<bool>(target));
            CONJURE_REQUIRE_OK(editor::support::locate_script(
              context, scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swinger", source, copy
            ));
        }
        const auto class_name = [&]() {
            const auto data = local(context, "component.get", read(root));
            return std::string(data.root()["value"]["scripts"][0]["class"].as_string());
        };
        CHECK(view.history.size() == before + 1);
        CHECK(context.undo().size() == steps);
        CHECK(class_name() == "Game.Swinger");
        CHECK(send_to(edit, view.token, "history.undo").errorCode == editor::protocol_error_code::BUSY);
        CHECK(editor_test::read_text_file(copy) == SOURCE);
        (void) local(context, "history.undo");
        CHECK_FALSE(std::filesystem::exists(copy));
        CHECK(class_name() == "Game.Swing");
        (void) local(context, "history.redo");
        CHECK(class_name() == "Game.Swinger");
        REQUIRE(send_to(edit, view.token, "prefab.close", core::json::object({{"discard", true}})).ok);
        CHECK(editor_test::read_text_file(copy) == SOURCE);
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        const auto parked = edit.host.ok("component.get", read(level));
        CHECK(parked.root()["value"]["scripts"][0]["class"].as_string() == "Game.Swing");
    }

    TEST_CASE("prefab tools - equal handles attach, reorder, switch and remove scripts in the foreground only") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto level = edit.host.create_entity("Level");
        const auto object = context.scene().find_guid(core::uuid::parse(level).value());
        const auto id = core::uuid(1, 10).to_string();
        const auto attach = [](std::string_view target, std::string_view name, i32 speed) {
            return core::json::object({
              {"entity", target}, {"className", name}, {"fields", core::json::object({{"Speed", speed}})},
            });
        };
        (void) edit.host.ok("script.attach", attach(level, "Game.Wheel", 11));
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        REQUIRE(object == view.root);
        const auto read = [&](const std::string &target) {
            return core::json::object({{"entity", target}, {"path", "script"}});
        };
        (void) local(context, "script.attach", attach(id, "Game.Wheel", 22));
        (void) local(context, "script.attach", attach(id, "Game.Other", 33));
        (void) local(context, "script.attach", attach(id, "Game.Other", 44), false);
        const auto before = local(context, "component.get", read(id));
        const auto list = before.root()["value"]["scripts"];
        REQUIRE(list.size() == 2);
        (void) local(context, "component.set", core::json::object({
          {"entity", id}, {"path", "script.scripts"}, {"value", core::json::array({list[1], list[0]})},
        }));
        (void) local(context, "component.set", core::json::object({
          {"entity", id}, {"path", "script.scripts[0].fields.Speed"}, {"value", 55},
        }));
        (void) local(context, "component.set_enabled", core::json::object({
          {"entity", id}, {"type", "script"}, {"script", 0}, {"enabled", false},
        }));
        (void) local(context, "component.remove", core::json::object({{"entity", id}, {"type", "script"}}));
        (void) local(context, "history.undo");
        const auto after = local(context, "component.get", read(id));
        const auto result = after.root()["value"]["scripts"];
        REQUIRE(result.size() == 2);
        CHECK(result[0]["class"].as_string() == "Game.Other");
        CHECK(result[0]["fields"]["Speed"].as_i64() == 55);
        CHECK_FALSE(result[0]["enabled"].as_bool(true));
        CHECK(result[1]["fields"]["Speed"].as_i64() == 22);
        const auto original = edit.host.ok("component.get", read(level));
        const auto parked = original.root()["value"]["scripts"];
        REQUIRE(parked.size() == 1);
        CHECK(parked[0]["fields"]["Speed"].as_i64() == 11);
        CHECK(parked[0]["enabled"].as_bool(true));
        CHECK(context.undo().size() == steps);
    }
#endif

    TEST_CASE("prefab tools - every available starting object belongs to the source even without a level") {
        wheel_editor edit(false);
        CONJURE_REQUIRE_OK(edit.context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(edit.context.viewed_prefab());
        for (const auto &item : editor::support::STARTING_OBJECTS) {
            if (item.unavailable.empty()) {
                CAPTURE(item.kind);
                const auto made = local(edit.context, "entity.create", core::json::object({{"kind", item.kind}}));
                const auto child = view.scene.find_guid(core::uuid::parse(made.root()["guid"].as_string()).value());
                CHECK(view.scene.tree().parent_of(child) == view.root);
            }
        }
        CHECK(view.scene.roots().size() == 1);
        CHECK(edit.context.undo().size() == 0);
    }

    TEST_CASE("prefab tools - direct, indirect and clipboard cycles fail before nesting or recording") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto car = import_file(edit.host, containing("Car", 20, edit.id));
        const auto rim = import_file(edit.host, part("Rim", 30));
        const auto nest = [](core::uuid prefab) { return core::json::object({{"prefab", prefab.to_string()}}); };
        const auto level = edit.host.ok("prefab.instantiate", nest(car));
        const auto packet = edit.host.ok("entity.copy", core::json::object({{"entities", level.root()["guids"]}}));
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto revision = view.revision;
        (void) local(context, "prefab.instantiate", nest(edit.id), false);
        (void) local(context, "prefab.instantiate", nest(car), false);
        (void) local(context, "entity.paste", core::json::object({{"document", packet}}), false);
        CHECK(view.revision == revision);
        CHECK(view.history.size() == 0);
        CHECK_FALSE(view.dirty);
        CHECK(view.scene.tree().children_of(view.root).empty());
        const auto made = local(context, "prefab.instantiate", nest(rim));
        const auto child = core::uuid::parse(made.root()["guids"][0].as_string()).value();
        CHECK(view.scene.tree().parent_of(view.scene.find_guid(child)) == view.root);
        (void) local(context, "history.undo");
        CHECK(view.scene.find_guid(child).is_null());
        (void) local(context, "history.redo");
        CHECK(view.scene.tree().parent_of(view.scene.find_guid(child)) == view.root);
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("prefab edit - child creation and moves stay below the one protected root") {
        wheel_editor edit(false);
        auto &context = edit.context;
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto root = core::uuid(1, 10).to_string();
        const auto first = local(context, "entity.create", core::json::object({{"name", "Axle"}}));
        const auto second = local(context, "entity.create", core::json::object({{"name", "Rim"}}));
        const auto axle = first.root()["guid"].as_string();
        const auto rim = second.root()["guid"].as_string();
        REQUIRE(view.scene.roots().size() == 1);
        REQUIRE(view.scene.tree().children_of(view.root).size() == 2);
        (void) local(context, "entity.set_parent", core::json::object({{"entity", rim}, {"parent", axle}}));
        CHECK(view.scene.tree().children_of(view.root).size() == 1);
        const auto one = core::json::object({{"entity", root}});
        (void) local(context, "entity.destroy", one, false);
        (void) local(context, "entity.duplicate", one, false);
        (void) local(context, "entity.set_parent", core::json::object({{"entity", root}, {"parent", rim}}), false);
        (void) local(context, "entity.destroy_many",
          core::json::object({{"entities", core::json::array({rim, root})}}), false);
        CHECK(view.history.size() == 3);
        (void) local(context, "history.undo");
        CHECK(view.scene.tree().children_of(view.root).size() == 2);
        (void) local(context, "history.redo");
        CHECK(view.scene.tree().children_of(view.root).size() == 1);
        CHECK_FALSE(context.has_scene());
        CHECK_FALSE(context.scene_dirty());
    }

    TEST_CASE("prefab edit - an external move reloads clean bytes but never replaces a dirty draft") {
        wheel_editor edit;
        auto &context = edit.context;
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        const auto address = context.viewed_prefab()->address();
        const auto bytes = scene::write_prefab_file(part("Spare", 10));
        CONJURE_REQUIRE_OK(bytes);
        editor_test::write_file_with_folders(edit.path, bytes.value());
        auto &database = *context.asset_database();
        CONJURE_REQUIRE_OK(database.move_asset(edit.id, "assets://Spare.prefab.json"));
        REQUIRE(editor_test::pump_until(edit.host, [&] {
            const auto *shown = context.viewed_prefab();
            return shown != nullptr && shown->token != address.token;
        }));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(view.name == "Spare");
        CHECK(view.scene.name_of(view.root).view() == "Spare");
        CHECK_FALSE(static_cast<bool>(editor::prefab_target(context, address)));
        CHECK_FALSE(view.dirty);
        (void) local(context, "entity.rename", named(core::uuid(1, 10).to_string(), "Mine"));
        editor_test::write_file_with_folders(edit.path.parent_path() / "Spare.prefab.json", edit.before);
        CONJURE_REQUIRE_OK(database.move_asset(edit.id, "assets://Wheel.prefab.json"));
        REQUIRE(editor_test::pump_until(edit.host, [&] {
            const auto *shown = context.viewed_prefab();
            return shown != nullptr && shown->conflict;
        }));
        REQUIRE(context.viewed_prefab() == &view);
        CHECK(view.dirty);
        CHECK(view.name == "Wheel");
        CHECK(view.scene.name_of(view.root).view() == "Mine");
        CHECK_FALSE(editor::support::save_view(context, view.address()).has_value());
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
    }

    TEST_CASE("prefab edit - Save As preserves a competing file and gives the new pair one project step") {
        wheel_editor edit(false);
        auto &context = edit.context;
        const auto count = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        (void) local(context, "entity.rename", named(core::uuid(1, 10).to_string(), "Custom"));
        const auto address = view.address();
        editor_test::write_file_with_folders(edit.path, "Changed outside");
        CHECK_FALSE(editor::support::save_view(context, address).has_value());
        REQUIRE(view.conflict);
        CHECK_FALSE(editor::support::save_view(context, address, "Wheel").has_value());
        const auto taken = edit.path.parent_path() / "Other.prefab.json";
        editor_test::write_file_with_folders(taken, "Another save");
        CHECK_FALSE(editor::support::save_view(context, address, "Other").has_value());
        CHECK(editor_test::read_text_file(taken) == "Another save");
        CHECK(view.dirty);
        CHECK(context.undo().size() == count);
        CONJURE_REQUIRE_OK(editor::support::save_view(context, address, "New"));
        const auto newId = view.id;
        CHECK(newId != edit.id);
        CHECK(view.name == "New");
        CHECK_FALSE(view.dirty);
        CHECK_FALSE(view.conflict);
        CHECK(context.undo().size() == count + 1);
        const auto path = edit.path.parent_path() / "New.prefab.json";
        const auto meta = edit.path.parent_path() / "New.prefab.json.meta";
        const auto saved = editor_test::read_text_file(path);
        CHECK(saved.find("Custom") != std::string::npos);
        CHECK(editor_test::read_text_file(edit.path) == "Changed outside");
        const auto sidecar = editor_test::read_text_file(meta);
        CHECK(sidecar.find(newId.to_string()) != std::string::npos);
        context.leave_prefab();
        (void) edit.host.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(path));
        CHECK_FALSE(std::filesystem::exists(meta));
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(path) == saved);
        CHECK(editor_test::read_text_file(meta) == sidecar);
        CHECK(editor_test::read_text_file(edit.path) == "Changed outside");
    }

    TEST_CASE("prefab edit - File Recovery keeps a draft across Later and never writes over a changed base") {
        core::manual_clock clock = {};
        wheel_editor edit(false);
        auto &context = edit.context;
        context.imports().set_clock(&clock);
        const auto folder = edit.host.project_directory() / ".conjure/autosave";
        const auto copies = [&] {
            usize count = 0;
            if (std::filesystem::exists(folder)) {
                for (const auto &file : std::filesystem::directory_iterator(folder)) {
                    if (file.path().extension() == ".snapshot") {
                        ++count;
                    }
                }
            }
            return count;
        };
        editor::scene_autosave::begin(context);
        auto &copy = CONJURE_REQUIRE_NOT_NULL(editor::scene_autosave::get(context));
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        (void) local(context, "entity.rename", named(core::uuid(1, 10).to_string(), "Recovered"));
        // The copy is written by a job. Wait for it, or a copy made too early would go unnoticed here.
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(context.engine_context().jobs);
        copy.tick(context);
        jobs.wait_idle();
        CHECK(copies() == 0);
        clock.advance(59.0);
        copy.tick(context);
        jobs.wait_idle();
        CHECK(copies() == 0);
        clock.advance(1.0);
        copy.tick(context);
        // End the session without a confirmed save or discard, then release the in-memory view.
        editor::scene_autosave::detach(context).reset();
        REQUIRE(copies() == 1);
        (void) local(context, "history.undo");
        context.leave_prefab();
        context.imports().set_clock(nullptr);
        editor::scene_autosave::begin(context);
        auto &first = CONJURE_REQUIRE_NOT_NULL(editor::scene_autosave::get(context));
        REQUIRE(first.offer());
        CHECK(first.offer()->prefab);
        first.later();
        CHECK(copies() == 1);
        editor::scene_autosave::detach(context).reset();
        bool changed = false;
        SUBCASE("the source remains the same") {}
        SUBCASE("the file was changed while the editor was closed") {
            changed = true;
            editor_test::write_file_with_folders(edit.path, edit.before + "\n");
        }
        editor::scene_autosave::begin(context);
        auto &again = CONJURE_REQUIRE_NOT_NULL(editor::scene_autosave::get(context));
        CONJURE_REQUIRE_OK(again.open_copy(context));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(view.dirty);
        CHECK(view.scene.name_of(view.root).view() == "Recovered");
        CHECK(view.conflict == changed);
        CHECK(copies() == 1);
        if (changed) {
            CHECK_FALSE(editor::support::save_view(context, view.address()).has_value());
            CHECK(copies() == 1);
            CONJURE_REQUIRE_OK(editor::support::save_view(context, view.address(), "Recovered"));
            CHECK(editor_test::read_text_file(edit.path) == edit.before + "\n");
        } else {
            CONJURE_REQUIRE_OK(editor::support::save_view(context, view.address()));
            CHECK(editor_test::read_text_file(edit.path).find("Recovered") != std::string::npos);
        }
        CHECK(copies() == 0);
        CHECK_FALSE(view.dirty);
    }

    TEST_CASE("prefab edit - a parked parent and a child each keep a separate locked recovery copy") {
        core::manual_clock clock = {};
        wheel_editor edit(false);
        auto &context = edit.context;
        const auto car = import_file(edit.host, containing("Car", 20, edit.id));
        context.imports().set_clock(&clock);
        editor::scene_autosave::begin(context);
        auto &copy = CONJURE_REQUIRE_NOT_NULL(editor::scene_autosave::get(context));
        CONJURE_REQUIRE_OK(context.open_prefab(car));
        (void) local(context, "entity.rename", named(core::uuid(1, 20).to_string(), "Outer"));
        copy.tick(context);
        clock.advance(30.0);
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        (void) local(context, "entity.rename", named(core::uuid(1, 10).to_string(), "Inner"));
        copy.tick(context);
        clock.advance(30.0);
        copy.tick(context);
        clock.advance(30.0);
        copy.tick(context);
        editor::scene_autosave::detach(context).reset();
        context.imports().set_clock(nullptr);
        editor::scene_autosave::begin(context);
        auto &again = CONJURE_REQUIRE_NOT_NULL(editor::scene_autosave::get(context));
        const auto name = CONJURE_REQUIRE_NOT_NULL(again.offer()).asset;
        CHECK((name == car.to_string() || name == edit.id.to_string()));
        again.later();
        REQUIRE(again.offer());
        CHECK(again.offer()->asset == (name == car.to_string() ? edit.id.to_string() : car.to_string()));
        CONJURE_REQUIRE_OK(again.discard_copy());
        CHECK_FALSE(again.offer());
    }

    TEST_CASE("prefab edit - local Undo crosses Save and distinguishes branches at the same cursor") {
        wheel_editor edit(false);
        auto &context = edit.context;
        const auto id = core::uuid(1, 10).to_string();
        const auto count = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        (void) local(context, "entity.rename", named(id, "Front"));
        const auto before = view.address();
        CONJURE_REQUIRE_OK(editor::support::save_view(context, before));
        CHECK_FALSE(view.dirty);
        CHECK_FALSE(editor::support::save_view(context, before).has_value());
        const auto saved = editor_test::read_text_file(edit.path);
        CHECK(saved != edit.before);
        (void) local(context, "history.undo");
        CHECK(view.dirty);
        CHECK(view.scene.name_of(view.root).view() == "Wheel");
        (void) local(context, "history.redo");
        CHECK_FALSE(view.dirty);
        CHECK(view.scene.name_of(view.root).view() == "Front");
        (void) local(context, "history.undo");
        (void) local(context, "entity.rename", named(id, "Rear"));
        CHECK(view.dirty);
        CHECK(view.history.cursor() == 1);
        CHECK_FALSE(view.history.can_redo());
        CHECK(context.undo().size() == count + 1);
        CHECK(editor_test::read_text_file(edit.path) == saved);
    }

    TEST_CASE("prefab edit - the saved row is still the starting position when only newer edits fit") {
        wheel_editor edit(false);
        auto &context = edit.context;
        const auto id = core::uuid(1, 10).to_string();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        view.history.set_max_depth(1);
        (void) local(context, "entity.rename", named(id, "Saved"));
        CONJURE_REQUIRE_OK(editor::support::save_view(context, view.address()));
        (void) local(context, "entity.rename", named(id, "Newer"));
        REQUIRE(view.dirty);
        REQUIRE(view.history.size() == 1);
        (void) local(context, "history.undo");
        CHECK(view.scene.name_of(view.root).view() == "Saved");
        CHECK_FALSE(view.dirty);
        (void) local(context, "history.redo");
        CHECK(view.dirty);
        (void) local(context, "entity.rename", named(id, "Newest"));
        (void) local(context, "history.undo");
        CHECK(view.scene.name_of(view.root).view() == "Newer");
        CHECK(view.dirty);
    }

    TEST_CASE("prefab edit - a parked parent follows a child save and keeps its own undo") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto car = import_file(edit.host, containing("Car", 20, edit.id));
        const auto loaded = context.assets()->load_blocking(edit.id, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(loaded);
        CONJURE_REQUIRE_OK(context.open_prefab(car));
        auto &parent = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        (void) local(context, "entity.rename", named(core::uuid(1, 20).to_string(), "Local"));
        const auto address = parent.address();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        CHECK_FALSE(static_cast<bool>(editor::prefab_target(context, address)));
        (void) local(context, "entity.create", core::json::object({{"name", "Tread"}}));
        CONJURE_REQUIRE_OK(editor::support::save_view(context, context.viewed_prefab()->address()));
        REQUIRE(editor_test::pump_until(edit.host, [&] { return parent.world.entity_count() == 3; }));
        context.leave_prefab();
        REQUIRE(context.viewed_prefab() == &parent);
        CHECK(parent.dirty);
        CHECK(parent.history.size() == 1);
        CHECK_FALSE(static_cast<bool>(editor::prefab_target(context, address)));
        (void) local(context, "history.undo");
        CHECK(parent.scene.name_of(parent.root).view() == "Car");
        CHECK(parent.world.entity_count() == 3);
        CHECK_FALSE(parent.dirty);
    }

    TEST_CASE("prefab edit - saving Wheel twice then dropping Car gives the level two exact file steps") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto car = import_file(edit.host, containing("Car", 20, edit.id));
        const auto carPath = edit.path.parent_path() / "Car.prefab.json";
        const auto original = editor_test::read_text_file(carPath);
        const auto parked = core::uuid::parse(edit.host.create_entity("Untouched")).value();
        context.selection().set(std::span(&parked, 1));
        context.selection().rebuild(context.scene());
        const auto level = context.write_scene();
        CONJURE_REQUIRE_OK(level);
        const auto position = context.camera().position();
        const auto count = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(car));
        (void) local(context, "entity.rename", named(core::uuid(1, 20).to_string(), "Outer"));
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        const auto child = [&](std::string_view name) {
            (void) local(context, "entity.rename", named(core::uuid(1, 10).to_string(), name));
            CONJURE_REQUIRE_OK(editor::support::save_view(context, context.viewed_prefab()->address()));
            return editor_test::read_text_file(edit.path);
        };
        const auto first = child("First");
        const auto second = child("Second");
        REQUIRE(first != second);
        context.leave_prefab();
        auto &parent = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(parent.path.ends_with("Car*"));
        CHECK(parent.scene.name_of(parent.root).view() == "Outer");
        parent.dirty = false;      // confirmed Don't Save
        context.leave_prefab();
        REQUIRE_FALSE(context.viewed_prefab());
        REQUIRE(context.undo().size() == count + 2);
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == first);
        (void) edit.host.ok("history.undo");
        CHECK(editor_test::read_text_file(edit.path) == edit.before);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(edit.path) == first);
        (void) edit.host.ok("history.redo");
        CHECK(editor_test::read_text_file(edit.path) == second);
        CHECK(editor_test::read_text_file(carPath) == original);
        CHECK(context.scene_dirty());
        CHECK(context.write_scene().value() == level.value());
        CHECK(context.selection().primary() == parked);
        CHECK(context.camera().position() == position);
    }

    TEST_CASE("prefab edit - an atomic batch rolls back without changing level or draft history") {
        wheel_editor edit;
        auto &context = edit.context;
        const auto id = core::uuid(1, 10).to_string();
        CONJURE_REQUIRE_OK(context.open_prefab(edit.id));
        auto &front = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto steps = context.undo().size();
        const auto rename = core::json::object({{"cmd", "entity.rename"}, {"args", named(id, "Changed")}});
        const auto remove = core::json::object({
          {"cmd", "entity.destroy"}, {"args", core::json::object({{"entity", id}})}
        });
        (void) local(context, "editor.batch", core::json::object({
          {"commands", core::json::array({rename, remove})}, {"atomic", true}
        }), false);
        CHECK(front.scene.name_of(front.root).view() == "Wheel");
        CHECK_FALSE(front.dirty);
        CHECK(front.history.size() == 0);
        (void) local(context, "editor.batch", core::json::object({
          {"commands", core::json::array({rename})}, {"atomic", true}
        }));
        CHECK(front.history.size() == 1);
        CHECK(front.scene.name_of(front.root).view() == "Changed");
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("prefab draft - a save updates 1000 open copies once with no history or dirty change from follow") {
        wheel_editor edit;
        constexpr u32 COUNT = 1'000;
        scene::prefab_file level = {};
        level.name = "Yard";
        level.kind = scene::prefab_file_kind::SCENE;
        for (u32 number = 1; number <= COUNT; ++number) {
            auto &copy = level.instances.emplace_back();
            copy.guid = core::uuid(2, number);
            copy.prefab = edit.id;
            copy.name = "Spare";
            copy.place.order = number * scene::ORDER_STEP;
        }
        (void) edit.host.ok("scene.save");
        (void) edit.host.ok("scene.close", core::json::object({{"discard", true}}));
        const auto text = scene::write_prefab_file(level);
        CONJURE_REQUIRE_OK(text);
        const auto path = editor_test::test_scene_file(edit.host);
        editor_test::write_file_with_folders(path, text.value());
        (void) edit.host.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));
        auto &yard = edit.context.scene();
        const auto chosen = level.instances.front().guid;
        const auto first = yard.find_guid(chosen);
        REQUIRE(yard.roots().size() == COUNT);
        REQUIRE(yard.tree().children_of(first).empty());
        edit.context.selection().set(std::span(&chosen, 1));
        edit.context.selection().rebuild(yard);
        const auto &following = edit.context.prefab_following();
        const auto followed = following.followed_count();
        const auto steps = edit.context.undo().size();
        REQUIRE_FALSE(edit.context.scene_dirty());
        edit.add_rim();
        REQUIRE(editor_test::pump_until(edit.host, [&] { return following.followed_count() > followed; }));
        REQUIRE(yard.roots().size() == COUNT);
        for (const auto &copy : yard.roots()) {
            const auto children = yard.tree().children_of(copy.entity);
            REQUIRE(children.size() == 1);
            CHECK(yard.name_of(children.front()).view() == "Rim");
            CHECK(yard.name_of(copy.entity).view() == "Spare");
        }
        edit.host.pump(3);
        CHECK(following.followed_count() == followed + 1);
        CHECK(edit.context.undo().size() == steps + 1);
        CHECK_FALSE(edit.context.scene_dirty());
        CHECK(editor_test::read_text_file(path) == text.value());
        CHECK(yard.find_guid(chosen) == first);
        CHECK(edit.context.selection().contains(first));
    }

    TEST_CASE("prefab draft - parked parents independently follow Save, Undo and Redo without a level") {
        wheel_editor edit(false);
        auto &following = edit.context.prefab_following();
        const auto loaded = edit.context.assets()->load_blocking(edit.id, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(loaded);
        document car(edit.context, import_file(edit.host, containing("Car", 20, edit.id)));
        document van(edit.context, import_file(edit.host, containing("Van", 30, edit.id)));
        const auto initial = car.draft.bytes;
        const auto front = car.source.find_guid(core::uuid(1, 21));
        const auto rear = van.source.find_guid(core::uuid(1, 31));
        REQUIRE_FALSE(front.is_null());
        REQUIRE_FALSE(rear.is_null());
        const auto chosen = car.source.guid_of(front).value();
        car.selection.set(std::span(&chosen, 1));
        car.selection.rebuild(car.source);
        CONJURE_REQUIRE_OK(car.source.set_name(front, core::string_id("Local")));
        car.source.set_name("A different tab title");
        const auto followed = following.followed_count();
        const auto steps = edit.context.undo().size();
        edit.add_rim();
        REQUIRE(editor_test::pump_until(edit.host, [&] { return car.follow(following); }));
        REQUIRE(car.source.tree().children_of(front).size() == 1);
        const auto rim = car.source.tree().children_of(front).front();
        const auto rimId = car.source.guid_of(rim).value();
        car.selection.add(std::span(&rimId, 1));
        car.selection.rebuild(car.source);
        CHECK(car.source.name_of(rim).view() == "Rim");
        CHECK(car.source.name_of(front).view() == "Local");
        CHECK(car.draft.kept.file.name == "Car");
        CHECK(car.draft.bytes == initial);
        CHECK(van.source.tree().children_of(rear).empty());
        CHECK_FALSE(car.follow(following));
        CHECK(van.follow(following));
        CHECK(van.source.tree().children_of(rear).size() == 1);
        CHECK(following.followed_count() == followed + 2);
        CHECK(edit.context.undo().size() == steps + 1);
        (void) edit.host.ok("history.undo");
        REQUIRE(editor_test::pump_until(edit.host, [&] { return car.follow(following); }));
        CHECK(car.source.tree().children_of(front).empty());
        CHECK_FALSE(car.selection.contains(rimId));
        CHECK_FALSE(car.selection.contains(rim));
        CHECK(car.selection.contains(chosen));
        CHECK(car.selection.contains(front));
        (void) edit.host.ok("history.redo");
        REQUIRE(editor_test::pump_until(edit.host, [&] { return car.follow(following); }));
        // Van skipped both ticks. Its wheel has returned to the version already showing.
        CHECK_FALSE(van.follow(following));
        CHECK(car.source.tree().children_of(front).size() == 1);
        CHECK(car.source.name_of(front).view() == "Local");
        CHECK(following.followed_count() == followed + 4);
        CHECK(car.draft.bytes == initial);
        const auto published = scene::published_prefabs(edit.context.assets());
        const auto untouched = scene::write_prefab_draft(van.source, van.draft, published);
        CONJURE_REQUIRE_OK(untouched);
        CHECK(untouched.value().bytes == van.draft.bytes);
        const auto edited = scene::write_prefab_draft(car.source, car.draft, published);
        CONJURE_REQUIRE_OK(edited);
        const auto &file = edited.value().kept.file;
        CHECK(file.name == "Car");
        REQUIRE(file.instances.size() == 1);
        CHECK(file.instances.front().name == "Local");
        CHECK(file.entities.size() == 1);
        CHECK(file.changes.empty());
        CHECK_FALSE(edit.context.has_scene());
    }

    TEST_CASE("prefab draft - unrelated publication cannot replace a fresh disk child with its older loaded copy") {
        wheel_editor edit(false);
        auto &following = edit.context.prefab_following();
        const auto loaded = edit.context.assets()->load_blocking(edit.id, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(loaded);
        const auto carId = import_file(edit.host, containing("Car", 20, edit.id));
        const auto other = import_file(edit.host, part("Spare", 30));
        auto updated = part("Wheel", 10);
        auto &rim = updated.entities.emplace_back();
        rim.guid = core::uuid(1, 11);
        rim.place.parent.ids.push_back(core::uuid(1, 10));
        rim.place.order = scene::ORDER_STEP;
        rim.components = core::json::object({{"conjure.scene.name", core::json::object({{"value", "Rim"}})}});
        const auto changed = scene::write_prefab_file(updated);
        CONJURE_REQUIRE_OK(changed);
        editor_test::write_file_with_folders(edit.path, changed.value());
        document car(edit.context, carId);
        const auto front = car.source.find_guid(core::uuid(1, 21));
        REQUIRE(car.source.tree().children_of(front).size() == 1);
        const auto count = following.followed_count();
        const auto seen = car.watch.publication;
        if (following.published(other)) {
            edit.context.assets()->reload(other);
        }
        const auto spare = edit.context.assets()->load_blocking(other, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(spare);
        edit.host.pump();
        REQUIRE(following.published(other) != nullptr);
        CHECK_FALSE(car.follow(following));
        CHECK(car.watch.publication > seen);
        CHECK(car.source.tree().children_of(front).size() == 1);
        CHECK(following.followed_count() == count);
    }

    TEST_CASE("prefab draft - a disappeared source stays missing and the draft stays editable") {
        wheel_editor edit;
        edit.rename("Keep me");
        const auto count = edit.context.undo().size();
        const auto elsewhere = edit.host.project_directory() / "elsewhere.prefab.json";
        std::error_code error = {};
        std::filesystem::rename(edit.path, elsewhere, error);
        REQUIRE_FALSE(error);
        const auto response = edit.host.send(SAVE);
        CHECK_FALSE(response.ok);
        CHECK_FALSE(std::filesystem::exists(edit.path));
        CHECK(editor_test::read_text_file(elsewhere) == edit.before);
        CHECK(edit.wheel.draft.bytes == edit.before);
        CHECK(edit.context.undo().size() == count);
        CHECK(edit.wheel.source.name_of(edit.wheel.root).view() == "Keep me");
        edit.rename("Still editing");
        CHECK(edit.wheel.source.name_of(edit.wheel.root).view() == "Still editing");
    }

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
