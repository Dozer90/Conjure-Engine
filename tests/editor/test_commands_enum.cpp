#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "editor/core/component_access.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "engine/subsystems/renderer_components.h"

#include <array>
#include <string>

namespace command_enum_test {
    enum class channels : conjure::u8 {
        LEFT = 1,
        RIGHT = 2,
    };

    enum class axes : conjure::u8 {
        XY = 3,
        Z = 4,
    };

    struct band {
        channels output = channels::LEFT;
    };

    struct mixer {
        std::array<channels, 2> outputs = {channels::LEFT, channels::RIGHT};
        std::array<band, 2> bands = {};
        axes mask = axes::XY;
    };
}

CONJURE_REFLECT_FLAGS(command_enum_test::channels, "test.channels", LEFT, RIGHT);
CONJURE_REFLECT_FLAGS(command_enum_test::axes, "test.axes", XY, Z);
CONJURE_REFLECT_STRUCT(command_enum_test::band, "test.band", CONJURE_FIELD(output));
CONJURE_REFLECT_STRUCT(
  command_enum_test::mixer,
  "test.mixer",
  CONJURE_FIELD(outputs),
  CONJURE_FIELD(bands),
  CONJURE_FIELD(mask)
);
CONJURE_COMPONENT(command_enum_test::mixer, "test.mixer");

using namespace conjure;
using namespace conjure::editor;

TEST_SUITE("editor/commands_enum") {
    TEST_CASE("component.add - unknown reflected members report their argument path before any write") {
        editor_test::headless_editor editor = {};
        auto *registry = editor.context().engine_context().components;
        REQUIRE(registry != nullptr);
        CONJURE_REQUIRE_OK(registry->register_component<command_enum_test::mixer>());
        const auto guid = editor.create_entity("Object");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "test.mixer"}}));
        const auto typo = core::json::object({{"projetion", 0}});
        const auto camera = core::json::object({{"cameraData", typo}});
        const auto bands = core::json::array({core::json::document::object(), core::json::object({{"outpt", 1}})});
        const auto before = editor.context().undo().revision();
        const auto revision = editor.context().revision();
        const auto count = editor.scene().world().entity_count();
        editor.context().set_scene_dirty(false);
        std::string command = "component.add";
        auto args = core::json::object({{"entity", guid}, {"type", "camera"}, {"value", camera}});
        std::string path = "args.value.cameraData.projetion";
        SUBCASE("initial camera") {}
        SUBCASE("new entity") {
            command = "entity.create";
            args = core::json::object({{"components", core::json::object({{"camera", camera}})}});
            path = "args.components.camera.cameraData.projetion";
        }
        SUBCASE("second override") {
            command = "entity.create_many";
            const auto patch = core::json::object({{"transform", core::json::object({{"positon", 2}})}});
            args = core::json::object({
              {"count", 2}, {"overrides", core::json::array({core::json::document::object(), patch})}
            });
            path = "args.overrides[1].transform.positon";
        }
        SUBCASE("array of structures") {
            command = "component.set";
            args = core::json::object({{"entity", guid}, {"path", "test.mixer.bands"}, {"value", bands}});
            path = "args.value[1].outpt";
        }
        SUBCASE("whole object and last set") {
            command = "component.set_many";
            args = core::json::object({{"sets", core::json::array({
              core::json::object({{"entity", guid}, {"path", "transform.position.x"}, {"value", 3}}),
              core::json::object({
                {"entity", guid}, {"path", "test.mixer"}, {"value", core::json::object({{"bands", bands}})}
              }),
            })}});
            path = "args.sets[1].value.bands[1].outpt";
        }
        const auto answer = editor.send(command, args);
        CHECK(answer.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(answer.errorMessage.find(path) != std::string::npos);
        CHECK(editor.scene().world().entity_count() == count);
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().revision() == before);
        CHECK_FALSE(editor.context().scene_dirty());
        const auto x = editor.ok("component.get", core::json::object({
          {"entity", guid}, {"path", "transform.position.x"}
        }));
        CHECK(x.root()["value"].as_f32() == 0.0f);
        CHECK_FALSE(editor.scene().world().has_raw(
          editor.scene().find_guid(*core::uuid::parse(guid)), registry->id_of<renderer::camera_component>()
        ));
    }

    TEST_CASE("component.set - the command name check accepts every editable component's own JSON") {
        editor_test::headless_editor editor = {};
        const auto &registry = editor.context().components();
        usize checked = 0;
        for (const ecs::component_info &info : registry.types()) {
            if (!editor::access::is_editable(info) || !registry.is_available(info.id)) {
                continue;
            }
            CAPTURE(info.name.view());
            const auto value = editor::access::default_component(editor.scene(), info.id);
            CONJURE_REQUIRE_OK(value);
            CHECK_FALSE(editor::access::unknown_member(info, value->root()).has_value());
            ++checked;
        }
        CHECK(checked > 0);
    }

    TEST_CASE("regression - F159 component.add and set refuse unknown projection numbers before the first write") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Camera");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        ecs::world &world = editor.scene().world();
        const core::json::document data = core::json::object({{"projection", 99}});
        const core::json::document camera = core::json::object({{"cameraData", data}});
        const core::json::document bad = core::json::object({
          {"entity", guid}, {"path", "camera.cameraData.projection"}, {"value", 99},
        });
        bool add = false;
        std::string command = "component.set";
        core::json::document args = bad;
        SUBCASE("initial value") {
            add = true;
            command = "component.add";
            args = core::json::object({{"entity", guid}, {"type", "camera"}, {"value", camera}});
        }
        SUBCASE("direct number") {}
        SUBCASE("a whole component") {
            args = core::json::object({{"entity", guid}, {"path", "camera"}, {"value", camera}});
        }
        SUBCASE("a duplicate key cannot smuggle an undefined number past the first member") {
            const auto duplicate = core::json::document::parse(R"({"projection":0,"projection":99})");
            CONJURE_REQUIRE_OK(duplicate);
            args = core::json::object({{"entity", guid}, {"path", "camera.cameraData"}, {"value", duplicate.value()}});
        }
        SUBCASE("a late error does not stamp even another component") {
            command = "component.set_many";
            const core::json::document sets = core::json::array({
              core::json::object({{"entity", guid}, {"path", "transform.position.x"}, {"value", 2}}),
              bad,
            });
            args = core::json::object({{"sets", sets}});
        }
        if (!add) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        }
        editor.context().set_scene_dirty(false);
        const u64 history = editor.context().undo().revision();
        const u64 revision = editor.context().revision();
        world.bump_version();
        const u64 since = world.version();
        world.bump_version();
        const protocol_response response = editor.send(command, args);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorMessage.find("99") != std::string::npos);
        CHECK(response.errorMessage.find("PERSPECTIVE") != std::string::npos);
        CHECK(response.errorMessage.find("ORTHOGRAPHIC") != std::string::npos);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().revision() == history);
        CHECK(world.view<const scene::local_transform>().changed<scene::local_transform>(since).entity_count() == 0);
        const ecs::world &seen = world;
        const auto *current = seen.get<renderer::camera_component>(entity);
        if (add) {
            CHECK(current == nullptr);
        } else {
            REQUIRE(current != nullptr);
            CHECK(current->cameraData.projection == renderer::projection_type::PERSPECTIVE);
            using camera_type = renderer::camera_component;
            CHECK(world.view<const camera_type>().changed<camera_type>(since).entity_count() == 0);
        }
    }

    TEST_CASE("regression - F159 editing another field keeps legacy enum data and history can restore it") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const core::json::document target = core::json::object({{"entity", guid}, {"type", "camera"}});
        (void) editor.ok("component.add", target);
        ecs::world &world = editor.scene().world();
        const auto legacy = static_cast<renderer::projection_type>(99);
        world.get<renderer::camera_component>(entity)->cameraData.projection = legacy;
        const auto projection = [&]() {
            const ecs::world &seen = world;
            return seen.get<renderer::camera_component>(entity)->cameraData.projection;
        };
        const core::json::document value = core::json::object({
          {"cameraData", core::json::object({{"projection", 99}})}, {"priority", 17},
        });
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "camera"}, {"value", value},
        }));
        CHECK(projection() == legacy);
        CHECK(world.get<renderer::camera_component>(entity)->priority == 17);
        const core::json::document same = core::json::object({
          {"entity", guid}, {"path", "camera.cameraData.projection"}, {"value", 99},
        });
        CHECK(editor.send("component.set", same).errorCode == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("component.remove", target);
        (void) editor.ok("history.undo");
        CHECK(projection() == legacy);
        const core::json::document edit = core::json::object({
          {"entity", guid}, {"path", "camera.cameraData.projection"}, {"value", 1},
        });
        (void) editor.ok("component.set", edit);
        for (int cycle = 0; cycle < 2; ++cycle) {
            CHECK(projection() == renderer::projection_type::ORTHOGRAPHIC);
            (void) editor.ok("history.undo");
            CHECK(projection() == legacy);
            (void) editor.ok("history.redo");
        }
        core::json::document invalid = edit;
        invalid.set("value", 99);
        CHECK(editor.fail("component.set", invalid) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F159 partial batch edits preserve a legacy projection until it is replaced") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        ecs::world &world = editor.scene().world();
        using camera_type = renderer::camera_component;
        const auto legacy = static_cast<renderer::projection_type>(99);
        world.get<camera_type>(entity)->cameraData.projection = legacy;
        const auto whole = [&](const core::json::document &value) {
            return core::json::object({{"entity", guid}, {"path", "camera"}, {"value", value}});
        };
        const auto last = whole(core::json::object({
          {"priority", 2}, {"cameraData", core::json::object({{"projection", 99}})},
        }));
        const ecs::world &seen = world;
        SUBCASE("sparse component patch") {
            const auto sets = core::json::array({whole(core::json::object({{"priority", 1}})), last});
            (void) editor.ok("component.set_many", core::json::object({{"sets", sets}}));
            CHECK(seen.get<camera_type>(entity)->priority == 2);
            CHECK(seen.get<camera_type>(entity)->cameraData.projection == legacy);
            (void) editor.ok("history.undo");
            CHECK(seen.get<camera_type>(entity)->priority == 0);
            CHECK(seen.get<camera_type>(entity)->cameraData.projection == legacy);
            (void) editor.ok("history.redo");
            CHECK(seen.get<camera_type>(entity)->priority == 2);
        }
        SUBCASE("sparse nested patch") {
            const auto first = whole(core::json::object({{"cameraData", core::json::document::object()}}));
            const auto sets = core::json::array({first, last});
            (void) editor.ok("component.set_many", core::json::object({{"sets", sets}}));
            CHECK(seen.get<camera_type>(entity)->priority == 2);
            CHECK(seen.get<camera_type>(entity)->cameraData.projection == legacy);
        }
        SUBCASE("a corrected value cannot be changed back by a later patch") {
            world.bump_version();
            const u64 since = world.version();
            world.bump_version();
            const auto first = whole(core::json::object({
              {"cameraData", core::json::object({{"projection", 0}})},
            }));
            const auto sets = core::json::array({first, last});
            const auto response = editor.send("component.set_many", core::json::object({{"sets", sets}}));
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(world.view<const camera_type>().changed<camera_type>(since).entity_count() == 0);
            CHECK(seen.get<camera_type>(entity)->cameraData.projection == legacy);
        }
    }

    TEST_CASE("regression - F159 entity.restore repairs an unusable rotation but keeps an old enum number") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Legacy camera");
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        ecs::world &world = editor.scene().world();
        const auto legacy = static_cast<renderer::projection_type>(99);
        world.get<renderer::camera_component>(entity)->cameraData.projection = legacy;
        world.get<scene::local_transform>(entity)->rotation.w = 0.0f;
        (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        (void) editor.ok("history.undo");
        const ecs::entity restored = editor.scene().find_guid(*core::uuid::parse(guid));
        REQUIRE_FALSE(restored.is_null());
        CHECK(world.get<renderer::camera_component>(restored)->cameraData.projection == legacy);
        CHECK(world.get<scene::local_transform>(restored)->rotation == scene::local_transform{}.rotation);
        CHECK(editor.log().contains(core::log_level::WARN, "invalid rotation (0, 0, 0, 0)"));
    }

    TEST_CASE("regression - F159 flags with a composite name accept their own numeric output") {
        editor_test::headless_editor editor = {};
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<command_enum_test::mixer>());
        const std::string guid = editor.create_entity("Mixer");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "test.mixer"}}));
        const auto target = core::json::object({{"entity", guid}, {"path", "test.mixer.mask"}});
        core::json::document edit = target;
        edit.set("value", "XY|Z");
        (void) editor.ok("component.set", edit);
        const auto read = editor.ok("component.get", target);
        REQUIRE(read.root()["value"].as_u64() == 7);
        edit.set("value", 0);
        (void) editor.ok("component.set", edit);
        edit.set("value", read.root()["value"]);
        (void) editor.ok("component.set", edit);
        CHECK(editor.ok("component.get", target).root()["value"].as_u64() == 7);
        // X has no name of its own, but XY declares its bit.
        edit.set("value", 1);
        (void) editor.ok("component.set", edit);
        edit.set("value", 8);
        CHECK(editor.fail("component.set", edit) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.ok("component.get", target).root()["value"].as_u64() == 1);
    }

    TEST_CASE("regression - F159 a seed and its redo keep a legacy enum that an explicit edit cannot introduce") {
        editor_test::headless_editor editor = {};
        const std::string source = editor.create_entity("Scene settings");
        (void) editor.ok("component.add", core::json::object({{"entity", source}, {"type", "render_settings"}}));
        const ecs::entity winner = editor.scene().find_guid(*core::uuid::parse(source));
        ecs::world &world = editor.scene().world();
        using settings_type = renderer::render_settings_component;
        REQUIRE(world.get<settings_type>(winner) != nullptr);
        world.get<settings_type>(winner)->overridePostProcess = true;
        world.get<settings_type>(winner)->postProcess.tonemap = static_cast<renderer::tonemap_operator>(99);
        core::json::document components = core::json::document::object();
        components.set_null("post_process");
        std::string guid = {};
        SUBCASE("component.add") {
            guid = editor.create_entity("Camera");
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "post_process"}}));
        }
        SUBCASE("entity.create") {
            const auto created = editor.ok("entity.create", core::json::object({{"components", components}}));
            guid = created.root()["guid"].as_string();
        }
        SUBCASE("entity.create_many shared settings and override") {
            core::json::document shared = core::json::document::object();
            shared.set_null("render_settings");
            const auto created = editor.ok("entity.create_many", core::json::object({
              {"count", 2}, {"components", shared}, {"overrides", core::json::array({components})},
            }));
            guid = created.root()["guids"][0].as_string();
        }
        const auto target = core::json::object({{"entity", guid}, {"path", "post_process.postProcess.tonemap"}});
        CHECK(editor.ok("component.get", target).root()["value"].as_u64() == 99);
        (void) editor.ok("history.undo");
        world.get<settings_type>(winner)->postProcess.tonemap = renderer::tonemap_operator::ACES_FITTED;
        (void) editor.ok("history.redo");
        CHECK(editor.ok("component.get", target).root()["value"].as_u64() == 99);
        components.set("post_process", core::json::object({{"postProcess", core::json::object({{"tonemap", 99}})}}));
        const auto explicitValue = core::json::object({{"components", components}});
        CHECK(editor.fail("entity.create", explicitValue) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - F159 flag arrays and nested structs accept combinations but reject uncovered bits") {
        editor_test::headless_editor editor = {};
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<command_enum_test::mixer>());
        const std::string guid = editor.create_entity("Mixer");
        const core::json::document value = core::json::object({{"outputs", core::json::array({0, 3})}});
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "test.mixer"}, {"value", value},
        }));
        const auto read = [&](const char *path) {
            const auto result = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", path}}));
            return std::string(result.root()["value"].as_string());
        };
        CHECK(read("test.mixer.outputs[1]") == "LEFT|RIGHT");
        const char *path = "test.mixer.outputs[1]";
        SUBCASE("enum array") {}
        SUBCASE("array of structs") {
            path = "test.mixer.bands[0].output";
        }
        (void) editor.ok("component.set", core::json::object({{"entity", guid}, {"path", path}, {"value", 3}}));
        const protocol_response bad = editor.send("component.set", core::json::object({
          {"entity", guid}, {"path", path}, {"value", 4},
        }));
        CHECK(bad.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(bad.errorMessage.find("LEFT") != std::string::npos);
        CHECK(bad.errorMessage.find("RIGHT") != std::string::npos);
        CHECK(read(path) == "LEFT|RIGHT");
    }
}
