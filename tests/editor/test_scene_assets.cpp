#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/event.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/scene_assets.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "conjure/modules/module_registry.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_engine.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
#include "conjure/scripting/null_script_host.h"
    #include "conjure/scripting/script_runtime.h"
#endif

// scene_assets.h (#390): an asset that an edit gives to the open scene is loaded without opening the scene again and
// stays while the scene names it, whichever way it came in.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// An asset type that a plugin module defines.
    /// </summary>
    struct module_thing {
        std::vector<std::byte> bytes = {};
    };
}

CONJURE_DECLARE_ASSET_TYPE(module_thing, "test.scene_assets.thing");

namespace {
    using assets::asset_state;

    constexpr std::string_view THING_MODULE = "test.scene_assets_plugin";

    /// <summary>
    /// Whether the module's loader is broken; read on the workers that load.
    /// </summary>
    std::atomic<bool> &thing_loader_fails() noexcept {
        static std::atomic<bool> sFails = false;
        return sFails;
    }

    class thing_loader final : public assets::typed_asset_loader<module_thing, module_thing> {
        public:
            thing_loader() {}
            ~thing_loader() override {}

        protected:
            [[nodiscard]] core::result<module_thing> load_cpu_typed(
              const assets::load_context &,
              std::span<const std::byte> payloadBytes
            ) const override {
                if (thing_loader_fails().load()) {
                    return core::error(core::error_code::UNSUPPORTED, "the test loader is broken");
                }
                return module_thing{std::vector<std::byte>(payloadBytes.begin(), payloadBytes.end())};
            }

            [[nodiscard]] core::result<module_thing> finalise_typed(
              const assets::finalise_context &,
              module_thing &&intermediate
            ) const override {
                return std::move(intermediate);
            }
    };

    class thing_importer final : public assets::asset_importer {
        private:
            std::array<std::string_view, 1> mExtensions = {".thing"};

        public:
            thing_importer() {}
            ~thing_importer() override {}

            [[nodiscard]] std::string_view id() const noexcept override {
                return "test.scene_assets.importer";
            }
            [[nodiscard]] u32 version() const noexcept override {
                return 1;
            }
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return mExtensions;
            }
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override {
                assets::imported_asset cooked = {};
                cooked.type = assets::asset_type_traits<module_thing>::id();
                cooked.payload.assign(context.source_bytes().begin(), context.source_bytes().end());
                assets::import_output output = {};
                output.assets.push_back(std::move(cooked));
                return output;
            }
    };

    [[nodiscard]] std::unique_ptr<assets::asset_loader> create_thing_loader() {
        return std::make_unique<thing_loader>();
    }

    [[nodiscard]] std::unique_ptr<assets::asset_importer> create_thing_importer() {
        return std::make_unique<thing_importer>();
    }

    /// <summary>
    /// How often the module was loaded; a reload runs its entry again.
    /// </summary>
    u32 &thing_module_loads() noexcept {
        static u32 sLoads = 0;
        return sLoads;
    }

    modules::module_entry_status thing_module_entry(modules::module_context &context) {
        ++thing_module_loads();
        assets::asset_type_extension_desc type = {};
        type.name = "test.scene_assets.thing";
        type.createLoader = &create_thing_loader;
        context.registrar().register_extension(type);
        assets::importer_extension_desc importer = {};
        importer.id = "test.scene_assets.importer";
        importer.create = &create_thing_importer;
        context.registrar().register_extension(importer);
        return modules::module_entry_status::OK;
    }

    [[nodiscard]] assets::asset_id id_in(const core::json::document &imported) {
        const std::optional<core::uuid> id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        return *id;
    }

    [[nodiscard]] assets::asset_id import_texture(editor_test::headless_editor &editor, std::string_view name) {
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / std::filesystem::path(name));
        return id_in(editor.ok("asset.import", core::json::object({{"source", name}})));
    }

    [[nodiscard]] asset_state state_of(editor_test::headless_editor &editor, const assets::asset_id &id) {
        return editor.context().assets()->state_of(id);
    }

    [[nodiscard]] bool loads(editor_test::headless_editor &editor, const assets::asset_id &id) {
        return editor_test::pump_until(editor, [&] {
            return state_of(editor, id) == asset_state::LOADED;
        });
    }

    void add_sprite(editor_test::headless_editor &editor, const std::string &entity, const assets::asset_id &texture) {
        (void) editor.ok("component.add", core::json::object({
          {"entity", entity},
          {"type", "sprite"},
          {"value", core::json::object({{"texture", texture.to_string()}})},
        }));
    }

    /// <summary>
    /// As if the scene had just been opened by an editor that holds nothing: everything edits brought in is unloaded.
    /// </summary>
    void forget(editor_test::headless_editor &editor) {
        (void) editor.context().assets_of_scene().clear();
        (void) editor.context().assets()->collect();
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    [[nodiscard]] modules::static_module_desc thing_descriptor() {
        modules::static_module_desc desc = {};
        desc.identifier = "scene_assets_plugin";
        desc.manifestJson =
          R"({"schema": 1, "name": "test.scene_assets_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
        desc.entry = modules::detail::static_entry<&thing_module_entry>();
        return desc;
    }

    [[nodiscard]] assets::asset_id import_thing(editor_test::headless_editor &editor,
        const modules::static_module_desc &desc) {
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().modules());
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        REQUIRE(thing_module_loads() == 1);
        std::ofstream(editor.project_directory() / "assets" / "box.thing", std::ios::binary) << "box";
        const assets::asset_id thing = id_in(editor.ok(
          "asset.import",
          core::json::object({{"source", "box.thing"}})
        ));
        return thing;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    std::string attach_asset_script(editor_test::headless_editor &editor, const assets::asset_id &asset) {
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        scripting::script_class_info info = {};
        info.fullName = "Game.Holder";
        info.hash = scripting::script_name_hash(info.fullName);
        info.fields.push_back({
            .hash = scripting::script_name_hash("Link"),
            .name = "Link",
            .kind = scripting::script_field_kind::ASSET,
            .defaultValue = core::json::document::parse(R"("")").value(),
        });
        static_cast<scripting::null_script_host &>(runtime.host()).add_fake_class(info);
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        const auto holder = editor.create_entity("Holder");
        (void) editor.ok("script.attach", core::json::object({
            {"entity", holder},
            {"className", info.fullName},
            {"fields", core::json::object({{"Link", asset.to_string()}})},
        }));
        runtime.on_late_writes();
        return holder;
    }
#endif
#endif
}

TEST_SUITE("editor/scene_assets") {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("regression - #390 a texture given to a component loads without opening the scene again") {
        editor_test::headless_editor editor = {};
        const assets::asset_id first = import_texture(editor, "first.png");
        const assets::asset_id second = import_texture(editor, "second.png");
        const std::string entity = editor.create_entity("Picture");
        SUBCASE("while editing") {}
        SUBCASE("while the game plays") {
            (void) editor.ok("play.start");
        }
        SUBCASE("while the game is paused") {
            (void) editor.ok("play.start");
            (void) editor.ok("play.pause");
        }
        add_sprite(editor, entity, first);
        // The command waits for nothing.
        CHECK(state_of(editor, first) != asset_state::LOADED);
        CHECK(loads(editor, first));
        (void) editor.ok("component.set", core::json::object({
          {"entity", entity},
          {"path", "sprite.texture"},
          {"value", second.to_string()},
        }));
        CHECK(loads(editor, second));
        // A game that unloads a scene collects: what the scene names stays.
        (void) editor.context().assets()->collect();
        CHECK(state_of(editor, second) == asset_state::LOADED);
    }

    TEST_CASE("scene_assets - an asset whose import waits is imported next, and asked for once, after that") {
        // A never-imported asset has no type yet, and one that changed has its old file. Neither may load by request:
        // the load would run the import inside the edit. Nor may the request come back every frame.
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor.context().imports().set_clock(&busy);
        const assets::asset_id changed = import_texture(editor, "changed.png");
        std::ofstream(editor.project_directory() / "assets" / "changed.png", std::ios::binary | std::ios::app) << "x";
        editor_test::put_off_pictures(editor, 6);
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        scene_assets &held = editor.context().assets_of_scene();
        assets::asset_id id = changed;
        SUBCASE("it changed since its last import") {}
        SUBCASE("it was never imported") {
            const std::optional<assets::asset_id> added = database.find_by_path("assets://picture_5.png");
            REQUIRE(added.has_value());
            id = *added;
        }
        REQUIRE(state_of(editor, id) == asset_state::UNLOADED);
        usize requests = 0;
        manager.set_load_hook([&requests](std::span<const assets::asset_id> asked) {
            requests += asked.size();
        });
        held.hold(std::array{id});
        CHECK(database.next_deferred({.sources = 1}) == std::vector{id});
        for (int frame = 0; frame < 5; ++frame) {
            held.look_again();
        }
        // The import of another source changes the records, which sends every held asset round again.
        const std::optional<assets::asset_id> other = database.find_by_path("assets://picture_0.png");
        REQUIRE(other.has_value());
        CONJURE_REQUIRE_OK(database.import_deferred_for(std::array{*other}, *editor.context().engine_context().jobs));
        held.look_again();
        CHECK(requests == 0);
        CHECK(state_of(editor, id) == asset_state::UNLOADED);
        CHECK(database.is_import_deferred(id));
        // Its turn is the next frame's, and the load follows in the same one.
        editor.pump(1);
        CHECK_FALSE(database.is_import_deferred(id));
        CHECK(editor.context().imports().running());
        CHECK(requests == 1);
        CHECK(loads(editor, id));
        editor.pump(4);
        CHECK_FALSE(editor.context().imports().running());
        CHECK(requests == 1);
        manager.set_load_hook({});
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("scene_assets - an asset whose import fails is never asked for") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        editor.log().allow_errors();
        std::ofstream(editor.project_directory() / "assets" / "broken.png") << "no picture";
        editor_test::put_off_pictures(editor, 2);
        const std::optional<assets::asset_id> broken =
          editor.context().asset_database()->find_by_path("assets://broken.png");
        REQUIRE(broken.has_value());
        usize requests = 0;
        editor.context().assets()->set_load_hook([&requests](std::span<const assets::asset_id> asked) {
            requests += asked.size();
        });
        editor.context().assets_of_scene().hold(std::array{*broken});
        CHECK(editor_test::pump_until(editor, [&editor]() {
            return !editor.context().imports().running();
        }));
        editor.pump(5);
        CHECK(requests == 0);
        CHECK(state_of(editor, *broken) == asset_state::UNLOADED);
        editor.context().assets()->set_load_hook({});
    }

    TEST_CASE("scene_assets - an asset stays until unloading unused ones finds no reference, and undo loads it again") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "wall.png");
        const std::string entity = editor.create_entity("Wall");
        add_sprite(editor, entity, texture);
        REQUIRE(loads(editor, texture));
        (void) editor.ok("asset.unload_unused");
        CHECK(state_of(editor, texture) == asset_state::LOADED);

        SUBCASE("the component goes") {
            (void) editor.ok("component.remove", core::json::object({{"entity", entity}, {"type", "sprite"}}));
        }
        SUBCASE("the entity goes") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", entity}}));
        }
        CHECK(state_of(editor, texture) == asset_state::LOADED);
        (void) editor.ok("asset.unload_unused");
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        CHECK(editor.context().assets_of_scene().size() == 0);
        (void) editor.ok("history.undo");
        CHECK(loads(editor, texture));
        (void) editor.ok("history.redo");
        (void) editor.ok("asset.unload_unused");
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
    }

    TEST_CASE("scene_assets - copies and prefab instances load what they name") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "leaf.png");
        const std::string tree = editor.create_entity("Tree");
        const std::string leaf = editor.create_entity("Leaf", tree);
        add_sprite(editor, leaf, texture);
        REQUIRE(loads(editor, texture));

        SUBCASE("a duplicate") {
            forget(editor);
            REQUIRE(state_of(editor, texture) == asset_state::UNLOADED);
            (void) editor.ok("entity.duplicate", core::json::object({{"entity", tree}}));
            CHECK(loads(editor, texture));
        }
        SUBCASE("a prefab: its creation, another instance and a reverted override") {
            const assets::asset_id prefab = id_in(
              editor.ok("prefab.create", core::json::object({{"entity", tree}, {"path", "tree"}}))
            );
            forget(editor);
            REQUIRE(state_of(editor, texture) == asset_state::UNLOADED);
            REQUIRE(state_of(editor, prefab) == asset_state::UNLOADED);
            const std::string other = std::string(editor.ok(
              "prefab.instantiate",
              core::json::object({{"prefab", prefab.to_string()}})
            ).root()["guids"][0].as_string());
            CHECK(loads(editor, texture));
            (void) editor.context().assets()->collect();
            // Reverting needs the prefab itself, which the instance names.
            CHECK(state_of(editor, prefab) == asset_state::LOADED);
            CHECK(state_of(editor, texture) == asset_state::LOADED);
            (void) editor.context().assets_of_scene().clear();
            (void) editor.ok("prefab.revert", core::json::object({{"entity", other}}));
            (void) editor.context().assets()->collect();
            CHECK(state_of(editor, prefab) == asset_state::LOADED);
            CHECK(state_of(editor, texture) == asset_state::LOADED);
        }
    }

    TEST_CASE("scene_assets - history brings a prefab instance back with its assets after they were unloaded") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "roof.png");
        const std::string house = editor.create_entity("House");
        add_sprite(editor, house, texture);
        const assets::asset_id prefab = id_in(
          editor.ok("prefab.create", core::json::object({{"entity", house}, {"path", "house"}}))
        );
        (void) editor.ok("entity.destroy", core::json::object({{"entity", house}}));
        const std::string instance = std::string(editor.ok(
          "prefab.instantiate",
          core::json::object({{"prefab", prefab.to_string()}})
        ).root()["guids"][0].as_string());
        const auto unload = [&] {
            (void) editor.ok("asset.unload_unused");
            REQUIRE(state_of(editor, texture) == asset_state::UNLOADED);
            REQUIRE(state_of(editor, prefab) == asset_state::UNLOADED);
        };
        SUBCASE("the undo of deleting it") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", instance}}));
            unload();
            (void) editor.ok("history.undo");
        }
        SUBCASE("the redo of placing it") {
            (void) editor.ok("history.undo");
            unload();
            (void) editor.ok("history.redo");
        }
        CHECK(loads(editor, texture));
        CHECK(loads(editor, prefab));
    }

    TEST_CASE("scene_assets - an entity made a prefab instance holds the prefab, by the command and by history") {
        editor_test::headless_editor editor = {};
        const std::string tree = editor.create_entity("Tree");
        const assets::asset_id prefab = id_in(
          editor.ok("prefab.create", core::json::object({{"entity", tree}, {"path", "tree"}}))
        );
        CHECK(loads(editor, prefab));
        (void) editor.context().assets()->collect();
        CHECK(state_of(editor, prefab) == asset_state::LOADED);

        SUBCASE("undone and done again") {
            (void) editor.ok("history.undo");
            (void) editor.ok("asset.unload_unused");
            REQUIRE(state_of(editor, prefab) == asset_state::UNLOADED);
            (void) editor.ok("history.redo");
            CHECK(loads(editor, prefab));
        }
        SUBCASE("the undo of a second prefab made of it goes back to the first") {
            const assets::asset_id second = id_in(
              editor.ok("prefab.create", core::json::object({{"entity", tree}, {"path", "oak"}}))
            );
            REQUIRE(second != prefab);
            REQUIRE(loads(editor, second));
            // The second one's file names the first, so it would keep it loaded.
            forget(editor);
            REQUIRE(state_of(editor, prefab) == asset_state::UNLOADED);
            (void) editor.ok("history.undo");
            CHECK(loads(editor, prefab));
        }
        (void) editor.context().assets()->collect();
        CHECK(state_of(editor, prefab) == asset_state::LOADED);
    }

    TEST_CASE("scene_assets - an asset the project does not know yet loads as soon as its file is there") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "late.png");
        const std::filesystem::path source = editor.project_directory() / "assets" / "late.png";
        const std::filesystem::path meta = editor.project_directory() / "assets" / "late.png.meta";
        const std::filesystem::path away = editor.project_directory() / "late";
        std::filesystem::create_directory(away);
        std::filesystem::rename(source, away / "late.png");
        std::filesystem::rename(meta, away / "late.png.meta");
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.scan());
        (void) editor.ok("asset.delete", core::json::object({{"asset", texture.to_string()}}));
        add_sprite(editor, editor.create_entity("Late"), texture);
        editor.pump(5);
        REQUIRE(state_of(editor, texture) == asset_state::UNLOADED);
        std::filesystem::rename(away / "late.png.meta", meta);
        std::filesystem::rename(away / "late.png", source);
        // Found and imported without a command, as the watcher does it.
        CONJURE_REQUIRE_OK(database.scan());
        editor.pump(2);
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        const std::array<assets::asset_id, 1> found = {texture};
        CONJURE_REQUIRE_OK(database.import(found, *editor.context().engine_context().jobs));
        CHECK(loads(editor, texture));
    }

    TEST_CASE("scene_assets - another scene lets go of what the edits of the last one brought in") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "old.png");
        add_sprite(editor, editor.create_entity("Old"), texture);
        REQUIRE(loads(editor, texture));
        (void) editor.ok("scene.save");
        SUBCASE("a new one") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Next"}}));
            CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        }
        SUBCASE("none") {
            (void) editor.ok("scene.close");
            CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        }
        SUBCASE("the same one opened again keeps it by its own load") {
            (void) editor.ok("scene.open", core::json::object({{"path", editor.context().scene_path()}}));
            CHECK(loads(editor, texture));
        }
        CHECK(editor.context().assets_of_scene().size() == 0);
    }

    TEST_CASE("scene_assets - what the running game brings in is the game's to load") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "spark.png");
        const std::string entity = editor.create_entity("Spark");
        add_sprite(editor, entity, texture);
        REQUIRE(loads(editor, texture));
        const std::optional<core::uuid> guid = core::uuid::parse(entity);
        REQUIRE(guid.has_value());
        core::result<ecs::entity_archive> archive = scene::scene_serializer::capture_subtree(
          editor.scene(),
          editor.scene().find_guid(*guid)
        );
        CONJURE_REQUIRE_OK(archive);
        const auto copied = std::make_shared<const ecs::entity_archive>(std::move(archive.value()));
        (void) editor.ok("play.start");
        forget(editor);
        REQUIRE(state_of(editor, texture) == asset_state::UNLOADED);
        // As a script's spawn does, outside any command.
        scene::instantiate_options options = {};
        options.guids = scene::guid_policy::REGENERATE_ALL;
        std::array<ecs::entity, 1> roots = {};
        CONJURE_REQUIRE_OK(editor.scene().instantiate_archive(copied, 1, options, roots));
        editor.pump(5);
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        // Stop puts the edited scene back, which names it.
        (void) editor.ok("play.stop");
        CHECK(loads(editor, texture));
    }

    TEST_CASE("scene_assets - an asset deleted while it still loads is given up, and its undo loads it") {
        editor_test::headless_editor editor = {};
        const testing::log_capture logs = {};
        const assets::asset_id texture = import_texture(editor, "short.png");
        add_sprite(editor, editor.create_entity("Short"), texture);
        REQUIRE(state_of(editor, texture) != asset_state::LOADED);
        (void) editor.ok("asset.delete", core::json::object({{"asset", "short.png"}}));
        editor.pump(10);
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        CHECK(logs.messages(core::log_level::ERR).empty());
        (void) editor.ok("history.undo");
        CHECK(loads(editor, texture));
    }

    TEST_CASE("scene_assets - what was tried and replaced goes when the scene is saved and when play starts") {
        editor_test::headless_editor editor = {};
        const assets::asset_id tried = import_texture(editor, "tried.png");
        const assets::asset_id kept = import_texture(editor, "kept.png");
        const std::string entity = editor.create_entity("Picture");
        add_sprite(editor, entity, tried);
        REQUIRE(loads(editor, tried));
        (void) editor.ok("component.set", core::json::object({
          {"entity", entity},
          {"path", "sprite.texture"},
          {"value", kept.to_string()},
        }));
        REQUIRE(loads(editor, kept));
        // Until then an undo finds it loaded.
        CHECK(state_of(editor, tried) == asset_state::LOADED);
        bool playing = false;
        SUBCASE("saved") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("saved under another name") {
            (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        }
        SUBCASE("played") {
            (void) editor.ok("play.start");
            playing = true;
        }
        CHECK(state_of(editor, tried) == asset_state::UNLOADED);
        CHECK(state_of(editor, kept) == asset_state::LOADED);
        CHECK(editor.context().assets_of_scene().size() == 1);
        if (playing) {
            (void) editor.ok("play.stop");
        }
        (void) editor.ok("history.undo");
        CHECK(loads(editor, tried));
    }

    TEST_CASE("scene_assets - an edit of one component asks for what that component names") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "game.png");
        const std::string entity = editor.create_entity("Both");
        add_sprite(editor, entity, texture);
        REQUIRE(loads(editor, texture));
        (void) editor.ok("play.start");
        // As if the game had put the texture there without loading it.
        forget(editor);
        REQUIRE(state_of(editor, texture) == asset_state::UNLOADED);
        (void) editor.ok("component.add", core::json::object({
          {"entity", entity},
          {"type", "conjure.renderer.mesh_renderer"},
          {"value", core::json::object({{"castsShadows", false}})},     // without a value nothing is written
        }));
        editor.pump(5);
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        CHECK(editor.context().assets_of_scene().size() == 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("scene_assets - an asset whose source is missing is asked for once the source is back") {
        editor_test::headless_editor editor = {};
        const assets::asset_id texture = import_texture(editor, "lost.png");
        const std::filesystem::path source = editor.project_directory() / "assets" / "lost.png";
        const std::filesystem::path away = editor.project_directory() / "lost.png";
        std::filesystem::rename(source, away);
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.scan());
        REQUIRE(database.status_of(texture) == assets::asset_record_status::MISSING_SOURCE);
        const testing::log_capture logs = {};
        add_sprite(editor, editor.create_entity("Lost"), texture);
        editor.pump(5);
        CHECK(state_of(editor, texture) == asset_state::UNLOADED);
        CHECK(logs.count(core::log_level::ERR) == 0);
        std::filesystem::rename(away, source);
        CONJURE_REQUIRE_OK(database.scan());
        CHECK(loads(editor, texture));
    }

    TEST_CASE("scene_assets - module reload collects an unreferenced payload even without a scene handle") {
        thing_module_loads() = 0;
        thing_loader_fails().store(false);
        const auto desc = thing_descriptor();
        editor_test::headless_editor editor = {};
        const auto id = import_thing(editor, desc);
        auto asset = editor.context().assets()->load(id);
        REQUIRE(loads(editor, id));
        asset.reset();
        REQUIRE(state_of(editor, id) == asset_state::LOADED);
        (void) editor.ok("module.reload", core::json::object({{"name", THING_MODULE}}));
        CHECK(state_of(editor, id) == asset_state::UNLOADED);
        CHECK(editor_test::pump_until(editor, [&] { return thing_module_loads() == 2; }));
    }

    TEST_CASE("scene_assets - a module leaves and comes back though the scene uses an asset of a type of its own") {
        thing_module_loads() = 0;
        thing_loader_fails().store(false);
        editor_test::headless_editor editor = {};
        modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().modules());
        modules::static_module_desc desc = {};
        desc.identifier = "scene_assets_plugin";
        desc.manifestJson =
          R"({"schema": 1, "name": "test.scene_assets_plugin", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
        desc.entry = modules::detail::static_entry<&thing_module_entry>();
        const core::result<modules::module_id> added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        REQUIRE(thing_module_loads() == 1);
        std::ofstream(editor.project_directory() / "assets" / "box.thing", std::ios::binary) << "box";
        const assets::asset_id thing = id_in(editor.ok(
          "asset.import",
          core::json::object({{"source", "box.thing"}})
        ));
        const auto state = [&]() {
            return manager.registry().state(manager.registry().find(core::string_id(THING_MODULE)));
        };
        const core::json::document name = core::json::object({{"name", THING_MODULE}});
        // Any component's reference counts: what the field expects is not checked here.
        add_sprite(editor, editor.create_entity("Holder"), thing);
        SUBCASE("reloaded") {
            REQUIRE(loads(editor, thing));
            (void) editor.ok("module.reload", name);
            CHECK(state_of(editor, thing) == asset_state::UNLOADED);
            CHECK(editor_test::pump_until(editor, [&] { return thing_module_loads() == 2; }));
        }
        SUBCASE("reloaded while the asset still loads") {
            (void) editor.ok("module.reload", name);
            CHECK(editor_test::pump_until(editor, [&] { return thing_module_loads() == 2; }));
        }
        SUBCASE("a reload of its scripts alone leaves the asset where it is") {
            REQUIRE(loads(editor, thing));
            (void) editor.ok("module.reload", core::json::object({{"name", THING_MODULE}, {"scope", "managed_only"}}));
            CHECK(state_of(editor, thing) == asset_state::LOADED);
            editor.pump(5);
            CHECK(thing_module_loads() == 1);
            CHECK(state_of(editor, thing) == asset_state::LOADED);
        }
        SUBCASE("an unload that refuses a module in use finds it in use") {
            REQUIRE(loads(editor, thing));
            (void) editor.ok("module.unload", name);
            editor.pump(5);
            CHECK(manager.pending_count() == 0);
            CHECK(state() == modules::module_state::LOADED);
            CHECK(state_of(editor, thing) == asset_state::LOADED);
        }
        SUBCASE("repaired after its loader had failed") {
            REQUIRE(loads(editor, thing));
            editor.log().allow_errors();
            thing_loader_fails().store(true);
            std::ofstream(editor.project_directory() / "assets" / "late.thing", std::ios::binary) << "late";
            const assets::asset_id late = id_in(editor.ok(
              "asset.import",
              core::json::object({{"source", "late.thing"}})
            ));
            add_sprite(editor, editor.create_entity("Late"), late);
            CHECK(editor_test::pump_until(editor, [&] { return state_of(editor, late) == asset_state::FAILED; }));
            thing_loader_fails().store(false);
            (void) editor.ok("module.reload", name);
            CHECK(editor_test::pump_until(editor, [&] { return thing_module_loads() == 2; }));
            CHECK(loads(editor, late));
        }
        SUBCASE("unloaded with its instances, and loaded later") {
            REQUIRE(loads(editor, thing));
            const testing::log_capture logs = {};
            (void) editor.ok(
              "module.unload",
              core::json::object({{"name", THING_MODULE}, {"policy", "remove_instances"}})
            );
            CHECK(editor_test::pump_until(editor, [&] { return state() != modules::module_state::LOADED; }));
            editor.pump(5);
            CHECK(state_of(editor, thing) == asset_state::UNLOADED);
            // Without the module nothing tries to load it.
            CHECK(logs.count(core::log_level::ERR) == 0);
            (void) editor.ok("module.load", name);
        }
        CHECK(loads(editor, thing));
        CHECK(state() == modules::module_state::LOADED);
    }

    #if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("scene_assets - a script lets go of a pending texture on every deletion path and Undo loads it") {
        editor_test::headless_editor editor = {};
        const testing::log_capture logs = {};
        const auto id = import_texture(editor, "box/short.png");
        attach_asset_script(editor, id);
        REQUIRE(state_of(editor, id) == asset_state::QUEUED);
        bool cleared = false;
        SUBCASE("delete the file") {
            (void) editor.ok("asset.delete", core::json::object({{"asset", id.to_string()}}));
        }
        SUBCASE("delete the folder") {
            (void) editor.ok("asset.delete_folder", core::json::object({{"path", "assets://box"}, {"force", true}}));
        }
        SUBCASE("resolve the reference while deleting") {
            auto args = core::json::object({{"asset", id.to_string()}, {"dryRun", true}});
            args.set("resolutions", core::json::array({
                core::json::object({{"asset", id.to_string()}, {"action", "clear"}})
            }));
            const auto preview = editor.ok("asset.delete", args);
            args.set("expected", preview.root()["expected"]);
            args.set("dryRun", false);
            (void) editor.ok("asset.delete", args);
            cleared = true;
        }
        CHECK(state_of(editor, id) == asset_state::UNLOADED);
        editor.pump(10);
        CHECK(state_of(editor, id) == asset_state::UNLOADED);
        CHECK(logs.messages(core::log_level::ERR).empty());
        if (!cleared) {
            CHECK(logs.contains(core::log_level::WARN, "is missing. Choose another asset in the Inspector."));
        }
        (void) editor.ok("history.undo");
        CHECK(loads(editor, id));
    }

    TEST_CASE("scene_assets - a script that Revert gives its prefab's picture again loads it (#395)") {
        editor_test::headless_editor editor = {};
        const auto id = import_texture(editor, "box/short.png");
        const std::string holder = attach_asset_script(editor, id);
        REQUIRE(loads(editor, id));
        (void) editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "holder"}}));
        // The copy's script names no picture any more, and nothing else in the scene does.
        (void) editor.ok("component.set", core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields.Link"}, {"value", ""},
        }));
        editor.pump(10);
        forget(editor);
        REQUIRE(state_of(editor, id) == asset_state::UNLOADED);
        // Revert brings the entity to the prefab's text, and its script names the picture again.
        (void) editor.ok("prefab.revert", core::json::object({{"entity", holder}}));
        CHECK(loads(editor, id));
        // And once more by Undo and Redo, which bring the step's rows.
        (void) editor.ok("history.undo");
        editor.pump(10);
        forget(editor);
        REQUIRE(state_of(editor, id) == asset_state::UNLOADED);
        (void) editor.ok("history.redo");
        CHECK(loads(editor, id));
    }

    TEST_CASE("scene_assets - a script's switch ends as the text says when the text gives it another value (#395)") {
        editor_test::headless_editor editor = {};
        const auto id = import_texture(editor, "box/short.png");
        const std::string holder = attach_asset_script(editor, id);
        const auto read = [&] {
            return editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
        };
        // A script is switched by itself, inside the set that holds it.
        const auto off = [&] {
            return !read().root()["value"]["scripts"][0]["enabled"].as_bool(true);
        };
        const auto names_picture = [&] {
            const std::string value = core::json::document::from_value(read().root()["value"]).to_canonical_string();
            return value.find(id.to_string()) != std::string::npos;
        };
        const auto switch_off = [&] {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", holder}, {"type", "script"}, {"script", 0}, {"enabled", false},
            }));
        };
        const auto clear_field = [&] {
            (void) editor.ok("component.set", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Link"}, {"value", ""},
            }));
        };
        const auto make_prefab = [&] {
            (void) editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "holder"}}));
        };
        SUBCASE("off in the prefab and in the copy: it stays off") {
            switch_off();
            make_prefab();
            clear_field();
            REQUIRE(off());
            REQUIRE_FALSE(names_picture());
            (void) editor.ok("prefab.revert", core::json::object({{"entity", holder}}));
            CHECK(names_picture());
            CHECK(off());
            (void) editor.ok("history.undo");
            CHECK_FALSE(names_picture());
            CHECK(off());
            (void) editor.ok("history.redo");
            CHECK(names_picture());
            CHECK(off());
        }
        SUBCASE("switched off in the copy alone: the step switches it too") {
            make_prefab();
            clear_field();
            switch_off();
            REQUIRE(off());
            // The prefab's script is on and names the picture: the Revert gives the copy both.
            (void) editor.ok("prefab.revert", core::json::object({{"entity", holder}}));
            CHECK(names_picture());
            CHECK_FALSE(off());
            // And the Undo takes both away again, in one step.
            (void) editor.ok("history.undo");
            CHECK_FALSE(names_picture());
            CHECK(off());
            (void) editor.ok("history.redo");
            CHECK(names_picture());
            CHECK_FALSE(off());
        }
    }

    TEST_CASE("scene_assets - script fields release module payloads on detach and reacquire on return") {
        thing_module_loads() = 0;
        thing_loader_fails().store(false);
        const auto desc = thing_descriptor();
        editor_test::headless_editor editor = {};
        const auto thing = import_thing(editor, desc);
        const auto name = core::json::object({{"name", THING_MODULE}});
        testing::log_capture logs = {};
        SUBCASE("repair a failed loader") {
            logs.allow_errors();
            editor.log().allow_errors();
            thing_loader_fails().store(true);
            attach_asset_script(editor, thing);
            const bool failed = editor_test::pump_until(editor, [&] {
                return state_of(editor, thing) == asset_state::FAILED;
            });
            thing_loader_fails().store(false);
            REQUIRE(failed);
            (void) editor.ok("module.reload", name);
        }
        SUBCASE("unload and load without changing the field") {
            attach_asset_script(editor, thing);
            REQUIRE(loads(editor, thing));
            (void) editor.ok("module.unload",
                core::json::object({{"name", THING_MODULE}, {"policy", "remove_instances"}}));
            auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().modules());
            REQUIRE(editor_test::pump_until(editor, [&] { return manager.pending_count() == 0; }));
            editor.pump(10);
            CHECK(state_of(editor, thing) == asset_state::UNLOADED);
            CHECK_FALSE(logs.contains("Choose another asset in the Inspector"));
            CHECK(logs.count(core::log_level::ERR) == 0);
            (void) editor.ok("module.load", name);
        }
        SUBCASE("repair a failed loader used by a component inside a held prefab") {
            const auto box = editor.create_entity("Box");
            add_sprite(editor, box, thing);
            REQUIRE(loads(editor, thing));
            const auto prefab = id_in(editor.ok("prefab.create",
                core::json::object({{"entity", box}, {"path", "box"}})));
            (void) editor.ok("entity.destroy", core::json::object({{"entity", box}}));
            forget(editor);
            REQUIRE(state_of(editor, thing) == asset_state::UNLOADED);
            logs.allow_errors();
            editor.log().allow_errors();
            thing_loader_fails().store(true);
            attach_asset_script(editor, prefab);
            const bool failed = editor_test::pump_until(editor, [&] {
                return state_of(editor, thing) == asset_state::FAILED;
            });
            thing_loader_fails().store(false);
            REQUIRE(failed);
            REQUIRE(loads(editor, prefab));
            (void) editor.ok("module.reload", name);
            CHECK(loads(editor, prefab));
        }
        SUBCASE("reloading a module whose asset a held prefab uses") {
            const auto box = editor.create_entity("Box");
            add_sprite(editor, box, thing);
            const auto prefab = id_in(editor.ok("prefab.create",
                core::json::object({{"entity", box}, {"path", "box"}})));
            (void) editor.ok("entity.destroy", core::json::object({{"entity", box}}));
            forget(editor);
            attach_asset_script(editor, prefab);
            REQUIRE(loads(editor, prefab));
            REQUIRE(loads(editor, thing));
            (void) editor.context().assets()->collect();
            REQUIRE(state_of(editor, thing) == asset_state::LOADED);
            (void) editor.ok("module.reload", name);
            CHECK(state_of(editor, prefab) == asset_state::UNLOADED);
            CHECK(state_of(editor, thing) == asset_state::UNLOADED);
            CHECK(loads(editor, prefab));
        }
        CHECK(editor_test::pump_until(editor, [&] { return thing_module_loads() == 2; }));
        CHECK(loads(editor, thing));
    }

    TEST_CASE("scene_assets - what a script brings in while a command runs it is the game's to load [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        const scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.is_assembly_loaded());
        const assets::asset_id texture = import_texture(editor, "lamp.png");
        const std::string lamp = editor.create_entity("Lamp");
        add_sprite(editor, lamp, texture);
        const core::json::document made = editor.ok(
          "prefab.create",
          core::json::object({{"entity", lamp}, {"path", "lamp"}})
        );
        const assets::asset_id prefab = id_in(made);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", lamp}}));
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const std::string host = editor.create_entity("Host");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", host},
          {"className", "Conjure.TestScripts.PrefabLifecycleProbe"},
          {"fields", core::json::object({{"Path", database.asset_path_of(prefab).value_or("")}})},
        }));
        // The game has it loaded; the edited scene names no asset at all.
        const assets::asset_handle loaded = editor.context().assets()->load(prefab);
        REQUIRE(loads(editor, prefab));
        (void) editor.ok("asset.unload_unused");
        REQUIRE(editor.context().assets_of_scene().size() == 0);
        const auto entities = [&]() {
            return editor.scene().world().entity_count();
        };

        usize before = entities();
        (void) editor.ok("play.start");
        CHECK(entities() > before);         // OnCreate
        CHECK(editor.context().assets_of_scene().size() == 0);
        before = entities();
        // script.reload loads the project's own build: a copy of the test scripts stands in for it.
        editor_test::write_script_build(editor.project_directory(), "", "Debug", editor_test::test_scripts_assembly());
        (void) editor.ok("script.reload");
        CHECK(entities() > before);         // OnReload
        CHECK(editor.context().assets_of_scene().size() == 0);
        // An edit meanwhile is still the editor's.
        (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab.to_string()}}));
        CHECK(editor.context().assets_of_scene().size() > 0);
        (void) editor.context().assets_of_scene().clear();
        (void) editor.ok("play.stop");      // OnDestroy
        CHECK(editor.context().assets_of_scene().size() == 0);
        CHECK_FALSE(runtime.runs_game_code());
    }
    #endif

    TEST_CASE("scene_assets - an edit asks for the assets of the entity it changes, however many the scene has") {
        constexpr i64 ENTITIES = 10000;
        editor_test::headless_editor editor = {};
        const assets::asset_id common = import_texture(editor, "common.png");
        const assets::asset_id single = import_texture(editor, "single.png");
        core::json::document components = core::json::object({
          {"sprite", core::json::object({{"texture", common.to_string()}})},
        });
        (void) editor.ok("entity.create_many", core::json::object({
          {"nameFormat", "Tile {i}"},
          {"count", ENTITIES},
          {"components", std::move(components)},
        }));
        const std::string entity = editor.create_entity("One");
        usize reports = 0;
        usize ids = 0;
        const core::event_subscription subscription = editor.scene().on_assets_bound().subscribe(
          [&](std::span<const assets::asset_id> bound) {
              ++reports;
              ids += bound.size();
          }
        );
        add_sprite(editor, entity, single);
        CHECK(reports == 1);
        CHECK(ids == 1);
        CHECK(loads(editor, single));
        // Frames without an edit ask for nothing.
        editor.pump(5);
        CHECK(reports == 1);
        CHECK(editor.context().assets_of_scene().size() == 2);
    }
#endif

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("regression - #390 a sound given to an audio source plays without opening the scene again") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_silent_wav(editor.project_directory() / "assets" / "wind.wav", 2.0);
        const assets::asset_id clip = id_in(editor.ok("asset.import", core::json::object({{"source", "wind.wav"}})));
        const std::string speaker = editor.create_entity("Speaker");
        (void) editor.ok("component.add", core::json::object({
          {"entity", speaker},
          {"type", "conjure.audio.audio_source"},
          {"value", core::json::object({{"clip", clip.to_string()}, {"loop", true}, {"spatial", false}})},
        }));
        CHECK(loads(editor, clip));
        (void) editor.ok("play.start");
        const audio::audio_engine *sound = editor.context().engine().context().audio;
        REQUIRE(sound != nullptr);
        CHECK(editor_test::pump_until(editor, [&] {
            return sound->active_voice_count() == 1;
        }));
        (void) editor.ok("play.stop");
    }
#endif
}
