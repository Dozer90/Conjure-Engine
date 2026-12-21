#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/scene.h"
#include "editor/core/component_access.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

// component.* (docs/design/04_editor.md 3.5, R40): values move through JSON only.

using namespace conjure;
using namespace conjure::editor;

namespace {
    // A dynamic component whose registered name starts with the "transform" alias. Namespace-scope ids are
    // constant-initialised and never interned; intern() keeps the field name visible.
    const std::array<ecs::dynamic_field_desc, 1> RIG_FIELDS = {
        ecs::dynamic_field_desc{core::string_id::intern("weight"), core::reflect::type_id_of<f32>(), 0},
    };
}

TEST_SUITE("editor/commands_component") {

    TEST_CASE("component.add / remove / set - each is undoable and restores the serialised scene") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        const editor_test::editor_snapshot bare = editor_test::capture_snapshot(editor);
        const core::json::document added = editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "sprite"}})
        );
        CHECK(added.root()["type"].as_string() == "conjure.renderer.sprite");
        const editor_test::editor_snapshot withSprite = editor_test::capture_snapshot(editor);
        const core::json::document set = editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "sprite.size"}, {"value", core::json::array({3.0f, 4.0f})}})
        );
        CHECK(set.root()["previous"][0].as_f32() == doctest::Approx(1.0f));
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite.size"}})
        );
        CHECK(got.root()["value"][1].as_f32() == doctest::Approx(4.0f));
        CHECK(got.root()["kind"].as_string() == "VEC2");
        CHECK(got.root()["type"].as_string() == "conjure.renderer.sprite");
        (void) editor.ok("component.remove", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        CHECK(editor.fail(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite.size"}})
        ) == protocol_error_code::COMPONENT_NOT_FOUND);
        (void) editor.ok("history.undo");
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite.size"}})
        ).root()["value"][1].as_f32() == doctest::Approx(4.0f));
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot afterUndoSet = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(withSprite == afterUndoSet, editor_test::describe_difference(withSprite, afterUndoSet));
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot afterUndoAdd = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(bare == afterUndoAdd, editor_test::describe_difference(bare, afterUndoAdd));
    }

    TEST_CASE("regression - phase4a images-4 component.set_many names its count as people read it") {
        // The History panel showed "Set 1 values".
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("A");
        const auto last_label = [&editor]() {
            const std::vector<const undo_entry *> entries = editor.context().undo().entries();
            REQUIRE_FALSE(entries.empty());
            return entries.back()->label;
        };
        const core::json::document one = core::json::array({
          core::json::object({{"entity", a}, {"path", "transform.position.x"}, {"value", 5.0f}}),
        });
        (void) editor.ok("component.set_many", core::json::object({{"sets", one}}));
        CHECK(last_label() == "Set 1 value");
        const core::json::document two = core::json::array({
          core::json::object({{"entity", a}, {"path", "transform.position.x"}, {"value", 6.0f}}),
          core::json::object({{"entity", a}, {"path", "transform.position.y"}, {"value", 7.0f}}),
        });
        (void) editor.ok("component.set_many", core::json::object({{"sets", two}}));
        CHECK(last_label() == "Set 2 values");
    }

    TEST_CASE("component.set_many - one undo entry, all or nothing") {
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("A");
        const std::string b = editor.create_entity("B");
        const core::json::document sets = core::json::array({
          core::json::object({{"entity", a}, {"path", "transform.position.x"}, {"value", 5.0f}}),
          core::json::object({{"entity", b}, {"path", "transform.position.y"}, {"value", 6.0f}}),
        });
        const core::json::document result = editor.ok("component.set_many", core::json::object({{"sets", sets}}));
        CHECK(result.root()["applied"].as_i64() == 2);
        CHECK(editor.context().undo().size() == 3);
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", b}, {"path", "transform.position.y"}})
        ).root()["value"].as_f32() == doctest::Approx(6.0f));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const core::json::document failing = core::json::array({
          core::json::object({{"entity", a}, {"path", "transform.position.x"}, {"value", 50.0f}}),
          core::json::object({{"entity", b}, {"path", "transform.nothing"}, {"value", 1.0f}}),
        });
        CHECK(editor.fail(
          "component.set_many",
          core::json::object({{"sets", failing}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
        (void) editor.ok("history.undo");
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", a}, {"path", "transform.position.x"}})
        ).root()["value"].as_f32() == doctest::Approx(0.0f));
        CHECK(editor.fail(
          "component.set_many",
          core::json::object({{"sets", core::json::document::array()}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("component.set_many - undo and redo keep each edit on its entity across guid changes") {
        editor_test::headless_editor editor = {};
        const std::string a = editor.create_entity("Left");
        const std::string b = editor.create_entity("Right");
        const std::string spare = core::uuid::generate().to_string();
        const auto find = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const ecs::entity left = find(a);
        const ecs::entity right = find(b);
        const undo_stack &history = editor.context().undo();
        const usize depth = history.cursor();
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const auto check_state = [&](
          const std::string &leftGuid,
          const std::string &rightGuid,
          const std::string &unused,
          const std::string &leftName
        ) {
            CHECK(find(leftGuid) == left);
            CHECK(find(rightGuid) == right);
            CHECK(find(unused).is_null());
            const core::json::document first = editor.ok("entity.get", core::json::object({{"entity", leftGuid}}));
            const core::json::document second = editor.ok("entity.get", core::json::object({{"entity", rightGuid}}));
            CHECK(first.root()["name"].as_string() == leftName);
            CHECK(second.root()["name"].as_string() == "Right");
            CHECK(editor.scene().validate().has_value());
        };
        const auto exercise = [&](bool renameFirst, bool swap) {
            const std::string &finalLeft = swap ? b : spare;
            const std::string &finalRight = swap ? a : b;
            const std::string &unused = swap ? spare : a;
            const core::json::document rename = core::json::object({
              {"entity", a}, {"path", "name.value"}, {"value", "Edited"},
            });
            core::json::document sets = core::json::document::array();
            if (renameFirst) {
                sets.push_back(rename);
            }
            sets.push_back(core::json::object({{"entity", a}, {"path", "guid.value"}, {"value", spare}}));
            if (swap) {
                // Every target resolves before any write. A still addresses the left entity after it has moved.
                sets.push_back(core::json::object({{"entity", b}, {"path", "guid.value"}, {"value", a}}));
                sets.push_back(core::json::object({{"entity", a}, {"path", "guid.value"}, {"value", b}}));
            }
            if (!renameFirst) {
                sets.push_back(rename);
            }

            // Refuse the last write after all the others ran. Rollback must preserve the scene and undo depth.
            core::json::document refused = sets;
            refused.push_back(core::json::object({{"entity", a}, {"path", "guid.value"}, {"value", finalRight}}));
            CHECK(editor.fail(
              "component.set_many",
              core::json::object({{"sets", refused}})
            ) == protocol_error_code::INVALID_ARGS);
            CHECK(history.cursor() == depth);
            CHECK(history.size() == depth);
            check_state(a, b, spare, "Left");
            CHECK(editor_test::capture_snapshot(editor) == before);

            const core::json::document result = editor.ok("component.set_many", core::json::object({{"sets", sets}}));
            CHECK(result.root()["applied"].as_u64() == sets.root().size());
            CHECK(history.cursor() == depth + 1);
            check_state(finalLeft, finalRight, unused, "Edited");
            const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
            (void) editor.ok("history.undo");
            CHECK(history.cursor() == depth);
            check_state(a, b, spare, "Left");
            CHECK(editor_test::capture_snapshot(editor) == before);
            (void) editor.ok("history.redo");
            CHECK(history.cursor() == depth + 1);
            check_state(finalLeft, finalRight, unused, "Edited");
            CHECK(editor_test::capture_snapshot(editor) == after);
        };
        SUBCASE("rename then change the guid") {
            exercise(true, false);
        }
        SUBCASE("change the guid then rename by the original guid") {
            exercise(false, false);
        }
        SUBCASE("rename then swap the guids through a spare") {
            exercise(true, true);
        }
        SUBCASE("swap the guids through a spare then rename by the original guid") {
            exercise(false, true);
        }
    }

    TEST_CASE("component.set - a bare type name replaces the whole component") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Whole");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        const core::json::document whole = core::json::object({
          {"size", core::json::array({7.0f, 8.0f})},
          {"layer", 3},
        });
        (void) editor.ok("component.set", core::json::object({{"entity", guid}, {"path", "sprite"}, {"value", whole}}));
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite"}})
        );
        CHECK(got.root()["value"]["size"][0].as_f32() == doctest::Approx(7.0f));
        CHECK(got.root()["value"]["layer"].as_i64() == 3);
        CHECK(got.root()["kind"].as_string() == "STRUCT");
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "sprite"}, {"value", 1}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("component.set / get - a type name written in full is accepted as the path") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Qualified");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        const core::json::document set = editor.ok(
          "component.set",
          core::json::object({
            {"entity", guid},
            {"path", "conjure.renderer.sprite.size"},
            {"value", core::json::array({3.0f, 4.0f})},
          })
        );
        CHECK(set.root()["path"].as_string() == "conjure.renderer.sprite.size");
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite.size"}})
        );
        CHECK(got.root()["value"][0].as_f64() == doctest::Approx(3.0));
        const core::json::document whole = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "conjure.renderer.sprite"}})
        );
        CHECK(whole.root()["value"]["size"][1].as_f64() == doctest::Approx(4.0));
        CHECK(editor.fail(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "conjure.renderer.nothing.size"}})
        ) == protocol_error_code::TYPE_NOT_FOUND);
        (void) editor.ok("history.undo");
        const core::json::document restored = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite.size"}})
        );
        CHECK(restored.root()["value"][0].as_f64() == doctest::Approx(1.0));
    }

    TEST_CASE("component.set - a missing path is PATH_NOT_FOUND and a type mismatch INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Paths");
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "transform.wibble"}, {"value", 1}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "transform.position.x"}, {"value", "one"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "no_such_type.x"}, {"value", 1}})
        ) == protocol_error_code::TYPE_NOT_FOUND);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "transform..x"}, {"value", 1}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", "Nobody"}, {"path", "transform.position.x"}, {"value", 1}})
        ) == protocol_error_code::ENTITY_NOT_FOUND);
    }

    TEST_CASE("regression - an entity reference written through the protocol must be a guid string or null") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        // The archive encoding {"external": "index:generation"} carries raw ecs ids and is refused (D5).
        CHECK(editor.fail(
          "component.set",
          core::json::object({
            {"entity", child},
            {"path", "parent.value"},
            {"value", core::json::object({{"external", "0:1"}})},
          })
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", child}, {"path", "parent.value"}, {"value", 7}})
        ) == protocol_error_code::INVALID_ARGS);
        const std::string unknown = core::uuid::generate().to_string();
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", child}, {"path", "parent.value"}, {"value", unknown}})
        ) == protocol_error_code::ENTITY_NOT_FOUND);
        // The parent link still names the parent by guid when read back.
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", child}, {"path", "parent.value"}})
        );
        CHECK(got.root()["value"].as_string() == parent);
    }

    TEST_CASE("component.add - adding twice and removing the transform are INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Dup");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        CHECK(editor.fail(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "camera"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "no_such_type"}})
        ) == protocol_error_code::TYPE_NOT_FOUND);
        CHECK(editor.fail(
          "component.remove",
          core::json::object({{"entity", guid}, {"type", "transform"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.remove",
          core::json::object({{"entity", guid}, {"type", "sprite"}})
        ) == protocol_error_code::COMPONENT_NOT_FOUND);
    }

    TEST_CASE("component.list - names the editable components of an entity") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Listed");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        const core::json::document list = editor.ok("component.list", core::json::object({{"entity", guid}}));
        bool sprite = false;
        bool transform = false;
        for (const core::json::value name : list.root()["types"]) {
            sprite = sprite || name.as_string() == "conjure.renderer.sprite";
            transform = transform || name.as_string() == "conjure.scene.local_transform";
        }
        CHECK(sprite);
        CHECK(transform);
        CHECK(list.root()["count"].as_u64() == list.root()["types"].size());
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("component.set - the script component's fields are reachable by path") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        (void) editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Game.Mover"},
            {"fields", core::json::object({{"speed", 1.5f}})},
          })
        );
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}})
        );
        CHECK(got.root()["value"].as_f32() == doctest::Approx(1.5f));
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}, {"value", 9.0f}})
        );
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}})
        ).root()["value"].as_f32() == doctest::Approx(9.0f));
        (void) editor.ok("history.undo");
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "script.scripts[0].fields.speed"}})
        ).root()["value"].as_f32() == doctest::Approx(1.5f));
        (void) editor.ok("history.undo");
        CHECK(editor.fail(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "script"}})
        ) == protocol_error_code::COMPONENT_NOT_FOUND);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("component.set / add - entityRefs write the packed id of the entity carrying the guid on every run") {
        editor_test::headless_editor editor = {};
        const std::string anchor = editor.create_entity("Anchor");
        const std::string holder = editor.create_entity("Holder");
        const std::string field = "script.scripts[0].fields.target";
        (void) editor.ok(
          "script.attach",
          core::json::object({{"entity", holder}, {"className", "Game.Follower"}, {"fields", core::json::object({
            {"target", 0},
          })}})
        );
        const auto packed_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        const auto target_of = [&editor, &holder, &field]() {
            return editor.ok("component.get", core::json::object({{"entity", holder}, {"path", field}})).root()["value"]
              .as_u64();
        };
        const auto refs = [](std::string_view pointer, std::string_view guid) {
            return core::json::array({core::json::object({{"pointer", pointer}, {"guid", guid}})});
        };

        // The value's own number is replaced; the pointer is relative to the value ("" is the value itself).
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", holder}, {"path", field}, {"value", 12345}, {"entityRefs", refs("", anchor)}})
        );
        const u64 first = packed_of(anchor);
        CHECK(target_of() == first);
        // Destroyed and brought back by undo, the anchor is another entity id; the redo of the set names that one.
        (void) editor.ok("entity.destroy", core::json::object({{"entity", anchor}}));
        (void) editor.ok("history.undo");
        REQUIRE(packed_of(anchor) != first);
        CHECK(target_of() == first);
        (void) editor.ok("history.undo");
        CHECK(target_of() == 0);
        (void) editor.ok("history.redo");
        CHECK(target_of() == packed_of(anchor));

        // component.add resolves them as well, and its redo again.
        const core::json::document script =
          editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
        const core::json::document whole = core::json::document::from_value(script.root()["value"]);
        (void) editor.ok("component.remove", core::json::object({{"entity", holder}, {"type", "script"}}));
        (void) editor.ok("component.add", core::json::object({
          {"entity", holder},
          {"type", "script"},
          {"value", whole},
          {"entityRefs", refs("/scripts/0/fields/target", anchor)},
        }));
        CHECK(target_of() == packed_of(anchor));
        const u64 added = packed_of(anchor);
        (void) editor.ok("entity.destroy", core::json::object({{"entity", anchor}}));
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(editor.fail("component.get", core::json::object({{"entity", holder}, {"path", "script"}})) ==
          protocol_error_code::COMPONENT_NOT_FOUND);
        (void) editor.ok("history.redo");
        REQUIRE(packed_of(anchor) != added);
        CHECK(target_of() == packed_of(anchor));

        // A null guid writes the null entity.
        core::json::document none = core::json::array({core::json::object({{"pointer", ""}, {"guid", nullptr}})});
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", holder}, {"path", field}, {"value", 1}, {"entityRefs", none}})
        );
        CHECK(target_of() == ecs::NULL_ENTITY.to_u64());

        // Refused before anything is written.
        const auto refused = [&](core::json::document entityRefs) {
            return editor.fail(
              "component.set",
              core::json::object({{"entity", holder}, {"path", "script"}, {"value", whole}, {"entityRefs", entityRefs}})
            );
        };
        CHECK(refused(refs("/scripts/0/fields/nope", anchor)) == protocol_error_code::INVALID_ARGS);
        CHECK(refused(refs("/scripts/0/fields/target", "not-a-guid")) == protocol_error_code::INVALID_ARGS);
        CHECK(refused(refs("/scripts/0/fields/target", core::uuid(5, 6).to_string())) ==
          protocol_error_code::ENTITY_NOT_FOUND);
        CHECK(refused(core::json::array({core::json::object({{"pointer", ""}})})) == protocol_error_code::INVALID_ARGS);
        CHECK(target_of() == ecs::NULL_ENTITY.to_u64());
    }
#endif

    TEST_CASE("component.set - entity references travel as guid strings") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "camera.cameraData.projection"}})
        );
        CHECK(got.root()["value"].as_string() == "PERSPECTIVE");
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "camera.cameraData.projection"}, {"value", "ORTHOGRAPHIC"}})
        );
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "camera.cameraData.projection"}})
        ).root()["value"].as_string() == "ORTHOGRAPHIC");
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "camera.cameraData.projection"}, {"value", "SIDEWAYS"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F524 component.set prefers a full registered type name whose first segment is an alias") {
        editor_test::headless_editor editor = {};
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        ecs::dynamic_component_desc desc = {};
        desc.name = core::string_id::intern("transform.rig");
        desc.fields = RIG_FIELDS;
        desc.size = sizeof(f32);
        desc.alignment = alignof(f32);
        CONJURE_REQUIRE_OK(components->register_dynamic(desc));
        const std::string guid = editor.create_entity("Rigged");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "transform.rig"}}));
        // "transform" alone is the alias of the local transform, which has no "rig" field.
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "transform.rig.weight"}, {"value", 2}})
        );
        const core::json::document got = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "transform.rig.weight"}})
        );
        CHECK(got.root()["value"].as_f32() == doctest::Approx(2.0f));
        CHECK(got.root()["type"].as_string() == "transform.rig");
        // The short paths of the transform still resolve through the alias.
        const core::json::document position = core::json::array({1.0f, 2.0f, 3.0f});
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "transform.position"}, {"value", position}})
        );
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "transform.rig.weight"}})
        ).root()["value"].as_f32() == doctest::Approx(0.0f));
    }

    TEST_CASE("regression - F524 component.remove accepts the registered type name the inspector sends") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        const core::json::document size = core::json::array({2.0f, 2.0f});
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "conjure.renderer.sprite.size"}, {"value", size}})
        );
        (void) editor.ok(
          "component.remove",
          core::json::object({{"entity", guid}, {"type", "conjure.renderer.sprite"}})
        );
        CHECK(editor.fail(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "sprite"}})
        ) == protocol_error_code::COMPONENT_NOT_FOUND);
    }

    TEST_CASE("regression - F648 component.set on the name component refuses '/' and the empty name") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Named");
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "name.value"}, {"value", "a/b"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "name"}, {"value", core::json::object({{"value", ""}})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.set_many",
          core::json::object({{"sets", core::json::array({core::json::object({
            {"entity", guid},
            {"path", "name.value"},
            {"value", "x/y"},
          })})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Named");
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "name.value"}, {"value", "Fine"}})
        );
        CHECK(editor.ok("entity.get", core::json::object({{"entity", guid}})).root()["name"].as_string() == "Fine");
    }

    TEST_CASE("regression - component.set and component.remove on scene-managed components") {
        // Code sweep F087: component.set, component.add and component.remove wrote the guid, the parent link and the
        // prefab markers raw, behind the scene's guid index and hierarchy, and added or removed the disabled tag
        // without the inactive tag of the descendants. They now refuse the hierarchy, a write of a prefab marker and
        // the removal of the guid, naming the command that makes the change, and route the guid, the name and the
        // disabled tag through the scene.
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        const std::string grandchild = editor.create_entity("Grandchild", child);
        const std::string loose = editor.create_entity("Loose");
        const scene::scene &scene = editor.scene();
        const auto entity_of = [&scene](const std::string &guid) {
            return scene.find_guid(core::uuid::parse(guid).value());
        };
        const ecs::entity parentEntity = entity_of(parent);
        const ecs::entity childEntity = entity_of(child);
        const ecs::entity grandchildEntity = entity_of(grandchild);
        const ecs::entity looseEntity = entity_of(loose);
        const usize entries = editor.context().undo().entries().size();
        const auto refused = [&editor](std::string_view command, core::json::document args, std::string_view named) {
            const protocol_response response = editor.send(command, std::move(args));
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK_MESSAGE(response.errorMessage.find(named) != std::string::npos, response.errorMessage);
        };

        // The parent link and the children cache: entity.set_parent moves an entity.
        refused(
          "component.set",
          core::json::object({{"entity", child}, {"path", "parent.value"}, {"value", loose}}),
          "entity.set_parent"
        );
        refused(
          "component.set",
          core::json::object({{"entity", child}, {"path", "parent.siblingIndex"}, {"value", 3}}),
          "entity.set_parent"
        );
        refused("component.remove", core::json::object({{"entity", child}, {"type", "parent"}}), "entity.set_parent");
        refused(
          "component.add",
          core::json::object({
            {"entity", loose},
            {"type", "parent"},
            {"value", core::json::object({{"value", parent}})},
          }),
          "entity.set_parent"
        );
        refused(
          "component.set",
          core::json::object({
            {"entity", parent},
            {"path", "conjure.scene.children"},
            {"value", core::json::document::object()},
          }),
          "entity.set_parent"
        );
        CHECK(scene.tree().parent_of(childEntity) == parentEntity);
        CHECK(scene.tree().parent_of(grandchildEntity) == childEntity);
        CHECK(scene.tree().parent_of(looseEntity).is_null());

        // The guid cannot be removed, nor take one another entity carries.
        refused("component.remove", core::json::object({{"entity", child}, {"type", "guid"}}), "cannot be removed");
        refused(
          "component.set",
          core::json::object({{"entity", child}, {"path", "guid.value"}, {"value", parent}}),
          "already belongs"
        );
        CHECK(entity_of(child) == childEntity);
        CHECK(entity_of(parent) == parentEntity);
        CHECK(editor.context().undo().entries().size() == entries);
        const core::result<void> valid = scene.validate();
        CHECK_MESSAGE(valid.has_value(), (valid.has_value() ? std::string() : valid.get_error().message()));

        // A new guid goes through the scene's index: the entity is found under it and no longer under the old one,
        // and undo gives the old one back.
        const std::string other = core::uuid::generate().to_string();
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", child}, {"path", "guid.value"}, {"value", other}})
        );
        CHECK(entity_of(other) == childEntity);
        CHECK(entity_of(child).is_null());
        (void) editor.ok("history.undo");
        CHECK(entity_of(child) == childEntity);
        CHECK(entity_of(other).is_null());
        const core::result<void> reindexed = scene.validate();
        CHECK_MESSAGE(
          reindexed.has_value(),
          (reindexed.has_value() ? std::string() : reindexed.get_error().message())
        );

        // The name goes through the scene; entity.get reads it back as any rename.
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", child}, {"path", "name.value"}, {"value", "Renamed"}})
        );
        CHECK(scene.name_of(childEntity) == core::string_id::intern("Renamed"));

        // The disabled tag: adding it disables the entity and makes its descendants inactive, removing it undoes both,
        // and each is one undo entry.
        (void) editor.ok("component.add", core::json::object({{"entity", child}, {"type", "disabled"}}));
        CHECK_FALSE(scene.is_enabled(childEntity));
        CHECK_FALSE(scene.is_active(grandchildEntity));
        CHECK(scene.world().has_raw(grandchildEntity, scene.ids().inactive));
        (void) editor.ok("component.remove", core::json::object({{"entity", child}, {"type", "disabled"}}));
        CHECK(scene.is_enabled(childEntity));
        CHECK(scene.is_active(grandchildEntity));
        CHECK_FALSE(scene.world().has_raw(grandchildEntity, scene.ids().inactive));
        (void) editor.ok("history.undo");
        CHECK_FALSE(scene.is_enabled(childEntity));
        CHECK(scene.world().has_raw(grandchildEntity, scene.ids().inactive));
        (void) editor.ok("history.undo");
        CHECK(scene.is_enabled(childEntity));
        CHECK_FALSE(scene.world().has_raw(grandchildEntity, scene.ids().inactive));
        const core::result<void> stillValid = scene.validate();
        CHECK_MESSAGE(
          stillValid.has_value(),
          (stillValid.has_value() ? std::string() : stillValid.get_error().message())
        );
    }

    TEST_CASE("regression - F087 component.set refuses the prefab markers, add, remove and prefab.unpack undo") {
        // The markers link an instance to its asset; prefab.apply, prefab.revert and prefab.unpack change them, so
        // component.set refuses them. component.add and component.remove of a marker stay open, each the undo of
        // the other: undoing prefab.unpack puts the markers back through component.add, and the undo of an add is
        // a remove. The scene keeps no index of the markers that either would leave stale.
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        const std::string leaf = editor.create_entity("Leaf", root);
        const std::string plain = editor.create_entity("Plain");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        const scene::scene &scene = editor.scene();
        const ecs::entity rootEntity = scene.find_guid(core::uuid::parse(root).value());
        const ecs::entity leafEntity = scene.find_guid(core::uuid::parse(leaf).value());
        const ecs::entity plainEntity = scene.find_guid(core::uuid::parse(plain).value());
        REQUIRE(scene.world().has_raw(rootEntity, scene.ids().prefabInstance));
        REQUIRE(scene.world().has_raw(leafEntity, scene.ids().prefabLink));
        const core::json::document link =
          editor.ok("component.get", core::json::object({{"entity", leaf}, {"path", "prefab_link"}}));

        const protocol_response set = editor.send(
          "component.set",
          core::json::object({
            {"entity", leaf},
            {"path", "prefab_link.assetGuid"},
            {"value", core::uuid::generate().to_string()},
          })
        );
        CHECK(set.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(set.errorMessage.find("prefab.unpack") != std::string::npos);
        CHECK(scene.world().has_raw(rootEntity, scene.ids().prefabInstance));
        CHECK(
          editor.ok("component.get", core::json::object({{"entity", leaf}, {"path", "prefab_link"}})).root() ==
          link.root()
        );

        const std::array<std::pair<std::string_view, ecs::component_id>, 2> markers = {{
          {"prefab_instance", scene.ids().prefabInstance},
          {"prefab_link", scene.ids().prefabLink},
        }};
        for (const auto &[type, id] : markers) {
            CAPTURE(type);
            // Removed by hand, the marker comes back with its value on undo.
            const std::string &target = type == "prefab_instance" ? root : leaf;
            const ecs::entity targetEntity = type == "prefab_instance" ? rootEntity : leafEntity;
            const core::json::document before =
              editor.ok("component.get", core::json::object({{"entity", target}, {"path", std::string(type)}}));
            (void) editor.ok("component.remove", core::json::object({{"entity", target}, {"type", type}}));
            CHECK_FALSE(scene.world().has_raw(targetEntity, id));
            (void) editor.ok("history.undo");
            REQUIRE(scene.world().has_raw(targetEntity, id));
            CHECK(
              editor.ok("component.get", core::json::object({{"entity", target}, {"path", std::string(type)}}))
                .root() == before.root()
            );
            // Added by hand to an entity of no prefab, the marker goes again on undo.
            (void) editor.ok("component.add", core::json::object({{"entity", plain}, {"type", type}}));
            CHECK(scene.world().has_raw(plainEntity, id));
            (void) editor.ok("history.undo");
            CHECK_FALSE(scene.world().has_raw(plainEntity, id));
        }

        (void) editor.ok("prefab.unpack", core::json::object({{"entity", root}}));
        CHECK_FALSE(scene.world().has_raw(rootEntity, scene.ids().prefabInstance));
        CHECK_FALSE(scene.world().has_raw(leafEntity, scene.ids().prefabLink));
        (void) editor.ok("history.undo");
        CHECK(scene.world().has_raw(rootEntity, scene.ids().prefabInstance));
        CHECK(scene.world().has_raw(leafEntity, scene.ids().prefabLink));
        const core::result<void> valid = scene.validate();
        CHECK_MESSAGE(valid.has_value(), (valid.has_value() ? std::string() : valid.get_error().message()));
    }

    TEST_CASE("regression - F087 an added guid is indexed, generated or given, on an entity created raw") {
        // add_component's own guid route: without a value the scene generates and indexes one (ensure_guid), with
        // one it indexes that (set_guid). A raw add would leave the first null and the second unindexed.
        editor_test::headless_editor editor = {};
        scene::scene &scene = editor.scene();
        const core::json::document empty = core::json::document::object();

        const core::result<ecs::entity> generated = scene.world().create_entity();
        REQUIRE(generated.has_value());
        CONJURE_REQUIRE_OK(access::add_component(scene, generated.value(), scene.ids().guid, empty.root()));
        const std::optional<core::uuid> made = scene.guid_of(generated.value());
        REQUIRE(made.has_value());
        CHECK(scene.find_guid(*made) == generated.value());

        const core::result<ecs::entity> given = scene.world().create_entity();
        REQUIRE(given.has_value());
        const core::uuid chosen = core::uuid::generate();
        const core::json::document value = core::json::object({{"value", chosen.to_string()}});
        CONJURE_REQUIRE_OK(access::add_component(scene, given.value(), scene.ids().guid, value.root()));
        CHECK(scene.guid_of(given.value()) == chosen);
        CHECK(scene.find_guid(chosen) == given.value());

        // A guid another entity carries is refused, and the entity is left without one.
        const core::result<ecs::entity> taken = scene.world().create_entity();
        REQUIRE(taken.has_value());
        const core::result<void> duplicate =
          access::add_component(scene, taken.value(), scene.ids().guid, value.root());
        CHECK_FALSE(duplicate.has_value());
        CHECK_FALSE(scene.guid_of(taken.value()).has_value());
        CHECK(scene.find_guid(chosen) == given.value());
    }

    TEST_CASE("regression - F087 an added name goes through scene::set_name, which lists a raw entity as a root") {
        // add_component's name route: set_name adopts a raw entity at once (code sweep F042), where a raw write
        // would leave it outside the root list until the frame's pass. The pass then leaves it where it is.
        editor_test::headless_editor editor = {};
        scene::scene &scene = editor.scene();
        const core::result<ecs::entity> raw = scene.world().create_entity();
        REQUIRE(raw.has_value());
        const core::json::document value = core::json::object({{"value", "RawNamed"}});
        CONJURE_REQUIRE_OK(access::add_component(scene, raw.value(), scene.ids().name, value.root()));
        CHECK(scene.name_of(raw.value()) == core::string_id("RawNamed"));
        REQUIRE_FALSE(scene.roots().empty());
        const usize position = scene.roots().size() - 1;
        CHECK(scene.roots()[position].entity == raw.value());
        scene.apply_hierarchy_changes();
        REQUIRE(scene.roots().size() == position + 1);
        CHECK(scene.roots()[position].entity == raw.value());
        CHECK(scene.validate().has_value());
    }

    TEST_CASE("regression - N4 component.set, component.add and entity.create refuse a layer index of 32 or more") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Layered");
        const std::optional<core::uuid> parsedGuid = core::uuid::parse(guid);
        REQUIRE(parsedGuid.has_value());
        const auto layerIndex = [&editor](const std::string &entity) {
            return editor.ok(
              "component.get",
              core::json::object({{"entity", entity}, {"path", "layer.index"}})
            ).root()["value"].as_i64();
        };
        (void) editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "layer"}, {"value", core::json::object({{"index", 5}})}})
        );
        CHECK(layerIndex(guid) == 5);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "layer.index"}, {"value", 32}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "layer"}, {"value", core::json::object({{"index", 200}})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(layerIndex(guid) == 5);
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", guid}, {"path", "layer.index"}, {"value", 31}})
        );
        CHECK(layerIndex(guid) == 31);
        CHECK(editor.scene().layer_of(editor.scene().find_guid(*parsedGuid)) == 31);
        // Every capture accepts what the write path let through.
        (void) editor.ok("scene.save");
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");

        const std::string other = editor.create_entity("Other");
        CHECK(editor.fail(
          "component.add",
          core::json::object({{"entity", other}, {"type", "layer"}, {"value", core::json::object({{"index", 40}})}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "component.get",
          core::json::object({{"entity", other}, {"path", "layer"}})
        ) == protocol_error_code::COMPONENT_NOT_FOUND);
        CHECK(editor.fail(
          "entity.create",
          core::json::object({
            {"name", "Refused"},
            {"components", core::json::object({{"layer", core::json::object({{"index", 99}})}})},
          })
        ) == protocol_error_code::INVALID_ARGS);
    }
}
