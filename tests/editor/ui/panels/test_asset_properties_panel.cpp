#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/core/commands/asset_usage.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "gltf_test_builder.h"
#endif

#include <algorithm>
#include <array>
#include <filesystem>
#include <initializer_list>
#include <semaphore>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    struct properties_view {
        editor_test::headless_editor editor{editor_test::one_worker_options()};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit uiKit{};
        asset_properties_panel panel{};

        assets::asset_id add(std::string_view name) {
            const auto path = editor.project_directory() / "assets" / name;
            if (name.ends_with(".wav")) {
                (void) editor_test::write_silent_wav(path, 0.1);
            } else {
                (void) editor_test::write_tiny_png(path);
            }
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
            const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = database.find_by_path("assets://" + std::string(name));
            REQUIRE(id.has_value());
            return *id;
        }

        void frame() {
            editor_ui_test::draw_kit_panel(editor, panel, scope);
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        void paint() {
            const auto made = editor.ok("asset.create_material", core::json::object({{"path", "paint"}}));
            const auto id = core::uuid::parse(made.root()["uuid"].as_string());
            REQUIRE(id.has_value());
            panel.show(*id, true);
            (void) editor.ok("history.clear");
            wait_for("Metal");
        }

        std::string paint_file() {
            return editor_test::read_text_file(editor.project_directory() / "assets/paint.cmat");
        }

        const kit::record_item &base_colour_part(std::string_view key) {
            const auto &record = uiKit.kit().record();
            const auto &row = CONJURE_REQUIRE_NOT_NULL(record.find("baseColourFactor_value"));
            REQUIRE(row.kind == kit::widget_kind::VECTOR_FIELD);
            const auto part = std::ranges::find_if(record.items(), [&](const kit::record_item &item) {
                return item.bounds.min.y == row.bounds.min.y && record.key_of(item) == key;
            });
            REQUIRE(part != record.items().end());
            return *part;
        }

        void material_menu(std::string_view key) {
            const auto &row = CONJURE_REQUIRE_NOT_NULL(uiKit.kit().record().find(key));
            const math::vec2 label(row.bounds.min.x + 40.0f, row.bounds.centre().y);
            editor_ui_test::right_click_row(label, [this] { frame(); });
            REQUIRE(shows("Show As"));
            REQUIRE(shows("Copy As"));
        }

        void wait_for_colour() {
            const auto &record = uiKit.kit().record();
            frame();
            REQUIRE(editor_test::step_until([&] { frame(); }, [&] {
                const auto *field = record.find("##metallicFactor_value");
                return field != nullptr && !field->has(kit::item_state_flags::DISABLED);
            }));
        }

        void open_base_colour() {
            const auto &swatch = base_colour_part(kit::COLOUR_FIELD_SWATCH_KEY);
            REQUIRE(swatch.kind == kit::widget_kind::COLOUR_SWATCH);
            editor_ui_test::draw_kit_panel(editor, panel, scope, swatch.id);
        }

        math::vec2 drag_metal() {
            const auto &record = uiKit.kit().record();
            auto point = CONJURE_REQUIRE_NOT_NULL(record.find("##metallicFactor_value")).bounds.centre();
            scope.set_mouse(point, false);
            frame();
            scope.set_mouse(point, true);
            frame();
            for (u32 step = 0; step < 3; ++step) {
                point.x += 10.0f;
                scope.set_mouse(point, true);
                frame();
            }
            return point;
        }
#endif

        bool shows(std::string_view text) {
            const kit::frame_record &record = uiKit.kit().record();
            for (const kit::record_item &item : record.items()) {
                if (record.text_of(item) == text) {
                    return true;
                }
            }
            return false;
        }

        void activate(std::string_view key) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(uiKit.kit().record().find(key));
            editor_ui_test::draw_kit_panel(editor, panel, scope, item.id);
        }

        void change(std::string_view key, const core::json::init_value &value) {
            REQUIRE(panel.stage(editor.context(), key, value.to_document()));
        }

        std::string meta() {
            return editor_test::read_text_file(editor.project_directory() / "assets/brick.png.meta");
        }

        void wait_for(std::string_view text) {
            frame();
            REQUIRE(editor_test::step_until([&] { frame(); }, [&] { return shows(text); }));
        }

        void check_notice(std::string_view part, kit::colour_token colour) {
            const auto &record = uiKit.kit().record();
            const auto head = CONJURE_REQUIRE_NOT_NULL(record.find("asset_head")).bounds;
            const auto pad = uiKit.kit().tokens().px(kit::metric::PAD_CONTROL);
            const auto line = std::ranges::find_if(record.items(), [&](const kit::record_item &item) {
                return item.kind == kit::widget_kind::LABEL &&
                  record.text_of(item).find(part) != std::string_view::npos;
            });
            REQUIRE(line != record.items().end());
            CHECK(line->text == colour);
            CHECK(line->bounds.min.x == doctest::Approx(head.min.x + pad));
            CHECK(line->bounds.max.x <= head.max.x - pad);
        }
    };
}

TEST_SUITE("editor/ui/panels/asset_properties_panel") {
    TEST_CASE("asset_properties_panel - Used By waits for 15 quiet polls but starts again on poll 60 at latest") {
        resolving::usage_refresh quiet;
        CHECK_FALSE(quiet.due(100));
        for (int poll = 1; poll < 15; ++poll) {
            CHECK_FALSE(quiet.due(100));
        }
        CHECK(quiet.due(100));

        resolving::usage_refresh busy;
        for (u64 poll = 1; poll < 60; ++poll) {
            CHECK_FALSE(busy.due(100 + poll / 10));
        }
        CHECK(busy.due(106));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset_properties_panel - Used By reaches object 2048 in one frame with up to 64 scripts") {
        properties_view view;
        auto &editor = view.editor;
        const auto image = view.add("brick.png");
        view.panel.show(image, true);
        constexpr auto NONE = "Not used by any scene or prefab";
        view.wait_for(NONE);
        u32 scripted = 0;
        SUBCASE("ordinary objects") {}
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        SUBCASE("the first 64 have scripts") { scripted = 64; }
        SUBCASE("the 65th waits until the next frame") { scripted = 65; }
#endif
        for (u32 index = 0; index < scripted; ++index) {
            const auto entity = editor.create_entity("Actor");
            const auto fields = index == 64 ? core::json::object({{"Map", image.to_string()}}) :
              core::json::document::object();
            (void) editor.ok("script.attach", core::json::object({
              {"entity", entity}, {"className", "Game.Actor"}, {"fields", fields}
            }));
        }
        const u32 plain = 2047 - scripted;
        std::vector<ecs::entity> roots(plain);
        CONJURE_REQUIRE_OK(editor.scene().create_entities(plain, ecs::NULL_ENTITY, ecs::NULL_ENTITY, roots));
        const auto last = editor.create_entity("Last");
        if (scripted != 65) {
            (void) editor.ok("component.add", core::json::object({
              {"entity", last}, {"type", "sprite"}, {"value", core::json::object({{"texture", image.to_string()}})}
            }));
        }
        REQUIRE(editor.scene().roots().size() == 2048);
        view.frame();
        if (scripted == 65) {
            CHECK(view.shows(NONE));
            CHECK_FALSE(view.shows("test.scene.json"));
            view.frame();
        }
        CHECK(view.shows("test.scene.json"));
    }

    TEST_CASE("asset_properties_panel - Used By keeps the last answer through a drag until the same scene settles") {
        properties_view view;
        auto &editor = view.editor;
        const auto image = view.add("brick.png");
        view.panel.show(image, true);
        constexpr auto NONE = "Not used by any scene or prefab";
        view.wait_for(NONE);
        std::vector<ecs::entity> roots(2048);
        CONJURE_REQUIRE_OK(editor.scene().create_entities(2048, ecs::NULL_ENTITY, ecs::NULL_ENTITY, roots));
        const auto sprite = editor.create_entity("Last");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", image.to_string()}})}
        }));
        for (int edit = 0; edit < 3; ++edit) {
            editor.context().set_scene_dirty(true);
            view.frame();
            CHECK(view.shows(NONE));
            CHECK_FALSE(view.shows("Searching..."));
            CHECK_FALSE(view.shows("test.scene.json"));
        }
        view.frame();
        CHECK(view.shows("test.scene.json"));
        CHECK_FALSE(view.shows(NONE));
        // An answer that names a scene must survive the next drag too.
        for (int edit = 0; edit < 3; ++edit) {
            editor.context().set_scene_dirty(true);
            view.frame();
            CHECK(view.shows("test.scene.json"));
            CHECK_FALSE(view.shows(NONE));
        }
    }

    TEST_CASE("asset_properties_panel - Used By lists each saved user once and reveals the right file") {
        properties_view view;
        auto &editor = view.editor;
        const auto image = view.add("brick.png");
        const auto root = editor.project_directory() / "assets";
        const auto texture = image.to_string();
        const auto material = "{\"textures\":{\"baseColour\":\"" + texture + "\",\"emissive\":\"" + texture + "\"}}";
        editor_test::write_file_with_folders(root / "paint.cmat", material);
        (void) editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        const auto sprite = editor.create_entity("Sprite");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", texture}})}
        }));
        (void) editor.ok("prefab.create", core::json::object({{"entity", sprite}, {"path", "prefabs/brick"}}));
        // The copy gets its texture through the prefab. Give the saved scene a use of its own too.
        (void) editor.ok("component.add", core::json::object({
          {"entity", editor.create_entity("Wall")}, {"type", "sprite"},
          {"value", core::json::object({{"texture", texture}})}
        }));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "Next"}}));
        view.panel.show(image, true);
        view.frame();
        CHECK(view.shows("Searching..."));
        view.wait_for("brick.prefab.json");
        CHECK(view.shows("test.scene.json"));
        CHECK(view.shows("paint.cmat"));
        auto &kit = view.uiKit.kit();
        const auto &record = kit.record();
        CHECK(std::ranges::count_if(record.items(), [&](const auto &item) {
            return record.text_of(item) == "paint.cmat";
        }) == 1);
        const auto &row = CONJURE_REQUIRE_NOT_NULL(record.find("assets://prefabs/brick.prefab.json"));
        view.scope.set_mouse(row.bounds.centre(), false);
        view.frame();
        view.activate("assets://prefabs/brick.prefab.json");
        const auto link = kit.take_link();
        CHECK(link == "assets/prefabs/brick.prefab.json");
        // Give the link back to the workspace. It brings Assets forward and selects the file.
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        kit.follow_link(link);
        workspace.update(editor.context());
        view.scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            workspace.draw(editor.context());
        }
        view.scope.end_frame();
        auto &browser = CONJURE_REQUIRE_NOT_NULL(dynamic_cast<asset_browser_panel *>(workspace.find_panel("assets")));
        CHECK(browser.is_open());
        CHECK(browser.selected_path() == "assets://prefabs/brick.prefab.json");
    }

    TEST_CASE("asset_properties_panel - Used By follows unsaved additions and removals including Undo") {
        properties_view view;
        auto &editor = view.editor;
        const auto image = view.add("brick.png");
        const auto sprite = editor.create_entity("User");
        view.panel.show(image, true);
        constexpr auto NONE = "Not used by any scene or prefab";
        view.wait_for(NONE);
        (void) editor.ok("component.add", core::json::object({
          {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", image.to_string()}})}
        }));
        view.wait_for("test.scene.json");
        // Before a save, one search follows both edits and has already listed the open scene.
        (void) editor.ok("history.undo");
        view.wait_for(NONE);
        (void) editor.ok("history.redo");
        view.wait_for("test.scene.json");
        (void) editor.ok("scene.save");
        view.wait_for("test.scene.json");
        (void) editor.ok("component.remove", core::json::object({{"entity", sprite}, {"type", "sprite"}}));
        view.wait_for(NONE);
        CHECK_FALSE(view.shows("test.scene.json"));
        (void) editor.ok("history.undo");
        view.wait_for("test.scene.json");
        (void) editor.ok("scene.new", core::json::object({{"name", "Sketch"}, {"discard", true}}));
        (void) editor.ok("component.add", core::json::object({
          {"entity", editor.create_entity("Second")}, {"type", "sprite"},
          {"value", core::json::object({{"texture", image.to_string()}})}
        }));
        view.wait_for("Sketch");
        CHECK(view.shows("test.scene.json"));
        const auto &row = CONJURE_REQUIRE_NOT_NULL(view.uiKit.kit().record().find("Sketch"));
        CHECK(row.has(kit::item_state_flags::DISABLED));
        view.activate("Sketch");
        CHECK(view.uiKit.kit().take_link().empty());
    }

    TEST_CASE("asset_properties_panel - Used By keeps unsaved edit references across a level change") {
        properties_view view;
        auto &editor = view.editor;
        auto &context = editor.context();
        const auto removed = view.add("removed.png");
        const auto added = view.add("added.png");
        const auto game = view.add("game.png");
        const auto sprite = [&](const auto &id) {
            const auto entity = editor.create_entity("Picture");
            (void) editor.ok("component.add", core::json::object({
              {"entity", entity}, {"type", "sprite"}, {"value", core::json::object({{"texture", id.to_string()}})}
            }));
            return entity;
        };
        const auto original = sprite(removed);
        (void) editor.ok("scene.save");
        constexpr std::string_view AWAY = "assets://scenes/away.scene.json";
        (void) editor.ok("scene.new", core::json::object({{"name", "Away"}}));
        (void) sprite(game);
        (void) editor.ok("scene.save_as", core::json::object({{"path", AWAY}}));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test.scene.json"}}));
        (void) editor.ok("component.remove", core::json::object({{"entity", original}, {"type", "sprite"}}));
        (void) sprite(added);
        (void) editor.ok("play.start");
        CONJURE_REQUIRE_OK(context.scene_manager().load_file(context.filesystem(), AWAY, scene::load_mode::REPLACE));

        // Start each search after replacement, so no pre-Play cache can supply the result.
        view.panel.show(game, true);
        view.wait_for("away.scene.json");
        CHECK_FALSE(view.shows("test.scene.json"));
        view.panel.show(removed, true);
        view.wait_for("Not used by any scene or prefab");
        CHECK_FALSE(view.shows("test.scene.json"));
        view.panel.show(added, true);
        view.wait_for("test.scene.json");
        CHECK_FALSE(view.shows("away.scene.json"));
        (void) editor.ok("play.stop");
        (void) editor.ok("history.undo");
        view.wait_for("Not used by any scene or prefab");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("asset_properties_panel - Used By remembers the untitled scene and script fields from Play start") {
        properties_view view;
        auto &editor = view.editor;
        auto &context = editor.context();
        const auto image = view.add("map.png");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.new", core::json::object({{"name", "Sketch"}}));
        const auto actor = editor.create_entity("Actor");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", actor}, {"className", "Game.Actor"}, {"fields", core::json::object({{"Map", image.to_string()}})}
        }));
        (void) editor.ok("play.start");
        CONJURE_REQUIRE_OK(context.scene_manager().load_file(
          context.filesystem(), "assets://scenes/test.scene.json", scene::load_mode::REPLACE
        ));
        view.panel.show(image, true);
        view.wait_for("Sketch");
        const auto &row = CONJURE_REQUIRE_NOT_NULL(view.uiKit.kit().record().find("Sketch"));
        CHECK(row.has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(view.shows("test.scene.json"));
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("asset_properties_panel - Used By follows a model part in a saved array and a live child") {
        properties_view view;
        auto &editor = view.editor;
        editor_test::write_file_with_folders(
          editor.project_directory() / "assets/tree.gltf",
          R"({"asset":{"version":"2.0"},"materials":[{"name":"Bark"},{"name":"Leaf"}]})"
        );
        (void) editor.ok("asset.import", core::json::object({{"source", "tree.gltf"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto model = database.find_by_path("assets://tree.gltf");
        const auto leaf = database.find_by_path("assets://tree.gltf#material/1");
        REQUIRE(model.has_value());
        REQUIRE(leaf.has_value());
        const auto parent = editor.create_entity("Forest");
        const auto child = editor.create_entity("Tree", parent);
        const auto materials = core::json::array({leaf->to_string()});
        (void) editor.ok("component.add", core::json::object({
          {"entity", child}, {"type", "mesh_renderer"}, {"value", core::json::object({{"materials", materials}})}
        }));
        (void) editor.ok("prefab.create", core::json::object({{"entity", parent}, {"path", "trees"}}));
        // A new child of the copy belongs to the scene, even before the first save.
        (void) editor.ok("component.add", core::json::object({
          {"entity", editor.create_entity("Sapling", parent)}, {"type", "mesh_renderer"},
          {"value", core::json::object({{"materials", materials}})}
        }));
        for (const auto id : {*model, *leaf}) {
            view.panel.show(id, true);
            view.wait_for("trees.prefab.json");
            CHECK(view.shows("test.scene.json"));
        }
    }

    TEST_CASE("asset_properties_panel - Used By drops older answers and searches again on a database revision") {
        properties_view view;
        auto &editor = view.editor;
        const auto image = view.add("brick.png");
        const auto other = view.add("other.png");
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto file = editor.project_directory() / "assets/tree.gltf";
        editor_test::write_file_with_folders(file, R"({"asset":{"version":"2.0"},"images":[{"uri":"brick.png"}]})");
        CONJURE_REQUIRE_OK(database.add_file("assets://tree.gltf"));
        view.panel.show(image, true);
        view.frame();
        CHECK(view.shows("Searching..."));
        view.panel.show(other, true);
        view.frame();
        CHECK(view.shows("Searching..."));
        constexpr auto NONE = "Not used by any scene or prefab";
        view.wait_for(NONE);
        CHECK_FALSE(view.shows("tree.gltf"));
        view.panel.show(image, true);
        view.wait_for("tree.gltf");
        editor_test::write_file_with_folders(file, R"({"asset":{"version":"2.0"},"images":[{"uri":"other.png"}]})");
        // No change reported by the database yet. Repeated frames must keep the previous answer.
        for (int i = 0; i < 3; ++i) {
            view.frame();
            CHECK(view.shows("tree.gltf"));
            CHECK_FALSE(view.shows("Searching..."));
        }
        (void) view.add("third.png");
        view.frame();
        CHECK_FALSE(view.shows("Searching..."));
        CHECK(view.shows("tree.gltf"));
        view.wait_for(NONE);
        view.panel.show(other, true);
        view.wait_for("tree.gltf");
    }

    TEST_CASE("asset_properties_panel - Glow keeps its intensity with a packed default and copies its preview") {
        properties_view view = {};
        view.paint();
        (void) view.editor.ok("asset.set", core::json::object({
          {"asset", "paint.cmat"}, {"path", "emissiveFactor"}, {"value", core::json::array({2.0, 1.0, 0.5})}
        }));
        view.wait_for_colour();
        const auto before = view.paint_file();
        const auto entries = view.editor.context().undo().size();
        const auto &record = view.uiKit.kit().record();
        const auto glow = [&](std::string_view key) {
            const auto &row = CONJURE_REQUIRE_NOT_NULL(record.find("emissiveFactor_value"));
            REQUIRE(row.kind == kit::widget_kind::VECTOR_FIELD);
            const auto part = std::ranges::find_if(record.items(), [&](const kit::record_item &item) {
                return item.bounds.min.y == row.bounds.min.y && record.key_of(item) == key;
            });
            REQUIRE(part != record.items().end());
            return record.text_of(*part);
        };
        for (const std::string_view packed : {"hex", "integer"}) {
            (void) view.editor.ok("editor.preferences.set", core::json::object({{"colourForm", packed}}));
            view.frame();
            CHECK(glow("##x") == "2");
            CHECK(record.find("##baseColourFactor_value") != nullptr);
        }
        view.material_menu("emissiveFactor");
        view.activate("Show As");
        view.frame();
        const auto &hex = CONJURE_REQUIRE_NOT_NULL(record.find("hex"));
        CHECK(hex.has(kit::item_state_flags::DISABLED));
        CHECK(CONJURE_REQUIRE_NOT_NULL(record.find("integer")).has(kit::item_state_flags::DISABLED));
        view.scope.set_mouse(hex.bounds.centre(), false);
        for (int frame = 0; frame < 60; ++frame) {
            view.frame();
        }
        CHECK(view.shows("Hex can't hold colours brighter than white."));
        view.activate("hsva");
        view.frame();
        CHECK(glow("##z") == "200 %");
        CHECK(record.find("##baseColourFactor_value") != nullptr);
        view.material_menu("emissiveFactor");
        view.activate("Copy As");
        view.frame();
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(record.find("hex")).has(kit::item_state_flags::DISABLED));
        view.activate("hex");
        view.frame();
        CHECK(kit::clipboard_text() == "#ff8040");
        CHECK(view.paint_file() == before);
        CHECK(view.editor.context().undo().size() == entries);
    }

    TEST_CASE("asset_properties_panel - a solid colour paste keeps the hidden alpha and Cut Out exposes it") {
        properties_view view = {};
        view.paint();
        (void) view.editor.ok("asset.set", core::json::object({
          {"asset", "paint.cmat"}, {"path", "baseColourFactor[3]"}, {"value", 0.375}
        }));
        view.wait_for_colour();
        const auto before = view.paint_file();
        const auto entries = view.editor.context().undo().size();
        kit::set_clipboard_text("#00ff0080");
        view.material_menu("baseColourFactor");
        view.activate("Paste");
        view.frame();
        const auto after = view.paint_file();
        const auto saved = core::json::document::parse(after);
        CONJURE_REQUIRE_OK(saved);
        const auto colour = saved->root()["baseColourFactor"];
        CHECK(colour[0].as_f32(-1.0f) == 0.0f);
        CHECK(colour[1].as_f32() == 1.0f);
        CHECK(colour[2].as_f32(-1.0f) == 0.0f);
        CHECK(colour[3].as_f32() == 0.375f);
        CHECK(view.editor.context().undo().size() == entries + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.paint_file() == before);
        (void) view.editor.ok("history.redo");
        CHECK(view.paint_file() == after);
        (void) view.editor.ok("asset.set", core::json::object({
          {"asset", "paint.cmat"}, {"path", "alphaMode"}, {"value", "mask"}
        }));
        view.wait_for("Cut Out Below");
        const auto &alpha = view.base_colour_part("##w");
        CHECK(view.uiKit.kit().record().text_of(alpha) == "0.375");
    }

    TEST_CASE("asset_properties_panel - a colour drag cannot overwrite an outside edit or survive a form change") {
        properties_view view = {};
        view.paint();
        (void) view.editor.ok("editor.preferences.set", core::json::object({{"colourForm", "rgba255"}}));
        view.frame();
        auto &context = view.editor.context();
        const auto before = view.paint_file();
        const auto &red = view.base_colour_part("##x");
        REQUIRE(view.uiKit.kit().record().text_of(red) == "255");
        auto point = red.bounds.centre();
        view.scope.set_mouse(point, false);
        view.frame();
        view.scope.set_mouse(point, true);
        view.frame();
        for (int i = 0; i < 3; ++i) {
            point.x -= 10.0f;
            view.scope.set_mouse(point, true);
            view.frame();
        }
        REQUIRE(view.panel.can_undo_waiting(context));
        REQUIRE(view.paint_file() == before);
        SUBCASE("another tool writes the source before release") {
            const auto outside = before + " ";
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://paint.cmat", outside));
            view.scope.set_mouse(point, false);
            view.frame();
            CHECK(view.paint_file() == outside);
            view.check_notice("Could not change Colour.", kit::colour_token::WARNING);
        }
        SUBCASE("a live change of units cancels the original preview") {
            (void) view.editor.ok("editor.preferences.set", core::json::object({{"colourForm", "hsva"}}));
            view.frame();
            CHECK_FALSE(view.panel.can_undo_waiting(context));
            view.scope.set_mouse(point, false);
            view.frame();
            (void) view.editor.ok("editor.preferences.set", core::json::object({{"colourForm", "rgba255"}}));
            view.frame();
            view.frame();
            CHECK(view.paint_file() == before);
            CHECK(view.uiKit.kit().record().text_of(view.base_colour_part("##x")) == "255");
        }
        CHECK(context.undo().size() == 0);
        CHECK_FALSE(view.panel.can_undo_waiting(context));
    }

    TEST_CASE("asset_properties_panel - paint edits once on release or cancels without touching the file") {
        properties_view view = {};
        view.paint();
        auto &context = view.editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto revision = database.revision();
        const auto before = view.paint_file();
        const auto point = view.drag_metal();
        view.frame();
        CHECK(view.paint_file() == before);
        CHECK(database.revision() == revision);
        CHECK(context.undo().size() == 0);
        REQUIRE(view.panel.can_undo_waiting(context));
        bool committed = false;
        SUBCASE("release") {
            committed = true;
        }
        SUBCASE("local Undo") {
            CHECK(view.panel.undo_focused(context, true));
        }
        SUBCASE("Escape") {
            kit_test::key(ImGuiKey_Escape, true);
            view.frame();
            kit_test::key(ImGuiKey_Escape, false);
        }
        SUBCASE("switch to another file") {
            view.panel.show(view.add("new.png"), true);
        }
        SUBCASE("Play starts") {
            (void) view.editor.ok("play.start");
        }
        SUBCASE("outside edit") {
            const auto changed = before + " ";
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://paint.cmat", changed));
            view.scope.set_mouse(point, false);
            view.frame();
            CHECK(view.paint_file() == changed);
            CHECK(context.undo().size() == 0);
            CHECK_FALSE(view.shows("The last import failed"));
            view.check_notice("Could not change Metal.", kit::colour_token::WARNING);
            return;
        }
        view.scope.set_mouse(point, false);
        view.frame();
        view.frame();
        CHECK_FALSE(view.panel.can_undo_waiting(context));
        CHECK(view.panel.close_question(context).empty());
        if (committed) {
            CHECK(context.undo().size() == 1);
            const auto saved = core::json::document::parse(view.paint_file());
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved->root()["metallicFactor"].as_f32() > 0.0f);
            CHECK(CONJURE_REQUIRE_NOT_NULL(view.uiKit.kit().record().find("metallicFactor")).text ==
              kit::colour_token::BODY_TEXT);
            (void) view.editor.ok("history.undo");
        }
        CHECK(view.paint_file() == before);
    }

    TEST_CASE("asset_properties_panel - folded Glow stays folded across material changes and cancelled edits") {
        properties_view view = {};
        view.paint();
        const auto &record = view.uiKit.kit().record();
        REQUIRE(record.find("emissiveStrength") != nullptr);
        view.activate("glow");
        view.frame();
        REQUIRE(record.find("emissiveStrength") == nullptr);
        const auto point = view.drag_metal();
        REQUIRE(view.panel.undo_focused(view.editor.context(), true));
        view.scope.set_mouse(point, false);
        view.frame();
        CHECK(view.shows("Glow"));
        CHECK(record.find("emissiveStrength") == nullptr);
        const auto other = view.editor.ok("asset.create_material", core::json::object({{"path", "other"}}));
        const auto id = core::uuid::parse(other.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        view.panel.show(*id, true);
        view.wait_for("Metal");
        CHECK(view.shows("Glow"));
        CHECK(record.find("emissiveStrength") == nullptr);
        view.activate("glow");
        view.frame();
        CHECK(record.find("emissiveStrength") != nullptr);
    }

    TEST_CASE("asset_properties_panel - dragging one colour channel writes once and takes one Undo step") {
        properties_view view = {};
        view.paint();
        const auto before = view.paint_file();
        auto &history = view.editor.context().undo();
        REQUIRE(history.size() == 0);
        const auto &red = view.base_colour_part("##x");
        REQUIRE(red.kind == kit::widget_kind::NUMBER_FIELD);
        auto point = red.bounds.centre();
        view.scope.set_mouse(point, false);
        view.frame();
        view.scope.set_mouse(point, true);
        view.frame();
        for (u32 step = 0; step < 3; ++step) {
            point.x -= 10.0f;
            view.scope.set_mouse(point, true);
            view.frame();
            CHECK(view.paint_file() == before);
            CHECK(history.size() == 0);
        }
        REQUIRE(view.panel.can_undo_waiting(view.editor.context()));
        view.scope.set_mouse(point, false);
        view.frame();
        view.frame();
        CHECK_FALSE(view.panel.can_undo_waiting(view.editor.context()));
        REQUIRE(history.size() == 1);
        const auto after = view.paint_file();
        const auto saved = core::json::document::parse(after);
        CONJURE_REQUIRE_OK(saved);
        const auto colour = saved->root()["baseColourFactor"];
        REQUIRE(colour.size() == 4);
        CHECK(colour[0].as_f32() > 0.0f);
        CHECK(colour[0].as_f32() < 1.0f);
        CHECK(colour[1].as_f32() == 1.0f);
        CHECK(colour[2].as_f32() == 1.0f);
        CHECK(colour[3].as_f32() == 1.0f);
        (void) view.editor.ok("history.undo");
        CHECK(view.paint_file() == before);
        (void) view.editor.ok("history.redo");
        CHECK(view.paint_file() == after);
    }

    TEST_CASE("asset_properties_panel - cancelling a colour drag leaves its picker open for the next edit") {
        properties_view view = {};
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape ends a drag only with it
        view.paint();
        const auto before = view.paint_file();
        const auto &record = view.uiKit.kit().record();
        view.open_base_colour();
        view.frame();
        const auto area = CONJURE_REQUIRE_NOT_NULL(record.find("area")).bounds;
        const auto sample = area.centre();
        view.scope.set_mouse(sample, false);
        view.frame();
        view.scope.set_mouse(sample, true);
        view.frame();
        REQUIRE(view.panel.can_undo_waiting(view.editor.context()));
        SUBCASE("Escape during a drag") {
            kit_test::key(ImGuiKey_Escape, true);
            view.frame();
            kit_test::key(ImGuiKey_Escape, false);
        }
        SUBCASE("back to the starting white") {
            view.scope.set_mouse(area.min + math::vec2(1.0f), true);
            view.frame();
        }
        view.scope.set_mouse(area.min + math::vec2(1.0f), false);
        view.frame();
        view.frame();
        CHECK(view.paint_file() == before);
        CHECK(view.editor.context().undo().size() == 0);
        CHECK_FALSE(view.panel.can_undo_waiting(view.editor.context()));
        REQUIRE(record.find("area") != nullptr);
        view.scope.set_mouse(sample, false);
        view.frame();
        view.scope.set_mouse(sample, true);
        view.frame();
        view.scope.set_mouse(sample, false);
        view.frame();
        CHECK(view.editor.context().undo().size() == 1);
        CHECK(view.paint_file() != before);
    }

    TEST_CASE("asset_properties_panel - Undo retains disabled material rows until refresh and Play keeps them live") {
        properties_view view = {};
        view.paint();
        const auto &record = view.uiKit.kit().record();
        const auto point = view.drag_metal();
        view.scope.set_mouse(point, false);
        view.frame();
        REQUIRE(view.editor.context().undo().size() == 1);
        (void) view.editor.ok("history.undo");

        // No timer or race. Make the first frame after Undo wait for the new values.
        auto &jobs = CONJURE_REQUIRE_NOT_NULL(view.editor.context().engine_context().jobs);
        REQUIRE(jobs.worker_count() == 1);
        std::binary_semaphore entered(0);
        std::binary_semaphore release(0);
        const auto held = jobs.schedule([&] {
            entered.release();
            release.acquire();
        });
        entered.acquire();
        view.frame();
        release.release();
        jobs.wait(held);
        CHECK_FALSE(view.shows("Reading Material…"));
        CHECK(view.shows("Transparency"));
        const auto &waiting = CONJURE_REQUIRE_NOT_NULL(record.find("##metallicFactor_value"));
        CHECK(waiting.has(kit::item_state_flags::DISABLED));
        REQUIRE(editor_test::step_until([&] { view.frame(); }, [&] {
            const auto *field = record.find("##metallicFactor_value");
            return field != nullptr && !field->has(kit::item_state_flags::DISABLED);
        }));
        CHECK(CONJURE_REQUIRE_NOT_NULL(record.find("metallicFactor")).text == kit::colour_token::MUTED);
        const auto id = CONJURE_REQUIRE_NOT_NULL(record.find("##metallicFactor_value")).id;
        for (const auto action : {"play.start", "play.stop"}) {
            (void) view.editor.ok(action);
            view.frame();
            const auto &field = CONJURE_REQUIRE_NOT_NULL(record.find("##metallicFactor_value"));
            CHECK(field.id == id);
            CHECK_FALSE(field.has(kit::item_state_flags::DISABLED));
            CHECK(view.shows("Transparency"));
        }
    }

    TEST_CASE("asset_properties_panel - material rows use the preset, the picker, and the field menu") {
        properties_view view = {};
        view.paint();
        const auto &record = view.uiKit.kit().record();
        CHECK(view.shows("Surface"));
        CHECK(view.shows("Glow"));
        CHECK(view.shows("Transparency"));
        CHECK_FALSE(view.shows("Cut Out Below"));
        CHECK_FALSE(view.shows("Apply"));
        CHECK_FALSE(view.shows("Revert"));
        CHECK(CONJURE_REQUIRE_NOT_NULL(record.find("metallicFactor")).text == kit::colour_token::MUTED);
        const auto from = view.drag_metal();
        view.scope.set_mouse(from, false);
        view.frame();
        const auto at = CONJURE_REQUIRE_NOT_NULL(record.find("metallicFactor")).bounds.centre();
        editor_ui_test::right_click_row(at, [&view] { view.frame(); });
        REQUIRE(view.shows("Reset to default"));
        CHECK(record.find("Copy value") != nullptr);
        CHECK(record.find("Paste value") != nullptr);
        view.activate("Reset to default");
        view.frame();
        const auto reset = core::json::document::parse(view.paint_file());
        CONJURE_REQUIRE_OK(reset);
        CHECK(reset->root()["metallicFactor"].as_f32(-1.0f) == 0.0f);
        view.open_base_colour();
        view.frame();
        CHECK(std::ranges::any_of(record.items(), [](const kit::record_item &item) {
            return item.kind == kit::widget_kind::COLOUR_PICKER;
        }));
        const auto area = CONJURE_REQUIRE_NOT_NULL(record.find("area")).bounds;
        const auto before = view.paint_file();
        const auto count = view.editor.context().undo().size();
        view.scope.set_mouse(area.centre(), false);
        view.frame();
        view.scope.set_mouse(area.centre(), true);
        view.frame();
        const auto sample = area.centre() + math::vec2(8.0f, 8.0f);
        view.scope.set_mouse(sample, true);
        view.frame();
        CHECK(view.paint_file() == before);
        view.scope.set_mouse(sample, false);
        view.frame();
        CHECK(view.paint_file() != before);
        CHECK(view.editor.context().undo().size() == count + 1);
    }

    TEST_CASE("asset_properties_panel - Cut Out exposes a limit and typed Roughness survives Stop") {
        properties_view view = {};
        view.paint();
        (void) view.editor.ok("asset.set", core::json::object({
          {"asset", "paint.cmat"}, {"path", "alphaMode"}, {"value", "mask"}
        }));
        const auto before = view.paint_file();
        (void) view.editor.ok("play.start");
        view.wait_for("Cut Out Below");
        const auto &record = view.uiKit.kit().record();
        const auto point = CONJURE_REQUIRE_NOT_NULL(record.find("##roughnessFactor_value")).bounds.centre();
        for (const bool down : {false, false, true, false}) {
            view.scope.set_mouse(point, down);
            view.frame();
        }
        kit_test::type_text("0.75");
        view.frame();
        kit_test::key(ImGuiKey_Enter, true);
        view.frame();
        kit_test::key(ImGuiKey_Enter, false);
        view.frame();
        CHECK(view.editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        const auto saved = core::json::document::parse(view.paint_file());
        CONJURE_REQUIRE_OK(saved);
        CHECK(saved->root()["roughnessFactor"].as_f32() == 0.75f);
        (void) view.editor.ok("history.undo");
        CHECK(view.paint_file() == before);
    }

    TEST_CASE("asset_properties_panel - #487 texture picker and X are two guarded material edits") {
        properties_view view = {};
        const auto texture = view.add("brick.png");
        (void) view.add("sound.wav");
        view.paint();
        const auto before = view.paint_file();
        const auto &record = view.uiKit.kit().record();
        view.activate("slot_pick");
        view.frame();
        REQUIRE(record.count(kit::widget_kind::GRID_TILE) == 1);
        u32 tile = 0;
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::GRID_TILE) {
                tile = item.id;
            }
        }
        REQUIRE(tile != 0);
        editor_ui_test::draw_kit_panel(view.editor, view.panel, view.scope, tile);
        view.wait_for("brick.png");
        const auto painted = view.paint_file();
        CHECK(painted.find(texture.to_string()) != std::string::npos);
        view.activate("slot_clear");
        CHECK(view.paint_file() == before);
        CHECK(view.editor.context().undo().size() == 2);
        (void) view.editor.ok("history.undo");
        CHECK(view.paint_file() == painted);
        (void) view.editor.ok("history.undo");
        CHECK(view.paint_file() == before);
    }

    TEST_CASE("asset_properties_panel - a texture drop sets one slot, Clear is undoable and a sound is refused") {
        properties_view view = {};
        const auto texture = view.add("brick.png");
        const auto sound = view.add("sound.wav");
        view.paint();
        const auto before = view.paint_file();
        const auto &record = view.uiKit.kit().record();
        const auto point = CONJURE_REQUIRE_NOT_NULL(record.find("baseColour_slot")).bounds.centre();
        constexpr auto size = editor_ui_test::PANEL_SIZE;
        const auto drop = [&](assets::asset_id id) {
            editor_ui_test::drop_asset(view.editor, view.panel, view.scope, id.to_string(), point, {size.x, size.y});
        };
        drop(sound);
        CHECK(view.paint_file() == before);
        CHECK(view.editor.context().undo().size() == 0);
        drop(texture);
        const auto painted = view.paint_file();
        const auto material = core::json::document::parse(painted);
        CONJURE_REQUIRE_OK(material);
        CHECK(material->root()["textures"]["baseColour"].as_string() == texture.to_string());
        CHECK(view.editor.context().undo().size() == 1);
        CHECK_FALSE(view.shows("Use Linear"));
        const auto row = CONJURE_REQUIRE_NOT_NULL(record.find("baseColour")).bounds;
        editor_ui_test::right_click_row(row.centre(), [&view] { view.frame(); });
        view.activate("clear_texture");
        view.frame();
        CHECK(view.paint_file() == before);
        (void) view.editor.ok("history.undo");
        CHECK(view.paint_file() == painted);
    }

    TEST_CASE("asset_properties_panel - sRGB data maps offer a single guarded import unless settings are waiting") {
        properties_view view = {};
        const auto texture = view.add("brick.png");
        bool waiting = false;
        std::string slot = "normal";
        SUBCASE("normal with waiting settings") {
            view.panel.show(texture, true);
            view.wait_for("2 x 2");
            view.change("generateMips", false);
            waiting = true;
        }
        SUBCASE("metal and roughness") {
            slot = "metallicRoughness";
        }
        SUBCASE("occlusion") {
            slot = "occlusion";
        }
        SUBCASE("normal") {
            slot = "normal";
        }
        view.paint();
        const auto guard = view.meta();
        const auto &record = view.uiKit.kit().record();
        const auto point = CONJURE_REQUIRE_NOT_NULL(record.find(slot + "_slot")).bounds.centre();
        for (const bool down : {false, false, true, false}) {
            view.scope.set_mouse(point, down);
            view.frame();
        }
        kit_test::type_text("brick.png");
        view.frame();
        kit_test::key(ImGuiKey_Enter, true);
        view.frame();
        kit_test::key(ImGuiKey_Enter, false);
        view.wait_for("Use Linear");
        if (!waiting) {
            CHECK(view.shows("This texture uses sRGB. This map needs linear data."));
        }
        const auto paint = view.paint_file();
        const auto document = core::json::document::parse(paint);
        CONJURE_REQUIRE_OK(document);
        CHECK(document->root()["textures"][slot].as_string() == texture.to_string());
        const auto steps = view.editor.context().undo().size();
        view.activate("fix_" + slot);
        view.frame();
        CHECK(view.meta() == guard);
        if (waiting) {
            CHECK(view.shows("Resolve the waiting import settings first."));
            view.frame();
            CHECK(view.meta() == guard);
            CHECK(view.editor.context().undo().size() == steps);
            return;
        }
        CHECK(view.shows("Importing brick.png..."));
        view.frame();
        const auto updated = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(updated);
        CHECK(updated->settings.root()["colourSpace"].as_string() == "linear");
        CHECK(view.paint_file() == paint);
        CHECK(view.editor.context().undo().size() == steps + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == guard);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("asset_properties_panel - Apply explains how to place collision beside an edited prefab") {
        using testing::gltf_builder::gltf_test_builder;
        properties_view view = {};
        auto &context = view.editor.context();
        auto &files = context.filesystem();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::cube())});
        CONJURE_REQUIRE_OK(files.write_text_file("assets://desk.gltf", builder.build_embedded()));
        (void) view.editor.ok("asset.import", core::json::object({{"source", "desk.gltf"}}));
        const auto model = database.find_by_path("assets://desk.gltf");
        REQUIRE(model.has_value());
        (void) view.editor.ok("prefab.create", core::json::object({{"asset", model->to_string()}}));
        constexpr std::string_view SIBLING = "assets://desk.prefab.json";
        const auto original = files.read_text_file(SIBLING);
        CONJURE_REQUIRE_OK(original);
        auto edited = core::json::document::parse(*original);
        CONJURE_REQUIRE_OK(edited);
        edited->set("name", "Handmade");
        const auto text = edited->to_string();
        CONJURE_REQUIRE_OK(files.write_text_file(SIBLING, text));
        view.panel.show(*model, true);
        view.wait_for("None");
        view.change("collision", "exact");
        const auto before = context.undo().size();
        REQUIRE(view.panel.apply_all(context));
        view.wait_for("Exact");
        view.check_notice("edited", kit::colour_token::WARNING);
        view.check_notice("Create Prefab", kit::colour_token::WARNING);
        view.check_notice("drag", kit::colour_token::WARNING);
        CHECK(context.undo().size() == before + 1);
        const auto kept = files.read_text_file(SIBLING);
        CONJURE_REQUIRE_OK(kept);
        CHECK(*kept == text);

        CONJURE_REQUIRE_OK(files.write_text_file(SIBLING, *original));
        view.change("collision", "simplified");
        REQUIRE(view.panel.apply_all(context));
        view.wait_for("Simplified");
        const auto &record = view.uiKit.kit().record();
        CHECK_FALSE(std::ranges::any_of(record.items(), [&](const auto &item) {
            return record.text_of(item).find("edited") != std::string_view::npos;
        }));
    }

    TEST_CASE("asset_properties_panel - legacy model collision waits for Apply and Revert discards the edit") {
        using testing::gltf_builder::gltf_test_builder;
        properties_view view = {};
        auto &context = view.editor.context();
        auto &files = context.filesystem();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::cube())});
        CONJURE_REQUIRE_OK(files.write_text_file("assets://crate.gltf", builder.build_embedded()));
        (void) view.editor.ok("asset.import", core::json::object({{"source", "crate.gltf"}}));
        const auto model = database.find_by_path("assets://crate.gltf");
        REQUIRE(model.has_value());
        auto original = database.read_meta(*model);
        CONJURE_REQUIRE_OK(original);
        (void) original->settings.erase("collision");
        CONJURE_REQUIRE_OK(database.write_meta(*model, *original));
        (void) view.editor.ok("asset.reimport", core::json::object({{"asset", "crate.gltf"}}));
        (void) view.editor.ok("history.clear");
        view.panel.show(*model, true);
        view.wait_for("None");
        CHECK(view.shows("Collision"));
        view.change("collision", "exact");
        view.frame();
        view.activate("revert_import");
        view.frame();
        CHECK_FALSE(view.panel.can_undo_waiting(context));
        CHECK_FALSE(database.find_by_path("assets://crate.gltf#collision/0").has_value());
        CHECK(context.undo().size() == 0);
        view.change("collision", "simplified");
        REQUIRE(view.panel.apply_all(context));
        const auto applied = database.read_meta(*model);
        CONJURE_REQUIRE_OK(applied);
        CHECK(applied->settings.root()["collision"].as_string() == "simplified");
        CHECK(database.find_by_path("assets://crate.gltf#collision/0").has_value());
        REQUIRE(context.undo().size() == 1);
        (void) view.editor.ok("history.undo");
        const auto restored = database.read_meta(*model);
        CONJURE_REQUIRE_OK(restored);
        CHECK_FALSE(restored->settings.root().contains("collision"));
    }

    TEST_CASE("asset_properties_panel - Use default gives a model's Collision Exact, and nothing before that") {
        using testing::gltf_builder::gltf_test_builder;
        properties_view view = {};
        auto &context = view.editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::cube())});
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://crate.gltf", builder.build_embedded()));
        (void) view.editor.ok("asset.import", core::json::object({{"source", "crate.gltf"}}));
        const auto model = database.find_by_path("assets://crate.gltf");
        REQUIRE(model.has_value());
        // As projects from before the setting have it: nothing in the sidecar, which means none.
        auto original = database.read_meta(*model);
        CONJURE_REQUIRE_OK(original);
        (void) original->settings.erase("collision");
        SUBCASE("a sidecar without the setting") {}
        SUBCASE("None chosen by a person") {
            original->settings.set("collision", "none");
        }
        CONJURE_REQUIRE_OK(database.write_meta(*model, *original));
        (void) view.editor.ok("asset.reimport", core::json::object({{"asset", "crate.gltf"}}));
        (void) view.editor.ok("history.clear");
        const auto stored = [&] {
            const auto meta = database.read_meta(*model);
            CONJURE_REQUIRE_OK(meta);
            return meta->settings.to_string();
        };
        const auto before = stored();
        const auto &record = view.uiKit.kit().record();
        const auto open_menu = [&](std::string_view key) {
            const auto at = CONJURE_REQUIRE_NOT_NULL(record.find(key)).bounds.centre();
            editor_ui_test::right_click_row(at, [&view] { view.frame(); });
        };
        view.panel.show(*model, true);
        view.wait_for("None");
        open_menu("collision_value");
        REQUIRE(view.shows("Use default (Exact)"));
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(record.find("default")).has(kit::item_state_flags::DISABLED));
        CHECK(stored() == before);
        view.activate("default");
        view.wait_for("1 change");
        CHECK(stored() == before);
        REQUIRE(view.panel.apply_all(context));
        view.wait_for("Exact");
        const auto applied = database.read_meta(*model);
        CONJURE_REQUIRE_OK(applied);
        CHECK(applied->settings.root()["collision"].as_string() == "exact");
        CHECK(database.find_by_path("assets://crate.gltf#collision/0").has_value());
        // It is Exact now, so there is nothing left to set.
        open_menu("collision_value");
        CHECK(CONJURE_REQUIRE_NOT_NULL(record.find("default")).has(kit::item_state_flags::DISABLED));
        (void) view.editor.ok("history.undo");
        CHECK(stored() == before);
    }
#endif

    TEST_CASE("asset_properties_panel - model paint is read-only and opens its separate numbered copy") {
        using testing::gltf_builder::gltf_test_builder;
        properties_view view = {};
        auto &context = view.editor.context();
        auto &files = context.filesystem();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        gltf_test_builder builder = {};
        const auto paint = builder.add_material({.name = "Blue", .metallic = 0.5f});
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::quad(1.0f, paint))});
        const auto original = builder.build_embedded();
        CONJURE_REQUIRE_OK(files.write_text_file("assets://lamp.gltf", original));
        (void) view.editor.ok("asset.import", core::json::object({{"source", "lamp.gltf"}}));
        const auto model = database.find_by_path("assets://lamp.gltf");
        const auto part = database.find_by_path("assets://lamp.gltf#material/0");
        REQUIRE(model.has_value());
        REQUIRE(part.has_value());
        (void) view.editor.ok("asset.create_material", core::json::object({{"path", "Blue"}}));
        const auto first = database.find_by_path("assets://Blue.cmat");
        REQUIRE(first.has_value());
        CONJURE_REQUIRE_OK(files.write_text_file("assets://Blue 2.cmat.meta", "an orphan"));
        CONJURE_REQUIRE_OK(files.write_text_file("assets://Blue 3.cmat", "a file"));
        (void) view.editor.ok("history.clear");
        view.panel.show(*model, true);
        view.wait_for("Materials");
        view.activate("part_" + part->to_string());
        view.wait_for("Metal");
        CHECK(view.panel.shown() == *part);
        CHECK(view.shows("Make a Copy to Change"));
        for (const std::string_view key : {"back_to_model", "copy_material"}) {
            CAPTURE(key);
            const auto &record = view.uiKit.kit().record();
            const auto head = CONJURE_REQUIRE_NOT_NULL(record.find("asset_head")).bounds;
            const auto button = CONJURE_REQUIRE_NOT_NULL(record.find(key)).bounds;
            const f32 pad = kit::require_kit().tokens().px(kit::metric::PAD_CONTROL);
            CHECK(button.min.x == doctest::Approx(head.min.x + pad));
            CHECK(button.max.x == doctest::Approx(head.max.x - pad));
        }
        SUBCASE("the published values are disabled and copied into a new file") {
            CHECK_FALSE(view.panel.stage(context, "scale", core::json::document::object()));
        }
        SUBCASE("a stale click cannot copy the old part after re-export") {
            view.editor.log().allow_errors();
            auto edited = core::json::document::parse(original);
            CONJURE_REQUIRE_OK(edited);
            REQUIRE(edited->set_pointer("/materials/0/pbrMetallicRoughness/metallicFactor", 0.75));
            CONJURE_REQUIRE_OK(files.write_text_file("assets://lamp.gltf", edited->to_string()));
            (void) view.editor.ok("asset.reimport", core::json::object({{"asset", "lamp.gltf"}}));
            (void) view.editor.ok("history.clear");
            view.activate("copy_material");
            CHECK(view.panel.shown() == *part);
            CHECK(context.undo().size() == 0);
            CHECK_FALSE(files.exists("assets://Blue 4.cmat"));
            return;
        }
        const auto point = view.drag_metal();
        view.scope.set_mouse(point, false);
        view.frame();
        CHECK(context.undo().size() == 0);
        CHECK(editor_test::read_text_file(view.editor.project_directory() / "assets/lamp.gltf") == original);
        view.activate("back_to_model");
        CHECK(view.panel.shown() == *model);
        view.wait_for("Materials");
        view.activate("part_" + part->to_string());
        view.wait_for("Metal");
        view.activate("copy_material");
        view.wait_for("Metal");
        const auto copy = database.find_by_path("assets://Blue 4.cmat");
        REQUIRE(copy.has_value());
        CHECK(view.panel.shown() == *copy);
        CHECK(context.undo().size() == 1);
        CHECK(database.find_by_path("assets://Blue.cmat") == first);
        CHECK_FALSE(files.exists("assets://Blue 2.cmat"));
        const auto folder = view.editor.project_directory() / "assets";
        CHECK(editor_test::read_text_file(folder / "Blue 2.cmat.meta") == "an orphan");
        CHECK(editor_test::read_text_file(folder / "Blue 3.cmat") == "a file");
        CHECK(editor_test::read_text_file(folder / "lamp.gltf") == original);
    }

    TEST_CASE("asset_properties_panel - a failed material shows its last good fields disabled") {
        properties_view view = {};
        view.paint();
        view.editor.log().allow_errors();
        auto &context = view.editor.context();
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://paint.cmat", "{"));
        CHECK_FALSE(view.editor.send("asset.reimport", core::json::object({{"asset", "paint.cmat"}})).ok);
        view.wait_for("Metal");
        CHECK(view.shows("Reimport"));
        const auto point = view.drag_metal();
        view.scope.set_mouse(point, false);
        view.frame();
        CHECK(view.paint_file() == "{");
        CHECK_FALSE(view.panel.can_undo_waiting(context));
    }
#endif
    TEST_CASE("asset_properties_panel - a single click follows only while open and unlocked") {
        properties_view view = {};
        const auto first = view.add("first.png");
        const auto second = view.add("brick.png");
        view.frame();
        CHECK(view.shows("Choose a file in Assets to see its properties"));
        view.panel.set_open(false);
        view.panel.show(first, false);
        CHECK(view.panel.shown().is_null());
        view.panel.set_open(true);
        view.panel.show(first, false);
        view.wait_for("first.png");
        CHECK(view.uiKit.kit().icons().contains("asset_properties.lock"));
        const auto &lock = CONJURE_REQUIRE_NOT_NULL(view.uiKit.kit().record().find("keep_file"));
        editor_ui_test::draw_kit_panel(view.editor, view.panel, view.scope, lock.id);
        REQUIRE(view.panel.locked());
        view.panel.show(second, false);
        CHECK(view.panel.shown() == first);
        view.panel.show(second, true);
        CHECK(view.panel.shown() == second);
        view.panel.show(first, false);
        CHECK(view.panel.shown() == second);
        view.wait_for("2 x 2");
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("asset_properties_panel - Automatic waits for a matching import before naming storage or greying rows") {
        properties_view view = {};
        const auto id = view.add("bell.wav");
        bool forced = false;
        SUBCASE("the last import explicitly streamed a short clip") {
            forced = true;
        }
        SUBCASE("a waiting Stream over changes what Automatic would choose") {}
        const auto options = forced ? core::json::object({{"storage", "streamed"}}) :
          core::json::object({{"streamThresholdSeconds", 0.0}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        view.panel.show(id, true);
        view.wait_for("8,000 Hz");
        REQUIRE(view.shows("Automatic (music)"));
        REQUIRE(view.shows(forced ? "Streamed" : "Automatic (streamed)"));
        if (forced) {
            view.change("storage", "auto");
        } else {
            view.change("streamThresholdSeconds", 600.0);
        }
        view.frame();
        CHECK(view.shows("Automatic"));
        CHECK_FALSE(view.shows("Automatic (streamed)"));
        CHECK_FALSE(view.shows("Automatic (music)"));
        const auto &record = view.uiKit.kit().record();
        for (const auto key : {"forceMono_value", "sampleRate_value", "normalize_value"}) {
            const auto &control = CONJURE_REQUIRE_NOT_NULL(record.find(key));
            CHECK_FALSE(control.has(kit::item_state_flags::DISABLED));
        }
        view.activate("revert_import");
        view.frame();
        CHECK(view.shows("Automatic (music)"));
        CHECK(view.shows(forced ? "Streamed" : "Automatic (streamed)"));
    }

    TEST_CASE("asset_properties_panel - a greyed row still lets a person reset a waiting change") {
        properties_view view = {};
        const auto id = view.add("bell.wav");
        const auto options = core::json::object({{"streamThresholdSeconds", nullptr}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        view.panel.show(id, true);
        view.wait_for("8,000 Hz");
        view.change("streamThresholdSeconds", 120.0);
        view.change("storage", "streamed");
        view.frame();
        REQUIRE(view.shows("2 changes"));
        const auto &record = view.uiKit.kit().record();
        const auto &row = CONJURE_REQUIRE_NOT_NULL(record.find("streamThresholdSeconds"));
        REQUIRE(row.has(kit::item_state_flags::DISABLED));
        const auto point = math::vec2(row.bounds.min.x + 30.0f, row.bounds.centre().y);
        editor_ui_test::right_click_row(point, [&view] { view.frame(); });
        for (const auto key : {"copy", "default"}) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(record.find(key));
            CHECK_FALSE(item.has(kit::item_state_flags::DISABLED));
        }
        view.activate("default");
        view.wait_for("1 change");
        CHECK(view.shows("Streamed"));
    }

    TEST_CASE("asset_properties_panel - wrapped import warnings leave space at the panel edges") {
        properties_view view = {};
        const auto id = view.add("bell.wav");
        const auto options = core::json::object({{"storage", "streamed"}, {"forceMono", true}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "bell.wav"}, {"options", options}}));
        view.panel.show(id, true);
        view.wait_for("8,000 Hz");
        view.check_notice("forceMono", kit::colour_token::WARNING);
    }

    TEST_CASE("asset_properties_panel - Stream over keeps its finite edit when given infinity") {
        properties_view view = {};
        view.panel.show(view.add("clip.wav"), true);
        view.wait_for("8,000 Hz");
        const auto enter = [&view](const char *text) {
            const auto &record = view.uiKit.kit().record();
            const auto item = std::ranges::find(
              record.items(), kit::widget_kind::NUMBER_FIELD, &kit::record_item::kind
            );
            REQUIRE(item != record.items().end());
            const auto point = item->bounds.centre();
            for (const bool down : {false, false, true, false}) {
                view.scope.set_mouse(point, down);
                view.frame();
            }
            kit_test::type_text(text);
            view.frame();
            kit_test::key(ImGuiKey_Enter, true);
            view.frame();
            kit_test::key(ImGuiKey_Enter, false);
            view.frame();
        };
        enter("3.5");
        CHECK(view.shows("1 change"));
        enter("inf");
        REQUIRE(view.shows("1 change"));
        REQUIRE(view.panel.apply_all(view.editor.context()));
        const auto file = view.editor.project_directory() / "assets/clip.wav.meta";
        const auto meta = assets::parse_asset_meta(editor_test::read_text_file(file));
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().settings.root()["streamThresholdSeconds"].as_f64() == doctest::Approx(3.5));
    }

    TEST_CASE("asset_properties_panel - cooked facts and automatic sound settings follow the selected file") {
        properties_view view = {};
        const auto sound = view.add("bell.wav");
        const auto picture = view.add("brick.png");
        view.panel.show(picture, true);
        view.frame();
        view.panel.show(sound, true);
        view.wait_for("8,000 Hz");
        CHECK(view.shows("0:00.1"));
        CHECK(view.shows("As in the file"));
        CHECK(view.shows("Automatic (sound)"));
        CHECK(view.shows("Automatic (in memory)"));
        CHECK_FALSE(view.shows("2 x 2"));
        CHECK(view.shows(sound.to_string()));
        const auto disabled = [&view](kit::widget_kind kind) {
            const auto &record = view.uiKit.kit().record();
            return std::ranges::count_if(record.items(), [kind](const kit::record_item &item) {
                return item.kind == kind && item.has(kit::item_state_flags::DISABLED);
            });
        };
        CHECK(disabled(kit::widget_kind::CHECKBOX) == 0);
        CHECK(disabled(kit::widget_kind::NUMBER_FIELD) == 0);
        view.change("storage", "streamed");
        view.frame();
        CHECK(disabled(kit::widget_kind::CHECKBOX) == 2);
        CHECK(disabled(kit::widget_kind::PROPERTY_ROW) == 4);
        CHECK(disabled(kit::widget_kind::DROPDOWN) == 1);
        CHECK(disabled(kit::widget_kind::NUMBER_FIELD) == 1);
        view.change("storage", "pcm");
        view.frame();
        CHECK(disabled(kit::widget_kind::CHECKBOX) == 0);
        CHECK(disabled(kit::widget_kind::DROPDOWN) == 0);
        CHECK(disabled(kit::widget_kind::NUMBER_FIELD) == 1);
    }

#endif

    TEST_CASE("asset_properties_panel - a deferred import leaves space at the panel edges") {
        properties_view view = {};
        editor_test::put_off_pictures(view.editor, 1);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(view.editor.context().asset_database());
        const auto id = database.find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        view.panel.show(*id, true);
        view.wait_for("Waiting to import");
        view.check_notice("Waiting to import", kit::colour_token::MUTED);
    }

    TEST_CASE("asset_properties_panel - Pixels per Unit applies once without a numeric Sprite Sheet control") {
        properties_view view = {};
        view.panel.show(view.add("brick.png"), true);
        view.wait_for("2 x 2");
        const auto &record = view.uiKit.kit().record();
        const auto &row = CONJURE_REQUIRE_NOT_NULL(record.find("pixelsPerUnit"));
        const auto number = [](const kit::record_item &item) { return item.kind == kit::widget_kind::NUMBER_FIELD; };
        REQUIRE(std::ranges::count_if(record.items(), number) == 1);
        const auto field = std::ranges::find_if(record.items(), number);
        CHECK(field->bounds.min.y >= row.bounds.min.y);
        CHECK(field->bounds.max.y <= row.bounds.max.y);
        const auto &sheet = CONJURE_REQUIRE_NOT_NULL(record.find("spriteSheet"));
        const auto &cut = CONJURE_REQUIRE_NOT_NULL(record.find("cut_sheet"));
        CHECK(sheet.kind == kit::widget_kind::PROPERTY_ROW);
        CHECK(cut.kind == kit::widget_kind::BUTTON);
        CHECK(record.text_of(cut) == "Cut Sprite Sheet...");
        CHECK(cut.bounds.min.y >= sheet.bounds.min.y);
        CHECK(cut.bounds.max.y <= sheet.bounds.max.y);
        CHECK(record.find("spriteSheet_value") == nullptr);
        const auto before = view.meta();
        view.editor.clear_events();
        view.change("pixelsPerUnit", 65);
        view.frame();
        CHECK(view.meta() == before);
        view.activate("apply_import");
        view.frame();
        view.frame();
        const auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK(meta.value().settings.root()["pixelsPerUnit"].as_f64() == 65.0);
        CHECK(std::ranges::count_if(view.editor.events(), [](const auto &event) {
            return event.name == "asset.imported";
        }) == 1);
    }

    TEST_CASE("asset_properties_panel - the fold and label width key is shared but value controls belong to a file") {
        properties_view view = {};
        const auto first = view.add("brick.png");
        const auto other = view.add("slate.png");
        view.panel.show(first, true);
        view.wait_for("2 x 2");
        const auto &record = view.uiKit.kit().record();
        const auto fold = CONJURE_REQUIRE_NOT_NULL(record.find("settings")).id;
        const auto control = CONJURE_REQUIRE_NOT_NULL(record.find("generateMips_value")).id;
        view.panel.show(other, true);
        view.wait_for("2 x 2");
        const auto nextFold = CONJURE_REQUIRE_NOT_NULL(record.find("settings")).id;
        const auto nextControl = CONJURE_REQUIRE_NOT_NULL(record.find("generateMips_value")).id;
        CHECK(nextFold == fold);
        CHECK(nextControl != control);
    }

    TEST_CASE("asset_properties_panel - the change bar and tooltip explain the waiting edit") {
        properties_view view = {};
        view.panel.show(view.add("brick.png"), true);
        view.wait_for("2 x 2");
        std::string_view key = "generateMips";
        std::string_view hint = "Not applied yet. It was on.";
        SUBCASE("a switch") {
            view.change(key, false);
        }
        SUBCASE("a switch that was off") {
            view.change(key, false);
            REQUIRE(view.panel.apply_all(view.editor.context()));
            view.wait_for("2 x 2");
            view.change(key, true);
            hint = "Not applied yet. It was off.";
        }
        SUBCASE("a choice") {
            key = "colourSpace";
            hint = "Not applied yet. It was sRGB.";
            view.change(key, "linear");
        }
        view.frame();
        const auto &record = view.uiKit.kit().record();
        const auto &bar = CONJURE_REQUIRE_NOT_NULL(record.find("bar_line"));
        CHECK(bar.fill == kit::colour_token::HEAD);
        CHECK(bar.line == kit::colour_token::LINE2);
        const auto &apply = CONJURE_REQUIRE_NOT_NULL(record.find("apply_import"));
        CHECK(bar.bounds.height() > apply.bounds.height());
        CHECK(std::ranges::any_of(record.items(), [&](const auto &item) {
            return record.text_of(item) == "1 change" && item.text == kit::colour_token::BODY_TEXT;
        }));
        const auto row = CONJURE_REQUIRE_NOT_NULL(record.find(key)).bounds;
        view.scope.set_mouse(math::vec2(row.min.x + 30.0f, row.centre().y), false);
        for (int frame = 0; frame < 40; ++frame) {
            view.frame();
        }
        CHECK(std::ranges::any_of(record.items(), [&](const auto &item) {
            return item.kind == kit::widget_kind::LABEL && record.text_of(item).ends_with(hint);
        }));
    }

    TEST_CASE("asset_properties_panel - Apply imports two waiting rows once and undo restores the sidecar") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.wait_for("2 x 2");
        REQUIRE_FALSE(view.shows("Apply"));
        const auto before = view.meta();
        auto &context = view.editor.context();
        (void) view.editor.ok("history.clear");
        view.editor.clear_events();
        view.activate("generateMips_value");
        view.frame();
        CHECK(view.shows("1 change"));
        view.change("filter", "point");
        view.frame();
        CHECK(view.shows("2 changes"));
        const auto &record = view.uiKit.kit().record();
        CHECK(std::ranges::count_if(record.items(), [](const auto &item) {
            return item.kind == kit::widget_kind::DOT && item.fill == kit::colour_token::ACCENT;
        }) == 2);
        CHECK(view.meta() == before);
        CHECK(context.undo().size() == 0);
        CHECK_FALSE(view.editor.saw_event("asset.imported"));
        view.activate("apply_import");
        CHECK(view.panel.undo_focused(context));
        view.frame();
        REQUIRE(view.shows("Importing brick.png..."));
        CHECK(view.meta() == before);
        view.frame();
        auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root()["generateMips"].as_bool(true));
        CHECK(meta.value().settings.root()["filter"].as_string() == "point");
        CHECK(view.panel.close_question(context).empty());
        CHECK(std::ranges::count_if(view.editor.events(), [](const auto &event) {
            return event.name == "asset.imported";
        }) == 1);
        REQUIRE(context.undo().size() == 1);
        CHECK(context.undo().entries().back()->label == "Change import settings of 'brick.png'");
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
    }

    TEST_CASE("asset_properties_panel - Use default removes the member only when applied") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        const auto patch = core::json::object({{"generateMips", false}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "brick.png"}, {"options", patch}}));
        const auto before = view.meta();
        view.panel.show(id, true);
        view.wait_for("2 x 2");
        const auto &record = view.uiKit.kit().record();
        const auto at = CONJURE_REQUIRE_NOT_NULL(record.find("generateMips_value")).bounds.centre();
        editor_ui_test::right_click_row(at, [&view] { view.frame(); });
        CHECK(view.shows("Copy setting name"));
        REQUIRE(view.shows("Use default"));
        view.activate("default");
        view.wait_for("1 change");
        CHECK(view.meta() == before);
        REQUIRE(view.panel.apply_all(view.editor.context()));
        const auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root().contains("generateMips"));
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
    }

    TEST_CASE("asset_properties_panel - a deletion between Apply and progress needs a fresh click after Undo") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("generateMips", false);
        view.wait_for("1 change");
        auto &context = view.editor.context();
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto deleteFile = [&] {
            (void) view.editor.ok("asset.delete", core::json::object({{"asset", "brick.png"}}));
            REQUIRE_FALSE(database.contains(id));
        };
        std::string restored = {};
        const auto restore = [&] {
            (void) view.editor.ok("history.undo");
            REQUIRE(database.find_by_path("assets://brick.png") == id);
            // Undo reimports the restored file. Only a second import would come from the old Apply.
            restored = view.meta();
            view.editor.clear_events();
        };
        // The workspace can dispatch menu commands between the panel update and draw.
        const auto draw = [&] {
            view.scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                view.panel.draw(context);
            }
            view.scope.end_frame();
        };
        view.activate("apply_import");
        SUBCASE("absent at update and restored before draw") {
            deleteFile();
            view.panel.update(context);
            restore();
            draw();
            CHECK_FALSE(view.shows("Importing brick.png..."));
            CHECK(view.shows("1 change"));
        }
        SUBCASE("deleted after update and restored after draw") {
            view.panel.update(context);
            deleteFile();
            draw();
            CHECK(view.shows("Choose a file in Assets to see its properties"));
            CHECK(view.uiKit.kit().record().find("bar_line") == nullptr);
            restore();
        }
        for (int frame = 0; frame < 2; ++frame) {
            view.frame();
            CHECK_FALSE(view.shows("Importing brick.png..."));
            CHECK_FALSE(view.editor.saw_event("asset.imported"));
            CHECK(view.meta() == restored);
            CHECK(view.shows("1 change"));
        }
        REQUIRE(view.panel.close_question(context) == "Import settings of brick.png are not applied");
        view.activate("apply_import");
        view.frame();
        REQUIRE(view.shows("Importing brick.png..."));
        view.frame();
        CHECK(view.editor.saw_event("asset.imported"));
        const auto meta = assets::parse_asset_meta(view.meta());
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root()["generateMips"].as_bool(true));
        CHECK(view.panel.close_question(context).empty());
    }

    TEST_CASE("asset_properties_panel - a vanished source cancels the queued Apply and keeps its edit") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("generateMips", false);
        view.wait_for("1 change");
        auto &context = view.editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto before = view.meta();
        view.activate("apply_import");
        SUBCASE("gone before the progress frame") {}
        SUBCASE("gone after announcing the import") {
            view.frame();
            REQUIRE(view.shows("Importing brick.png..."));
        }
        CONJURE_REQUIRE_OK(context.filesystem().remove("assets://brick.png"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(id));
        view.editor.clear_events();
        view.frame();
        CHECK_FALSE(view.shows("Importing brick.png..."));
        CHECK_FALSE(view.shows("1 change"));
        CHECK_FALSE(view.shows("The last import failed"));
        CHECK_FALSE(view.panel.undo_focused(context, true));
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets/brick.png");
        CONJURE_REQUIRE_OK(database.mark_source_present(id));
        view.frame();
        view.frame();
        CHECK_FALSE(view.editor.saw_event("asset.imported"));
        CHECK(view.meta() == before);
        CHECK(view.shows("1 change"));
        CHECK(view.panel.close_question(context) == "Import settings of brick.png are not applied");
    }

    TEST_CASE("asset_properties_panel - hiding before the progress frame leaves the change for a fresh Apply") {
        properties_view view = {};
        view.panel.show(view.add("brick.png"), true);
        view.change("generateMips", false);
        view.wait_for("1 change");
        const auto before = view.meta();
        view.activate("apply_import");
        view.panel.set_open(false);
        view.frame();
        view.panel.set_open(true);
        view.frame();
        view.frame();
        CHECK(view.meta() == before);
        CHECK(view.shows("1 change"));
        view.change("generateMips", true);
        CHECK(view.panel.close_question(view.editor.context()).empty());
    }

    TEST_CASE("asset_properties_panel - only Revert or matching outside changes clear a file's waiting rows") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        const auto second = view.add("slate.png");
        auto &context = view.editor.context();
        view.panel.show(id, true);
        view.change("wrap", "mirror");
        view.change("generateMips", false);
        view.panel.show(second, true);
        view.change("filter", "point");
        CHECK(view.panel.close_question(context) == "Import settings of brick.png and 1 more file are not applied");
        view.panel.show(id, true);
        view.wait_for("2 changes");
        const auto options = core::json::object({{"wrap", "mirror"}, {"filter", "point"}});
        (void) view.editor.ok("asset.import", core::json::object({{"source", "brick.png"}, {"options", options}}));
        view.wait_for("1 change");
        CHECK(view.shows("Point"));
        const auto before = view.meta();
        view.activate("revert_import");
        view.frame();
        CHECK_FALSE(view.shows("Revert"));
        CHECK(view.meta() == before);
        CHECK(view.panel.close_question(context) == "Import settings of slate.png are not applied");
        view.panel.show(second, true);
        view.wait_for("1 change");
        view.change("filter", "linear");
        CHECK(view.panel.close_question(context).empty());
    }

    TEST_CASE("asset_properties_panel - a read-only sidecar names the file and remedy without a code or temp path") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("filter", "point");
        const auto before = view.meta();
        const auto file = view.editor.project_directory() / "assets/brick.png.meta";
        std::error_code error = {};
        const auto saved = std::filesystem::status(file, error).permissions();
        REQUIRE_FALSE(error);
        std::filesystem::permissions(file, std::filesystem::perms::owner_read, error);
        REQUIRE_FALSE(error);
        view.editor.log().allow_errors();
        const bool ok = view.panel.apply_all(view.editor.context());
        std::filesystem::permissions(file, saved, error);
        REQUIRE_FALSE(error);
        REQUIRE_FALSE(ok);
        CHECK(view.meta() == before);
        view.wait_for("The last import failed");
        const auto &record = view.uiKit.kit().record();
        std::string words = {};
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL) {
                words += std::string(record.text_of(item)) + " ";
            }
        }
        CHECK(words.find("assets://brick.png.meta") != std::string::npos);
        CHECK(words.find("The file is read-only.") != std::string::npos);
        CHECK(words.find("write to this file and try again.") != std::string::npos);
        CHECK(words.find("IO_ERROR") == std::string::npos);
        CHECK(words.find("replace '") == std::string::npos);
        CHECK(view.panel.apply_all(view.editor.context()));
        CHECK(view.meta() != before);
    }

    TEST_CASE("asset_properties_panel - a failed Apply keeps the current file's pending changes and exact bytes") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("filter", "point");
        auto &context = view.editor.context();
        const auto before = view.meta();
        view.editor.log().allow_errors();
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://brick.png", "bad image"));
        CHECK_FALSE(view.panel.apply_all(context));
        CHECK(view.meta() == before);
        CHECK_FALSE(view.panel.close_question(context).empty());
        view.wait_for("The last import failed");
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto error = database.last_import(id).failure;
        REQUIRE_FALSE(error.empty());
        const auto &record = view.uiKit.kit().record();
        std::string words = {};
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL) {
                words += std::string(record.text_of(item)) + " ";
            }
        }
        CHECK(words.find(error) != std::string::npos);
        CHECK(view.shows("1 change"));
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets/brick.png");
        SUBCASE("the next import succeeds outside the panel") {
            (void) view.editor.ok("asset.reimport", core::json::object({{"asset", id.to_string()}}));
            view.frame();
            CHECK_FALSE(view.shows("The last import failed"));
            CHECK_FALSE(view.panel.close_question(context).empty());
        }
        SUBCASE("the next import is Apply") {}
        REQUIRE(view.panel.apply_all(context));
        view.wait_for("Point");
        CHECK_FALSE(view.shows("The last import failed"));
        CHECK(view.panel.close_question(context).empty());
    }

    TEST_CASE("asset_properties_panel - Play leaves changes waiting and an Apply survives Stop as one entry") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.change("generateMips", false);
        auto &context = view.editor.context();
        const auto before = view.meta();
        (void) view.editor.ok("history.clear");
        (void) view.editor.ok("play.start");
        CHECK(view.meta() == before);
        REQUIRE_FALSE(view.panel.close_question(context).empty());
        REQUIRE(view.panel.apply_all(context));
        const auto applied = view.meta();
        CHECK(applied != before);
        CHECK(context.undo().size() == 0);
        CHECK(view.editor.ok("play.stop").root()["fileChanges"].as_u64() == 1);
        CHECK(view.meta() == applied);
        REQUIRE(context.undo().size() == 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.meta() == before);
    }

    TEST_CASE("asset_properties_panel - a failed import explains itself until the next successful import") {
        properties_view view = {};
        const auto id = view.add("brick.png");
        view.panel.show(id, true);
        view.wait_for("2 x 2");
        auto &database = CONJURE_REQUIRE_NOT_NULL(view.editor.context().asset_database());
        view.editor.log().allow_errors();
        CONJURE_REQUIRE_OK(view.editor.context().filesystem().write_text_file("assets://brick.png", "bad image"));
        const auto &jobs = view.editor.context().engine_context().jobs;
        CONJURE_REQUIRE_OK(database.import(std::array{id}, CONJURE_REQUIRE_NOT_NULL(jobs)));
        const std::string failure = database.last_import(id).failure;
        REQUIRE_FALSE(failure.empty());
        view.frame();
        CHECK(view.shows("The last import failed"));
        CHECK(view.shows("last good import"));
        CHECK(view.shows("Your scenes keep the version that worked last."));
        std::string message = {};
        const auto &record = view.uiKit.kit().record();
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL) {
                message += std::string(record.text_of(item)) + " ";
            }
        }
        CHECK(message.find(failure) != std::string::npos);
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets" / "brick.png");
        CONJURE_REQUIRE_OK(database.import(std::array{id}, CONJURE_REQUIRE_NOT_NULL(jobs)));
        view.frame();
        CHECK_FALSE(view.shows("The last import failed"));
        CHECK_FALSE(view.shows(failure));
    }
}
