#include "conjure/testing/doctest.h"

#include "engine_test_support.h"

#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/model_prefab.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/scene/register.h"

#include <cstring>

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
