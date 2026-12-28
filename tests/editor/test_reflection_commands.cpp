#include "conjure/testing/doctest.h"

#include "conjure/testing/test_environment.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/schema_validator.h"
#include "conjure/engine/engine_version.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>

// reflection.* and editor.schema (docs/design/04_editor.md D15): the agent's self-description, and the dump of the
// catalogue into docs/generated/editor_protocol.json that this test keeps in sync.

#ifndef CONJURE_EDITOR_PROTOCOL_DOCUMENT
    #define CONJURE_EDITOR_PROTOCOL_DOCUMENT ""
#endif

using namespace conjure;
using namespace conjure::editor;

TEST_SUITE("editor/reflection_commands") {

    TEST_CASE("reflection.components - every editable component is listed with its fields") {
        editor_test::headless_editor editor = {};
        const core::json::document result = editor.ok("reflection.components");
        REQUIRE(result.root()["components"].size() > 0);
        CHECK(result.root()["count"].as_u64() == result.root()["components"].size());
        bool sprite = false;
        bool transform = false;
        for (const core::json::value component : result.root()["components"]) {
            CHECK(component["name"].is_string());
            CHECK(component["module"].is_string());
            CHECK(component["fields"].is_array());
            CHECK(component["aliases"].is_array());
            CHECK(component["editable"].as_bool());
            if (component["name"].as_string() == "conjure.renderer.sprite") {
                sprite = true;
                bool size = false;
                for (const core::json::value field : component["fields"]) {
                    if (field["name"].as_string() == "size") {
                        size = true;
                        CHECK(field["type"].as_string() == "VEC2");
                        CHECK(field.contains("default"));
                        CHECK(field["attributes"].is_object());
                    }
                }
                CHECK(size);
                CHECK(component["aliases"].size() >= 1);
            }
            if (component["name"].as_string() == "conjure.scene.local_transform") {
                transform = true;
            }
        }
        CHECK(sprite);
        CHECK(transform);
        const core::json::document noFields = editor.ok(
          "reflection.components",
          core::json::object({{"fields", false}})
        );
        CHECK_FALSE(noFields.root()["components"][0].contains("fields"));
        const core::json::document hidden = editor.ok(
          "reflection.components",
          core::json::object({{"includeHidden", true}})
        );
        CHECK(hidden.root()["count"].as_u64() >= result.root()["count"].as_u64());
    }

    TEST_CASE("reflection.components - Parent is discoverable by name but belongs to the hierarchy") {
        editor_test::headless_editor editor = {};
        constexpr std::string_view parent = "conjure.scene.parent";
        const auto visible = editor.ok("reflection.components");
        for (const auto component : visible.root()["components"]) {
            CHECK(component["name"].as_string() != parent);
        }
        const auto all = editor.ok("reflection.components", core::json::object({{"includeHidden", true}}));
        bool found = false;
        for (const auto component : all.root()["components"]) {
            if (component["name"].as_string() == parent) {
                found = true;
                REQUIRE(component["editable"].is_bool());
                CHECK_FALSE(component["editable"].as_bool());
            }
        }
        CHECK(found);
        const auto detail = editor.ok("reflection.type", core::json::object({{"name", parent}}));
        CHECK(detail.root()["name"].as_string() == parent);
        REQUIRE(detail.root()["editable"].is_bool());
        CHECK_FALSE(detail.root()["editable"].as_bool());
    }

    TEST_CASE("reflection.type - resolves components by alias, structs and enumerations") {
        editor_test::headless_editor editor = {};
        const core::json::document camera = editor.ok("reflection.type", core::json::object({{"name", "camera"}}));
        CHECK(camera.root()["name"].as_string() == "conjure.renderer.camera");
        CHECK(camera.root()["type"]["fields"].size() > 0);
        bool projection = false;
        for (const core::json::value field : camera.root()["type"]["fields"]) {
            if (field["name"].as_string() == "cameraData") {
                for (const core::json::value sub : field["fields"]) {
                    if (sub["name"].as_string() == "projection") {
                        projection = true;
                        CHECK(sub["type"].as_string() == "ENUM");
                        CHECK(sub["enum"]["values"].size() == 2);
                    }
                }
            }
        }
        CHECK(projection);
        const core::json::document enumeration = editor.ok(
          "reflection.type",
          core::json::object({{"name", "conjure.renderer.projection_type"}})
        );
        CHECK(enumeration.root()["enum"]["values"].size() == 2);
        const core::json::document structure = editor.ok(
          "reflection.type",
          core::json::object({{"name", "conjure.renderer.camera_data"}})
        );
        CHECK(structure.root()["type"]["fields"].size() >= 5);
        CHECK(editor.fail(
          "reflection.type",
          core::json::object({{"name", "no.such.type"}})
        ) == protocol_error_code::TYPE_NOT_FOUND);
    }

    TEST_CASE("reflection.type - a field that takes an asset names the asset's type") {
        editor_test::headless_editor editor = {};
        const auto asset_types = [&](std::string_view component) {
            const core::json::document type = editor.ok("reflection.type", core::json::object({{"name", component}}));
            std::map<std::string, std::string> found = {};
            for (const core::json::value field : type.root()["type"]["fields"]) {
                if (field.contains("assetType")) {
                    found[std::string(field["name"].as_string())] = std::string(field["assetType"].as_string());
                }
            }
            return found;
        };
        const std::map<std::string, std::string> renderer = {
          {"mesh", "conjure.renderer.mesh"},
          {"materials", "conjure.renderer.material"},
        };
        CHECK(asset_types("conjure.renderer.mesh_renderer") == renderer);
        const std::map<std::string, std::string> prefab = {{"prefab", "conjure.scene.prefab"}};
        CHECK(asset_types("conjure.scene.prefab_instance") == prefab);
        const std::map<std::string, std::string> collider = {{"mesh", "conjure.physics.collision_mesh"}};
        CHECK(asset_types("conjure.physics.mesh_collider") == collider);
        CHECK(asset_types("conjure.scene.local_transform").empty());
    }

    TEST_CASE("reflection.type - a field stored in radians names its unit, a plain number has none") {
        editor_test::headless_editor editor = {};
        const core::json::document camera = editor.ok(
          "reflection.type",
          core::json::object({{"name", "conjure.renderer.camera_data"}})
        );
        bool fov = false;
        for (const core::json::value field : camera.root()["type"]["fields"]) {
            CAPTURE(field["name"].as_string());
            const core::json::value attributes = field["attributes"];
            if (field["name"].as_string() == "verticalFovRadians") {
                fov = true;
                CHECK(attributes["unit"].as_string() == "radians");
                // The limits stay in the stored unit.
                CHECK(attributes["max"].as_f64() == doctest::Approx(3.1));
            } else {
                CHECK_FALSE(attributes.contains("unit"));
            }
        }
        CHECK(fov);
        const core::json::document light = editor.ok(
          "reflection.type",
          core::json::object({{"name", "conjure.renderer.light"}})
        );
        usize cones = 0;
        for (const core::json::value field : light.root()["type"]["fields"]) {
            if (field["name"].as_string() != "lightData") {
                continue;
            }
            for (const core::json::value sub : field["fields"]) {
                const std::string_view name = sub["name"].as_string();
                CAPTURE(name);
                if (name == "innerConeRadians" || name == "outerConeRadians") {
                    ++cones;
                    CHECK(sub["attributes"]["unit"].as_string() == "radians");
                } else {
                    CHECK_FALSE(sub["attributes"].contains("unit"));
                }
            }
        }
        CHECK(cones == 2);
        // reflection.components carries the same attributes.
        const core::json::document components = editor.ok("reflection.components");
        bool environment = false;
        for (const core::json::value component : components.root()["components"]) {
            if (component["name"].as_string() != "conjure.renderer.environment") {
                continue;
            }
            for (const core::json::value field : component["fields"]) {
                if (field["name"].as_string() == "rotationRadians") {
                    environment = true;
                    CHECK(field["attributes"]["unit"].as_string() == "radians");
                }
            }
        }
        CHECK(environment);
    }

    TEST_CASE("reflection.asset_types - lists the registered types and the importers seen in the project") {
        editor_test::headless_editor editor = {};
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "t.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "t.png"}}));
        const core::json::document result = editor.ok("reflection.asset_types");
        REQUIRE(result.root()["types"].size() > 0);
        bool texture = false;
        for (const core::json::value type : result.root()["types"]) {
            CHECK(type["name"].is_string());
            CHECK(type["extensions"].is_array());
            CHECK(type["importOptionsSchema"]["type"].as_string() == "object");
            if (type["name"].as_string() == "conjure.renderer.texture") {
                texture = true;
                CHECK(type["importers"].size() == 1);
                CHECK(type["extensions"][0].as_string() == ".png");
            }
        }
        CHECK(texture);
        CHECK(result.root()["importers"].size() >= 1);
    }

    TEST_CASE("editor.schema - three loopback responses match the published result schemas") {
        const std::filesystem::path path(CONJURE_EDITOR_PROTOCOL_DOCUMENT);
        REQUIRE_FALSE(path.empty());
        const auto published = core::json::document::parse(editor_test::read_text_file(path));
        CONJURE_REQUIRE_OK(published);
        REQUIRE(published.value().root()["commands"].is_array());
        const auto check = [&](
          std::string_view name,
          const core::json::document &response,
          const core::json::document &invalid
        ) {
            CAPTURE(name);
            usize matches = 0;
            for (const core::json::value command : published.value().root()["commands"]) {
                if (command["name"].as_string() != name) {
                    continue;
                }
                ++matches;
                REQUIRE(command["result"].is_object());
                const auto description = core::json::document::from_value(command["result"]);
                const auto schema = compiled_schema::compile(description.to_string());
                CONJURE_REQUIRE_OK(schema);
                CONJURE_CHECK_OK(schema.value().validate(response.root(), "result"));
                CONJURE_CHECK_ERROR(
                  schema.value().validate(invalid.root(), "result"), protocol_error_code::INVALID_ARGS
                );
            }
            CHECK(matches == 1);
        };

        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Subject");
        editor_test::loopback_session session(editor);
        const auto query = session.ok("scene.query");
        check("scene.query", query, core::json::object({{"rows", false}, {"total", 1}}));
        REQUIRE(query.root()["rows"].size() == 1);
        CHECK(query.root()["rows"][0]["guid"].as_string() == guid);

        // The entity schema allows any properties on an object. Also check which entity answered.
        const auto entity = session.ok("entity.get", core::json::object({{"entity", guid}}));
        check("entity.get", entity, core::json::document::array());
        CHECK(entity.root()["guid"].as_string() == guid);
        CHECK(entity.root()["components"].is_object());

        const auto types = session.ok("reflection.components");
        check("reflection.components", types, core::json::object({
          {"components", core::json::document::array()}, {"count", "many"},
        }));
        REQUIRE(types.root()["components"].size() > 0);
        CHECK(types.root()["count"].as_u64() == types.root()["components"].size());
    }

    TEST_CASE("editor.schema - every command has a schema and the dump matches docs/generated/editor_protocol.json") {
        editor_test::headless_editor editor = {};
        const core::json::document schema = editor.ok("editor.schema");
        CHECK(schema.root()["protocolVersion"].as_i64() == PROTOCOL_VERSION);
        CHECK(schema.root()["commands"].size() == builtin_command_count());
        for (const core::json::value command : schema.root()["commands"]) {
            CHECK_MESSAGE(command["args"]["type"].as_string() == "object", command["name"].as_string());
            CHECK_MESSAGE(!command["summary"].as_string().empty(), command["name"].as_string());
            CHECK(command["flags"].is_array());
        }
        CHECK(schema.root()["events"].size() == 18);
        CHECK(schema.root()["errorCodes"].size() == all_error_codes().size());
        const core::json::document one = editor.ok("editor.schema", core::json::object({{"command", "entity.create"}}));
        CHECK(one.root()["name"].as_string() == "entity.create");
        CHECK(editor.fail(
          "editor.schema",
          core::json::object({{"command", "entity.nope"}})
        ) == protocol_error_code::UNKNOWN_COMMAND);

        const std::filesystem::path document = std::filesystem::path(CONJURE_EDITOR_PROTOCOL_DOCUMENT);
        REQUIRE_FALSE(document.empty());
        const std::string text = schema.to_string(true) + "\n";
        if (testing::environment().updateGoldens || !std::filesystem::exists(document)) {
            std::error_code ignored = {};
            std::filesystem::create_directories(document.parent_path(), ignored);
            std::ofstream output(document, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << text;
            MESSAGE("wrote " << document.generic_string());
        }
        const std::string committed = editor_test::read_text_file(document);
        const core::result<core::json::document> parsed = core::json::document::parse(committed);
        CONJURE_REQUIRE_OK(parsed);
        CHECK_MESSAGE(
          parsed.value() == schema,
          "docs/generated/editor_protocol.json is stale: rerun conjure_editor_tests with --conjure-update-golden"
        );
        CHECK(parsed.value().root()["schemaHash"].as_string() == schema.root()["schemaHash"].as_string());
    }

    TEST_CASE("session.hello - reports the protocol version, engine version and schema hash") {
        editor_test::headless_editor editor = {};
        const core::json::document hello = editor.ok("session.hello", core::json::object({{"clientName", "test"}}));
        CHECK(hello.root()["protocolVersion"].as_i64() == PROTOCOL_VERSION);
        // The version a release names, with its pre-release label (ticket #101).
        CHECK(hello.root()["engineVersion"].as_string() == engine::engine_release_version_string());
        CHECK(hello.root()["schemaHash"].as_string() == editor.ok("editor.schema").root()["schemaHash"].as_string());
        CHECK(hello.root()["clientId"].as_u64() == editor.client_id());
        CHECK(hello.root()["headless"].as_bool());
        // The headless editor's client is in process (like an --exec file): --ai-token gates only the transports,
        // so a wrong or missing token does not fail its hello (F477).
        CONJURE_REQUIRE_OK(editor.application().server().set_token("secret"));
        (void) editor.ok("session.hello", core::json::object({{"token", "wrong"}}));
        (void) editor.ok("session.hello");
        (void) editor.ok("session.hello", core::json::object({{"token", "secret"}}));
        const core::json::document pong = editor.ok("session.ping");
        CHECK(pong.root().contains("frame"));
        const core::json::document subscribed = editor.ok(
          "session.subscribe",
          core::json::object({{"events", core::json::array({"play.state"})}, {"minLogLevel", "warn"}})
        );
        CHECK(subscribed.root()["subscribed"].size() == 1);
        CHECK(editor.fail(
          "session.subscribe",
          core::json::object({{"events", core::json::array({"nope"})}})
        ) == protocol_error_code::INVALID_ARGS);
    }
}
