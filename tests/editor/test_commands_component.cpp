#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/schema_validator.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/assets/asset_manager.h"
    #include "gltf_test_builder.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// component.* (docs/design/04_editor.md 3.5, R40): values move through JSON only.

using namespace conjure;
using namespace conjure::editor;

namespace command_test {
    struct socket {
        math::transform pose = {};
    };
}

CONJURE_REFLECT_STRUCT(command_test::socket, "test.socket", CONJURE_FIELD(pose));
CONJURE_COMPONENT(command_test::socket, "test.socket");

namespace {
    core::result<void> read_socket(void *component, const core::json::value &in) {
        auto &socket = *static_cast<command_test::socket *>(component);
        socket.pose.position.x = in["extra"].as_f32(socket.pose.position.x);
        return core::result<void>::success();
    }

    // A dynamic component whose registered name starts with the "transform" alias. Namespace-scope ids are
    // constant-initialised and never interned; intern() keeps the field name visible.
    const std::array<ecs::dynamic_field_desc, 1> RIG_FIELDS = {
        ecs::dynamic_field_desc{core::string_id::intern("weight"), core::reflect::type_id_of<f32>(), 0},
    };

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    constexpr std::string_view HEALTH_BEFORE =
      R"({"name":"points","type":"i32","offset":0},{"name":"speed","type":"f32","offset":4})";
    constexpr std::string_view HEALTH_ADDED =
      R"({"name":"armour","type":"i32","offset":0},{"name":"points","type":"i32","offset":4},)"
      R"({"name":"speed","type":"f32","offset":8})";
    constexpr std::string_view HEALTH_REMOVED =
      R"({"name":"armour","type":"i32","offset":0},{"name":"points","type":"i32","offset":4})";

    /// <summary>
    /// The [EcsComponent] struct Game.Health as a load of the game's assembly reports it.
    /// </summary>
    void register_struct(editor_test::headless_editor &editor, std::string_view fields, u32 size) {
        const std::string name = "Game.Health";
        const std::string schema = "{\"fields\":[" + std::string(fields) + "]}";
        conjure_managed_component_desc desc = {};
        desc.name_hash = core::string_id(name).hash();
        desc.full_name = name.c_str();
        desc.name_length = static_cast<int32_t>(name.size());
        desc.size = size;
        desc.alignment = 4;
        desc.schema_json = schema.c_str();
        desc.schema_length = static_cast<int32_t>(schema.size());
        REQUIRE(editor.context().scripting()->native_api().component_register_managed(&desc) != 0);
    }

    [[nodiscard]] core::json::document health_of(editor_test::headless_editor &editor, const std::string &guid) {
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const ecs::component_id id = editor.context().components().find(core::string_id("Game.Health"));
        core::result<core::json::document> read = access::read_component(editor.scene(), entity, id);
        CONJURE_REQUIRE_OK(read);
        return std::move(read).value();
    }
#endif
}

TEST_SUITE("editor/commands_component") {

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("component.set - a sound path points to the uuid returned by both asset commands") {
        editor_test::headless_editor editor = {};
        const auto made = editor.ok("entity.create", core::json::object({{"kind", "sound"}}));
        const auto guid = made.root()["guid"];
        const auto steps = editor.context().undo().size();
        const auto reply = editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", "audio_source.clip"}, {"value", "assets://bell.wav"}
        }));
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage == "clip: asset reference is not a uuid. It takes the asset's uuid, not its path. "
          "asset.info and asset.import return it.");
        CHECK(editor.context().undo().size() == steps);
        const auto clip = editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "audio_source.clip"}})
        );
        CHECK(clip.root()["value"].is_null());
    }

    TEST_CASE("component.set_many - only an invalid uuid string gets the asset command hint") {
        editor_test::headless_editor editor = {};
        const auto made = editor.ok("entity.create", core::json::object({{"kind", "sound"}}));
        const auto steps = editor.context().undo().size();
        const auto set = [&](const auto &value) {
            const auto entry = core::json::object({
              {"entity", made.root()["guid"]}, {"path", "audio_source.clip"}, {"value", value}
            });
            return editor.send("component.set_many", core::json::object({{"sets", core::json::array({entry})}}));
        };
        const auto path = set("assets://bell.wav");
        CHECK_FALSE(path.ok);
        CHECK(path.errorCode == protocol_error_code::INVALID_ARGS);
        // The entry comes first, by its place and its object, and then the advice.
        const auto where = std::format("args.sets[0], 'Sound' ({}): ", made.root()["guid"].as_string());
        CHECK(path.errorMessage == where + "clip: asset reference is not a uuid. It takes the asset's uuid, not its "
          "path. asset.info and asset.import return it.");
        const auto number = set(1);
        CHECK_FALSE(number.ok);
        CHECK(number.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(number.errorMessage == where + "clip: asset reference must be a uuid string or null");
        CHECK(editor.context().undo().size() == steps);
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("component writes - the same uuid guidance reaches initial and indexed asset fields") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Rack");
        const auto check = [](const protocol_response &reply, std::string_view field) {
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage == std::string(field) +
              " asset reference is not a uuid. It takes the asset's uuid, not its path. "
              "asset.info and asset.import return it.");
        };
        const auto model = core::json::object({{"mesh", "assets://rack.gltf#mesh/0"}});
        check(editor.send("entity.create", core::json::object({
          {"components", core::json::object({{"mesh_renderer", model}})}
        })), "mesh:");
        CHECK(editor.scene().world().entity_count() == 1);
        check(editor.send("component.add", core::json::object({
          {"entity", guid}, {"type", "mesh_renderer"}, {"value", model}
        })), "mesh:");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "mesh_renderer"}}));
        const auto steps = editor.context().undo().size();
        const auto entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const auto id = editor.context().components().find(core::string_id("conjure.renderer.mesh_renderer"));
        const auto checked = access::check_component(editor.scene(), entity, id, model.root());
        REQUIRE_FALSE(checked.has_value());
        CHECK(checked.get_error().message() == "mesh: asset reference is not a uuid. "
          "It takes the asset's uuid, not its path. asset.info and asset.import return it.");
        check(editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", "mesh_renderer.materials[1]"}, {"value", "assets://brass.material.json"}
        })), "materials[1]:");
        CHECK(editor.context().undo().size() == steps);
    }
#endif

    TEST_CASE("component.set - a module reader owns extra fields while reflection rejects them") {
        editor_test::headless_editor editor = {};
        auto desc = ecs::describe_component<command_test::socket>();
        SUBCASE("custom reader") {
            desc.serializer.readJson = &read_socket;
        }
        SUBCASE("reflection alone") {
            REQUIRE(desc.serializer.readJson == nullptr);
        }
        auto &components = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().components);
        const auto id = components.register_described(desc);
        CONJURE_REQUIRE_OK(id);
        REQUIRE(components.info(id.value()).reflection != desc.reflection);
        const auto guid = editor.create_entity("Socket");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "test.socket"}}));
        const auto args = core::json::object({{"entity", guid}, {"path", "test.socket"}});
        auto write = args;
        write.set("value", core::json::object({{"extra", 7}}));
        const auto result = editor.send("component.set", write);
        if (desc.serializer.readJson != nullptr) {
            CHECK(result.ok);
        } else {
            CHECK(result.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(result.errorMessage.find("args.value.extra") != std::string::npos);
        }
        const auto got = editor.ok("component.get", args);
        const auto position = got.root()["value"]["pose"]["position"];
        REQUIRE(position.is_array());
        CHECK(position[0].as_f32() == (desc.serializer.readJson != nullptr ? 7.0f : 0.0f));
    }

    TEST_CASE("component.set - a described transform checks every member before applying an edit") {
        editor_test::headless_editor editor = {};
        auto &components = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().components);
        CONJURE_REQUIRE_OK(components.register_described(ecs::describe_component<command_test::socket>()));
        const auto guid = editor.create_entity("Socket");
        const auto offset = core::json::array({2, 3, 4});
        const auto pose = core::json::object({
          {"position", offset}, {"rotation", core::json::array({0, 0, 0, 1})}, {"scale", core::json::array({1, 1, 1})},
        });
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "test.socket"}, {"value", core::json::object({{"pose", pose}})},
        }));
        const auto before = editor.context().undo().revision();
        const auto bad = core::json::object({{"positon", offset}, {"scale", offset}});
        const auto field = core::json::object({{"entity", guid}, {"path", "test.socket.pose"}, {"value", bad}});
        const auto reply = editor.send("component.set", field);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("args.value.positon") != std::string::npos);
        const auto whole = editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", "test.socket"}, {"value", core::json::object({{"pose", bad}})},
        }));
        CHECK(whole.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(whole.errorMessage.find("args.value.pose.positon") != std::string::npos);
        const auto vector = editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", "test.socket.pose.position"}, {"value", core::json::object({{"x", 1}})},
        }));
        REQUIRE_FALSE(vector.ok);
        CHECK(vector.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(vector.errorMessage.find("unknown field") == std::string::npos);
        CHECK(vector.errorMessage.find("array") != std::string::npos);
        CHECK(editor.context().undo().revision() == before);
        const auto args = core::json::object({{"entity", guid}, {"path", "test.socket.pose"}});
        const auto got = editor.ok("component.get", args);
        CHECK(got.root()["value"]["scale"][0].as_f32() == 1.0f);
        CHECK(got.root()["value"]["position"][0].as_f32() == 2.0f);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("component.set - retired slope units name the radians field without converting a command") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Climber");
        const auto degrees = core::json::object({{"maxSlopeAngleDegrees", 30}});
        const auto check = [](const auto &reply) {
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorMessage.find("maxSlopeAngleDegrees") != std::string::npos);
            CHECK(reply.errorMessage.find("maxSlopeAngleRadians") != std::string::npos);
            CHECK(reply.errorMessage.find("radians") != std::string::npos);
        };
        const auto target = core::json::object({{"entity", guid}, {"type", "character_controller"}});
        auto add = target;
        add.set("value", degrees);
        check(editor.send("component.add", add));
        (void) editor.ok("component.add", target);
        const auto before = editor.context().undo().revision();
        const auto whole = core::json::object({{"entity", guid}, {"path", "character_controller"}, {"value", degrees}});
        check(editor.send("component.set", whole));
        check(editor.send("component.set_many", core::json::object({{"sets", core::json::array({whole})}})));
        check(editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", "character_controller.maxSlopeAngleDegrees"}, {"value", 30},
        })));
        CHECK(editor.context().undo().revision() == before);
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "character_controller.maxSlopeAngleRadians"}, {"value", 0.5f},
        }));
    }

    TEST_CASE("joint - the partner inside a copied door set remaps through Duplicate and prefab placement") {
        editor_test::headless_editor editor = {};
        const auto frame = editor.create_entity("Frame");
        const auto door = editor.create_entity("Door", frame);
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"other", frame}})},
        }));
        const auto check = [&](std::string_view parent) {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", parent}}));
            REQUIRE(info.root()["children"].size() == 1);
            const auto child = info.root()["children"][0].as_string();
            const auto args = core::json::object({{"entity", child}, {"path", "joint"}});
            const auto result = editor.ok("component.get", args);
            CHECK(result.root()["value"]["other"].as_string() == parent);
            CHECK_FALSE(result.root()["value"]["toWorld"].as_bool(true));
        };
        const auto copy = editor.ok("entity.duplicate", core::json::object({{"entity", frame}}));
        const auto twin = copy.root()["guids"][0].as_string();
        REQUIRE(twin != frame);
        check(twin);
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", frame}, {"path", "door"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab.root()["uuid"]}}));
        const auto newFrame = placed.root()["guids"][0].as_string();
        REQUIRE(newFrame != frame);
        check(newFrame);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/hinges"}}));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/hinges.scene.json"}}));
        check(frame);
        check(twin);
        check(newFrame);
    }

    TEST_CASE("joint - Duplicate retains a frame but a prefab needs its own frame") {
        editor_test::headless_editor editor = {};
        const auto frame = editor.create_entity("Frame");
        const auto door = editor.create_entity("Door");
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"other", frame}})},
        }));
        const auto check = [&](std::string_view entity, std::string_view expected) {
            const auto args = core::json::object({{"entity", entity}, {"path", "joint"}});
            const auto result = editor.ok("component.get", args);
            const auto value = result.root()["value"];
            CHECK_FALSE(value["toWorld"].as_bool(true));
            CHECK(value["other"].as_string() == expected);
            CHECK(value["other"].is_null() == expected.empty());
        };
        check(door, frame);
        const auto copy = editor.ok("entity.duplicate", core::json::object({{"entity", door}}));
        check(copy.root()["guids"][0].as_string(), frame);
        const auto prefab = editor.ok("prefab.create", core::json::object({{"entity", door}, {"path", "leaf"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab.root()["uuid"]}}));
        check(placed.root()["guids"][0].as_string(), "");
        check(door, frame);
    }

    TEST_CASE("component.set - a one-way prefab override survives save and Play until reverted") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Platform");
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "box_collider"}, {"value", core::json::object({{"oneWay", "UP"}})}
        }));
        const auto saved = editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "deck"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", saved.root()["uuid"]}}));
        const std::string copy(placed.root()["guids"][0].as_string());
        const auto target = core::json::object({{"entity", copy}, {"path", "box_collider.oneWay"}});
        const auto read = [&]() {
            return std::string(editor.ok("component.get", target).root()["value"].as_string());
        };
        const auto set = [&](std::string_view side) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", copy}, {"path", "box_collider.oneWay"}, {"value", side}
            }));
        };
        REQUIRE(read() == "UP");
        set("RIGHT");
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/decks"}}));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/decks.scene.json"}}));
        CHECK(read() == "RIGHT");
        (void) editor.ok("play.start");
        set("BACK");
        CHECK(read() == "BACK");
        (void) editor.ok("play.stop");
        CHECK(read() == "RIGHT");
        (void) editor.ok("prefab.revert", core::json::object({{"entity", copy}}));
        CHECK(read() == "UP");
    }

    TEST_CASE("component.get - old scenes default to solid and unknown one-way numbers survive loading") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Platform");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "box_collider"}}));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/deck"}}));
        const auto directory = editor.project_directory() / "assets/scenes";
        auto text = editor_test::read_text_file(directory / "deck.scene.json");
        const auto key = text.find(R"("oneWay")");
        REQUIRE(key != std::string::npos);
        const auto value = text.find(R"("OFF")", key);
        REQUIRE(value != std::string::npos);
        const auto comma = text.rfind(',', key);
        REQUIRE(comma != std::string::npos);
        const auto target = core::json::object({{"entity", guid}, {"path", "box_collider.oneWay"}});
        auto old = text;
        old.erase(comma, value + 5 - comma);
        editor_test::write_file_with_folders(directory / "old.scene.json", old);
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/old"}}));
        CHECK(editor.ok("component.get", target).root()["value"].as_string() == "OFF");
        text.replace(value, 5, "77");
        editor_test::write_file_with_folders(directory / "unknown.scene.json", text);
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/unknown"}}));
        CHECK(editor.ok("component.get", target).root()["value"].as_i64() == 77);
    }

    TEST_CASE("component.set - a collider keeps each one-way face across two Undos and Redos") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Platform");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "box_collider"}}));
        const auto read = [&]() {
            const auto field = editor.ok("component.get", core::json::object({
              {"entity", guid}, {"path", "box_collider.oneWay"}
            }));
            return std::string(field.root()["value"].as_string());
        };
        REQUIRE(read() == "OFF");
        for (const auto side : {"UP", "RIGHT"}) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "box_collider.oneWay"}, {"value", side}
            }));
            CHECK(read() == side);
        }
        const auto invalid = core::json::object({
          {"entity", guid}, {"path", "box_collider.oneWay"}, {"value", 7}
        });
        CHECK(editor.fail("component.set", invalid) == protocol_error_code::INVALID_ARGS);
        CHECK(read() == "RIGHT");
        (void) editor.ok("history.undo");
        CHECK(read() == "UP");
        (void) editor.ok("history.undo");
        CHECK(read() == "OFF");
        (void) editor.ok("history.redo");
        CHECK(read() == "UP");
        (void) editor.ok("history.redo");
        CHECK(read() == "RIGHT");
    }

    TEST_CASE("component.set - the joint's Other field and world intent travel together through Undo") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        const auto frame = editor.create_entity("Frame");
        const auto get = core::json::object({{"entity", door}, {"path", "joint"}});
        const auto check = [&](bool world, bool linked) {
            const auto result = editor.ok("component.get", get);
            const auto joint = result.root()["value"];
            CHECK(joint["toWorld"].as_bool(!world) == world);
            CHECK(joint["other"].is_null() == !linked);
            if (linked) {
                CHECK(joint["other"].as_string() == frame);
            }
        };
        const auto set = core::json::object({{"entity", door}, {"path", "joint.other"}, {"value", frame}});
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"toWorld", false}})},
        }));
        check(false, false);
        SUBCASE("single") {
            (void) editor.ok("component.set", set);
        }
        SUBCASE("batch") {
            (void) editor.ok("component.set_many", core::json::object({{"sets", core::json::array({set})}}));
        }
        check(false, true);
        (void) editor.ok("history.undo");
        check(false, false);
        (void) editor.ok("history.redo");
        check(false, true);
        const auto bad = core::json::object({{"entity", door}, {"path", "joint.toWorld"}, {"value", true}});
        CHECK(editor.fail("component.set", bad) == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("component.set", core::json::object({
          {"entity", door}, {"path", "joint.other"}, {"value", nullptr},
        }));
        check(true, false);
        (void) editor.ok("history.undo");
        check(false, true);
    }

    TEST_CASE("component.set - joint refusals explain the rule that the edit broke") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        const auto frame = editor.create_entity("Frame");
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"other", frame}})},
        }));
        const auto refuse = [&](std::string_view path, const auto &value, std::string_view rule) {
            const auto result = editor.send("component.set", core::json::object({
              {"entity", door}, {"path", path}, {"value", value},
            }));
            REQUIRE(result.errorCode == protocol_error_code::INVALID_ARGS);
            CAPTURE(result.errorMessage);
            CHECK(result.errorMessage.find(rule) != std::string::npos);
        };
        refuse("joint.toWorld", true, "Other");
        refuse("joint.minimumLength", 3.0, "Minimum Length");
        refuse("joint.spring", true, "Spring");
        refuse("joint.axis", core::json::array({0, 0, 0}), "Axis");
        refuse("joint.minimumAngle", 0.25, "Minimum Angle");
        refuse("joint.frequency", 0.0, "Frequency");
    }

    TEST_CASE("component.set_many - each joint validates the final combination once") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        const auto frame = editor.create_entity("Frame");
        (void) editor.ok("component.add", core::json::object({
          {"entity", door}, {"type", "joint"}, {"value", core::json::object({{"other", frame}})},
        }));
        (void) editor.ok("component.add", core::json::object({{"entity", frame}, {"type", "joint"}}));
        const auto edit = [](std::string_view entity, std::string_view path, const auto &value) {
            return core::json::object({{"entity", entity}, {"path", path}, {"value", value}});
        };
        const auto read = [&](std::string_view entity) {
            const auto result = editor.ok("component.get", core::json::object({{"entity", entity}, {"path", "joint"}}));
            return core::json::document::from_value(result.root()["value"]);
        };
        const auto minimum = edit(door, "joint.minimumLength", 3.0);
        const auto maximum = edit(door, "joint.maximumLength", 3.0);
        const auto world = edit(door, "joint.toWorld", true);
        const auto clear = edit(door, "joint.other", nullptr);
        const auto sets = [](const auto &values) {
            return core::json::object({{"sets", values}});
        };
        const auto before = editor.world_hash();
        const auto depth = editor.context().undo().cursor();
        SUBCASE("interleaved rods and springs") {
            const auto result = editor.ok("component.set_many", sets(core::json::array({
              minimum, edit(frame, "joint.spring", true), maximum, edit(frame, "joint.minimumLength", 1.0),
            })));
            CHECK(result.root()["applied"].as_u64() == 4);
            CHECK(read(door).root()["minimumLength"].as_f32() == 3.0f);
            CHECK(read(door).root()["maximumLength"].as_f32() == 3.0f);
            CHECK(read(frame).root()["spring"].as_bool());
            CHECK(read(frame).root()["minimumLength"].as_f32() == 1.0f);
        }
        SUBCASE("world intent before clearing a partner") {
            (void) editor.ok("component.set_many", sets(core::json::array({world, clear})));
            CHECK(read(door).root()["toWorld"].as_bool());
            CHECK(read(door).root()["other"].is_null());
        }
        SUBCASE("an explicit Missing beats the default intent of a clear") {
            (void) editor.ok("component.set_many", sets(core::json::array({
              edit(door, "joint.toWorld", false), clear,
            })));
            CHECK_FALSE(read(door).root()["toWorld"].as_bool());
            CHECK(read(door).root()["other"].is_null());
        }
        SUBCASE("a whole patch and a coordinate keep each other's changes") {
            (void) editor.ok("component.set_many", sets(core::json::array({
              edit(door, "joint.anchor.x", 2.0),
              edit(door, "joint", core::json::object({{"minimumLength", 3.0}})),
              maximum, edit(door, "joint.anchor.z", 5.0),
            })));
            const auto after = read(door);
            CHECK(after.root()["anchor"][0].as_f32() == 2.0f);
            CHECK(after.root()["anchor"][2].as_f32() == 5.0f);
        }
        SUBCASE("a bad final combination rolls back and a later edit cannot mask a type error") {
            const auto reply = editor.send("component.set_many", sets(core::json::array({
              edit(frame, "joint.frequency", 4.0), edit(door, "joint.minimumLength", "bad"), maximum,
            })));
            REQUIRE_FALSE(reply.ok);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(reply.errorMessage.find("args.sets[1]") != std::string::npos);
            CHECK(reply.errorMessage.find("Door") != std::string::npos);
            CHECK(reply.errorMessage.find(door) != std::string::npos);
            CHECK(editor.world_hash() == before);
            CHECK(editor.context().undo().cursor() == depth);
            for (const auto &bad : {
              core::json::array({edit(frame, "joint.frequency", 4.0), minimum, edit(door, "joint.maximumLength", 2.0)}),
              core::json::array({edit(door, "joint.minimumLength", "bad"), minimum, maximum}),
            }) {
                CHECK(editor.fail("component.set_many", sets(bad)) == protocol_error_code::INVALID_ARGS);
                CHECK(editor.world_hash() == before);
                CHECK(editor.context().undo().cursor() == depth);
            }
            return;
        }
        const auto changed = editor.world_hash();
        CHECK(changed != before);
        CHECK(editor.context().undo().cursor() == depth + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.world_hash() == before);
        (void) editor.ok("history.redo");
        CHECK(editor.world_hash() == changed);
    }

    TEST_CASE("component.set - joints reject bad axes and stops without undoing a good edit") {
        editor_test::headless_editor editor = {};
        const auto door = editor.create_entity("Door");
        (void) editor.ok("component.add", core::json::object({{"entity", door}, {"type", "joint"}}));
        const auto edit = [&](std::string_view path, const core::json::document &value) {
            return core::json::object({{"entity", door}, {"path", path}, {"value", value}});
        };
        (void) editor.ok("component.set", edit("joint.anchor", core::json::array({-0.5, 0, 0})));
        const auto changed = editor.world_hash();
        const auto revision = editor.context().undo().revision();
        CHECK(editor.fail("component.set", edit("joint.axis", core::json::array({0, 0, 0}))) ==
          protocol_error_code::INVALID_ARGS);
        for (const auto *path : {"joint.minimumAngle", "joint.maximumAngle", "joint.frequency", "joint.maxForce"}) {
            const auto bad = core::json::object({{"entity", door}, {"path", path}, {"value", -10.0}});
            CHECK(editor.fail("component.set", bad) == protocol_error_code::INVALID_ARGS);
        }
        CHECK(editor.context().undo().revision() == revision);
        CHECK(editor.world_hash() == changed);
        (void) editor.ok("history.undo");
        CHECK(editor.world_hash() != changed);
        (void) editor.ok("history.redo");
        CHECK(editor.world_hash() == changed);
    }
#endif

    TEST_CASE("regression - F591 component writes keep non-finite coordinates through replies and history") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Moving");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const auto read = [&]() {
            return editor.scene().local_transform_of(entity).value();
        };
        const auto pose = core::json::object({{"position", core::json::array({"inf", nullptr, "-inf"})}});
        const auto edit = core::json::object({{"entity", guid}, {"path", "transform"}, {"value", pose}});
        SUBCASE("the reply and the redo store the ECS spellings") {
            const auto result = editor.ok("component.set", edit);
            const auto position = result.root()["value"]["position"];
            CHECK(position[0].as_string() == "inf");
            CHECK(position[1].is_null());
            CHECK(position[2].as_string() == "-inf");
        }
        SUBCASE("a later coordinate edit in the batch preserves the other fields") {
            const auto scale = core::json::object({
              {"entity", guid}, {"path", "transform.scale.y"}, {"value", 3},
            });
            (void) editor.ok("component.set_many", core::json::object({{"sets", core::json::array({edit, scale})}}));
            CHECK(read().scale.y == 3.0f);
        }
        const auto written = read();
        CHECK(written.position.x == std::numeric_limits<f32>::infinity());
        CHECK(std::isnan(written.position.y));
        CHECK(written.position.z == -std::numeric_limits<f32>::infinity());
        (void) editor.ok("history.undo");
        CHECK(read().position == math::vec3(0.0f));
        (void) editor.ok("history.redo");
        CHECK(read().position.x == written.position.x);
        CHECK(std::isnan(read().position.y));
        CHECK(read().position.z == written.position.z);
        CHECK(read().scale == written.scale);
    }

    TEST_CASE("regression - F591 a legacy NaN rotation survives unrelated edits and undo of a repair") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform old = {};
        old.rotation.x = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, old));
        const auto read = [&]() {
            return editor.scene().local_transform_of(entity).value();
        };
        const auto carried = core::json::array({nullptr, 0, 0, 1});
        SUBCASE("the Inspector carries the old value with a changed position") {
            const auto value = core::json::object({
              {"position", core::json::array({1, 2, 3})}, {"rotation", carried},
            });
            const auto result = editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "transform"}, {"value", value},
            }));
            CHECK(result.root()["rotation"][0].is_null());
            const auto &command = CONJURE_REQUIRE_NOT_NULL(editor.context().registry().find("component.set"));
            const auto schema = compiled_schema::compile(command.resultSchema);
            CONJURE_REQUIRE_OK(schema);
            CONJURE_CHECK_OK(schema.value().validate(result.root()));
            CHECK(std::isnan(read().rotation.x));
            CHECK(read().position.y == 2.0f);
        }
        SUBCASE("a rotation edit captures the complete prior value") {
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "transform.rotation.x"}, {"value", 0},
            }));
            CHECK(read().rotation == scene::local_transform{}.rotation);
        }
        const auto edited = read();
        (void) editor.ok("history.undo");
        CHECK(std::isnan(read().rotation.x));
        CHECK(read().position == old.position);
        (void) editor.ok("history.redo");
        CHECK(std::isnan(read().rotation.x) == std::isnan(edited.rotation.x));
        CHECK(read().position == edited.position);
        const auto rejected = editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", "transform.rotation"}, {"value", carried},
        }));
        CHECK(rejected.errorCode == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F591 entity commands can inspect and restore a non-finite local pose") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string guid = editor.create_entity("Body");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform old = {};
        old.position.x = std::numeric_limits<f32>::infinity();
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, old));
        const auto target = core::json::object({{"entity", guid}});
        const auto read = [&]() {
            return editor.scene().local_transform_of(entity).value();
        };
        // Reach every sibling SUBCASE so doctest can schedule it, even when this path has its own checks.
        bool checkUndoRedo = true;
        SUBCASE("world query and framing leave the camera usable") {
            const auto info = editor.ok("entity.get", target);
            CHECK(info.root()["world"]["position"][0].as_string() == "inf");
            const auto camera = editor.context().camera().to_json();
            (void) editor.ok("entity.bounds", target);
            (void) editor.ok("view.focus", target);
            CHECK(editor.context().camera().to_json() == camera);
            checkUndoRedo = false;
        }
        SUBCASE("repair then undo without widening the public input format") {
            const auto invalid = core::json::object({
              {"entity", guid}, {"position", core::json::array({"inf", 0, 0})},
            });
            CHECK(editor.fail("entity.set_transform", invalid) == protocol_error_code::INVALID_ARGS);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({1, 2, 3})},
            }));
            CHECK(read().position == math::vec3(1.0f, 2.0f, 3.0f));
        }
        SUBCASE("a partial edit with an infinite sibling can be redone") {
            const auto result = editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"rotation", core::json::array({0, 0, 1, 0})},
            }));
            CHECK(result.root()["local"]["position"][0].as_string() == "inf");
            CHECK(read().rotation.z == 1.0f);
        }
        SUBCASE("reparent and restore the previous local pose") {
            const auto invalid = core::json::object({
              {"entity", guid}, {"parent", parent}, {"localTransform", core::json::object({
                {"position", core::json::array({"inf", 0, 0})},
              })},
            });
            CHECK(editor.fail("entity.set_parent", invalid) == protocol_error_code::INVALID_ARGS);
            (void) editor.ok("entity.set_parent", core::json::object({
              {"entity", guid}, {"parent", parent}, {"keepWorld", false},
            }));
        }
        if (!checkUndoRedo) {
            return;
        }
        const auto edited = read();
        (void) editor.ok("history.undo");
        CHECK(read().position == old.position);
        CHECK(read().rotation == old.rotation);
        (void) editor.ok("history.redo");
        CHECK(read().position == edited.position);
        CHECK(read().rotation == edited.rotation);
    }

    TEST_CASE("regression - F591 command and gizmo coordinates use the reflected float spellings") {
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const auto point = editor::support::vec3_json(math::vec3(infinity, -infinity, nan));
        CHECK(point == core::json::array({"inf", "-inf", nullptr}));
        const auto rotation = editor::support::quat_json(math::quat(-infinity, 0.0f, nan, infinity));
        CHECK(rotation == core::json::array({0.0f, nullptr, "inf", "-inf"}));
    }

    TEST_CASE("regression - F591 component.set refuses unusable rotations before touching the scene") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        ecs::world &world = editor.scene().world();
        editor.context().set_scene_dirty(false);
        const u64 revision = editor.context().revision();
        const u64 history = editor.context().undo().revision();
        world.bump_version();
        const u64 since = world.version();
        world.bump_version();
        const core::json::document zero = core::json::array({0, 0, 0, 0});
        const core::json::document bad = core::json::object({
          {"entity", guid}, {"path", "transform.rotation"}, {"value", zero},
        });
        protocol_response reply = {};
        SUBCASE("a protocol request cannot claim to be history") {
            core::json::document forged = bad;
            forged.set("replaying", true);
            forged.set("restoring", true);
            const protocol_response refused = editor.send("component.set", forged);
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage.find("unknown member") != std::string::npos);
            // Without the forged members it reaches the rotation check itself.
            reply = editor.send("component.set", bad);
        }
        SUBCASE("a whole component") {
            const core::json::document value = core::json::object({{"rotation", zero}});
            reply = editor.send(
              "component.set",
              core::json::object({{"entity", guid}, {"path", "transform"}, {"value", value}})
            );
        }
        SUBCASE("a later bad edit does not stamp the earlier column") {
            const core::json::document sets = core::json::array({
              core::json::object({{"entity", guid}, {"path", "transform.position.x"}, {"value", 4}}),
              bad,
            });
            reply = editor.send("component.set_many", core::json::object({{"sets", sets}}));
        }
        SUBCASE("the transform command also names the rejected value") {
            reply = editor.send("entity.set_transform", core::json::object({{"entity", guid}, {"rotation", zero}}));
        }
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("rotation") != std::string::npos);
        CHECK(reply.errorMessage.find("0, 0, 0, 0") != std::string::npos);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().revision() == history);
        const ecs::world &seen = world;
        CHECK(*seen.get<scene::local_transform>(entity) == scene::local_transform{});
        CHECK(world.view<const scene::local_transform>().changed<scene::local_transform>(since).entity_count() == 0);
    }

    TEST_CASE("regression - F591 component.add checks rotations before attaching transform companions") {
        editor_test::headless_editor editor = {};
        scene::scene &scene = editor.scene();
        const core::result<ecs::entity> created = scene.world().create_entity();
        CONJURE_REQUIRE_OK(created);
        const ecs::entity entity = created.value();
        const core::result<core::uuid> guid = scene.ensure_guid(entity);
        CONJURE_REQUIRE_OK(guid);
        const ecs::component_mask before = scene.world().mask_of(entity);
        const auto add = [&](f32 w) {
            const core::json::document value = core::json::object({
              {"rotation", core::json::array({0, 0, 0, w})},
              {"scale", core::json::array({0, 0, 0})},
            });
            return editor.send(
              "component.add",
              core::json::object({{"entity", guid.value().to_string()}, {"type", "transform"}, {"value", value}})
            );
        };
        SUBCASE("a tiny rotation") {
            const protocol_response reply = add(1.0e-7f);
            CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(scene.world().mask_of(entity) == before);
        }
        SUBCASE("a huge rotation and zero scale") {
            const protocol_response reply = add(-1.0e30f);
            REQUIRE(reply.ok);
            CHECK(reply.result.root()["value"]["rotation"][3].as_f32() == -1.0f);
            CHECK(scene.local_transform_of(entity)->scale == math::vec3(0.0f));
        }
    }

    TEST_CASE("regression - F591 component.set records the stored rotation including the scalar edit's siblings") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform old = {};
        old.rotation = math::quat(2.0f, 0.0f, 0.0f, 0.0f);
        SUBCASE("off unit") {}
        SUBCASE("zero") {
            old.rotation.w = 0.0f;
        }
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, old));
        const auto read = [&]() {
            return editor.scene().local_transform_of(entity).value();
        };
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "transform.position.y"}, {"value", 8},
        }));
        CHECK(read().rotation == old.rotation);
        if (old.rotation.w == 0.0f) {
            const auto same = core::json::object({
              {"entity", guid}, {"path", "transform.rotation"}, {"value", core::json::array({0, 0, 0, 0})},
            });
            CHECK(editor.send("component.set", same).errorCode == protocol_error_code::INVALID_ARGS);
        }
        const core::json::document result = editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "transform.rotation.x"}, {"value", 3},
        }));
        const math::quat expected = *scene::storable_rotation(math::quat(old.rotation.w, 3.0f, 0.0f, 0.0f));
        CHECK(read().rotation == expected);
        CHECK(result.root()["value"].as_f32() == expected.x);
        CHECK(result.root()["rotation"][3].as_f32() == expected.w);
        const std::vector<const undo_entry *> entries = editor.context().undo().entries();
        REQUIRE_FALSE(entries.empty());
        const undo_entry &entry = *entries.back();
        REQUIRE(entry.redo.size() == 1);
        CHECK(entry.redo[0].args.root()["path"].as_string() == "transform.rotation");
        CHECK(entry.redo[0].args.root()["value"][0].as_f32() == expected.x);
        CHECK(entry.redo[0].args.root()["value"][3].as_f32() == expected.w);
        for (int cycle = 0; cycle < 2; ++cycle) {
            (void) editor.ok("history.undo");
            CHECK(read().rotation == old.rotation);
            CHECK(read().position.y == 8.0f);
            (void) editor.ok("history.undo");
            CHECK(read().rotation == old.rotation);
            CHECK(read().position.y == 0.0f);
            (void) editor.ok("history.redo");
            (void) editor.ok("history.redo");
            CHECK(read().rotation == expected);
        }
    }

    TEST_CASE("regression - F591 component.set_many normalises only the final rotation in each batch") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Batch");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const core::json::document sets = core::json::array({
          core::json::object({{"entity", guid}, {"path", "transform.rotation.w"}, {"value", 0}}),
          core::json::object({{"entity", guid}, {"path", "transform.rotation.x"}, {"value", 3}}),
          core::json::object({{"entity", guid}, {"path", "transform.rotation.y"}, {"value", 4}}),
        });
        const core::json::document result = editor.ok("component.set_many", core::json::object({{"sets", sets}}));
        CHECK(result.root()["applied"].as_i64() == 3);
        const math::quat expected = math::quat(0.0f, 0.6f, 0.8f, 0.0f);
        CHECK(result.root()["rotations"][0]["rotation"][0].as_f32() == expected.x);
        CHECK(result.root()["rotations"][0]["rotation"][1].as_f32() == expected.y);
        const auto entries = editor.context().undo().entries();
        REQUIRE_FALSE(entries.empty());
        REQUIRE(entries.back()->undo.size() == 1);
        const auto undo = entries.back()->undo[0].args.root()["sets"];
        REQUIRE(undo.size() == 1);
        CHECK(undo[0]["path"].as_string().ends_with(".rotation"));
        CHECK(editor.scene().local_transform_of(entity)->rotation == expected);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity)->rotation == scene::local_transform{}.rotation);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().local_transform_of(entity)->rotation == expected);
    }

    TEST_CASE("regression - F591 entity.set_transform keeps near unit bits and restores the previous pose") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform old = {};
        old.rotation.w = 0.0f;
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, old));
        f32 w = 1.0001f;
        f32 expected = w;
        SUBCASE("near unit") {}
        SUBCASE("a finite value whose square overflows float") {
            w = 1.0e30f;
            expected = 1.0f;
        }
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"rotation", core::json::array({0, 0, 0, w})},
        }));
        CHECK(editor.scene().local_transform_of(entity)->rotation.w == expected);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity)->rotation == old.rotation);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().local_transform_of(entity)->rotation.w == expected);
    }

    TEST_CASE("regression - F591 entity creation and overrides validate before adding the first transform") {
        editor_test::headless_editor editor = {};
        const std::string witness = editor.create_entity("Witness");
        ecs::world &world = editor.scene().world();
        const u32 count = world.entity_count();
        const u64 history = editor.context().undo().revision();
        editor.context().set_scene_dirty(false);
        world.bump_version();
        const u64 since = world.version();
        world.bump_version();
        const core::json::document bad = core::json::object({
          {"transform", core::json::object({{"rotation", core::json::array({0, 0, 0, 0})}})},
        });
        protocol_response response = {};
        SUBCASE("single") {
            response = editor.send("entity.create", core::json::object({{"components", bad}}));
        }
        SUBCASE("a late override") {
            response = editor.send("entity.create_many", core::json::object({
              {"count", 2}, {"overrides", core::json::array({core::json::document::object(), bad})},
            }));
        }
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(world.entity_count() == count);
        CHECK_FALSE(editor.scene().find_guid(*core::uuid::parse(witness)).is_null());
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().undo().revision() == history);
        CHECK(world.view<const scene::local_transform>().changed<scene::local_transform>(since).entity_count() == 0);
    }

    TEST_CASE("regression - F591 a whole Inspector edit preserves an untouched legacy rotation across undo") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform pose = {};
        pose.rotation.w = 2.0f;
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, pose));
        const auto edit = [&](f32 w) {
            const core::json::document value = core::json::object({
              {"position", core::json::array({1, 2, 3})}, {"rotation", core::json::array({0, 0, 0, w})},
            });
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", "transform"}, {"value", value},
            }));
        };
        edit(2.0f);
        CHECK(editor.scene().local_transform_of(entity)->rotation == pose.rotation);
        CHECK(editor.scene().local_transform_of(entity)->position == math::vec3(1.0f, 2.0f, 3.0f));
        edit(-4.0f);
        CHECK(editor.scene().local_transform_of(entity)->rotation.w == -1.0f);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity)->rotation == pose.rotation);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().local_transform_of(entity)->rotation.w == -1.0f);
    }

    TEST_CASE("regression - F591 a partial transform does not disguise an explicit zero rotation in a batch") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform pose = {};
        pose.rotation.w = 0.0f;
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, pose));
        const auto edit = core::json::object({{"position", core::json::array({1, 2, 3})}});
        const auto sets = core::json::array({
          core::json::object({{"entity", guid}, {"path", "transform"}, {"value", edit}}),
          core::json::object({
            {"entity", guid}, {"path", "transform.rotation"}, {"value", core::json::array({0, 0, 0, 0})},
          }),
        });
        const auto result = editor.send("component.set_many", core::json::object({{"sets", sets}}));
        CHECK(result.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(editor.scene().local_transform_of(entity)->position == pose.position);
    }

    TEST_CASE("regression - F591 world edits preserve omitted local fields and convert only the supplied values") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform original = {};
        original.rotation = math::quat(2.0f, -0.0f, 0.0f, 0.0f);
        original.scale = math::vec3(-0.0f, 3.25f, -1.75f);
        bool nearUnit = false;
        SUBCASE("root position") {}
        SUBCASE("root near unit rotation") {
            nearUnit = true;
        }
        SUBCASE("position under a rotated and non-uniformly scaled parent") {
            const std::string parent = editor.create_entity("Parent");
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", parent},
              {"position", core::json::array({1, 2, 3})},
              {"rotation", core::json::array({0, 90, 0})},
              {"scale", core::json::array({2, 3, 5})},
            }));
            (void) editor.ok("entity.set_parent", core::json::object({
              {"entity", guid}, {"parent", parent}, {"keepWorld", false},
            }));
        }
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, original));
        auto args = core::json::object({{"entity", guid}, {"space", "world"}});
        if (nearUnit) {
            args.set("rotation", core::json::array({0, 0, 0, 1.0001f}));
        } else {
            args.set("position", core::json::array({13, 17, -9}));
        }
        (void) editor.ok("entity.set_transform", args);
        const auto check = [&]() {
            const math::transform after = editor.scene().local_transform_of(entity).value();
            CHECK(std::memcmp(&after.scale, &original.scale, sizeof(original.scale)) == 0);
            if (nearUnit) {
                CHECK(after.rotation.w == 1.0001f);
                CHECK(after.position == original.position);
            } else {
                CHECK(std::memcmp(&after.rotation, &original.rotation, sizeof(original.rotation)) == 0);
                const auto world = editor.scene().world_transform_of(entity);
                REQUIRE(world.has_value());
                CONJURE_CHECK_APPROX(world->position, math::vec3(13.0f, 17.0f, -9.0f));
            }
        };
        check();
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity)->rotation == original.rotation);
        (void) editor.ok("history.redo");
        check();
    }

    TEST_CASE("regression - F591 world positions undo each ancestor's rotation and scale in order") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string middle = editor.create_entity("Middle", root);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", root}, {"scale", core::json::array({2, 1, 1})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", middle}, {"rotation", core::json::array({0, 0, 90})},
        }));
        std::string parent = middle;
        math::vec3 expected(4.0f, 3.0f, 0.0f);
        SUBCASE("two ancestors with a rotation below a non-uniform scale") {}
        SUBCASE("three ancestors with a translated, rotated and reflected parent") {
            parent = editor.create_entity("Parent", middle);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", parent},
              {"position", core::json::array({1, -1, 2})},
              {"rotation", core::json::array({45, 0, 0})},
              {"scale", core::json::array({-2, 3, 1})},
            }));
        }
        SUBCASE("a collapsed axis leaves the other axes reachable") {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", root}, {"scale", core::json::array({0, 1, 1})},
            }));
            expected.x = 0.0f;
        }
        const std::string child = editor.create_entity("Child", parent);
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(child));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", child}, {"space", "world"}, {"position", core::json::array({4, 3, 0})},
        }));
        CONJURE_CHECK_APPROX(editor.scene().world_transform_of(entity).value().position, expected);
        (void) editor.ok("history.undo");
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(entity).value().position, math::vec3(0.0f));
        (void) editor.ok("history.redo");
        CONJURE_CHECK_APPROX(editor.scene().world_transform_of(entity).value().position, expected);
    }

    TEST_CASE("regression - F591 world edits include ancestors above a parent without a transform") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string middle = editor.create_entity("Middle", root);
        const std::string child = editor.create_entity("Child", middle);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", root},
          {"position", core::json::array({10, 0, 0})},
          {"rotation", core::json::array({0, 0, 90})},
          {"scale", core::json::array({2, -3, 1})},
        }));
        const ecs::entity parent = editor.scene().find_guid(*core::uuid::parse(middle));
        ecs::world &world = editor.scene().world();
        CONJURE_REQUIRE_OK(world.remove<scene::local_transform>(parent));
        CONJURE_REQUIRE_OK(world.remove<scene::world_transform>(parent));
        CONJURE_REQUIRE_OK(world.remove<scene::render_world_transform>(parent));
        CONJURE_REQUIRE_OK(world.remove<scene::transform_state>(parent));

        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(child));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", child}, {"space", "world"},
          {"position", core::json::array({0, 0, 0})},
          {"rotation", core::json::array({0, 0, 0, 1})},
          {"scale", core::json::array({1, 1, 1})},
        }));
        const auto result = editor.scene().world_transform_of(entity);
        REQUIRE(result.has_value());
        CONJURE_CHECK_APPROX(result->position, math::vec3(0.0f));
        CONJURE_CHECK_APPROX(result->rotation, math::quat(1.0f, 0.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(result->scale, math::vec3(1.0f));
    }

    TEST_CASE("regression - F591 reparent restores a legacy rotation after a corrected local pose") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string guid = editor.create_entity("Child");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        scene::local_transform pose = {};
        pose.rotation.w = 0.0f;
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity, pose));
        const auto local = core::json::object({{"rotation", core::json::array({0, 0, 0, -2})}});
        (void) editor.ok("entity.set_parent", core::json::object({
          {"entity", guid}, {"parent", parent}, {"keepWorld", false}, {"localTransform", local},
        }));
        CHECK(editor.scene().local_transform_of(entity)->rotation.w == -1.0f);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity)->rotation == pose.rotation);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().local_transform_of(entity)->rotation.w == -1.0f);
    }

    TEST_CASE("component.expect - use field precision, absolute tolerance, and the same paths as get") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Player");
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "transform.position.x"}, {"value", 0.1},
        }));
        const auto before = editor_test::capture_snapshot(editor);
        auto args = core::json::object({
          {"entity", guid}, {"path", "transform.position.x"}, {"expected", static_cast<f64>(0.1f)},
        });
        CHECK(editor.ok("component.expect", args).root()["value"].as_f32() == 0.1f);
        args.set("expected", 0.100001);
        const auto failed = editor.send("component.expect", args);
        REQUIRE_FALSE(failed.ok);
        CHECK(failed.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(failed.errorDetails.root()["actual"].as_f32() == 0.1f);
        CHECK(failed.errorDetails.root()["expected"].as_f64() == 0.100001);
        args.set("tolerance", 0.000002);
        (void) editor.ok("component.expect", args);
        args.set("tolerance", -1);
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("tolerance", 0);
        args.set("path", "transform.position");
        args.set("expected", core::json::array({static_cast<f64>(0.1f), 0, 0}));
        (void) editor.ok("component.expect", args);
        args.set("expected", core::json::array({0.1, 0, 0.125}));
        args.set("tolerance", 0.125);
        (void) editor.ok("component.expect", args);
        args.set("tolerance", 0.124);
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("expected", core::json::array({0.1, 0}));
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("path", "transform.position.x");
        args.set("expected", "0.1");
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("expected", 1.0e80);
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("path", "transform");
        auto transform = core::json::document::from_value(editor.ok(
          "component.get", core::json::object({{"entity", guid}, {"path", "transform"}})
        ).root()["value"]);
        REQUIRE(transform.set_pointer("/position/0", static_cast<f64>(0.1f)));
        args.set("expected", transform);
        args.set("tolerance", 0);
        (void) editor.ok("component.expect", args);
        args.set("path", "transform.bad");
        CHECK(editor.fail("component.expect", args) == protocol_error_code::PATH_NOT_FOUND);
        const auto after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(before == after, editor_test::describe_difference(before, after));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("component.add - fit omitted collider fields in mesh space once before recording history") {
        using testing::gltf_builder::gltf_test_builder;
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        gltf_test_builder builder = {};
        auto geometry = gltf_test_builder::cube(1.0f);
        for (auto &point : geometry.positions) {
            point = math::vec3(1.0f, 4.0f, 2.0f) * point + math::vec3(5.0f, 3.0f, -7.0f);
        }
        builder.add_node({.mesh = builder.add_mesh(geometry)});
        const auto source = builder.build_embedded();
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://chair.gltf", source));
        (void) editor.ok("asset.import", core::json::object({
          {"source", "chair.gltf"}, {"options", core::json::object({{"collision", "simplified"}})}
        }));
        const auto mesh = database.find_by_path("assets://chair.gltf#mesh/0");
        const auto shape = database.find_by_path("assets://chair.gltf#collision/0");
        REQUIRE(mesh.has_value());
        REQUIRE(shape.has_value());
        const auto loaded = manager.load_blocking(*mesh, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(loaded);
        const auto guid = editor.create_entity("Chair");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"scale", core::json::array({10, 5, 2})}
        }));
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "mesh_renderer"}, {"value", core::json::object({{"mesh", mesh->to_string()}})}
        }));
        (void) editor.ok("history.clear");
        const auto add = [&](std::string_view type, const core::json::document &value) {
            return editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}, {"value", value}}));
        };
        const auto empty = core::json::document::object();
        SUBCASE("box size and centre ignore local scale and Redo survives a source edit") {
            const auto box = editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", "box_collider"}, {"entityRefs", core::json::document::array()}
            }));
            const auto value = box.root()["value"];
            const auto size = value["halfExtents"];
            CHECK(size[0].as_f32() == 1.0f);
            CHECK(size[1].as_f32() == 4.0f);
            CHECK(size[2].as_f32() == 2.0f);
            CHECK(value["offset"][0].as_f32() == 5.0f);
            CHECK(value["offset"][1].as_f32() == 3.0f);
            CHECK(value["offset"][2].as_f32() == -7.0f);
            REQUIRE(context.undo().size() == 1);
            (void) editor.ok("history.undo");
            const auto entity = core::json::object({{"entity", guid}});
            const auto undone = editor.ok("entity.get", entity);
            CHECK_FALSE(undone.root()["components"].contains("conjure.physics.box_collider"));
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://chair.gltf", source + " "));
            (void) editor.ok("history.redo");
            const auto redone = editor.ok("entity.get", entity);
            CHECK(redone.root()["components"]["conjure.physics.box_collider"] == value);
        }
        SUBCASE("individual choices survive fitting") {
            const auto sphere = add("sphere_collider", core::json::object({{"offset", core::json::array({2, 0, 0})}}));
            CHECK(sphere.root()["value"]["offset"][0].as_f32() == 2.0f);
            CHECK(sphere.root()["value"]["radius"].as_f32() == 4.0f);
            const auto box = add("box_collider", core::json::object({{"halfExtents", core::json::array({2, 2, 2})}}));
            CHECK(box.root()["value"]["halfExtents"][1].as_f32() == 2.0f);
            CHECK(box.root()["value"]["offset"][1].as_f32() == 3.0f);
            const auto capsule = add("capsule_collider", empty);
            CHECK(capsule.root()["value"]["radius"].as_f32() == 2.0f);
            CHECK(capsule.root()["value"]["halfHeight"].as_f32() == 2.0f);
            CHECK(capsule.root()["value"]["offset"][2].as_f32() == -7.0f);
        }
        SUBCASE("both asset colliders start with the matching geometry") {
            for (const auto type : {"mesh_collider", "convex_collider"}) {
                const auto result = add(type, empty);
                CHECK(result.root()["value"]["mesh"].as_string() == shape->to_string());
            }
        }
        SUBCASE("a changed model refuses the fit without adding a component") {
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://chair.gltf", source + " "));
            const auto failed = editor.send("component.add", core::json::object({
              {"entity", guid}, {"type", "box_collider"}
            }));
            CHECK_FALSE(failed.ok);
            CHECK(context.undo().size() == 0);
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            CHECK_FALSE(info.root()["components"].contains("conjure.physics.box_collider"));
        }
    }

    TEST_CASE("component.add - a model with no cooked collision leaves Mesh available for a separate asset") {
        using testing::gltf_builder::gltf_test_builder;
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::cube())});
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://wall.gltf", builder.build_embedded()));
        (void) editor.ok("asset.import", core::json::object({{"source", "wall.gltf"}}));
        const auto mesh = database.find_by_path("assets://wall.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto guid = editor.create_entity("Wall");
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "mesh_renderer"}, {"value", core::json::object({{"mesh", mesh->to_string()}})}
        }));
        for (const auto type : {"mesh_collider", "convex_collider"}) {
            CAPTURE(type);
            const auto before = context.undo().size();
            const editor_test::info_log_scope infoLogging = {};
            testing::log_capture logs = {};
            const auto added = editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}}));
            CHECK(added.root()["value"]["mesh"].is_null());
            CHECK(logs.contains(core::log_level::INFO, "Mesh field"));
            CHECK(context.undo().size() == before + 1);
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
            const auto collider = info.root()["components"][std::string("conjure.physics.") + type];
            REQUIRE(collider.is_object());
            CHECK(collider["mesh"].is_null());
        }
    }

    TEST_CASE("component.add - keep a metre without a mesh and refuse an unresolved fit without changing history") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Empty");
        const auto box = editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "box_collider"}}));
        CHECK(box.root()["value"]["halfExtents"][0].as_f32() == 0.5f);
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "mesh_renderer"},
          {"value", core::json::object({{"mesh", core::uuid::generate().to_string()}})}
        }));
        const auto before = editor.context().undo().size();
        const auto failed = editor.send("component.add", core::json::object({
          {"entity", guid}, {"type", "sphere_collider"}
        }));
        CHECK_FALSE(failed.ok);
        CHECK(editor.context().undo().size() == before);
        const auto chosen = editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "sphere_collider"},
          {"value", core::json::object({{"radius", 3.0}, {"offset", core::json::array({1, 0, 0})}})}
        }));
        CHECK(chosen.root()["value"]["radius"].as_f32() == 3.0f);
    }
#endif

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

    TEST_CASE("component.set_many - a missing layer names the object and the entry before any write") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("Base");
        const auto second = editor.create_entity("Roof");
        const auto before = core::json::object({{"index", 2}});
        const auto target = core::json::object({{"entity", first}, {"type", "layer"}, {"value", before}});
        (void) editor.ok("component.add", target);
        const auto history = editor.context().undo().revision();
        const auto edit = core::json::object({{"entity", first}, {"path", "layer.index"}, {"value", 4}});
        auto missing = core::json::object({{"entity", second}, {"path", "layer.index"}, {"value", 3}});
        const auto batch = [&]() {
            const auto sets = core::json::array({edit, missing});
            const auto reply = editor.send("component.set_many", core::json::object({{"sets", sets}}));
            CHECK_FALSE(reply.ok);
            CHECK(reply.errorMessage.find("args.sets[1]") != std::string::npos);
            return reply;
        };
        const auto check = [&](const auto &reply) {
            CHECK(reply.errorCode == protocol_error_code::COMPONENT_NOT_FOUND);
            CHECK(reply.errorMessage.find("Roof") != std::string::npos);
            CHECK(reply.errorMessage.find(second) != std::string::npos);
            CHECK(reply.errorMessage.find("layer") != std::string::npos);
        };
        check(batch());
        check(editor.send("component.set", missing));
        missing.set("path", "layer");
        missing.set("value", before);
        check(batch());
        check(editor.send("component.set_enabled", core::json::object({
          {"entity", second}, {"type", "layer"}, {"enabled", false},
        })));
        check(editor.send("component.get", core::json::object({{"entity", second}, {"path", "layer"}})));
        auto &scene = editor.scene();
        const auto entity = scene.find_guid(*core::uuid::parse(second));
        const auto write = access::write_component(scene, entity, scene.ids().layer, before.root());
        REQUIRE_FALSE(write.has_value());
        CHECK(write.get_error().message().find("Roof") != std::string::npos);
        const auto remove = access::remove_component(scene, entity, scene.ids().layer);
        REQUIRE_FALSE(remove.has_value());
        CHECK(remove.get_error().message().find("Roof") != std::string::npos);
        missing.set("path", "layer.notAnIndex");
        (void) batch();
        missing.set("path", "layer");
        missing.set("entity", core::uuid::generate().to_string());
        (void) batch();
        missing.set("entity", second);
        missing.set("path", "transform.position.x");
        missing.set("value", "bright");
        const auto wrong = batch();
        CHECK(wrong.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(wrong.errorMessage.find("Roof") != std::string::npos);
        CHECK(wrong.errorMessage.find(second) != std::string::npos);
        missing.set("path", "transform.rotation");
        missing.set("value", core::json::array({0, 0, 0, 0}));
        const auto rotation = batch();
        CHECK(rotation.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(rotation.errorMessage.find("Roof") != std::string::npos);
        CHECK(rotation.errorMessage.find(second) != std::string::npos);
        CHECK(editor.context().undo().revision() == history);
        const auto read = editor.ok("component.get", core::json::object({{"entity", first}, {"path", "layer.index"}}));
        CHECK(read.root()["value"].as_i64() == 2);
    }

    TEST_CASE("component.set_many - a bad enum identifies its entry and object before applying edits") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Lens");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        const auto before = editor.world_hash();
        const auto revision = editor.context().undo().revision();
        const auto sets = core::json::array({
          core::json::object({{"entity", camera}, {"path", "transform.position.x"}, {"value", 4}}),
          core::json::object({{"entity", camera}, {"path", "camera.cameraData.projection"}, {"value", 99}}),
        });
        const auto reply = editor.send("component.set_many", core::json::object({{"sets", sets}}));
        REQUIRE_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(reply.errorMessage.find("args.sets[1]") != std::string::npos);
        CHECK(reply.errorMessage.find("Lens") != std::string::npos);
        CHECK(reply.errorMessage.find(camera) != std::string::npos);
        CHECK(reply.errorMessage.find("PERSPECTIVE") != std::string::npos);
        CHECK(editor.world_hash() == before);
        CHECK(editor.context().undo().revision() == revision);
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

    TEST_CASE("component.set_enabled - the switch has its own undo and survives removal, creation, and replay") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Switch");
        const auto target = core::json::object({{"entity", guid}, {"type", "sprite"}});
        auto args = target;
        args.set("enabled", false);
        CHECK(editor.fail("component.set_enabled", args) == protocol_error_code::COMPONENT_NOT_FOUND);
        const auto off = [&](std::string_view id) {
            const auto get = editor.ok("component.get", core::json::object({{"entity", id}, {"path", "sprite.size"}}));
            return !get.root()["enabled"].as_bool(true);
        };
        const auto added = editor.ok("component.add", args);
        CHECK_FALSE(added.root()["enabled"].as_bool(true));
        (void) editor.ok("history.undo");
        (void) editor.ok("history.redo");
        CHECK(off(guid));
        const auto depth = editor.context().undo().cursor();
        (void) editor.ok("component.set_enabled", args);
        CHECK(editor.context().undo().cursor() == depth);
        args.set("enabled", true);
        (void) editor.ok("component.set_enabled", args);
        args.set("enabled", false);
        (void) editor.ok("component.set_enabled", args);
        CHECK(editor.context().undo().cursor() == depth + 2);
        for (const auto command : {"history.undo", "history.redo"}) {
            (void) editor.ok(command);
            CHECK_FALSE(off(guid));
            (void) editor.ok(command);
            CHECK(off(guid));
        }
        (void) editor.ok("component.remove", target);
        (void) editor.ok("history.undo");
        CHECK(off(guid));
        const auto identity = core::json::object({{"entity", guid}});
        const auto list = editor.ok("component.list", identity);
        const auto entity = editor.ok("entity.get", identity);
        REQUIRE(list.root()["switchedOff"].size() == 1);
        CHECK(list.root()["switchedOff"][0].as_string() == "conjure.renderer.sprite");
        CHECK(entity.root()["switchedOff"][0].as_string() == "conjure.renderer.sprite");
        CHECK_FALSE(entity.root()["components"].contains("conjure.renderer.sprite:off"));
        const auto copy = editor.ok("entity.create", core::json::object({
          {"components", core::json::object({{"sprite", core::json::document::object()}})},
          {"switchedOff", core::json::document::from_value(entity.root()["switchedOff"])},
        }));
        CHECK(off(copy.root()["guid"].as_string()));
    }

    TEST_CASE("component.set_enabled - tags, bad indices, and unswitchable types cannot change the scene") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Unchanged");
        const auto depth = editor.context().undo().cursor();
        const auto hash = editor.world_hash();
        constexpr auto invalid = protocol_error_code::INVALID_ARGS;
        const auto change = [&](std::string_view name) {
            return core::json::object({{"entity", guid}, {"type", name}, {"enabled", false}});
        };
        CHECK(editor.fail("component.set_enabled", change("Game.Unknown")) == protocol_error_code::TYPE_NOT_FOUND);
        CHECK(editor.fail("component.set_enabled", change("transform")) == invalid);
        auto bad = change("sprite");
        bad.set("script", 0);
        CHECK(editor.fail("component.set_enabled", bad) == invalid);
        constexpr std::string_view tag = "conjure.renderer.sprite:off";
        for (const auto command : {"component.add", "component.remove"}) {
            CHECK(editor.fail(command, core::json::object({{"entity", guid}, {"type", tag}})) == invalid);
        }
        CHECK(editor.fail("component.set", core::json::object({
          {"entity", guid}, {"path", tag}, {"value", core::json::document::object()},
        })) == invalid);
        CHECK(editor.fail("entity.create", core::json::object({
          {"components", core::json::object({{"conjure.renderer.sprite:off", core::json::document::object()}})},
        })) == invalid);
        CHECK(editor.fail("entity.create", core::json::object({
          {"switchedOff", core::json::array({"transform"})},
        })) == invalid);
        CHECK(editor.context().undo().cursor() == depth);
        CHECK(editor.world_hash() == hash);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("component.set_enabled - a script switch round trips by entry index, leaving its sibling alone") {
        editor_test::headless_editor editor = {};
        const auto scripts = core::json::array({
          core::json::object({{"class", "Game.First"}}), core::json::object({{"class", "Game.Second"}}),
        });
        const auto created = editor.ok("entity.create", core::json::object({
          {"components", core::json::object({{"script", core::json::object({{"scripts", scripts}})}})},
          {"switchedOff", core::json::array({1})},
        }));
        const std::string guid(created.root()["guid"].as_string());
        const auto list = [&] {
            return editor.ok("component.list", core::json::object({{"entity", guid}}));
        };
        CHECK(list().root()["switchedOff"][0].as_i64(-1) == 1);
        auto args = core::json::object({{"entity", guid}, {"type", "script"}, {"enabled", true}});
        CHECK(editor.fail("component.set_enabled", args) == protocol_error_code::INVALID_ARGS);
        args.set("script", 256);
        CHECK(editor.fail("component.set_enabled", args) == protocol_error_code::INVALID_ARGS);
        args.set("script", 1);
        (void) editor.ok("component.set_enabled", args);
        CHECK(list().root()["switchedOff"].size() == 0);
        (void) editor.ok("history.undo");
        CHECK(list().root()["switchedOff"][0].as_i64(-1) == 1);
    }
#endif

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
        CHECK(target_of() == packed_of(anchor));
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

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #424 a reload that changes a component's struct keeps the scene's values and the history") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Hero");
        register_struct(editor, HEALTH_BEFORE, 8);
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "Game.Health"}}));
        const auto set = [&](std::string_view path, f64 value) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", guid}, {"path", path}, {"value", value},
            }));
        };
        set("Game.Health.points", 42);
        set("Game.Health.points", 50);
        set("Game.Health.speed", 1.5);
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());

        SUBCASE("a field more") {
            register_struct(editor, HEALTH_ADDED, 12);
            CHECK_FALSE(editor.context().scene_dirty());
            const core::json::document health = health_of(editor, guid);
            CHECK(health.root()["points"].as_i64() == 50);
            CHECK(health.root()["speed"].as_f64() == doctest::Approx(1.5));
            CHECK(health.root()["armour"].as_i64(-1) == 0);
            (void) editor.ok("history.undo", core::json::object({{"count", 2}}));
            CHECK(health_of(editor, guid).root()["points"].as_i64() == 42);
            CHECK(health_of(editor, guid).root()["speed"].as_f64(-1.0) == doctest::Approx(0.0));
        }
        SUBCASE("a field less") {
            register_struct(editor, HEALTH_REMOVED, 8);
            CHECK(editor.context().scene_dirty());      // the file still has the speed
            CHECK(health_of(editor, guid).root()["points"].as_i64() == 50);
            // The step of the field that is gone says so once and is then passed over.
            editor.log().allow_errors();
            (void) editor.fail("history.undo");
            (void) editor.ok("history.undo");
            CHECK(health_of(editor, guid).root()["points"].as_i64() == 42);
        }
    }

    TEST_CASE("regression - #424 play.stop brings a scene back whose component's struct changed during Play") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Hero");
        register_struct(editor, HEALTH_BEFORE, 8);
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "Game.Health"}, {"value", core::json::object({{"points", 50}, {"speed", 1.5}})},
        }));
        (void) editor.ok("scene.save");
        (void) editor.ok("play.start");
        std::string_view fields = HEALTH_ADDED;
        u32 size = 12;
        bool isDirty = false;
        SUBCASE("a field more") {}
        SUBCASE("a field less") {
            fields = HEALTH_REMOVED;
            size = 8;
            isDirty = true;
        }
        register_struct(editor, fields, size);
        CHECK(health_of(editor, guid).root()["points"].as_i64() == 50);
        (void) editor.ok("play.stop");
        REQUIRE(editor.scene().find_guid(*core::uuid::parse(guid)) != ecs::NULL_ENTITY);
        const core::json::document health = health_of(editor, guid);
        CHECK(health.root()["points"].as_i64() == 50);
        CHECK(health.root()["armour"].as_i64(-1) == 0);
        CHECK(editor.context().scene_dirty() == isDirty);
    }
#endif
}
