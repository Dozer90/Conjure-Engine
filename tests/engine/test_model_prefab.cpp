#include "conjure/testing/doctest.h"

#include "engine_test_support.h"
#include "gltf_test_builder.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/model_prefab.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/scene/register.h"

#include <cstring>
#include <format>
#include <span>
#include <string>

// The public model conversion used to make placeable prefabs (docs/design/13_scene.md 3.13).

using namespace conjure;
using namespace conjure::engine;

TEST_SUITE("engine/model_prefab") {

    TEST_CASE("model_prefab - the prefab carries the original mesh and material ids, light and requested camera") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        const auto &registry = CONJURE_REQUIRE_NOT_NULL(app.context().components);
        const auto meshId = core::uuid::generate();
        const auto materialId = core::uuid::generate();
        renderer::model_asset model = {};
        model.set_name("Lamp");
        renderer::model_node node = {};
        node.name = "Bulb";
        node.mesh = model.add_mesh(meshId);
        node.materials[1] = model.add_material(materialId);
        node.hasLight = true;
        node.lightData.intensity = 42.0f;
        node.hasCamera = true;
        model.add_node(node);

        const auto document = convert_model_to_prefab(registry, model);
        CONJURE_REQUIRE_OK(document);
        CHECK(document.value().name == "Lamp");
        const auto &archive = CONJURE_REQUIRE_NOT_NULL(document.value().archive.get());
        REQUIRE(archive.entity_count() == 1);
        const auto meshType = registry.find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME));
        const auto lightType = registry.find(core::string_id(renderer::LIGHT_COMPONENT_TYPE_NAME));
        const auto cameraType = registry.find(core::string_id(renderer::CAMERA_COMPONENT_TYPE_NAME));
        const auto meshBytes = archive.component_bytes(0, meshType);
        const auto lightBytes = archive.component_bytes(0, lightType);
        renderer::mesh_renderer_component mesh = {};
        renderer::light_component light = {};
        REQUIRE(meshBytes.size() == sizeof(mesh));
        REQUIRE(lightBytes.size() == sizeof(light));
        std::memcpy(&mesh, meshBytes.data(), sizeof(mesh));
        std::memcpy(&light, lightBytes.data(), sizeof(light));
        CHECK(mesh.mesh.id() == meshId);
        CHECK(mesh.materials[1].id() == materialId);
        CHECK(light.lightData.intensity == doctest::Approx(42.0f));
        CHECK(archive.component_bytes(0, cameraType).empty());

        model_prefab_options options = {};
        options.importCameras = true;
        const auto requested = convert_model_to_prefab(registry, model, "Spotlight", options);
        CONJURE_REQUIRE_OK(requested);
        CHECK(requested.value().name == "Spotlight");
        const auto &withCamera = CONJURE_REQUIRE_NOT_NULL(requested.value().archive.get());
        CHECK_FALSE(withCamera.component_bytes(0, cameraType).empty());
    }

    TEST_CASE("regression - #373 the converted prefab binds the numbered meshes and all 20 material ids") {
        using testing::gltf_builder::gltf_test_builder;
        gltf_test_builder builder = {};
        testing::gltf_builder::node_input node = {};
        node.name = "Facade";
        node.light = builder.add_light({});
        for (u32 index = 0; index < 20; ++index) {
            const auto quad = gltf_test_builder::quad(1.0f, builder.add_material({}));
            if (index == 0) {
                node.mesh = builder.add_mesh(quad);
            } else {
                builder.add_primitive(*node.mesh, quad);
            }
        }
        builder.add_node(node);
        const std::string text = builder.build_embedded();
        assets::sub_asset_table ids = {};
        core::vfs::memory_file_system files = {};
        assets::import_context context(
          files, "assets://facade.gltf", "assets/facade.gltf", std::as_bytes(std::span(text)),
          {}, "windows", core::uuid::generate(), ids, {}
        );
        const auto imported = renderer::gltf_asset_importer().import(context);
        CONJURE_REQUIRE_OK(imported);
        REQUIRE_FALSE(imported->assets.empty());
        const auto model = renderer::model_asset::parse_blob(imported->assets.front().payload);
        CONJURE_REQUIRE_OK(model);
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        const auto &registry = CONJURE_REQUIRE_NOT_NULL(app.context().components);
        const auto document = convert_model_to_prefab(registry, *model);
        CONJURE_REQUIRE_OK(document);
        const auto &archive = CONJURE_REQUIRE_NOT_NULL(document->archive.get());
        REQUIRE(archive.entity_count() == 3);
        const auto meshType = registry.find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME));
        const auto lightType = registry.find(core::string_id(renderer::LIGHT_COMPONENT_TYPE_NAME));
        for (u32 part = 0; part < 3; ++part) {
            const auto bytes = archive.component_bytes(part, meshType);
            renderer::mesh_renderer_component mesh = {};
            REQUIRE(bytes.size() == sizeof(mesh));
            std::memcpy(&mesh, bytes.data(), sizeof(mesh));
            CHECK(mesh.mesh.id() == ids.id_for(std::format("mesh/0/part/{}", part + 1)));
            CHECK(archive.component_bytes(part, lightType).empty() == (part != 0));
            for (u32 slot = 0; slot < renderer::MAX_MATERIAL_SLOTS; ++slot) {
                const u32 index = part * renderer::MAX_MATERIAL_SLOTS + slot;
                if (index < 20) {
                    CHECK(mesh.materials[slot].id() == ids.id_for(std::format("material/{}", index)));
                } else {
                    CHECK(mesh.materials[slot].id().is_null());
                }
            }
        }
    }

    TEST_CASE("model_prefab - conversion requires the scene components and only the renderer types it uses") {
        ecs::component_registry registry = {};
        renderer::model_asset model = {};
        CONJURE_CHECK_ERROR(convert_model_to_prefab(registry, model), ecs::ecs_error::UNKNOWN_COMPONENT);
        CONJURE_REQUIRE_OK(scene::register_components(registry));
        const auto empty = convert_model_to_prefab(registry, model, "Empty");
        CONJURE_REQUIRE_OK(empty);
        CHECK(CONJURE_REQUIRE_NOT_NULL(empty.value().archive.get()).entity_count() == 1);

        renderer::model_node node = {};
        node.hasCamera = true;
        model.add_node(node);
        CONJURE_REQUIRE_OK(convert_model_to_prefab(registry, model));
        model_prefab_options options = {};
        options.importCameras = true;
        CONJURE_CHECK_ERROR(convert_model_to_prefab(registry, model, {}, options), ecs::ecs_error::UNKNOWN_COMPONENT);
    }
}
