#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "renderer_test_support.h"

#include "renderer/culling.h"
#include "renderer/frame_resources.h"
#include "renderer/particle_batch.h"
#include "renderer/passes/passes.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/rhi_error.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The whole frame on the null device (docs/design/02_renderer.md 10 "test_renderer_null_frame"):
// 10k instances, 64 lights with shadow casters, every pass of the graph, the view flags that cull
// passes, sprites, debug lines, the environment, blended materials, the blit for non-sRGB targets, a view's
// own settings groups, the ambient-occlusion debug view and the graph under MSAA and FXAA.
// The null device records what was submitted (null_device_stats), the renderer what it did
// (render_stats). The allocation gates at the end are the test counterparts of the benchmark rows
// renderer.null_frame_10k and renderer.extract_10k (08_testing.md 7.1, allocs 0): after two warm-up
// frames nothing in the frame, the extraction or the cull may touch the heap.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::renderer_support;

namespace {

    struct scene_assets {
        gpu_mesh_id cube = {};
        gpu_mesh_id sphere = {};
        gpu_material_id opaque = {};
        gpu_material_id masked = {};
        gpu_material_id blended = {};
        gpu_texture_id texture = {};
        gpu_environment_id environment = {};
        math::aabb cubeBounds = {};
        math::aabb sphereBounds = {};
    };

    [[nodiscard]] scene_assets upload_assets(renderer_type &instance) {
        scene_assets assets = {};
        const mesh_asset cube = mesh_asset::unit_cube();
        const mesh_asset sphere = mesh_asset::uv_sphere(0.5f, 8, 16);
        assets.cube = instance.upload_mesh(test_asset_id(1), cube);
        assets.sphere = instance.upload_mesh(test_asset_id(2), sphere);
        assets.cubeBounds = cube.bounds();
        assets.sphereBounds = sphere.bounds();
        assets.texture = instance.upload_texture(
          test_asset_id(3),
          texture_asset::checker(core::rgba8{}, core::rgba8{255, 255, 255, 255}, 8, 2)
        );
        material_asset opaque = {};
        opaque.desc().textures[0] = assets::asset_ref<texture_asset>(test_asset_id(3));
        assets.opaque = instance.upload_material(test_asset_id(4), opaque);
        material_asset masked = {};
        masked.desc().alphaMode = alpha_mode::MASK;
        masked.desc().doubleSided = true;
        assets.masked = instance.upload_material(test_asset_id(5), masked);
        material_asset blended = {};
        blended.desc().alphaMode = alpha_mode::BLEND;
        blended.desc().baseColourFactor.w = 0.5f;
        assets.blended = instance.upload_material(test_asset_id(6), blended);
        assets.environment = instance.upload_environment(
          test_asset_id(7),
          environment_asset::uniform(math::vec3(0.4f), 8)
        );
        return assets;
    }

    /// <summary>
    /// 10 000 cubes on a 100 x 100 grid in front of the camera, a quarter of them masked.
    /// </summary>
    void fill_grid(render_scene &scene, const scene_assets &assets, u32 side = 100) {
        const std::span<mesh_instance> instances = scene.allocate_meshes(side * side);
        for (u32 index = 0; index < side * side; ++index) {
            const f32 x = (static_cast<f32>(index % side) - static_cast<f32>(side) * 0.5f) * 2.0f;
            const f32 z = -(static_cast<f32>(index / side) * 2.0f) - 2.0f;
            instances[index] = instance_at(
              assets.cube,
              (index % 4 == 0) ? assets.masked : assets.opaque,
              math::vec3(x, 0.0f, z),
              assets.cubeBounds
            );
            instances[index].entityId = index;
        }
    }

    [[nodiscard]] light sun_light(bool shadows) {
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(0.3f, -1.0f, 0.2f));
        sun.intensity = 3.0f;
        sun.castsShadows = shadows;
        return sun;
    }

    void add_local_lights(render_scene &scene, u32 count, u32 shadowCasters) {
        for (u32 index = 0; index < count; ++index) {
            light value = {};
            value.type = (index % 3 == 0) ? light_type::SPOT : light_type::POINT;
            value.position = math::vec3(
              static_cast<f32>(index % 8) * 4.0f - 16.0f,
              2.0f,
              -static_cast<f32>(index / 8) * 6.0f - 4.0f
            );
            value.range = 8.0f;
            value.castsShadows = index < shadowCasters;
            value.shadowResolution = (index % 2 == 0) ? 512 : 256;
            scene.lights.push_back(value);
        }
    }

    [[nodiscard]] render_view grid_view(render_target_id target) {
        return look_at_view(math::vec3(0.0f, 30.0f, 20.0f), math::vec3(0.0f, 0.0f, -80.0f), target);
    }

    /// <summary>
    /// An untextured world sprite of 1 x 1 m that faces along Z.
    /// </summary>
    [[nodiscard]] sprite world_sprite_at(const math::vec3 &position) {
        sprite value = {};
        value.worldFromLocal = glm::translate(math::mat4(1.0f), position);
        return value;
    }

    /// <summary>
    /// A job system with the environment's worker count, stopped with the case, for the [parallel]
    /// allocation gates (the renderer culling and filling on jobs).
    /// </summary>
    struct worker_jobs {
        core::jobs::job_system system = {};

        worker_jobs() {
            core::jobs::job_system_desc desc = {};
            desc.workerCount = environment().jobThreadCount;
            CONJURE_REQUIRE_OK(system.start(desc));
        }

        ~worker_jobs() {
            system.stop();
        }

        worker_jobs(const worker_jobs &) = delete;
        worker_jobs &operator=(const worker_jobs &) = delete;
    };

    /// <summary>
    /// Renders 'count' frames and returns the number that succeeded, so the gate statement itself
    /// stays free of doctest's (allocating) assertion machinery.
    /// </summary>
    [[nodiscard]] u32 render_frames(renderer_type &instance, render_scene &scene, u32 count) {
        u32 rendered = 0;
        for (u32 frame = 0; frame < count; ++frame) {
            ++scene.frameIndex;
            if (instance.render(scene).has_value()) {
                ++rendered;
            }
        }
        return rendered;
    }

    /// <summary>
    /// The frustum the renderer culls a view with (prepare_view: clip_from_view at the target's aspect
    /// ratio times viewFromWorld).
    /// </summary>
    [[nodiscard]] math::frustum frustum_of(const render_view &view, math::uvec2 targetSize) {
        const f32 aspect = static_cast<f32>(targetSize.x) / static_cast<f32>(targetSize.y);
        return frustum_from_clip(clip_from_view(view.cameraData, aspect) * view.viewFromWorld);
    }

    /// <summary>
    /// Adds the views of an allocation gate to a scene filled with the grid, all on 'target', and puts the
    /// meshes on the layers those views select.
    /// </summary>
    using gate_views = void (*)(render_scene &scene, render_target_id target);

    /// <summary>
    /// The gate of renderer.null_frame_10k: one view of every layer.
    /// </summary>
    void one_grid_view(render_scene &scene, render_target_id target) {
        scene.views.push_back(grid_view(target));
    }

    /// <summary>
    /// A shared view of every layer, then an isolated view of layer 1 << 1, which holds the odd meshes (the
    /// even ones stay on layer 1 << 0). Their atlas keys differ (0b11 and 0b10), so every frame renders the
    /// atlas twice, the second time from the candidates of the first.
    /// </summary>
    void shared_and_isolated_grid_views(render_scene &scene, render_target_id target) {
        for (usize index = 1; index < scene.meshes.size(); index += 2) {
            scene.meshes[index].layerMask = 1u << 1;
        }
        scene.views.push_back(grid_view(target));
        render_view isolated = grid_view(target);
        isolated.layerMask = 1u << 1;
        isolated.flags = view_flags::ISOLATED_SHADOWS;
        scene.views.push_back(isolated);
    }

    /// <summary>
    /// The allocation gate of renderer.null_frame_10k (08_testing.md 7.1, allocs 0) over a scene that
    /// also exercises the atlas, the environment and every post-process pass: the first two frames
    /// size the view states, draw regions, graph entries, cull scratch, atlas candidates and null device
    /// trackers; from then on the whole frame, device bookkeeping included, stays off the heap. Shared by the
    /// serial cases and the [parallel] ones (culling and the instance fill on 'jobs'), with the views
    /// 'addViews' sets up, which render the atlas 'atlasRenders' times a frame, under 'antiAliasing' (the first
    /// frame also creates the pipelines of its MSAA sample count). The raw null device keeps NVRHI's validation
    /// layer, whose own bookkeeping is not under test, out of the measurement.
    /// </summary>
    void check_frame_allocation_gate(
      core::jobs::job_system *jobs,
      gate_views addViews,
      u32 atlasRenders,
      const anti_aliasing_settings &antiAliasing = {}
    ) {
        log_capture logs = {};
        headless_renderer fixture = make_raw_headless_renderer(jobs);
        fixture->set_anti_aliasing(antiAliasing);
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(320, 180));
        render_scene scene = {};
        fill_grid(scene, assets);
        addViews(scene, target);
        scene.lights.push_back(sun_light(true));
        add_local_lights(scene, 63, 4);
        scene.environment.environment = assets.environment;

        CHECK(render_frames(*fixture, scene, 2) == 2);
        CHECK(fixture->stats().instancesDrawn > 0);
        CHECK(fixture->stats().shadowTilesAllocated == 4 + 2 * 5);
        CHECK(fixture->stats().uploadsCompleted == 0);

        u32 rendered = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(rendered = render_frames(*fixture, scene, 8));
        CHECK(rendered == 8);
        CHECK(fixture->frame_count() == 10);
        CHECK(fixture->stats().instancesDrawn > 0);
        CHECK(fixture->stats().shadowTilesAllocated == 4 + 2 * 5);
        CHECK(fixture->stats().count("shadow_atlas") == atlasRenders);
        CHECK(fixture->stats().executed("forward_opaque"));
        CHECK(fixture->stats().executed("tonemap"));
        CHECK(fixture->stats().transientTexturesCreated == 0);
        CHECK(fixture->stats().msaaSampleCount == antiAliasing.msaaSampleCount);
        const bool multisampled = antiAliasing.msaaSampleCount > 1;
        CHECK(fixture->stats().executed("msaa_depth_resolve") == multisampled);
        CHECK(fixture->stats().executed("msaa_hdr_resolve") == multisampled);
        CHECK(fixture->stats().executed("fxaa") == (antiAliasing.post == post_anti_aliasing::FXAA));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    /// <summary>
    /// A Post Process Volume that reaches one metre to each side of 'centre' and fades over two more.
    /// </summary>
    [[nodiscard]] post_process_shape volume_at(const math::vec3 &centre) {
        post_process_shape shape = {};
        shape.centre = centre;
        shape.halfSize = math::vec3(1.0f);
        shape.fadeDistance = 2.0f;
        return shape;
    }

    /// <summary>
    /// The allocation gate of renderer.extract_10k: the pair's write slot keeps its capacity across
    /// begin_extract / end_extract and the cull works in a persistent cull_scratch (on 'jobs' when
    /// given, which is the [parallel] case).
    /// </summary>
    void check_extract_allocation_gate(core::jobs::job_system *jobs) {
        headless_renderer fixture = make_raw_headless_renderer(jobs);
        const scene_assets assets = upload_assets(*fixture);
        const math::uvec2 targetSize(320, 180);
        const render_target_id target = make_target(*fixture, targetSize);
        const render_view view = grid_view(target);
        const math::frustum frustum = frustum_of(view, targetSize);
        const cull_options options = {};
        cull_scratch scratch = {};
        std::vector<u32> visible = {};

        const auto extractAndCull = [&]() {
            render_scene &scene = fixture->begin_extract();
            ++scene.frameIndex;
            scene.views.push_back(view);
            fill_grid(scene, assets);
            fixture->end_extract();
            cull_instances(scene.meshes, frustum, options, jobs, scratch, visible);
        };
        extractAndCull();
        extractAndCull();
        const usize visibleCount = visible.size();
        CHECK(visibleCount > 0);
        CHECK(visibleCount < 10000);

        CONJURE_CHECK_NO_ALLOCATIONS(for (u32 frame = 0; frame < 8; ++frame) { extractAndCull(); });
        CHECK(visible.size() == visibleCount);
        CHECK(fixture->begin_extract().meshes.empty());   // begin_extract clears the write slot
        fixture->end_extract();
    }

    /// <summary>
    /// A shadow-casting light with 'intensity' at 'position' and an entity id of its own (a stable
    /// atlas key), for the importance-order cases.
    /// </summary>
    [[nodiscard]] light caster_light(light_type type, const math::vec3 &position, f32 intensity, u32 entityId) {
        light value = {};
        value.type = type;
        value.position = position;
        value.intensity = intensity;
        value.range = 8.0f;
        value.castsShadows = true;
        value.shadowResolution = 256;
        value.entityId = entityId;
        return value;
    }

    /// <summary>
    /// The passes the view at 'viewOrdinal' (among the views drawn, in scene order) executed in the last
    /// frame: every view's graph ends with its tonemap and the fxaa, screen sprites and blit that may follow it.
    /// </summary>
    [[nodiscard]] std::vector<std::string_view> view_passes(const render_stats &stats, u32 viewOrdinal) {
        std::vector<std::string_view> passes = {};
        u32 ordinal = 0;
        bool afterTonemap = false;
        for (const char *name : stats.passNames) {
            const std::string_view pass = name;
            const bool tail = pass == "fxaa" || pass == "screen_sprites" || pass == "blit";
            if (afterTonemap && !tail) {
                ++ordinal;
                afterTonemap = false;
            }
            if (ordinal == viewOrdinal) {
                passes.push_back(pass);
            }
            afterTonemap = afterTonemap || pass == "tonemap";
        }
        return passes;
    }

    /// <summary>
    /// True when 'pass' is among 'passes'.
    /// </summary>
    [[nodiscard]] bool ran(const std::vector<std::string_view> &passes, std::string_view pass) {
        return std::find(passes.begin(), passes.end(), pass) != passes.end();
    }

    // The two caster layers of the isolated-shadow cases, and a layer that holds only meshes that cast no shadow.
    constexpr u32 LAYER_A = 1u << 1;
    constexpr u32 LAYER_B = 1u << 2;
    constexpr u32 LAYER_NO_CASTERS = 1u << 3;

    /// <summary>
    /// The grid view with its own layer mask and flags.
    /// </summary>
    [[nodiscard]] render_view layered_view(render_target_id target, u32 layerMask, view_flags flags) {
        render_view view = grid_view(target);
        view.layerMask = layerMask;
        view.flags = flags;
        return view;
    }

    /// <summary>
    /// What a frame did with the shadow atlas.
    /// </summary>
    struct atlas_frame {
        u32 atlasRenders = 0;       // shadow_atlas passes recorded
        u32 instancesDrawn = 0;     // by every pass of every view, the atlas passes included
    };

    /// <summary>
    /// Renders one frame of 'scene' with exactly 'views', in that order.
    /// </summary>
    [[nodiscard]] atlas_frame render_views(
      renderer_type &instance,
      render_scene &scene,
      std::vector<render_view> views
    ) {
        scene.views = std::move(views);
        ++scene.frameIndex;
        CONJURE_REQUIRE_OK(instance.render(scene));
        atlas_frame frame = {};
        frame.atlasRenders = instance.stats().count("shadow_atlas");
        frame.instancesDrawn = instance.stats().instancesDrawn;
        return frame;
    }

    /// <summary>
    /// The scene of the F377 regression: a 4 x 4 grid, every mesh a caster on LAYER_A, and one shadow-casting
    /// point light over it (six atlas tiles).
    /// </summary>
    void fill_caster_scene(render_scene &scene, const scene_assets &assets) {
        fill_grid(scene, assets, 4);
        for (mesh_instance &instance : scene.meshes) {
            instance.layerMask = LAYER_A;
        }
        scene.lights.push_back(caster_light(light_type::POINT, math::vec3(0.0f, 2.0f, -4.0f), 10.0f, 1));
    }

    /// <summary>
    /// The caster scene with every other mesh moved to LAYER_NO_CASTERS and casting no shadow: the casters stay
    /// on LAYER_A, so a mask with or without LAYER_NO_CASTERS culls the same atlas casters.
    /// </summary>
    void fill_mixed_caster_scene(render_scene &scene, const scene_assets &assets) {
        fill_caster_scene(scene, assets);
        for (usize index = 1; index < scene.meshes.size(); index += 2) {
            scene.meshes[index].layerMask = LAYER_NO_CASTERS;
            scene.meshes[index].castsShadows = false;
        }
    }

    /// <summary>
    /// The repeat-render check, on 'jobs' when given: a 100 x 100 grid whose casters lie on LAYER_A, LAYER_B or
    /// both, every seventh mesh not casting, under two spot and two point shadow casters (14 tiles). A frame
    /// whose views have different atlas keys draws, render for render, what frames of each view alone draw,
    /// so the renders after the first, filtered from its candidates, cull exactly as a direct cull does.
    /// </summary>
    void check_repeat_atlas_renders(core::jobs::job_system *jobs) {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(false, jobs);
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        fill_grid(scene, assets);
        const std::array<u32, 3> layers = {LAYER_A, LAYER_B, LAYER_A | LAYER_B};
        for (usize index = 0; index < scene.meshes.size(); ++index) {
            scene.meshes[index].layerMask = layers[index % layers.size()];
            scene.meshes[index].castsShadows = index % 7 != 0;
        }
        add_local_lights(scene, 4, 4);
        const render_view isolatedA = layered_view(target, LAYER_A, view_flags::ISOLATED_SHADOWS);
        const render_view isolatedB = layered_view(target, LAYER_B, view_flags::ISOLATED_SHADOWS);
        const render_view sharedB = layered_view(target, LAYER_B, view_flags::NONE);

        const atlas_frame aloneA = render_views(*fixture, scene, {isolatedA});
        CHECK(fixture->stats().shadowTilesAllocated == 14);
        const atlas_frame aloneB = render_views(*fixture, scene, {isolatedB});
        const atlas_frame aloneSharedB = render_views(*fixture, scene, {sharedB});
        // The scene has no sun, so a view drawn without shadows differs from the shadowed one by its atlas
        // draws alone. These checks keep each key's atlas render drawing casters; the sums below would also
        // hold with every atlas render empty.
        const render_view skippingA = layered_view(target, LAYER_A, view_flags::SKIP_SHADOWS);
        const render_view skippingB = layered_view(target, LAYER_B, view_flags::SKIP_SHADOWS);
        const atlas_frame unshadowedA = render_views(*fixture, scene, {skippingA});
        const atlas_frame unshadowedB = render_views(*fixture, scene, {skippingB});
        CHECK(aloneA.atlasRenders == 1);
        CHECK(unshadowedA.atlasRenders == 0);
        CHECK(aloneA.instancesDrawn > unshadowedA.instancesDrawn);
        CHECK(aloneB.instancesDrawn > unshadowedB.instancesDrawn);
        CHECK(aloneSharedB.instancesDrawn == aloneB.instancesDrawn);

        SUBCASE("an isolated view then a shared one") {
            const atlas_frame frame = render_views(*fixture, scene, {isolatedA, sharedB});
            CHECK(frame.atlasRenders == 2);
            CHECK(frame.instancesDrawn == aloneA.instancesDrawn + aloneSharedB.instancesDrawn);
        }
        SUBCASE("three isolated views whose keys alternate") {
            const atlas_frame frame = render_views(*fixture, scene, {isolatedA, isolatedB, isolatedA});
            CHECK(frame.atlasRenders == 3);
            CHECK(frame.instancesDrawn == 2 * aloneA.instancesDrawn + aloneB.instancesDrawn);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    /// <summary>
    /// Fills a scene with which a lit view's graph runs every pass it has: the 10 x 10 grid with a blended sphere
    /// among it, the shadowing sun and three local lights (one a shadow caster), the environment, a world and a
    /// screen sprite and a debug line. The caller adds the view, with DRAW_DEBUG for the debug lines.
    /// </summary>
    void fill_every_pass_scene(render_scene &scene, const scene_assets &assets) {
        fill_grid(scene, assets, 10);
        scene.meshes.push_back(
          instance_at(assets.sphere, assets.blended, math::vec3(0.0f, 2.0f, -20.0f), assets.sphereBounds)
        );
        scene.lights.push_back(sun_light(true));
        add_local_lights(scene, 3, 1);
        scene.environment.environment = assets.environment;
        for (const sprite_space space : {sprite_space::WORLD, sprite_space::SCREEN}) {
            sprite value = {};
            value.texture = assets.texture;
            value.space = space;
            value.size = math::vec2(32.0f);
            scene.sprites.push_back(value);
        }
        scene.debugDraw.line(math::vec3(0.0f), math::vec3(1.0f), math::vec4(1.0f));
    }

    /// <summary>
    /// The passes the last frame executed, in order.
    /// </summary>
    [[nodiscard]] std::vector<std::string_view> executed_passes(const render_stats &stats) {
        return std::vector<std::string_view>(stats.passNames.begin(), stats.passNames.end());
    }

    /// <summary>
    /// 'passes' with 'pass' inserted right after the first 'after', which the case requires to be there.
    /// </summary>
    [[nodiscard]] std::vector<std::string_view> with_pass_after(
      std::vector<std::string_view> passes,
      std::string_view after,
      std::string_view pass
    ) {
        const auto position = std::find(passes.begin(), passes.end(), after);
        REQUIRE(position != passes.end());
        passes.insert(position + 1, pass);
        return passes;
    }
}

TEST_SUITE("renderer/null_frame") {

    TEST_CASE("null_frame - only an odd number of reflected parents splits the cube draw in depth and colour") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(-1, 0, 0), assets.cubeBounds));
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(1, 0, 0), assets.cubeBounds));
        const math::mat4 local = scene.meshes[1].worldFromLocal;
        // Swapping X and Y reflects across the diagonal. Both parents keep the cube's local bounds.
        math::mat4 parent(1.0f);
        parent[0] = math::vec4(0, 1, 0, 0);
        parent[1] = math::vec4(1, 0, 0, 0);
        const u32 startup = graphics_pipelines_created(*fixture.device);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 draws = fixture->stats().drawCalls;
        scene.meshes[1].worldFromLocal = local * parent * parent;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls == draws);
        CHECK(graphics_pipelines_created(*fixture.device) == startup);
        scene.meshes[1].worldFromLocal = local * parent;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls == draws + 2);
        CHECK(graphics_pipelines_created(*fixture.device) == startup + 7);
        scene.meshes[0].worldFromLocal *= parent;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls == draws);
        CHECK(graphics_pipelines_created(*fixture.device) == startup + 7);
    }

    TEST_CASE("null_frame - a refused mirrored MSAA pipeline falls back before recording any draws") {
        log_capture logs = {};
        logs.allow_errors();
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(0), assets.cubeBounds));
        scene.antiAliasing.msaaSampleCount = 4;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        REQUIRE(fixture->stats().msaaSampleCount == 4);
        scene.meshes[0].worldFromLocal[0] *= -1.0f;
        fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE, 2);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().msaaSampleCount == 2);
        CHECK(fixture->stats().instancesDrawn > 0);
        CHECK(logs.contains(core::log_level::ERR, "mirrored pipeline"));
        CHECK(warning_count(logs, "ordinary winding") == 0);
        CHECK((fixture->supported_msaa_sample_counts() & 4u) == 0);
    }

    TEST_CASE("null_frame - a refused single-sample reflection keeps ordinary winding in every view and shadow") {
        log_capture logs = {};
        logs.allow_errors();
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        render_scene scene = {};
        for (u32 index = 0; index < 2; ++index) {
            const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
            scene.views.push_back(look_at_view(math::vec3(0, 0, 5), math::vec3(0), target));
        }
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(-1, 0, 0), assets.cubeBounds));
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(1, 0, 0), assets.cubeBounds));
        scene.lights.push_back(sun_light(true));
        light point = {};
        point.type = light_type::POINT;
        point.position = math::vec3(0, 0, 3);
        point.range = 10.0f;
        point.castsShadows = true;
        scene.lights.push_back(point);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 draws = fixture->stats().drawCalls;
        const u32 instances = fixture->stats().instancesDrawn;
        REQUIRE(instances > 0);
        REQUIRE(fixture->stats().count("shadow_atlas") == 1);
        scene.meshes[1].worldFromLocal[0] *= -1.0f;
        fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE, 6);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(error_count(logs, "null_fault::GRAPHICS_PIPELINE") == 1);
        CHECK(warning_count(logs, "ordinary winding") == 1);
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK(fixture->stats().msaaSampleCount == 1);
        CHECK(fixture->stats().drawCalls == draws);
        CHECK(fixture->stats().instancesDrawn == instances);
        CHECK(fixture->stats().count("shadow_atlas") == 1);
        CHECK(logs.count(core::log_level::ERR) == 1);

        fixture.device->simulate_device_loss();
        CONJURE_CHECK_ERROR(fixture->render(scene), rhi::rhi_error::DEVICE_LOST);
        CHECK(logs.contains(core::log_level::ERR, "device lost"));
    }

    TEST_CASE("null_frame - mirrored winding retries after sixty frames and warns again only after recovery") {
        log_capture logs = {};
        logs.allow_errors();
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0, 0, 5), math::vec3(0), target));
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(-1, 0, 0), assets.cubeBounds));
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(1, 0, 0), assets.cubeBounds));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 draws = fixture->stats().drawCalls;
        scene.meshes[1].worldFromLocal[0] *= -1.0f;
        const auto refuse = [&](u32 errors, u32 warnings) {
            fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE);
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().drawCalls == draws);
            CHECK(error_count(logs, "null_fault::GRAPHICS_PIPELINE") == errors);
            CHECK(warning_count(logs, "ordinary winding") == warnings);
        };
        const auto cooldown = [&](u32 elapsed) {
            for (u32 frame = elapsed + 1; frame < 60; ++frame) {
                CONJURE_REQUIRE_OK(fixture->render(scene));
                CHECK(fixture->stats().drawCalls == draws);
            }
        };
        refuse(1, 1);
        cooldown(0);
        refuse(2, 1);
        SUBCASE("the next single-sample retry restores the depth and colour split") {
            cooldown(0);
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().drawCalls == draws + 2);
            CHECK(warning_count(logs, "ordinary winding") == 1);
        }
        SUBCASE("a successful mirrored MSAA frame rearms the single-sample warning") {
            scene.antiAliasing.msaaSampleCount = 2;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            REQUIRE(fixture->stats().msaaSampleCount == 2);
            scene.antiAliasing.msaaSampleCount = 1;
            cooldown(1);
            refuse(3, 2);
        }
    }

    TEST_CASE("null_frame - only a view with matching selection members draws a single outline mask") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        render_scene scene = {};
        for (u32 index = 0; index < 2; ++index) {
            const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
            scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        }
        for (u32 index = 0; index < 1000; ++index) {
            const f32 x = (static_cast<f32>(index % 40) - 19.5f) * 0.1f;
            const f32 y = (static_cast<f32>(index / 40) - 12.0f) * 0.1f;
            const math::vec3 position(x, y, 0.0f);
            mesh_instance item = instance_at(assets.cube, assets.opaque, position, assets.cubeBounds, 0.08f);
            item.entityId = index;
            item.entityGeneration = 7;
            scene.meshes.push_back(item);
        }
        const auto frame = [&](u32 expectedPasses, u32 extraDraws) {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const render_stats &stats = fixture->stats();
            REQUIRE(stats.views.size() == 2);
            CHECK(stats.count("selection_mask") == expectedPasses);
            CHECK(stats.count("selection_edge") == expectedPasses);
            CHECK(stats.views[0].drawCalls == stats.views[1].drawCalls + extraDraws);
        };
        const u32 startup = graphics_pipelines_created(*fixture.device);
        frame(0, 0);
        scene.views[0].outline = std::make_shared<selection_outline>();
        frame(0, 0);
        CHECK(graphics_pipelines_created(*fixture.device) == startup);
        auto selection = std::make_shared<selection_outline>();
        selection->members.push_back(outline_member{1, 1, 6});   // an entity replaced in the same slot
        scene.views[0].outline = selection;
        frame(0, 0);
        selection->members.clear();
        for (u32 index = 0; index < 1000; ++index) {
            selection->members.push_back(outline_member{index, index + 1, 7});
        }
        frame(1, 2);   // all groups share one instance draw, plus the contour
        for (outline_member &member : selection->members) {
            member.group = 1;
        }
        frame(1, 2);
        CHECK(graphics_pipelines_created(*fixture.device) == startup + 3);
        scene.views[0].outline.reset();
        frame(0, 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - the outline keeps four samples through 4K within device limits") {
        render_scene scene = {};
        scene.sprites.emplace_back().entityId = 1;
        sprite_batcher sprites = {};
        sprites.build(scene.sprites);
        auto selection = std::make_shared<selection_outline>();
        selection->members = {{1, 1}};
        render_view view = {};
        view.outline = selection;
        const auto samples = [&](u32 width, u32 height, u32 limit) {
            frame_view_state frame = {};
            frame.view = &view;
            frame.viewport = math::urect{0, 0, width, height};
            prepare_selection(frame, scene, {}, {}, sprites, math::mat4(1.0f), limit);
            REQUIRE_FALSE(frame.selection.bounds.is_empty());
            return frame.selection.samplesPerAxis;
        };
        CHECK(samples(3840, 2160, 7680) == 2);
        CHECK(samples(2160, 3840, 7680) == 2);
        CHECK(samples(3840, 2160, 7679) == 1);
        CHECK(samples(2160, 3840, 7679) == 1);
        CHECK(samples(3840, 2161, 16384) == 1);
    }

    TEST_CASE("null_frame - each selected volume on screen is one draw, with no mask and only in its own view") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        render_scene scene = {};
        for (u32 index = 0; index < 2; ++index) {
            const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
            scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f), target));
        }
        auto selection = std::make_shared<selection_outline>();
        scene.views[0].outline = selection;
        const auto frame = [&](u32 masks, u32 edges, u32 extraDraws) {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const render_stats &stats = fixture->stats();
            REQUIRE(stats.views.size() == 2);
            CHECK(stats.count("selection_mask") == masks);
            CHECK(stats.count("selection_edge") == edges);
            CHECK(stats.views[0].drawCalls == stats.views[1].drawCalls + extraDraws);
        };
        frame(0, 0, 0);
        // Without any opaque mesh there is no depth to compare with, which is not an error.
        selection->volumes.push_back(volume_at(math::vec3(0.0f)));
        frame(0, 1, 1);
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(0.0f), assets.cubeBounds));
        scene.meshes.front().entityId = 1;
        frame(0, 1, 1);
        selection->volumes.push_back(volume_at(math::vec3(2.0f, 0.0f, 0.0f)));
        selection->volumes.push_back(volume_at(math::vec3(0.0f, 2.0f, -3.0f)));
        frame(0, 1, 3);
        selection->volumes[1].centre.x = 200.0f;   // out of the picture
        frame(0, 1, 2);
        // The outline of a selected mesh adds its mask and its contour to the same pass.
        selection->members = {{1, 1}};
        frame(1, 1, 4);
        selection->volumes.clear();
        frame(1, 1, 2);
        scene.views[0].outline.reset();
        frame(0, 0, 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - the tint leaves as the camera enters a volume, and is gone inside") {
        const auto shape = volume_at(math::vec3(0.0f));   // reaches 1 m to each side and fades over 2 m
        const auto selection = std::make_shared<selection_outline>();
        selection->volumes.push_back(shape);
        const render_scene scene = {};
        const sprite_batcher sprites = {};
        render_view view = {};
        view.outline = selection;
        const auto tint = [&](const math::vec3 &eye) {
            view.cameraPosition = eye;
            frame_view_state frame = {};
            frame.view = &view;
            frame.viewport = math::urect{0, 0, 800, 400};
            prepare_selection(frame, scene, {}, {}, sprites, math::mat4(1.0f), 16384);
            CHECK(frame.selection.bounds.is_empty());
            const selection_draws &draws = frame.selection;
            REQUIRE(draws.volumeData.size() == draws.volumeBounds.size() * 5);
            if (draws.volumeData.empty()) {
                return 0.0f;
            }
            // The shader learns from the second axis whether it looks from outside.
            CHECK(draws.volumeData[3].w == (selection->tintFromInside ? 1.0f : 0.0f));
            return draws.volumeData[2].w;
        };
        CHECK(tint(math::vec3(0.0f, 0.0f, 9.0f)) == 1.0f);
        CHECK(tint(math::vec3(0.0f, 0.0f, 3.0f)) == 1.0f);
        CONJURE_CHECK_APPROX(tint(math::vec3(0.0f, 2.5f, 0.0f)), 0.84375f);
        CONJURE_CHECK_APPROX(tint(math::vec3(2.0f, 0.0f, 0.0f)), 0.5f);
        CHECK(tint(math::vec3(1.0f, 0.0f, 0.0f)) == 0.0f);
        CHECK(tint(math::vec3(0.5f, -0.5f, 0.0f)) == 0.0f);
        // A flat view looks at the volume from outside, wherever its camera stands.
        selection->tintFromInside = true;
        CHECK(tint(math::vec3(0.5f, -0.5f, 0.0f)) == 1.0f);
        CHECK(tint(math::vec3(2.0f, 0.0f, 0.0f)) == 1.0f);
    }

    TEST_CASE("null_frame - a volume's tint covers the picture as far as its fade and keeps its turned axes") {
        post_process_shape shape = {};
        shape.centre = math::vec3(0.25f, 0.0f, 0.0f);
        shape.halfSize = math::vec3(0.125f, 0.25f, 0.375f);
        shape.fadeDistance = 0.125f;
        const auto turn = glm::angleAxis(math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        shape.worldToBox = glm::transpose(glm::mat3_cast(turn));
        const auto selection = std::make_shared<selection_outline>();
        selection->volumes.push_back(shape);
        const render_scene scene = {};
        const sprite_batcher sprites = {};
        render_view view = {};
        view.cameraPosition = math::vec3(0.0f, 0.0f, 9.0f);
        view.outline = selection;
        frame_view_state frame = {};
        frame.view = &view;
        frame.viewport = math::urect{0, 0, 800, 400};
        prepare_selection(frame, scene, {}, {}, sprites, math::mat4(1.0f), 16384);
        REQUIRE(frame.selection.volumeBounds.size() == 1);
        const math::urect bounds = frame.selection.volumeBounds.front();
        // Turned a quarter round Y, the depth of 0.375 lies across the picture: with the fade x reaches from -0.25 to
        // 0.75, thus from 300 to 700 pixels, and y from -0.375 to 0.375, thus from 125 to 275.
        CHECK(bounds.x <= 300);
        CHECK(bounds.x >= 295);
        CHECK(bounds.x + bounds.width >= 700);
        CHECK(bounds.x + bounds.width <= 705);
        CHECK(bounds.y <= 125);
        CHECK(bounds.y >= 120);
        CHECK(bounds.y + bounds.height >= 275);
        CHECK(bounds.y + bounds.height <= 280);
        const std::vector<math::vec4> &data = frame.selection.volumeData;
        REQUIRE(data.size() == 5);
        CHECK(data[0] == math::vec4(shape.centre, 0.0f));
        CHECK(data[1] == math::vec4(shape.halfSize, shape.fadeDistance));
        // The shader turns a world direction into the box with these rows: the box's X runs along the world's -Z.
        CONJURE_CHECK_APPROX(data[2], math::vec4(0.0f, 0.0f, -1.0f, 1.0f));
        CONJURE_CHECK_APPROX(data[3], math::vec4(0.0f, 1.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(data[4], math::vec4(1.0f, 0.0f, 0.0f, 0.0f));

        shape = post_process_shape{};
        shape.centre = math::vec3(-0.5f, 0.5f, 0.0f);
        shape.radius = 0.25f;
        shape.fadeDistance = 0.25f;
        selection->volumes.front() = shape;
        frame.selection.clear();
        prepare_selection(frame, scene, {}, {}, sprites, math::mat4(1.0f), 16384);
        REQUIRE(frame.selection.volumeBounds.size() == 1);
        const math::urect sphere = frame.selection.volumeBounds.front();
        CHECK(sphere.x == 0);
        CHECK(sphere.x + sphere.width >= 400);
        CHECK(sphere.x + sphere.width <= 405);
        CHECK(sphere.y == 0);
        CHECK(sphere.y + sphere.height >= 200);
        CHECK(sphere.y + sphere.height <= 205);
        CHECK(frame.selection.volumeData[0] == math::vec4(shape.centre, 0.25f));
    }

    TEST_CASE("null_frame - a refused selection reports the fallback until a successful retry") {
        log_capture logs = {};
        logs.allow_errors();
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 96));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(0.0f), assets.cubeBounds));
        scene.meshes.front().entityId = 1;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK_FALSE(fixture->selection_unavailable());
        auto selection = std::make_shared<selection_outline>();
        selection->members = {{1, 1}};
        scene.views.front().outline = selection;
        fixture.device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->selection_unavailable());
        CHECK(fixture->stats().count("selection_mask") == 0);
        CHECK(logs.contains(core::log_level::WARN, "selection outline unavailable"));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK_FALSE(fixture->selection_unavailable());
        CHECK(fixture->stats().count("selection_mask") == 1);
    }

    TEST_CASE("null_frame - Scene selection remains visible for sprites and blended meshes in the AO view") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 96), false);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        render_view &view = scene.views.front();
        view.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        scene.meshes.push_back(instance_at(assets.cube, assets.blended, math::vec3(0.0f), assets.cubeBounds));
        scene.meshes.front().entityId = 1;
        scene.sprites.emplace_back().entityId = 2;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 plain = fixture->stats().drawCalls;
        auto selection = std::make_shared<selection_outline>();
        selection->members = {{1, 1}, {2, 2}};
        view.outline = selection;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("world_sprites") == 0);
        CHECK(fixture->stats().count("forward_blend") == 0);
        CHECK(fixture->stats().count("selection_mask") == 1);
        CHECK(fixture->stats().count("selection_edge") == 1);
        CHECK(fixture->stats().drawCalls == plain + 3);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - a selected sprite uses its own draw order even without mesh depth") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        render_scene scene = {};
        const render_target_id target = make_target(*fixture, math::uvec2(128, 96), false);
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        scene.views.front().viewport = math::urect{8, 16, 100, 60};
        for (u32 index = 0; index < 3; ++index) {
            sprite item = {};
            item.entityId = index;
            item.space = index == 0 ? sprite_space::SCREEN : sprite_space::WORLD;
            item.order = static_cast<i16>(2 - index);
            scene.sprites.push_back(item);
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 plain = fixture->stats().drawCalls;
        auto selection = std::make_shared<selection_outline>();
        selection->members = {{0, 1}, {1, 1}};
        scene.views.front().outline = selection;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("depth_prepass") == 0);
        CHECK(fixture->stats().count("selection_mask") == 1);
        CHECK(fixture->stats().count("selection_edge") == 1);
        CHECK(fixture->stats().drawCalls == plain + 3);
        CHECK(fixture->stats().spritesDrawn == 3);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - 10k instances with 64 lights run every pass of the graph on the null device") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(320, 180));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        fill_grid(scene, assets);
        scene.lights.push_back(sun_light(true));
        add_local_lights(scene, 63, 4);
        scene.environment.environment = assets.environment;
        scene.sprites.resize(0);

        fixture.device->reset_null_stats();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        CHECK(stats.viewsRendered == 1);
        CHECK(stats.viewsSkipped == 0);
        CHECK(stats.uploadsCompleted == 7);
        CHECK(stats.fallbacksUsed == 0);
        CHECK(stats.instancesCulled < 10000);
        CHECK(stats.instancesDrawn > 0);
        CHECK(stats.drawCalls > 0);
        CHECK(stats.trianglesDrawn >= stats.instancesDrawn * 12);
        CHECK(stats.lightsRendered == 64);
        CHECK(stats.lightsDropped == 0);
        CHECK(stats.shadowCascadesRendered == MAX_SHADOW_CASCADES);
        CHECK(stats.shadowTilesAllocated == 4 + 2 * 5);   // spot lights 0 and 3: one tile; points 1, 2: six each
        CHECK(stats.shadowTilesDropped == 0);
        CHECK(stats.dispatches > 0);
        CHECK(stats.passesCulled == 0);

        const std::array<const char *, 19> expectedPasses = {
          "shadow_cascade_0", "shadow_cascade_1", "shadow_cascade_2", "shadow_cascade_3", "shadow_atlas",
          "depth_prepass",    "light_cull",       "ssao_gtao",        "ssao_blur_h",      "ssao_blur_v",
          "forward_opaque",   "skybox",           "exposure_histogram", "exposure_adapt", "bloom_down_0",
          "bloom_down_5",     "bloom_up_4",       "bloom_up_0",       "tonemap",
        };
        for (const char *name : expectedPasses) {
            CAPTURE(name);
            CHECK(stats.executed(name));
        }
        CHECK_FALSE(stats.executed("blit"));
        CHECK_FALSE(stats.executed("forward_blend"));
        CHECK_FALSE(stats.executed("world_sprites"));
        CHECK_FALSE(stats.executed("screen_sprites"));
        CHECK_FALSE(stats.executed("debug_draw"));
        CHECK(stats.passesExecuted == stats.passNames.size());
        // Declaration order is execution order.
        usize prepass = 0;
        usize forward = 0;
        usize tonemap = 0;
        for (usize index = 0; index < stats.passNames.size(); ++index) {
            const std::string_view name = stats.passNames[index];
            prepass = name == "depth_prepass" ? index : prepass;
            forward = name == "forward_opaque" ? index : forward;
            tonemap = name == "tonemap" ? index : tonemap;
        }
        CHECK(prepass < forward);
        CHECK(forward < tonemap);

        const std::optional<rhi::null_device_stats> nullStats = fixture.device->null_stats();
        REQUIRE(nullStats.has_value());
        CHECK(nullStats->commandListsSubmitted == 1);
        CHECK(nullStats->draws == stats.drawCalls);
        CHECK(nullStats->instancesDrawn >= stats.instancesDrawn);
        CHECK(nullStats->dispatches == stats.dispatches);
        CHECK(nullStats->markersBegun == nullStats->markersEnded);
        CHECK(nullStats->markersBegun >= stats.passesExecuted);
        CHECK(nullStats->bufferWrites > 0);
        CHECK(nullStats->bufferWriteBytes >= 10000 * 112);   // the instance records
        CHECK(nullStats->depthClears >= 1);
        CHECK(stats.transientTexturesLive > 0);
        CHECK(stats.transientTexturesCreated == stats.transientTexturesLive);
        CHECK(logs.count(core::log_level::ERR) == 0);

        // The second frame reuses every transient texture, framebuffer and binding set.
        fixture.device->reset_null_stats();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().transientTexturesCreated == 0);
        CHECK(fixture->stats().transientTexturesLive == stats.transientTexturesLive);
        CHECK(fixture->stats().passesExecuted == stats.passesExecuted);
        const std::optional<rhi::null_device_stats> secondStats = fixture.device->null_stats();
        REQUIRE(secondStats.has_value());
        CHECK(secondStats->texturesCreated == 0);
        CHECK(secondStats->framebuffersCreated == 0);
        CHECK(secondStats->bindingSetsCreated == 0);
        CHECK(secondStats->graphicsPipelinesCreated == 0);
        CHECK(fixture->frame_count() == 2);
    }

    TEST_CASE("null_frame - culling on jobs produces the same frame as the serial path") {
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        {
            headless_renderer serial = make_headless_renderer();
            headless_renderer parallel = make_headless_renderer(false, &jobs);
            const scene_assets serialAssets = upload_assets(*serial);
            const scene_assets parallelAssets = upload_assets(*parallel);
            const render_target_id serialTarget = make_target(*serial, math::uvec2(256, 144));
            const render_target_id parallelTarget = make_target(*parallel, math::uvec2(256, 144));
            render_scene serialScene = {};
            serialScene.views.push_back(grid_view(serialTarget));
            fill_grid(serialScene, serialAssets);
            serialScene.lights.push_back(sun_light(true));
            render_scene parallelScene = {};
            parallelScene.views.push_back(grid_view(parallelTarget));
            fill_grid(parallelScene, parallelAssets);
            parallelScene.lights.push_back(sun_light(true));
            CONJURE_REQUIRE_OK(serial->render(serialScene));
            CONJURE_REQUIRE_OK(parallel->render(parallelScene));
            CHECK(parallel->stats().instancesCulled == serial->stats().instancesCulled);
            CHECK(parallel->stats().instancesDrawn == serial->stats().instancesDrawn);
            CHECK(parallel->stats().drawCalls == serial->stats().drawCalls);
            CHECK(parallel->stats().passesExecuted == serial->stats().passesExecuted);
            CHECK(parallel->stats().instancesDrawn > 0);
        }
        jobs.stop();
    }

    TEST_CASE("null_frame - everything behind the camera is culled and no mesh pass runs") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 500.0f), math::vec3(0.0f, 0.0f, 1000.0f), target));
        fill_grid(scene, assets, 20);
        scene.lights.push_back(sun_light(false));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        CHECK(stats.instancesCulled == 400);
        CHECK(stats.instancesDrawn == 0);
        CHECK_FALSE(stats.executed("depth_prepass"));
        CHECK_FALSE(stats.executed("forward_opaque"));
        CHECK_FALSE(stats.executed("ssao_gtao"));
        CHECK_FALSE(stats.executed("exposure_histogram"));
        CHECK_FALSE(stats.executed("bloom_down_0"));
        CHECK(stats.executed("tonemap"));
        CHECK(stats.viewsRendered == 1);
        // The layer mask culls too: a view of layer 2 sees none of the layer 1 instances.
        scene.views[0] = grid_view(target);
        scene.views[0].layerMask = 2;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesCulled == 400);
        CHECK(fixture->stats().instancesDrawn == 0);
    }

    TEST_CASE("null_frame - a perspective view culls by distance, an orthographic one and a spot light do not") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(160, 90));
        const math::vec3 eye(100.0f, 0.0f, 30.0f);
        // 60 m away and 40 degrees to the side: 46 m deep, so in front of a flat far plane at 50 m.
        const math::vec3 position = eye + 60.0f * math::vec3(std::sin(0.698f), 0.0f, -std::cos(0.698f));
        render_scene scene = {};
        scene.views.push_back(look_at_view(eye, eye + math::vec3(0.0f, 0.0f, -1.0f), target));
        camera &cameraData = scene.views[0].cameraData;
        cameraData.farPlane = 50.0f;
        cameraData.orthographicHeight = 100.0f;
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, position, assets.cubeBounds));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesCulled == 1);
        CHECK(fixture->stats().instancesDrawn == 0);

        // The camera cannot see the cube, but it still casts into the light's shadow tile.
        light spot = {};
        spot.type = light_type::SPOT;
        spot.position = position + math::vec3(0.0f, 5.0f, 0.0f);
        spot.direction = math::vec3(0.0f, -1.0f, 0.0f);
        spot.range = 20.0f;
        spot.castsShadows = true;
        scene.lights.push_back(spot);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesCulled == 1);
        CHECK(fixture->stats().instancesDrawn == 1);

        scene.lights.clear();
        cameraData.projection = projection_type::ORTHOGRAPHIC;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesCulled == 0);
        CHECK(fixture->stats().instancesDrawn > 0);

        // With the limit moved out to the cube, the perspective view draws it too.
        cameraData.projection = projection_type::PERSPECTIVE;
        cameraData.farPlane = 60.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesCulled == 0);
    }

    TEST_CASE("null_frame - world sprites end at the far limit's distance and so do their outlines") {
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(160, 90));
        const math::vec3 eye(100.0f, 0.0f, 30.0f);
        // 60 m away and 40 degrees to the side: in front of a flat far plane at 50 m, beyond a radius of 50 m.
        const math::vec3 beyond = eye + 60.0f * math::vec3(std::sin(0.698f), 0.0f, -std::cos(0.698f));
        const math::vec3 within = eye + math::vec3(0.0f, 0.0f, -40.0f);
        render_scene scene = {};
        scene.views.push_back(look_at_view(eye, eye + math::vec3(0.0f, 0.0f, -1.0f), target));
        camera &cameraData = scene.views[0].cameraData;
        cameraData.farPlane = 50.0f;
        cameraData.orthographicHeight = 100.0f;
        const auto add = [&](sprite_space space, const math::vec3 &position) {
            sprite value = {};
            value.entityId = static_cast<u32>(scene.sprites.size());
            value.space = space;
            value.worldFromLocal = glm::translate(math::mat4(1.0f), position);
            scene.sprites.push_back(value);
        };
        add(sprite_space::WORLD, within);
        add(sprite_space::WORLD, beyond);
        add(sprite_space::WORLD, within);
        add(sprite_space::SCREEN, beyond);
        const auto drawn = [&] {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            return fixture->stats().spritesDrawn;
        };
        CHECK(drawn() == 3);
        const u32 draws = fixture->stats().drawCalls;

        // A sprite large enough to reach back inside the limit is drawn. The run is one draw either way.
        scene.sprites[1].size = math::vec2(16.0f);
        CHECK(drawn() == 4);
        CHECK(fixture->stats().drawCalls == draws);
        scene.sprites[1].size = math::vec2(1.0f);

        auto selection = std::make_shared<selection_outline>();
        selection->members = {{1, 1}};
        scene.views[0].outline = selection;
        CHECK(drawn() == 3);
        CHECK(fixture->stats().count("selection_mask") == 0);

        // The orthographic far plane is flat, and the sprite stands in front of it.
        cameraData.projection = projection_type::ORTHOGRAPHIC;
        CHECK(drawn() == 4);
        CHECK(fixture->stats().count("selection_mask") == 1);
    }

    TEST_CASE("null_frame - far from the origin, turning the camera never changes what the far limit keeps") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(160, 90));
        // 10 km out, but not on Z, where a tenth of a millimetre still counts.
        const math::vec3 eye(6000.0f, 8000.0f, 0.0f);
        const f32 reach = 100.0f + glm::length(assets.cubeBounds.extents());
        render_scene scene = {};
        for (const f32 beyond : {-0.0001f, 0.0001f}) {
            CAPTURE(beyond);
            const math::vec3 position = eye + math::vec3(0.0f, 0.0f, -(reach + beyond));
            scene.meshes.assign(1, instance_at(assets.cube, assets.opaque, position, assets.cubeBounds));
            for (i32 yawDegrees = -20; yawDegrees <= 20; yawDegrees += 4) {
                for (i32 pitchDegrees = -15; pitchDegrees <= 15; pitchDegrees += 5) {
                    CAPTURE(yawDegrees);
                    CAPTURE(pitchDegrees);
                    const f32 yaw = glm::radians(static_cast<f32>(yawDegrees));
                    const f32 pitch = glm::radians(static_cast<f32>(pitchDegrees));
                    const math::vec3 forward(
                      std::sin(yaw) * std::cos(pitch),
                      std::sin(pitch),
                      -std::cos(yaw) * std::cos(pitch)
                    );
                    scene.views.assign(1, look_at_view(eye, eye + forward, target));
                    scene.views[0].cameraData.farPlane = 100.0f;
                    CONJURE_REQUIRE_OK(fixture->render(scene));
                    CHECK(fixture->stats().instancesCulled == (beyond > 0.0f ? 1u : 0u));
                }
            }
        }
    }

    TEST_CASE("null_frame - a run of world sprites is one draw however many of them lie beyond the far limit") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(160, 90));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f), target));
        for (u32 index = 0; index < 64; ++index) {
            scene.sprites.push_back(world_sprite_at(math::vec3(0.0f, 0.0f, index % 2 == 0 ? -40.0f : -60.0f)));
        }
        const auto draw_to = [&](f32 farPlane) {
            scene.views[0].cameraData.farPlane = farPlane;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            return fixture->stats().drawCalls;
        };
        const u32 draws = draw_to(100.0f);
        CHECK(fixture->stats().spritesDrawn == 64);
        CHECK(draw_to(50.0f) == draws);
        CHECK(fixture->stats().spritesDrawn == 32);
        // With none in range nothing is left to draw.
        CHECK(draw_to(10.0f) + 1 == draws);
        CHECK(fixture->stats().spritesDrawn == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - every perspective view of a frame ends at its own distance and an orthographic one does "
              "not") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const math::uvec2 size(160, 90);
        const math::vec3 away(1000.0f, 0.0f, 0.0f);
        render_scene scene = {};
        for (const math::vec3 &eye : {math::vec3(0.0f), away, math::vec3(0.0f)}) {
            render_view view = look_at_view(eye, eye + math::vec3(0.0f, 0.0f, -1.0f), make_target(*fixture, size));
            view.cameraData.farPlane = 50.0f;
            scene.views.push_back(view);
        }
        scene.views[2].cameraData.projection = projection_type::ORTHOGRAPHIC;
        // Two at the first camera, three at the second, in turns.
        for (u32 index = 0; index < 5; ++index) {
            scene.sprites.push_back(world_sprite_at(index % 2 == 0 ? away : math::vec3(0.0f)));
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().spritesDrawn == 2 + 3 + 5);
        REQUIRE(fixture->stats().views.size() == 3);
        const u32 draws = fixture->stats().views[2].drawCalls;
        CHECK(fixture->stats().views[0].drawCalls == draws);
        CHECK(fixture->stats().views[1].drawCalls == draws);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - at the sprite cap every view still has room for the sprites it keeps") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(160, 90));
        const math::vec3 away(1000.0f, 0.0f, 0.0f);
        render_scene scene = {};
        for (const math::vec3 &eye : {math::vec3(0.0f), away, math::vec3(0.0f)}) {
            render_view view = look_at_view(eye, eye + math::vec3(0.0f, 0.0f, -1.0f), target);
            view.cameraData.farPlane = 50.0f;
            scene.views.push_back(view);
        }
        scene.sprites.assign(MAX_SPRITES_PER_FRAME + 1, world_sprite_at(math::vec3(0.0f)));
        scene.sprites[0] = world_sprite_at(away);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().spritesDropped == 1);
        CHECK(fixture->stats().spritesDrawn == 2 * (MAX_SPRITES_PER_FRAME - 1) + 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - a sheared world sprite is in range when its longer diagonal reaches the far limit") {
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(160, 90));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f), target));
        scene.views[0].cameraData.farPlane = 50.0f;
        // Half of the longer diagonal is 11.2 m and half of the shorter one 5 m. The shear's sign says which pair of
        // corners is the longer one: 0 and 2, or 1 and 3.
        for (const f32 shear : {-1.0f, 1.0f}) {
            CAPTURE(shear);
            const auto drawn = [&](f32 distance) {
                sprite value = world_sprite_at(math::vec3(0.0f, 0.0f, -distance));
                value.size = math::vec2(10.0f);
                value.worldFromLocal[1][0] = shear;
                scene.sprites.assign(1, value);
                CONJURE_REQUIRE_OK(fixture->render(scene));
                return fixture->stats().spritesDrawn;
            };
            CHECK(drawn(58.0f) == 1);
            CHECK(drawn(62.0f) == 0);
        }
    }

    TEST_CASE("prepare_world_sprites - a view with sprites out of range gets runs over the indices of the others") {
        const auto texture = [](u32 index) {
            return gpu_texture_id{.index = index, .generation = 1};
        };
        // Quads 0 to 5 in the sorted order: three of texture 1, two of texture 2, one of texture 3; quad 6 is a HUD.
        std::vector<sprite> sprites = {};
        const auto add = [&](u32 textureIndex, f32 x) {
            sprite value = world_sprite_at(math::vec3(x, 0.0f, 0.0f));
            value.texture = texture(textureIndex);
            value.textureKey = textureIndex;
            sprites.push_back(value);
        };
        add(1, 0.0f);
        add(1, 1000.0f);
        add(1, 0.0f);
        add(2, 1000.0f);
        add(2, 1000.0f);
        add(3, 0.0f);
        add(3, 1000.0f);
        sprites.back().space = sprite_space::SCREEN;
        sprite_batcher batcher = {};
        batcher.build(sprites);
        REQUIRE(batcher.runs().size() == 4);
        const std::vector<u32> shared(batcher.indices().begin(), batcher.indices().end());

        std::vector<u32> indices = {};
        const auto view_from = [&](f32 x, f32 distance) {
            frame_view_state view = {};
            view.farLimit = radial_far_limit{.cameraPosition = math::vec3(x, 0.0f, 0.0f), .distance = distance};
            prepare_world_sprites(view, batcher, indices);
            return view;
        };
        // The texture and the quads each run of a view draws.
        using run_quads = std::vector<std::pair<u32, std::vector<u32>>>;
        const auto drawn = [&](const frame_view_state &view) {
            run_quads runs = {};
            for (const sprite_run &run : view.worldRuns) {
                CHECK(run.space == sprite_space::WORLD);
                REQUIRE(run.firstIndex + run.indexCount <= indices.size());
                std::vector<u32> quads = {};
                for (u32 index = run.firstIndex; index < run.firstIndex + run.indexCount; index += 6) {
                    const u32 quad = indices[index] / 4;
                    quads.push_back(quad);
                    for (u32 corner = 0; corner < 6; ++corner) {
                        CHECK(indices[index + corner] == shared[quad * 6 + corner]);
                    }
                }
                runs.emplace_back(run.texture.index, quads);
            }
            return runs;
        };

        // Everything in range, or no limit at all: the shared runs and indices serve.
        CHECK_FALSE(view_from(0.0f, 2000.0f).ownWorldRuns);
        frame_view_state orthographic = {};
        prepare_world_sprites(orthographic, batcher, indices);
        CHECK_FALSE(orthographic.ownWorldRuns);
        CHECK(indices.empty());

        const frame_view_state here = view_from(0.0f, 50.0f);
        const frame_view_state there = view_from(1000.0f, 50.0f);
        CHECK(here.ownWorldRuns);
        CHECK(there.ownWorldRuns);
        CHECK(drawn(here) == run_quads{{1, {0, 2}}, {2, {}}, {3, {5}}});
        CHECK(drawn(there) == run_quads{{1, {1}}, {2, {3, 4}}, {3, {}}});
        // Behind the shared indices, which the other views, the HUD and the outlines draw from.
        REQUIRE(indices.size() == shared.size() + 6 * 6);
        CHECK(std::equal(shared.begin(), shared.end(), indices.begin()));
    }

    TEST_CASE("null_frame - NO_POST_PROCESS culls exposure, bloom and SSAO and SKIP_SHADOWS the shadow passes") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 72));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        scene.views[0].flags = view_flags::NO_POST_PROCESS;
        fill_grid(scene, assets, 10);
        scene.lights.push_back(sun_light(true));
        add_local_lights(scene, 3, 1);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &first = fixture->stats();
        CHECK(first.executed("depth_prepass"));
        CHECK(first.executed("forward_opaque"));
        CHECK(first.executed("shadow_cascade_0"));
        CHECK(first.executed("shadow_atlas"));
        CHECK(first.executed("tonemap"));
        CHECK_FALSE(first.executed("exposure_histogram"));
        CHECK_FALSE(first.executed("exposure_adapt"));
        CHECK_FALSE(first.executed("bloom_down_0"));
        CHECK_FALSE(first.executed("bloom_up_0"));
        CHECK_FALSE(first.executed("ssao_gtao"));
        CHECK(first.passesCulled == 0);

        scene.views[0].flags = view_flags::SKIP_SHADOWS;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &second = fixture->stats();
        CHECK_FALSE(second.executed("shadow_cascade_0"));
        CHECK_FALSE(second.executed("shadow_atlas"));
        CHECK(second.shadowCascadesRendered == 0);
        CHECK(second.executed("exposure_histogram"));
        CHECK(second.executed("bloom_down_0"));
        CHECK(second.executed("ssao_gtao"));

        // Scene-wide switches: shadows and SSAO off, manual exposure, bloom off.
        scene.views[0].flags = view_flags::NONE;
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.bloomEnabled = false;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &third = fixture->stats();
        CHECK_FALSE(third.executed("shadow_cascade_0"));
        CHECK_FALSE(third.executed("shadow_atlas"));
        CHECK_FALSE(third.executed("ssao_gtao"));
        CHECK_FALSE(third.executed("exposure_histogram"));
        CHECK_FALSE(third.executed("bloom_down_0"));
        CHECK(third.executed("forward_opaque"));
        CHECK(third.executed("tonemap"));
        CHECK(third.shadowTilesAllocated == 0);
    }

    TEST_CASE("regression - code sweep A6-2 a headless renderer waits for the frame MAX_FRAMES_IN_FLIGHT back") {
        // Without a swapchain nothing held the CPU back: a slower GPU fell any number of frames behind, past the
        // MAX_FRAMES_IN_FLIGHT versions of the volatile view constants (Vulkan dropped the write) and the timer
        // ring. Each frame now sets its slot's event query after it submits, and the frame that comes back to the
        // slot waits on it before it records.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(16, 16));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        fixture.device->reset_null_stats();

        constexpr u32 FRAME_COUNT = 3 * MAX_FRAMES_IN_FLIGHT;
        for (u32 frame = 1; frame <= FRAME_COUNT; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const rhi::null_device_stats stats = fixture.device->null_stats().value();
            CHECK(stats.eventQueriesSet == frame);
            // Frames 1 to MAX_FRAMES_IN_FLIGHT find their slots unused; each later frame waited for one.
            CHECK(stats.eventQueryWaits == (frame > MAX_FRAMES_IN_FLIGHT ? frame - MAX_FRAMES_IN_FLIGHT : 0u));
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - zero views is a no-op frame and a swapchain view is skipped when headless") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        fixture.device->reset_null_stats();
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        const render_stats &stats = fixture->stats();
        CHECK(stats.viewsRendered == 0);
        CHECK(stats.viewsSkipped == 0);
        CHECK(stats.passesExecuted == 0);
        CHECK(stats.drawCalls == 0);
        CHECK(stats.passNames.empty());
        const std::optional<rhi::null_device_stats> nullStats = fixture.device->null_stats();
        REQUIRE(nullStats.has_value());
        CHECK(nullStats->commandListsSubmitted == 1);
        CHECK(nullStats->draws == 0);
        CHECK(fixture->frame_count() == 1);

        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsSkipped == 1);
        CHECK(fixture->stats().viewsRendered == 0);
        CHECK(logs.contains(core::log_level::WARN, "headless"));
        const u32 warnings = logs.count(core::log_level::WARN);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(logs.count(core::log_level::WARN) == warnings);   // warned once
    }

    TEST_CASE("null_frame - views beyond MAX_VIEWS and lights beyond MAX_LIGHTS_PER_VIEW are clamped with a WARN") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(32, 32));
        render_scene scene = {};
        for (u32 index = 0; index < MAX_VIEWS + 2; ++index) {
            scene.views.push_back(grid_view(target));
        }
        fill_grid(scene, assets, 4);
        add_local_lights(scene, MAX_LIGHTS_PER_VIEW + 10, 0);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        CHECK(stats.viewsRendered == MAX_VIEWS);
        CHECK(stats.viewsSkipped == 2);
        CHECK(stats.lightsDropped == 10 * MAX_VIEWS);
        CHECK(stats.lightsRendered == MAX_LIGHTS_PER_VIEW * MAX_VIEWS);
        CHECK(logs.contains(core::log_level::WARN, "exceed MAX_VIEWS"));
        CHECK(logs.contains(core::log_level::WARN, "exceed MAX_LIGHTS_PER_VIEW"));
        CHECK(stats.count("tonemap") == MAX_VIEWS);
        CHECK(stats.count("light_cull") == MAX_VIEWS);
        const u32 warnings = logs.count(core::log_level::WARN);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(logs.count(core::log_level::WARN) == warnings);   // the overflows last: not logged again
        // A view into the target counts frames once per view.
        CHECK(fixture->get_render_target(target)->frames_rendered() == 2 * MAX_VIEWS);
    }

    TEST_CASE("particle_batch - each camera gets its own alpha order facing and buffer range") {
        std::vector<particle> points(3);
        points[0].position = math::vec3(0.0f, 0.0f, -1.0f);
        points[1].position = math::vec3(0.0f, 0.0f, -4.0f);
        for (auto &item : points) {
            item.size = 2.0f;
        }
        points[0].additive = false;
        points[1].additive = false;
        particle_batch batch = {};
        math::mat4 view(1.0f);
        const auto &first = batch.build(points, view, false);
        REQUIRE(first.vertices().size() == 8);
        CHECK(first.vertices()[0].position == math::vec3(-1.0f, 1.0f, -4.0f));
        CHECK(first.vertices()[4].position == math::vec3(-1.0f, 1.0f, -1.0f));
        std::vector<particle_draw> draws = {};
        batch.append_runs(draws, 3, false);
        view[0][0] = -1.0f;
        view[2][2] = -1.0f;
        view[3][2] = -7.0f;
        const auto &second = batch.build(points, view, false);
        REQUIRE(second.vertices().size() == 8);
        CHECK(second.vertices()[0].position == math::vec3(1.0f, 1.0f, -1.0f));
        batch.append_runs(draws, 5, false);
        CHECK(batch.build(points, view, true).sprite_count() == 1);
        batch.append_runs(draws, 7, true);
        REQUIRE(draws.size() == 3);
        CHECK(draws[0].run.firstIndex == 18);
        CHECK(draws[1].firstVertex == 20);
        CHECK(draws[2].run.firstIndex == 42);
        CHECK(draws[2].firstVertex == 28);
        CHECK_FALSE(draws[1].additive);
        CHECK(draws[2].additive);
    }

    TEST_CASE("particle_batch - private world sprite indices move only the start of particle indices") {
        particle_batch batch = {};
        particle point = {};
        point.size = 1.0f;
        const auto &quads = batch.build(std::span<const particle>(&point, 1), math::mat4(1.0f), true);
        REQUIRE(quads.sprite_count() == 1);
        std::vector<particle_draw> draws = {};
        batch.append_runs(draws, 3, true, 12);
        REQUIRE(draws.size() == 1);
        CHECK(draws.front().firstVertex == 12);
        CHECK(draws.front().run.firstIndex == 30);
        CHECK(draws.front().run.indexCount == 6);
    }

    TEST_CASE("null_frame - a radial Far tests both particle groups and individual billboards") {
        headless_renderer fixture = make_headless_renderer();
        const auto target = make_target(*fixture, math::uvec2(128, 64));
        render_scene scene = {};
        auto eye = look_at_view(math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f), target);
        eye.cameraData.farPlane = 50.0f;
        eye.cameraData.verticalFovRadians = 1.5f;
        scene.views.push_back(eye);
        // At depth 40, x = 35 is 53 m away. Only the large billboard reaches into the view.
        particle point = {};
        point.position = math::vec3(35.0f, 0.0f, -40.0f);
        point.size = 1.0f;
        scene.particles.push_back(point);
        particle_group outside = {};
        outside.end = 1;
        outside.bounds.expand(point.position - math::vec3(1.0f));
        outside.bounds.expand(point.position + math::vec3(1.0f));
        scene.particleGroups.push_back(outside);
        scene.particles.push_back(point);
        point.size = 8.0f;
        point.additive = false;
        scene.particles.push_back(point);
        scene.sprites.push_back(world_sprite_at(point.position));
        scene.sprites.push_back(world_sprite_at(math::vec3(0.0f, 0.0f, -5.0f)));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().particleGroupsCulled == 1);
        CHECK(fixture->stats().spritesDrawn == 2);
        eye.cameraData.farPlane = 60.0f;
        scene.views.push_back(eye);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().particleGroupsCulled == 1);
        CHECK(fixture->stats().spritesDrawn == 7);
    }

    TEST_CASE("null_frame - reject hidden sprays then cull by billboard extent in each camera") {
        headless_renderer fixture = make_headless_renderer();
        const auto target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        auto eye = look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target);
        eye.cameraData.projection = projection_type::ORTHOGRAPHIC;
        eye.cameraData.orthographicHeight = 10.0f;
        eye.cameraData.farPlane = 20.0f;
        scene.views.push_back(eye);
        const auto add = [&](f32 x, f32 z) {
            particle point = {};
            point.position = math::vec3(x, 0.0f, z);
            point.size = 1.0f;
            scene.particles.push_back(point);
        };
        add(20.0f, 0.0f);
        add(21.0f, 0.0f);
        particle_group outside = {};
        outside.end = 2;
        outside.bounds.expand(math::vec3(19.0f, -1.0f, -1.0f));
        outside.bounds.expand(math::vec3(22.0f, 1.0f, 1.0f));
        scene.particleGroups.push_back(outside);
        add(5.25f, 0.0f);
        add(7.0f, 0.0f);
        add(0.0f, 9.0f);
        add(0.0f, -30.0f);
        add(0.0f, 0.0f);
        scene.particles.back().additive = false;
        particle_group across = {};
        across.end = 7;
        across.bounds.expand(math::vec3(-1.0f, -1.0f, -31.0f));
        across.bounds.expand(math::vec3(8.0f, 1.0f, 10.0f));
        scene.particleGroups.push_back(across);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().spritesDrawn == 2);
        CHECK(fixture->stats().particleGroupsCulled == 1);

        eye.viewFromWorld[3].x = -20.0f;
        eye.cameraPosition.x = 20.0f;
        scene.views.push_back(eye);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().spritesDrawn == 4);
        CHECK(fixture->stats().particleGroupsCulled == 2);
        scene.clear();
        CHECK(scene.particleGroups.empty());
    }

    TEST_CASE("null_frame - interleaved alpha textures retain depth order and reuse bindings per view") {
        headless_renderer fixture = make_headless_renderer();
        const auto assets = upload_assets(*fixture);
        const auto target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const auto baseline = fixture->stats().drawCalls;
        for (u32 group = 0; group < 2; ++group) {
            for (u32 i = 0; i < 10; ++i) {
                particle point = {};
                point.position.z = -static_cast<f32>(i * 2 + group);
                point.size = 1.0f;
                point.additive = false;
                point.texture = group == 0 ? assets.texture : gpu_texture_id{};
                point.textureKey = group + 1;
                scene.particles.push_back(point);
            }
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().spritesDrawn == 20);
        CHECK(fixture->stats().drawCalls == baseline + 20);
        CHECK(fixture->stats().particleBindings == 2);
        scene.views.push_back(scene.views.front());
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().particleBindings == 4);
    }

    TEST_CASE("null_frame - particle runs stay separate from world sprites and a second camera preview") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(96, 64));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        scene.views.push_back(look_at_view(math::vec3(6.0f, 0.0f, 0.0f), math::vec3(0.0f), target));
        scene.sprites.emplace_back();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const auto baseline = fixture->stats().drawCalls;
        particle point = {};
        point.size = 0.5f;
        point.texture = assets.texture;
        point.textureKey = 1;
        scene.particles.push_back(point);
        scene.particles.emplace_back().size = 1.0f;
        scene.particles.push_back(point);
        point.additive = false;
        scene.particles.push_back(point);
        scene.views[1].particlePreview = std::make_shared<std::vector<particle>>(2, point);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().spritesDrawn == 8);
        CHECK(fixture->stats().drawCalls == baseline + 4);
        CHECK(fixture->stats().spritesDropped == 0);
        scene.sprites.clear();
        scene.particles.clear();
        scene.views[1].particlePreview.reset();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK_FALSE(fixture->stats().executed("world_sprites"));
        CHECK(fixture->stats().spritesDrawn == 0);
    }

    TEST_CASE("null_frame - sprites, debug lines, blended meshes and the environment add their passes") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(96, 64));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        scene.views[0].flags = view_flags::DRAW_DEBUG;
        scene.meshes.push_back(instance_at(assets.sphere, assets.blended, math::vec3(0.0f), assets.sphereBounds));
        scene.meshes.push_back(
          instance_at(assets.cube, assets.opaque, math::vec3(1.5f, 0.0f, 0.0f), assets.cubeBounds)
        );
        scene.environment.environment = assets.environment;
        for (u32 index = 0; index < 5; ++index) {
            sprite value = {};
            value.texture = assets.texture;
            value.space = index < 3 ? sprite_space::WORLD : sprite_space::SCREEN;
            value.size = math::vec2(32.0f);
            scene.sprites.push_back(value);
        }
        scene.debugDraw.line(math::vec3(0.0f), math::vec3(1.0f), math::vec4(1.0f));
        scene.debugDraw.box(assets.cubeBounds, math::vec4(1.0f, 0.0f, 0.0f, 1.0f), debug_depth::OVERLAY);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        CHECK(stats.executed("depth_prepass"));
        CHECK(stats.executed("forward_opaque"));
        CHECK(stats.executed("skybox"));
        CHECK(stats.executed("forward_blend"));
        CHECK(stats.executed("world_sprites"));
        CHECK(stats.executed("debug_draw"));
        CHECK(stats.executed("screen_sprites"));
        CHECK(stats.executed("tonemap"));
        CHECK(stats.spritesDrawn == 5);
        CHECK(stats.debugVerticesDrawn == 26);
        CHECK(stats.instancesDrawn >= 2);
        usize skybox = 0;
        usize blend = 0;
        usize world = 0;
        usize tonemap = 0;
        usize screen = 0;
        for (usize index = 0; index < stats.passNames.size(); ++index) {
            const std::string_view name = stats.passNames[index];
            skybox = name == "skybox" ? index : skybox;
            blend = name == "forward_blend" ? index : blend;
            world = name == "world_sprites" ? index : world;
            tonemap = name == "tonemap" ? index : tonemap;
            screen = name == "screen_sprites" ? index : screen;
        }
        CHECK(skybox < blend);
        CHECK(blend < world);
        CHECK(world < tonemap);
        CHECK(tonemap < screen);

        // Blended geometry alone still gets a depth buffer and the light lists.
        scene.meshes.resize(1);
        scene.views[0].flags = view_flags::NONE;
        add_local_lights(scene, 2, 0);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().executed("depth_prepass"));
        CHECK(fixture->stats().executed("light_cull"));
        CHECK(fixture->stats().executed("forward_blend"));
        CHECK_FALSE(fixture->stats().executed("forward_opaque"));
        CHECK_FALSE(fixture->stats().executed("debug_draw"));
        CHECK_FALSE(fixture->stats().executed("ssao_gtao"));
    }

    TEST_CASE("regression - real-window RW3: untextured sprites draw white with no stale-texture WARN") {
        // A sprite component without a texture extracts to the null texture id. The editor logged
        // "texture id 0 is stale or unknown; drawing the fallback" for it once, at its second frame.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        for (const sprite_space space : {sprite_space::WORLD, sprite_space::SCREEN}) {
            sprite untextured = {};
            untextured.space = space;
            untextured.size = math::vec2(32.0f);
            scene.sprites.push_back(untextured);
            sprite textured = untextured;
            textured.texture = assets.texture;
            scene.sprites.push_back(textured);
        }
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().executed("world_sprites"));
            CHECK(fixture->stats().executed("screen_sprites"));
            CHECK(fixture->stats().spritesDrawn == 4);
            CHECK(fixture->stats().fallbacksUsed == 0);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);

        // A texture id that was never issued is still a stale one: the fallback, counted every frame and
        // WARNed about once.
        gpu_texture_id unknown = {};
        unknown.index = 999;
        unknown.generation = 7;
        scene.sprites[1].texture = unknown;
        for (u32 frame = 0; frame < 2; ++frame) {
            CAPTURE(frame);
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().spritesDrawn == 4);
            CHECK(fixture->stats().fallbacksUsed == 1);   // the unknown id's run; untextured runs are not fallbacks
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "texture id 999 is stale or unknown"));
    }

    TEST_CASE("null_frame - a non-sRGB target adds the blit and a viewport restricts the view") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const math::uvec2 size(64, 64);
        const render_target_id half = make_target(*fixture, size, true, rhi::texture_format::RGBA16_FLOAT);
        const render_target_id unorm = make_target(*fixture, size, true, rhi::texture_format::RGBA8_UNORM);
        const render_target_id srgb = make_target(*fixture, size);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), half));
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), unorm));
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), srgb));
        scene.views[2].viewport = math::urect{8, 8, 200, 200};   // clamped to the target
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(0.0f), assets.cubeBounds));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        CHECK(stats.viewsRendered == 3);
        CHECK(stats.count("blit") == 2);
        CHECK(stats.count("tonemap") == 3);
        CHECK(stats.count("forward_opaque") == 3);
        CHECK(stats.instancesDrawn >= 3);
    }

    TEST_CASE("regression - #261 an empty material slot draws the default material in a batch of its own") {
        // An empty slot keeps the null material id, which draws the default grey material: no fallback, no WARN.
        // It has a draw key of its own, so it never batches with the live material of index 0 (the batch would draw
        // with its first item's material). Two cubes with that live material make one batch per pass; a cube with
        // an empty slot beside one with that material must make two.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        REQUIRE(assets.opaque.index == 0);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        for (const f32 x : {-1.0f, 1.0f}) {
            const math::vec3 position = math::vec3(x, 0.0f, 0.0f);
            scene.meshes.push_back(instance_at(assets.cube, assets.opaque, position, assets.cubeBounds));
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 sharedDraws = fixture->stats().drawCalls;
        CHECK(fixture->stats().instancesDrawn >= 2);
        CHECK(fixture->stats().fallbacksUsed == 0);

        scene.meshes[1].materials[0] = gpu_material_id();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls > sharedDraws);
        CHECK(fixture->stats().instancesDrawn >= 2);
        CHECK(fixture->stats().fallbacksUsed == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);

        // A broken material (failed_material_id) draws the magenta fallback instead, counted, in a batch of its
        // own, apart from the default's: the fallback key and the default key do not merge.
        scene.meshes[0].materials[0] = failed_material_id();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls > sharedDraws);
        CHECK(fixture->stats().fallbacksUsed >= 1);
    }

    TEST_CASE("null_frame - released mirrors die bufferCount + 1 frames later and the frame keeps running") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(32, 32));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        scene.meshes.push_back(instance_at(assets.sphere, assets.opaque, math::vec3(0.0f), assets.sphereBounds));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().fallbacksUsed == 0);
        fixture->release_mesh(assets.sphere);
        fixture->release_material(assets.opaque);
        for (u32 frame = 0; frame < 6; ++frame) {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().instancesDrawn >= 1);
            CHECK(fixture->stats().fallbacksUsed >= 1);
        }
        // Re-uploading under the asset id after the release issues a fresh id.
        const gpu_mesh_id fresh = fixture->upload_mesh(test_asset_id(2), mesh_asset::uv_sphere(0.5f, 4, 8));
        CHECK(fresh != assets.sphere);
        CHECK(fresh.is_valid());
        scene.meshes[0].mesh = fresh;
        scene.meshes[0].materials[0] = assets.masked;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().fallbacksUsed == 0);
    }

    TEST_CASE("regression - uploads and releases from jobs while render() culls on the same job system [parallel]") {
        // The render thread helps with queued jobs inside parallel_for (culling above
        // CULLING_PARALLEL_THRESHOLD instances); a job calling upload_* / release_* must neither
        // deadlock on the cache nor invalidate the mirrors the frame already resolved.
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = 1;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        {
            headless_renderer fixture = make_headless_renderer(false, &jobs);
            const scene_assets assets = upload_assets(*fixture);
            const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
            render_scene scene = {};
            scene.views.push_back(grid_view(target));
            fill_grid(scene, assets, 64);   // 4096 instances: culling and the instance fill run on jobs
            scene.lights.push_back(sun_light(true));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().fallbacksUsed == 0);

            constexpr usize JOB_COUNT = 64;
            std::vector<gpu_mesh_id> uploaded(JOB_COUNT);
            std::vector<std::function<void()>> work = {};
            for (usize index = 0; index < JOB_COUNT; ++index) {
                work.emplace_back([&fixture, &uploaded, &assets, index]() {
                    uploaded[index] = fixture->upload_mesh(test_asset_id(1000 + index), mesh_asset::quad(1.0f));
                    if (index == JOB_COUNT / 2) {
                        fixture->release_mesh(assets.cube);   // the mesh every instance draws
                    }
                });
            }
            const core::jobs::job_handle handle = jobs.schedule(work);
            for (u32 frame = 0; frame < 4; ++frame) {
                CONJURE_REQUIRE_OK(fixture->render(scene));
                CHECK(fixture->stats().viewsRendered == 1);
            }
            jobs.wait(handle);
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->pending_upload_count() == 0);
            for (usize index = 0; index < JOB_COUNT; ++index) {
                CAPTURE(index);
                CHECK(uploaded[index].is_valid());
                CHECK(fixture->find_mesh(test_asset_id(1000 + index)) == uploaded[index]);
            }
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().fallbacksUsed > 0);   // the released cube draws the fallback
            CHECK(fixture->stats().instancesDrawn > 0);
        }
        jobs.stop();
    }

    TEST_CASE("regression - the shadow atlas is rendered by the first view that draws with shadows") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        scene.views.push_back(grid_view(target));
        scene.views[0].flags = view_flags::SKIP_SHADOWS;
        fill_grid(scene, assets, 10);
        add_local_lights(scene, 1, 1);   // one shadow-casting spot light
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &skipping = fixture->stats();
        CHECK(skipping.viewsRendered == 2);
        CHECK(skipping.shadowTilesAllocated == 1);
        CHECK(skipping.count("shadow_atlas") == 1);

        // View 0 targets an unknown render target and is skipped before its preparation.
        scene.views[0].flags = view_flags::NONE;
        render_target_id unknown = {};
        unknown.index = 99;
        unknown.generation = 7;
        scene.views[0].target = unknown;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &unknownTarget = fixture->stats();
        CHECK(unknownTarget.viewsSkipped == 1);
        CHECK(unknownTarget.viewsRendered == 1);
        CHECK(unknownTarget.count("shadow_atlas") == 1);

        // No view draws shadows: the atlas is allocated but never rendered.
        scene.views[0].target = target;
        scene.views[0].flags = view_flags::SKIP_SHADOWS;
        scene.views[1].flags = view_flags::SKIP_SHADOWS;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK_FALSE(fixture->stats().executed("shadow_atlas"));
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F377 the shadow atlas culls its casters with every shadowing view's layer mask"
    ) {
        // The scene-wide atlas was culled with the layer mask of the view that renders it (the first one
        // with shadows), so the local-light shadows every other view saw depended on the view order. Its
        // casters now come from the union of the masks of the views that draw with shadows and are not
        // isolated (an ISOLATED_SHADOWS view culls with its own mask, code sweep W3-SA-L1).
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        scene.views.push_back(grid_view(target));
        scene.views[0].layerMask = 1u << 2;   // renders the atlas, sees none of the casters
        scene.views[1].layerMask = 1u << 1;
        fill_grid(scene, assets, 4);
        for (mesh_instance &instance : scene.meshes) {
            instance.layerMask = 1u << 1;
        }
        scene.lights.push_back(caster_light(light_type::POINT, math::vec3(0.0f, 2.0f, -4.0f), 10.0f, 1));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("shadow_atlas") == 1);
        const u32 drawnWithShadows = fixture->stats().instancesDrawn;

        // The same views in the other order draw the same casters into the atlas.
        std::swap(scene.views[0], scene.views[1]);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesDrawn == drawnWithShadows);

        // A view that skips shadows adds no layers: the atlas is still rendered, without casters.
        scene.views[0].flags = view_flags::SKIP_SHADOWS;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("shadow_atlas") == 1);
        CHECK(fixture->stats().instancesDrawn < drawnWithShadows);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - inserting a light at the front keeps the other lights' atlas tiles") {
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        fill_grid(scene, assets, 4);
        const auto spot = [](const math::vec3 &position, u16 resolution) {
            light value = {};
            value.type = light_type::SPOT;
            value.position = position;
            value.range = 8.0f;
            value.castsShadows = true;
            value.shadowResolution = resolution;
            return value;
        };
        scene.lights.push_back(spot(math::vec3(-2.0f, 2.0f, -4.0f), 256));
        scene.lights.push_back(spot(math::vec3(2.0f, 2.0f, -4.0f), 512));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesAllocated == 2);
        CHECK(fixture->stats().shadowTilesReused == 0);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesReused == 2);
        // A new light at index 0 shifts the others: their tiles must stay where they were.
        scene.lights.insert(scene.lights.begin(), spot(math::vec3(0.0f, 2.0f, -2.0f), 1024));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesAllocated == 3);
        CHECK(fixture->stats().shadowTilesDropped == 0);
        CHECK(fixture->stats().shadowTilesReused == 2);
        // An entity id pins the identity even when the light moves.
        scene.lights[1].entityId = 42;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        scene.lights[1].position.x += 1.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesReused == 3);
    }

    TEST_CASE("null_frame - 10k instances with lights and shadows: frames 3 to 10 allocate nothing") {
        check_frame_allocation_gate(nullptr, one_grid_view, 1);
    }

    TEST_CASE(
      "null_frame - 10k instances with lights and shadows: frames 3 to 10 allocate nothing on jobs [parallel]"
    ) {
        worker_jobs jobs = {};
        check_frame_allocation_gate(&jobs.system, one_grid_view, 1);
    }

    TEST_CASE("null_frame - a shared and an isolated view with different atlas keys: frames 3 to 10 allocate nothing") {
        check_frame_allocation_gate(nullptr, shared_and_isolated_grid_views, 2);
    }

    TEST_CASE(
      "null_frame - a shared and an isolated view with different atlas keys: frames 3 to 10 allocate nothing on jobs "
      "[parallel]"
    ) {
        worker_jobs jobs = {};
        check_frame_allocation_gate(&jobs.system, shared_and_isolated_grid_views, 2);
    }

    TEST_CASE("null_frame - world sprites beyond the far limits of two views: frames 3 to 10 allocate nothing") {
        log_capture logs = {};
        headless_renderer fixture = make_raw_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(320, 180));
        const math::vec3 away(1000.0f, 0.0f, 0.0f);
        render_scene scene = {};
        for (const math::vec3 &eye : {math::vec3(0.0f), away}) {
            render_view view = look_at_view(eye, eye + math::vec3(0.0f, 0.0f, -1.0f), target);
            view.cameraData.farPlane = 50.0f;
            scene.views.push_back(view);
        }
        for (u32 index = 0; index < 1000; ++index) {
            scene.sprites.push_back(world_sprite_at(index % 4 == 0 ? away : math::vec3(0.0f)));
        }
        CHECK(render_frames(*fixture, scene, 2) == 2);

        u32 rendered = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(rendered = render_frames(*fixture, scene, 8));
        CHECK(rendered == 8);
        CHECK(fixture->stats().spritesDrawn == 1000);
        CHECK(fixture->stats().count("world_sprites") == 2);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - frames 3 to 10 with selected volumes allocate nothing") {
        log_capture logs = {};
        headless_renderer fixture = make_raw_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(320, 180));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 12.0f), math::vec3(0.0f), target));
        scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(0.0f), assets.cubeBounds));
        const auto selection = std::make_shared<selection_outline>();
        for (u32 index = 0; index < 20; ++index) {
            selection->volumes.push_back(volume_at(math::vec3(static_cast<f32>(index % 5) - 2.0f, 0.0f, 0.0f)));
        }
        scene.views.front().outline = selection;
        CHECK(render_frames(*fixture, scene, 2) == 2);
        const u32 draws = fixture->stats().drawCalls;

        u32 rendered = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(rendered = render_frames(*fixture, scene, 8));
        CHECK(rendered == 8);
        CHECK(fixture->stats().count("selection_edge") == 1);
        CHECK(fixture->stats().drawCalls == draws);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - extraction and culling of 10k instances allocate nothing after warm-up") {
        check_extract_allocation_gate(nullptr);
    }

    TEST_CASE(
      "null_frame - extraction and culling of 10k instances allocate nothing after warm-up on jobs [parallel]"
    ) {
        worker_jobs jobs = {};
        check_extract_allocation_gate(&jobs.system);
    }

    TEST_CASE("regression - a light with NaN intensity is the least important instead of breaking the sort") {
        // light_importance of NaN user data (intensity, range or position) is NaN, which is neither
        // greater nor less than any value: the std::sort comparators of the atlas casters and the
        // per-view light order would lose their strict weak ordering (undefined behaviour, a read before
        // begin() in libstdc++'s unguarded insertion sort). Such a light now sorts last. Observable
        // through the atlas: the 1024^2 atlas holds sixteen 256-texel tiles, twelve valid spot lights
        // take twelve and the NaN point light (six tiles) is the one dropped; a comparator that let the
        // NaN light keep its place in front took six tiles for it and dropped two valid lights.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        fill_grid(scene, assets, 4);
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        scene.lights.push_back(caster_light(light_type::POINT, math::vec3(0.0f, 2.0f, -4.0f), nan, 1));
        for (u32 index = 0; index < 12; ++index) {
            const math::vec3 position(static_cast<f32>(index) * 4.0f - 22.0f, 2.0f, -8.0f);
            scene.lights.push_back(caster_light(light_type::SPOT, position, 10.0f, 2 + index));
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().lightsRendered == 13);
        CHECK(fixture->stats().lightsDropped == 0);
        CHECK(fixture->stats().shadowTilesAllocated == 12);
        CHECK(fixture->stats().shadowTilesDropped == 1);

        // NaN in the range or the position (NaN distance) is the same case, wherever the light sits.
        scene.lights[0].intensity = 10.0f;
        scene.lights[0].range = nan;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesAllocated == 12);
        CHECK(fixture->stats().shadowTilesDropped == 1);
        scene.lights[0].range = 8.0f;
        scene.lights[0].position = math::vec3(nan, 2.0f, -4.0f);
        std::swap(scene.lights[0], scene.lights[6]);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesAllocated == 12);
        CHECK(fixture->stats().shadowTilesDropped == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F046 a blended-only view with an environment uses one cleared depth buffer"
    ) {
        // Without opaque geometry the skybox runs before the prepass and creates (and clears) the depth
        // buffer. The prepass used to create a second one that nothing cleared, and forward_blend,
        // the sprites and the debug lines tested against stale pooled depth. A target with depth gives the
        // view its own depth in place of a transient (code sweep F384), so neither pass creates one there:
        // the targets without depth are the ones that pin the transient path.
        bool withDepth = false;
        SUBCASE("targets without depth: the skybox's transient depth is the only one") {
            withDepth = false;
        }
        SUBCASE("targets with depth: the skybox binds and clears the imported depth") {
            withDepth = true;
        }
        CAPTURE(withDepth);
        log_capture logs = {};
        headless_renderer withSky = make_headless_renderer();
        headless_renderer withoutSky = make_headless_renderer();
        const scene_assets skyAssets = upload_assets(*withSky);
        const scene_assets plainAssets = upload_assets(*withoutSky);
        const render_target_id skyTarget = make_target(*withSky, math::uvec2(64, 64), withDepth);
        const render_target_id plainTarget = make_target(*withoutSky, math::uvec2(64, 64), withDepth);
        render_scene skyScene = {};
        skyScene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), skyTarget));
        skyScene.meshes.push_back(
          instance_at(skyAssets.sphere, skyAssets.blended, math::vec3(0.0f), skyAssets.sphereBounds)
        );
        skyScene.environment.environment = skyAssets.environment;
        render_scene plainScene = {};
        plainScene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), plainTarget));
        plainScene.meshes.push_back(
          instance_at(plainAssets.sphere, plainAssets.blended, math::vec3(0.0f), plainAssets.sphereBounds)
        );
        CONJURE_REQUIRE_OK(withSky->render(skyScene));
        CONJURE_REQUIRE_OK(withoutSky->render(plainScene));
        const render_stats &sky = withSky->stats();
        const render_stats &plain = withoutSky->stats();
        CHECK(sky.executed("skybox"));
        CHECK_FALSE(sky.executed("forward_opaque"));
        CHECK_FALSE(plain.executed("skybox"));
        // The environment adds no depth buffer of its own: the same transients as without it, and the one
        // depth buffer of each view is cleared once.
        CHECK(sky.transientTexturesCreated > 0);
        CHECK(sky.transientTexturesCreated == plain.transientTexturesCreated);
        const std::optional<rhi::null_device_stats> skyDevice = withSky.device->null_stats();
        const std::optional<rhi::null_device_stats> plainDevice = withoutSky.device->null_stats();
        REQUIRE(skyDevice.has_value());
        REQUIRE(plainDevice.has_value());
        CHECK(skyDevice->depthClears == 1);
        CHECK(plainDevice->depthClears == 1);

        usize skybox = sky.passNames.size();
        usize prepass = sky.passNames.size();
        usize blend = sky.passNames.size();
        for (usize index = 0; index < sky.passNames.size(); ++index) {
            const std::string_view name = sky.passNames[index];
            skybox = name == "skybox" ? index : skybox;
            prepass = name == "depth_prepass" ? index : prepass;
            blend = name == "forward_blend" ? index : blend;
        }
        CHECK(skybox < prepass);
        CHECK(prepass < blend);
        CHECK(blend < sky.passNames.size());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F404 a spot light with a negative outer cone still gets a valid shadow projection"
    ) {
        // The light record clamps the cone; the shadow tile's field of view used the raw value, and a
        // negative (or NaN) cone reached clip_from_view, which asserts on it.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        fill_grid(scene, assets, 4);
        light spot = caster_light(light_type::SPOT, math::vec3(0.0f, 2.0f, -4.0f), 10.0f, 1);
        spot.outerConeRadians = -0.3f;
        scene.lights.push_back(spot);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesAllocated == 1);
        CHECK(fixture->stats().shadowTilesDropped == 0);
        CHECK(fixture->stats().executed("shadow_atlas"));

        scene.lights[0].outerConeRadians = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().shadowTilesAllocated == 1);
        CHECK(fixture->stats().executed("shadow_atlas"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("renderer - a camera and destination meter only once per frame with local settings") {
        log_capture logs = {};
        headless_renderer fixture = make_raw_headless_renderer();
        const auto assets = upload_assets(*fixture);
        const auto target = make_target(*fixture, math::uvec2(128, 72));
        render_scene scene = {};
        fill_grid(scene, assets, 10);
        render_view view = grid_view(target);
        view.exposureCamera = 1;
        scene.views = {view, view};
        // The unmodified frame still meters each submitted view and has no steady-state allocations.
        REQUIRE(render_frames(*fixture, scene, 3) == 3);
        CHECK(fixture->stats().count("exposure_adapt") == 2);
        u32 rendered = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(rendered = render_frames(*fixture, scene, 8));
        CHECK(rendered == 8);

        auto &region = scene.regions.emplace_back();
        region.centre = view.cameraPosition;
        region.radius = 1.0f;
        region.exposure = exposure_mode::AUTOMATIC;
        REQUIRE(render_frames(*fixture, scene, 2) == 2);
        CHECK(fixture->stats().count("exposure_histogram") == 1);
        CHECK(fixture->stats().count("exposure_adapt") == 1);
        CHECK(fixture->stats().count("tonemap") == 2);
        CONJURE_CHECK_NO_ALLOCATIONS(rendered = render_frames(*fixture, scene, 8));
        CHECK(rendered == 8);
        scene.views[1].exposureCamera = 2;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("exposure_adapt") == 2);
        region.exposure = exposure_mode::MANUAL;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK_FALSE(fixture->stats().executed("exposure_adapt"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W3-RS-L1B a view's override groups change that view's passes and no other's") {
        // Every view rendered with the scene's post-process and SSAO groups; a view now renders each group
        // it names in settingsOverride (a camera's post_process component) with its own values instead.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(128, 72));
        render_scene scene = {};
        fill_grid(scene, assets, 10);
        scene.lights.push_back(sun_light(false));
        scene.views.push_back(grid_view(target));
        scene.views.push_back(grid_view(target));
        render_view &overriding = scene.views[1];

        SUBCASE("post-process: manual exposure without bloom") {
            overriding.settingsOverride = view_settings_override_flags::POST_PROCESS;
            overriding.postProcess.exposure = exposure_mode::MANUAL;
            overriding.postProcess.bloomEnabled = false;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const std::vector<std::string_view> scenePasses = view_passes(fixture->stats(), 0);
            const std::vector<std::string_view> ownPasses = view_passes(fixture->stats(), 1);
            CHECK(ran(scenePasses, "exposure_histogram"));
            CHECK(ran(scenePasses, "exposure_adapt"));
            CHECK(ran(scenePasses, "bloom_down_0"));
            CHECK(ran(scenePasses, "bloom_up_0"));
            CHECK_FALSE(ran(ownPasses, "exposure_histogram"));
            CHECK_FALSE(ran(ownPasses, "exposure_adapt"));
            CHECK_FALSE(ran(ownPasses, "bloom_down_0"));
            CHECK_FALSE(ran(ownPasses, "bloom_up_0"));
            CHECK(ran(scenePasses, "ssao_gtao"));
            CHECK(ran(ownPasses, "ssao_gtao"));
            CHECK(ran(ownPasses, "tonemap"));

            // The view's own values without the flag are ignored.
            overriding.settingsOverride = view_settings_override_flags::NONE;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().count("exposure_histogram") == 2);
            CHECK(fixture->stats().count("bloom_down_0") == 2);
        }
        SUBCASE("SSAO switched off") {
            overriding.settingsOverride = view_settings_override_flags::SSAO;
            overriding.ssao.enabled = false;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const std::vector<std::string_view> scenePasses = view_passes(fixture->stats(), 0);
            const std::vector<std::string_view> ownPasses = view_passes(fixture->stats(), 1);
            for (const std::string_view pass : {"ssao_gtao", "ssao_blur_h", "ssao_blur_v"}) {
                CAPTURE(pass);
                CHECK(ran(scenePasses, pass));
                CHECK_FALSE(ran(ownPasses, pass));
            }
            CHECK(ran(ownPasses, "exposure_histogram"));
            CHECK(ran(ownPasses, "bloom_down_0"));
        }
        SUBCASE("both groups switched on over a scene that has them off") {
            scene.ssao.enabled = false;
            scene.postProcess.bloomEnabled = false;
            overriding.settingsOverride =
              view_settings_override_flags::POST_PROCESS | view_settings_override_flags::SSAO;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const std::vector<std::string_view> scenePasses = view_passes(fixture->stats(), 0);
            const std::vector<std::string_view> ownPasses = view_passes(fixture->stats(), 1);
            CHECK_FALSE(ran(scenePasses, "ssao_gtao"));
            CHECK_FALSE(ran(scenePasses, "bloom_down_0"));
            CHECK(ran(ownPasses, "ssao_gtao"));
            CHECK(ran(ownPasses, "bloom_down_0"));
        }
        SUBCASE("NO_POST_PROCESS keeps the overriding view's post-processing and SSAO off") {
            overriding.settingsOverride =
              view_settings_override_flags::POST_PROCESS | view_settings_override_flags::SSAO;
            overriding.flags = view_flags::NO_POST_PROCESS;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            const std::vector<std::string_view> ownPasses = view_passes(fixture->stats(), 1);
            CHECK_FALSE(ran(ownPasses, "ssao_gtao"));
            CHECK_FALSE(ran(ownPasses, "exposure_histogram"));
            CHECK_FALSE(ran(ownPasses, "bloom_down_0"));
            CHECK(ran(ownPasses, "tonemap"));
        }
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK(fixture->stats().settingsClamped == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - the ambient-occlusion debug view runs only the passes that show the SSAO term") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(96, 64));
        render_scene scene = {};
        fill_every_pass_scene(scene, assets);
        render_view view = grid_view(target);
        view.flags = view_flags::DRAW_DEBUG;

        // The same view lit runs every pass the debug view leaves out.
        scene.views.push_back(view);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const std::array<std::string_view, 10> litOnly = {
          "shadow_cascade_0", "shadow_atlas",       "light_cull",     "skybox",       "forward_blend",
          "world_sprites",    "exposure_histogram", "exposure_adapt", "bloom_down_0", "screen_sprites",
        };
        for (const std::string_view pass : litOnly) {
            CAPTURE(pass);
            CHECK(fixture->stats().executed(pass));
        }

        view.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        std::vector<std::string_view> expected = {
          "depth_prepass", "ssao_gtao", "ssao_blur_h", "ssao_blur_v", "forward_opaque", "debug_draw", "tonemap"
        };
        SUBCASE("SSAO on") {}
        SUBCASE("SSAO switched off in the scene") {
            scene.ssao.enabled = false;
        }
        SUBCASE("SSAO switched off by the view's override") {
            view.settingsOverride = view_settings_override_flags::SSAO;
            view.ssao.enabled = false;
        }
        SUBCASE("post-processing off") {
            view.flags |= view_flags::NO_POST_PROCESS;
        }
        SUBCASE("without debug lines") {
            view.flags = view_flags::NONE;
            expected.erase(std::find(expected.begin(), expected.end(), "debug_draw"));
        }
        SUBCASE("under MSAA 4x with FXAA: the two resolves, no FXAA (the view does not post-process)") {
            fixture->set_anti_aliasing(
              anti_aliasing_settings{.msaaSampleCount = 4, .post = post_anti_aliasing::FXAA}
            );
            expected = with_pass_after(expected, "depth_prepass", "msaa_depth_resolve");
            expected = with_pass_after(expected, "debug_draw", "msaa_hdr_resolve");
        }
        scene.views[0] = view;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        CHECK(executed_passes(stats) == expected);
        CHECK(stats.viewsRendered == 1);
        CHECK(stats.shadowCascadesRendered == 0);
        CHECK(stats.spritesDrawn == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - a debug view stays out of the shadow atlas layer union as SKIP_SHADOWS does") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.views.push_back(grid_view(target));
        scene.views.push_back(grid_view(target));
        scene.views[0].layerMask = 1u << 2;   // sees half of the casters, which no other view renders
        scene.views[1].layerMask = 1u << 1;   // lit: renders the atlas
        fill_grid(scene, assets, 4);
        for (usize index = 0; index < scene.meshes.size(); ++index) {
            scene.meshes[index].layerMask = index % 2 == 0 ? 1u << 1 : 1u << 2;
        }
        scene.lights.push_back(caster_light(light_type::POINT, math::vec3(0.0f, 2.0f, -4.0f), 10.0f, 1));

        scene.views[0].debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("shadow_atlas") == 1);
        const u32 debugDrawn = fixture->stats().instancesDrawn;

        scene.views[0].flags = view_flags::SKIP_SHADOWS;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("shadow_atlas") == 1);
        CHECK(fixture->stats().instancesDrawn == debugDrawn);

        // Lit, the view draws the same meshes itself and widens the atlas casters to its layer.
        scene.views[0].flags = view_flags::NONE;
        scene.views[0].debugMode = view_debug_mode::NONE;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().count("shadow_atlas") == 1);
        CHECK(fixture->stats().instancesDrawn > debugDrawn);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "regression - code sweep W3-SA-L1 an isolated view culls its own atlas casters and stays out of the shared union"
    ) {
        // The atlas casters of every view came from the union of the masks of all shadowing views, so a view
        // (the editor's, all layers) widened the local-light shadows of every other view of the frame. A view
        // with ISOLATED_SHADOWS now takes them from its own mask, as its cascades do, and adds nothing to the
        // union the other views share. The casters lie on LAYER_A; LAYER_B holds no mesh.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        fill_caster_scene(scene, assets);
        const render_view sharedA = layered_view(target, LAYER_A, view_flags::NONE);
        const render_view sharedB = layered_view(target, LAYER_B, view_flags::NONE);
        const render_view isolatedA = layered_view(target, LAYER_A, view_flags::ISOLATED_SHADOWS);
        const render_view isolatedB = layered_view(target, LAYER_B, view_flags::ISOLATED_SHADOWS);
        const atlas_frame baseline = render_views(*fixture, scene, {sharedB, sharedA});
        CHECK(baseline.atlasRenders == 1);
        CHECK(baseline.instancesDrawn > 0);

        SUBCASE("an isolated view whose key is 0 still re-renders the atlas, empty, after a shared one") {
            // LAYER_B holds no caster, so the isolated view's key is 0 and differs from the shared view's
            // (LAYER_A): it records an atlas pass that draws nothing.
            const atlas_frame frame = render_views(*fixture, scene, {sharedA, isolatedB});
            CHECK(frame.atlasRenders == 2);
            CHECK(frame.instancesDrawn == baseline.instancesDrawn);
            CHECK(ran(view_passes(fixture->stats(), 1), "shadow_atlas"));
        }
        SUBCASE("an isolated view after a shared one re-renders the atlas: its mask is not in the union") {
            // Had LAYER_A joined the union, the shared view's key would equal the isolated one's: one render.
            const atlas_frame frame = render_views(*fixture, scene, {sharedB, isolatedA});
            CHECK(frame.atlasRenders == 2);
            CHECK(frame.instancesDrawn == baseline.instancesDrawn);
            CHECK(ran(view_passes(fixture->stats(), 0), "shadow_atlas"));
            CHECK(ran(view_passes(fixture->stats(), 1), "shadow_atlas"));
        }
        SUBCASE("an isolated view without casters first, then the shared view re-renders the union's casters") {
            const atlas_frame frame = render_views(*fixture, scene, {isolatedB, sharedA});
            CHECK(frame.atlasRenders == 2);
            CHECK(frame.instancesDrawn == baseline.instancesDrawn);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - views whose atlas caster sets agree share one atlas render") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        fill_mixed_caster_scene(scene, assets);
        const render_view allLayers = layered_view(target, ~0u, view_flags::NONE);
        const render_view allIsolated = layered_view(target, ~0u, view_flags::ISOLATED_SHADOWS);
        const render_view withoutNonCasters = layered_view(target, ~LAYER_NO_CASTERS, view_flags::NONE);

        SUBCASE("equal masks") {
            const atlas_frame shared = render_views(*fixture, scene, {allLayers, allLayers});
            const atlas_frame isolated = render_views(*fixture, scene, {allLayers, allIsolated});
            CHECK(shared.atlasRenders == 1);
            CHECK(isolated.atlasRenders == 1);
            CHECK(isolated.instancesDrawn == shared.instancesDrawn);
        }
        SUBCASE("masks that differ only in a layer without casters") {
            const atlas_frame shared = render_views(*fixture, scene, {withoutNonCasters, allLayers});
            const atlas_frame isolated = render_views(*fixture, scene, {withoutNonCasters, allIsolated});
            CHECK(shared.atlasRenders == 1);
            CHECK(isolated.atlasRenders == 1);
            CHECK(isolated.instancesDrawn == shared.instancesDrawn);
        }
        SUBCASE("masks that differ in a layer with a caster") {
            scene.meshes[1].castsShadows = true;
            const atlas_frame isolated = render_views(*fixture, scene, {withoutNonCasters, allIsolated});
            CHECK(isolated.atlasRenders == 2);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - a lone isolated view renders the atlas as a lone shared view with its mask does") {
        // A frame with one shadowing view has one atlas key, so prepare_frame skips the caster-layer scan and
        // keys the view with its whole caster mask. Once the editor's Scene view is isolated over all layers,
        // that is the editor's usual frame. That mask culls the casters the scanned layers would, so nothing
        // drawn may change.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        fill_mixed_caster_scene(scene, assets);
        const render_view allIsolated = layered_view(target, ~0u, view_flags::ISOLATED_SHADOWS);

        SUBCASE("alone, an isolated view draws what a shared view with the same mask draws") {
            // ~0u is the editor's mask; LAYER_A holds every caster; LAYER_NO_CASTERS gives an empty atlas. The
            // point light is the only shadow caster, so the atlas draws what the view draws beyond a view with
            // the same mask that skips shadows: something under the first two masks, nothing under the last
            // (the one mask whose unscanned key is not 0 where the scanned key was).
            const std::array<u32, 3> masks = {~0u, LAYER_A, LAYER_NO_CASTERS};
            for (const u32 mask : masks) {
                CAPTURE(mask);
                const render_view isolatedView = layered_view(target, mask, view_flags::ISOLATED_SHADOWS);
                const render_view sharedView = layered_view(target, mask, view_flags::NONE);
                const render_view skippingView = layered_view(target, mask, view_flags::SKIP_SHADOWS);
                const atlas_frame isolated = render_views(*fixture, scene, {isolatedView});
                const atlas_frame shared = render_views(*fixture, scene, {sharedView});
                const atlas_frame skipping = render_views(*fixture, scene, {skippingView});
                CHECK(isolated.atlasRenders == 1);
                CHECK(shared.atlasRenders == 1);
                CHECK(skipping.atlasRenders == 0);
                CHECK(isolated.instancesDrawn == shared.instancesDrawn);
                if (mask == LAYER_NO_CASTERS) {
                    CHECK(isolated.instancesDrawn == skipping.instancesDrawn);
                } else {
                    CHECK(isolated.instancesDrawn > skipping.instancesDrawn);
                }
            }
        }
        SUBCASE("a view that skips shadows beside it neither renders the atlas nor changes what it draws") {
            const render_view skippingA = layered_view(target, LAYER_A, view_flags::SKIP_SHADOWS);
            const atlas_frame alone = render_views(*fixture, scene, {allIsolated});
            const atlas_frame skippingAlone = render_views(*fixture, scene, {skippingA});
            CHECK(skippingAlone.atlasRenders == 0);
            const atlas_frame frame = render_views(*fixture, scene, {allIsolated, skippingA});
            CHECK(frame.atlasRenders == 1);
            CHECK(frame.instancesDrawn == alone.instancesDrawn + skippingAlone.instancesDrawn);
            CHECK(ran(view_passes(fixture->stats(), 0), "shadow_atlas"));
            CHECK_FALSE(ran(view_passes(fixture->stats(), 1), "shadow_atlas"));
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - atlas renders follow the changes of atlas key along the view order") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        fill_grid(scene, assets, 4);
        for (usize index = 0; index < scene.meshes.size(); ++index) {
            scene.meshes[index].layerMask = index % 2 == 0 ? LAYER_A : LAYER_B;
        }
        scene.lights.push_back(caster_light(light_type::POINT, math::vec3(0.0f, 2.0f, -4.0f), 10.0f, 1));
        const render_view sharedB = layered_view(target, LAYER_B, view_flags::NONE);
        const render_view isolatedA = layered_view(target, LAYER_A, view_flags::ISOLATED_SHADOWS);
        const render_view isolatedB = layered_view(target, LAYER_B, view_flags::ISOLATED_SHADOWS);

        struct order {
            const char *name = "";
            std::vector<render_view> views = {};
            std::vector<bool> rendersAtlas = {};   // per view
        };
        const std::array<order, 4> orders = {
          order{"S, I, S", {sharedB, isolatedA, sharedB}, {true, true, true}},
          order{"S, S, I", {sharedB, sharedB, isolatedA}, {true, false, true}},
          order{"I(a), I(a)", {isolatedA, isolatedA}, {true, false}},
          order{"I(a), I(b), I(a)", {isolatedA, isolatedB, isolatedA}, {true, true, true}},
        };
        for (const order &tested : orders) {
            CAPTURE(tested.name);
            const atlas_frame frame = render_views(*fixture, scene, tested.views);
            u32 expectedRenders = 0;
            for (usize viewIndex = 0; viewIndex < tested.rendersAtlas.size(); ++viewIndex) {
                CAPTURE(viewIndex);
                const bool expected = tested.rendersAtlas[viewIndex];
                CHECK(ran(view_passes(fixture->stats(), static_cast<u32>(viewIndex)), "shadow_atlas") == expected);
                expectedRenders += expected ? 1u : 0u;
            }
            CHECK(frame.atlasRenders == expectedRenders);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - repeat atlas renders draw what a direct cull draws") {
        check_repeat_atlas_renders(nullptr);
    }

    TEST_CASE("null_frame - repeat atlas renders draw what a direct cull draws on jobs [parallel]") {
        worker_jobs jobs = {};
        check_repeat_atlas_renders(&jobs.system);
    }

    TEST_CASE("null_frame - SKIP_SHADOWS and a debug mode win over ISOLATED_SHADOWS") {
        // A view that draws without shadows records no cascade or atlas pass and adds no layer and no key to
        // the atlas, whether or not it is also isolated. The casters lie on LAYER_A.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        fill_caster_scene(scene, assets);
        scene.lights.push_back(sun_light(true));
        const render_view sharedB = layered_view(target, LAYER_B, view_flags::NONE);
        render_view skipping = layered_view(target, LAYER_A, view_flags::SKIP_SHADOWS);
        render_view unlit = layered_view(target, LAYER_A, view_flags::ISOLATED_SHADOWS);
        SUBCASE("SKIP_SHADOWS") {
            unlit.flags |= view_flags::SKIP_SHADOWS;
        }
        SUBCASE("a debug mode") {
            skipping.flags = view_flags::NONE;
            skipping.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
            unlit.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        }
        const atlas_frame withoutIsolation = render_views(*fixture, scene, {skipping, sharedB});

        const atlas_frame first = render_views(*fixture, scene, {unlit, sharedB});
        const std::vector<std::string_view> unlitPasses = view_passes(fixture->stats(), 0);
        CHECK_FALSE(ran(unlitPasses, "shadow_cascade_0"));
        CHECK_FALSE(ran(unlitPasses, "shadow_atlas"));
        CHECK(ran(view_passes(fixture->stats(), 1), "shadow_cascade_0"));
        CHECK(ran(view_passes(fixture->stats(), 1), "shadow_atlas"));
        CHECK(first.atlasRenders == 1);
        CHECK(first.instancesDrawn == withoutIsolation.instancesDrawn);

        // Last, it neither re-renders the atlas nor needs a key of its own.
        const atlas_frame last = render_views(*fixture, scene, {sharedB, unlit});
        CHECK(last.atlasRenders == 1);
        CHECK_FALSE(ran(view_passes(fixture->stats(), 1), "shadow_atlas"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - MSAA and FXAA add their passes, and with both off the graph is the single-sample one") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(96, 64));
        render_scene scene = {};
        fill_every_pass_scene(scene, assets);
        render_view view = grid_view(target);
        view.flags = view_flags::DRAW_DEBUG;
        scene.views.push_back(view);

        // The graph of a renderer that never set anti-aliasing, pinned pass by pass: anti-aliasing is off by default
        // and adds nothing to it.
        const std::vector<std::string_view> singleSample = {
          "shadow_cascade_0", "shadow_cascade_1", "shadow_cascade_2", "shadow_cascade_3", "shadow_atlas",
          "depth_prepass",    "light_cull",       "ssao_gtao",        "ssao_blur_h",      "ssao_blur_v",
          "forward_opaque",   "skybox",           "forward_blend",    "world_sprites",    "debug_draw",
          "exposure_histogram", "exposure_adapt", "bloom_down_0",     "bloom_down_1",     "bloom_down_2",
          "bloom_down_3",     "bloom_down_4",     "bloom_down_5",     "bloom_up_4",       "bloom_up_3",
          "bloom_up_2",       "bloom_up_1",       "bloom_up_0",       "tonemap",          "screen_sprites",
        };
        CHECK(fixture->anti_aliasing() == anti_aliasing_settings{});
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(executed_passes(fixture->stats()) == singleSample);
        CHECK(fixture->stats().msaaSampleCount == 1);

        // Under MSAA the depth resolve follows the prepass and the HDR resolve the last pass in the multisampled HDR
        // (here the debug lines), before exposure reads it; FXAA follows tonemap, before the screen sprites.
        const std::vector<std::string_view> multisampled = with_pass_after(
          with_pass_after(singleSample, "depth_prepass", "msaa_depth_resolve"),
          "debug_draw",
          "msaa_hdr_resolve"
        );
        anti_aliasing_settings settings = {};
        std::vector<std::string_view> expected = singleSample;
        SUBCASE("MSAA 2x") {
            settings.msaaSampleCount = 2;
            expected = multisampled;
        }
        SUBCASE("MSAA 4x") {
            settings.msaaSampleCount = 4;
            expected = multisampled;
        }
        SUBCASE("MSAA 8x") {
            settings.msaaSampleCount = 8;
            expected = multisampled;
        }
        SUBCASE("FXAA") {
            settings.post = post_anti_aliasing::FXAA;
            expected = with_pass_after(singleSample, "tonemap", "fxaa");
        }
        SUBCASE("MSAA 4x and FXAA") {
            settings.msaaSampleCount = 4;
            settings.post = post_anti_aliasing::FXAA;
            expected = with_pass_after(multisampled, "tonemap", "fxaa");
        }
        SUBCASE("both off again after a frame with both on: set_anti_aliasing changes the next frame") {
            fixture->set_anti_aliasing(
              anti_aliasing_settings{.msaaSampleCount = 4, .post = post_anti_aliasing::FXAA}
            );
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().executed("fxaa"));
            CHECK(fixture->stats().msaaSampleCount == 4);
        }
        fixture->set_anti_aliasing(settings);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(executed_passes(fixture->stats()) == expected);
        CHECK(fixture->stats().msaaSampleCount == settings.msaaSampleCount);
        CHECK(fixture->stats().passesCulled == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - NO_POST_PROCESS skips FXAA and keeps MSAA, and FXAA into a non-sRGB target is blitted") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const math::uvec2 size(64, 64);
        const render_target_id processed = make_target(*fixture, size);
        const render_target_id unprocessed = make_target(*fixture, size);
        const render_target_id half = make_target(*fixture, size, true, rhi::texture_format::RGBA16_FLOAT);
        render_scene scene = {};
        fill_grid(scene, assets, 4);
        scene.views.push_back(grid_view(processed));
        scene.views.push_back(grid_view(unprocessed));
        scene.views[1].flags = view_flags::NO_POST_PROCESS;   // camera_component::postProcess off
        scene.views.push_back(grid_view(half));
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4, .post = post_anti_aliasing::FXAA});
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const render_stats &stats = fixture->stats();
        REQUIRE(stats.viewsRendered == 3);
        CHECK(stats.msaaSampleCount == 4);

        const std::array<std::vector<std::string_view>, 3> passesOfView = {
          view_passes(stats, 0), view_passes(stats, 1), view_passes(stats, 2)
        };
        for (usize viewIndex = 0; viewIndex < passesOfView.size(); ++viewIndex) {
            CAPTURE(viewIndex);
            CHECK(ran(passesOfView[viewIndex], "msaa_depth_resolve"));
            CHECK(ran(passesOfView[viewIndex], "msaa_hdr_resolve"));
        }
        const std::vector<std::string_view> &processedPasses = passesOfView[0];
        const std::vector<std::string_view> &unprocessedPasses = passesOfView[1];
        const std::vector<std::string_view> &halfPasses = passesOfView[2];
        REQUIRE(processedPasses.size() >= 2);
        CHECK(std::vector<std::string_view>(processedPasses.end() - 2, processedPasses.end()) ==
          std::vector<std::string_view>{"tonemap", "fxaa"});
        REQUIRE_FALSE(unprocessedPasses.empty());
        CHECK(unprocessedPasses.back() == "tonemap");
        CHECK_FALSE(ran(unprocessedPasses, "fxaa"));
        REQUIRE(halfPasses.size() >= 3);
        CHECK(std::vector<std::string_view>(halfPasses.end() - 3, halfPasses.end()) ==
          std::vector<std::string_view>{"tonemap", "fxaa", "blit"});
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #416 null_frame - automatic exposure runs for a mesh or a sky, not for sprites alone") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64));
        render_scene scene = {};
        scene.postProcess.exposure = exposure_mode::AUTOMATIC;
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        bool metered = false;
        SUBCASE("a mesh") {
            scene.meshes.push_back(instance_at(assets.cube, assets.opaque, math::vec3(0.0f), assets.cubeBounds));
            metered = true;
        }
        SUBCASE("the sky alone") {
            scene.environment.environment = assets.environment;
            metered = true;
        }
        SUBCASE("a world sprite alone, a 2D view") {
            sprite value = {};
            value.texture = assets.texture;
            value.space = sprite_space::WORLD;
            value.size = math::vec2(16.0f);
            scene.sprites.push_back(value);
        }
        SUBCASE("nothing") {}
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().executed("exposure_histogram") == metered);
        CHECK(fixture->stats().executed("exposure_adapt") == metered);
        CHECK(fixture->stats().executed("tonemap"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - under MSAA a view resolves only the multisampled targets its passes drew into") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id withDepth = make_target(*fixture, math::uvec2(64, 64), true);
        const render_target_id withoutDepth = make_target(*fixture, math::uvec2(64, 64), false);
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        // No exposure, bloom, SSAO or shadow passes: the lists below are the scene passes and the resolves alone.
        render_scene scene = {};
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.bloomEnabled = false;
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), withDepth);
        std::vector<std::string_view> expected = {};
        u32 culled = 0;

        SUBCASE("blended geometry alone, with the environment") {
            scene.meshes.push_back(instance_at(assets.sphere, assets.blended, math::vec3(0.0f), assets.sphereBounds));
            scene.environment.environment = assets.environment;
            add_local_lights(scene, 2, 0);
            expected = {
              "skybox", "depth_prepass", "msaa_depth_resolve", "light_cull", "forward_blend", "msaa_hdr_resolve",
              "tonemap"
            };
        }
        SUBCASE("blended geometry alone into a target without depth: nothing reads the resolved depth") {
            scene.meshes.push_back(instance_at(assets.sphere, assets.blended, math::vec3(0.0f), assets.sphereBounds));
            view.target = withoutDepth;
            expected = {"depth_prepass", "forward_blend", "msaa_hdr_resolve", "tonemap"};
            culled = 1;
        }
        SUBCASE("the sky alone") {
            scene.environment.environment = assets.environment;
            expected = {"skybox", "msaa_hdr_resolve", "tonemap"};
        }
        SUBCASE("sprites alone, a 2D view") {
            for (const sprite_space space : {sprite_space::WORLD, sprite_space::SCREEN}) {
                sprite value = {};
                value.texture = assets.texture;
                value.space = space;
                value.size = math::vec2(16.0f);
                scene.sprites.push_back(value);
            }
            expected = {"world_sprites", "msaa_hdr_resolve", "tonemap", "screen_sprites"};
        }
        SUBCASE("nothing: tonemap creates and clears the single-sample HDR as without MSAA") {
            expected = {"tonemap"};
        }
        scene.views.push_back(view);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(executed_passes(fixture->stats()) == expected);
        CHECK(fixture->stats().passesCulled == culled);
        CHECK(fixture->stats().msaaSampleCount == 4);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - under MSAA the owned target depth is resolved, or cleared when no resolve wrote it") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const scene_assets assets = upload_assets(*fixture);
        const render_target_id target = make_target(*fixture, math::uvec2(64, 64), true);
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        render_scene scene = {};
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        const mesh_instance cube = instance_at(assets.cube, assets.opaque, math::vec3(0.0f), assets.cubeBounds);
        sprite worldSprite = {};
        worldSprite.texture = assets.texture;
        worldSprite.space = sprite_space::WORLD;
        worldSprite.size = math::vec2(16.0f);

        // Each frame starts its view state over. With geometry the prepass clears the multisampled depth and the
        // resolve writes the target's. With the sky or world sprites alone a pass clears the multisampled depth but
        // no resolve runs, so the target's depth is cleared to the far plane at the end of the view: whether a pass
        // cleared the multisampled depth says nothing about the target's. With nothing at all only that clear runs.
        enum class frame_content : u8 {
            CUBE,
            NOTHING,
            SKY,
            WORLD_SPRITE
        };
        struct frame_row {
            const char *name = "";
            frame_content content = frame_content::NOTHING;
            bool resolved = false;
            u32 depthClears = 0;
        };
        const std::array<frame_row, 6> frames = {{
          {"a cube", frame_content::CUBE, true, 2},
          {"nothing after the cube", frame_content::NOTHING, false, 1},
          {"the sky alone", frame_content::SKY, false, 2},
          {"a cube after the sky", frame_content::CUBE, true, 2},
          {"a world sprite alone", frame_content::WORLD_SPRITE, false, 2},
          {"nothing after the sprite", frame_content::NOTHING, false, 1},
        }};
        for (const frame_row &frame : frames) {
            const std::string frameName = frame.name;   // doctest prints a const char * member as its address
            CAPTURE(frameName);
            scene.meshes.clear();
            scene.sprites.clear();
            scene.environment.environment = {};
            switch (frame.content) {
                case frame_content::CUBE:
                    scene.meshes.push_back(cube);
                    break;
                case frame_content::SKY:
                    scene.environment.environment = assets.environment;
                    break;
                case frame_content::WORLD_SPRITE:
                    scene.sprites.push_back(worldSprite);
                    break;
                case frame_content::NOTHING:
                    break;
            }
            fixture.device->reset_null_stats();
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().executed("msaa_depth_resolve") == frame.resolved);
            CHECK(fixture->stats().executed("skybox") == (frame.content == frame_content::SKY));
            CHECK(fixture->stats().executed("world_sprites") == (frame.content == frame_content::WORLD_SPRITE));
            const std::optional<rhi::null_device_stats> nullStats = fixture.device->null_stats();
            REQUIRE(nullStats.has_value());
            CHECK(nullStats->depthClears == frame.depthClears);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - render_stats::msaaSampleCount is the count the views rendered with, 1 without a view") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(32, 32));
        render_scene scene = {};
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 8});
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 0);
        CHECK(fixture->stats().msaaSampleCount == 1);

        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().msaaSampleCount == 8);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("null_frame - 10k instances with MSAA 4x and FXAA: frames 3 to 10 allocate nothing") {
        check_frame_allocation_gate(
          nullptr,
          one_grid_view,
          1,
          anti_aliasing_settings{.msaaSampleCount = 4, .post = post_anti_aliasing::FXAA}
        );
    }
}
