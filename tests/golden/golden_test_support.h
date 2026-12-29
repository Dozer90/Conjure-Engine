#pragma once

// Shared helpers of the golden-image tests (docs/design/08_testing.md 6.2, 3.5): the golden project
// (tests/golden/project) staged into a temporary directory with its asset payloads generated beside the committed
// .meta files (docs/design/02_renderer.md 10: no binary asset in the repository), the SOFTWARE_GPU_ADAPTER probe on
// the platform's golden backend, check_scene, which renders one of the project's scenes on that backend's
// software adapter and compares it with its reference, and what the editor cases (test_golden_editor.cpp) share with
// it: the backend, the shader directory, the checks every golden case starts with and the count of assets a world
// names that are not on the GPU yet.
//
// The committed .meta files fix every uuid, so a scene file names its meshes, materials, texture and environment
// by uuid, and check_scene loads a scene by its own uuid: the scene manager then loads everything the scene
// references before the first frame (asset_manager::load_blocking, dependencies first), and the picture never
// depends on how fast a job worker finishes a load.
//
// The payloads, written by stage_project:
//   meshes/sphere.gltf    a UV sphere of radius 0.5 m, 64 segments by 32 rings
//   meshes/cube.gltf      a 1 m cube (gltf_builder::gltf_test_builder::cube)
//   meshes/plane.gltf     a 40 x 40 m plane in XZ facing +Y
//   meshes/quad.gltf      a 1 m quad in XY facing +Z (gltf_builder::gltf_test_builder::quad)
//   materials/*.cmat      the 15 spheres of pbr_spheres (metallic 0 / 0.5 / 1 down, roughness 0.1 to 1 across),
//                         four emissive materials (strength 1, 4, 16 and 64) and three plain ones
//   textures/sprite.png   32 x 32: a 4-pixel checker inside an opaque circle, transparent outside it
//   environments/sky.hdr  128 x 64 RGBE: a sky gradient over a dark ground, with a small bright sun disc
//
// Every helper is main-thread only and fails the calling case (REQUIRE) on any error.

#include "conjure/testing/golden_image.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/rhi/backend.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::ecs {
    class world;
}

namespace conjure::renderer {
    class renderer;
}

// The golden backend of this platform, as golden_image::platform_backend_name() names it, for the case names: a
// case name is a string literal, so the platform choice is made here (check_scene checks that the two agree).
#if CONJURE_PLATFORM_WINDOWS
    #define CONJURE_GOLDEN_BACKEND "d3d12"
#else
    #define CONJURE_GOLDEN_BACKEND "vulkan"
#endif

namespace conjure::golden_test {

    /// <summary>
    /// What one golden scene must have drawn in the last frame of its render, besides its picture.
    /// </summary>
    struct scene_expectation {
        u32 meshes = 0;                 // mesh renderers extracted; none may lack its GPU mesh
        u32 lights = 0;
        u32 sprites = 0;
        bool environment = false;       // an environment component was extracted
        bool debugDraw = false;         // the scene's system draws lines, a box, a sphere and text every frame
        bool aoDebugView = false;       // render the ambient-occlusion debug view (ssao_only)
        bool looseTolerance = false;    // channel tolerance 8 and 2 % mismatching pixels (shadows_*, ssao_only)
        std::string_view scene = {};    // the scene drawn, when it is not the reference's name
        bool framedHud = false;         // window.aspect_ratio "1:1" and a HUD of plain shapes (framed_hud)
    };

    /// <summary>
    /// The rhi backend golden_image::platform_backend_name() names: D3D12 for "d3d12", VULKAN for "vulkan". The
    /// golden cases create their software device on it, and the SOFTWARE_GPU_ADAPTER probe of this executable tries
    /// its software adapter.
    /// </summary>
    [[nodiscard]] rhi::graphics_backend golden_backend() noexcept;

    /// <summary>
    /// Where conjure_shaders wrote index.json (CONJURE_TEST_SHADER_DIR): the shader library of every golden case.
    /// </summary>
    [[nodiscard]] std::filesystem::path shader_directory();

    /// <summary>
    /// What every golden case requires before it renders: golden_image::platform_backend_name() is the backend the
    /// case name carries (CONJURE_GOLDEN_BACKEND), golden images are enabled in this build
    /// (environment().goldenEnabled, CONJURE_TEST_GOLDEN_IMAGES; the case fails with the message render_offscreen
    /// refuses with otherwise) and conjure_shaders wrote its index.json into shader_directory().
    /// </summary>
    void require_golden_run();

    /// <summary>
    /// Counts the meshes, material slots, sprite textures and environments that the components of 'world' name and
    /// 'instance' has not uploaded: the extraction skips such a mesh and draws the others with a fallback, which no
    /// extraction counter reports for the materials, the textures and the environment. 0 once every asset a scene
    /// names is on the GPU.
    /// </summary>
    [[nodiscard]] u32 unresolved_assets(ecs::world &world, const renderer::renderer &instance);

    /// <summary>
    /// Copies tests/golden/project into 'destination' (an existing, empty directory, usually a temp_directory)
    /// and writes every asset payload beside its committed .meta file, then checks that each .meta file has its
    /// payload and each payload its .meta file. Returns 'destination', the project root.
    /// </summary>
    [[nodiscard]] std::filesystem::path stage_project(const std::filesystem::path &destination);

    /// <summary>
    /// Gives a staged project a square game picture and a screen with corner markers and an oversized bottom strip.
    /// </summary>
    void stage_framed_hud(const std::filesystem::path &project);

    /// <summary>
    /// Every regular *.meta file under <projectDirectory>/assets, at any depth, sorted by path so the order is the
    /// same on every platform and file system: the committed .meta files of a staged project, whose payload is the
    /// same path without the .meta extension. stage_project pairs them with the payloads it wrote, and golden_project
    /// imports each of them.
    /// </summary>
    [[nodiscard]] std::vector<std::filesystem::path> committed_metas(const std::filesystem::path &projectDirectory);

    /// <summary>
    /// The uuid of a scene of the staged project, as its committed .meta file fixes it, in the canonical text
    /// form headless_engine::load_scene takes.
    /// </summary>
    [[nodiscard]] std::string scene_uuid(const std::filesystem::path &projectDirectory, std::string_view sceneName);

    /// <summary>
    /// Renders scenes/<sceneName>.scene.json (or the one 'expected' names) of a freshly staged project through
    /// golden_image::render_offscreen on the software adapter of golden_image::platform_backend_name() (640 x 360,
    /// the golden_options defaults otherwise), checks the renderer's counts of the last frame against 'expected'
    /// (every material, texture and environment the scene names uploaded as well) and compares the picture with
    /// reference/<sceneName>/<backend>.jxl. Call it after CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER).
    /// </summary>
    void check_scene(std::string_view sceneName, const scene_expectation &expected);
}
