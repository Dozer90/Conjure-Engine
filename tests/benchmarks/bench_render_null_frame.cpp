// Renderer scenarios (docs/design/08_testing.md 7.1, 02_renderer.md 10, ARCHITECTURE.md 11 "wave 3"):
// renderer.extract_10k writes 10,000 mesh instances through the public extract API (begin_extract, fill,
// end_extract) and culls them against the view frustum with the job system, half of them behind the
// camera, so extraction plus culling are measured without a frame; renderer.null_frame_10k renders one
// whole frame of the same layout on the null device with a shadow-casting sun, so culling, draw-list
// building, every pass of the graph and the command list submission are measured without a GPU.
// renderer.null_frame_10k_two_views and renderer.null_frame_10k_isolated render the same grid, split over two
// layers, with the sun and four shadow-casting local lights through two views on two targets. In both the first
// view sees every layer and the second only the even half of the grid; the two differ only in the second view's
// ISOLATED_SHADOWS. In two_views both views share one spot/point atlas render a frame, culled with the union of
// their masks; in isolated the atlas is rendered again for the second view from the per-tile candidates of the
// first render. The views draw the same meshes in both, so the difference of the two is what isolation adds to
// such a frame: the second atlas render plus the caster-layer key scan (shadow-atlas design budget 0.15 ms).
// renderer.null_frame_10k_aa is renderer.null_frame_10k with MSAA 4x and FXAA: the difference of the two is the CPU
// cost of anti-aliasing on one view (the two resolve passes, the FXAA pass and the multisampled targets; anti-aliasing
// design 6: within 5 % of renderer.null_frame_10k, at most 15 us per view, no steady-state allocation).

#include "bench_support.h"

#include "conjure/assets/asset_types.h"
#include "conjure/bench/benchmark.h"
#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/renderer/camera.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/shader_library.h"
#include "renderer/culling.h"

#include <array>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::bench;
using namespace conjure::bench::support;

namespace {

    constexpr u32 GRID_SIDE = 100;
    constexpr f32 GRID_SPACING = 2.0f;
    constexpr u32 TARGET_WIDTH = 1280;
    constexpr u32 TARGET_HEIGHT = 720;
    constexpr f32 MIN_VISIBLE_FRACTION = 0.4f;      // the design row says 50 % visible; the grid gives ~half
    constexpr f32 MAX_VISIBLE_FRACTION = 0.6f;
    const math::vec3 CAMERA_EYE = math::vec3(0.0f, 20.0f, 0.0f);
    const math::vec3 CAMERA_TARGET = math::vec3(0.0f, 0.0f, -60.0f);
    constexpr u32 EVEN_LAYER = 1u << 0;              // the two-view scenarios: the meshes with an even index
    constexpr u32 ODD_LAYER = 1u << 1;               // and the meshes with an odd index
    constexpr u32 LOCAL_SHADOW_TILES = 2 + 2 * 6;    // add_local_casters: two spots and two points of six faces

    /// <summary>
    /// A null device, the shader index conjure_shaders built and a headless renderer over them, in
    /// destruction order.
    /// </summary>
    struct headless_renderer {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<rhi::shader_library> shaders = nullptr;
        std::unique_ptr<renderer::renderer> instance = nullptr;
        std::string failure = {};

        headless_renderer() = default;

        ~headless_renderer() {
            instance.reset();
            shaders.reset();
            device.reset();
        }

        headless_renderer(const headless_renderer &) = delete;
        headless_renderer &operator=(const headless_renderer &) = delete;

        /// <summary>
        /// Creates the three objects; on failure 'failure' names the step.
        /// </summary>
        [[nodiscard]] bool create(core::jobs::job_system &jobs) {
            if (shader_directory().empty()) {
                failure = "no shader index: the renderer was built without conjure_shaders";
                return false;
            }
            rhi::device_desc deviceDesc = {};
            deviceDesc.backend = rhi::graphics_backend::NULL_DEVICE;
            core::result<std::unique_ptr<rhi::device>> createdDevice = rhi::device::create(deviceDesc);
            if (!createdDevice.has_value()) {
                failure = "null device: " + createdDevice.get_error().to_string();
                return false;
            }
            device = std::move(createdDevice).value();

            core::result<std::unique_ptr<rhi::shader_library>> opened =
              rhi::shader_library::open(*device, shader_directory());
            if (!opened.has_value()) {
                failure = "shader library: " + opened.get_error().to_string();
                return false;
            }
            shaders = std::move(opened).value();

            renderer::renderer_desc desc = {};
            desc.device = device.get();
            desc.shaders = shaders.get();
            desc.swapchain = nullptr;
            desc.jobs = &jobs;
            desc.enableImGui = false;
            core::result<std::unique_ptr<renderer::renderer>> created = renderer::renderer::create(desc);
            if (!created.has_value()) {
                failure = "renderer: " + created.get_error().to_string();
                return false;
            }
            instance = std::move(created).value();
            return true;
        }
    };

    [[nodiscard]] assets::asset_id bench_asset_id(u64 index) noexcept {
        return assets::asset_id(0xBE4Cu, index + 1);
    }

    /// <summary>
    /// A perspective view from 'eye' towards 'target' into the render target.
    /// </summary>
    [[nodiscard]] renderer::render_view make_view(
      const math::vec3 &eye,
      const math::vec3 &target,
      renderer::render_target_id renderTarget
    ) {
        renderer::render_view view = {};
        view.cameraData.projection = renderer::projection_type::PERSPECTIVE;
        view.cameraData.verticalFovRadians = 1.0472f;
        view.cameraData.nearPlane = 0.1f;
        view.cameraData.farPlane = 500.0f;
        view.viewFromWorld = math::look_at(eye, target, math::vec3(0.0f, 1.0f, 0.0f));
        view.cameraPosition = eye;
        view.target = renderTarget;
        return view;
    }

    /// <summary>
    /// The frustum the renderer culls the view with (renderer.cpp prepare_view: clip_from_view of the
    /// camera at the target's aspect ratio times viewFromWorld).
    /// </summary>
    [[nodiscard]] math::frustum view_frustum(const renderer::render_view &view) {
        const f32 aspect = static_cast<f32>(TARGET_WIDTH) / static_cast<f32>(TARGET_HEIGHT);
        const math::mat4 clipFromView = renderer::clip_from_view(view.cameraData, aspect);
        return renderer::frustum_from_clip(clipFromView * view.viewFromWorld);
    }

    /// <summary>
    /// An orthographic view from the grid's centre straight down -z whose box is wider and taller than the
    /// grid: exactly the instances in front of the camera (the half with z &lt; 0, plus the row straddling
    /// the near plane) pass the frustum, which is the design row's "50 % visible" independent of any field
    /// of view. Nothing is rendered through it: the target is the (absent) swapchain.
    /// </summary>
    [[nodiscard]] renderer::render_view make_half_visible_view() {
        renderer::render_view view =
          make_view(math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f), renderer::render_target_id{});
        view.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
        view.cameraData.orthographicHeight = static_cast<f32>(GRID_SIDE) * GRID_SPACING * 1.5f;
        return view;
    }

    /// <summary>
    /// A grid of unit cubes centred on the camera's position: the half with z &gt; 0 lies behind the camera,
    /// which looks down -z. The perspective view of renderer.null_frame_10k sees about a quarter of them
    /// (its pyramid narrows towards the camera); the orthographic view of renderer.extract_10k exactly the
    /// front half.
    /// </summary>
    void fill_grid(
      renderer::render_scene &scene,
      renderer::gpu_mesh_id mesh,
      renderer::gpu_material_id material,
      const math::aabb &localBounds
    ) {
        const std::span<renderer::mesh_instance> instances = scene.allocate_meshes(GRID_SIDE * GRID_SIDE);
        for (u32 index = 0; index < GRID_SIDE * GRID_SIDE; ++index) {
            const f32 x = (static_cast<f32>(index % GRID_SIDE) - static_cast<f32>(GRID_SIDE) * 0.5f) * GRID_SPACING;
            const f32 z = (static_cast<f32>(index / GRID_SIDE) - static_cast<f32>(GRID_SIDE) * 0.5f) * GRID_SPACING;
            const math::vec3 position(x, 0.0f, z);
            renderer::mesh_instance &instance = instances[index];
            instance.mesh = mesh;
            instance.materials[0] = material;
            instance.worldFromLocal = glm::translate(math::mat4(1.0f), position);
            instance.worldBounds.min = position + localBounds.min;
            instance.worldBounds.max = position + localBounds.max;
            instance.entityId = index + 1;
        }
    }

    /// <summary>
    /// Two shadow-casting spot lights pointing straight down and two shadow-casting point lights, 4 m over the
    /// grid at x = +-6 m, 10 m and 22 m in front of the camera (the atlas measures light importance from the first
    /// view's camera, so lights near it keep their tiles), each with a 512-texel tile request and a 12 m range:
    /// two spot tiles and six cube-face tiles per point light, LOCAL_SHADOW_TILES in the atlas.
    /// </summary>
    void add_local_casters(renderer::render_scene &scene) {
        for (u32 index = 0; index < 4; ++index) {
            renderer::light value = {};
            value.type = (index < 2) ? renderer::light_type::SPOT : renderer::light_type::POINT;
            value.position = math::vec3((index % 2 == 0) ? -6.0f : 6.0f, 4.0f, (index < 2) ? -10.0f : -22.0f);
            value.direction = math::vec3(0.0f, -1.0f, 0.0f);
            value.range = 12.0f;
            value.castsShadows = true;
            value.shadowResolution = 512;
            scene.lights.push_back(value);
        }
    }

    /// <summary>
    /// The body of renderer.null_frame_10k_two_views and renderer.null_frame_10k_isolated: the grid of
    /// renderer.null_frame_10k with the even meshes on EVEN_LAYER and the odd ones on ODD_LAYER, all casting, the
    /// shadowing sun plus add_local_casters, and two views of the camera of renderer.null_frame_10k, each into its
    /// own target. The first view sees every layer and the second only EVEN_LAYER, in both scenarios, so both draw
    /// the same meshes and the scenarios differ only in the atlas. Shared, the second view joins the union of the
    /// shared masks (0b11) and the one atlas render serves both. With 'isolateSecond' it carries ISOLATED_SHADOWS:
    /// its atlas content key (0b01) then differs from the first view's (0b11), so every frame renders the atlas a
    /// second time, from the per-tile candidates of the first render.
    /// Two frames before the measured loop check the layout. A frame that returns an error fails the scenario.
    /// When both succeed but the second frame's stats differ from the scenario's layout (2 views rendered,
    /// LOCAL_SHADOW_TILES atlas tiles allocated, count("shadow_atlas") of 1 shared or 2 isolated), the scenario
    /// skips with a message naming the three counts and does not measure a frame other than the one it names; the
    /// renderer's null-frame unit tests own the verdict on those counts.
    /// A frame that errs in the warm-up or measured loop fails the scenario too. A failed scenario is still
    /// measured: the runner reports a scenario that returns before measure() without skip() as "returned without
    /// measure() or skip()" in place of the reason given to fail().
    /// </summary>
    void measure_two_view_frame(bench_context &context, bool isolateSecond) {
        headless_renderer fixture = {};
        if (!fixture.create(context.jobs())) {
            context.skip(fixture.failure);
            return;
        }
        renderer::renderer &instance = *fixture.instance;

        const renderer::mesh_asset cube = renderer::mesh_asset::unit_cube();
        const renderer::gpu_mesh_id mesh = instance.upload_mesh(bench_asset_id(1), cube);
        const renderer::material_asset material = {};
        const renderer::gpu_material_id opaque = instance.upload_material(bench_asset_id(2), material);

        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(TARGET_WIDTH, TARGET_HEIGHT);
        std::array<renderer::render_target_id, 2> targets = {};
        for (renderer::render_target_id &target : targets) {
            const core::result<renderer::render_target_id> created = instance.create_render_target(targetDesc);
            if (!created.has_value()) {
                context.skip("render target: " + created.get_error().to_string());
                return;
            }
            target = created.value();
        }

        renderer::render_scene scene = {};
        fill_grid(scene, mesh, opaque, cube.bounds());
        for (usize index = 0; index < scene.meshes.size(); ++index) {
            scene.meshes[index].layerMask = (index % 2 == 0) ? EVEN_LAYER : ODD_LAYER;
        }
        scene.views.push_back(make_view(CAMERA_EYE, CAMERA_TARGET, targets[0]));
        renderer::render_view second = make_view(CAMERA_EYE, CAMERA_TARGET, targets[1]);
        second.layerMask = EVEN_LAYER;
        if (isolateSecond) {
            second.flags = renderer::view_flags::ISOLATED_SHADOWS;
        }
        scene.views.push_back(second);
        renderer::light sun = {};
        sun.type = renderer::light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(0.3f, -1.0f, 0.2f));
        sun.intensity = 3.0f;
        sun.castsShadows = true;
        scene.lights.push_back(sun);
        add_local_casters(scene);

        bool layoutRendered = true;
        for (u32 frame = 0; frame < 2; ++frame) {
            ++scene.frameIndex;
            const core::result<void> rendered = instance.render(scene);
            if (!rendered.has_value()) {
                context.fail("a layout frame failed: " + rendered.get_error().to_string());
                layoutRendered = false;
                break;
            }
        }
        if (layoutRendered) {
            const u32 expectedAtlasRenders = isolateSecond ? 2 : 1;
            const renderer::render_stats &stats = instance.stats();
            const u32 atlasRenders = stats.count("shadow_atlas");
            if (stats.viewsRendered != 2 || stats.shadowTilesAllocated != LOCAL_SHADOW_TILES ||
                atlasRenders != expectedAtlasRenders) {
                context.skip(std::format(
                  "the frame is not the scenario's: {} views rendered (2 expected), {} atlas tiles ({} expected), "
                  "{} shadow_atlas passes ({} expected)",
                  stats.viewsRendered,
                  stats.shadowTilesAllocated,
                  LOCAL_SHADOW_TILES,
                  atlasRenders,
                  expectedAtlasRenders
                ));
                return;
            }
        }

        u32 failedFrames = 0;
        context.set_items(GRID_SIDE * GRID_SIDE);
        context.measure([&]() {
            ++scene.frameIndex;
            if (!instance.render(scene).has_value()) {
                ++failedFrames;
            }
        });
        if (failedFrames != 0) {
            context.fail(std::format("{} frame(s) returned an error in the warm-up or measured loop", failedFrames));
        }
    }

    /// <summary>
    /// The body of renderer.null_frame_10k and renderer.null_frame_10k_aa: the grid of renderer.extract_10k with a
    /// shadow-casting sun, through one view into a TARGET_WIDTH x TARGET_HEIGHT target with depth, rendered with
    /// 'antiAliasing'. One frame before the measured loop creates the pipelines of its MSAA sample count and checks
    /// the layout: when it errs the scenario fails; when the frame did not render the view at that sample count with
    /// the anti-aliasing passes it asks for (both resolves under MSAA, fxaa with FXAA), the scenario skips with a
    /// message naming what it rendered, and the renderer's null-frame unit tests own the verdict on that. A frame
    /// that errs in the warm-up or measured loop fails the scenario too (measured all the same, see
    /// measure_two_view_frame).
    /// </summary>
    void measure_one_view_frame(bench_context &context, const renderer::anti_aliasing_settings &antiAliasing) {
        headless_renderer fixture = {};
        if (!fixture.create(context.jobs())) {
            context.skip(fixture.failure);
            return;
        }
        renderer::renderer &instance = *fixture.instance;
        instance.set_anti_aliasing(antiAliasing);

        const renderer::mesh_asset cube = renderer::mesh_asset::unit_cube();
        const renderer::gpu_mesh_id mesh = instance.upload_mesh(bench_asset_id(1), cube);
        const renderer::material_asset material = {};
        const renderer::gpu_material_id opaque = instance.upload_material(bench_asset_id(2), material);

        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(TARGET_WIDTH, TARGET_HEIGHT);
        const core::result<renderer::render_target_id> target = instance.create_render_target(targetDesc);
        if (!target.has_value()) {
            context.skip("render target: " + target.get_error().to_string());
            return;
        }

        renderer::render_scene scene = {};
        scene.views.push_back(make_view(CAMERA_EYE, CAMERA_TARGET, target.value()));
        fill_grid(scene, mesh, opaque, cube.bounds());
        renderer::light sun = {};
        sun.type = renderer::light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(0.3f, -1.0f, 0.2f));
        sun.intensity = 3.0f;
        sun.castsShadows = true;
        scene.lights.push_back(sun);

        ++scene.frameIndex;
        const core::result<void> layoutFrame = instance.render(scene);
        if (!layoutFrame.has_value()) {
            context.fail("the layout frame failed: " + layoutFrame.get_error().to_string());
        } else {
            const renderer::render_stats &stats = instance.stats();
            const bool multisampled = antiAliasing.msaaSampleCount > 1;
            const bool filtered = antiAliasing.post == renderer::post_anti_aliasing::FXAA;
            const bool resolved = stats.executed("msaa_depth_resolve") && stats.executed("msaa_hdr_resolve");
            if (stats.viewsRendered != 1 || stats.msaaSampleCount != antiAliasing.msaaSampleCount ||
                resolved != multisampled || stats.executed("fxaa") != filtered) {
                context.skip(std::format(
                  "the frame is not the scenario's: {} views rendered (1 expected) at {} samples ({} expected), "
                  "resolves {} (expected {}), fxaa {} (expected {})",
                  stats.viewsRendered,
                  stats.msaaSampleCount,
                  antiAliasing.msaaSampleCount,
                  resolved,
                  multisampled,
                  stats.executed("fxaa"),
                  filtered
                ));
                return;
            }
        }

        u32 failedFrames = 0;
        context.set_items(GRID_SIDE * GRID_SIDE);
        context.measure([&]() {
            ++scene.frameIndex;
            if (!instance.render(scene).has_value()) {
                ++failedFrames;
            }
        });
        if (failedFrames != 0) {
            context.fail(std::format("{} frame(s) returned an error in the warm-up or measured loop", failedFrames));
        }
    }
}

CONJURE_BENCHMARK(renderer.extract_10k) {
    headless_renderer fixture = {};
    if (!fixture.create(context.jobs())) {
        context.skip(fixture.failure);
        return;
    }
    renderer::renderer &instance = *fixture.instance;

    const renderer::mesh_asset cube = renderer::mesh_asset::unit_cube();
    const renderer::gpu_mesh_id mesh = instance.upload_mesh(bench_asset_id(1), cube);
    const renderer::material_asset material = {};
    const renderer::gpu_material_id opaque = instance.upload_material(bench_asset_id(2), material);
    const renderer::render_view view = make_half_visible_view();
    const math::frustum frustum = view_frustum(view);
    const renderer::cull_options options = {};
    std::vector<u32> visible = {};
    visible.reserve(GRID_SIDE * GRID_SIDE);
    renderer::cull_scratch cullScratch = {};    // the renderer keeps one per instance; sized on the first cull
    u64 frameIndex = 0;

    // Extraction through the renderer's pair (begin_extract clears the write slot and keeps its capacity),
    // then the culling render() runs first for every view, on the benchmark job system above 2,048 instances.
    auto extractAndCull = [&]() {
        renderer::render_scene &scene = instance.begin_extract();
        scene.frameIndex = ++frameIndex;
        scene.views.push_back(view);
        fill_grid(scene, mesh, opaque, cube.bounds());
        instance.end_extract();
        renderer::cull_instances(scene.meshes, frustum, options, &context.jobs(), cullScratch, visible);
    };
    extractAndCull();
    const f32 visibleFraction = static_cast<f32>(visible.size()) / static_cast<f32>(GRID_SIDE * GRID_SIDE);
    if (visibleFraction < MIN_VISIBLE_FRACTION || visibleFraction > MAX_VISIBLE_FRACTION) {
        context.skip(std::format("the layout is not about 50 % visible: {} of {} instances pass the frustum",
          visible.size(), GRID_SIDE * GRID_SIDE));
        return;
    }

    context.set_items(GRID_SIDE * GRID_SIDE);
    context.measure(extractAndCull);
}

CONJURE_BENCHMARK(renderer.null_frame_10k) {
    measure_one_view_frame(context, renderer::anti_aliasing_settings{});
}

CONJURE_BENCHMARK(renderer.null_frame_10k_aa) {
    measure_one_view_frame(
      context,
      renderer::anti_aliasing_settings{.msaaSampleCount = 4, .post = renderer::post_anti_aliasing::FXAA}
    );
}

CONJURE_BENCHMARK(renderer.null_frame_10k_two_views) {
    measure_two_view_frame(context, false);
}

CONJURE_BENCHMARK(renderer.null_frame_10k_isolated) {
    measure_two_view_frame(context, true);
}

// Two extracted alpha sprays whose depth order changes texture on every quad, in two views.
CONJURE_BENCHMARK(renderer.particle_overlap_4k) {
    headless_renderer fixture = {};
    if (!fixture.create(context.jobs())) {
        context.skip(fixture.failure);
        return;
    }
    auto &instance = *fixture.instance;
    renderer::render_scene scene = {};
    renderer::render_target_desc targetDesc = {};
    targetDesc.size = math::uvec2(TARGET_WIDTH, TARGET_HEIGHT);
    for (u32 i = 0; i < 2; ++i) {
        const auto target = instance.create_render_target(targetDesc);
        if (!target.has_value()) {
            context.skip("render target: " + target.get_error().to_string());
            return;
        }
        const math::vec3 eye(0.0f, 0.0f, i == 0 ? 6.0f : -6.0f);
        scene.views.push_back(make_view(eye, math::vec3(0.0f), target.value()));
    }
    constexpr u32 PER_EMITTER = 2000;
    for (u32 i = 0; i < 2; ++i) {
        const core::rgba8 ink = i == 0 ? core::rgba8{255, 128, 24, 128} : core::rgba8{64, 128, 255, 128};
        const auto texture = instance.upload_texture(
          bench_asset_id(i + 1), renderer::texture_asset::checker(ink, core::rgba8{}, 8, 2)
        );
        if (!texture.is_valid()) {
            context.fail("could not upload the particle texture");
        }
        renderer::particle_group group = {};
        for (u32 j = 0; j < PER_EMITTER; ++j) {
            auto &point = scene.particles.emplace_back();
            point.position.z = static_cast<f32>(j * 2 + i) * 0.001f - 2.0f;
            point.size = 0.5f;
            point.texture = texture;
            point.textureKey = i + 1;
            point.additive = false;
            group.bounds.expand(point.position - math::vec3(0.36f));
            group.bounds.expand(point.position + math::vec3(0.36f));
        }
        group.end = static_cast<u32>(scene.particles.size());
        scene.particleGroups.push_back(group);
    }
    u32 failedFrames = 0;
    context.set_items(PER_EMITTER * 2);
    context.measure([&] {
        ++scene.frameIndex;
        if (!instance.render(scene).has_value() || instance.stats().spritesDrawn != 4 * PER_EMITTER ||
            instance.stats().drawCalls < 4 * PER_EMITTER || instance.stats().particleBindings != 4) {
            ++failedFrames;
        }
    });
    if (failedFrames != 0) {
        context.fail(std::format("{} frame(s) failed to draw the interleaved sprays in both views", failedFrames));
    }
}
