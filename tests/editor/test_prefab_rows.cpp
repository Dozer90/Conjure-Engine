#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/commands/asset_usage.h"
#include "editor/core/prefab_changes.h"
#include "editor/core/property_display.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/prefab_view.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/screenshot_service.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;

namespace prefab_rows {

    [[nodiscard]] core::uuid id(u64 number) {
        return core::uuid(1, number);
    }

    [[nodiscard]] core::json::document document_of(const scene::prefab_file &file) {
        const auto written = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(written);
        auto parsed = core::json::document::parse(written.value());
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed).value();
    }

    [[nodiscard]] core::uuid import_parts(editor_test::headless_editor &editor, std::string_view name) {
        scene::prefab_file file = {};
        file.name = name;
        for (u32 index = 1; index <= 3; ++index) {
            scene::file_entity part = {};
            part.guid = id(index);
            part.components = core::json::object({{"conjure.scene.name", core::json::object({{"value", name}})}});
            if (index > 1) {
                part.place.parent.ids.push_back(id(1));
                part.place.order = index * scene::ORDER_STEP;
            }
            file.entities.push_back(std::move(part));
        }
        const std::string path = std::string(name) + ".prefab.json";
        CONJURE_REQUIRE_OK(document_of(file).write_file(editor.project_directory() / "assets" / path));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", path}}));
        return core::uuid::parse(imported.root()["uuid"].as_string()).value();
    }

    [[nodiscard]] scene::file_instance copy(u32 number, const core::uuid &asset) {
        scene::file_instance row = {};
        row.guid = id(number);
        row.prefab = asset;
        row.name = "Copy";
        row.place.order = number * scene::ORDER_STEP;
        return row;
    }

    [[nodiscard]] scene::prefab_file containing_copy(std::string_view name, const core::uuid &asset) {
        scene::prefab_file file = {};
        file.name = name;
        scene::file_entity root = {};
        root.guid = id(4);
        root.components = core::json::object({{"conjure.scene.name", core::json::object({{"value", name}})}});
        auto nested = copy(1, asset);
        nested.place.parent.ids.push_back(root.guid);
        file.entities.push_back(std::move(root));
        file.instances.push_back(std::move(nested));
        return file;
    }

    [[nodiscard]] scene::prefab_file read_level(const std::filesystem::path &path) {
        const auto parsed = core::json::document::parse_file(path);
        CONJURE_REQUIRE_OK(parsed);
        auto read = scene::read_prefab_file(parsed.value().root(), "level");
        CONJURE_REQUIRE_OK(read);
        return std::move(read).value();
    }

    [[nodiscard]] std::vector<std::string> users(editor_test::headless_editor &editor, core::uuid asset) {
        conjure::editor::resolving::usage_search search;
        const std::vector<conjure::editor::resolving::user_file> *rows = nullptr;
        REQUIRE(editor_test::pump_until(editor, [&] {
            rows = search.poll(editor.context(), asset);
            return rows != nullptr;
        }));
        std::vector<std::string> paths = {};
        for (const auto &row : *rows) {
            paths.push_back(row.path);
        }
        return paths;
    }

    [[nodiscard]] scene::copy_comparison example(
      std::string_view type, const core::json::document &before, const core::json::document &after
    ) {
        scene::copy_comparison data = {};
        data.root.ids = {id(1)};
        data.count = 1;
        auto &part = data.parts.emplace_back();
        part.edit.part = data.root;
        part.inherited.emplace().components.set(type, before);
        part.current.emplace().components.set(type, after);
        part.edit.components.set(type, core::json::object({{"set", after}}));
        return data;
    }

    [[nodiscard]] const editor::changes::line &find_row(
      const editor::changes::comparison &list, std::string_view label
    ) {
        const auto it = std::ranges::find(list.rows, label, &editor::changes::line::label);
        REQUIRE(it != list.rows.end());
        return *it;
    }

}   // namespace prefab_rows

TEST_SUITE("editor/prefab_rows") {
    using namespace prefab_rows;

    TEST_CASE("prefab changes - labels match the Inspector including abbreviations and field exceptions") {
        editor_test::headless_editor editor = {};
        const auto data = example("conjure.renderer.post_process",
          core::json::object({{"ssao", false}}), core::json::object({{"ssao", true}}));
        const auto list = editor::changes::lines_of(data, editor.context().components());
        REQUIRE(list.rows.size() == 1);
        CHECK(list.rows.front().label == "Post Process / Ambient Occlusion");
        CHECK(editor::ui::display::property_label("conjure.physics.rigid_body", "layer") == "Collision Layer");
        CHECK(editor::ui::display::property_label("conjure.renderer.post_process_volume", "manualEv100") == "EV100");
    }

    TEST_CASE("prefab changes - replacement names both files with full paths and raw identifiers") {
        editor_test::headless_editor editor = {};
        auto data = example("conjure.scene.name", core::json::document::object(), core::json::document::object());
        auto &part = data.parts.front();
        part.edit.part.ids.push_back(id(2));
        const auto old = import_parts(editor, "Red Paint");
        const auto next = import_parts(editor, "Blue Paint");
        part.inherited->prefab = old;
        part.edit.prefab = next;
        const auto compare = [&] {
            return editor::changes::lines_of(data, editor.context().components(), &editor.context());
        };
        const auto list = compare();
        REQUIRE(list.rows.size() == 1);
        const auto reply = list.describe();
        const auto row = reply.root()["changes"][0];
        CHECK(row["prefab"].as_string() == "Red Paint");
        CHECK(row["copy"].as_string() == "Blue Paint");
        CHECK(row["prefabPath"].as_string() == "Red Paint.prefab.json");
        CHECK(row["copyPath"].as_string() == "Blue Paint.prefab.json");
        CHECK(row["prefabValue"].as_string() == old.to_string());
        CHECK(row["copyValue"].as_string() == next.to_string());
        part.inherited->prefab = {};
        part.edit.prefab = id(900);
        const auto unavailable = compare();
        REQUIRE(unavailable.rows.size() == 1);
        CHECK(unavailable.rows[0].before == "None");
        CHECK(unavailable.rows[0].after == "Missing");
    }

    TEST_CASE("prefab changes - rotations show three angles and preserve a difference below one thousandth") {
        editor_test::headless_editor editor = {};
        const auto pose = [](f32 angle) {
            const auto q = math::quat(glm::radians(math::vec3(angle, 0.0f, 0.0f)));
            return core::json::object({{"rotation", core::json::array({q.x, q.y, q.z, q.w})}});
        };
        const auto data = example("conjure.scene.local_transform", pose(0.0f), pose(0.0001f));
        const auto list = editor::changes::lines_of(data, editor.context().components());
        const auto &angle = find_row(list, "Transform / Rotation");
        CHECK(angle.before == "X 0\xC2\xB0  Y 0\xC2\xB0  Z 0\xC2\xB0");
        CHECK(angle.after != angle.before);
        CHECK(angle.after.ends_with(" Z 0\xC2\xB0"));
        CHECK(angle.copyValue.root().size() == 4);
        CHECK(angle.copyValue.root()[0].as_f32() > 0.0f);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("prefab changes - colours have swatches and booleans and choices read like controls") {
        editor_test::headless_editor editor = {};
        const auto data = example("conjure.renderer.sprite",
          core::json::object({{"space", "SCREEN"}, {"colour", core::json::array({0.0, 0.0, 0.0, 0.5})}}),
          core::json::object({{"space", "WORLD"}, {"colour", core::json::array({1.0, 0.5, 0.2, 1.0})}}));
        const auto list = editor::changes::lines_of(data, editor.context().components());
        const auto &colour = find_row(list, "Sprite / Colour");
        CHECK(colour.before == "#00000080");
        CHECK(colour.after == "#ff8033");
        REQUIRE(colour.beforeColour.has_value());
        REQUIRE(colour.afterColour.has_value());
        CHECK((*colour.beforeColour)[3] == 128);
        CHECK((*colour.afterColour)[1] == 128);
        CHECK(find_row(list, "Sprite / Space").before == "Screen");
        CHECK(find_row(list, "Sprite / Space").after == "World");
        const auto flags = example("conjure.renderer.mesh_renderer", core::json::object({{"castsShadows", false}}),
          core::json::object({{"castsShadows", true}}));
        const auto switches = editor::changes::lines_of(flags, editor.context().components());
        REQUIRE(switches.rows.size() == 1);
        CHECK(switches.rows[0].before == "Off");
        CHECK(switches.rows[0].after == "On");
        CHECK(switches.rows[0].copyValue.root().as_bool());
    }

    TEST_CASE("prefab changes - angles and single precision values show without conversion noise") {
        editor_test::headless_editor editor = {};
        const auto camera = [](f64 fov, f64 nearPlane) {
            const auto fields = core::json::object({{"verticalFovRadians", fov}, {"nearPlane", nearPlane}});
            return core::json::object({{"cameraData", fields}});
        };
        const f64 stored = static_cast<f64>(0.1f);
        // Radians of no whole angle, as the single in the camera keeps them: 47.299999 and more digits in degrees.
        const f64 radians = static_cast<f64>(glm::radians(47.3f));
        const auto angle = example("conjure.renderer.camera", camera(1.0, 1.0), camera(radians, 1.0));
        const auto read = editor::changes::lines_of(angle, editor.context().components());
        const auto view = std::ranges::find_if(read.rows, [&](const auto &row) {
            return row.copyValue.root().as_f64() == radians;
        });
        REQUIRE(view != read.rows.end());
        CHECK(view->before == "57.296\xC2\xB0");
        CHECK(view->after == "47.3\xC2\xB0");
        const auto data = example("conjure.renderer.camera", camera(1.0, 1.0), camera(glm::radians(60.0), stored));
        const auto list = editor::changes::lines_of(data, editor.context().components());
        REQUIRE(list.rows.size() == 2);
        for (const auto &row : list.rows) {
            if (row.copyValue.root().as_f64() == stored) {
                CHECK(row.after == "0.1");
            } else {
                CHECK(row.after == "60\xC2\xB0");
                CHECK(row.copyValue.root().as_f64() == glm::radians(60.0));
            }
        }
    }
#endif

    TEST_CASE("prefab changes - both placement hints distinguish the whole root from eligibility") {
        editor_test::headless_editor editor = {};
        auto data = example("conjure.scene.name", core::json::object({{"value", "Car"}}),
          core::json::object({{"value", "Red car"}}));
        for (const bool inner : {false, true}) {
            if (inner) {
                data.root.ids.push_back(id(2));
                data.parts.front().edit.part = data.root;
            }
            const auto list = editor::changes::lines_of(data, editor.context().components());
            REQUIRE(list.rows.size() == 1);
            CHECK(list.rows[0].hint == list.apply_hint());
            CHECK(list.apply_hint().find("name, position, rotation, and scale") != std::string_view::npos);
            if (inner) {
                CHECK(list.apply_hint().starts_with("Apply All keeps the inner prefab"));
            } else {
                CHECK(list.apply_hint().starts_with("Apply All writes"));
                CHECK(list.apply_hint().find("Position alone does not enable Apply") != std::string_view::npos);
            }
        }
    }

    TEST_CASE("prefab rows - apply and revert one child each take one independent undo step") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto root = editor.create_entity("Car");
        const auto child = [&](std::string_view name) {
            const auto part = editor.ok("entity.create", core::json::object({{"name", name}, {"parent", root}}));
            return std::string(part.root()["guid"].as_string());
        };
        const auto horn = child("Horn");
        const auto tyre = child("Tyre");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        const auto path = editor.project_directory() / "assets/prefabs/car.prefab.json";
        const auto original = editor_test::read_text_file(path);
        (void) editor.ok("entity.rename", core::json::object({{"entity", horn}, {"name", "Siren"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", tyre}, {"name", "Spare"}}));
        const auto rows = [&] { return editor.ok("prefab.changes", core::json::object({{"entity", root}})); };
        const auto shown = rows();
        const auto action = [&](std::string_view value) {
            for (const auto row : shown.root()["changes"]) {
                if (row["copy"].as_string() == value) {
                    return core::json::object({{"entity", root}, {"change", row["key"]}});
                }
            }
            FAIL("Missing named change");
            return core::json::document{};
        };
        const auto first = action("Siren");
        const auto second = action("Spare");
        const auto steps = context.undo().size();
        const auto name = [&](const std::string &guid) {
            const auto result = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            return std::string(result.root()["name"].as_string());
        };
        SUBCASE("the reply counts only dropped overrides") {
            const auto reply = editor.ok("prefab.revert", first);
            CHECK(reply.root()["overrides"].as_u64() == 1);
            CHECK(rows().root()["overrides"].as_u64() == 1);
            CHECK(name(horn) == "Horn");
            CHECK(name(tyre) == "Spare");
            CHECK(context.undo().size() == steps + 1);
        }
        SUBCASE("two changes and two independent history records") {
            (void) editor.ok("prefab.apply", first);
            CHECK(context.undo().size() == steps + 1);
            const auto saved = editor_test::read_text_file(path);
            CHECK(saved.find("Siren") != std::string::npos);
            CHECK(saved.find("Spare") == std::string::npos);
            CHECK(name(tyre) == "Spare");
            CHECK(rows().root()["overrides"].as_u64() == 1);
            (void) editor.ok("prefab.revert", second);
            CHECK(context.undo().size() == steps + 2);
            CHECK(name(tyre) == "Tyre");
            CHECK(rows().root()["overrides"].as_u64() == 0);
            CHECK_FALSE(editor.send("prefab.apply", second).ok);
            CHECK_FALSE(editor.send("prefab.revert", first).ok);
            CHECK(context.undo().size() == steps + 2);
            (void) editor.ok("history.undo");
            CHECK(name(tyre) == "Spare");
            CHECK(editor_test::read_text_file(path) == saved);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(path) == original);
            CHECK(rows().root()["overrides"].as_u64() == 2);
            (void) editor.ok("history.redo");
            (void) editor.ok("history.redo");
            CHECK(name(horn) == "Siren");
            CHECK(name(tyre) == "Tyre");
            CHECK(editor_test::read_text_file(path) == saved);
            (void) editor.ok("scene.save");
            (void) editor.ok("scene.open", core::json::object({{"path", context.scene_path()}}));
            CHECK(name(horn) == "Siren");
            CHECK(name(tyre) == "Tyre");
            CHECK(rows().root()["overrides"].as_u64() == 0);
        }
        SUBCASE("source changed without a scan") {
            editor_test::write_file_with_folders(path, original + " ");
            CHECK_FALSE(editor.send("prefab.apply", first).ok);
            CHECK_FALSE(editor.send("prefab.revert", first).ok);
            CHECK(context.undo().size() == steps);
            CHECK(name(horn) == "Siren");
            CHECK(editor_test::read_text_file(path) == original + " ");
        }
    }

    TEST_CASE("regression - an object that came or went with its children is one change of the copy") {
        editor_test::headless_editor editor = {};
        const auto create = [&](std::string_view name, const std::string &parent) {
            const auto part = editor.ok("entity.create", core::json::object({{"name", name}, {"parent", parent}}));
            return std::string(part.root()["guid"].as_string());
        };
        const auto make_prefab = [&](const std::string &entity, std::string_view path) {
            (void) editor.ok("prefab.create", core::json::object({{"entity", entity}, {"path", path}}));
        };
        const auto root = editor.create_entity("Car");
        const auto wheel = create("Wheel", root);
        (void) create("Tyre", create("Rim", wheel));
        bool ownPrefab = false;
        SUBCASE("a wheel of the car's own") {}
        SUBCASE("a wheel that is a prefab too") {
            make_prefab(wheel, "prefabs/wheel");
            ownPrefab = true;
        }
        make_prefab(root, "prefabs/car");
        const auto path = editor.project_directory() / "assets/prefabs/car.prefab.json";
        const auto original = editor_test::read_text_file(path);
        const auto names = [&] {
            std::vector<std::string> all = {};
            const auto found = editor.ok("scene.query", core::json::object({{"limit", 100}}));
            for (const auto row : found.root()["rows"]) {
                all.emplace_back(row["path"].as_string());
            }
            std::ranges::sort(all);
            return all;
        };
        const std::vector<std::string> whole = {"Car", "Car/Wheel", "Car/Wheel/Rim", "Car/Wheel/Rim/Tyre"};
        REQUIRE(names() == whole);
        const auto list = [&] { return editor.ok("prefab.changes", core::json::object({{"entity", root}})); };
        // The only change, as the argument of Apply or Revert.
        const auto only = [&](std::string_view property, std::string_view copy) {
            const auto shown = list();
            const auto rows = shown.root()["changes"];
            REQUIRE(rows.size() == 1);
            CHECK(rows[0]["property"].as_string() == property);
            CHECK(rows[0]["copy"].as_string() == copy);
            CHECK(shown.root()["overrides"].as_u64() == 1);
            return core::json::object({{"entity", root}, {"change", rows[0]["key"]}});
        };
        const auto said = [&](std::string_view name) {
            return editor_test::read_text_file(path).find(name) != std::string::npos;
        };
        SUBCASE("removed, then reverted") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", wheel}}));
            REQUIRE(names() == std::vector<std::string>{"Car"});
            (void) editor.ok("prefab.revert", only("Wheel", "Removed"));
            CHECK(names() == whole);
            CHECK(list().root()["overrides"].as_u64() == 0);
            (void) editor.ok("history.undo");
            CHECK(names() == std::vector<std::string>{"Car"});
        }
        SUBCASE("removed, then applied") {
            const auto holds_wheel = [&] {
                const auto inside = core::json::document::parse(editor_test::read_text_file(path));
                CONJURE_REQUIRE_OK(inside);
                return ownPrefab ? inside.value().root()["instances"].size() != 0 : said("Tyre");
            };
            REQUIRE(holds_wheel());
            (void) editor.ok("entity.destroy", core::json::object({{"entity", wheel}}));
            (void) editor.ok("prefab.apply", only("Wheel", "Removed"));
            CHECK(names() == std::vector<std::string>{"Car"});
            CHECK(list().root()["changes"].size() == 0);
            CHECK(list().root()["overrides"].as_u64() == 0);
            CHECK_FALSE(holds_wheel());
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(path) == original);
            CHECK(only("Wheel", "Removed").root().contains("change"));
        }
        SUBCASE("added") {
            const auto horn = create("Horn", root);
            (void) create("Clapper", create("Bell", horn));
            const auto added = names();
            REQUIRE(added.size() == 7);
            const auto change = only("Horn", "Added");
            SUBCASE("and reverted") {
                (void) editor.ok("prefab.revert", change);
                CHECK(names() == whole);
                (void) editor.ok("history.undo");
                CHECK(names() == added);
            }
            SUBCASE("and applied") {
                (void) editor.ok("prefab.apply", change);
                CHECK(names() == added);
                CHECK(said("Horn"));
                CHECK(said("Bell"));
                CHECK(said("Clapper"));
                CHECK(list().root()["changes"].size() == 0);
                CHECK(list().root()["overrides"].as_u64() == 0);
                (void) editor.ok("history.undo");
                CHECK(names() == added);
                CHECK(editor_test::read_text_file(path) == original);
            }
        }
    }

    TEST_CASE("prefab changes - a number shows three decimals, and all of them when they tell two values apart") {
        editor_test::headless_editor editor = {};
        const auto place = [](f64 x, f64 y, f64 z) {
            return core::json::object({{"position", core::json::array({x, y, z})}});
        };
        const auto row_of = [&](const core::json::document &before, const core::json::document &after) {
            const auto data = example("conjure.scene.local_transform", before, after);
            return find_row(editor::changes::lines_of(data, editor.context().components()), "Transform / Position");
        };
        const auto far = row_of(place(0.0, 1.0, 0.0), place(-1.9802334, 1.2, 0.0004));
        CHECK(far.before == "[0, 1, 0] m");
        CHECK(far.after == "[-1.98, 1.2, 4e-04] m");
        CHECK(far.afterWhole == "[-1.9802334, 1.2, 4e-04] m");
        const auto close = row_of(place(1.00001, 0.0, 0.0), place(1.00002, 0.0, 0.0));
        CHECK(close.before == "[1.00001, 0, 0] m");
        CHECK(close.after == "[1.00002, 0, 0] m");
    }

    TEST_CASE("prefab changes - a row has the icon the Hierarchy gives its object") {
        editor_test::headless_editor editor = {};
        scene::copy_comparison data = {};
        data.root.ids = {id(1)};
        const auto add = [&](u64 number, std::string_view name, bool isCopy, bool camera) {
            auto &part = data.parts.emplace_back();
            part.edit.part.ids = {id(number)};
            auto &side = part.current.emplace();
            side.name = name;
            if (isCopy) {
                side.prefab = assets::asset_id(core::uuid(9, 9));
            }
            if (camera) {
                side.components.set("conjure.renderer.camera", core::json::document::object());
            }
        };
        add(2, "Seat", true, false);
        add(3, "Mirror", false, true);
        add(4, "Horn", false, false);
        const auto list = editor::changes::lines_of(data, editor.context().components());
        CHECK(find_row(list, "Seat").icon == "entity.prefab");
        CHECK(find_row(list, "Mirror").icon == "entity.camera");
        CHECK(find_row(list, "Horn").icon == "entity.group");
    }

    TEST_CASE("prefab.changes - querying a renamed child reports both values without changing history") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Car");
        const auto child = editor.ok("entity.create", core::json::object({{"name", "Horn"}, {"parent", root}}));
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/car"}}));
        (void) editor.ok("entity.rename", core::json::object({{"entity", child.root()["guid"]}, {"name", "Siren"}}));
        const auto steps = editor.context().undo().size();
        const auto revision = editor.context().revision();
        const auto kept = editor.context().kept_scene_text();
        const auto answer = editor.ok("prefab.changes", core::json::object({{"entity", root}}));
        CHECK(answer.root()["overrides"].as_u64() == 1);
        CHECK(answer.root()["path"].as_string().ends_with("car.prefab.json"));
        bool named = false;
        for (const auto row : answer.root()["changes"]) {
            if (row["prefab"].as_string() == "Horn") {
                CHECK(row["copy"].as_string() == "Siren");
                CHECK_FALSE(row["placement"].as_bool());
                named = true;
            }
        }
        CHECK(named);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().kept_scene_text() == kept);
        CHECK_FALSE(editor.send("prefab.changes", core::json::object({{"entity", child.root()["guid"]}})).ok);
    }

    TEST_CASE("prefab.changes - a document token reads the child copy without reaching the parked level") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto wheel = import_parts(editor, "Wheel");
        const auto car = containing_copy("Car", wheel);
        CONJURE_REQUIRE_OK(document_of(car).write_file(editor.project_directory() / "assets" / "Car.prefab.json"));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "Car.prefab.json"}}));
        const auto vehicle = core::uuid::parse(imported.root()["uuid"].as_string()).value();
        const auto parked = editor.create_entity("Parking");
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(vehicle));
        auto &front = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        const auto children = front.scene.tree().children_of(front.root);
        REQUIRE(children.size() == 1);
        const auto guid = front.scene.guid_of(children.front());
        REQUIRE(guid.has_value());
        editor::protocol_request request = {};
        request.command = "prefab.changes";
        request.document = front.token;
        request.clientId = editor.client_id();
        request.args = core::json::object({{"entity", guid->to_string()}});
        const auto before = front.history.size();
        const auto response = context.dispatcher().dispatch(request);
        REQUIRE(response.has_value());
        REQUIRE(response->ok);
        CHECK(response->result.root()["guid"].as_string() == guid->to_string());
        CHECK(response->result.root()["path"].as_string().ends_with("Wheel.prefab.json"));
        CHECK(front.history.size() == before);
        CHECK_FALSE(front.dirty);
        context.leave_prefab();
        CHECK(context.undo().size() == steps);
        CHECK_FALSE(context.scene().find_guid(core::uuid::parse(parked).value()).is_null());
    }

    TEST_CASE("prefab.changes - root placement is shown separately and retained entries stay inactive") {
        editor_test::headless_editor editor = {};
        scene::copy_comparison data = {};
        data.root.ids = {id(1)};
        auto &part = data.parts.emplace_back();
        part.edit.part = data.root;
        const auto key = "conjure.scene.local_transform";
        part.inherited.emplace().components.set(key, core::json::object({{"position", core::json::array({0, 0, 0})}}));
        part.current.emplace().components.set(key, core::json::object({{"position", core::json::array({1, 0, 0})}}));
        part.edit.components.set(key, core::json::object({{"set", part.current->components.root()[key]}}));
        data.parts.emplace_back().edit.part.ids = {id(1), id(17)};
        auto &added = data.parts.emplace_back();
        added.edit.part.ids = {id(4)};
        added.current.emplace().name = "Mirror";
        data.count = 1;
        const auto list = editor::changes::lines_of(data, editor.context().components());
        CHECK(list.count == 1);
        REQUIRE(list.rows.size() == 3);
        CHECK(list.rows[0].label == "Mirror");
        CHECK(list.rows[0].after == "Added");
        CHECK(list.rows[1].placement);
        CHECK(list.rows[1].before == "[0, 0, 0] m");
        CHECK(list.rows[1].after == "[1, 0, 0] m");
        CHECK(list.rows[2].unavailable);
        CHECK(list.rows[2].after == "Unavailable");
    }

    TEST_CASE("prefab changes - hierarchy moves distinguish parent identity, names and sibling order") {
        editor_test::headless_editor editor = {};
        scene::copy_comparison copyData = {};
        copyData.root.ids = {id(1)};
        auto &seat = copyData.parts.emplace_back();
        seat.edit.part.ids = {id(1), id(2)};
        seat.edit.place.emplace();
        auto &left = seat.inherited.emplace();
        left.parent.ids = {id(1), id(3)};
        left.parentName = "Body";
        left.parentHierarchy = "Car / Front / Cab";
        left.position = 1;
        auto &right = seat.current.emplace();
        right.name = "Seat";
        right.parent.ids = {id(1), id(4)};
        right.parentName = "Cab";
        right.parentHierarchy = "Car / Rear / Cab";
        right.position = 3;
        const auto compare = [&] {
            return editor::changes::lines_of(copyData, editor.context().components());
        };
        const auto first = compare();
        REQUIRE(first.rows.size() == 1);
        CHECK(first.rows[0].label == "Seat");
        CHECK(first.rows[0].before == "Under Body");
        CHECK(first.rows[0].after == "Under Cab");
        CHECK(first.rows[0].hint == "Moved in the Hierarchy from Body to Cab.");
        left.parentName = "Cab";
        const auto names = compare();
        REQUIRE(names.rows.size() == 1);
        CHECK(names.rows[0].before == "Under Car / Front / Cab");
        CHECK(names.rows[0].after == "Under Car / Rear / Cab");
        CHECK(names.rows[0].hint == "Moved in the Hierarchy from Car / Front / Cab to Car / Rear / Cab.");
        left.parent = right.parent;
        const auto order = compare();
        REQUIRE(order.rows.size() == 1);
        CHECK(order.rows[0].oldPosition == 1);
        CHECK(order.rows[0].newPosition == 3);
        CHECK(order.rows[0].hint == "Moved in the Hierarchy. Still under Cab.");
        seat.edit.place.reset();
        seat.movedOut = true;
        right.parent = {};
        right.parentName = "Scene";
        const auto outside = compare();
        REQUIRE(outside.rows.size() == 1);
        CHECK(outside.rows[0].after == "Under Scene");
    }

    TEST_CASE("prefab changes - a light switch and its range share a count but have distinct keys") {
        editor_test::headless_editor editor = {};
        scene::copy_comparison data = {};
        data.root.ids = {id(1)};
        data.count = 1;
        auto &lamp = data.parts.emplace_back();
        lamp.edit.part.ids = {id(1), id(2)};
        lamp.inherited.emplace().components =
          core::json::document::parse(R"({"conjure.renderer.light":{"lightData":{"range":8}}})").value();
        lamp.current.emplace().name = "Lamp";
        lamp.current->components = core::json::document::parse(
          R"({"conjure.renderer.light":{"lightData":{"range":12}},"conjure.renderer.light:off":{}})"
        ).value();
        lamp.edit.components = core::json::document::parse(
          R"({"conjure.renderer.light":{"set":{"lightData":{"range":12}}},"conjure.renderer.light:off":{"add":{}}})"
        ).value();
        const auto list = editor::changes::lines_of(data, editor.context().components());
        CHECK(list.count == 1);
        REQUIRE(list.rows.size() == 2);
        CHECK(list.rows[0].key != list.rows[1].key);
        const auto &range = list.rows[list.rows[0].label == "Lamp / Range" ? 0 : 1];
        CHECK(range.label == "Lamp / Range");
        CHECK(range.before == "8 m");
        CHECK(range.after == "12 m");
        CHECK(list.rows[list.rows[0].label == "Lamp / Range" ? 1 : 0].after == "Off");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("prefab changes - script assets show every file name and hover path even without a stored hash") {
        editor_test::headless_editor editor = {};
        const auto first = import_parts(editor, "Red Paint").to_string();
        const auto second = import_parts(editor, "Blue Paint").to_string();
        const auto fields = [](std::string_view a, std::string_view b) {
            return core::json::object({{"Primary", a}, {"Choices", core::json::array({a, b})}});
        };
        using kind = scripting::script_field_kind;
        scripting::script_class_info type = {};
        type.fullName = "Game.Finish";
        type.hash = scripting::script_name_hash(type.fullName);
        for (const auto name : {std::string_view("Primary"), std::string_view("Choices")}) {
            auto &field = type.fields.emplace_back();
            field.name = name;
            field.hash = scripting::script_name_hash(name);
            field.kind = name == "Primary" ? kind::ASSET : kind::LIST;
            field.elementKind = kind::ASSET;
            field.meta = core::json::object({{"assetType", "conjure.scene.prefab"}});
        }
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        auto &classes = runtime.classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(type));
        classes.commit_staging();
        const auto key = "conjure.scripting.script_component";
        const auto side = [&](std::string_view a, std::string_view b) {
            const auto entry = core::json::object({{"class", type.fullName}, {"fields", fields(a, b)}});
            return core::json::object({{key, core::json::object({{"scripts", core::json::array({entry})}})}});
        };
        scene::copy_comparison data = {};
        data.root.ids = {id(1)};
        auto &part = data.parts.emplace_back();
        part.edit.part.ids = {id(1), id(2)};
        part.inherited.emplace().components = side(first, second);
        part.current.emplace().components = side(second, first);
        const auto patch = core::json::object({{"hash", type.hash}, {"nth", 0}, {"set", fields(second, first)}});
        part.edit.components.set(key, core::json::object({{"list", core::json::array({patch})}}));
        const auto list = editor::changes::lines_of(data, editor.context().components(), &editor.context());
        REQUIRE(list.rows.size() == 2);
        const auto &single = find_row(list, "Finish / Primary");
        CHECK(single.before == "Red Paint");
        CHECK(single.after == "Blue Paint");
        CHECK(single.afterHint == "Blue Paint.prefab.json");
        const auto &choices = find_row(list, "Finish / Choices");
        CHECK(choices.before == "[Red Paint, Blue Paint]");
        CHECK(choices.after == "[Blue Paint, Red Paint]");
        CHECK(choices.afterHint == "Blue Paint.prefab.json\nRed Paint.prefab.json");
        CHECK(choices.copyValue.root()[1].as_string() == first);
    }

    TEST_CASE("prefab changes - script occurrences keep whole lists, switches and local links separate") {
        editor_test::headless_editor editor = {};
        scene::copy_comparison data = {};
        data.root.ids = {id(1)};
        auto &wheel = data.parts.emplace_back();
        wheel.edit.part.ids = {id(1), id(2)};
        const auto key = "conjure.scripting.script_component";
        const auto state = [&](bool changed) {
            const auto fields = core::json::object({
              {"Points", changed ? core::json::array({4, 5, 6}) : core::json::array({1, 2})},
              {"Target", changed ? 32 : 31},
              {"Parts", core::json::array({ecs::entity::archive_local(changed ? 32U : 31U).to_u64()})}
            });
            const auto entry = core::json::object({
              {"class", "Wheel"}, {"hash", 77}, {"fields", fields}, {"enabled", !changed},
              {"entityFields", core::json::array({"Target"})}
            });
            const auto other = core::json::object({{"class", "Wheel"}, {"hash", 77}});
            return core::json::object({{key, core::json::object({{"scripts", core::json::array({other, entry})}})}});
        };
        wheel.inherited.emplace().components = state(false);
        wheel.current.emplace().components = state(true);
        const auto edit = core::json::document::parse(
          R"({"list":[{"hash":77,"nth":1,"enabled":false,"set":{"Points":[4,5,6],"Target":32,"Parts":[32]}}]})"
        ).value();
        wheel.edit.components.set(key, edit);
        data.links.push_back({31, {{id(1), id(3)}}, "Car / Body", false});
        data.links.push_back({32, {{id(9)}}, "Workshop / Jack", true});
        const auto list = editor::changes::lines_of(data, editor.context().components());
        REQUIRE(list.rows.size() == 4);
        usize matched = 0;
        for (const auto &row : list.rows) {
            CHECK(row.script);
            if (row.label == "Wheel (2) / Points") {
                CHECK(row.list);
                CHECK(row.before == "[1, 2]");
                CHECK(row.after == "[4, 5, 6]");
                ++matched;
            } else if (row.label == "Wheel (2) / Enabled") {
                CHECK(row.before == "On");
                CHECK(row.after == "Off");
                ++matched;
            } else if (row.label == "Wheel (2) / Parts") {
                CHECK(row.local);
                CHECK(row.list);
                CHECK(row.before == "[Car / Body]");
                CHECK(row.after == "[Workshop / Jack (local)]");
                ++matched;
            } else if (row.label == "Wheel (2) / Target") {
                CHECK(row.local);
                CHECK(row.before == "Car / Body");
                CHECK(row.after == "Workshop / Jack (local)");
                ++matched;
            }
        }
        CHECK(matched == 4);
    }
#endif

    TEST_CASE("Open Prefab - nested views leave the dirty level and each previous document intact") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto wheel = import_parts(editor, "Wheel");
        const auto car = containing_copy("Car", wheel);
        const auto path = editor.project_directory() / "assets" / "Car.prefab.json";
        CONJURE_REQUIRE_OK(document_of(car).write_file(path));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "Car.prefab.json"}}));
        const auto vehicle = core::uuid::parse(imported.root()["uuid"].as_string()).value();

        const auto guid = core::uuid::parse(editor.create_entity("Unsaved")).value();
        context.selection().set(std::span(&guid, 1));
        context.selection().rebuild(context.scene());
        const auto before = context.camera().position();
        const auto steps = context.undo().size();
        const auto generation = context.scene_generation();
        REQUIRE(context.scene_dirty());
        CONJURE_REQUIRE_OK(context.open_prefab(vehicle));
        auto &parent = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(&parent.world != &context.world());
        CHECK(parent.scene.name_of(parent.root).view() == "Car");
        CHECK(parent.world.entity_count() == 4);
        const auto wheels = parent.scene.tree().children_of(parent.root);
        REQUIRE(wheels.size() == 1);
        CHECK(parent.scene.name_of(wheels.front()).view() == "Copy");
        const auto children = parent.scene.tree().children_of(wheels.front());
        REQUIRE(children.size() == 2);
        parent.selected = children.back();
        parent.camera.orbit(0.5f, 0.2f);
        const auto turned = parent.camera.position();
        CONJURE_REQUIRE_OK(context.open_prefab(wheel));
        auto &part = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(&part.world != &parent.world);
        CHECK(part.scene.name_of(part.root).view() == "Wheel");
        CHECK_FALSE(part.world.has<scene::prefab_instance>(part.root));
        CHECK(part.path.ends_with("Car / Wheel"));
        CHECK(part.selected == part.root);
        part.camera.zoom(0.75f);
        context.leave_prefab();
        REQUIRE(context.viewed_prefab() == &parent);
        CHECK(parent.camera.position() == turned);
        CHECK(parent.selected == children.back());
        context.leave_prefab();
        CHECK(context.viewed_prefab() == nullptr);
        CHECK(context.scene_generation() == generation);
        CHECK(context.camera().position() == before);
        CHECK(context.selection().primary() == guid);
        CHECK(context.scene().name_of(context.scene().find_guid(guid)).view() == "Unsaved");
        CHECK(context.scene_dirty());
        CHECK(context.undo().size() == steps);
        (void) editor.ok("history.undo");
        CHECK(context.scene().find_guid(guid).is_null());
        (void) editor.ok("history.redo");
        CHECK_FALSE(context.scene().find_guid(guid).is_null());
    }

    TEST_CASE("Open Prefab - looking inside without a level creates no scene or history") {
        editor_test::headless_editor editor({.withScene = false});
        auto &context = editor.context();
        const auto id = import_parts(editor, "Alone");
        const auto steps = context.undo().size();
        CONJURE_REQUIRE_OK(context.open_prefab(id));
        auto &view = CONJURE_REQUIRE_NOT_NULL(context.viewed_prefab());
        CHECK(view.scene.roots().size() == 1);
        CHECK_FALSE(context.has_scene());
        context.leave_prefab();
        CHECK_FALSE(context.has_scene());
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("Open Prefab - a failed open keeps the document under it") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto first = import_parts(editor, "First");
        const auto second = import_parts(editor, "Second");
        CONJURE_REQUIRE_OK(context.open_prefab(first));
        const auto *shown = context.viewed_prefab();
        const auto repeated = context.open_prefab(first);
        REQUIRE_FALSE(repeated.has_value());
        CHECK(repeated.get_error().message().find("already open") != std::string_view::npos);
        const auto missing = context.open_prefab(id(900));
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.get_error().message().find("missing") != std::string_view::npos);
        CONJURE_REQUIRE_OK(core::json::document::array().write_file(
          editor.project_directory() / "assets" / "Second.prefab.json"
        ));
        const auto broken = context.open_prefab(second);
        REQUIRE_FALSE(broken.has_value());
        CHECK_FALSE(broken.get_error().message().empty());
        CHECK(context.viewed_prefab() == shown);
        context.leave_prefab();
    }

    TEST_CASE("Open Prefab - a circular source names the problem instead of showing a partial tree") {
        editor_test::headless_editor editor = {};
        const auto asset = import_parts(editor, "Loop");
        const auto loop = containing_copy("Loop", asset);
        const auto path = editor.project_directory() / "assets/Loop.prefab.json";
        CONJURE_REQUIRE_OK(document_of(loop).write_file(path));
        const auto before = editor_test::read_text_file(path);
        const auto result = editor.context().open_prefab(asset);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.get_error().message().find("itself") != std::string_view::npos);
        CHECK(editor.context().viewed_prefab() == nullptr);
        CHECK(editor_test::read_text_file(path) == before);
    }

    TEST_CASE("Open Prefab - neither Play nor a transaction can straddle a preview") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto asset = import_parts(editor, "Board");
        CONJURE_REQUIRE_OK(context.undo().begin_transaction("Lights", 0));
        CHECK_FALSE(context.open_prefab(asset).has_value());
        CONJURE_REQUIRE_OK(context.undo().end_transaction(0));
        for (const auto state : {"play.start", "play.pause"}) {
            CAPTURE(state);
            (void) editor.ok(state);
            const auto refused = context.open_prefab(asset);
            REQUIRE_FALSE(refused.has_value());
            CHECK(refused.get_error().message() == "Stop Play before opening a prefab.");
        }
        (void) editor.ok("play.stop");
        CONJURE_REQUIRE_OK(context.open_prefab(asset));
        const auto *shown = context.viewed_prefab();
        for (const bool here : {false, true}) {
            const auto response = editor.send("play.start", core::json::object({{"fromHere", here}}));
            CHECK_FALSE(response.ok);
            CHECK(response.errorMessage.find("Back") != std::string::npos);
        }
        CHECK_FALSE(context.play().start().has_value());
        CHECK_FALSE(context.play().start_from_here({}).has_value());
        CHECK(context.play().is_editing());
        CHECK(context.viewed_prefab() == shown);
        context.leave_prefab();
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("Open Prefab - frame waits keep their target while an agent group splits at the open") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto asset = import_parts(editor, "Board");
        const auto steps = context.undo().size();
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Lights"}}));
        const auto first = core::uuid::parse(editor.create_entity("Lamp")).value();
        editor_test::parked_client waiting(editor);
        const auto target = context.frame_index() + 4;
        REQUIRE_FALSE(waiting.dispatch("editor.wait_frames", core::json::object({{"frames", 4}})).has_value());
        CHECK_FALSE(context.open_prefab(id(99)).has_value());
        CHECK(context.undo().size() == steps);
        CONJURE_REQUIRE_OK(context.open_prefab(asset));
        REQUIRE(context.undo().size() == steps + 1);
        CHECK(context.undo().entries().back()->label == "Lights");
        CHECK(context.undo().has_transaction(editor.client_id()));
        editor.pump(1);
        CHECK_FALSE(waiting.reply().has_value());
        const auto reply = waiting.wait();
        REQUIRE(reply.ok);
        CHECK(reply.result.root()["frame"].as_u64() >= target);
        REQUIRE(context.viewed_prefab() != nullptr);
        context.leave_prefab();
        const auto second = core::uuid::parse(editor.create_entity("Sun")).value();
        (void) editor.ok("editor.end_transaction");
        REQUIRE(context.undo().size() == steps + 2);
        CHECK(context.undo().entries().back()->label == "Lights");
        (void) editor.ok("history.undo");
        CHECK_FALSE(context.scene().find_guid(first).is_null());
        CHECK(context.scene().find_guid(second).is_null());
        (void) editor.ok("history.undo");
        CHECK(context.scene().find_guid(first).is_null());
    }

    TEST_CASE("Open Prefab - waiting pictures are cancelled before the preview can supply a frame") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto asset = import_parts(editor, "Board");
        auto &shots = context.screenshots();
        shots.set_backend(std::make_unique<conjure::editor::memory_screenshot_backend>());
        const auto path = editor.project_directory() / "pending.png";
        const auto args = core::json::object({{"path", path.generic_string()}, {"waitFrames", 50}});
        editor_test::parked_client first(editor);
        editor_test::parked_client next(editor);
        REQUIRE_FALSE(first.dispatch("view.screenshot", args).has_value());
        REQUIRE_FALSE(next.dispatch("view.screenshot", args).has_value());
        CHECK_FALSE(context.open_prefab(id(99)).has_value());
        REQUIRE(shots.pending_count() == 2);
        CONJURE_REQUIRE_OK(context.open_prefab(asset));
        CHECK(shots.pending_count() == 0);
        for (auto *client : {&first, &next}) {
            const auto reply = client->wait();
            CHECK(reply.errorCode == conjure::editor::protocol_error_code::CANCELLED);
            CHECK(reply.errorMessage.find("prefab") != std::string::npos);
        }
        CHECK_FALSE(std::filesystem::exists(path));
    }

    TEST_CASE("Open Prefab - Back before the next tick cannot restart a parked command file") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto asset = import_parts(editor, "Board");
        const auto steps = context.undo().size();
        const auto file = editor.project_directory() / "later.json";
        editor_test::write_file_with_folders(file, R"([{"cmd":"entity.create","args":{"name":"Wrong level"}}])");
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("editor.exec_file", core::json::object({
          {"path", file.generic_string()},
        })).has_value());
        CONJURE_REQUIRE_OK(context.open_prefab(asset));
        context.leave_prefab();
        const auto reply = client.wait();
        CHECK(reply.errorCode == conjure::editor::protocol_error_code::CANCELLED);
        CHECK(reply.errorMessage.find("prefab") != std::string::npos);
        CHECK(context.scene().roots().empty());
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("Open Prefab - a queued placement cannot land in the level after Back") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto board = import_parts(editor, "Board");
        const auto wheel = import_parts(editor, "Wheel");
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        (void) manager.collect();
        REQUIRE(manager.state_of(wheel) == assets::asset_state::UNLOADED);
        const auto steps = context.undo().size();
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("prefab.instantiate", core::json::object({
          {"prefab", wheel.to_string()},
        })).has_value());
        CONJURE_REQUIRE_OK(context.open_prefab(board));
        context.leave_prefab();
        const auto reply = client.wait();
        CHECK(reply.errorCode == conjure::editor::protocol_error_code::CANCELLED);
        CHECK(context.scene().roots().empty());
        CHECK(context.undo().size() == steps);
    }

    TEST_CASE("Open Prefab - an agent request held behind an export is cancelled even before dispatch") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto asset = import_parts(editor, "Board");
        editor_test::loopback_session session(editor);
        auto exporting = std::make_shared<bool>(false);
        context.set_export_cancel_flag(exporting);
        session.client().send(R"({"id":1,"cmd":"project.close","args":{"discard":true}})");
        session.client().send(R"({"id":2,"cmd":"entity.create","args":{"name":"Wrong level"}})");
        editor.pump(2);
        const auto early = session.client().receive_all();
        for (const auto &line : early) {
            CAPTURE(line);
            CHECK_FALSE(conjure::editor::parse_response(line).has_value());
        }
        CONJURE_REQUIRE_OK(context.open_prefab(asset));
        context.leave_prefab();
        exporting.reset();
        editor.pump(3);
        usize cancelled = 0;
        for (const auto &line : session.client().receive_all()) {
            if (const auto reply = conjure::editor::parse_response(line); reply.has_value()) {
                CHECK(reply.value().errorCode == conjure::editor::protocol_error_code::CANCELLED);
                ++cancelled;
            }
        }
        CHECK(cancelled == 2);
        CHECK(context.has_scene());
        CHECK(context.scene().roots().empty());
    }

    TEST_CASE("Open Prefab - agents can read the parked scene but cannot change it or its history") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto asset = import_parts(editor, "Wheel");
        (void) editor.ok("scene.save");
        const auto guid = editor.create_entity("Lamp");
        const auto lamp = core::json::object({{"entity", guid}});
        const auto inspect = core::json::object({{"cmd", "entity.get"}, {"args", lamp}});
        const auto rename = core::json::object({{"entity", guid}, {"name", "Changed"}});
        const auto change = core::json::object({{"cmd", "entity.rename"}, {"args", rename}});
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        const auto before = editor_test::read_text_file(editor_test::test_scene_file(editor));
        const auto steps = context.undo().size();
        const auto revision = context.revision();
        CONJURE_REQUIRE_OK(context.open_prefab(asset));
        const auto level = editor.ok("scene.info");
        CHECK(level.root()["path"].as_string() == context.scene_path());
        CHECK(editor.ok("entity.get", lamp).root()["name"].as_string() == "Lamp");
        CHECK(editor.ok("entity.find", core::json::object({{"name", "Wheel"}})).root()["total"].as_u64(9) == 0);
        const auto read = editor.ok("editor.batch", core::json::object({{"commands", core::json::array({inspect})}}));
        CHECK(read.root()["count"].as_u64() == 1);
        const auto refuse = [&](std::string_view cmd, const core::json::document &args) {
            CAPTURE(cmd);
            const auto response = editor.send(cmd, args);
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == conjure::editor::protocol_error_code::BUSY);
            CHECK(response.errorMessage.find("Back") != std::string::npos);
        };
        refuse("entity.rename", rename);
        refuse("editor.batch", core::json::object({{"commands", core::json::array({inspect, change})}}));
        refuse("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        refuse("scene.close", core::json::object({{"discard", true}}));
        refuse("scene.save", core::json::document::object());
        refuse("history.undo", core::json::document::object());
        refuse("history.redo", core::json::document::object());
        refuse("history.clear", core::json::document::object());
        refuse("selection.clear", core::json::document::object());
        refuse("view.focus", lamp);
        refuse("editor.begin_transaction", core::json::object({{"label", "Wrong Scene"}}));
        CHECK(context.revision() == revision);
        CHECK(context.undo().size() == steps);
        CHECK(context.selection().primary().to_string() == guid);
        CHECK(context.scene_dirty());
        CHECK(editor_test::read_text_file(editor_test::test_scene_file(editor)) == before);
        CHECK(editor.ok("entity.get", lamp).root()["name"].as_string() == "Lamp");
        context.leave_prefab();
        (void) editor.ok("entity.rename", rename);
        CHECK(editor.ok("entity.get", lamp).root()["name"].as_string() == "Changed");
    }

    TEST_CASE("Used By - several direct instances in a closed scene give the prefab one user") {
        editor_test::headless_editor editor = {};
        const auto wheel = import_parts(editor, "wheel");
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.instances = {copy(10, wheel), copy(20, wheel)};
        (void) editor.ok("scene.save");
        const auto path = editor_test::test_scene_file(editor).parent_path() / "closed.scene.json";
        CONJURE_REQUIRE_OK(document_of(level).write_file(path));
        (void) editor.ok("asset.import", core::json::object({{"source", "scenes/closed.scene.json"}}));
        CHECK(users(editor, wheel) == std::vector<std::string>{"assets://scenes/closed.scene.json"});
    }

    TEST_CASE("Used By - a replacement waiting for an absent part still belongs to the open scene") {
        editor_test::headless_editor editor = {};
        const auto wheel = import_parts(editor, "wheel");
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.instances.push_back(copy(20, import_parts(editor, "car")));
        auto &waiting = level.changes.emplace_back();
        waiting.part.ids = {id(20), id(99)};
        waiting.prefab = wheel;
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CONJURE_REQUIRE_OK(document_of(level).write_file(editor_test::test_scene_file(editor)));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));
        const auto &text = CONJURE_REQUIRE_NOT_NULL(editor.context().kept_scene_text().get());
        REQUIRE(text.unapplied == std::vector<scene::prefab_path>{waiting.part});
        CHECK(users(editor, wheel) == std::vector<std::string>{std::string(editor_test::TEST_SCENE)});
        (void) editor.ok("play.start");
        CHECK(users(editor, wheel) == std::vector<std::string>{std::string(editor_test::TEST_SCENE)});
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("Used By - a copy names only its own texture changes in Edit and in the Play snapshot") {
        editor_test::headless_editor editor = {};
        const auto image = [&](std::string_view name) {
            (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / name);
            const auto reply = editor.ok("asset.import", core::json::object({{"source", name}}));
            return core::uuid::parse(reply.root()["uuid"].as_string()).value();
        };
        const auto brick = image("brick.png");
        const auto stone = image("stone.png");
        const auto root = editor.create_entity("Building");
        const auto child = editor.create_entity("Wall", root);
        (void) editor.ok("component.add", core::json::object({
          {"entity", child}, {"type", "sprite"}, {"value", core::json::object({{"texture", brick.to_string()}})}
        }));
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "building"}}));
        (void) editor.ok("scene.save");
        const std::vector<std::string> prefab = {"assets://building.prefab.json"};
        const std::vector<std::string> level = {std::string(editor_test::TEST_SCENE)};
        CHECK(users(editor, brick) == prefab);
        CHECK(users(editor, stone).empty());
        (void) editor.ok("component.set", core::json::object({
          {"entity", child}, {"path", "sprite.texture"}, {"value", stone.to_string()}
        }));
        CHECK(users(editor, stone) == level);
        (void) editor.ok("play.start");
        CHECK(users(editor, brick) == prefab);
        CHECK(users(editor, stone) == level);
        (void) editor.ok("play.stop");
        (void) editor.ok("history.undo");
        CHECK(users(editor, brick) == prefab);
        CHECK(users(editor, stone).empty());
        (void) editor.ok("scene.new", core::json::object({{"name", "Next"}, {"discard", true}}));
        CHECK(users(editor, brick) == prefab);
    }
#endif

    TEST_CASE("asset.delete - an unreadable open copy stops the scan before files change") {
        editor_test::headless_editor editor = {};
        const auto asset = import_parts(editor, "wheel");
        const auto path = editor.project_directory() / "assets/wheel.prefab.json";
        const auto before = editor_test::read_text_file(path);
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.entities.emplace_back().guid = id(10);
        level.instances.push_back(copy(20, asset));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CONJURE_REQUIRE_OK(document_of(level).write_file(editor_test::test_scene_file(editor)));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));
        CONJURE_REQUIRE_OK(editor.context().write_scene());

        // A component write outside the scene API left two objects with one name in the file.
        const auto entity = editor.scene().find_guid(id(10));
        CONJURE_REQUIRE_NOT_NULL(editor.scene().world().get<scene::guid>(entity)).value = id(20);
        const auto failed = editor.context().write_scene();
        REQUIRE_FALSE(failed.has_value());
        const auto args = core::json::object({{"asset", asset.to_string()}, {"dryRun", true}});
        const auto answer = editor.send("asset.delete", args);
        CHECK_FALSE(answer.ok);
        CHECK(answer.errorMessage.find(failed.get_error().message()) != std::string::npos);
        CHECK(editor_test::read_text_file(path) == before);
        CONJURE_REQUIRE_NOT_NULL(editor.scene().world().get<scene::guid>(entity)).value = id(10);
        (void) editor.ok("asset.delete", args);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("scene - bringing a prefab change leaves an unrelated script and its live link alone") {
        editor_test::headless_editor editor = {};
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.entities.emplace_back().guid = id(10);
        auto &other = level.entities.emplace_back();
        other.guid = id(30);
        other.place.order = scene::ORDER_STEP;
        level.instances.push_back(copy(20, import_parts(editor, "wheel")));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CONJURE_REQUIRE_OK(document_of(level).write_file(editor_test::test_scene_file(editor)));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));

        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        scripting::script_class_info type = {};
        type.fullName = "Game.Follower";
        type.hash = scripting::script_name_hash(type.fullName);
        scripting::script_field_info target = {};
        target.name = "Target";
        target.hash = scripting::script_name_hash(target.name);
        target.kind = scripting::script_field_kind::ENTITY;
        target.defaultValue = core::json::document::parse("0").value();
        type.fields.push_back(std::move(target));
        auto &classes = runtime.classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();

        auto &open = editor.scene();
        const auto holder = open.find_guid(id(10));
        const auto wheel = open.find_guid(id(20));
        const auto first = open.find_guid(id(30));
        const auto fields = core::json::object({{"Target", first.to_u64()}});
        const auto added = runtime.add_script(holder, "Game.Follower", fields.root());
        REQUIRE(added.is_valid());
        const auto original = CONJURE_REQUIRE_NOT_NULL(runtime.entry(added)).identity;
        std::shared_ptr<const scene::scene_text> kept = nullptr;
        CONJURE_REQUIRE_OK(editor.context().write_scene(&kept));
        REQUIRE(kept != nullptr);
        auto next = kept->file;
        REQUIRE(next.instances.size() == 1);
        next.instances.front().name = "Changed wheel";
        const auto published = scene::published_prefabs(editor.context().assets());
        const auto brought = scene::bring_scene_to_text(open, *kept, next, published);
        CONJURE_REQUIRE_OK(brought);
        CHECK(open.name_of(wheel).to_string() == "Changed wheel");
        const auto same = runtime.scripts_of(holder);
        REQUIRE(same.size() == 1);
        const auto &entry = CONJURE_REQUIRE_NOT_NULL(runtime.entry(same.front()));
        CHECK(entry.identity == original);
        CHECK(entry.fields.root()["Target"].as_u64() == first.to_u64());

        // Same row number in the file, different live target. The comparison must follow the link first.
        REQUIRE(next.references.size() == 1);
        REQUIRE(next.references.front().part.ids == std::vector<core::uuid>{id(30)});
        next.references.front().part.ids = {id(20)};
        CONJURE_REQUIRE_OK(scene::bring_scene_to_text(open, brought->kept, next, published));
        const auto changed = runtime.scripts_of(holder);
        REQUIRE(changed.size() == 1);
        const auto &after = CONJURE_REQUIRE_NOT_NULL(runtime.entry(changed.front()));
        CHECK(after.fields.root()["Target"].as_u64() == wheel.to_u64());
    }
#endif

    TEST_CASE("open copies follow - a published wheel waits for the value drag to end") {
        editor_test::headless_editor editor = {};
        const auto asset = import_parts(editor, "wheel");
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.instances.push_back(copy(20, asset));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CONJURE_REQUIRE_OK(document_of(level).write_file(editor_test::test_scene_file(editor)));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));
        auto &open = editor.scene();
        const auto wheel = open.find_guid(id(20));
        REQUIRE(open.tree().children_of(wheel).size() == 2);
        auto &context = editor.context();
        const auto &following = context.prefab_following();
        const auto first = following.published(asset);
        REQUIRE(first != nullptr);
        const auto path = editor.project_directory() / "assets/wheel.prefab.json";
        auto file = read_level(path);
        REQUIRE(file.entities.size() == 3);
        file.entities.pop_back();
        CONJURE_REQUIRE_OK(document_of(file).write_file(path));
        (void) editor.ok("asset.reimport", core::json::object({{"asset", asset.to_string()}}));
        context.set_value_drag(true);
        REQUIRE(editor_test::pump_until(editor, [&] {
            const auto now = following.published(asset);
            return now != nullptr && now != first;
        }));
        editor.pump();
        CHECK(open.tree().children_of(wheel).size() == 2);
        const auto before = following.followed_count();
        context.set_value_drag(false);
        REQUIRE(editor_test::pump_until(editor, [&] { return open.tree().children_of(wheel).size() == 1; }));
        CHECK(open.find_guid(id(20)) == wheel);
        CHECK(following.followed_count() == before + 1);
        CHECK(context.undo().size() == 0);
    }

    TEST_CASE("prefab.create - a loaded reply waits through a drag and records just one step") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Wheel");
        auto &context = editor.context();
        const auto before = context.undo().size();
        editor_test::parked_client client(editor);
        const auto args = core::json::object({{"entity", root}, {"path", "prefabs/wheel"}});
        REQUIRE_FALSE(client.dispatch("prefab.create", args).has_value());
        context.set_value_drag(true);
        REQUIRE(editor_test::pump_until(editor, [&] {
            return client.reply().has_value() || context.dispatcher().has_request_without_timeout(client.client_id());
        }));
        REQUIRE_FALSE(client.reply().has_value());
        CHECK(context.undo().size() == before);
        context.set_value_drag(false);
        const auto finished = client.wait();
        REQUIRE(finished.ok);
        CHECK(finished.result.root()["guid"].as_string() == root);
        CHECK(context.undo().size() == before + 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets/prefabs/wheel.prefab.json"));
    }

    TEST_CASE("prefab.instantiate - the last requested root cannot repeat an earlier ID in a full batch") {
        editor_test::headless_editor editor = {};
        const auto asset = import_parts(editor, "wheel");
        const auto before = editor_test::capture_snapshot(editor);
        const auto steps = editor.context().undo().size();
        constexpr u32 COUNT = 100000;
        const auto repeated = id(45123).to_string();
        auto guids = core::json::document::array();
        for (u32 index = 1; index < COUNT; ++index) {
            guids.push_back(id(index).to_string());
        }
        guids.push_back(repeated);
        const auto answer = editor.send("prefab.instantiate", core::json::object({
          {"prefab", asset.to_string()}, {"count", COUNT}, {"guids", guids}
        }));
        CHECK_FALSE(answer.ok);
        CHECK(answer.errorMessage.find(repeated + " is listed twice") != std::string::npos);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor_test::capture_snapshot(editor) == before);
    }

    TEST_CASE("scene.new - the next scene inherits neither a pending turn nor the previous copies") {
        editor_test::headless_editor editor = {};
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.instances.push_back(copy(20, import_parts(editor, "wheel")));
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CONJURE_REQUIRE_OK(document_of(level).write_file(editor_test::test_scene_file(editor)));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));
        const auto previous = editor.context().kept_scene_text();
        REQUIRE(previous != nullptr);
        REQUIRE_FALSE(previous->joinedWith.empty());
        auto &camera = editor.context().camera();
        camera.start_axis_turn({1.0f, 0.0f, 0.0f}, false, true, true);
        camera.advance_axis_turn(0.1f);
        (void) editor.ok("scene.new", core::json::object({{"name", "empty"}}));
        const auto at = camera.position();
        camera.advance_axis_turn(1.0f);
        CHECK(camera.position() == at);
        const auto current = editor.context().kept_scene_text();
        CHECK(current != previous);
        if (current != nullptr) {
            CHECK(current->joinedWith.empty());
        }
    }

    TEST_CASE("asset.delete - None follows the written copy through sorting of instances and changes") {
        editor_test::headless_editor editor = {};
        const auto keep = import_parts(editor, "keep");
        const auto drop = import_parts(editor, "drop");
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        std::string table = "instances";
        SUBCASE("two roots") {
            level.instances = {copy(10, keep), copy(20, drop)};
        }
        SUBCASE("two parts of the same copy") {
            table = "changes";
            level.instances = {copy(10, import_parts(editor, "carrier"))};
            scene::file_change first = {};
            first.part.ids = {id(10), id(2)};
            first.prefab = keep;
            scene::file_change second = {};
            second.part.ids = {id(10), id(3)};
            second.prefab = drop;
            level.changes = {first, second};
        }
        auto document = document_of(level);
        const auto rows = document.root()[table];
        REQUIRE(rows.size() == 2);
        auto reversed = core::json::document::array();
        reversed.push_back(rows[1]);
        reversed.push_back(rows[0]);
        document.set(table, reversed);
        (void) editor.ok("scene.save");
        const auto path = editor_test::test_scene_file(editor).parent_path() / "closed.scene.json";
        CONJURE_REQUIRE_OK(document.write_file(path));
        // The editor learns of the level as it learns of the prefabs above.
        (void) editor.ok("asset.import", core::json::object({{"source", "scenes/closed.scene.json"}}));
        const auto before = editor_test::read_text_file(path);
        auto args = core::json::object({{"asset", drop.to_string()}, {"dryRun", true}});
        auto answers = core::json::document::array();
        answers.push_back(core::json::object({{"asset", drop.to_string()}, {"action", "clear"}}));
        args.set("resolutions", answers);
        const auto preview = editor.ok("asset.delete", args);
        args.set("expected", preview.root()["expected"]);
        args.set("dryRun", false);
        (void) editor.ok("asset.delete", args);
        for (int pass = 0; pass < 2; ++pass) {
            const auto saved = read_level(path);
            CHECK(editor_test::read_text_file(path).find(drop.to_string()) == std::string::npos);
            REQUIRE(saved.instances.size() == 1);
            CHECK(saved.instances.front().guid == id(10));
            if (table == "instances") {
                CHECK(saved.instances.front().prefab == keep);
            } else {
                bool connected = false;
                for (const auto &change : saved.changes) {
                    if (change.part == level.changes.front().part) {
                        connected = change.prefab == keep;
                    }
                }
                CHECK(connected);
            }
            if (pass == 0) {
                (void) editor.ok("history.undo");
                CHECK(editor_test::read_text_file(path) == before);
                (void) editor.ok("history.redo");
            }
        }
    }

    TEST_CASE("entity.duplicate - an unrelated plain subtree leaves the waiting copy and kept text untouched") {
        editor_test::headless_editor editor = {};
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.entities.emplace_back().guid = id(10);
        auto &child = level.entities.emplace_back();
        child.guid = id(11);
        child.place.parent.ids = {id(10)};
        level.instances.push_back(copy(20, import_parts(editor, "wheel")));
        scene::file_change move = {};
        move.part.ids = {id(20), id(2)};
        move.place.emplace();
        move.place->parent.ids = {id(20), id(41)};
        level.changes.push_back(move);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CONJURE_REQUIRE_OK(document_of(level).write_file(editor_test::test_scene_file(editor)));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}}));

        const auto kept = editor.context().kept_scene_text();
        REQUIRE(kept != nullptr);
        REQUIRE(kept->file.version == scene::NESTED_FORMAT_VERSION);
        REQUIRE(kept->file.changes.size() == 1);
        REQUIRE(kept->file.changes.front().place.has_value());
        CHECK(kept->file.changes.front().place->parent == move.place->parent);
        const auto made = editor.ok("entity.duplicate", core::json::object({{"entity", id(10).to_string()}}));
        CHECK(made.root()["guids"].size() == 1);
        CHECK(editor.context().kept_scene_text() == kept);
    }

    TEST_CASE("entity.duplicate - waiting parts follow each twin through two Undo and Redo steps") {
        editor_test::headless_editor editor = {};
        const auto wheel = import_parts(editor, "wheel");
        scene::prefab_file level = {};
        level.kind = scene::prefab_file_kind::SCENE;
        level.name = "level";
        level.instances.push_back(copy(20, wheel));
        scene::file_change move = {};
        move.part.ids = {id(20), id(2)};
        move.place.emplace();
        move.place->parent.ids = {id(20), id(41)};
        level.changes.push_back(move);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        const auto path = editor_test::test_scene_file(editor);
        CONJURE_REQUIRE_OK(document_of(level).write_file(path));
        const auto open = core::json::object({{"path", editor_test::TEST_SCENE}, {"discard", true}});
        (void) editor.ok("scene.open", open);
        const auto duplicate = [&](u32 count) {
            const auto made = editor.ok("entity.duplicate", core::json::object({
              {"entity", id(20).to_string()}, {"count", count}
            }));
            REQUIRE(made.root()["guids"].size() == count);
        };
        const auto check = [&](usize count) {
            const auto written = editor.context().write_scene();
            CONJURE_REQUIRE_OK(written);
            const auto parsed = core::json::document::parse(written.value());
            CONJURE_REQUIRE_OK(parsed);
            const auto text = scene::read_prefab_file(parsed.value().root(), "level");
            CONJURE_REQUIRE_OK(text);
            REQUIRE(text.value().instances.size() == count);
            for (const auto &instance : text.value().instances) {
                const auto root = instance.guid;
                const scene::prefab_path rim = {{root, id(2)}};
                const scene::prefab_path hub = {{root, id(41)}};
                bool waits = false;
                for (const auto &row : text.value().changes) {
                    if (row.part == rim && row.place.has_value()) {
                        waits = row.place->parent == hub;
                    }
                }
                CHECK(waits);
            }
        };
        check(1);
        duplicate(2);
        duplicate(1);
        check(4);
        (void) editor.ok("history.undo");
        check(3);
        (void) editor.ok("history.undo");
        check(1);
        (void) editor.ok("history.redo");
        check(3);
        (void) editor.ok("history.redo");
        check(4);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        (void) editor.ok("scene.open", open);
        check(4);
    }
}
