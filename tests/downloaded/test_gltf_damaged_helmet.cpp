#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/headless_engine.h"
#include "conjure/testing/sample_project.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_context.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/rhi/null_device_stats.h"

#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>

// docs/design/08_testing.md 6.1 test_gltf_damaged_helmet: Khronos' DamagedHelmet.glb (tests/.downloaded/models, pinned
// in tools/test_assets.lock) in a temporary project, scanned and imported at startup by the engine's asset database
// through the glTF importer, loaded through the asset manager and uploaded by the renderer on the null device. The
// expected counts are read from the file's glTF JSON: one node, one mesh of one primitive (14556 vertices, 46356
// indices), one material (Material_MR) and five textures, each a 2048 x 2048 JPEG. The executable links conjure_shared
// (tests/downloaded/CMakeLists.txt), where the allocation counters see nothing, so the case has no leak gate.

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view HELMET_SOURCE = "models/DamagedHelmet.glb";
    constexpr std::string_view HELMET_PATH = "assets://models/DamagedHelmet.glb";
    constexpr u32 HELMET_VERTICES = 14556;
    constexpr u32 HELMET_INDICES = 46356;
    constexpr u32 HELMET_TEXTURES = 5;
    constexpr u32 HELMET_TEXTURE_EDGE = 2048;

    /// <summary>
    /// A texture slot of Material_MR, the glTF texture it names and the colour space the importer decodes it in.
    /// </summary>
    struct expected_texture {
        renderer::material_texture slot = renderer::material_texture::BASE_COLOUR;
        u32 gltfTexture = 0;
        renderer::texture_colour_space colourSpace = renderer::texture_colour_space::SRGB;
    };

    // From the file's materials[0]: baseColorTexture 0, metallicRoughnessTexture 1, emissiveTexture 2,
    // occlusionTexture 3, normalTexture 4. Colour data is sRGB, everything else linear (gltf_importer.cpp).
    constexpr std::array<expected_texture, HELMET_TEXTURES> HELMET_SLOTS = {{
        {renderer::material_texture::BASE_COLOUR, 0, renderer::texture_colour_space::SRGB},
        {renderer::material_texture::METALLIC_ROUGHNESS, 1, renderer::texture_colour_space::LINEAR},
        {renderer::material_texture::EMISSIVE, 2, renderer::texture_colour_space::SRGB},
        {renderer::material_texture::OCCLUSION, 3, renderer::texture_colour_space::LINEAR},
        {renderer::material_texture::NORMAL, 4, renderer::texture_colour_space::LINEAR},
    }};

    [[nodiscard]] std::optional<assets::asset_id> sub_asset(
      const assets::asset_database &database,
      std::string_view subPath
    ) {
        return database.find_by_path(std::format("{}#{}", HELMET_PATH, subPath));
    }
}

TEST_SUITE("downloaded/gltf_damaged_helmet") {

    TEST_CASE(
      "gltf_asset_importer - DamagedHelmet imports through the asset database and uploads on the null device "
      "[downloaded] [slow]"
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS);

        // The project: a project.json and the model under its assets root. Nothing else is in it, so every record
        // the scan makes belongs to the helmet. A model missing although tests/.assets_ready exists fails here, the
        // message naming it and python tools/download_test_assets.py.
        const temp_directory scratch("downloaded_damaged_helmet");
        downloaded_asset_project_options projectOptions = {};
        projectOptions.destination = scratch.file("project");
        projectOptions.name = "damaged_helmet";
        projectOptions.source = HELMET_SOURCE;
        projectOptions.assetPath = "models/DamagedHelmet.glb";
        const core::result<std::filesystem::path> project = stage_downloaded_asset_project(projectOptions);
        CONJURE_REQUIRE_OK(project);

        headless_engine_options options = {};
        options.enablePhysics = false;
        options.enableAudio = false;
        options.checkMemory = false;    // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.projectDirectory = &project.value();
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(engine.context().assetDatabase);
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(engine.context().assets);
        renderer::renderer &instance = CONJURE_REQUIRE_NOT_NULL(engine.context().renderer);

        // The startup scan imported the model with the glTF importer: the model is the primary, its mesh, material
        // and five textures are sub-assets, and there are no more of them than the file has.
        const std::optional<assets::asset_id> modelId = database.find_by_path(HELMET_PATH);
        REQUIRE(modelId.has_value());
        const std::optional<assets::asset_record> record = database.find(*modelId);
        REQUIRE(record.has_value());
        CHECK(record->importerId == renderer::GLTF_IMPORTER_ID);
        CHECK(record->importerVersion == renderer::GLTF_IMPORTER_VERSION);
        CHECK(record->status == assets::asset_record_status::OK);
        CHECK(record->type == assets::asset_type_traits<renderer::model_asset>::id());
        const std::optional<assets::asset_id> meshId = sub_asset(database, "mesh/0");
        const std::optional<assets::asset_id> materialId = sub_asset(database, "material/0");
        REQUIRE(meshId.has_value());
        REQUIRE(materialId.has_value());
        CHECK_FALSE(sub_asset(database, "mesh/1").has_value());
        CHECK_FALSE(sub_asset(database, "material/1").has_value());
        std::array<assets::asset_id, HELMET_TEXTURES> textureIds = {};
        for (u32 index = 0; index < HELMET_TEXTURES; ++index) {
            CAPTURE(index);
            const std::optional<assets::asset_id> textureId = sub_asset(database, std::format("texture/{}", index));
            REQUIRE(textureId.has_value());
            textureIds[index] = *textureId;
            const std::optional<assets::asset_record> textureRecord = database.find(*textureId);
            REQUIRE(textureRecord.has_value());
            CHECK(textureRecord->parentId == *modelId);
            CHECK(textureRecord->type == assets::asset_type_traits<renderer::texture_asset>::id());
        }
        CHECK_FALSE(sub_asset(database, std::format("texture/{}", HELMET_TEXTURES)).has_value());

        // A blocking load brings the model and, dependencies first, everything it names. The renderer sees nothing
        // before a frame: one warm-up frame runs first so the device counters below hold the uploads alone.
        engine.step_frames(1);
        const rhi::null_device_stats before = engine.rhi_stats();
        core::result<assets::asset_handle> loaded = manager.load_blocking(*modelId);
        CONJURE_REQUIRE_OK(loaded);
        const renderer::model_asset &model = CONJURE_REQUIRE_NOT_NULL(loaded.value().get<renderer::model_asset>());

        // The node tree and the slots: the one node draws the one mesh with the one material in slot 0.
        REQUIRE(model.nodes().size() == 1);
        REQUIRE(model.meshes().size() == 1);
        REQUIRE(model.materials().size() == 1);
        CHECK(model.meshes()[0] == *meshId);
        CHECK(model.materials()[0] == *materialId);
        const renderer::model_node &node = model.nodes()[0];
        CHECK(node.name == "node_damagedHelmet_-6514");
        CHECK(node.parent == renderer::INVALID_INDEX);
        CHECK(node.mesh == 0);
        CHECK(node.materials[0] == 0);
        for (u32 slot = 1; slot < renderer::MAX_MATERIAL_SLOTS; ++slot) {
            CAPTURE(slot);
            CHECK(node.materials[slot] == renderer::INVALID_INDEX);
        }

        const assets::asset_ref<renderer::mesh_asset> mesh = manager.bind<renderer::mesh_asset>(*meshId);
        const renderer::mesh_asset &meshAsset = CONJURE_REQUIRE_NOT_NULL(mesh.get());
        CHECK(meshAsset.name() == "mesh_helmet_LP_13930damagedHelmet");
        CHECK(meshAsset.vertex_count() == HELMET_VERTICES);
        CHECK(meshAsset.index_count() == HELMET_INDICES);
        CHECK(meshAsset.submeshes().size() == 1);

        const assets::asset_ref<renderer::material_asset> material =
          manager.bind<renderer::material_asset>(*materialId);
        const renderer::material_asset &materialAsset = CONJURE_REQUIRE_NOT_NULL(material.get());
        const renderer::material_desc &desc = materialAsset.desc();
        CHECK(materialAsset.name() == "Material_MR");
        CONJURE_CHECK_APPROX(desc.emissiveFactor, math::vec3(1.0f));
        CHECK(desc.alphaMode == renderer::alpha_mode::SOLID);
        CHECK(materialAsset.texture_flags() == (1u << renderer::MATERIAL_TEXTURE_SLOTS) - 1u);

        // Every texture slot names its glTF texture's sub-asset, which is resident with the file's size, a full mip
        // chain and the colour space of its use.
        u32 expectedTextureWrites = 0;
        u64 textureBytes = 0;
        for (const expected_texture &expected : HELMET_SLOTS) {
            const u32 slot = static_cast<u32>(expected.slot);
            CAPTURE(slot);
            const assets::asset_id textureId = desc.textures[slot].id();
            CHECK_FALSE(textureId.is_null());
            CHECK(textureId == textureIds[expected.gltfTexture]);
            CHECK(desc.textureUvSets[slot] == 0);
            const assets::asset_ref<renderer::texture_asset> texture =
              manager.bind<renderer::texture_asset>(textureId);
            CHECK(texture.state() == assets::asset_state::LOADED);
            const renderer::texture_asset &textureAsset = CONJURE_REQUIRE_NOT_NULL(texture.get());
            CHECK(textureAsset.width() == HELMET_TEXTURE_EDGE);
            CHECK(textureAsset.height() == HELMET_TEXTURE_EDGE);
            CHECK(textureAsset.mip_count() == renderer::mip_count_for(HELMET_TEXTURE_EDGE, HELMET_TEXTURE_EDGE));
            CHECK(textureAsset.colour_space() == expected.colourSpace);
            expectedTextureWrites += textureAsset.mip_count();
            textureBytes += textureAsset.gpu_byte_size();
        }

        // The LOADED events reach the renderer subsystem on the next frame, which queues the uploads, and each
        // frame's render flushes them on the null device within UPLOAD_BUDGET_BYTES_PER_FRAME (at least one upload a
        // frame). The five textures together are larger than one frame's budget, so they take several frames: as
        // many as the budget needs at the least, one per upload at the most.
        constexpr u32 HELMET_UPLOADS = 1 + 1 + HELMET_TEXTURES;
        const u64 minimumFrames =
          (textureBytes + renderer::UPLOAD_BUDGET_BYTES_PER_FRAME - 1) / renderer::UPLOAD_BUDGET_BYTES_PER_FRAME;
        REQUIRE(minimumFrames > 1);
        u32 uploadFrames = 0;
        u32 uploadsCompleted = 0;
        while (uploadFrames < HELMET_UPLOADS) {
            engine.step_frames(1);
            ++uploadFrames;
            uploadsCompleted += instance.stats().uploadsCompleted;
            if (instance.pending_upload_count() == 0) {
                break;
            }
        }
        CAPTURE(uploadFrames);
        CHECK(instance.pending_upload_count() == 0);
        CHECK(uploadsCompleted == HELMET_UPLOADS);
        CHECK(uploadFrames >= minimumFrames);
        CHECK(instance.find_mesh(*meshId).is_valid());
        CHECK(instance.find_material(*materialId).is_valid());
        for (u32 index = 0; index < HELMET_TEXTURES; ++index) {
            CAPTURE(index);
            CHECK(instance.find_texture(textureIds[index]).is_valid());
        }
        const rhi::null_device_stats &after = engine.rhi_stats();
        CHECK(after.texturesCreated - before.texturesCreated == HELMET_TEXTURES);
        CHECK(after.textureWrites - before.textureWrites == expectedTextureWrites);
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }
}
