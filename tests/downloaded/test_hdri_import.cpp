#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/sample_project.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_context.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/renderer.h"
#include "conjure/rhi/null_device_stats.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string_view>

// docs/design/08_testing.md 6.1 test_hdri_import: Poly Haven's 1k kloofendal_48d_partly_cloudy_puresky HDRI
// (tests/.downloaded/hdri, pinned in tools/test_assets.lock) in a temporary project, imported at startup by the
// engine's asset database through the environment importer, whose CPU bake turns the 1024 x 512 equirect into the sky
// cubemap with its mip chain, the SH9 irradiance and the GGX prefiltered cubemap (02_renderer.md 3.6), then loaded
// through the asset manager and uploaded by the renderer on the null device. The sizes come from the importer's
// default settings (environment_bake_options) and the chain lengths from ENVIRONMENT_MIP_COUNT, the cap of the bake.
// The executable links conjure_shared (tests/downloaded/CMakeLists.txt), where the allocation counters see nothing, so
// the case has no leak gate.

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr std::string_view HDRI_SOURCE = "hdri/kloofendal_48d_partly_cloudy_puresky_1k.hdr";
    constexpr std::string_view HDRI_PATH = "assets://environments/kloofendal_48d_partly_cloudy_puresky_1k.hdr";

    /// <summary>
    /// The largest finite half: the bake clamps every stored texel into [0, this].
    /// </summary>
    constexpr f32 MAX_HALF = 65504.0f;

    /// <summary>
    /// The mips a baked chain of edge 'size' has: a full chain down to 1 x 1, capped at ENVIRONMENT_MIP_COUNT.
    /// </summary>
    [[nodiscard]] u32 expected_mip_count(u32 size) {
        return std::min<u32>(renderer::ENVIRONMENT_MIP_COUNT, static_cast<u32>(std::bit_width(size)));
    }

    /// <summary>
    /// Halves a chain of edge 'size' and 'mips' levels holds: four per texel, six faces per mip.
    /// </summary>
    [[nodiscard]] usize expected_half_count(u32 size, u32 mips) {
        usize count = 0;
        for (u32 mip = 0; mip < mips; ++mip) {
            const usize edge = std::max<usize>(1, static_cast<usize>(size) >> mip);
            count += edge * edge * renderer::CUBEMAP_FACE_COUNT * 4;
        }
        return count;
    }

    /// <summary>
    /// What a cubemap's texels hold over every mip and face.
    /// </summary>
    struct texel_summary {
        usize texels = 0;
        usize outOfRange = 0;       // NaN, infinite, negative or above MAX_HALF in some channel
        f64 radianceSum = 0.0;
    };

    [[nodiscard]] texel_summary summarise(const renderer::cubemap_data &cubemap) {
        texel_summary summary = {};
        for (u32 mip = 0; mip < cubemap.mipCount; ++mip) {
            const u32 edge = cubemap.mip_size(mip);
            for (u32 face = 0; face < renderer::CUBEMAP_FACE_COUNT; ++face) {
                for (u32 y = 0; y < edge; ++y) {
                    for (u32 x = 0; x < edge; ++x) {
                        const math::vec3 radiance = cubemap.texel(mip, face, x, y);
                        ++summary.texels;
                        for (u32 channel = 0; channel < 3; ++channel) {
                            const f32 value = radiance[static_cast<math::vec3::length_type>(channel)];
                            if (!std::isfinite(value) || value < 0.0f || value > MAX_HALF) {
                                ++summary.outOfRange;
                                break;
                            }
                        }
                        summary.radianceSum += static_cast<f64>(radiance.x + radiance.y + radiance.z);
                    }
                }
            }
        }
        return summary;
    }
}

TEST_SUITE("downloaded/hdri_import") {

    TEST_CASE(
      "environment_importer - the 1k kloofendal HDRI bakes its cubemaps and irradiance and uploads on the null device "
      "[downloaded] [slow]"
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS);

        // The project: a project.json and the HDRI under its assets root, nothing else. An HDRI missing although
        // tests/.assets_ready exists fails here, the message naming it and python tools/download_test_assets.py.
        const temp_directory scratch("downloaded_hdri_import");
        downloaded_asset_project_options projectOptions = {};
        projectOptions.destination = scratch.file("project");
        projectOptions.name = "hdri_import";
        projectOptions.source = HDRI_SOURCE;
        projectOptions.assetPath = "environments/kloofendal_48d_partly_cloudy_puresky_1k.hdr";
        const core::result<std::filesystem::path> project = stage_downloaded_asset_project(projectOptions);
        CONJURE_REQUIRE_OK(project);

        headless_engine_options options = {};
        options.enablePhysics = false;
        options.enableAudio = false;
        options.checkMemory = false;    // LINK_ENGINE_SHARED: the counters see nothing here (ConjureTesting.cmake)
        options.projectDirectory = &project.value();
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());
        REQUIRE(engine.context().assetDatabase != nullptr);
        REQUIRE(engine.context().assets != nullptr);
        REQUIRE(engine.context().renderer != nullptr);
        const assets::asset_database &database = *engine.context().assetDatabase;
        assets::asset_manager &manager = *engine.context().assets;
        renderer::renderer &instance = *engine.context().renderer;

        // The startup scan imported the file with the environment importer, whose default settings are the bake
        // options' defaults.
        const std::optional<assets::asset_id> environmentId = database.find_by_path(HDRI_PATH);
        REQUIRE(environmentId.has_value());
        const std::optional<assets::asset_record> record = database.find(*environmentId);
        REQUIRE(record.has_value());
        CHECK(record->importerId == renderer::ENVIRONMENT_IMPORTER_ID);
        CHECK(record->importerVersion == renderer::ENVIRONMENT_IMPORTER_VERSION);
        CHECK(record->status == assets::asset_record_status::OK);
        CHECK(record->type == assets::asset_type_traits<renderer::environment_asset>::id());
        const renderer::environment_bake_options bake = {};
        const core::json::document defaults = renderer::environment_importer().default_settings();
        const core::result<renderer::environment_bake_options> settings =
          renderer::environment_bake_options::from_json(defaults.root());
        CONJURE_REQUIRE_OK(settings);
        CHECK(settings.value() == bake);

        // One warm-up frame first, so the device counters below hold the environment's upload alone.
        engine.step_frames(1);
        const rhi::null_device_stats before = engine.rhi_stats();
        core::result<assets::asset_handle> loaded = manager.load_blocking(*environmentId);
        CONJURE_REQUIRE_OK(loaded);
        const renderer::environment_asset *environment = loaded.value().get<renderer::environment_asset>();
        REQUIRE(environment != nullptr);

        // Both default edges have longer full chains than the cap, so each chain holds ENVIRONMENT_MIP_COUNT mips.
        const renderer::cubemap_data &sky = environment->sky();
        const renderer::cubemap_data &prefiltered = environment->prefiltered();
        CHECK(expected_mip_count(bake.skySize) == renderer::ENVIRONMENT_MIP_COUNT);
        CHECK(expected_mip_count(bake.prefilteredSize) == renderer::ENVIRONMENT_MIP_COUNT);

        // The sky cubemap: the default edge, the capped chain, every texel a finite half and the sky not black.
        CHECK(sky.size == bake.skySize);
        CHECK(sky.mipCount == expected_mip_count(bake.skySize));
        CHECK(sky.mip_size(sky.mipCount - 1) == bake.skySize >> (sky.mipCount - 1));
        CHECK(sky.is_consistent());
        CHECK(sky.texels.size() == expected_half_count(bake.skySize, sky.mipCount));
        const texel_summary skySummary = summarise(sky);
        CHECK(skySummary.texels == sky.texels.size() / 4);
        CHECK(skySummary.outOfRange == 0);
        CHECK(skySummary.radianceSum > 0.0);

        // The prefiltered cubemap: the same checks with its own edge.
        CHECK(prefiltered.size == bake.prefilteredSize);
        CHECK(prefiltered.mipCount == expected_mip_count(bake.prefilteredSize));
        CHECK(prefiltered.mip_size(prefiltered.mipCount - 1) == bake.prefilteredSize >> (prefiltered.mipCount - 1));
        CHECK(prefiltered.is_consistent());
        CHECK(prefiltered.texels.size() == expected_half_count(bake.prefilteredSize, prefiltered.mipCount));
        const texel_summary prefilteredSummary = summarise(prefiltered);
        CHECK(prefilteredSummary.texels == prefiltered.texels.size() / 4);
        CHECK(prefilteredSummary.outOfRange == 0);
        CHECK(prefilteredSummary.radianceSum > 0.0);

        // The irradiance: nine finite coefficients, a lit band 0 and positive irradiance from the sky above.
        const renderer::sh9 &irradiance = environment->irradiance();
        for (usize index = 0; index < irradiance.size(); ++index) {
            CAPTURE(index);
            CHECK(std::isfinite(irradiance[index].x));
            CHECK(std::isfinite(irradiance[index].y));
            CHECK(std::isfinite(irradiance[index].z));
        }
        CHECK(irradiance[0].x > 0.0f);
        CHECK(irradiance[0].y > 0.0f);
        CHECK(irradiance[0].z > 0.0f);
        const math::vec3 fromAbove = renderer::evaluate_sh9_irradiance(irradiance, math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(fromAbove.x > 0.0f);
        CHECK(fromAbove.y > 0.0f);
        CHECK(fromAbove.z > 0.0f);

        // One frame: the LOADED event reaches the renderer subsystem, which queues the upload, and the frame's
        // render flushes it on the null device, inside one frame's upload budget: two cube textures, each face of
        // each mip written once.
        REQUIRE(environment->gpu_byte_size() <= renderer::UPLOAD_BUDGET_BYTES_PER_FRAME);
        engine.step_frames(1);
        CHECK(instance.pending_upload_count() == 0);
        CHECK(instance.stats().uploadsCompleted == 1);
        CHECK(instance.find_environment(*environmentId).is_valid());
        const rhi::null_device_stats &after = engine.rhi_stats();
        CHECK(after.texturesCreated - before.texturesCreated == 2);
        CHECK(
          after.textureWrites - before.textureWrites
          == (sky.mipCount + prefiltered.mipCount) * renderer::CUBEMAP_FACE_COUNT
        );
        CHECK(engine.logs().count(core::log_level::ERR) == 0);
    }
}
