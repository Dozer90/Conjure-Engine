#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "editor_test_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "box_test_support.h"
#endif

#include "editor/core/commands/command_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// entity.* (docs/design/04_editor.md 3.5, 3.6, 10).

using namespace conjure;
using namespace conjure::editor;

namespace {
    core::json::document vec3(f32 x, f32 y, f32 z) {
        return core::json::array({x, y, z});
    }
}

TEST_SUITE("editor/commands_entity") {

    TEST_CASE("entity.create - position explains the kind requirement before a request is sent") {
        editor_test::headless_editor editor = {};
        const auto schema = editor.ok("editor.schema", core::json::object({{"command", "entity.create"}}));
        const auto position = schema.root()["args"]["properties"]["position"];
        CHECK(position["description"].as_string().find("requires kind") != std::string_view::npos);
    }

    TEST_CASE("entity.create - a kind rejects ambiguous or incomplete arguments without a step") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("entity.create", core::json::object({{"kind", "other"}}))
              == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("entity.create", core::json::object({{"position", vec3(1.0f, 2.0f, 3.0f)}}))
              == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "entity.create",
          core::json::object({{"kind", "sprite"}, {"components", core::json::document::object()}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.scene().world().entity_count() == 0);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("entity.create - a picture chooses the sprite size and a sheet adds an independent pose") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "Scout.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Scout.png"}}));
        const auto info = editor.ok("asset.info", core::json::object({{"asset", "Scout.png"}}));
        const auto picture = info.root()["uuid"].as_string();
        REQUIRE_FALSE(picture.empty());
        const auto plain = editor.ok("entity.create", core::json::object({
          {"kind", "sprite"}, {"texture", "assets://Scout.png"}
        }));
        CHECK(plain.root()["name"].as_string() == "Scout");
        const auto args = core::json::object({{"entity", plain.root()["guid"]}});
        const auto original = editor.ok("entity.get", args);
        const auto components = original.root()["components"];
        const auto sprite = components["conjure.renderer.sprite"];
        CHECK(sprite["texture"].as_string() == picture);
        CHECK(sprite["size"][0].as_f32() == doctest::Approx(0.02f));
        CHECK(sprite["size"][1].as_f32() == doctest::Approx(0.02f));
        CHECK_FALSE(components.contains("conjure.renderer.sprite_animation"));

        const auto names = core::json::array({"First", "Second"});
        const auto sheet = core::json::object({{"x", 2}, {"names", names}});
        const auto settings = core::json::object({{"pixelsPerUnit", 4}, {"spriteSheet", sheet}});
        (void) editor.ok("asset.import", core::json::object({{"source", "Scout.png"}, {"options", settings}}));
        const auto created = editor.ok("entity.create", core::json::object({
          {"kind", "sprite"}, {"name", "Twin"}, {"texture", picture}, {"position", vec3(4.0f, 2.0f, 1.0f)},
          {"parent", plain.root()["guid"]}
        }));
        const auto id = created.root()["guid"].as_string();
        const auto check = [&]() {
            const auto current = editor.ok("entity.get", core::json::object({{"entity", id}}));
            CHECK(current.root()["name"].as_string() == "Twin");
            CHECK(current.root()["parent"].as_string() == plain.root()["guid"].as_string());
            const auto all = current.root()["components"];
            CHECK(all["conjure.scene.local_transform"]["position"][2].as_f32() == 1.0f);
            CHECK(all["conjure.renderer.sprite"]["size"][0].as_f32() == 0.25f);
            CHECK(all["conjure.renderer.sprite"]["size"][1].as_f32() == 0.5f);
            CHECK(all["conjure.renderer.sprite_animation"]["loop"].as_bool());
        };
        check();
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 1);
        (void) editor.ok("history.undo");
        CHECK(editor.ok("asset.info", core::json::object({{"asset", picture}})).root()["settings"] ==
          info.root()["settings"]);
        (void) editor.ok("history.redo");
        (void) editor.ok("history.redo");
        check();
        const auto before = editor.ok("entity.get", args);
        CHECK(before.root()["components"]["conjure.renderer.sprite"] == sprite);
        const auto path = core::json::object({{"entity", id}, {"path", "sprite_animation.frame"}});
        (void) editor.ok("component.set", core::json::object({
          {"entity", id}, {"path", "sprite_animation.frame"}, {"value", "Second"}
        }));
        CHECK(editor.ok("component.get", path).root()["value"].as_string() == "Second");
    }

    TEST_CASE("entity.create - a missing picture or changed sidecar leaves no sprite or undo step") {
        editor_test::headless_editor editor = {};
        const auto path = editor_test::write_tiny_png(editor.project_directory() / "assets" / "Ivy.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Ivy.png"}}));
        const auto steps = editor.context().undo().size();
        const auto args = core::json::object({{"kind", "sprite"}, {"texture", "Ivy.png"}});
        CHECK(editor.fail("entity.create", core::json::object({{"texture", "Ivy.png"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("entity.create", core::json::object({{"kind", "point"}, {"texture", "Ivy.png"}})) ==
          protocol_error_code::INVALID_ARGS);
        SUBCASE("removed source") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(path, error));
        }
        SUBCASE("sidecar being edited") {
            editor_test::write_file_with_folders(path.string() + ".meta", "{");
        }
        SUBCASE("source replaced before the next scan") {
            editor_test::write_file_with_folders(path, "changed");
        }
        const auto result = editor.send("entity.create", args);
        CHECK_FALSE(result.ok);
        CHECK(result.errorMessage.find("Ivy.png") != std::string::npos);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("entity.create - only an active main camera counts and Redo keeps the expanded request") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Rig");
        const auto request = core::json::object({{"kind", "camera"}});
        const auto first = editor.ok("entity.create", core::json::object({{"kind", "camera"}, {"parent", parent}}));
        CHECK(first.root()["name"].as_string() == "Camera");
        const auto isMain = [&editor](const core::json::document &result) {
            const auto entity = editor.ok("entity.get", core::json::object({{"entity", result.root()["guid"]}}));
            return entity.root()["components"]["conjure.renderer.camera"]["isMain"].as_bool();
        };
        CHECK(isMain(first));
        const auto second = editor.ok("entity.create", request);
        CHECK_FALSE(isMain(second));
        SUBCASE("off parent") {
            (void) editor.ok("entity.set_enabled", core::json::object({{"entity", parent}, {"enabled", false}}));
        }
        SUBCASE("off object") {
            const auto args = core::json::object({{"entity", first.root()["guid"]}, {"enabled", false}});
            (void) editor.ok("entity.set_enabled", args);
        }
        const auto third = editor.ok("entity.create", request);
        CHECK(isMain(third));
        const auto entries = editor.context().undo().entries();
        REQUIRE_FALSE(entries.empty());
        REQUIRE(entries.back()->redo.size() == 1);
        const auto replay = entries.back()->redo.front().args.root();
        CHECK_FALSE(replay.contains("kind"));
        CHECK(replay["components"]["camera"]["isMain"].as_bool());
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        CHECK(isMain(third));
    }

    TEST_CASE("entity.create - an unpositioned point light starts at zero") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("entity.create", core::json::object({{"kind", "point"}}));
        REQUIRE(editor.scene().roots().size() == 1);
        const auto pose = editor.scene().local_transform_of(editor.scene().roots().front().entity);
        REQUIRE(pose.has_value());
        CHECK(pose->position == math::vec3(0.0f));
    }

    TEST_CASE("entity.create - lights and sprite keep their kinds and local placement in a transaction") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Rig");
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Lighting"}}));
        for (const auto kind : {"directional", "point", "spot", "sprite"}) {
            CAPTURE(kind);
            const auto made = editor.ok("entity.create", core::json::object({
              {"kind", kind}, {"position", vec3(1.0f, 2.0f, 3.0f)}, {"parent", parent}, {"name", "Custom"},
            }));
            CHECK(made.root()["name"].as_string() == "Custom");
            const auto got = editor.ok("entity.get", core::json::object({{"entity", made.root()["guid"]}}));
            CHECK(got.root()["parent"].as_string() == parent);
            const auto components = got.root()["components"];
            CHECK(components["conjure.scene.local_transform"]["position"][2].as_f32() == doctest::Approx(3.0f));
            const std::string_view key = kind;
            if (key == "sprite") {
                CHECK(components.contains("conjure.renderer.sprite"));
            } else {
                const std::string_view type = key == "point" ? "POINT" : (key == "spot" ? "SPOT" : "DIRECTIONAL");
                const auto data = components["conjure.renderer.light"]["lightData"];
                CHECK(data["type"].as_string() == type);
                // Only a new point light starts with an even core (#479): the others have no use for one.
                CHECK(data["innerRange"].as_f32(-1.0f) == (key == "point" ? 1.0f : 0.0f));
                CHECK(data["attenuation"].as_string() == "NATURAL");
            }
        }
        (void) editor.ok("editor.end_transaction");
        CHECK(editor.scene().world().entity_count() == 5);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 1);
    }

    TEST_CASE("entity.create - each shape is one neutral mesh part and its matching static collider") {
        editor_test::headless_editor editor = {};
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        struct shape_case {
            std::string_view kind;
            std::string_view label;
            std::string_view mesh;
            std::string_view collider;
        };
        constexpr shape_case SHAPES[] = {
            {"cube", "Cube", "9cd32a43-ae2e-5086-a197-5795cadfe40b", "conjure.physics.box_collider"},
            {"sphere", "Sphere", "072c5790-fba1-58f2-8bfc-a2f23353d674", "conjure.physics.sphere_collider"},
            {"plane", "Plane", "c305a666-5cc3-5893-8fe5-a9c9331a248e", "conjure.physics.box_collider"},
            {"cylinder", "Cylinder", "eb2a6557-a4ff-5a90-83db-f380bf14dfa4", "conjure.physics.convex_collider"},
            {"capsule", "Capsule", "f810d3e3-85c5-5492-af39-fcef89dc93a4", "conjure.physics.capsule_collider"},
        };
        for (const auto &shape : SHAPES) {
            CAPTURE(shape.kind);
            const usize before = editor.scene().roots().size();
            const auto made = editor.ok("entity.create", core::json::object({{"kind", shape.kind}}));
            CHECK(made.root()["name"].as_string() == shape.label);
            const auto query = core::json::object({{"entity", made.root()["guid"]}});
            CHECK(editor.context().undo().size() == before + 1);
            (void) editor.ok("history.undo");
            CHECK(editor.scene().roots().size() == before);
            (void) editor.ok("history.redo");
            const auto got = editor.ok("entity.get", query);
            const auto components = got.root()["components"];
            const auto renderer = components["conjure.renderer.mesh_renderer"];
            CHECK(renderer["mesh"].as_string() == shape.mesh);
            CHECK(renderer["materials"][0].as_string() == "022d4848-b2a2-5f7c-8af2-f61606c176c9");
            CHECK_FALSE(components.contains("conjure.physics.rigid_body"));
            REQUIRE(components.contains(shape.collider));
            const auto collider = components[shape.collider];
            if (shape.kind == "plane") {
                CHECK(collider["halfExtents"][0].as_f32() == doctest::Approx(5.0f));
                CHECK(collider["halfExtents"][1].as_f32() == doctest::Approx(0.1f));
                CHECK(collider["halfExtents"][2].as_f32() == doctest::Approx(5.0f));
                CHECK(collider["offset"][1].as_f32() == doctest::Approx(-0.1f));
            } else if (shape.kind == "cylinder") {
                CHECK(collider["mesh"].as_string() == "f2b8e600-f833-5a77-a054-0bbcb93c5316");
            } else if (shape.kind == "capsule") {
                CHECK(collider["radius"].as_f32() == doctest::Approx(0.25f));
                CHECK(collider["halfHeight"].as_f32() == doctest::Approx(0.25f));
            } else if (shape.kind == "sphere") {
                CHECK(collider["radius"].as_f32() == doctest::Approx(0.5f));
            } else {
                CHECK(collider["halfExtents"][0].as_f32() == doctest::Approx(0.5f));
            }
        }
#else
        CHECK(editor.fail("entity.create", core::json::object({{"kind", "cube"}}))
              == protocol_error_code::INVALID_ARGS);
#endif
    }
#endif

    TEST_CASE("entity.create - Sound needs audio and adds a source without a listener") {
        editor_test::headless_editor editor = {};
        const auto args = core::json::object({{"kind", "sound"}});
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        const auto made = editor.ok("entity.create", args);
        const auto got = editor.ok("entity.get", core::json::object({{"entity", made.root()["guid"]}}));
        CHECK(got.root()["components"].contains("conjure.audio.audio_source"));
        CHECK_FALSE(got.root()["components"].contains("conjure.audio.audio_listener"));
#else
        CHECK(editor.fail("entity.create", args) == protocol_error_code::INVALID_ARGS);
#endif
    }

    TEST_CASE("entity.create - assigns a guid and undo destroys it") {
        editor_test::headless_editor editor = {};
        const core::json::document result = editor.ok("entity.create", core::json::object({{"name", "Wall"}}));
        const std::string guid = std::string(result.root()["guid"].as_string());
        CHECK(core::uuid::parse(guid).has_value());
        CHECK(result.root()["name"].as_string() == "Wall");
        CHECK(editor.scene().world().entity_count() == 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.fail(
          "entity.get",
          core::json::object({{"entity", guid}})
        ) == protocol_error_code::ENTITY_NOT_FOUND);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 1);
        // Redo recreates the entity with the same guid.
        (void) editor.ok("entity.get", core::json::object({{"entity", guid}}));
    }

    TEST_CASE("entity.create - an explicit guid is honoured and a duplicate is INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        const std::string wanted = core::uuid::generate().to_string();
        const core::json::document result = editor.ok(
          "entity.create",
          core::json::object({{"name", "Fixed"}, {"guid", wanted}})
        );
        CHECK(result.root()["guid"].as_string() == wanted);
        CHECK(editor.fail(
          "entity.create",
          core::json::object({{"name", "Dup"}, {"guid", wanted}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "entity.create",
          core::json::object({{"name", "Bad"}, {"guid", "not-a-uuid"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("entity.create - components, parent and index are applied") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        (void) editor.create_entity("First", parent);
        const core::json::document result = editor.ok(
          "entity.create",
          core::json::object({
            {"name", "Second"},
            {"parent", parent},
            {"index", 0},
            {"components", core::json::object({{"sprite", core::json::object({{"size", core::json::array({
              2.0f,
              3.0f,
            })}})}})},
          })
        );
        const std::string guid = std::string(result.root()["guid"].as_string());
        const core::json::document got = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        CHECK(got.root()["parent"].as_string() == parent);
        CHECK(got.root()["components"].contains("conjure.renderer.sprite"));
        CHECK(got.root()["components"]["conjure.renderer.sprite"]["size"][1].as_f32() == doctest::Approx(3.0f));
        const core::json::document parentInfo = editor.ok("entity.get", core::json::object({{"entity", parent}}));
        REQUIRE(parentInfo.root()["children"].size() == 2);
        CHECK(parentInfo.root()["children"][0].as_string() == guid);
        CHECK(editor.fail(
          "entity.create",
          core::json::object({
            {"name", "x"},
            {"components", core::json::object({{"nope", core::json::document::object()}})},
          })
        ) == protocol_error_code::TYPE_NOT_FOUND);
        CHECK(editor.scene().world().entity_count() == 3);
    }

    TEST_CASE("entity.destroy - a subtree is restored with children, components and sibling index") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string first = editor.create_entity("First", root);
        const std::string middle = editor.create_entity("Middle", root);
        const std::string last = editor.create_entity("Last", root);
        const std::string grandchild = editor.create_entity("Grandchild", middle);
        (void) editor.ok("component.add", core::json::object({{"entity", grandchild}, {"type", "sprite"}}));
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", middle}, {"position", vec3(1.0f, 2.0f, 3.0f)}})
        );
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const core::json::document destroyed = editor.ok("entity.destroy", core::json::object({{"entity", middle}}));
        CHECK(destroyed.root()["destroyed"].as_i64() == 2);
        CHECK(editor.scene().world().entity_count() == 3);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        const core::json::document rootInfo = editor.ok("entity.get", core::json::object({{"entity", root}}));
        REQUIRE(rootInfo.root()["children"].size() == 3);
        CHECK(rootInfo.root()["children"][0].as_string() == first);
        CHECK(rootInfo.root()["children"][1].as_string() == middle);
        CHECK(rootInfo.root()["children"][2].as_string() == last);
        const core::json::document grand = editor.ok("entity.get", core::json::object({{"entity", grandchild}}));
        CHECK(grand.root()["components"].contains("conjure.renderer.sprite"));
    }

    TEST_CASE("entity.destroy_many - outermost subtrees only, restored in order") {
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("A");
        const std::string b = editor.create_entity("B");
        const std::string child = editor.create_entity("Child", a);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const core::json::document result = editor.ok(
          "entity.destroy_many",
          core::json::object({{"entities", core::json::array({a, child, b})}})
        );
        CHECK(result.root()["destroyed"].as_i64() == 3);
        CHECK(editor.scene().world().entity_count() == 0);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("regression - entity.destroy_many undo keeps the sibling order when survivors sit in between") {
        editor_test::headless_editor editor = {};
        SUBCASE("roots") {
            const std::string a = editor.create_entity("A");
            const std::string b = editor.create_entity("B");
            const std::string c = editor.create_entity("C");
            const std::string d = editor.create_entity("D");
            const std::string e = editor.create_entity("E");
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            (void) editor.ok("entity.destroy_many", core::json::object({{"entities", core::json::array({d, b})}}));
            REQUIRE(editor.scene().roots().size() == 3);
            (void) editor.ok("history.undo");
            const std::span<const scene::root_entry> roots = editor.scene().roots();
            REQUIRE(roots.size() == 5);
            const std::vector<std::string> expected = {a, b, c, d, e};
            for (usize index = 0; index < roots.size(); ++index) {
                CAPTURE(index);
                CHECK(editor.scene().guid_of(roots[index].entity)->to_string() == expected[index]);
            }
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
            (void) editor.ok("history.redo");
            REQUIRE(editor.scene().roots().size() == 3);
            CHECK(editor.scene().guid_of(editor.scene().roots()[0].entity)->to_string() == a);
            CHECK(editor.scene().guid_of(editor.scene().roots()[1].entity)->to_string() == c);
            CHECK(editor.scene().guid_of(editor.scene().roots()[2].entity)->to_string() == e);
            (void) editor.ok("history.undo");
            for (usize index = 0; index < 5; ++index) {
                CAPTURE(index);
                CHECK(editor.scene().guid_of(editor.scene().roots()[index].entity)->to_string() == expected[index]);
            }
        }
        SUBCASE("children of one parent") {
            const std::string parent = editor.create_entity("Parent");
            const std::string first = editor.create_entity("First", parent);
            const std::string second = editor.create_entity("Second", parent);
            const std::string third = editor.create_entity("Third", parent);
            const std::string fourth = editor.create_entity("Fourth", parent);
            (void) editor.create_entity("Grandchild", second);
            const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
            (void) editor.ok(
              "entity.destroy_many",
              core::json::object({{"entities", core::json::array({fourth, second})}})
            );
            core::json::document info = editor.ok("entity.get", core::json::object({{"entity", parent}}));
            REQUIRE(info.root()["children"].size() == 2);
            (void) editor.ok("history.undo");
            info = editor.ok("entity.get", core::json::object({{"entity", parent}}));
            REQUIRE(info.root()["children"].size() == 4);
            CHECK(info.root()["children"][0].as_string() == first);
            CHECK(info.root()["children"][1].as_string() == second);
            CHECK(info.root()["children"][2].as_string() == third);
            CHECK(info.root()["children"][3].as_string() == fourth);
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
            (void) editor.ok("history.redo");
            info = editor.ok("entity.get", core::json::object({{"entity", parent}}));
            REQUIRE(info.root()["children"].size() == 2);
            CHECK(info.root()["children"][0].as_string() == first);
            CHECK(info.root()["children"][1].as_string() == third);
        }
    }

    TEST_CASE("entity.rename - changes the name and undo restores it") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Old");
        (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "New"}}));
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "New");
        (void) editor.ok("history.undo");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Old");
        // Paths resolve by name.
        (void) editor.ok("entity.get", core::json::object({{"entity", "Old"}}));
    }

    TEST_CASE("regression - F648 entity names that are empty or contain '/' are INVALID_ARGS in create, create_many, "
      "rename") {
        editor_test::headless_editor editor = {};
        for (const std::string_view bad : {std::string_view("a/b"), std::string_view(""), std::string_view("/")}) {
            CAPTURE(bad);
            CHECK(editor.fail(
              "entity.create",
              core::json::object({{"name", bad}})
            ) == protocol_error_code::INVALID_ARGS);
            CHECK(editor.fail(
              "entity.create_many",
              core::json::object({{"count", 2}, {"nameFormat", bad}})
            ) == protocol_error_code::INVALID_ARGS);
            const core::json::document nameComponent = core::json::object({{"value", bad}});
            CHECK(editor.fail(
              "entity.create",
              core::json::object({{"name", "ok"}, {"components", core::json::object({{"name", nameComponent}})}})
            ) == protocol_error_code::INVALID_ARGS);
        }
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.context().undo().size() == 0);
        const std::string guid = editor.create_entity("Kept");
        CHECK(editor.fail(
          "entity.rename",
          core::json::object({{"entity", guid}, {"name", "x/y"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("entity.rename", core::json::object({{"entity", guid}, {"name", ""}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Kept");
        // Duplicate names are allowed by design (an ambiguous path lists the candidates), and so is a {i} format.
        (void) editor.create_entity("Kept");
        (void) editor.ok("entity.create_many", core::json::object({{"count", 2}, {"nameFormat", "Cell {i}"}}));
    }

    TEST_CASE("regression - F648 undo of a rename restores a previous name containing '/'") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Imported");
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        const ecs::entity entity = editor.scene().find_guid(*parsed);
        // A name a scene file or a model import can give an entity, which no client may send.
        CONJURE_REQUIRE_OK(editor.scene().set_name(entity, core::string_id("mesh/node.001")));
        (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "Clean"}}));
        (void) editor.ok("history.undo");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() ==
          "mesh/node.001");
        (void) editor.ok("history.redo");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Clean");
    }

    TEST_CASE("regression - phase4a images-4 create_many and destroy_many name their counts as people read them") {
        // The History panel showed "Create 1 entities" and "Destroy 1 entities".
        editor_test::headless_editor editor = {};
        const auto last_label = [&editor]() {
            const std::vector<const undo_entry *> entries = editor.context().undo().entries();
            REQUIRE_FALSE(entries.empty());
            return entries.back()->label;
        };
        const core::json::document single = editor.ok("entity.create_many", core::json::object({{"count", 1}}));
        CHECK(last_label() == "Create 1 entity");
        const core::json::document pair = editor.ok("entity.create_many", core::json::object({{"count", 2}}));
        CHECK(last_label() == "Create 2 entities");
        const std::string first(single.root()["guids"][0].as_string());
        (void) editor.ok("entity.destroy_many", core::json::object({{"entities", core::json::array({first})}}));
        CHECK(last_label() == "Destroy 1 entity");
        const core::json::document both = core::json::document::from_value(pair.root()["guids"]);
        (void) editor.ok("entity.destroy_many", core::json::object({{"entities", both}}));
        CHECK(last_label() == "Destroy 2 entities");
    }

    TEST_CASE("regression - F485 entity.create_many with count 2.0 creates two entities") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok("entity.create_many", core::json::object({{"count", 2.0}}));
        CHECK(created.root()["count"].as_u64() == 2);
        CHECK(editor.scene().world().entity_count() == 2);
        CHECK(editor.fail(
          "entity.create_many",
          core::json::object({{"count", 2.5}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("entity.set_parent - refused commands identify objects and the offending arguments") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Trunk");
        const std::string leaf = editor.create_entity("Leaf", root);
        const auto before = editor.context().undo().size();
        const auto cycle = editor.send("entity.set_parent", core::json::object({{"entity", root}, {"parent", leaf}}));
        REQUIRE_FALSE(cycle.ok);
        CHECK(cycle.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(cycle.errorMessage.find("Trunk") != std::string::npos);
        CHECK(cycle.errorMessage.find(root) != std::string::npos);
        CHECK(cycle.errorMessage.find("Leaf") != std::string::npos);
        CHECK(cycle.errorMessage.find(leaf) != std::string::npos);
        CHECK(cycle.errorMessage.find("descendant") != std::string::npos);
        const auto self = editor.send("entity.set_parent", core::json::object({{"entity", root}, {"parent", root}}));
        REQUIRE_FALSE(self.ok);
        CHECK(self.errorMessage.find("Trunk") != std::string::npos);
        CHECK(self.errorMessage.find(root) != std::string::npos);
        CHECK(self.errorMessage.find("own parent") != std::string::npos);
        const auto twice = editor.send("component.add", core::json::object({{"entity", root}, {"type", "transform"}}));
        REQUIRE_FALSE(twice.ok);
        CHECK(twice.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(twice.errorMessage.find("Trunk") != std::string::npos);
        CHECK(twice.errorMessage.find(root) != std::string::npos);
        CHECK(twice.errorMessage.find("local_transform") != std::string::npos);
        const auto fov = editor.send("view.set_camera", core::json::object({{"fov", 180}}));
        REQUIRE_FALSE(fov.ok);
        CHECK(fov.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(fov.errorMessage.find("args.fov") != std::string::npos);
        CHECK(editor.context().undo().size() == before);
    }

    TEST_CASE("entity.create - depth and duplicate guid refusals name the objects without exposing handles") {
        editor_test::headless_editor editor = {};
        const auto twig = editor.create_entity("Twig");
        auto leaf = editor.create_entity("Root");
        for (u32 depth = 1; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
            leaf = editor.create_entity("Leaf", leaf);
        }
        const auto before = editor.context().undo().revision();
        const auto count = editor.scene().world().entity_count();
        const auto depthError = [&](const auto &reply) {
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find("args.parent") != std::string::npos);
            CHECK(reply.errorMessage.find("Leaf") != std::string::npos);
            CHECK(reply.errorMessage.find(leaf) != std::string::npos);
            CHECK(reply.errorMessage.find("too deep") != std::string::npos);
        };
        depthError(editor.send("entity.create", core::json::object({{"parent", leaf}})));
        depthError(editor.send("entity.create_many", core::json::object({{"parent", leaf}, {"count", 2}})));
        const auto moved = editor.send("entity.set_parent", core::json::object({{"entity", twig}, {"parent", leaf}}));
        depthError(moved);
        CHECK(moved.errorMessage.find("Twig") != std::string::npos);
        CHECK(moved.errorMessage.find(twig) != std::string::npos);

        const auto duplicate = editor.send(
          "component.set", core::json::object({{"entity", twig}, {"path", "guid.value"}, {"value", leaf}})
        );
        REQUIRE_FALSE(duplicate.ok);
        CHECK(duplicate.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(duplicate.errorMessage.find("Leaf") != std::string::npos);
        CHECK(duplicate.errorMessage.find(leaf) != std::string::npos);
        const auto requested = core::uuid::generate().to_string();
        const auto twice = editor.send("entity.create_many", core::json::object({
          {"count", 2}, {"guids", core::json::array({requested, requested})}
        }));
        REQUIRE_FALSE(twice.ok);
        CHECK(twice.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(twice.errorMessage == "args.guids: " + requested + " is listed twice");
        CHECK(editor.scene().find_guid(*core::uuid::parse(requested)).is_null());
        CHECK_FALSE(editor.scene().find_guid(*core::uuid::parse(twig)).is_null());
        CHECK(editor.scene().world().entity_count() == count);
        CHECK(editor.context().undo().revision() == before);
    }

    TEST_CASE("entity.set_parent - keeps the world transform by default and undo restores the old parent") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", parent}, {"position", vec3(10.0f, 0.0f, 0.0f)}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", vec3(1.0f, 0.0f, 0.0f)}})
        );
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", child}, {"parent", parent}}));
        editor.pump(1);
        const ecs::entity childEntity = editor.scene().find_guid(*core::uuid::parse(child));
        const std::optional<math::transform> world = editor.scene().world_transform_of(childEntity);
        REQUIRE(world.has_value());
        CONJURE_CHECK_APPROX(world->position, math::vec3(1.0f, 0.0f, 0.0f));
        const std::optional<math::transform> local = editor.scene().local_transform_of(childEntity);
        REQUIRE(local.has_value());
        CONJURE_CHECK_APPROX(local->position, math::vec3(-9.0f, 0.0f, 0.0f));
        (void) editor.ok("history.undo");
        CHECK(editor.scene().tree().parent_of(childEntity).is_null());
        const std::optional<math::transform> restored = editor.scene().local_transform_of(childEntity);
        REQUIRE(restored.has_value());
        CONJURE_CHECK_APPROX(restored->position, math::vec3(1.0f, 0.0f, 0.0f));
        // keepWorld false keeps the local transform instead; null parent moves to the root.
        (void) editor.ok(
          "entity.set_parent",
          core::json::object({{"entity", child}, {"parent", parent}, {"keepWorld", false}})
        );
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(childEntity)->position, math::vec3(1.0f, 0.0f, 0.0f));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", child}, {"parent", nullptr}}));
        CHECK(editor.scene().tree().parent_of(childEntity).is_null());
        CHECK(editor.fail(
          "entity.set_parent",
          core::json::object({{"entity", parent}, {"parent", parent}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F646 entity.set_parent to the root answers parent null like entity.get") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        const core::json::document rooted =
          editor.ok("entity.set_parent", core::json::object({{"entity", child}, {"parent", nullptr}}));
        CHECK(rooted.root()["guid"].as_string() == child);
        REQUIRE(rooted.root().contains("parent"));
        CHECK(rooted.root()["parent"].is_null());
        CHECK(editor.ok("entity.get", core::json::object({{"entity", child}})).root()["parent"].is_null());
        // Under a parent the answer is still the parent's guid.
        const core::json::document moved =
          editor.ok("entity.set_parent", core::json::object({{"entity", child}, {"parent", parent}}));
        CHECK(moved.root()["parent"].as_string() == parent);
    }

    TEST_CASE("entity.duplicate - copies the subtree next to the original and undo removes the copies") {
        editor_test::headless_editor editor = {};
        const std::string original = editor.create_entity("Original");
        (void) editor.create_entity("Child", original);
        (void) editor.ok("component.add", core::json::object({{"entity", original}, {"type", "sprite"}}));
        const core::json::document result = editor.ok(
          "entity.duplicate",
          core::json::object({{"entity", original}, {"count", 2}, {"offset", vec3(1.0f, 0.0f, 0.0f)}})
        );
        REQUIRE(result.root()["guids"].size() == 2);
        CHECK(editor.scene().world().entity_count() == 6);
        const std::string copy = std::string(result.root()["guids"][1].as_string());
        const core::json::document copyInfo = editor.ok("entity.get", core::json::object({{"entity", copy}}));
        CHECK(copyInfo.root()["children"].size() == 1);
        CHECK(copyInfo.root()["components"].contains("conjure.renderer.sprite"));
        const core::json::value position = copyInfo.root()["components"]["conjure.scene.local_transform"]["position"];
        CHECK(position[0].as_f32() == doctest::Approx(2.0f));
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 2);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 6);
        (void) editor.ok("entity.get", core::json::object({{"entity", copy}}));
    }

    TEST_CASE("entity.create_many - creates 10,000 entities with overrides and one undo entry") {
        editor_test::headless_editor editor = {};
        core::json::document overrides = core::json::document::array();
        for (int index = 0; index < 3; ++index) {
            overrides.push_back(core::json::object({{"transform", core::json::object({{"position", vec3(
              static_cast<f32>(index),
              0.0f,
              0.0f
            )}})}}));
        }
        const core::json::document result = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 10000},
            {"nameFormat", "Cell_{i}"},
            {"components", core::json::object({{"sprite", core::json::object({{"size", core::json::array({
              0.9f,
              0.9f,
            })}})}})},
            {"overrides", overrides},
          })
        );
        CHECK(result.root()["count"].as_i64() == 10000);
        REQUIRE(result.root()["guids"].size() == 10000);
        CHECK(editor.scene().world().entity_count() == 10000);
        CHECK(editor.context().undo().size() == 1);
        const std::string second = std::string(result.root()["guids"][2].as_string());
        const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", second}}));
        CHECK(info.root()["name"].as_string() == "Cell_2");
        CHECK(
          info.root()["components"]["conjure.scene.local_transform"]["position"][0].as_f32() == doctest::Approx(2.0f)
        );
        CHECK(info.root()["components"].contains("conjure.renderer.sprite"));
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().world().entity_count() == 10000);
        (void) editor.ok("entity.get", core::json::object({{"entity", second}}));
        CHECK(editor.fail(
          "entity.create_many",
          core::json::object({{"count", 0}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("entity.create_many - a guid override identifies the copy in the reply, undo and redo") {
        editor_test::headless_editor editor = {};
        const std::string first = core::uuid::generate().to_string();
        const std::string original = core::uuid::generate().to_string();
        const std::string replacement = core::uuid::generate().to_string();
        const core::json::document result = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 2},
            {"guids", core::json::array({first, original})},
            {"overrides",
             core::json::array({
               core::json::document::object(),
               core::json::object({{"guid", core::json::object({{"value", replacement}})}}),
             })},
          })
        );
        REQUIRE(result.root()["guids"].size() == 2);
        CHECK(result.root()["guids"][0].as_string() == first);
        CHECK(result.root()["guids"][1].as_string() == replacement);
        const auto missing = [&editor](const std::string &guid) {
            CHECK(editor.fail(
              "entity.get",
              core::json::object({{"entity", guid}})
            ) == protocol_error_code::ENTITY_NOT_FOUND);
        };
        const auto check_copies = [&]() {
            CHECK(editor.scene().world().entity_count() == 2);
            const core::json::document copy = editor.ok("entity.get", core::json::object({{"entity", replacement}}));
            CHECK(copy.root()["name"].as_string() == "Entity_1");
            CHECK(copy.root()["guid"].as_string() == replacement);
            const core::json::document kept = editor.ok("entity.get", core::json::object({{"entity", first}}));
            CHECK(kept.root()["name"].as_string() == "Entity_0");
            missing(original);
            CHECK(editor.scene().validate().has_value());
        };
        check_copies();
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        missing(first);
        missing(original);
        missing(replacement);
        (void) editor.ok("history.redo");
        check_copies();
    }

    TEST_CASE("entity.create_many - redo starts from the generated guids before applying overrides in order") {
        editor_test::headless_editor editor = {};
        const std::string first = core::uuid::generate().to_string();
        const std::string second = core::uuid::generate().to_string();
        // The alias and the registered name address the same component. The first copy briefly owns the
        // second copy's final guid. Starting a redo with the final guids would make that write a duplicate.
        const core::json::document result = editor.ok(
          "entity.create_many",
          core::json::object({
            {"count", 2},
            {"overrides",
             core::json::array({
               core::json::object({
                 {"guid", core::json::object({{"value", second}})},
                 {"conjure.scene.guid", core::json::object({{"value", first}})},
               }),
               core::json::object({{"guid", core::json::object({{"value", second}})}}),
             })},
          })
        );
        REQUIRE(result.root()["guids"].size() == 2);
        CHECK(result.root()["guids"][0].as_string() == first);
        CHECK(result.root()["guids"][1].as_string() == second);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        const core::json::document a = editor.ok("entity.get", core::json::object({{"entity", first}}));
        const core::json::document b = editor.ok("entity.get", core::json::object({{"entity", second}}));
        CHECK(a.root()["name"].as_string() == "Entity_0");
        CHECK(b.root()["name"].as_string() == "Entity_1");
    }

    TEST_CASE("entity.create_many - a duplicate, null or malformed guid override rolls back every copy") {
        editor_test::headless_editor editor = {};
        const std::string existing = editor.create_entity("Existing");
        const std::string first = core::uuid::generate().to_string();
        const usize entries = editor.context().undo().size();
        const auto refused = [&](const std::string &guid) {
            CAPTURE(guid);
            CHECK(editor.fail(
              "entity.create_many",
              core::json::object({
                {"count", 2},
                {"overrides",
                 core::json::array({
                   core::json::object({{"guid", core::json::object({{"value", first}})}}),
                   core::json::object({{"guid", core::json::object({{"value", guid}})}}),
                 })},
              })
            ) == protocol_error_code::INVALID_ARGS);
            CHECK(editor.context().undo().size() == entries);
            CHECK(editor.scene().world().entity_count() == 1);
            CHECK(editor.scene().find_guid(core::uuid::parse(first).value()).is_null());
            CHECK(editor.scene().validate().has_value());
        };
        refused(existing);
        refused(first);
        refused(core::uuid::null().to_string());
        refused("not-a-guid");
    }

    TEST_CASE("entity.set_transform / entity.get - local and world space, undo restores the local transform") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("P");
        const std::string child = editor.create_entity("C", parent);
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", parent}, {"position", vec3(5.0f, 0.0f, 0.0f)}})
        );
        editor.pump(1);
        const core::json::document local = editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", child},
            {"position", vec3(1.0f, 2.0f, 3.0f)},
            {"rotation", vec3(0.0f, 90.0f, 0.0f)},
            {"scale", vec3(2.0f, 2.0f, 2.0f)},
          })
        );
        CHECK(local.root()["local"]["position"][2].as_f32() == doctest::Approx(3.0f));
        CHECK(local.root()["local"]["scale"][0].as_f32() == doctest::Approx(2.0f));
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", vec3(0.0f, 0.0f, 0.0f)}, {"space", "world"}})
        );
        editor.pump(1);
        const ecs::entity childEntity = editor.scene().find_guid(*core::uuid::parse(child));
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(childEntity)->position, math::vec3(-5.0f, 0.0f, 0.0f));
        (void) editor.ok("history.undo");
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(childEntity)->position, math::vec3(1.0f, 2.0f, 3.0f));
        CHECK(editor.fail(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", core::json::array({1.0f})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"space", "sideways"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("entity.set_enabled - toggles and undo restores") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Toggle");
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        CHECK_FALSE(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["enabled"].as_bool());
        (void) editor.ok("history.undo");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["enabled"].as_bool());
    }

    TEST_CASE("entity.find - filters by name, component, tag and layer in hierarchy order") {
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("Cell");
        const std::string b = editor.create_entity("Cell");
        (void) editor.create_entity("Other");
        (void) editor.ok("component.add", core::json::object({{"entity", b}, {"type", "sprite"}}));
        const core::json::document byName = editor.ok("entity.find", core::json::object({{"name", "Cell"}}));
        REQUIRE(byName.root()["guids"].size() == 2);
        CHECK(byName.root()["guids"][0].as_string() == a);
        const core::json::document byComponent = editor.ok(
          "entity.find",
          core::json::object({{"name", "Cell"}, {"component", "sprite"}})
        );
        REQUIRE(byComponent.root()["guids"].size() == 1);
        CHECK(byComponent.root()["guids"][0].as_string() == b);
        const core::json::document limited = editor.ok("entity.find", core::json::object({{"limit", 1}}));
        CHECK(limited.root()["guids"].size() == 1);
        CHECK(limited.root()["total"].as_i64() == 3);
        CHECK(editor.fail(
          "entity.find",
          core::json::object({{"component", "no_such_component"}})
        ) == protocol_error_code::TYPE_NOT_FOUND);

        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", a},
            {"type", "conjure.scene.tag"},
            {"value", core::json::object({{"value", "enemy"}})},
          })
        );
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", b},
            {"type", "conjure.scene.layer"},
            {"value", core::json::object({{"index", 3}})},
          })
        );
        const core::json::document byTag = editor.ok("entity.find", core::json::object({{"tag", "enemy"}}));
        REQUIRE(byTag.root()["guids"].size() == 1);
        CHECK(byTag.root()["guids"][0].as_string() == a);
        const core::json::document byLayer = editor.ok("entity.find", core::json::object({{"layer", 3}}));
        REQUIRE(byLayer.root()["guids"].size() == 1);
        CHECK(byLayer.root()["guids"][0].as_string() == b);
        const core::json::document byNameAndLayer = editor.ok(
          "entity.find",
          core::json::object({{"name", "Cell"}, {"layer", 3}})
        );
        REQUIRE(byNameAndLayer.root()["guids"].size() == 1);
        CHECK(byNameAndLayer.root()["guids"][0].as_string() == b);
        CHECK(editor.fail("entity.find", core::json::object({{"layer", 32}})) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("entity.get - an untagged entity reports tag \"\" and entity.find {tag:\"\"} finds it") {
        editor_test::headless_editor editor = {};
        const std::string tagged = editor.create_entity("Tagged");
        const std::string plain = editor.create_entity("Plain");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", tagged},
            {"type", "conjure.scene.tag"},
            {"value", core::json::object({{"value", "enemy"}})},
          })
        );
        CHECK(editor.ok("entity.get", core::json::object({{"entity", plain}})).root()["tag"].as_string() == "");
        CHECK(editor.ok("entity.get", core::json::object({{"entity", tagged}})).root()["tag"].as_string() == "enemy");
        const core::json::document untagged = editor.ok("entity.find", core::json::object({{"tag", ""}}));
        REQUIRE(untagged.root()["guids"].size() == 1);
        CHECK(untagged.root()["guids"][0].as_string() == plain);
    }

    TEST_CASE("entity.bounds - a bare entity reports a unit box around its position") {
        editor_test::headless_editor editor = {};
        const std::string bare = editor.create_entity("Bare");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", bare}, {"position", vec3(3.0f, 0.0f, 0.0f)}})
        );
        editor.pump(1);
        const core::json::document bounds = editor.ok("entity.bounds", core::json::object({{"entity", bare}}));
        CHECK(bounds.root()["min"][0].as_f32() == doctest::Approx(2.5f));
        CHECK(bounds.root()["max"][0].as_f32() == doctest::Approx(3.5f));
        CHECK_FALSE(bounds.root()["fromRenderBounds"].as_bool());
    }

    TEST_CASE("entity.bounds - without render bounds the box covers every entity of the subtree") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string right = editor.create_entity("Right", root);
        const std::string left = editor.create_entity("Left", root);
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", right}, {"position", vec3(1.0f, 0.0f, 0.0f)}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", left}, {"position", vec3(-1.0f, 0.0f, 0.0f)}})
        );
        const core::json::document bounds = editor.ok("entity.bounds", core::json::object({{"entity", root}}));
        CHECK_FALSE(bounds.root()["fromRenderBounds"].as_bool(true));
        const std::array<f32, 3> expectedMin = {-1.5f, -0.5f, -0.5f};
        const std::array<f32, 3> expectedMax = {1.5f, 0.5f, 0.5f};
        for (usize axis = 0; axis < 3; ++axis) {
            CAPTURE(axis);
            CHECK(bounds.root()["min"][axis].as_f32() == doctest::Approx(expectedMin[axis]));
            CHECK(bounds.root()["max"][axis].as_f32() == doctest::Approx(expectedMax[axis]));
        }
    }

    TEST_CASE("view.focus - F frames the drawn tip of the selected mirrored subtree") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Mirror");
        const auto turn = editor.create_entity("Turn", root);
        const auto tip = editor.create_entity("Tip", turn);
        (void) editor.ok("entity.set_transform", core::json::object({{"entity", root}, {"scale", vec3(-1, 3, 1)}}));
        (void) editor.ok("entity.set_transform", core::json::object({{"entity", turn}, {"rotation", vec3(0, 0, 45)}}));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({root})}}));
        // The local point on +X lands at (-0.5, 1.5), well outside the old frame.
        const f32 offset = std::sqrt(0.5f);
        SUBCASE("a local box off the origin") {
            const auto entity = editor.scene().find_guid(*core::uuid::parse(tip));
            scene::local_bounds local = {};
            local.box = math::aabb::from_center_extents(math::vec3(offset, 0, 0), math::vec3(0.1f));
            CONJURE_REQUIRE_OK(editor.scene().world().add<scene::local_bounds>(entity, local));
            const auto focus = editor.ok("view.focus");
            CONJURE_CHECK_APPROX(editor.context().camera().target(), math::vec3(-0.5f, 1.5f, 0));
            CHECK(focus.root()["bounds"]["min"][1].as_f32() > 1.0f);
            const auto bounds = editor.ok("entity.bounds", core::json::object({{"entity", root}}));
            CHECK(bounds.root()["fromRenderBounds"].as_bool());
            CHECK(bounds.root()["max"][1].as_f32() == doctest::Approx(1.5f + 0.6f * offset));
        }
        SUBCASE("a bare tip gets a metre around its actual position") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", tip}, {"position", vec3(offset, 0, 0)},
            }));
            const auto focus = editor.ok("view.focus");
            CHECK(focus.root()["bounds"]["max"][1].as_f32() == doctest::Approx(2.0f));
            CONJURE_CHECK_APPROX(editor.context().camera().target(), math::vec3(-0.25f, 0.75f, 0));
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("entity.bounds - waiting for a mesh places both it and a sibling in the mirrored frame") {
        editor_test::headless_editor editor = {};
        const auto card = testing::import_box_card(editor);
        const auto root = editor.create_entity("Mirror");
        const auto other = editor.create_entity("Other", root);
        (void) editor.ok("entity.set_transform", core::json::object({{"entity", root}, {"scale", vec3(-1, 3, 1)}}));
        (void) editor.ok("entity.set_parent", core::json::object({
          {"entity", card.guid}, {"parent", root}, {"keepWorld", false},
        }));
        for (const auto &guid : {card.guid, other}) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"rotation", vec3(0, 0, 45)},
            }));
        }
        const auto entity = editor.scene().find_guid(*core::uuid::parse(other));
        scene::local_bounds local = {};
        local.box = math::aabb::from_center_extents(math::vec3(-6, 0, 0), math::vec3(0.5f));
        CONJURE_REQUIRE_OK(editor.scene().world().add<scene::local_bounds>(entity, local));
        const auto answer = editor.ok("entity.bounds", core::json::object({{"entity", root}, {"waitForMesh", true}}));
        CHECK(answer.root()["fromRenderBounds"].as_bool());
        // The quad reaches (2, 2) in its own space. The other box reaches (-6.5, -0.5).
        CHECK(answer.root()["max"][1].as_f32() == doctest::Approx(12.0f / std::sqrt(2.0f)));
        CHECK(answer.root()["min"][1].as_f32() == doctest::Approx(-21.0f / std::sqrt(2.0f)));
    }
#endif

    TEST_CASE("view.focus - an entity without render bounds frames its whole subtree") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Far", root);
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", vec3(0.0f, 4.0f, 0.0f)}})
        );
        const core::json::document focused = editor.ok("view.focus", core::json::object({{"entity", root}}));
        CHECK(focused.root()["bounds"]["min"][1].as_f32() == doctest::Approx(-0.5f));
        CHECK(focused.root()["bounds"]["max"][1].as_f32() == doctest::Approx(4.5f));
        // The several-entities and whole-scene branches frame subtrees the same way.
        const core::json::document several = editor.ok(
          "view.focus",
          core::json::object({{"entities", core::json::array({root})}})
        );
        CHECK(several.root()["bounds"]["max"][1].as_f32() == doctest::Approx(4.5f));
        (void) editor.ok("selection.clear");
        const core::json::document whole = editor.ok("view.focus");
        CHECK(whole.root()["bounds"]["max"][1].as_f32() == doctest::Approx(4.5f));
    }

    TEST_CASE("entity.restore - a repeated archive names the argument without an internal handle") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Root");
        const auto root = editor.scene().find_guid(*core::uuid::parse(guid));
        const auto archive = support::capture_subtree(editor.scene(), root);
        CONJURE_REQUIRE_OK(archive);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        const auto args = core::json::object({{"archive", archive.value()}});
        (void) editor.ok("entity.restore", args);
        const auto before = editor.context().undo().revision();
        const auto restored = editor.scene().find_guid(*core::uuid::parse(guid));
        REQUIRE_FALSE(restored.is_null());
        const auto again = editor.send("entity.restore", args);
        REQUIRE_FALSE(again.ok);
        CHECK(again.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(again.errorMessage == "args.archive: an object with one of its guids is already in the scene");
        CHECK(editor.scene().find_guid(*core::uuid::parse(guid)) == restored);
        CHECK(editor.context().undo().revision() == before);
    }

    TEST_CASE("entity.create / create_many / restore - parent null creates at the scene root") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok(
          "entity.create",
          core::json::object({{"name", "Rooted"}, {"parent", nullptr}})
        );
        const std::string guid = std::string(created.root()["guid"].as_string());
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["parent"].is_null());
        const core::json::document many = editor.ok(
          "entity.create_many",
          core::json::object({{"count", 2}, {"parent", nullptr}})
        );
        REQUIRE(many.root()["guids"].size() == 2);
        for (const core::json::value manyGuid : many.root()["guids"]) {
            const core::json::document info = editor.ok(
              "entity.get",
              core::json::object({{"entity", std::string(manyGuid.as_string())}})
            );
            CHECK(info.root()["parent"].is_null());
        }
        const ecs::entity rooted = editor.scene().find_guid(*core::uuid::parse(guid));
        const core::result<core::json::document> archive = support::capture_subtree(editor.scene(), rooted);
        CONJURE_REQUIRE_OK(archive);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        const core::json::document restored = editor.ok(
          "entity.restore",
          core::json::object({{"archive", archive.value()}, {"parent", nullptr}})
        );
        CHECK(restored.root()["guid"].as_string() == guid);
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["parent"].is_null());
        CHECK(editor.scene().roots().size() == 3);
    }

    TEST_CASE("regression - undo of entity.create_many with 10000 entities restores an empty scene and redo brings "
      "them back in order") {
        editor_test::headless_editor editor = {};
        const core::json::document result = editor.ok(
          "entity.create_many",
          core::json::object({{"count", 10000}, {"nameFormat", "Cell_{i}"}})
        );
        REQUIRE(result.root()["guids"].size() == 10000);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
        CHECK(editor.scene().roots().empty());
        (void) editor.ok("history.redo");
        REQUIRE(editor.scene().roots().size() == 10000);
        for (usize index = 0; index < 10000; index += 997) {
            CAPTURE(index);
            CHECK(editor.scene().guid_of(editor.scene().roots()[index].entity)->to_string() ==
              result.root()["guids"][index].as_string());
        }

        // Undo of a destroy_many over every tenth root, listed in reverse, puts each back at its own position.
        core::json::document doomed = core::json::document::array();
        for (usize index = 10000; index > 0; --index) {
            if ((index - 1) % 10 == 0) {
                doomed.push_back(result.root()["guids"][index - 1].as_string());
            }
        }
        const core::json::document destroyed = editor.ok(
          "entity.destroy_many",
          core::json::object({{"entities", doomed}})
        );
        CHECK(destroyed.root()["destroyed"].as_i64() == 1000);
        CHECK(editor.scene().roots().size() == 9000);
        (void) editor.ok("history.undo");
        REQUIRE(editor.scene().roots().size() == 10000);
        usize firstMisplaced = 10000;
        for (usize index = 0; index < 10000; ++index) {
            const std::string actual = editor.scene().guid_of(editor.scene().roots()[index].entity)->to_string();
            if (actual != result.root()["guids"][index].as_string()) {
                firstMisplaced = index;
                break;
            }
        }
        CHECK(firstMisplaced == 10000);
    }

    TEST_CASE("entity.* - the inverse of every entity command restores the serialised scene exactly") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string child = editor.create_entity("Child", root);
        (void) editor.ok("component.add", core::json::object({{"entity", child}, {"type", "sprite"}}));
        const editor_test::editor_snapshot initial = editor_test::capture_snapshot(editor);
        (void) editor.ok("entity.rename", core::json::object({{"entity", child}, {"name", "Renamed"}}));
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", vec3(4.0f, 5.0f, 6.0f)}})
        );
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", root}, {"enabled", false}}));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", child}, {"parent", nullptr}}));
        (void) editor.ok("entity.duplicate", core::json::object({{"entity", root}}));
        (void) editor.ok("entity.create_many", core::json::object({{"count", 5}, {"parent", root}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", root}}));
        const editor_test::editor_snapshot final = editor_test::capture_snapshot(editor);
        // Seven edits after the snapshot; the set-up commands stay applied.
        (void) editor.ok("history.undo", core::json::object({{"count", 7}}));
        const editor_test::editor_snapshot undone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(initial == undone, editor_test::describe_difference(initial, undone));
        (void) editor.ok("history.redo", core::json::object({{"count", 100}}));
        const editor_test::editor_snapshot redone = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(final == redone, editor_test::describe_difference(final, redone));
    }
}
