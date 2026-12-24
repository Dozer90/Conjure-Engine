#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "golden_test_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/uuid.h"
#include "conjure/engine/engine_context.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/scene/scene_serializer.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The engine scenes of docs/design/08_testing.md 6.2, one case each, rendered on the software adapter of the
// platform's golden backend (D3D12's WARP on Windows, the CPU Vulkan driver elsewhere: lavapipe in the nightly) and
// compared with tests/golden/reference/<scene>/<backend>.jxl. Every scene uses the same camera (60 degrees, near 0.1,
// far 200; orthographic for the sprites) and the same render settings unless its case says otherwise: manual
// exposure at EV100 0, ACES, bloom, SSAO and shadows off, no MSAA and no post anti-aliasing, an opaque black
// background (golden_test_support.h has the project and its payloads). The executable registers these cases with
// CTest only when CONJURE_TEST_GOLDEN_IMAGES is ON, which only the nightly golden jobs configure, and those jobs
// fail on any skip. Built with the option OFF it still compiles and links; run directly, a scene case skips where the
// software adapter is missing and otherwise fails at require_golden_run with the message render_offscreen refuses
// with (golden_project still runs).
//
// golden_project checks the staged project itself on the null device, without a software adapter: every committed
// .meta file gets its generated payload and every payload imports under the uuids the .meta file fixes, so a broken
// generator shows as such instead of as a picture drawn with fallback assets.

using namespace conjure;
using namespace conjure::golden_test;
using namespace conjure::testing;

namespace {
    /// <summary>
    /// The asset type an import of 'source' (a payload of the golden project) produces as its primary asset.
    /// </summary>
    [[nodiscard]] std::optional<assets::asset_type_id> primary_type(const std::filesystem::path &source) {
        const std::string name = source.filename().string();
        if (name.ends_with(".gltf")) {
            return assets::asset_type_traits<renderer::model_asset>::id();
        }
        if (name.ends_with(".cmat")) {
            return assets::asset_type_traits<renderer::material_asset>::id();
        }
        if (name.ends_with(".png")) {
            return assets::asset_type_traits<renderer::texture_asset>::id();
        }
        if (name.ends_with(".hdr")) {
            return assets::asset_type_traits<renderer::environment_asset>::id();
        }
        if (name.ends_with(".scene.json")) {
            return assets::asset_type_traits<scene::scene_asset>::id();
        }
        return std::nullopt;
    }

    /// <summary>
    /// Checks that the asset manager of 'engine' knows 'idText' (a uuid from a .meta file) as 'expected'.
    /// </summary>
    void check_imported(headless_engine &engine, std::string_view idText, assets::asset_type_id expected) {
        CAPTURE(idText);
        const std::optional<core::uuid> id = core::uuid::parse(idText);
        REQUIRE(id.has_value());
        const std::optional<assets::asset_type_id> type = engine.context().assets->type_of(*id);
        REQUIRE_MESSAGE(type.has_value(), "the asset was not imported");
        CHECK(*type == expected);
    }
}

TEST_SUITE("golden/scenes") {

    TEST_CASE("golden_project - every committed meta gets its payload and imports under its uuid") {
        temp_directory scratch("golden");
        const std::filesystem::path project = stage_project(scratch.path());

        headless_engine_options options = {};
        options.enablePhysics = false;
        options.enableAudio = false;
        options.projectDirectory = &project;
        headless_engine engine(options);
        REQUIRE(engine.renderer_enabled());   // the renderer subsystem registers the renderer's importers

        const std::vector<std::filesystem::path> metas = committed_metas(project);
        for (const std::filesystem::path &metaPath : metas) {
            std::filesystem::path source = metaPath;
            source.replace_extension();
            CAPTURE(source.generic_string());
            const std::optional<assets::asset_type_id> expected = primary_type(source);
            REQUIRE_MESSAGE(expected.has_value(), "a .meta file of an asset kind the golden project does not use");

            const core::result<core::json::document> meta = core::json::document::parse_file(metaPath);
            CONJURE_REQUIRE_OK(meta);
            check_imported(engine, meta->root()["uuid"].as_string(), *expected);
            for (const core::json::member subAsset : meta->root()["subAssets"].members()) {
                CAPTURE(subAsset.key);
                REQUIRE(subAsset.key.starts_with("mesh/"));
                const assets::asset_type_id meshType = assets::asset_type_traits<renderer::mesh_asset>::id();
                check_imported(engine, subAsset.item.as_string(), meshType);
            }
        }
        // 4 meshes, 22 materials, the sprite texture, the sky and the 10 scenes.
        CHECK(metas.size() == 38);
        for (const std::string &warning : engine.logs().messages(core::log_level::WARN)) {
            CAPTURE(warning);
            CHECK(warning.find("failed to import") == std::string::npos);
        }
    }

    TEST_CASE("golden - pbr_spheres matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 15;
        expected.lights = 1;
        check_scene("pbr_spheres", expected);
    }

    TEST_CASE("golden - ibl_only matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 15;
        expected.environment = true;
        check_scene("ibl_only", expected);
    }

    TEST_CASE("golden - shadows_directional_cascades matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 7;
        expected.lights = 1;
        expected.looseTolerance = true;
        check_scene("shadows_directional_cascades", expected);
    }

    TEST_CASE("golden - shadows_spot_point_soft matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 3;
        expected.lights = 2;
        expected.looseTolerance = true;
        check_scene("shadows_spot_point_soft", expected);
    }

    TEST_CASE("golden - ssao_only matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 3;
        expected.aoDebugView = true;
        expected.looseTolerance = true;
        check_scene("ssao_only", expected);
    }

    TEST_CASE("regression - #260 ssao_only draws the same ambient occlusion after 3 and after 4 frames") {
        // GTAO once rotated its 4x4 dither by the frame index (a sixteenth of a half turn per frame) with no temporal
        // filter to average the cycle, so an unchanged scene and camera drew a different picture every frame. Two
        // consecutive frames are compared: frames 8 apart would not show it, since a half-turn shift only swaps
        // the pass's two slices. ssao_only's exposure is manual, so nothing else in the picture depends on the frame.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        require_golden_run();
        temp_directory scratch("golden");
        const std::filesystem::path project = stage_project(scratch.path());
        const std::string sceneId = scene_uuid(project, "ssao_only");

        golden_options options = {};
        options.backendName = std::string(golden_image::platform_backend_name());
        options.projectDirectory = project;
        options.aoDebugView = true;
        options.settleFrames = 3;
        const core::result<core::image> early = golden_image::render_offscreen(sceneId, options);
        CONJURE_REQUIRE_OK(early);
        options.settleFrames = 4;
        const core::result<core::image> late = golden_image::render_offscreen(sceneId, options);
        CONJURE_REQUIRE_OK(late);

        golden_options exact = {};
        exact.channelTolerance = 0;
        exact.maxMismatchFraction = 0.0f;
        exact.maxMeanAbsoluteError = 0.0f;
        const golden_result verdict = golden_image::compare_images(early.value(), late.value(), exact);
        CHECK_MESSAGE(verdict.passed, verdict.message);
        CHECK(early.value() == late.value());
    }

    TEST_CASE("golden - hdr_bloom_tonemap_aces matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 5;
        check_scene("hdr_bloom_tonemap_aces", expected);
    }

    TEST_CASE("golden - tonemap_reinhard matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 5;
        check_scene("tonemap_reinhard", expected);
    }

    TEST_CASE("golden - tonemap_agx matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 5;
        check_scene("tonemap_agx", expected);
    }

    TEST_CASE("golden - sprites_2d_ortho matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.sprites = 9;
        check_scene("sprites_2d_ortho", expected);
    }

    TEST_CASE("golden - debug_draw matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.meshes = 1;
        expected.lights = 1;
        expected.debugDraw = true;
        check_scene("debug_draw", expected);
    }

    TEST_CASE("golden - framed_hud matches its " CONJURE_GOLDEN_BACKEND " reference") {
        // #329: the project's aspect ratio is square, so the scene (its bloom reaches the picture's edges) and the HUD
        // lie in the middle 360 x 360 of the target, and the rest is black.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        scene_expectation expected = {};
        expected.scene = "hdr_bloom_tonemap_aces";
        expected.meshes = 5;
        expected.framedHud = true;
        check_scene("framed_hud", expected);
    }
}
