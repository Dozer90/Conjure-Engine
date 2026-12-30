#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "renderer_test_support.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/renderer/ui_draw_list.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/rhi_error.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/swapchain.h"
#include "conjure/rhi/texture_format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// [gpu] cases (docs/design/02_renderer.md 10): the frame on the WARP D3D12 device with analytic
// expectations read back from an off-screen target; the cases that name the software Vulkan adapter draw on the CPU
// Vulkan driver (lavapipe) under the validation layer instead. Skipped (exit 77) where that software adapter does not
// exist. Most cases disable post-processing, or set a manual exposure without bloom or a tonemap curve, so
// the read-back is the linear shading (times that exposure) encoded as sRGB; the ambient-occlusion debug view
// reads back the AO term the same way. The anti-aliasing cases compare a frame with MSAA or FXAA against the same
// frame without, over unlit shapes whose edges cross the pixel grid at a slant; the shading anti-aliasing cases
// (specular AA, centroid UVs) compare a highlight between two sub-pixel camera offsets, a flat highlight with the
// analytic GGX peak, and an atlas tile's edge pixels with the tile's texels.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::renderer_support;

namespace {

    constexpr math::uvec2 TARGET_SIZE = math::uvec2(128, 128);

    [[nodiscard]] math::mat4 clip_from_world_of(const render_view &view) {
        const f32 aspect = static_cast<f32>(TARGET_SIZE.x) / static_cast<f32>(TARGET_SIZE.y);
        return clip_from_view(view.cameraData, aspect) * view.viewFromWorld;
    }

    [[nodiscard]] material_asset white_rough() {
        material_asset material = {};
        material.desc().baseColourFactor = math::vec4(1.0f);
        material.desc().metallicFactor = 0.0f;
        material.desc().roughnessFactor = 1.0f;
        return material;
    }

    /// <summary>
    /// A 40 x 40 metre floor in the XZ plane at y = 0 facing +Y.
    /// </summary>
    [[nodiscard]] mesh_asset floor_mesh() {
        mesh_geometry geometry = {};
        geometry.positions = {
          math::vec3(-20.0f, 0.0f, 20.0f),
          math::vec3(20.0f, 0.0f, 20.0f),
          math::vec3(20.0f, 0.0f, -20.0f),
          math::vec3(-20.0f, 0.0f, -20.0f),
        };
        geometry.normals.assign(4, math::vec3(0.0f, 1.0f, 0.0f));
        geometry.uv0 = {math::vec2(0.0f, 1.0f), math::vec2(1.0f, 1.0f), math::vec2(1.0f, 0.0f), math::vec2(0.0f, 0.0f)};
        geometry.indices = {0, 1, 2, 0, 2, 3};
        core::result<mesh_asset> mesh = mesh_asset::from_geometry(geometry, "floor");
        CONJURE_REQUIRE_OK(mesh);
        return std::move(mesh).value();
    }

    [[nodiscard]] core::rgba8 pixel_at(
      const core::image &image,
      const math::mat4 &clipFromWorld,
      const math::vec3 &world
    ) {
        const math::uvec2 pixel = project_to_pixel(clipFromWorld, world, TARGET_SIZE);
        REQUIRE(pixel.x != std::numeric_limits<u32>::max());
        return image.pixel(pixel.x, pixel.y);
    }

    /// <summary>
    /// A disc of pixels on the target: the projected disc of a unit sphere, some pixels in from its rim.
    /// </summary>
    struct sphere_disc {
        math::uvec2 centre = {};
        f32 radius = 0.0f;

        [[nodiscard]] bool contains(u32 x, u32 y) const noexcept {
            const f32 dx = static_cast<f32>(x) - static_cast<f32>(centre.x);
            const f32 dy = static_cast<f32>(y) - static_cast<f32>(centre.y);
            return dx * dx + dy * dy <= radius * radius;
        }
    };

    /// <summary>
    /// The projected disc of a unit sphere at the origin seen along -Z on a TARGET_SIZE target, 'inset' pixels in
    /// from its rim, so the silhouette's own edge stays out of what is measured over it.
    /// </summary>
    [[nodiscard]] sphere_disc unit_sphere_disc(const math::mat4 &clipFromWorld, f32 inset) {
        const math::uvec2 centrePixel = project_to_pixel(clipFromWorld, math::vec3(0.0f, 0.0f, 1.0f), TARGET_SIZE);
        const math::uvec2 edgePixel = project_to_pixel(clipFromWorld, math::vec3(1.0f, 0.0f, 0.0f), TARGET_SIZE);
        const f32 radius = static_cast<f32>(edgePixel.x - centrePixel.x) - inset;
        REQUIRE(radius > 10.0f);
        return sphere_disc{.centre = centrePixel, .radius = radius};
    }

    /// <summary>
    /// Mean linear luminance of the projected disc of a unit sphere at the origin seen along -Z, one
    /// and a half pixels in from its rim.
    /// </summary>
    [[nodiscard]] f32 sphere_disc_luminance(const core::image &image, const math::mat4 &clipFromWorld) {
        const sphere_disc disc = unit_sphere_disc(clipFromWorld, 1.5f);
        f32 sum = 0.0f;
        u32 count = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                if (disc.contains(x, y)) {
                    sum += linear_luminance(image.pixel(x, y));
                    ++count;
                }
            }
        }
        REQUIRE(count > 100);
        return sum / static_cast<f32>(count);
    }

    /// <summary>
    /// A 2 x 2 m quad in the XY plane centred on the origin facing +Z, with the given UVs at its corners in the order
    /// (-1, -1), (1, -1), (1, 1), (-1, 1).
    /// </summary>
    [[nodiscard]] mesh_asset uv_quad(const std::array<math::vec2, 4> &uvs, std::string name) {
        mesh_geometry geometry = {};
        geometry.positions = {
          math::vec3(-1.0f, -1.0f, 0.0f), math::vec3(1.0f, -1.0f, 0.0f),
          math::vec3(1.0f, 1.0f, 0.0f),   math::vec3(-1.0f, 1.0f, 0.0f),
        };
        geometry.normals.assign(4, math::vec3(0.0f, 0.0f, 1.0f));
        geometry.uv0.assign(uvs.begin(), uvs.end());
        geometry.indices = {0, 1, 2, 0, 2, 3};
        core::result<mesh_asset> mesh = mesh_asset::from_geometry(geometry, std::move(name));
        CONJURE_REQUIRE_OK(mesh);
        return std::move(mesh).value();
    }

    /// <summary>
    /// Mean linear luminance of the floor (y = 0) over a world-space rectangle in XZ, sampled every 5 cm.
    /// </summary>
    [[nodiscard]] f32 floor_luminance(
      const core::image &image,
      const math::mat4 &clipFromWorld,
      const math::vec2 &minimum,
      const math::vec2 &maximum
    ) {
        const math::uvec2 size(image.width(), image.height());
        f32 sum = 0.0f;
        u32 count = 0;
        for (f32 z = minimum.y; z <= maximum.y; z += 0.05f) {
            for (f32 x = minimum.x; x <= maximum.x; x += 0.05f) {
                const math::uvec2 pixel = project_to_pixel(clipFromWorld, math::vec3(x, 0.0f, z), size);
                REQUIRE(pixel.x != std::numeric_limits<u32>::max());
                sum += linear_luminance(image.pixel(pixel.x, pixel.y));
                ++count;
            }
        }
        REQUIRE(count > 0);
        return sum / static_cast<f32>(count);
    }

    /// <summary>
    /// The unit cube stretched into the world-space box from 'minimum' to 'maximum'.
    /// </summary>
    [[nodiscard]] mesh_instance box_between(
      gpu_mesh_id cube,
      gpu_material_id material,
      const math::vec3 &minimum,
      const math::vec3 &maximum
    ) {
        mesh_instance box = instance_at(cube, material, math::vec3(0.0f), mesh_asset::unit_cube().bounds());
        const math::mat4 centred = glm::translate(math::mat4(1.0f), 0.5f * (minimum + maximum));
        box.worldFromLocal = glm::scale(centred, maximum - minimum);
        box.worldBounds.min = minimum;
        box.worldBounds.max = maximum;
        return box;
    }

    /// <summary>
    /// A 1 x 2 x 1 m pillar of the unit cube standing on the floor with its base centred on 'base'.
    /// </summary>
    [[nodiscard]] mesh_instance pillar_at(gpu_mesh_id cube, gpu_material_id material, const math::vec3 &base) {
        return box_between(cube, material, base + math::vec3(-0.5f, 0.0f, -0.5f), base + math::vec3(0.5f, 2.0f, 0.5f));
    }

    /// <summary>
    /// A view straight down at the origin from 'height' metres with -Z up on screen: screen x is world x and
    /// screen y is world z, with square pixels on a target of any aspect.
    /// </summary>
    [[nodiscard]] render_view top_down_view(f32 height, render_target_id target, f32 verticalFovRadians) {
        const math::vec3 eye(0.0f, height, 0.0f);
        render_view view = look_at_view(eye, math::vec3(0.0f), target, verticalFovRadians);
        view.viewFromWorld = math::look_at(eye, math::vec3(0.0f), math::vec3(0.0f, 0.0f, -1.0f));
        return view;
    }

    /// <summary>
    /// A render target colour format, its name for CAPTURE, and the byte a linear 0.5 reads back as from it:
    /// sRGB-encoded for the sRGB formats, for RGBA16_FLOAT (read_back encodes a float target as sRGB) and for
    /// RGBA8_UNORM, which holds display values its blit encodes in the shader (code sweep F400 option B).
    /// </summary>
    struct target_format_case {
        rhi::texture_format format = rhi::texture_format::RGBA8_SRGB;
        std::string_view name = "";
        i32 halfByte = 0;
    };

    /// <summary>
    /// How many pixels of the image have an alpha below 255.
    /// </summary>
    [[nodiscard]] u32 translucent_pixel_count(const core::image &image) {
        u32 count = 0;
        for (u32 y = 0; y < image.height(); ++y) {
            for (u32 x = 0; x < image.width(); ++x) {
                if (image.pixel(x, y).a != 255) {
                    ++count;
                }
            }
        }
        return count;
    }

    constexpr u32 FLOOR_LAYER = 1u << 0;
    constexpr u32 CASTER_LAYER = 1u << 1;

    /// <summary>
    /// The scene of the local-light atlas cases (the frame's one spot/point shadow atlas): a 10 x 0.1 x 10 m floor
    /// slab on both layers with its top at y = 0, a unit cube on CASTER_LAYER alone centred 1.5 m above the origin,
    /// one hard-filtered shadowing spot 5 m above the origin pointing down, no sun, no environment (the grey
    /// fallback ambient stays) and no SSAO. View A (FLOOR_LAYER) and view B (both layers) look at the origin from
    /// (0, 3, 6) without post-processing, each into its own target; neither camera sees the cube at the origin,
    /// whose sight line passes under it, so the cube darkens a view's floor origin only through the atlas. The
    /// cases set scene.views from viewA and viewB.
    /// </summary>
    struct spot_atlas_fixture {
        static constexpr usize CASTER_INDEX = 1;   // scene.meshes[CASTER_INDEX] is the cube

        headless_renderer fixture = {};
        render_scene scene = {};
        render_view viewA = {};
        render_view viewB = {};
    };

    /// <summary>
    /// Creates the renderer on WARP, its two targets and the scene of spot_atlas_fixture, with no view yet.
    /// </summary>
    [[nodiscard]] spot_atlas_fixture make_spot_atlas_fixture() {
        spot_atlas_fixture atlas = {};
        atlas.fixture = make_headless_renderer(true);
        const render_target_id targetA = make_target(*atlas.fixture, TARGET_SIZE);
        const render_target_id targetB = make_target(*atlas.fixture, TARGET_SIZE);
        const gpu_mesh_id cube = atlas.fixture->upload_mesh(test_asset_id(1), mesh_asset::unit_cube());
        const gpu_material_id material = atlas.fixture->upload_material(test_asset_id(2), white_rough());

        mesh_instance floor = box_between(
          cube,
          material,
          math::vec3(-5.0f, -0.1f, -5.0f),
          math::vec3(5.0f, 0.0f, 5.0f)
        );
        floor.layerMask = FLOOR_LAYER | CASTER_LAYER;
        atlas.scene.meshes.push_back(floor);
        mesh_instance caster = box_between(
          cube,
          material,
          math::vec3(-0.5f, 1.0f, -0.5f),
          math::vec3(0.5f, 2.0f, 0.5f)
        );
        caster.layerMask = CASTER_LAYER;
        atlas.scene.meshes.push_back(caster);
        REQUIRE(atlas.scene.meshes.size() == spot_atlas_fixture::CASTER_INDEX + 1);

        light spot = {};
        spot.type = light_type::SPOT;
        spot.position = math::vec3(0.0f, 5.0f, 0.0f);
        spot.direction = math::vec3(0.0f, -1.0f, 0.0f);
        spot.range = 10.0f;
        spot.outerConeRadians = 0.6f;
        spot.innerConeRadians = 0.5f;
        // The light's own term at the floor's origin 5 m below: albedo / pi * I / d^2 * (1 - (d / range)^4)^2 = 0.5
        // (Lambert before Fresnel; the BRDF's (1 - F) and the rough specular lobe bring it to about 0.49).
        const f32 lightHeight = spot.position.y;   // the floor's top is at y = 0
        const f32 rangeRatio = lightHeight / spot.range;
        const f32 rangeFalloff = 1.0f - rangeRatio * rangeRatio * rangeRatio * rangeRatio;
        const f32 rangeWindow = rangeFalloff * rangeFalloff;
        spot.intensity = 0.5f * math::PI * lightHeight * lightHeight / rangeWindow;
        spot.castsShadows = true;
        spot.filter = shadow_filter::HARD;
        spot.shadowResolution = 512;
        atlas.scene.lights.push_back(spot);
        atlas.scene.ssao.enabled = false;

        atlas.viewA = look_at_view(math::vec3(0.0f, 3.0f, 6.0f), math::vec3(0.0f), targetA, 0.8f);
        atlas.viewA.flags = view_flags::NO_POST_PROCESS;
        atlas.viewA.layerMask = FLOOR_LAYER;
        atlas.viewB = atlas.viewA;
        atlas.viewB.target = targetB;
        atlas.viewB.layerMask = FLOOR_LAYER | CASTER_LAYER;
        return atlas;
    }

    /// <summary>
    /// Renders the fixture's scene twice (the first frame flushes the uploads) and returns the linear luminance of
    /// the floor's origin in view A's target, then in view B's, whatever the order of scene.views.
    /// </summary>
    [[nodiscard]] std::array<f32, 2> origin_luminances(spot_atlas_fixture &atlas) {
        CONJURE_REQUIRE_OK(atlas.fixture->render(atlas.scene));
        CONJURE_REQUIRE_OK(atlas.fixture->render(atlas.scene));
        const math::mat4 clipFromWorld = clip_from_world_of(atlas.viewA);   // B's camera is A's
        const std::array<render_target_id, 2> targets = {atlas.viewA.target, atlas.viewB.target};
        std::array<f32, 2> luminances = {};
        for (usize index = 0; index < targets.size(); ++index) {
            CAPTURE(index);
            core::result<core::image> readBack = atlas.fixture->read_back(targets[index]);
            CONJURE_REQUIRE_OK(readBack);
            luminances[index] = linear_luminance(pixel_at(readBack.value(), clipFromWorld, math::vec3(0.0f)));
        }
        return luminances;
    }

    /// <summary>
    /// Renders the scene twice (the first frame flushes the uploads) and reads the target back.
    /// </summary>
    [[nodiscard]] core::image render_and_read(
      renderer_type &instance,
      const render_scene &scene,
      render_target_id target
    ) {
        CONJURE_REQUIRE_OK(instance.render(scene));
        CONJURE_REQUIRE_OK(instance.render(scene));
        core::result<core::image> readBack = instance.read_back(target);
        CONJURE_REQUIRE_OK(readBack);
        return std::move(readBack).value();
    }

    /// <summary>
    /// An unlit material that shows 'emissive' times 'strength' (linear) whatever the light: its base colour is black.
    /// </summary>
    [[nodiscard]] material_asset unlit_emissive(const math::vec3 &emissive, f32 strength) {
        material_asset material = {};
        material.desc().unlit = true;
        material.desc().baseColourFactor = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        material.desc().emissiveFactor = emissive;
        material.desc().emissiveStrength = strength;
        return material;
    }

    /// <summary>
    /// mesh_asset::quad(halfSize) (in the XY plane, facing +Z) turned 'radians' about Z and moved to depth 'z', so
    /// its edges cross the pixel rows and columns at a slant.
    /// </summary>
    [[nodiscard]] mesh_instance slanted_quad(
      gpu_mesh_id quad,
      gpu_material_id material,
      f32 halfSize,
      f32 radians,
      f32 z
    ) {
        mesh_instance instance = instance_at(quad, material, math::vec3(0.0f), mesh_asset::quad(halfSize).bounds());
        const math::mat4 moved = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, z));
        instance.worldFromLocal = glm::rotate(moved, radians, math::vec3(0.0f, 0.0f, 1.0f));
        const f32 reach = halfSize * 1.5f;   // the turned quad's corners stay within sqrt(2) half sizes
        instance.worldBounds.min = math::vec3(-reach, -reach, z - 0.01f);
        instance.worldBounds.max = math::vec3(reach, reach, z + 0.01f);
        return instance;
    }

    /// <summary>
    /// The camera of the edge cases: 3 m in front of the origin along +Z looking at it, into 'target'.
    /// </summary>
    [[nodiscard]] render_view edge_view(render_target_id target) {
        return look_at_view(math::vec3(0.0f, 0.0f, 3.0f), math::vec3(0.0f), target, 0.9f);
    }

    /// <summary>
    /// The post-processing of the anti-aliasing cases whose view keeps it (FXAA runs only there): a manual exposure
    /// at EV100 0 (exposure 1 / 1.2), no bloom, no tonemap curve, no SSAO, no shadows. An emissive strength of 2 or
    /// more then reads back as 255.
    /// </summary>
    void plain_post_processing(render_scene &scene) {
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.manualEv100 = 0.0f;
        scene.postProcess.bloomEnabled = false;
        scene.postProcess.tonemap = tonemap_operator::NONE;
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
    }

    // The size of the views of the placement cases (code sweep F047): odd both ways, so its half-size SSAO and its
    // bloom mips round, and no whole number of light tiles.
    constexpr math::uvec2 PLACED_VIEW_SIZE = math::uvec2(97, 75);

    /// <summary>
    /// The scene of the placement cases, one that uses every pass whose shaders address pixels: a floor and a wall
    /// (SSAO and a shadowing sun), three small local lights far apart on the floor (light tiles), an emissive box
    /// (bloom), a glass box around the last light (the blended pass's light tiles), a world sprite and two screen
    /// sprites, one of them against the view's right and bottom edges.
    /// </summary>
    [[nodiscard]] render_scene placement_scene(renderer_type &instance) {
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = instance.upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = instance.upload_mesh(test_asset_id(2), mesh_asset::unit_cube());
        const gpu_material_id white = instance.upload_material(test_asset_id(3), white_rough());
        const gpu_material_id glowing = instance.upload_material(
          test_asset_id(4),
          unlit_emissive(math::vec3(1.0f, 0.6f, 0.2f), 6.0f)
        );
        material_asset glassMaterial = white_rough();
        glassMaterial.desc().baseColourFactor.a = 0.5f;
        glassMaterial.desc().alphaMode = alpha_mode::BLEND;
        const gpu_material_id glass = instance.upload_material(test_asset_id(5), glassMaterial);

        render_scene scene = {};
        scene.deltaSeconds = 0.25f;
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.manualEv100 = 0.0f;
        scene.postProcess.bloomEnabled = true;
        scene.ssao.enabled = true;
        scene.meshes.push_back(instance_at(floor, white, math::vec3(0.0f), floorMesh.bounds()));
        scene.meshes.push_back(
          box_between(cube, white, math::vec3(-3.0f, 0.0f, -2.2f), math::vec3(3.0f, 1.5f, -2.0f))
        );
        scene.meshes.push_back(
          box_between(cube, glowing, math::vec3(0.8f, 0.0f, -0.5f), math::vec3(1.2f, 0.4f, -0.1f))
        );
        scene.meshes.push_back(
          box_between(cube, glass, math::vec3(1.5f, 0.1f, -0.3f), math::vec3(2.0f, 0.7f, 0.4f))
        );
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(-0.4f, -1.0f, -0.3f));
        sun.intensity = 0.3f;
        sun.castsShadows = true;
        scene.lights.push_back(sun);
        const std::array<math::vec3, 3> places = {
          math::vec3(-2.0f, 0.5f, -1.0f),
          math::vec3(0.0f, 0.5f, 1.0f),
          math::vec3(2.2f, 0.5f, 0.5f),
        };
        for (usize index = 0; index < places.size(); ++index) {
            light lamp = {};
            lamp.type = light_type::POINT;
            lamp.position = places[index];
            lamp.colour = index == 0 ? math::vec3(1.0f, 0.2f, 0.2f) : math::vec3(0.2f, 0.5f, 1.0f);
            lamp.intensity = 1.0f;
            lamp.range = 1.2f;
            lamp.castsShadows = false;
            scene.lights.push_back(lamp);
        }

        sprite label = {};
        label.space = sprite_space::WORLD;
        label.worldFromLocal = glm::translate(math::mat4(1.0f), math::vec3(-1.0f, 1.0f, -1.0f));
        label.size = math::vec2(0.5f);
        label.colour = math::vec4(0.2f, 1.0f, 0.2f, 0.7f);
        scene.sprites.push_back(label);
        const auto addHud = [&scene](const math::vec3 &centre) {
            sprite hud = {};
            hud.space = sprite_space::SCREEN;
            hud.size = math::vec2(12.0f);
            const math::mat4 placed = glm::translate(math::mat4(1.0f), centre);
            hud.worldFromLocal = glm::rotate(placed, 0.5f, math::vec3(0.0f, 0.0f, 1.0f));
            scene.sprites.push_back(hud);
        };
        addHud(math::vec3(10.0f, 10.0f, 0.0f));
        addHud(math::vec3(static_cast<f32>(PLACED_VIEW_SIZE.x), static_cast<f32>(PLACED_VIEW_SIZE.y), 0.0f));
        return scene;
    }

    /// <summary>
    /// A view of placement_scene from 'side' metres to the right of its middle.
    /// </summary>
    [[nodiscard]] render_view placement_view(f32 side, render_target_id target) {
        return look_at_view(math::vec3(side, 2.0f, 4.5f), math::vec3(0.0f, 0.4f, -0.5f), target, 0.9f);
    }

    /// <summary>
    /// How many pixels of 'image', at the size of 'alone', differ from it when read from 'origin' of 'whole'.
    /// </summary>
    [[nodiscard]] u32 differing_pixels(const core::image &whole, math::uvec2 origin, const core::image &alone) {
        REQUIRE(origin.x + alone.width() <= whole.width());
        REQUIRE(origin.y + alone.height() <= whole.height());
        u32 count = 0;
        for (u32 y = 0; y < alone.height(); ++y) {
            for (u32 x = 0; x < alone.width(); ++x) {
                count += whole.pixel(origin.x + x, origin.y + y) != alone.pixel(x, y) ? 1u : 0u;
            }
        }
        return count;
    }

    /// <summary>
    /// How many different colours the image has: a placement case that compared two blank images would prove nothing.
    /// </summary>
    [[nodiscard]] usize colour_count(const core::image &image) {
        std::set<std::array<u8, 3>> colours = {};
        for (u32 y = 0; y < image.height(); ++y) {
            for (u32 x = 0; x < image.width(); ++x) {
                const core::rgba8 pixel = image.pixel(x, y);
                colours.insert({pixel.r, pixel.g, pixel.b});
            }
        }
        return colours.size();
    }

    /// <summary>
    /// Code sweep F047: draws placement_scene twice in one frame, alone in a target of the view's size and at an odd
    /// pixel of a larger target, in both target formats, with each anti-aliasing and with automatic exposure (the
    /// default, metered from the view), and checks that the two images are the same to the byte.
    /// </summary>
    void check_placed_view(headless_renderer &fixture) {
        constexpr math::uvec2 ORIGIN = math::uvec2(13, 7);
        constexpr math::uvec2 LARGER = math::uvec2(131, 101);
        render_scene scene = placement_scene(*fixture);
        const std::array<rhi::texture_format, 2> formats = {
          rhi::texture_format::RGBA8_UNORM,     // the game's: through the blit
          rhi::texture_format::RGBA8_SRGB,      // tonemap and the screen sprites write the target directly
        };
        struct variant {
            anti_aliasing_settings filter = {};
            exposure_mode exposure = exposure_mode::MANUAL;
        };
        const std::array<variant, 4> variants = {
          variant{},
          variant{.filter = {.post = post_anti_aliasing::FXAA}},
          variant{.filter = {.msaaSampleCount = 4}},
          variant{.exposure = exposure_mode::AUTOMATIC},
        };
        for (const rhi::texture_format format : formats) {
            const render_target_id aloneTarget = make_target(*fixture, PLACED_VIEW_SIZE, true, format);
            const render_target_id largerTarget = make_target(*fixture, LARGER, true, format);
            render_view placed = placement_view(0.0f, largerTarget);
            placed.viewport = math::urect{ORIGIN.x, ORIGIN.y, PLACED_VIEW_SIZE.x, PLACED_VIEW_SIZE.y};
            scene.views = {placement_view(0.0f, aloneTarget), placed};
            for (const variant &settings : variants) {
                const bool automatic = settings.exposure == exposure_mode::AUTOMATIC;
                CAPTURE(rhi::to_string(format));
                CAPTURE(settings.filter.msaaSampleCount);
                CAPTURE(settings.filter.post == post_anti_aliasing::FXAA);
                CAPTURE(automatic);
                fixture->set_anti_aliasing(settings.filter);
                scene.postProcess.exposure = settings.exposure;
                CONJURE_REQUIRE_OK(fixture->render(scene));
                CONJURE_REQUIRE_OK(fixture->render(scene));
                const render_stats &stats = fixture->stats();
                CHECK(stats.count("light_cull") == 2);
                CHECK(stats.count("ssao_gtao") == 2);
                CHECK(stats.count("forward_blend") == 2);
                CHECK(stats.count("exposure_histogram") == (automatic ? 2u : 0u));
                CHECK(stats.count("bloom_down_0") == 2);
                CHECK(stats.count("world_sprites") == 2);
                CHECK(stats.count("screen_sprites") == 2);
                const core::result<core::image> alone = fixture->read_back(aloneTarget);
                const core::result<core::image> whole = fixture->read_back(largerTarget);
                CONJURE_REQUIRE_OK(alone);
                CONJURE_REQUIRE_OK(whole);
                CHECK(colour_count(alone.value()) > 200);
                CHECK(differing_pixels(whole.value(), ORIGIN, alone.value()) == 0);
            }
        }
    }

    /// <summary>
    /// Number of pixels whose red channel lies strictly between 0 and 255: the blended edge pixels of an image of a
    /// white shape on black.
    /// </summary>
    [[nodiscard]] u32 intermediate_pixel_count(const core::image &image) {
        u32 count = 0;
        for (u32 y = 0; y < image.height(); ++y) {
            for (u32 x = 0; x < image.width(); ++x) {
                const u8 red = image.pixel(x, y).r;
                if (red != 0 && red != 255) {
                    ++count;
                }
            }
        }
        return count;
    }

    /// <summary>
    /// True when no colour channel of the 3 x 3 neighbourhood of (x, y), clamped to the image, differs from the
    /// centre by more than 'tolerance' levels. With 0, no edge crosses the pixel, so the anti-aliasing filters leave
    /// it as it is.
    /// </summary>
    [[nodiscard]] bool smooth_at(const core::image &image, u32 x, u32 y, i32 tolerance) {
        const core::rgba8 centre = image.pixel(x, y);
        const i32 maxX = static_cast<i32>(image.width()) - 1;
        const i32 maxY = static_cast<i32>(image.height()) - 1;
        for (i32 dy = -1; dy <= 1; ++dy) {
            for (i32 dx = -1; dx <= 1; ++dx) {
                const u32 nx = static_cast<u32>(std::clamp(static_cast<i32>(x) + dx, 0, maxX));
                const u32 ny = static_cast<u32>(std::clamp(static_cast<i32>(y) + dy, 0, maxY));
                const core::rgba8 neighbour = image.pixel(nx, ny);
                const bool close = std::abs(static_cast<i32>(neighbour.r) - static_cast<i32>(centre.r)) <= tolerance &&
                  std::abs(static_cast<i32>(neighbour.g) - static_cast<i32>(centre.g)) <= tolerance &&
                  std::abs(static_cast<i32>(neighbour.b) - static_cast<i32>(centre.b)) <= tolerance;
                if (!close) {
                    return false;
                }
            }
        }
        return true;
    }

    /// <summary>
    /// What an image filter changed against the image it filtered: the pixels with no edge across them
    /// (smooth_at(unfiltered, x, y, 0)), how many of those changed, and how many pixels' alpha changed.
    /// </summary>
    struct filter_changes {
        u32 flatPixels = 0;
        u32 changedFlatPixels = 0;
        u32 changedAlpha = 0;
    };

    /// <summary>
    /// The filter_changes of 'filtered' against 'unfiltered' (the same size).
    /// </summary>
    [[nodiscard]] filter_changes changes_of_filter(const core::image &filtered, const core::image &unfiltered) {
        filter_changes changes = {};
        for (u32 y = 0; y < unfiltered.height(); ++y) {
            for (u32 x = 0; x < unfiltered.width(); ++x) {
                changes.changedAlpha += filtered.pixel(x, y).a != unfiltered.pixel(x, y).a ? 1u : 0u;
                if (!smooth_at(unfiltered, x, y, 0)) {
                    continue;
                }
                ++changes.flatPixels;
                changes.changedFlatPixels += filtered.pixel(x, y) != unfiltered.pixel(x, y) ? 1u : 0u;
            }
        }
        return changes;
    }

    /// <summary>
    /// A grey metal (base colour 0.5, so F0 0.5 and no diffuse term) of the given perceptual roughness.
    /// </summary>
    [[nodiscard]] material_asset grey_metal(f32 roughness) {
        material_asset material = {};
        material.desc().baseColourFactor = math::vec4(0.5f, 0.5f, 0.5f, 1.0f);
        material.desc().metallicFactor = 1.0f;
        material.desc().roughnessFactor = roughness;
        return material;
    }

    /// <summary>
    /// Uploads a black uniform environment to 'instance' as test asset 'assetIndex' and returns the settings that use
    /// it: no ambient light (the grey fallback of a scene without an environment ignores the intensity) and a black
    /// sky, so a lit surface shows its direct lighting alone.
    /// </summary>
    [[nodiscard]] environment_settings black_environment(renderer_type &instance, u64 assetIndex) {
        environment_settings settings = {};
        settings.environment = instance.upload_environment(
          test_asset_id(assetIndex),
          environment_asset::uniform(math::vec3(0.0f), 4)
        );
        REQUIRE(settings.environment.is_valid());
        return settings;
    }

    /// <summary>
    /// Uploads to 'instance' as test asset 'assetIndex' an environment black everywhere but a disc of 'radiance'
    /// 'radiusRadians' in angular radius around +Z (behind a camera on +Z looking at the origin), baked with a 64^2
    /// sky and prefiltered chain (six GGX mips, roughness 0 to 1), and returns the settings that use it. A metal lit
    /// by it alone shows the patch through the prefiltered mip its roughness picks and the BRDF table.
    /// </summary>
    [[nodiscard]] environment_settings patch_environment(
      renderer_type &instance,
      u64 assetIndex,
      f32 radiusRadians,
      f32 radiance
    ) {
        constexpr u32 WIDTH = 512;
        constexpr u32 HEIGHT = 256;
        equirect_image source = equirect_image::constant(WIDTH, HEIGHT, math::vec3(0.0f));
        const f32 cosRadius = std::cos(radiusRadians);
        for (u32 y = 0; y < HEIGHT; ++y) {
            for (u32 x = 0; x < WIDTH; ++x) {
                // equirect_image::sample's mapping: +Z at the image centre, v from the zenith to the nadir.
                const f32 longitude = ((static_cast<f32>(x) + 0.5f) / static_cast<f32>(WIDTH) - 0.5f) * math::TWO_PI;
                const f32 polar = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(HEIGHT) * math::PI;
                const f32 towardZ = std::sin(polar) * std::cos(longitude);
                if (towardZ >= cosRadius) {
                    const usize offset = (static_cast<usize>(y) * WIDTH + x) * 3;
                    source.rgb[offset] = radiance;
                    source.rgb[offset + 1] = radiance;
                    source.rgb[offset + 2] = radiance;
                }
            }
        }
        environment_bake_options options = {};
        options.skySize = 64;
        options.prefilteredSize = 64;
        options.sampleCount = 64;
        core::result<environment_asset> baked = bake_environment(source, options, nullptr);
        CONJURE_REQUIRE_OK(baked);
        environment_settings settings = {};
        settings.environment = instance.upload_environment(test_asset_id(assetIndex), baked.value());
        REQUIRE(settings.environment.is_valid());
        return settings;
    }

    /// <summary>
    /// The byte a unit-vector component in [-1, 1] is stored as in a linear normal map.
    /// </summary>
    [[nodiscard]] std::byte normal_map_byte(f32 component) {
        const f32 encoded = (component * 0.5f + 0.5f) * 255.0f;
        return static_cast<std::byte>(static_cast<u32>(std::lround(encoded)));
    }

    /// <summary>
    /// A 256 x 128 linear normal map of an egg-crate pattern: the normal tilts by 'amplitudeRadians' times a sine of
    /// period 'periodTexels' toward the tangent along x and toward the bitangent along y. A unit sphere 5 m from a
    /// 0.6 rad camera on a 128-pixel target shows its front at about 0.8 texels per pixel, so a period of 8 texels is
    /// about ten pixels: bumps a mip chain keeps, whose glossy glints are each narrower than a pixel.
    /// </summary>
    [[nodiscard]] texture_asset egg_crate_normal_map(f32 amplitudeRadians, u32 periodTexels) {
        constexpr u32 WIDTH = 256;
        constexpr u32 HEIGHT = 128;
        const f32 frequency = math::TWO_PI / static_cast<f32>(periodTexels);
        std::vector<std::byte> pixels(static_cast<usize>(WIDTH) * HEIGHT * 4);
        for (u32 y = 0; y < HEIGHT; ++y) {
            for (u32 x = 0; x < WIDTH; ++x) {
                const f32 tiltX = amplitudeRadians * std::sin(frequency * (static_cast<f32>(x) + 0.5f));
                const f32 tiltY = amplitudeRadians * std::sin(frequency * (static_cast<f32>(y) + 0.5f));
                const math::vec3 normal = glm::normalize(math::vec3(std::tan(tiltX), std::tan(tiltY), 1.0f));
                const usize offset = (static_cast<usize>(y) * WIDTH + x) * 4;
                pixels[offset] = normal_map_byte(normal.x);
                pixels[offset + 1] = normal_map_byte(normal.y);
                pixels[offset + 2] = normal_map_byte(normal.z);
                pixels[offset + 3] = std::byte{255};
            }
        }
        core::result<texture_asset> texture = texture_asset::from_rgba8(
          WIDTH,
          HEIGHT,
          pixels,
          texture_colour_space::LINEAR
        );
        CONJURE_REQUIRE_OK(texture);
        return std::move(texture).value();
    }

    /// <summary>
    /// How much a surface changes between two frames of it over a region: the mean linear luminance of both frames
    /// there and the mean absolute difference between them.
    /// </summary>
    struct frame_change {
        f32 meanLuminance = 0.0f;
        f32 meanDifference = 0.0f;
    };

    /// <summary>
    /// The frame_change from 'first' to 'second' (both TARGET_SIZE) over the pixels of 'disc'.
    /// </summary>
    [[nodiscard]] frame_change change_between(
      const core::image &first,
      const core::image &second,
      const sphere_disc &disc
    ) {
        REQUIRE(first.width() == TARGET_SIZE.x);
        REQUIRE(first.height() == TARGET_SIZE.y);
        REQUIRE(second.width() == TARGET_SIZE.x);
        REQUIRE(second.height() == TARGET_SIZE.y);
        f32 luminanceSum = 0.0f;
        f32 differenceSum = 0.0f;
        u32 count = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                if (!disc.contains(x, y)) {
                    continue;
                }
                const f32 a = linear_luminance(first.pixel(x, y));
                const f32 b = linear_luminance(second.pixel(x, y));
                luminanceSum += 0.5f * (a + b);
                differenceSum += std::abs(a - b);
                ++count;
            }
        }
        REQUIRE(count > 100);
        return frame_change{
          .meanLuminance = luminanceSum / static_cast<f32>(count),
          .meanDifference = differenceSum / static_cast<f32>(count),
        };
    }

    /// <summary>
    /// uv_quad with UVs that span only [0.25, 0.75] in u and v: one tile of an atlas, the rest of the texture
    /// belonging to other tiles.
    /// </summary>
    [[nodiscard]] mesh_asset atlas_tile_quad() {
        return uv_quad(
          {math::vec2(0.25f, 0.75f), math::vec2(0.75f, 0.75f), math::vec2(0.75f, 0.25f), math::vec2(0.25f, 0.25f)},
          "atlas_tile_quad"
        );
    }

    /// <summary>
    /// A 256 x 256 sRGB texture without mips: opaque white over atlas_tile_quad's tile (texels 64 to 191 in x and y,
    /// whose edges are the tile's UV edges) and 'outside' over the other tiles. Inside the tile, bilinear filtering
    /// mixes in at most half a neighbouring texel; only a UV past the tile's edge reads more of 'outside'.
    /// </summary>
    [[nodiscard]] texture_asset atlas_texture(core::rgba8 outside) {
        constexpr u32 SIZE = 256;
        constexpr u32 TILE_FIRST = SIZE / 4;
        constexpr u32 TILE_END = SIZE * 3 / 4;
        core::image image(SIZE, SIZE);
        for (u32 y = 0; y < SIZE; ++y) {
            for (u32 x = 0; x < SIZE; ++x) {
                const bool inside = x >= TILE_FIRST && x < TILE_END && y >= TILE_FIRST && y < TILE_END;
                image.set_pixel(x, y, inside ? core::rgba8{255, 255, 255, 255} : outside);
            }
        }
        core::result<texture_asset> texture = texture_asset::from_image(image, texture_colour_space::SRGB, false);
        CONJURE_REQUIRE_OK(texture);
        return std::move(texture).value();
    }

    /// <summary>
    /// Number of pixels the surface covers at all (linear red above 0.02) whose colour is mostly atlas_texture's red
    /// neighbour: linear green below 0.3 of linear red. A pixel's colour is one texel colour times its coverage, so
    /// the ratio is the texel colour's whatever the coverage, and texels sampled inside the tile give 0.5 or more.
    /// </summary>
    [[nodiscard]] u32 neighbour_tile_pixel_count(const core::image &image) {
        u32 count = 0;
        for (u32 y = 0; y < image.height(); ++y) {
            for (u32 x = 0; x < image.width(); ++x) {
                const f32 red = srgb_to_linear(image.pixel(x, y).r);
                const f32 green = srgb_to_linear(image.pixel(x, y).g);
                count += red > 0.02f && green < 0.3f * red ? 1u : 0u;
            }
        }
        return count;
    }

    constexpr math::uvec2 EYE_HEIGHT_AO_SIZE = math::uvec2(256, 256);
    constexpr f32 EYE_HEIGHT_WALL_Z = -1.5f;

    /// <summary>
    /// The AO view of the ssao_only golden scene's geometry read back on WARP, with the floor's projection onto it.
    /// </summary>
    struct eye_height_ao {
        core::image image = {};
        math::mat4 clipFromWorld = math::mat4(1.0f);
        bool gtaoExecuted = false;
    };

    /// <summary>
    /// Renders the ambient-occlusion debug view of an eye 1.6 m over the floor (40 x 40 m, centred on the origin) at
    /// z = 3.5, pitched 10 degrees down, onto an EYE_HEIGHT_AO_SIZE target: SSAO radius 1 m, thickness 0.5, the given
    /// intensity, no shadows; with 'wall', a 3 m wall across the floor faces the eye at z = EYE_HEIGHT_WALL_Z.
    /// </summary>
    [[nodiscard]] eye_height_ao render_eye_height_ao(f32 intensity, bool wall) {
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, EYE_HEIGHT_AO_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        constexpr f32 PITCH = math::PI / 18.0f;
        const math::vec3 eye(0.0f, 1.6f, 3.5f);
        const math::vec3 forward(0.0f, -std::sin(PITCH), -std::cos(PITCH));
        render_scene scene = {};
        render_view view = look_at_view(eye, eye + forward, target, 1.0f);
        view.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        const math::vec3 wallMinimum(-3.0f, 0.0f, EYE_HEIGHT_WALL_Z - 0.2f);
        const math::vec3 wallMaximum(3.0f, 3.0f, EYE_HEIGHT_WALL_Z);
        if (wall) {
            scene.meshes.push_back(box_between(cube, material, wallMinimum, wallMaximum));
        }
        scene.shadows.enabled = false;
        scene.ssao.radius = 1.0f;
        scene.ssao.thickness = 0.5f;
        scene.ssao.intensity = intensity;

        eye_height_ao result = {};
        result.image = render_and_read(*fixture, scene, target);
        result.gtaoExecuted = fixture->stats().executed("ssao_gtao");
        // clip_from_world_of's aspect is the square target's.
        result.clipFromWorld = clip_from_world_of(view);
        return result;
    }

    /// <summary>
    /// The linear brightness at the centre of one picture under the exposure compensations 0, 1 and -1.
    /// </summary>
    struct compensated_brightness {
        f32 none = 0.0f;
        f32 plusOne = 0.0f;
        f32 minusOne = 0.0f;
    };

    // The camera of the exposure cases, 1 m in front of the plane z = 0, and the luminance of their surface.
    constexpr f32 EXPOSURE_VIEW_FOV = 0.8f;
    constexpr f32 EXPOSURE_SURFACE_LUMINANCE = 0.25f;

    // What the metered average shows as, whatever the scene's brightness: luminance 0.125 is EV100 0, and the
    // exposure there is 1 / 1.2.
    constexpr f32 METERED_BRIGHTNESS = 0.125f / 1.2f;

    /// <summary>
    /// The scene of the exposure cases without its meshes: one view of 'target' (TARGET_SIZE), no bloom and no
    /// tonemap curve; MANUAL at EV100 0, AUTOMATIC adapted at once (the fastest speed for a whole second).
    /// </summary>
    [[nodiscard]] render_scene exposure_scene(render_target_id target, exposure_mode mode) {
        render_scene scene = {};
        scene.views.push_back(
          look_at_view(math::vec3(0.0f, 0.0f, 1.0f), math::vec3(0.0f), target, EXPOSURE_VIEW_FOV)
        );
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        scene.deltaSeconds = 1.0f;
        scene.postProcess.exposure = mode;
        scene.postProcess.manualEv100 = 0.0f;
        scene.postProcess.adaptationSpeedUp = MAX_ADAPTATION_SPEED;
        scene.postProcess.adaptationSpeedDown = MAX_ADAPTATION_SPEED;
        scene.postProcess.bloomEnabled = false;
        scene.postProcess.tonemap = tonemap_operator::NONE;
        return scene;
    }

    /// <summary>
    /// 'quad' (a mesh_asset::quad(1.0f)) placed to cover the rectangle from 'first' to 'end', in pixels from the
    /// top left of the exposure cases' view. Pixel centres lie at .5, so whole numbers cover whole pixels exactly.
    /// </summary>
    [[nodiscard]] mesh_instance quad_over_pixels(
      gpu_mesh_id quad,
      gpu_material_id material,
      const math::vec2 &first,
      const math::vec2 &end
    ) {
        const f32 halfPicture = std::tan(EXPOSURE_VIEW_FOV * 0.5f);   // of the square view's picture at z = 0
        const auto place = [&](const math::vec2 &pixel) {
            const math::vec2 fraction = pixel / math::vec2(TARGET_SIZE);
            return math::vec2(2.0f * fraction.x - 1.0f, 1.0f - 2.0f * fraction.y) * halfPicture;
        };
        const math::vec2 topLeft = place(first);
        const math::vec2 bottomRight = place(end);
        const math::vec2 centre = (topLeft + bottomRight) * 0.5f;
        const math::vec2 halfSize = math::vec2(bottomRight.x - topLeft.x, topLeft.y - bottomRight.y) * 0.5f;
        mesh_instance instance = instance_at(quad, material, math::vec3(0.0f), mesh_asset::quad(1.0f).bounds());
        const math::mat4 moved = glm::translate(math::mat4(1.0f), math::vec3(centre, 0.0f));
        instance.worldFromLocal = glm::scale(moved, math::vec3(halfSize, 1.0f));
        instance.worldBounds.min = math::vec3(centre - halfSize, -0.01f);
        instance.worldBounds.max = math::vec3(centre + halfSize, 0.01f);
        return instance;
    }

    /// <summary>
    /// Renders a view an unlit surface of luminance 0.25 fills, without bloom or a tonemap curve, once for each
    /// compensation: under MANUAL at EV100 0, under AUTOMATIC adapted at once.
    /// </summary>
    [[nodiscard]] compensated_brightness brightness_by_compensation(renderer_type &instance, exposure_mode mode) {
        const render_target_id target = make_target(instance, TARGET_SIZE);
        const gpu_mesh_id quad = instance.upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = instance.upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        render_scene scene = exposure_scene(target, mode);
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(0.0f), math::vec2(TARGET_SIZE)));
        const auto brightness = [&](f32 compensation) {
            scene.postProcess.exposureCompensation = compensation;
            const core::image image = render_and_read(instance, scene, target);
            return linear_luminance(image.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2));
        };
        compensated_brightness result = {};
        result.none = brightness(0.0f);
        result.plusOne = brightness(1.0f);
        result.minusOne = brightness(-1.0f);
        CHECK(instance.stats().settingsClamped == 0);
        return result;
    }

    // An even, unlit surface. Equal limits choose the precise EV that adaptation must approach,
    // independent of the histogram's bin width. Warm the uploads before starting the clock.
    [[nodiscard]] render_scene local_exposure_scene(
      renderer_type &instance,
      render_target_id target,
      bool local = true
    ) {
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        const auto quad = instance.upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const auto material = instance.upload_material(
          test_asset_id(2), unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(0.0f), math::vec2(TARGET_SIZE)));
        scene.views.front().exposureCamera = 1;
        scene.postProcess.minEv100 = 0.0f;
        scene.postProcess.maxEv100 = 0.0f;
        scene.postProcess.adaptationSpeedUp = 1.0f;
        scene.postProcess.adaptationSpeedDown = 2.0f;
        scene.deltaSeconds = std::log(2.0f);
        if (local) {
            auto &region = scene.regions.emplace_back();
            region.radius = 1.0f;
            region.fadeDistance = 1.0f;
            region.centre = scene.views.front().cameraPosition;
            region.exposure = exposure_mode::AUTOMATIC;
        }
        CONJURE_REQUIRE_OK(instance.render(scene));
        CONJURE_REQUIRE_OK(instance.render(scene));
        return scene;
    }

    void check_exposed_surface(renderer_type &instance, render_target_id target, f32 ev) {
        const auto image = instance.read_back(target);
        CONJURE_REQUIRE_OK(image);
        const f32 brightness = linear_luminance(image.value().pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2));
        const f32 expected = EXPOSURE_SURFACE_LUMINANCE / (1.2f * std::exp2(ev));
        CAPTURE(ev);
        CHECK(brightness / expected == doctest::Approx(1.0f).epsilon(0.05));
    }

    void check_local_adaptation(renderer_type &instance) {
        const auto game = make_target(instance, TARGET_SIZE);
        auto scene = local_exposure_scene(instance, game);
        check_exposed_surface(instance, game, 0.0f);
        // Both the previous target and measured EV are zero. At speed 1 this takes one half-step.
        scene.postProcess.minEv100 = 2.0f;
        scene.postProcess.maxEv100 = 2.0f;
        CONJURE_REQUIRE_OK(instance.render(scene));
        check_exposed_surface(instance, game, 1.0f);

        auto &region = scene.regions.front();
        region.exposure = exposure_mode::MANUAL;
        region.centre.x = 1.5f;
        scene.postProcess.manualEv100 = 3.0f;
        scene.postProcess.exposureCompensation = 1.0f;
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK_FALSE(instance.stats().executed("exposure_adapt"));
        check_exposed_surface(instance, game, 2.0f);
        // Leaving manual uses its compensated EV, even if the controls changed on the crossing frame.
        region.centre.x = 1.501f;
        scene.postProcess.manualEv100 = -1.0f;
        scene.postProcess.exposureCompensation = 0.0f;
        scene.postProcess.minEv100 = 0.0f;
        scene.postProcess.maxEv100 = 0.0f;
        CONJURE_REQUIRE_OK(instance.render(scene));
        check_exposed_surface(instance, game, 0.5f);

        // Re-enter, then switch off the last volume at exactly manual EV zero.
        region.centre.x = 0.0f;
        scene.postProcess.manualEv100 = 0.0f;
        CONJURE_REQUIRE_OK(instance.render(scene));
        check_exposed_surface(instance, game, 0.0f);
        scene.regions.clear();
        scene.postProcess.minEv100 = 2.0f;
        scene.postProcess.maxEv100 = 2.0f;
        CONJURE_REQUIRE_OK(instance.render(scene));
        check_exposed_surface(instance, game, 1.0f);
    }

    void check_mirrored_meshes(renderer_type &instance) {
        const render_target_id target = make_target(instance, TARGET_SIZE);
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id cube = instance.upload_mesh(test_asset_id(1), cubeMesh);
        // The front (+Z) face has tangent +X and bitangent +Y. After reflecting X the bitangent must
        // still point up. With the wrong sign, or the inside of the back face, N.L is close to zero.
        const texture_asset tilt = texture_asset::solid_colour(
          core::rgba8{128, 218, 218, 255},
          texture_colour_space::LINEAR,
          4,
          4
        );
        static_cast<void>(instance.upload_texture(test_asset_id(2), tilt));
        material_asset paint = white_rough();
        paint.desc().textures[static_cast<usize>(material_texture::NORMAL)] =
          assets::asset_ref<texture_asset>(test_asset_id(2));
        const gpu_material_id front = instance.upload_material(test_asset_id(3), paint);
        paint.desc().doubleSided = true;
        const gpu_material_id both = instance.upload_material(test_asset_id(4), paint);
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0, 0, 5), math::vec3(0), target, 0.9f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.environment = black_environment(instance, 5);
        scene.ssao.enabled = false;
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(0, -1, -1));
        sun.intensity = math::HALF_PI;
        sun.castsShadows = false;
        scene.lights.push_back(sun);
        const math::vec3 control(-1.25f, 0, 0);
        const math::vec3 centre(0);
        const math::vec3 right(1.25f, 0, 0);
        scene.meshes.push_back(instance_at(cube, front, control, cubeMesh.bounds()));
        scene.meshes.push_back(instance_at(cube, front, centre, cubeMesh.bounds()));
        scene.meshes.push_back(instance_at(cube, both, right, cubeMesh.bounds()));
        scene.meshes[1].worldFromLocal[0] *= -1.0f;
        scene.meshes[2].worldFromLocal[0] *= -1.0f;
        const math::mat4 clip = clip_from_world_of(view);
        for (const u32 samples : {1u, 4u}) {
            if ((instance.supported_msaa_sample_counts() & samples) == 0) {
                continue;
            }
            CAPTURE(samples);
            scene.antiAliasing.msaaSampleCount = samples;
            const core::image image = render_and_read(instance, scene, target);
            CHECK(instance.stats().msaaSampleCount == samples);
            const f32 reference = linear_luminance(pixel_at(image, clip, control));
            REQUIRE(reference > 0.35f);
            CHECK(linear_luminance(pixel_at(image, clip, centre)) == doctest::Approx(reference).epsilon(0.05));
            CHECK(linear_luminance(pixel_at(image, clip, right)) == doctest::Approx(reference).epsilon(0.05));
        }

        // Only a correctly wound sheet can block the sun. A closed cube could still cast from its far face.
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = instance.upload_mesh(test_asset_id(6), floorMesh);
        const gpu_material_id white = instance.upload_material(test_asset_id(7), white_rough());
        scene.meshes.clear();
        scene.meshes.push_back(instance_at(floor, white, centre, floorMesh.bounds()));
        scene.meshes.push_back(instance_at(floor, white, math::vec3(0, 1.5f, 0), floorMesh.bounds(), 0.025f));
        scene.meshes[1].worldFromLocal[0] *= -1.0f;
        scene.lights[0].direction = math::vec3(0, -1, 0);
        scene.lights[0].castsShadows = true;
        scene.lights[0].filter = shadow_filter::HARD;
        scene.shadows.enabled = true;
        scene.shadows.distance = 50.0f;
        view = look_at_view(math::vec3(0, 6, 6), centre, target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views[0] = view;
        const core::image shadow = render_and_read(instance, scene, target);
        const math::mat4 floorClip = clip_from_world_of(view);
        REQUIRE(linear_luminance(pixel_at(shadow, floorClip, math::vec3(2, 0, 0))) > 0.35f);
        CHECK(linear_luminance(pixel_at(shadow, floorClip, centre)) < 0.05f);
    }

    void check_orthographic_lamp(renderer_type &instance) {
        const render_target_id target = make_target(instance, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = instance.upload_mesh(test_asset_id(1), floorMesh);
        const gpu_material_id material = instance.upload_material(test_asset_id(2), white_rough());
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 3.0f, 1.0f), math::vec3(0.0f), target);
        view.cameraData.projection = projection_type::ORTHOGRAPHIC;
        view.cameraData.orthographicHeight = 20.0f;
        view.cameraData.farPlane = 100.0f;
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.ssao.enabled = false;
        scene.environment = black_environment(instance, 3);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));

        // This tile covers x = 5..7.5 all the way to the camera. Joining its far corners to the eye
        // would put the entire near part of the tile to the left of the light.
        light lamp = {};
        lamp.position = math::vec3(6.0f, 0.5f, 0.0f);
        lamp.range = 1.0f;
        scene.lights.push_back(lamp);
        const core::image image = render_and_read(instance, scene, target);
        const math::mat4 clip = clip_from_world_of(view);
        CHECK(linear_luminance(pixel_at(image, clip, math::vec3(6.0f, 0.0f, 0.0f))) > 0.2f);
        CHECK(linear_luminance(pixel_at(image, clip, math::vec3(0.0f))) < 0.01f);
    }

    // Pixel (64, 64) lies exactly on the axis. In the flat view a metre spans 16 pixels.
    constexpr math::uvec2 TINT_SIZE(129, 129);
    constexpr f32 TWO_CROSSINGS = 0.2775f;

    [[nodiscard]] render_view tint_view(render_target_id target, f32 height, bool flat) {
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, height), math::vec3(0.0f), target);
        view.flags = view_flags::NO_POST_PROCESS;
        if (flat) {
            view.cameraData.projection = projection_type::ORTHOGRAPHIC;
            view.cameraData.orthographicHeight = static_cast<f32>(TINT_SIZE.y) / 16.0f;
        }
        return view;
    }

    [[nodiscard]] std::shared_ptr<selection_outline> green_tint(const post_process_shape &shape, bool flat) {
        auto selected = std::make_shared<selection_outline>();
        selected->colour = {0, 255, 0, 255};
        selected->volumes.push_back(shape);
        selected->tintFromInside = flat;
        return selected;
    }

    // Only the selection contributes green. Allow the sRGB rounding of two successive blends, but insist
    // on the exact background where nothing should have reached the pixel.
    void check_tint(const core::image &image, u32 x, u32 y, f32 expected) {
        CAPTURE(x);
        CAPTURE(y);
        const u8 green = image.pixel(x, y).g;
        if (expected == 0.0f) {
            CHECK(green == 0);
        } else {
            CHECK(std::abs(srgb_to_linear(green) - expected) < 0.008f);
        }
    }

    void check_volume_fades(renderer_type &instance) {
        const auto target = make_target(instance, TINT_SIZE, false);
        render_scene scene = {};
        scene.views.push_back(tint_view(target, 10.0f, true));
        auto &view = scene.views.front();

        // The long side follows (4, 3) on screen in right/up coordinates. Walk normal to it in five-pixel
        // steps. The sphere has the same radius as the short half side. Its long-axis sample must miss.
        post_process_shape box = {};
        box.worldToBox = math::mat3(0.8f, -0.6f, 0.0f, 0.6f, 0.8f, 0.0f, 0.0f, 0.0f, 1.0f);
        box.halfSize = math::vec3(2.0f, 0.625f, 1.0f);
        post_process_shape sphere = {};
        sphere.radius = box.halfSize.y;
        for (auto shape : {box, sphere}) {
            CAPTURE(shape.radius);
            view.outline = green_tint(shape, true);
            const auto hard = render_and_read(instance, scene, target);
            check_tint(hard, 64, 64, TWO_CROSSINGS);
            check_tint(hard, 61, 60, TWO_CROSSINGS);
            check_tint(hard, 55, 52, 0.0f);
            check_tint(hard, 88, 46, shape.radius > 0.0f ? 0.0f : TWO_CROSSINGS);

            shape.fadeDistance = 1.25f;   // four more steps to the dashed line
            view.outline = green_tint(shape, true);
            const auto soft = render_and_read(instance, scene, target);
            // A quarter, half and three quarters of the way through smoothstep leave these fractions
            // of both crossings. A linear ramp or straight blending of the final tint gives different values.
            check_tint(soft, 58, 56, TWO_CROSSINGS);
            check_tint(soft, 55, 52, 1.0f - std::pow(0.85f, 1.6875f));
            check_tint(soft, 52, 48, 0.15f);
            check_tint(soft, 49, 44, 1.0f - std::pow(0.85f, 0.3125f));
            check_tint(soft, 46, 40, 0.0f);
            check_tint(soft, 43, 36, 0.0f);
        }

        // A perspective camera halfway through the fade halves the tint. Its near plane is another
        // 0.1 m in, at weight 0.57475, so the visible ray crosses 1.42525 boundaries.
        sphere.radius = 1.0f;
        sphere.fadeDistance = 2.0f;
        const auto through = [&](f32 z) {
            view = tint_view(target, z, false);
            view.outline = green_tint(sphere, false);
            return render_and_read(instance, scene, target);
        };
        check_tint(through(5.0f), 64, 64, TWO_CROSSINGS);
        check_tint(through(2.0f), 64, 64, 0.5f * (1.0f - std::pow(0.85f, 1.42525f)));
        const auto inside = through(0.5f);
        CHECK_FALSE(instance.stats().executed("selection_edge"));
        CHECK(colour_count(inside) == 1);
        check_tint(inside, 64, 64, 0.0f);
    }

    void check_volume_depth(renderer_type &instance) {
        const auto target = make_target(instance, TINT_SIZE);
        const auto neighbour = make_target(instance, TINT_SIZE);
        const auto quad = instance.upload_mesh(test_asset_id(1), mesh_asset::quad(1.5f));
        const auto red = unlit_emissive(math::vec3(1.0f, 0.0f, 0.0f), 1.0f);
        const auto solid = instance.upload_material(test_asset_id(2), red);
        auto glass = red;
        glass.desc().alphaMode = alpha_mode::BLEND;
        glass.desc().baseColourFactor.a = 0.5f;
        const auto pane = instance.upload_material(test_asset_id(3), glass);
        post_process_shape box = {};
        box.halfSize = math::vec3(1.0f);
        render_scene scene = {};
        scene.views.reserve(2);
        scene.views.push_back(tint_view(target, 6.0f, false));
        auto &view = scene.views.front();
        for (u32 samples : {1u, 4u}) {
            CAPTURE(samples);
            instance.set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = samples});
            view = tint_view(target, 6.0f, false);
            view.outline = green_tint(box, false);
            const auto wall = [&](f32 z) {
                scene.meshes = {slanted_quad(quad, solid, 1.5f, 0.0f, z)};
                return render_and_read(instance, scene, target);
            };
            const auto front = wall(2.0f);
            REQUIRE(front.pixel(64, 64).r == 255);
            check_tint(front, 64, 64, 0.0f);
            CHECK(instance.stats().msaaSampleCount == samples);
            CHECK(instance.stats().executed("msaa_depth_resolve") == (samples > 1));
            check_tint(wall(0.0f), 64, 64, 0.15f);
            check_tint(wall(-2.0f), 64, 64, TWO_CROSSINGS);

            // Flush with the front face, including a millimetre either way. No speckles or sudden
            // change in the patch that the face and wall cover in every frame.
            for (f32 z : {1.001f, 1.0f, 0.999f}) {
                CAPTURE(z);
                const auto touching = wall(z);
                for (u32 y = 56; y <= 72; ++y) {
                    for (u32 x = 56; x <= 72; ++x) {
                        CHECK(touching.pixel(x, y) == front.pixel(x, y));
                    }
                }
            }

            // A blended surface in front contributes red but no opaque depth. The middle belongs to both
            // volumes. Each flank belongs to one, and clearing selection restores the exact original image.
            view = tint_view(target, 6.0f, true);
            scene.meshes = {slanted_quad(quad, pane, 1.5f, 0.0f, 2.0f)};
            const auto bare = render_and_read(instance, scene, target);
            REQUIRE(srgb_to_linear(bare.pixel(64, 64).r) == doctest::Approx(0.5f).epsilon(0.01));
            CHECK_FALSE(instance.stats().executed("selection_edge"));
            auto left = box;
            left.centre.x = -0.625f;
            post_process_shape right = {};
            right.centre.x = 0.625f;
            right.radius = 1.0f;
            auto both = green_tint(left, true);
            both->volumes.push_back(right);
            view.outline = both;
            scene.views.push_back(tint_view(neighbour, 6.0f, true));
            const auto overlap = render_and_read(instance, scene, target);
            CHECK(instance.stats().msaaSampleCount == samples);
            check_tint(overlap, 48, 64, TWO_CROSSINGS);
            check_tint(overlap, 80, 64, TWO_CROSSINGS);
            check_tint(overlap, 64, 64, 1.0f - std::pow(0.85f, 4.0f));
            check_tint(overlap, 96, 64, 0.0f);
            CHECK(overlap.pixel(64, 64).r < overlap.pixel(48, 64).r);
            const auto beside = instance.read_back(neighbour);
            CONJURE_REQUIRE_OK(beside);
            CHECK(differing_pixels(beside.value(), math::uvec2(0), bare) == 0);
            scene.views.pop_back();
            view.outline.reset();
            CONJURE_REQUIRE_OK(instance.render(scene));
            const auto cleared = instance.read_back(target);
            CONJURE_REQUIRE_OK(cleared);
            CHECK(differing_pixels(cleared.value(), math::uvec2(0), bare) == 0);
        }
    }

    void check_flat_volume(renderer_type &instance) {
        const auto target = make_target(instance, TINT_SIZE);
        const auto quad = instance.upload_mesh(test_asset_id(1), mesh_asset::quad(0.5f));
        const auto red = instance.upload_material(test_asset_id(2), unlit_emissive(math::vec3(1.0f, 0.0f, 0.0f), 1.0f));
        render_scene scene = {};
        scene.meshes.push_back(slanted_quad(quad, red, 0.5f, 0.0f, 0.0f));
        post_process_shape deep = {};
        deep.halfSize = math::vec3(2.0f, 2.0f, 30.0f);
        // Panning a flat view into a deep volume leaves the same picture. Through the empty part we
        // see both boundaries, against the wall at the centre only the front one.
        for (f32 z : {40.0f, 10.0f}) {
            CAPTURE(z);
            scene.views = {tint_view(target, z, true)};
            scene.views.front().outline = green_tint(deep, true);
            const auto image = render_and_read(instance, scene, target);
            REQUIRE(image.pixel(64, 64).r > 0);
            check_tint(image, 64, 64, 0.15f);
            check_tint(image, 80, 64, TWO_CROSSINGS);
        }
    }

#if CONJURE_RHI_VULKAN
    /// <summary>
    /// Says so with MESSAGE when the software Vulkan device of a case runs without the Khronos validation layer, or
    /// without the debug-utils route its messages take to the log: the device then logged one of its two warnings
    /// into 'logs', and the case's check that no ERROR was logged shows nothing about SPIR-V the layer would refuse.
    /// The image checks of the case and the SPIR-V scans of test_shader_asset.cpp still stand.
    /// </summary>
    void note_missing_validation(const log_capture &logs) {
        if (logs.contains(core::log_level::WARN, "VK_LAYER_KHRONOS_validation is not installed") ||
            logs.contains(core::log_level::WARN, "API messages will not be routed")) {
            MESSAGE("the Vulkan validation layer does not report on this machine: the no-ERROR check of this case "
                    "exercises nothing, only its image checks do");
        }
    }
#endif
}

TEST_SUITE("renderer/gpu") {

    TEST_CASE("gpu - volume tint follows the turned box and sphere and fades as the eye enters [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        check_volume_fades(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - volume tint stops at opaque walls and stacks over glass with and without MSAA [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        check_volume_depth(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - flat volume tint keeps both crossings when the camera enters a deep box [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        check_flat_volume(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

#if CONJURE_RHI_VULKAN
    TEST_CASE("gpu - Vulkan volume tint follows the turned box and sphere and fades as the eye enters [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_volume_fades(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - Vulkan volume tint stops at opaque walls and stacks over glass with and without MSAA [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_volume_depth(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - Vulkan flat volume tint keeps both crossings when the camera enters a deep box [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_flat_volume(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE("gpu - mirrored cubes keep front lighting and a mirrored sheet casts a shadow [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        check_mirrored_meshes(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

#if CONJURE_RHI_VULKAN
    TEST_CASE("gpu - Vulkan keeps mirrored cube lighting and the mirrored sheet shadow [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_mirrored_meshes(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE("gpu - an off-axis point light reaches the floor in an orthographic view [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        check_orthographic_lamp(*fixture);
    }

#if CONJURE_RHI_VULKAN
    TEST_CASE("gpu - Vulkan keeps an off-axis point light in its orthographic tile [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_orthographic_lamp(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE("gpu - Skylight glow follows the transmitted beam above the horizon without baking again [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = {};
        const math::vec3 towards = glm::normalize(math::vec3(0.0f, 0.035f, -1.0f));
        auto view = look_at_view(math::vec3(0.0f), towards, target, 0.6f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        auto &sky = scene.skylight.emplace();
        CHECK(sky.glow == 0.0f);
        sky.sunSize = 1.6f;
        sky.strength = 0.2f;
        auto &sun = scene.lights.emplace_back();
        sun.type = light_type::DIRECTIONAL;
        sun.direction = -towards;
        sun.sourceRadius = math::radians(sky.sunSize * 0.5f);
        // A red transmitted beam against white incident sunlight distinguishes the shader inputs.
        sun.colour = math::vec3(1.0f, 0.0f, 0.0f);
        const auto plain = render_and_read(*fixture, scene, target);
        const u32 steady = fixture->stats().dispatches;
        const auto draw = [&]() {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            auto pixels = fixture->read_back(target);
            CONJURE_REQUIRE_OK(pixels);
            return std::move(pixels).value();
        };
        sky.glow = 4.0f;
        const auto halo = draw();
        CHECK(fixture->stats().dispatches == steady);
        // At this field of view the radius spans three pixels and the horizon is seven pixels below centre.
        CHECK(halo.pixel(71, 64).r > halo.pixel(78, 64).r);
        CHECK(halo.pixel(78, 64).r > plain.pixel(78, 64).r);
        CHECK(halo.pixel(71, 64).g == plain.pixel(71, 64).g);
        CHECK(halo.pixel(71, 64).b == plain.pixel(71, 64).b);
        CHECK(halo.pixel(64, 75) == plain.pixel(64, 75));
        CHECK(halo.pixel(78, 64).r > halo.pixel(94, 64).r);
        CHECK(halo.pixel(94, 64).r > plain.pixel(94, 64).r);
        // The halo ends a quarter turn from the sun, so the sky behind the camera keeps its colours.
        auto behind = look_at_view(math::vec3(0.0f), math::vec3(0.0f, 0.2f, 1.0f), target, 0.6f);
        behind.flags = view.flags;
        scene.views.front() = behind;
        const auto away = draw();
        sky.glow = 0.0f;
        const auto awayPlain = draw();
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                CHECK(away.pixel(x, y) == awayPlain.pixel(x, y));
            }
        }
        scene.views.front() = view;
        const auto restored = draw();
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                CHECK(restored.pixel(x, y) == plain.pixel(x, y));
            }
        }
        // Turning refreshes one sky, one diffuse and six reflection levels even with two views.
        scene.views.push_back(view);
        scene.views.back().target = make_target(*fixture, TARGET_SIZE);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 pair = fixture->stats().dispatches;
        sun.direction = glm::normalize(math::vec3(0.1f, -0.5f, 1.0f));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().dispatches == pair + 8);
        sky.haze += 0.25f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().dispatches == pair + 10);
    }

    TEST_CASE("gpu - a lit sphere shades brightest at the centre, dark at the rim and black outside [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white_rough());

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, 0.6f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);   // from the camera toward the sphere
        sun.intensity = math::HALF_PI;                    // Lambert: albedo / pi * E = 0.5 at the centre
        sun.castsShadows = false;
        scene.lights.push_back(sun);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;

        CONJURE_REQUIRE_OK(fixture->render(scene));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 1);
        CHECK(fixture->stats().instancesDrawn >= 1);   // the prepass and the forward pass both reference it
        core::result<core::image> readBack = fixture->read_back(target);
        CONJURE_REQUIRE_OK(readBack);
        const core::image &image = readBack.value();
        REQUIRE(image.width() == TARGET_SIZE.x);
        REQUIRE(image.height() == TARGET_SIZE.y);

        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const core::rgba8 centre = pixel_at(image, clipFromWorld, math::vec3(0.0f, 0.0f, 1.0f));
        const core::rgba8 mid = pixel_at(image, clipFromWorld, glm::normalize(math::vec3(0.7f, 0.0f, 0.7f)));
        const core::rgba8 rim = pixel_at(image, clipFromWorld, glm::normalize(math::vec3(0.97f, 0.0f, 0.24f)));
        const core::rgba8 corner = image.pixel(2, 2);
        CHECK(corner.r == 0);
        CHECK(corner.g == 0);
        CHECK(corner.b == 0);
        CHECK(centre.a == 255);
        const f32 centreLinear = linear_luminance(centre);
        const f32 midLinear = linear_luminance(mid);
        const f32 rimLinear = linear_luminance(rim);
        CHECK(centreLinear > midLinear);
        CHECK(midLinear > rimLinear);
        // Lambert with the fallback ambient (radiance 0.25 -> 0.25 * albedo): 0.5 + 0.25 at the centre.
        CHECK(centreLinear == doctest::Approx(0.75f).epsilon(0.25));
        // White material: the shading is grey.
        CHECK(std::abs(static_cast<i32>(centre.r) - static_cast<i32>(centre.g)) <= 2);
        CHECK(std::abs(static_cast<i32>(centre.g) - static_cast<i32>(centre.b)) <= 2);

        // The mean linear luminance of the projected disc follows the analytic cosine average
        // (2/3 of the peak sun term) plus the ambient: 2/3 * 0.5 + 0.25 = 0.583.
        CHECK(sphere_disc_luminance(image, clipFromWorld) == doctest::Approx(0.583f).epsilon(0.3));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - #445 two tints share one draw per pass and white preserves material pixels [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        material_asset surface = {};
        surface.desc().unlit = true;
        surface.desc().baseColourFactor = math::vec4(0.25f, 0.75f, 0.5f, 1.0f);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), surface);
        render_scene scene = exposure_scene(target, exposure_mode::MANUAL);
        scene.views[0].flags = view_flags::NO_POST_PROCESS;
        const math::vec2 size(TARGET_SIZE);
        const f32 half = size.x * 0.5f;
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(0.0f), size));
        const core::image plain = render_and_read(*fixture, scene, target);
        const u32 draws = fixture->stats().drawCalls;
        scene.meshes[0] = quad_over_pixels(quad, material, math::vec2(0.0f), math::vec2(half, size.y));
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(half, 0.0f), size));
        scene.meshes[0].colour = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);
        scene.meshes[1].colour = math::vec4(0.0f, 1.0f, 0.0f, 1.0f);
        const core::image tinted = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().drawCalls == draws);
        const core::rgba8 left = tinted.pixel(TARGET_SIZE.x / 4, TARGET_SIZE.y / 2);
        const core::rgba8 right = tinted.pixel(3 * TARGET_SIZE.x / 4, TARGET_SIZE.y / 2);
        const core::rgba8 original = plain.pixel(TARGET_SIZE.x / 4, TARGET_SIZE.y / 2);
        CHECK(left.r == original.r);
        CHECK(left.r > 0);
        CHECK(left.g == 0);
        CHECK(left.b == 0);
        CHECK(right.g == original.g);
        CHECK(right.g > left.r);
        CHECK(right.r == 0);
        CHECK(right.b == 0);
        scene.meshes[0].colour = math::vec4(1.0f);
        scene.meshes[1].colour = math::vec4(1.0f);
        CHECK(render_and_read(*fixture, scene, target) == plain);
    }

    TEST_CASE("gpu - #445 masked instance alpha cuts the same hole in colour, depth, and shadows [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());
        material_asset masked = {};
        masked.desc().alphaMode = alpha_mode::MASK;
        masked.desc().unlit = true;
        masked.desc().baseColourFactor = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);
        const gpu_material_id mask = fixture->upload_material(test_asset_id(4), masked);
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 6.0f, 6.0f), math::vec3(0.0f), target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.ssao.enabled = false;
        scene.shadows.distance = 50.0f;
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, -1.0f, 0.0f);
        sun.intensity = math::PI;
        sun.castsShadows = true;
        sun.filter = shadow_filter::HARD;
        scene.lights.push_back(sun);
        const math::vec3 centre(0.0f, 1.5f, 0.0f);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        scene.meshes.push_back(instance_at(cube, mask, centre, cubeMesh.bounds()));
        const math::mat4 clip = clip_from_world_of(view);
        const core::image solid = render_and_read(*fixture, scene, target);
        REQUIRE(pixel_at(solid, clip, centre).g == 0);
        REQUIRE(pixel_at(solid, clip, centre).r > 200);
        scene.meshes[1].colour.a = 0.25f;
        const core::image cut = render_and_read(*fixture, scene, target);
        CHECK(pixel_at(cut, clip, centre).g > 50);
        const math::vec3 below(0.0f);
        CHECK(linear_luminance(pixel_at(cut, clip, below)) > 1.5f * linear_luminance(pixel_at(solid, clip, below)));
    }

    TEST_CASE("gpu - a point light is even inside its inner range and fades to its range by its attenuation [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white_rough());
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 6.0f, 6.0f), math::vec3(0.0f), target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.ssao.enabled = false;
        scene.environment = black_environment(*fixture, 3);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        light lamp = {};
        lamp.position = math::vec3(0.0f, 2.0f, 0.0f);
        lamp.range = 6.0f;
        const math::mat4 clip = clip_from_world_of(view);
        // The lamp is 2, 2.5 and 3.124 m away from these points of the floor.
        constexpr std::array<f32, 3> ASIDE = {0.0f, 1.5f, 2.4f};
        std::array<f32, 3> distances = {};
        for (usize index = 0; index < ASIDE.size(); ++index) {
            distances[index] = std::hypot(lamp.position.y, ASIDE[index]);
        }
        const auto image_of = [&](light value, f32 brightest) {
            // About 0.7 on the floor where the lamp is 'brightest'.
            value.intensity = 0.7f * math::PI / brightest;
            scene.lights.assign(1, value);
            return render_and_read(*fixture, scene, target);
        };
        const auto floor_of = [&](const light &value, f32 brightest) {
            const core::image image = image_of(value, brightest);
            std::array<f32, 3> result = {};
            for (usize index = 0; index < ASIDE.size(); ++index) {
                result[index] = linear_luminance(pixel_at(image, clip, math::vec3(ASIDE[index], 0.0f, 0.0f)));
            }
            return result;
        };
        const auto natural = [&](f32 distance, f32 inner, f32 range) {
            const f32 share = std::max(distance - inner, 0.0f) / (range - inner);
            const f32 window = 1.0f - share * share * share * share;
            const f32 radius = std::max(distance, inner);
            return window * window / (radius * radius);
        };
        const f32 plainBrightest = natural(distances[0], 0.0f, 6.0f);
        const std::array<f32, 3> plain = floor_of(lamp, plainBrightest);
        REQUIRE(plain[2] > 0.1f);
        // The floor turns away from the lamp alike in every image, so a share of the plain one is the fade alone.
        const auto fades = [&](const light &value, f32 brightest, const std::array<f32, 3> &expected) {
            const std::array<f32, 3> lit = floor_of(value, brightest);
            for (usize index = 0; index < ASIDE.size(); ++index) {
                CAPTURE(index);
                const f32 measured = lit[index] * brightest / plain[index] *
                  natural(distances[index], 0.0f, 6.0f) / plainBrightest;
                CHECK(measured == doctest::Approx(expected[index]).epsilon(0.03));
            }
        };

        SUBCASE("Natural keeps its brightness inside the inner range and fades by the distance past it") {
            lamp.innerRange = 2.5f;
            fades(lamp, 0.16f, {
              natural(distances[0], 2.5f, 6.0f), natural(distances[1], 2.5f, 6.0f), natural(distances[2], 2.5f, 6.0f),
            });
        }
        SUBCASE("Smooth is whole inside the inner range and fades by its falloff past it") {
            lamp.innerRange = 2.2f;
            lamp.attenuation = light_attenuation::SMOOTH;
            for (const f32 falloff : {0.5f, 1.0f, 4.0f}) {
                CAPTURE(falloff);
                lamp.falloff = falloff;
                const auto smooth = [&](f32 distance) {
                    const f32 share = std::max(distance - 2.2f, 0.0f) / (6.0f - 2.2f);
                    return std::pow(1.0f - share * share * (3.0f - 2.0f * share), falloff);
                };
                fades(lamp, 1.0f, {smooth(distances[0]), smooth(distances[1]), smooth(distances[2])});
            }
        }
        SUBCASE("an inner range as wide as the range, or wider, ends at the range") {
            lamp.range = 2.8f;
            for (const light_attenuation attenuation : {light_attenuation::NATURAL, light_attenuation::SMOOTH}) {
                CAPTURE(static_cast<u32>(attenuation));
                lamp.attenuation = attenuation;
                const f32 inside = attenuation == light_attenuation::SMOOTH ? 1.0f : 1.0f / (2.8f * 2.8f);
                for (const f32 inner : {2.8f, 9.0f}) {
                    CAPTURE(inner);
                    lamp.innerRange = inner;
                    fades(lamp, inside, {inside, inside, 0.0f});
                }
            }
        }
        SUBCASE("a value past its limits counts as the limit, one that is no number as none") {
            const auto same = [&](const light &first, const light &second) {
                const core::image a = image_of(first, 1.0f);
                const core::image b = image_of(second, 1.0f);
                return std::ranges::equal(a.pixels(), b.pixels());
            };
            light limit = lamp;
            limit.attenuation = light_attenuation::SMOOTH;
            light past = limit;
            limit.falloff = 8.0f;
            past.falloff = 100.0f;
            CHECK(same(limit, past));
            limit.falloff = 0.1f;
            past.falloff = -1.0f;
            CHECK(same(limit, past));
            limit.falloff = 1.0f;
            past.falloff = std::numeric_limits<f32>::quiet_NaN();
            CHECK(same(limit, past));
            past = lamp;
            past.innerRange = std::numeric_limits<f32>::quiet_NaN();
            CHECK(same(lamp, past));
            past.innerRange = -3.0f;
            CHECK(same(lamp, past));
        }
        SUBCASE("a spot light's aim is not taken for an inner range") {
            // Aimed at the middle point, where its cone is whole, it is as bright there as the point light.
            lamp.range = 2.9f;
            const f32 brightest = natural(distances[1], 0.0f, 2.9f);
            const f32 round = floor_of(lamp, brightest)[1];
            REQUIRE(round > 0.1f);
            lamp.type = light_type::SPOT;
            lamp.direction = math::vec3(0.6f, -0.8f, 0.0f);
            lamp.innerConeRadians = 0.5f;
            lamp.outerConeRadians = 0.9f;
            CHECK(floor_of(lamp, brightest)[1] == doctest::Approx(round).epsilon(0.03));
        }
        SUBCASE("a spot light and a directional light take no notice of them") {
            for (const light_type type : {light_type::SPOT, light_type::DIRECTIONAL}) {
                CAPTURE(static_cast<u32>(type));
                light other = lamp;
                other.type = type;
                other.outerConeRadians = 0.9f;
                const core::image before = image_of(other, type == light_type::SPOT ? plainBrightest : 1.0f);
                REQUIRE(linear_luminance(pixel_at(before, clip, math::vec3(0.0f))) > 0.3f);
                other.innerRange = 2.5f;
                other.attenuation = light_attenuation::SMOOTH;
                other.falloff = 3.0f;
                const core::image after = image_of(other, type == light_type::SPOT ? plainBrightest : 1.0f);
                CHECK(std::ranges::equal(before.pixels(), after.pixels()));
            }
        }
    }

    TEST_CASE("gpu - a floor pixel under a cube is darker than one in the open under a shadowing sun [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 6.0f, 6.0f), math::vec3(0.0f), target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        mesh_instance box = instance_at(cube, material, math::vec3(0.0f, 1.5f, 0.0f), cubeMesh.bounds());
        scene.meshes.push_back(box);
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, -1.0f, 0.0f);
        sun.intensity = math::PI;
        sun.castsShadows = true;
        sun.filter = shadow_filter::HARD;
        scene.lights.push_back(sun);
        scene.ssao.enabled = false;
        scene.shadows.distance = 50.0f;

        const auto renderAndRead = [&]() -> core::image {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            core::result<core::image> readBack = fixture->read_back(target);
            CONJURE_REQUIRE_OK(readBack);
            return std::move(readBack).value();
        };
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const core::image shadowed = renderAndRead();
        CHECK(fixture->stats().shadowCascadesRendered == MAX_SHADOW_CASCADES);
        const core::rgba8 underCube = pixel_at(shadowed, clipFromWorld, math::vec3(0.0f, 0.0f, 0.0f));
        const core::rgba8 open = pixel_at(shadowed, clipFromWorld, math::vec3(3.0f, 0.0f, 0.0f));
        const f32 underLinear = linear_luminance(underCube);
        const f32 openLinear = linear_luminance(open);
        CHECK(openLinear > 0.5f);                       // sun from above on a white floor plus ambient
        CHECK(underLinear < openLinear * 0.6f);         // only the ambient remains in the shadow
        CHECK(underLinear > 0.05f);                     // ambient keeps it from being black

        // Without shadows both floor pixels receive the sun and the difference vanishes.
        scene.shadows.enabled = false;
        const core::image unshadowed = renderAndRead();
        CHECK(fixture->stats().shadowCascadesRendered == 0);
        const f32 underUnshadowed = linear_luminance(pixel_at(unshadowed, clipFromWorld, math::vec3(0.0f)));
        const f32 openUnshadowed = linear_luminance(pixel_at(unshadowed, clipFromWorld, math::vec3(3.0f, 0.0f, 0.0f)));
        CHECK(underUnshadowed == doctest::Approx(openUnshadowed).epsilon(0.1));
        CHECK(underUnshadowed > underLinear * 1.5f);

        // PCF and PCSS produce a shadow as well.
        scene.shadows.enabled = true;
        for (const shadow_filter filter : {shadow_filter::PCF, shadow_filter::PCSS}) {
            scene.lights[0].filter = filter;
            const core::image filtered = renderAndRead();
            const f32 filteredUnder = linear_luminance(pixel_at(filtered, clipFromWorld, math::vec3(0.0f)));
            const f32 filteredOpen = linear_luminance(pixel_at(filtered, clipFromWorld, math::vec3(3.0f, 0.0f, 0.0f)));
            CAPTURE(static_cast<int>(filter));
            CHECK(filteredUnder < filteredOpen * 0.6f);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - a tilted receiver facing the sun is not self-shadowed under the reverse-Z bias [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white_rough());

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, 0.6f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(0.0f, -1.0f, -1.0f));   // from above and behind the camera
        sun.intensity = math::PI;
        sun.castsShadows = true;
        sun.filter = shadow_filter::HARD;
        scene.lights.push_back(sun);
        scene.ssao.enabled = false;
        scene.shadows.distance = 50.0f;

        const auto renderAndRead = [&]() -> core::image {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            core::result<core::image> readBack = fixture->read_back(target);
            CONJURE_REQUIRE_OK(readBack);
            return std::move(readBack).value();
        };
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        // Receivers on the lit hemisphere at 40 and 58 degrees to the sun: a bias of the wrong sign
        // pushes the stored sphere toward the light past the normal offset and darkens them (acne).
        const std::array<math::vec3, 2> receivers = {
          glm::normalize(math::vec3(0.5f, 0.3f, 0.8f)),
          glm::normalize(math::vec3(0.8f, 0.2f, 0.55f)),
        };
        const core::image shadowed = renderAndRead();
        CHECK(fixture->stats().shadowCascadesRendered == MAX_SHADOW_CASCADES);
        scene.shadows.enabled = false;
        const core::image unshadowed = renderAndRead();
        for (const math::vec3 &receiver : receivers) {
            CAPTURE(receiver.x);
            const f32 lit = linear_luminance(pixel_at(unshadowed, clipFromWorld, receiver));
            const f32 tested = linear_luminance(pixel_at(shadowed, clipFromWorld, receiver));
            CHECK(lit > 0.3f);
            CHECK(tested == doctest::Approx(lit).epsilon(0.1));
        }
        // The hemisphere facing away from the sun is in its own shadow either way (ambient only).
        const math::vec3 away = glm::normalize(math::vec3(0.0f, -0.8f, 0.6f));
        const f32 back = linear_luminance(pixel_at(shadowed, clipFromWorld, away));
        CHECK(back < 0.4f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - PCSS on the cascades filters differently from PCF and keeps the shadow [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 6.0f, 6.0f), math::vec3(0.0f), target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        scene.meshes.push_back(instance_at(cube, material, math::vec3(0.0f, 1.5f, 0.0f), cubeMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, -1.0f, 0.0f);
        sun.intensity = math::PI;
        sun.castsShadows = true;
        sun.sourceRadius = 0.3f;   // a wide sun: the penumbra under the cube spans several texels
        scene.lights.push_back(sun);
        scene.ssao.enabled = false;
        scene.shadows.distance = 50.0f;

        const auto renderAndRead = [&](shadow_filter filter) -> core::image {
            scene.lights[0].filter = filter;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            core::result<core::image> readBack = fixture->read_back(target);
            CONJURE_REQUIRE_OK(readBack);
            return std::move(readBack).value();
        };
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const core::image pcf = renderAndRead(shadow_filter::PCF);
        const core::image pcss = renderAndRead(shadow_filter::PCSS);
        const core::image pcfAgain = renderAndRead(shadow_filter::PCF);
        const auto differing = [](const core::image &a, const core::image &b) {
            u32 count = 0;
            for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
                for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                    const core::rgba8 left = a.pixel(x, y);
                    const core::rgba8 right = b.pixel(x, y);
                    if (std::abs(static_cast<i32>(left.r) - static_cast<i32>(right.r)) > 2) {
                        ++count;
                    }
                }
            }
            return count;
        };
        CHECK(differing(pcf, pcfAgain) == 0);   // the frame is deterministic
        CHECK(differing(pcf, pcss) > 0);         // PCSS is its own filter, not PCF under another name
        const f32 underCube = linear_luminance(pixel_at(pcss, clipFromWorld, math::vec3(0.0f)));
        const f32 open = linear_luminance(pixel_at(pcss, clipFromWorld, math::vec3(3.0f, 0.0f, 0.0f)));
        CHECK(open > 0.5f);
        CHECK(underCube < open * 0.6f);
        CHECK(underCube > 0.05f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a view that hides the caster's layer gets its spot shadow from the shared atlas [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The frame's one local-light shadow atlas culls its casters with the union of the layer masks of every
        // view that draws with shadows and is not isolated (F377 option A). View A renders only the floor's layer,
        // view B the caster's as well; the cube above the floor shadows the floor's origin in both, in A through
        // B's mask.
        log_capture logs = {};
        spot_atlas_fixture atlas = make_spot_atlas_fixture();
        atlas.scene.views = {atlas.viewA, atlas.viewB};

        // Expected (measured on WARP: 0.745 and 0.254): the reference is the spot's ~0.49 plus the 0.25 fallback
        // ambient (FALLBACK_ENVIRONMENT_RADIANCE), ~0.75, so the ambient alone lifts it over the 0.5 precondition;
        // in the umbra only the ambient remains, ~0.25, a ratio of ~1/3 under the 0.6 bound of the sun cases.
        // The reference: the same frame with the cube casting no shadow.
        atlas.scene.meshes[spot_atlas_fixture::CASTER_INDEX].castsShadows = false;
        const std::array<f32, 2> reference = origin_luminances(atlas);
        REQUIRE(reference[0] > 0.5f);
        REQUIRE(reference[1] > 0.5f);

        atlas.scene.meshes[spot_atlas_fixture::CASTER_INDEX].castsShadows = true;
        const std::array<f32, 2> shadowed = origin_luminances(atlas);
        CHECK(atlas.fixture->stats().viewsRendered == 2);
        CHECK(atlas.fixture->stats().shadowTilesAllocated == 1);
        CHECK(atlas.fixture->stats().count("shadow_atlas") == 1);   // one atlas render serves both views
        CHECK(shadowed[0] < 0.6f * reference[0]);                    // A: the cube's layer reaches the atlas through B
        CHECK(shadowed[1] < 0.6f * reference[1]);
        CHECK(shadowed[0] > 0.05f);                                  // the fallback ambient keeps the umbra lit
        CHECK(shadowed[1] > 0.05f);
        CHECK(std::abs(shadowed[0] - shadowed[1]) <= 0.05f * shadowed[1]);   // both views sample the same atlas
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - an isolated view's spot shadow leaves out the caster its layers hide in either view order [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // View A carries ISOLATED_SHADOWS: its atlas casters are those on its own mask, the floor's layer, so the
        // cube casts no spot shadow on A's floor, while B's casters are the union of the views that are not
        // isolated, B's own mask. The two atlas content keys differ (0b01 and 0b11), so every frame renders the one
        // atlas texture twice, each time just before the view that samples it, in the views' order. In [A, B], B's
        // render must put the cube back over A's content; in [B, A], A's render overwrites the atlas B has just
        // sampled, the write after read of a persistent texture across views. Either order reads on A's floor the
        // unshadowed reference and on B's the umbra.
        log_capture logs = {};
        spot_atlas_fixture atlas = make_spot_atlas_fixture();
        atlas.viewA.flags |= view_flags::ISOLATED_SHADOWS;
        SUBCASE("view order [A, B]: B's atlas render restores the cube over A's floor-only content") {
            atlas.scene.views = {atlas.viewA, atlas.viewB};
        }
        SUBCASE("view order [B, A]: A's atlas render follows B's sampling of the union content") {
            atlas.scene.views = {atlas.viewB, atlas.viewA};
        }

        // The reference: the same frame with the cube casting no shadow.
        atlas.scene.meshes[spot_atlas_fixture::CASTER_INDEX].castsShadows = false;
        const std::array<f32, 2> reference = origin_luminances(atlas);
        REQUIRE(reference[0] > 0.5f);
        REQUIRE(reference[1] > 0.5f);

        atlas.scene.meshes[spot_atlas_fixture::CASTER_INDEX].castsShadows = true;
        const std::array<f32, 2> shadowed = origin_luminances(atlas);
        CHECK(atlas.fixture->stats().viewsRendered == 2);
        CHECK(atlas.fixture->stats().shadowTilesAllocated == 1);
        CHECK(atlas.fixture->stats().count("shadow_atlas") == 2);    // one atlas render per content key
        CHECK(std::abs(shadowed[0] - reference[0]) <= 0.1f * reference[0]);   // A: only the floor is in its atlas
        CHECK(shadowed[1] < 0.6f * reference[1]);                    // B: the cube is back in the atlas
        CHECK(shadowed[1] > 0.05f);                                  // the fallback ambient keeps the umbra lit
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - an isolated view between two shared views gets its own atlas and the second shared view the "
              "union again [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The view order [B, A, C], C a copy of B into a third target, is the shared, isolated, shared order of a
        // screenshot frame: the content key changes twice (0b11, 0b01, 0b11), so the one atlas texture is rendered
        // three times in a frame. A's render writes over the union content B has just sampled (write after read),
        // then C's render puts the cube back over the floor-only content A has just sampled. A reads the
        // unshadowed reference on its floor, B and C the umbra.
        log_capture logs = {};
        spot_atlas_fixture atlas = make_spot_atlas_fixture();
        atlas.viewA.flags |= view_flags::ISOLATED_SHADOWS;
        render_view viewC = atlas.viewB;
        viewC.target = make_target(*atlas.fixture, TARGET_SIZE);
        atlas.scene.views = {atlas.viewB, atlas.viewA, viewC};
        // origin_luminances renders the frame and reads A and B; C has B's camera, so the same pixel is the origin.
        const auto originOfC = [&]() -> f32 {
            core::result<core::image> readBack = atlas.fixture->read_back(viewC.target);
            CONJURE_REQUIRE_OK(readBack);
            return linear_luminance(pixel_at(readBack.value(), clip_from_world_of(viewC), math::vec3(0.0f)));
        };

        // The reference: the same frame with the cube casting no shadow.
        atlas.scene.meshes[spot_atlas_fixture::CASTER_INDEX].castsShadows = false;
        const std::array<f32, 2> reference = origin_luminances(atlas);
        const f32 referenceC = originOfC();
        REQUIRE(reference[0] > 0.5f);
        REQUIRE(reference[1] > 0.5f);
        REQUIRE(referenceC > 0.5f);

        atlas.scene.meshes[spot_atlas_fixture::CASTER_INDEX].castsShadows = true;
        const std::array<f32, 2> shadowed = origin_luminances(atlas);
        const f32 shadowedC = originOfC();
        CHECK(atlas.fixture->stats().viewsRendered == 3);
        CHECK(atlas.fixture->stats().shadowTilesAllocated == 1);
        CHECK(atlas.fixture->stats().count("shadow_atlas") == 3);    // one atlas render per change of content key
        // The bounds are those of the two atlas cases above: the floor cannot shadow its own top, so A differs from
        // its reference only by the 8-bit read-back (the design's 10%); the umbra keeps only the ~0.25 fallback
        // ambient of a ~0.75 reference (measured 0.254 and 0.745 in the shared case), a ratio of ~1/3 under 0.6.
        CHECK(std::abs(shadowed[0] - reference[0]) <= 0.1f * reference[0]);   // A: only the floor is in its atlas
        CHECK(shadowed[1] < 0.6f * reference[1]);                    // B: the union content, before A's render
        CHECK(shadowedC < 0.6f * referenceC);                        // C: the cube is back in the atlas after A
        CHECK(shadowedC > 0.05f);                                    // the fallback ambient keeps the umbra lit
        // B and C see the same camera and the same atlas content, so they agree as the shared views of F377 A do.
        CHECK(std::abs(shadowed[1] - shadowedC) <= 0.05f * shadowedC);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - the post-processed frame of an emissive quad is non-black and the bloom chain runs [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset quadMesh = mesh_asset::quad(1.0f);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);
        material_asset glowing = {};
        glowing.desc().unlit = true;
        glowing.desc().baseColourFactor = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        glowing.desc().emissiveFactor = math::vec3(1.0f, 0.5f, 0.0f);
        glowing.desc().emissiveStrength = 4.0f;
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), glowing);
        render_scene scene = {};
        const render_view view = look_at_view(math::vec3(0.0f, 0.0f, 3.0f), math::vec3(0.0f), target, 0.9f);
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(quad, material, math::vec3(0.0f), quadMesh.bounds()));
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.manualEv100 = 0.0f;
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        const std::array<tonemap_operator, 3> operators = {
          tonemap_operator::ACES_FITTED, tonemap_operator::REINHARD_EXTENDED, tonemap_operator::AGX
        };
        for (const tonemap_operator operatorValue : operators) {
            scene.postProcess.tonemap = operatorValue;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().executed("bloom_down_0"));
            CHECK(fixture->stats().executed("bloom_up_0"));
            CHECK(fixture->stats().executed("tonemap"));
            CHECK_FALSE(fixture->stats().executed("exposure_histogram"));
            core::result<core::image> readBack = fixture->read_back(target);
            CONJURE_REQUIRE_OK(readBack);
            const core::rgba8 centre = pixel_at(readBack.value(), clip_from_world_of(view), math::vec3(0.0f));
            CAPTURE(static_cast<int>(operatorValue));
            CHECK(centre.r > 100);
            CHECK(centre.r >= centre.g);
            CHECK(centre.g > centre.b);
            // Bloom spreads light past the quad's edge.
            const core::rgba8 beside = pixel_at(
              readBack.value(),
              clip_from_world_of(view),
              math::vec3(1.15f, 0.0f, 0.0f)
            );
            CHECK(beside.r > 0);
        }
        // Automatic exposure runs the histogram and converges to a non-black frame too.
        scene.postProcess.exposure = exposure_mode::AUTOMATIC;
        scene.deltaSeconds = 1.0f;
        for (u32 frame = 0; frame < 8; ++frame) {
            CONJURE_REQUIRE_OK(fixture->render(scene));
        }
        CHECK(fixture->stats().executed("exposure_histogram"));
        CHECK(fixture->stats().executed("exposure_adapt"));
        core::result<core::image> adapted = fixture->read_back(target);
        CONJURE_REQUIRE_OK(adapted);
        CHECK(pixel_at(adapted.value(), clip_from_world_of(view), math::vec3(0.0f)).r > 60);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - under the uniform fallback sky a smooth grey metal sphere reflects more than a rough "
              "one [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id smooth = fixture->upload_material(test_asset_id(2), grey_metal(0.05f));
        const gpu_material_id rough = fixture->upload_material(test_asset_id(3), grey_metal(1.0f));

        // No lights, no shadows, no SSAO: a metal is lit by the split-sum specular of the constant
        // fallback sky alone, so only the BRDF lookup table tells the two spheres apart.
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, 0.6f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const auto discLuminance = [&](gpu_material_id material) {
            scene.meshes.clear();
            scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
            return sphere_disc_luminance(render_and_read(*fixture, scene, target), clipFromWorld);
        };
        const f32 smoothLuminance = discLuminance(smooth);
        const f32 roughLuminance = discLuminance(rough);
        CAPTURE(smoothLuminance);
        CAPTURE(roughLuminance);
        // About 0.5 and 0.3 of the sky radiance; the table baked upside down swapped them.
        CHECK(smoothLuminance > roughLuminance * 1.1f);
        CHECK(smoothLuminance == doctest::Approx(0.5f * FALLBACK_ENVIRONMENT_RADIANCE).epsilon(0.2));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - GTAO darkens the floor beside a wall equally far along x and y on a 2:1 target [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The horizon search measured its step in units of the target's width along both axes, so on a 2:1
        // target it searched half as far vertically. The thickness heuristic, at most 1, ends the occlusion of
        // a wall about half a radius away, so a reach that only the full search has is shown through the
        // projected radius's clamp (CONJURE_GTAO_MAX_RADIUS_PIXELS, 128 half-resolution pixels) instead: with
        // a 10 m radius the search reaches 128 pixels, 0.5 m of floor in this view, while the falloff ends at
        // 20 m. Walls 0.28 to 0.38 m from the floor patch at the centre lie beyond the 0.25 m the vertical
        // search reached. One pair of walls stands across x and one across z, each read against the bare
        // floor through the ambient-occlusion debug view. Measured on WARP: 0.549 along x and 0.547 along z (0.505
        // along both before the horizons of a slice were read on their own sides); with the step measured in the
        // width, 0.547 along x and 0 along z.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        constexpr math::uvec2 WIDE = math::uvec2(1024, 512);
        const render_target_id target = make_target(*fixture, WIDE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        // From 6 m the view covers 0.5 m of floor above and below the centre: nearly orthographic, so the bare
        // floor is unoccluded and the walls' faces hardly show.
        render_scene scene = {};
        render_view view = top_down_view(6.0f, target, 2.0f * std::atan(0.5f / 6.0f));
        view.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        scene.shadows.enabled = false;
        scene.ssao.radius = MAX_SSAO_RADIUS;
        scene.ssao.thickness = 1.0f;
        scene.ssao.intensity = 3.0f;
        const core::image bare = render_and_read(*fixture, scene, target);

        // 0.4 m high walls, 0.3 m thick and 1 m long, whose inner faces stand 0.33 m from the centre.
        constexpr f32 NEAR_FACE = 0.33f;
        constexpr f32 FAR_FACE = NEAR_FACE + 0.3f;
        constexpr f32 HEIGHT = 0.4f;
        constexpr f32 HALF_LENGTH = 0.5f;
        const math::vec3 acrossX(FAR_FACE - NEAR_FACE, HEIGHT, 2.0f * HALF_LENGTH);
        const math::vec3 acrossZ(2.0f * HALF_LENGTH, HEIGHT, FAR_FACE - NEAR_FACE);
        const math::vec3 positiveX(NEAR_FACE, 0.0f, -HALF_LENGTH);
        const math::vec3 negativeX(-FAR_FACE, 0.0f, -HALF_LENGTH);
        const math::vec3 positiveZ(-HALF_LENGTH, 0.0f, NEAR_FACE);
        const math::vec3 negativeZ(-HALF_LENGTH, 0.0f, -FAR_FACE);
        scene.meshes.push_back(box_between(cube, material, positiveX, positiveX + acrossX));
        scene.meshes.push_back(box_between(cube, material, negativeX, negativeX + acrossX));
        const core::image wallsAcrossX = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("ssao_gtao"));
        scene.meshes.resize(1);
        scene.meshes.push_back(box_between(cube, material, positiveZ, positiveZ + acrossZ));
        scene.meshes.push_back(box_between(cube, material, negativeZ, negativeZ + acrossZ));
        const core::image wallsAcrossZ = render_and_read(*fixture, scene, target);

        const f32 aspect = static_cast<f32>(WIDE.x) / static_cast<f32>(WIDE.y);
        const math::mat4 clipFromWorld = clip_from_view(view.cameraData, aspect) * view.viewFromWorld;
        // The read-back is the AO term as grey; the darkening is the bare floor's term minus the term with the
        // walls, over the floor within 5 cm of the centre (the bound past 0.05 keeps the last row of samples).
        const math::vec2 patchMinimum(-0.05f);
        const math::vec2 patchMaximum(0.051f);
        const f32 bareFloor = floor_luminance(bare, clipFromWorld, patchMinimum, patchMaximum);
        const f32 alongX = bareFloor - floor_luminance(wallsAcrossX, clipFromWorld, patchMinimum, patchMaximum);
        const f32 alongZ = bareFloor - floor_luminance(wallsAcrossZ, clipFromWorld, patchMinimum, patchMaximum);
        CAPTURE(bareFloor);
        CAPTURE(alongX);
        CAPTURE(alongZ);
        CHECK(bareFloor > 0.95f);
        CHECK(alongX > 0.2f);
        CHECK(alongZ > alongX * 0.8f);
        CHECK(alongZ < alongX / 0.8f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #224: turning the camera in place never cuts into a mesh that straddles the far limit "
              "[gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        material_asset white = {};
        white.desc().unlit = true;
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white);
        render_scene scene = {};
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;

        const math::vec3 eye(0.0f, 3.0f, 0.0f);
        const math::vec3 inside(0.0f, 0.0f, -6.0f);
        const math::vec3 outside(0.0f, 0.0f, -15.0f);    // on the floor, beyond the limit
        for (i32 step = -4; step <= 4; ++step) {
            const f32 yaw = static_cast<f32>(step) * 0.1f;
            CAPTURE(yaw);
            const math::vec3 forward(std::sin(yaw), -0.3f, -std::cos(yaw));
            render_view view = look_at_view(eye, eye + forward, target);
            view.flags = view_flags::NO_POST_PROCESS;
            // Near and far this close together set the depth without a far plane well apart from the one with it.
            view.cameraData.nearPlane = 1.0f;
            view.cameraData.farPlane = 10.0f;
            scene.views.assign(1, view);
            const core::image image = render_and_read(*fixture, scene, target);
            const math::mat4 clipFromWorld = clip_from_world_of(view);
            CHECK(pixel_at(image, clipFromWorld, inside).r == 255);
            CHECK(pixel_at(image, clipFromWorld, outside).r == 255);

            // Reverse-Z without a far plane: depth = near / distance along the view direction. Taken where the
            // pixel's centre meets the floor, since half a pixel further out is a percent further away.
            core::result<depth_read_back> depth = fixture->read_back_depth(target);
            CONJURE_REQUIRE_OK(depth);
            const math::uvec2 pixel = project_to_pixel(clipFromWorld, inside, TARGET_SIZE);
            const math::vec2 centre = (math::vec2(pixel) + 0.5f) / math::vec2(TARGET_SIZE);
            const math::ray ray = ray_from_viewport(view.cameraData, glm::inverse(view.viewFromWorld), centre, 1.0f);
            const math::vec3 onFloor = ray.origin - ray.direction * (ray.origin.y / ray.direction.y);
            const f32 viewDepth = -(view.viewFromWorld * math::vec4(onFloor, 1.0f)).z;
            const f32 expected = view.cameraData.nearPlane / viewDepth;
            const f32 ratio = depth.value().depth[pixel.y * TARGET_SIZE.x + pixel.x] / expected;
            CHECK(ratio == doctest::Approx(1.0).epsilon(0.002));
        }

        // The whole floor out of reach: nothing is drawn.
        scene.meshes[0] = instance_at(floor, material, math::vec3(0.0f, 0.0f, -45.0f), floorMesh.bounds());
        const core::image empty = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().instancesCulled == 1);
        CHECK(empty.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2).r == 0);
    }

    TEST_CASE("gpu - the sky is where it belongs for a perspective and an orthographic camera [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = {};
        scene.environment = patch_environment(*fixture, 1, 0.2f, 1.0f);
        const math::vec3 eye(500.0f, 20.0f, -300.0f);
        // The patch lies around +Z: 0.3 rad to the side of where the camera looks.
        render_view view = look_at_view(eye, eye + math::vec3(std::sin(0.3f), 0.0f, std::cos(0.3f)), target);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        const auto toward = [&](const core::image &image, f32 yaw, f32 pitch) {
            const math::vec3 direction(std::sin(yaw), std::tan(pitch), std::cos(yaw));
            return pixel_at(image, clip_from_world_of(view), eye + direction * 100.0f).r;
        };
        const core::image perspective = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("skybox"));
        CHECK(toward(perspective, 0.0f, 0.0f) > 240);
        CHECK(toward(perspective, 0.14f, 0.0f) > 240);
        CHECK(toward(perspective, 0.0f, 0.14f) > 240);
        CHECK(toward(perspective, 0.0f, -0.14f) > 240);
        CHECK(toward(perspective, 0.27f, 0.0f) < 15);
        CHECK(toward(perspective, 0.0f, 0.27f) < 15);
        CHECK(toward(perspective, 0.0f, -0.27f) < 15);

        // Orthographic: every pixel looks the same way.
        scene.views[0] = look_at_view(eye, eye + math::vec3(std::sin(0.14f), 0.0f, std::cos(0.14f)), target);
        scene.views[0].flags = view_flags::NO_POST_PROCESS;
        scene.views[0].cameraData.projection = projection_type::ORTHOGRAPHIC;
        const core::image orthographic = render_and_read(*fixture, scene, target);
        CHECK(orthographic.pixel(2, 2).r > 240);
        CHECK(orthographic.pixel(125, 64).r > 240);
    }

    TEST_CASE("regression - a normal-mapped quad under non-uniform scale bends its normal along the world "
              "tangent [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);

        // A quad facing +Z with its UVs turned 45 degrees: U grows along (1, 1, 0), which makes the
        // generated tangent (1, 1, 0) / sqrt(2).
        const mesh_asset quadMesh = uv_quad(
          {math::vec2(0.0f, 0.5f), math::vec2(0.5f, 1.0f), math::vec2(1.0f, 0.5f), math::vec2(0.5f, 0.0f)},
          "turned_quad"
        );
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);

        // A constant normal map tilted 30 degrees toward +tangent: (sin 30, 0, cos 30) encoded.
        const texture_asset normalMap = texture_asset::solid_colour(
          core::rgba8{191, 128, 238, 255},
          texture_colour_space::LINEAR,
          4,
          4
        );
        static_cast<void>(fixture->upload_texture(test_asset_id(2), normalMap));
        material_asset bumped = white_rough();
        bumped.desc().normalScale = 1.0f;
        bumped.desc().textures[static_cast<usize>(material_texture::NORMAL)] =
          assets::asset_ref<texture_asset>(test_asset_id(2));
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), bumped);

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, 0.6f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        // Scale (4, 1, 1): the world tangent is M * t, along (4, 1, 0); the normal matrix (the inverse
        // transpose) turns it to (1, 4, 0) instead.
        mesh_instance stretched = instance_at(quad, material, math::vec3(0.0f), quadMesh.bounds());
        stretched.worldFromLocal = glm::scale(math::mat4(1.0f), math::vec3(4.0f, 1.0f, 1.0f));
        stretched.worldBounds.min = math::vec3(-4.0f, -1.0f, 0.0f);
        stretched.worldBounds.max = math::vec3(4.0f, 1.0f, 0.0f);
        scene.meshes.push_back(stretched);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;

        const math::vec3 surfaceNormal(0.0f, 0.0f, 1.0f);
        const f32 sinTilt = 0.5f;
        const f32 cosTilt = std::sqrt(3.0f) * 0.5f;
        const math::vec3 expected = glm::normalize(
          glm::normalize(math::vec3(4.0f, 1.0f, 0.0f)) * sinTilt + surfaceNormal * cosTilt
        );
        const math::vec3 mistaken = glm::normalize(
          glm::normalize(math::vec3(1.0f, 4.0f, 0.0f)) * sinTilt + surfaceNormal * cosTilt
        );
        const auto centreUnderLightAlong = [&](const math::vec3 &normal) {
            light sun = {};
            sun.type = light_type::DIRECTIONAL;
            sun.direction = -normal;
            sun.intensity = math::HALF_PI;              // Lambert: albedo / pi * E = 0.5 at N.L = 1
            sun.castsShadows = false;
            scene.lights.clear();
            scene.lights.push_back(sun);
            const core::image image = render_and_read(*fixture, scene, target);
            return linear_luminance(pixel_at(image, clip_from_world_of(view), math::vec3(0.0f)));
        };
        const f32 aligned = centreUnderLightAlong(expected);
        const f32 misaligned = centreUnderLightAlong(mistaken);
        CAPTURE(aligned);
        CAPTURE(misaligned);
        // N.L is 1 for the light along the true perturbed normal and 0.87 for the other one: 0.5 and
        // 0.43 of direct light on top of the 0.25 ambient.
        CHECK(aligned > misaligned + 0.03f);
        CHECK(aligned == doctest::Approx(0.75f).epsilon(0.15));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F400 [gpu] an RGBA8_UNORM target holds the display values an sRGB one does") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // Every swapchain is RGBA8_UNORM: the blit into it encodes sRGB in the shader (ENCODE_SRGB=1)
        // where an RGBA8_SRGB target is encoded by the hardware. The same view into both kinds of target must
        // read back the same bytes; a blit that copied the linear sample would read back far darker mid-tones.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id srgb = make_target(*fixture, TARGET_SIZE);
        const render_target_id unorm = make_target(*fixture, TARGET_SIZE, true, rhi::texture_format::RGBA8_UNORM);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white_rough());

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), srgb, 0.6f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        view.target = unorm;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);
        sun.intensity = math::HALF_PI;
        sun.castsShadows = false;
        scene.lights.push_back(sun);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;

        CONJURE_REQUIRE_OK(fixture->render(scene));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK(fixture->stats().count("blit") == 1);   // only the UNORM target needs one
        core::result<core::image> srgbImage = fixture->read_back(srgb);
        core::result<core::image> unormImage = fixture->read_back(unorm);
        CONJURE_REQUIRE_OK(srgbImage);
        CONJURE_REQUIRE_OK(unormImage);

        // Byte for byte, up to the rounding of the hardware encoder against the shader's.
        i32 largestDifference = 0;
        u32 midTones = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                const core::rgba8 expected = srgbImage.value().pixel(x, y);
                const core::rgba8 actual = unormImage.value().pixel(x, y);
                largestDifference = std::max(largestDifference, std::abs(i32{expected.r} - i32{actual.r}));
                largestDifference = std::max(largestDifference, std::abs(i32{expected.g} - i32{actual.g}));
                largestDifference = std::max(largestDifference, std::abs(i32{expected.b} - i32{actual.b}));
                largestDifference = std::max(largestDifference, std::abs(i32{expected.a} - i32{actual.a}));
                midTones += (expected.g > 40 && expected.g < 220) ? 1u : 0u;
            }
        }
        CHECK(largestDifference <= 1);
        // The comparison means something: the shaded sphere covers many mid-tone pixels, where a linear copy
        // would differ by far more than one step (linear 0.5 is sRGB 188, not 128).
        CHECK(midTones > 500);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F374 [gpu] a UNORM swapchain clears, blits and presents under the debug layer") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The editor's presentation on a real D3D12 device: the back-buffer clear before the views, the encoding
        // blit into the UNORM back buffer, present. The debug layer's messages reach the log, so a clear in the
        // wrong resource state or a pipeline built for another format fails the case.
        log_capture logs = {};
        rhi::device_desc deviceDesc = software_device_desc();
        deviceDesc.enableDebugLayer = true;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device.value());
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 160;
        swapchainDesc.height = 96;
        swapchainDesc.format = rhi::texture_format::RGBA8_UNORM;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device.value(),
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device.value(), *shaders);
        desc.swapchain = swapchain.value().get();
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        instance.set_back_buffer_clear(math::vec4(30.0f / 255.0f, 31.0f / 255.0f, 36.0f / 255.0f, 1.0f));

        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 16, 32);
        const gpu_mesh_id sphere = instance.upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = instance.upload_material(test_asset_id(2), white_rough());
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id(), 0.6f);
        view.viewport = math::urect{20, 10, 100, 70};   // the clear shows around it
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);
        sun.intensity = math::HALF_PI;
        scene.lights.push_back(sun);

        // More frames than back buffers, and one without a view: every buffer is cleared and presented.
        for (u32 frame = 0; frame < 4; ++frame) {
            CONJURE_REQUIRE_OK(instance.render(scene));
            CHECK(instance.stats().backBufferCleared);
            CHECK(instance.stats().executed("blit"));
        }
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().backBufferCleared);
        CHECK_FALSE(device.value()->is_lost());
        CHECK(logs.count(core::log_level::ERR) == 0);

        created.value().reset();
        swapchain.value().reset();
    }

    TEST_CASE("regression - [gpu] a game picture with no camera clears under the debug layer without a warning") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // A camera-less game (19_ui_system.md 13.18): each frame its picture gets a UI-only view, which clears the
        // target to opaque black, then draws the UI. The target was created with another optimized clear value, so
        // the debug layer raised message 820 on every clear, which the device logs as WARN.
        log_capture logs = {};
        rhi::device_desc deviceDesc = software_device_desc();
        deviceDesc.enableDebugLayer = true;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        REQUIRE_MESSAGE(
          warning_count(logs, "debug layer") == 0,
          "D3D12 validation setup failed before drawing. Check Graphics Tools and debug message routing."
        );
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device.value());
        core::result<std::unique_ptr<renderer_type>> created =
          renderer_type::create(headless_desc(*device.value(), *shaders));
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        const render_target_id target = make_target(instance, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);

        // One solid quad in the top-left corner; the rest of the picture is the clear.
        render_scene scene = {};
        ui_draw_list &list = scene.add_ui_list();
        list.target = target;
        list.gamePicture = true;
        constexpr u32 QUAD_COLOUR = 0xFF20C0FFu;
        list.vertices.push_back({math::vec2(0.0f, 0.0f), math::vec2(0.0f), QUAD_COLOUR, 0});
        list.vertices.push_back({math::vec2(16.0f, 0.0f), math::vec2(0.0f), QUAD_COLOUR, 0});
        list.vertices.push_back({math::vec2(16.0f, 16.0f), math::vec2(0.0f), QUAD_COLOUR, 0});
        list.vertices.push_back({math::vec2(0.0f, 16.0f), math::vec2(0.0f), QUAD_COLOUR, 0});
        list.indices = {0, 1, 2, 0, 2, 3};
        ui_draw_command command = {};
        command.clip = math::rect{math::vec2(0.0f), math::vec2(16.0f)};
        command.indexCount = 6;
        list.commands.push_back(command);

        for (u32 frame = 0; frame < 3; ++frame) {
            ++scene.frameIndex;
            CONJURE_REQUIRE_OK(instance.render(scene));
            CHECK(instance.stats().uiOnlyViews == 1);
            CHECK(instance.stats().viewsRendered == 0);
            CHECK(instance.stats().uiListsDrawn == 1);
        }
        core::result<core::image> readBack = instance.read_back(target);
        CONJURE_REQUIRE_OK(readBack);
        const core::rgba8 cleared = readBack.value().pixel(TARGET_SIZE.x - 2u, TARGET_SIZE.y - 2u);
        CHECK(cleared.r == 0);
        CHECK(cleared.g == 0);
        CHECK(cleared.b == 0);
        CHECK(cleared.a == 255);
        CHECK_FALSE(device.value()->is_lost());
        CHECK(warning_count(logs, "debug layer") == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);

        created.value().reset();
    }

    TEST_CASE("regression - code sweep F104 [gpu] a submitted view shows the scene in its own render target") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // What the editor's viewport does: the scene's own camera draws to the swapchain while a second view,
        // submitted for the frame, draws the same scene through another camera into an off-screen target.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device(true);
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 160;
        swapchainDesc.height = 96;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device,
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device, *shaders);
        desc.swapchain = swapchain.value().get();
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        const render_target_id target = make_target(instance, TARGET_SIZE);

        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = instance.upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = instance.upload_material(test_asset_id(2), white_rough());
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);
        sun.intensity = math::HALF_PI;
        sun.castsShadows = false;

        // The off-screen camera looks at the sphere from +z; the swapchain camera from the side.
        render_view offscreen = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, 0.6f);
        offscreen.flags = view_flags::NO_POST_PROCESS;
        // The first frame flushes the uploads; the second one draws the mesh.
        for (u32 frame = 0; frame < 2; ++frame) {
            render_scene &scene = instance.begin_extract();
            scene.views.push_back(look_at_view(math::vec3(5.0f, 0.0f, 0.0f), math::vec3(0.0f), render_target_id()));
            scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
            scene.lights.push_back(sun);
            scene.shadows.enabled = false;
            scene.ssao.enabled = false;
            instance.submit_view(offscreen);
            instance.end_extract();
            CONJURE_REQUIRE_OK(instance.render_frame());
            CHECK(instance.stats().viewsRendered == 2);
        }

        core::result<core::image> readBack = instance.read_back(target);
        CONJURE_REQUIRE_OK(readBack);
        const core::image &image = readBack.value();
        const math::mat4 clipFromWorld = clip_from_world_of(offscreen);
        // The lit sphere at the projected centre, nothing in the corner.
        const core::rgba8 centre = pixel_at(image, clipFromWorld, math::vec3(0.0f, 0.0f, 1.0f));
        CHECK(linear_luminance(centre) == doctest::Approx(0.75f).epsilon(0.25));
        CHECK(centre.a == 255);
        const core::rgba8 corner = image.pixel(2, 2);
        CHECK(corner.r == 0);
        CHECK(corner.g == 0);
        CHECK(corner.b == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);

        created.value().reset();
        swapchain.value().reset();
    }

    TEST_CASE("regression - code sweep F384 [gpu] a target's depth holds the scene depth its first view drew") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The target's depth texture used to be allocated and never drawn into: the views drew into a
        // transient depth buffer and the read-back had nothing to read. It now holds the reverse-Z depth of
        // the first view of the last frame, cleared to the far plane (0) where nothing was drawn.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white_rough());
        render_view facing = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, 0.6f);
        facing.flags = view_flags::NO_POST_PROCESS;
        render_view away = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f, 0.0f, 10.0f), target, 0.6f);
        away.flags = view_flags::NO_POST_PROCESS;
        render_scene scene = {};
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;

        // The sphere's nearest point projects to the centre pixel at the depth the projection gives it.
        const math::mat4 clipFromWorld = clip_from_world_of(facing);
        const math::vec4 nearest = clipFromWorld * math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        const f32 expectedDepth = nearest.z / nearest.w;
        REQUIRE(expectedDepth > 0.0f);
        const math::uvec2 centre = project_to_pixel(clipFromWorld, math::vec3(0.0f, 0.0f, 1.0f), TARGET_SIZE);
        REQUIRE(centre.x != std::numeric_limits<u32>::max());
        const auto depthAt = [&fixture, target](math::uvec2 pixel) {
            core::result<depth_read_back> depth = fixture->read_back_depth(target);
            CONJURE_REQUIRE_OK(depth);
            REQUIRE(depth.value().size == TARGET_SIZE);
            return depth.value().depth[static_cast<usize>(pixel.y) * TARGET_SIZE.x + pixel.x];
        };

        // The first frame flushes the uploads; the second draws the sphere into the target's depth.
        scene.views = {facing};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(depthAt(centre) == doctest::Approx(expectedDepth).epsilon(0.01));
        CHECK(depthAt(math::uvec2(2, 2)) == 0.0f);

        // Two views into the target: the first owns the depth, the second draws with a transient buffer.
        scene.views = {away, facing};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK(depthAt(centre) == 0.0f);
        scene.views = {facing, away};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(depthAt(centre) == doctest::Approx(expectedDepth).epsilon(0.01));

        // A frame without a view into the target leaves its depth as the last such frame left it.
        const render_target_id other = make_target(*fixture, TARGET_SIZE);
        scene.views = {look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), other, 0.6f)};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 1);
        CHECK(depthAt(centre) == doctest::Approx(expectedDepth).epsilon(0.01));

        // A frame with nothing to draw leaves the far plane, not the previous frame's sphere.
        scene.views = {facing};
        scene.meshes.clear();
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(depthAt(centre) == 0.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F044 [gpu] rendering, resizing the swapchain and rendering again succeeds") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The debug layer is on and its messages reach the log: a back buffer released while the queue still
        // uses it, or a ResizeBuffers refused over a live framebuffer, fails the case.
        log_capture logs = {};
        rhi::device_desc deviceDesc = software_device_desc();
        deviceDesc.enableDebugLayer = true;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device.value());
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 160;
        swapchainDesc.height = 96;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device.value(),
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device.value(), *shaders);
        desc.swapchain = swapchain.value().get();
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();

        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 16, 32);
        const gpu_mesh_id sphere = instance.upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id material = instance.upload_material(test_asset_id(2), white_rough());
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id(), 0.6f));
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);
        sun.intensity = math::HALF_PI;
        scene.lights.push_back(sun);

        // More frames than back buffers: every buffer has a cached framebuffer and a present behind it.
        for (u32 frame = 0; frame < 5; ++frame) {
            CONJURE_REQUIRE_OK(instance.render(scene));
        }
        const std::array<math::uvec2, 3> sizes = {math::uvec2(96, 64), math::uvec2(320, 200), math::uvec2(1, 1)};
        for (const math::uvec2 size : sizes) {
            CAPTURE(size.x);
            // Straight after a present: the resize itself must wait for it.
            CONJURE_REQUIRE_OK(instance.resize_swapchain(size));
            CHECK(swapchain.value()->desc().width == size.x);
            CHECK(swapchain.value()->desc().height == size.y);
            for (u32 frame = 0; frame < 4; ++frame) {
                CONJURE_REQUIRE_OK(instance.render(scene));
                CHECK(instance.stats().viewsRendered == 1);
            }
        }
        CHECK_FALSE(device.value()->is_lost());

        // Teardown in the engine's order, with the last present still queued.
        created.value().reset();
        swapchain.value().reset();
        shaders.reset();
        device.value().reset();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F612 [gpu] a swapchain refusing the acquire is logged once until one succeeds") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The headless case injects the refusal with null_fault::ACQUIRE_OUT_OF_DATE; this one takes the
        // path of a real swapchain. On D3D12 a resize that goes around the renderer is refused by
        // ResizeBuffers (the renderer still holds framebuffers over the back buffers) and leaves the
        // swapchain without back buffers, so every acquire answers OUT_OF_DATE until
        // renderer::resize_swapchain repairs it.
        // Each such frame used to log a WARN.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device(true);
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 160;
        swapchainDesc.height = 96;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device,
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device, *shaders);
        desc.swapchain = swapchain.value().get();
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        const char *const warningText = " skipped: ";

        for (u32 round = 1; round <= 2; ++round) {
            CAPTURE(round);
            // One frame per back buffer, so a framebuffer of the renderer references each of them.
            for (u32 frame = 0; frame < swapchainDesc.bufferCount; ++frame) {
                CAPTURE(frame);
                CONJURE_REQUIRE_OK(instance.render(scene));
                CHECK(instance.stats().viewsRendered == 1);
            }
            CHECK(warning_count(logs, warningText) == round - 1);

            const core::result<void> refused = swapchain.value()->resize(96 + round, 64);
            CONJURE_CHECK_ERROR(refused, rhi::rhi_error::SWAPCHAIN_CREATION_FAILED);
            REQUIRE(swapchain.value()->buffer_count() == 0);

            // Every frame is skipped and counted; the first of the round is the one that is logged.
            for (u32 frame = 0; frame < 4; ++frame) {
                CAPTURE(frame);
                CONJURE_REQUIRE_OK(instance.render(scene));
                CHECK(instance.stats().viewsRendered == 0);
                CHECK(instance.stats().viewsSkipped == 1);
                CHECK(warning_count(logs, warningText) == round);
            }

            // The acquire that succeeds after the repair re-arms the warning for the next round.
            CONJURE_REQUIRE_OK(instance.resize_swapchain(math::uvec2(96 + round, 64)));
            CONJURE_REQUIRE_OK(instance.render(scene));
            CHECK(instance.stats().viewsRendered == 1);
            CHECK(instance.stats().viewsSkipped == 0);
            CHECK(warning_count(logs, warningText) == round);
        }
        CHECK(logs.contains(core::log_level::WARN, "logged once until an acquire succeeds"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "present failed"));
        CHECK_FALSE(device->is_lost());

        // Teardown in the engine's order, with the last present still queued.
        created.value().reset();
        swapchain.value().reset();
        shaders.reset();
        device.reset();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a camera's manual EV100 override one stop lower renders its view twice as bright [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id sceneTarget = make_target(*fixture, TARGET_SIZE);
        const render_target_id overrideTarget = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), white_rough());

        // Manual exposure 0.5 (EV100 1 - log2(1.2)) without bloom or a tonemap curve: the read-back is half
        // the linear shading, about 0.2 on the white floor (0.5 / pi of sun plus 0.25 of ambient).
        render_scene scene = {};
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, -1.0f, 0.0f);
        sun.intensity = 0.5f;
        sun.castsShadows = false;
        scene.lights.push_back(sun);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.manualEv100 = 1.0f - std::log2(1.2f);
        scene.postProcess.bloomEnabled = false;
        scene.postProcess.tonemap = tonemap_operator::NONE;
        const render_view sceneView = look_at_view(math::vec3(0.0f, 6.0f, 6.0f), math::vec3(0.0f), sceneTarget, 0.8f);
        render_view overrideView = sceneView;
        overrideView.target = overrideTarget;
        overrideView.settingsOverride = view_settings_override_flags::POST_PROCESS;
        overrideView.postProcess = scene.postProcess;
        overrideView.postProcess.manualEv100 -= 1.0f;
        scene.views.push_back(sceneView);
        scene.views.push_back(overrideView);

        const core::image sceneImage = render_and_read(*fixture, scene, sceneTarget);
        core::result<core::image> overrideImage = fixture->read_back(overrideTarget);
        CONJURE_REQUIRE_OK(overrideImage);
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK(fixture->stats().settingsClamped == 0);
        const math::mat4 clipFromWorld = clip_from_world_of(sceneView);
        const math::vec2 minimum(-1.0f, -1.0f);
        const math::vec2 maximum(1.0f, 1.0f);
        const f32 sceneLuminance = floor_luminance(sceneImage, clipFromWorld, minimum, maximum);
        const f32 overrideLuminance = floor_luminance(overrideImage.value(), clipFromWorld, minimum, maximum);
        CAPTURE(sceneLuminance);
        CAPTURE(overrideLuminance);
        CHECK(sceneLuminance > 0.1f);
        CHECK(overrideLuminance < 0.9f);   // below the clip, so the ratio is the exposure's
        CHECK(overrideLuminance / sceneLuminance == doctest::Approx(2.0f).epsilon(0.15));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #402 [gpu] an exposure compensation of 1 doubles a manual exposure's brightness, -1 "
              "halves it") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const compensated_brightness brightness = brightness_by_compensation(*fixture, exposure_mode::MANUAL);
        CAPTURE(brightness.none);
        CAPTURE(brightness.plusOne);
        CAPTURE(brightness.minusOne);
        CHECK_FALSE(fixture->stats().executed("exposure_adapt"));
        CHECK(brightness.none > 0.1f);
        CHECK(brightness.plusOne < 0.9f);   // below the clip, so the ratio is the exposure's
        CHECK(brightness.plusOne / brightness.none == doctest::Approx(2.0f).epsilon(0.03));
        CHECK(brightness.minusOne / brightness.none == doctest::Approx(0.5f).epsilon(0.03));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #402 [gpu] an exposure compensation of 1 doubles an automatic exposure's brightness, "
              "-1 halves it") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const compensated_brightness brightness = brightness_by_compensation(*fixture, exposure_mode::AUTOMATIC);
        CAPTURE(brightness.none);
        CAPTURE(brightness.plusOne);
        CAPTURE(brightness.minusOne);
        CHECK(fixture->stats().executed("exposure_adapt"));
        CHECK(brightness.none / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(brightness.plusOne / brightness.none == doctest::Approx(2.0f).epsilon(0.03));
        CHECK(brightness.minusOne / brightness.none == doctest::Approx(0.5f).epsilon(0.03));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #416 [gpu] automatic exposure shows a surface equally bright however little of the view "
              "it covers") {
        // Pixels nothing drew into used to be metered as black: at 70 % of them the surface was already white. With
        // 1 or 2 pixels drawn the metered band must still hold one of them.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        SUBCASE("over a black background") {}
        SUBCASE("over a grey background, which is never metered") {
            scene.views[0].background = core::rgba8{30, 31, 36, 255};
        }
        SUBCASE("with the coverage kept as alpha, as the editor's Scene view draws") {
            scene.views[0].background = core::rgba8{30, 31, 36, 255};
            scene.views[0].flags = view_flags::KEEP_COVERAGE_ALPHA;
        }
        SUBCASE("under MSAA 4x") {
            fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        }
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        // The covered pixels, all of them around or beside pixel (64, 64): 100 %, 30 %, 10 % and 1 % of the view,
        // then exactly 2 pixels and exactly 1.
        const std::array<math::uvec2, 6> sizes = {{{128, 128}, {70, 70}, {40, 40}, {13, 13}, {2, 1}, {1, 1}}};
        scene.meshes.resize(1);
        for (const math::uvec2 &size : sizes) {
            CAPTURE(size.x);
            CAPTURE(size.y);
            const math::vec2 first = math::vec2((TARGET_SIZE - size) / 2u + (size & 1u));
            scene.meshes[0] = quad_over_pixels(quad, material, first, first + math::vec2(size));
            const core::image image = render_and_read(*fixture, scene, target);
            CHECK(fixture->stats().executed("exposure_adapt"));
            const f32 brightness = linear_luminance(image.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2));
            CHECK(brightness / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #416 [gpu] automatic exposure holds while nothing is drawn, so what returns is not white") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        const math::uvec2 centre = TARGET_SIZE / 2u;
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        const mesh_instance surface = quad_over_pixels(quad, material, math::vec2(0.0f), math::vec2(TARGET_SIZE));
        scene.meshes.push_back(surface);
        const core::image before = render_and_read(*fixture, scene, target);
        CHECK(linear_luminance(before.pixel(centre.x, centre.y)) / METERED_BRIGHTNESS ==
              doctest::Approx(1.0f).epsilon(0.05));

        // In the view, so the exposure passes run, but between four pixel centres: no pixel is drawn.
        scene.meshes[0] = quad_over_pixels(
          quad,
          material,
          math::vec2(centre) - math::vec2(0.1f),
          math::vec2(centre) + math::vec2(0.1f)
        );
        const core::image empty = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().instancesDrawn >= 1);   // the prepass and the forward pass both reference it
        CHECK(fixture->stats().executed("exposure_adapt"));
        CHECK(empty.pixel(centre.x, centre.y) == core::rgba8{});

        // One frame in which no time passes shows the exposure that was stored while nothing was drawn.
        scene.meshes[0] = surface;
        scene.deltaSeconds = 0.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        core::result<core::image> returned = fixture->read_back(target);
        CONJURE_REQUIRE_OK(returned);
        CHECK(linear_luminance(returned.value().pixel(centre.x, centre.y)) / METERED_BRIGHTNESS ==
              doctest::Approx(1.0f).epsilon(0.05));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #416 [gpu] automatic exposure meters a see-through surface over nothing by its own "
              "colour") {
        // The HDR colour of a surface of alpha 1/8 is an eighth of the surface's, which metered 3 EV too dark. A
        // compensation of 3 EV brings the eighth back to the brightness a solid surface shows without one.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        material_asset glass = unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE);
        glass.desc().alphaMode = alpha_mode::BLEND;
        glass.desc().baseColourFactor.a = 0.125f;
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), glass);
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        scene.postProcess.exposureCompensation = 3.0f;
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(0.0f), math::vec2(TARGET_SIZE)));
        const core::image image = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("forward_blend"));
        CHECK(fixture->stats().executed("exposure_adapt"));
        const f32 brightness = linear_luminance(image.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2));
        CHECK(brightness / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #416 [gpu] automatic exposure shows the sky equally bright with a mesh in the view and "
              "without one") {
        // The last mesh leaving the view used to switch the metering off: the sky jumped to exposure 1, here white.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset quadMesh = mesh_asset::quad(1.0f);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        scene.environment.environment = fixture->upload_environment(
          test_asset_id(3),
          environment_asset::uniform(math::vec3(1.0f), 4)
        );
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(60.0f), math::vec2(68.0f)));
        const f32 withMesh = linear_luminance(render_and_read(*fixture, scene, target).pixel(4, 4));
        CHECK(fixture->stats().instancesDrawn >= 1);   // the prepass and the forward pass both reference it
        scene.meshes[0] = instance_at(quad, material, math::vec3(0.0f, 0.0f, 10.0f), quadMesh.bounds());
        const f32 withoutMesh = linear_luminance(render_and_read(*fixture, scene, target).pixel(4, 4));
        CHECK(fixture->stats().instancesDrawn == 0);   // behind the camera
        CHECK(fixture->stats().executed("exposure_adapt"));
        CHECK(withMesh / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(withoutMesh / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #416 [gpu] automatic exposure stays between Min EV100 and Max EV100, and uses all of "
              "it") {
        // The lower limit used to act 3 EV above its number, which showed a dark scene up to 8 times too dark.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        f32 luminance = EXPOSURE_SURFACE_LUMINANCE;   // EV100 1
        f32 shownAtEv100 = 1.0f;
        SUBCASE("the scene's own EV100 inside the range") {
            scene.postProcess.minEv100 = 0.0f;
            scene.postProcess.maxEv100 = 8.0f;
        }
        SUBCASE("a scene darker than the range is shown at Min EV100") {
            scene.postProcess.minEv100 = 3.0f;
            scene.postProcess.maxEv100 = 8.0f;
            shownAtEv100 = 3.0f;
        }
        SUBCASE("a scene brighter than the range is shown at Max EV100") {
            scene.postProcess.maxEv100 = -1.0f;
            shownAtEv100 = -1.0f;
        }
        SUBCASE("the default lower limit shows a very dark scene as it always did") {
            luminance = std::exp2(-12.0f);   // EV100 -9
            shownAtEv100 = -7.0f;
        }
        CAPTURE(shownAtEv100);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), luminance)
        );
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(0.0f), math::vec2(TARGET_SIZE)));
        const core::image image = render_and_read(*fixture, scene, target);
        const f32 brightness = linear_luminance(image.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2));
        const f32 expected = luminance / (1.2f * std::exp2(shownAtEv100));
        CHECK(brightness / expected == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(fixture->stats().settingsClamped == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a scene without local effects retains the original zero EV snap [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        headless_renderer fixture = make_headless_renderer(true);
        const auto game = make_target(*fixture, TARGET_SIZE);
        auto scene = local_exposure_scene(*fixture, game, false);
        check_exposed_surface(*fixture, game, 0.0f);
        scene.postProcess.minEv100 = 2.0f;
        scene.postProcess.maxEv100 = 2.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        check_exposed_surface(*fixture, game, 2.0f);
    }

    TEST_CASE("gpu - local auto exposure honours measured zero and both manual crossings [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        check_local_adaptation(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

#if CONJURE_RHI_VULKAN
    TEST_CASE("gpu - Vulkan honours measured zero and both local manual crossings [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_local_adaptation(*fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE("gpu - two cameras adapt independently through a capture and reversed queue [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const auto game = make_target(*fixture, TARGET_SIZE);
        const auto side = make_target(*fixture, TARGET_SIZE);
        const auto capture = make_target(*fixture, TARGET_SIZE);
        auto scene = local_exposure_scene(*fixture, game);
        render_view second = scene.views.front();
        second.target = side;
        second.exposureCamera = 2;
        scene.views.push_back(second);
        scene.postProcess.minEv100 = 2.0f;
        scene.postProcess.maxEv100 = 2.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        check_exposed_surface(*fixture, game, 1.0f);
        check_exposed_surface(*fixture, side, 2.0f);
        const render_view first = scene.views.front();
        scene.views = {first};
        scene.views[0].target = capture;
        scene.postProcess.minEv100 = -1.0f;
        scene.postProcess.maxEv100 = -1.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        check_exposed_surface(*fixture, capture, -1.0f);
        scene.views = {second, first};
        scene.postProcess.minEv100 = 2.0f;
        scene.postProcess.maxEv100 = 2.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        check_exposed_surface(*fixture, side, 2.0f);
        check_exposed_surface(*fixture, game, 1.5f);
        // A different camera on the same destination starts fresh, as does the original after removal.
        scene.views = {first};
        scene.views[0].exposureCamera = 3;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        check_exposed_surface(*fixture, game, 2.0f);
        fixture->forget_camera_exposure(first.exposureCamera);
        scene.views = {first};
        scene.postProcess.minEv100 = 0.0f;
        scene.postProcess.maxEv100 = 0.0f;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        check_exposed_surface(*fixture, game, 0.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - local exposure reaches the same brightness after a second at 30 and 120 Hz [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const auto target = make_target(*fixture, TARGET_SIZE);
        auto scene = local_exposure_scene(*fixture, target);
        for (const u32 count : {30u, 120u}) {
            CAPTURE(count);
            scene.deltaSeconds = 1.0f / static_cast<f32>(count);
            scene.postProcess.minEv100 = 2.0f;
            scene.postProcess.maxEv100 = 2.0f;
            for (u32 frame = 0; frame < count; ++frame) {
                CONJURE_REQUIRE_OK(fixture->render(scene));
            }
            check_exposed_surface(*fixture, target, 2.0f * (1.0f - std::exp(-1.0f)));
            fixture->forget_camera_exposure(scene.views.front().exposureCamera);
            scene.postProcess.minEv100 = 0.0f;
            scene.postProcess.maxEv100 = 0.0f;
            CONJURE_REQUIRE_OK(fixture->render(scene));
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - automatic exposure meters the sky and black surfaces, which are drawn [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        const gpu_material_id black = fixture->upload_material(
          test_asset_id(3),
          unlit_emissive(math::vec3(0.0f), 1.0f)
        );
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        const f32 width = static_cast<f32>(TARGET_SIZE.x);
        const f32 height = static_cast<f32>(TARGET_SIZE.y);
        SUBCASE("a small surface under a sky four times as bright shows a quarter of the metered brightness") {
            scene.environment.environment = fixture->upload_environment(
              test_asset_id(4),
              environment_asset::uniform(math::vec3(4.0f * EXPOSURE_SURFACE_LUMINANCE), 4)
            );
            scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(60.0f), math::vec2(68.0f)));
            const core::image image = render_and_read(*fixture, scene, target);
            const f32 sky = linear_luminance(image.pixel(4, 4));
            const f32 surface = linear_luminance(image.pixel(64, 64));
            CHECK(sky / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
            CHECK(surface / sky == doctest::Approx(0.25f).epsilon(0.06));
        }
        SUBCASE("a black surface over most of the view brightens the rest") {
            const f32 split = height * 0.625f;
            scene.meshes.push_back(quad_over_pixels(quad, black, math::vec2(0.0f), math::vec2(width, split)));
            scene.meshes.push_back(
              quad_over_pixels(quad, material, math::vec2(0.0f, split), math::vec2(width, height))
            );
            // The band from 50 % to 90 % is 12.5 parts black, at the range's lower end, and 27.5 parts surface.
            const core::image image = render_and_read(*fixture, scene, target);
            const f32 surface = linear_luminance(image.pixel(64, 120));
            CAPTURE(surface);
            CHECK(surface > 4.0f * METERED_BRIGHTNESS);
            CHECK(surface < 0.9f);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #319 [gpu] the ambient-occlusion debug view clears without debug layer warnings") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        rhi::device_desc deviceDesc = software_device_desc();
        deviceDesc.enableDebugLayer = true;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        REQUIRE_MESSAGE(
          warning_count(logs, "debug layer") == 0,
          "D3D12 validation setup failed before drawing. Check Graphics Tools and debug message routing."
        );
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device.value());
        core::result<std::unique_ptr<renderer_type>> created =
          renderer_type::create(headless_desc(*device.value(), *shaders));
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        const render_target_id target = make_target(instance, TARGET_SIZE);
        const gpu_mesh_id cube = instance.upload_mesh(test_asset_id(1), mesh_asset::unit_cube());
        const gpu_material_id material = instance.upload_material(test_asset_id(2), white_rough());
        render_scene scene = {};
        scene.views.push_back(top_down_view(6.0f, target, 1.0f));
        scene.meshes.push_back(pillar_at(cube, material, math::vec3(0.0f)));

        // Warm the pool with a black clear. The AO view clears white, including the multisampled target
        // and the single-sample target tonemap creates when no scene pass draws.
        CONJURE_REQUIRE_OK(instance.render(scene));
        scene.views.front().debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        for (const u32 samples : {1u, 4u}) {
            CAPTURE(samples);
            instance.set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = samples});
            const core::image image = render_and_read(instance, scene, target);
            CHECK(instance.stats().executed("ssao_gtao"));
            CHECK(instance.stats().msaaSampleCount == samples);
            CHECK(image.pixel(1, 1).r == 255);
        }
        scene.meshes.clear();
        const core::image empty = render_and_read(instance, scene, target);
        CHECK(empty.pixel(1, 1).r == 255);
        CHECK_FALSE(device.value()->is_lost());
        created.value().reset();
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - the ambient-occlusion debug view is dark beside a pillar, white on open floor and empty "
              "pixels [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        // From 6 m the view covers about 3.3 m to each side of the centre and the floor, scaled to 5 x 5 m,
        // 2.5 m: the corners of the image are empty. The pillar stands left of the centre with its face toward
        // the centre visible, so the open floor is at the centre, where the view looks straight at it.
        render_scene scene = {};
        render_view view = top_down_view(6.0f, target, 1.0f);
        view.debugMode = view_debug_mode::AMBIENT_OCCLUSION;
        scene.views.push_back(view);
        mesh_instance smallFloor = instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds());
        smallFloor.worldFromLocal = glm::scale(math::mat4(1.0f), math::vec3(0.125f, 1.0f, 0.125f));
        smallFloor.worldBounds.min = math::vec3(-2.5f, 0.0f, -2.5f);
        smallFloor.worldBounds.max = math::vec3(2.5f, 0.0f, 2.5f);
        scene.meshes.push_back(smallFloor);
        scene.meshes.push_back(pillar_at(cube, material, math::vec3(-1.5f, 0.0f, 0.0f)));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, -1.0f, 0.0f);
        sun.intensity = math::PI;
        sun.castsShadows = true;
        scene.lights.push_back(sun);
        // The debug view shows the term although SSAO is off for the scene, and draws no shadows.
        scene.ssao.enabled = false;
        scene.ssao.radius = 1.0f;
        scene.ssao.thickness = 1.0f;
        scene.ssao.intensity = MAX_SSAO_INTENSITY;

        const core::image image = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("ssao_gtao"));
        CHECK(fixture->stats().shadowCascadesRendered == 0);
        const math::mat4 clipFromWorld = clip_from_world_of(view);

        // The floor read-back is grey, so its linear luminance is the decoded AO term: the floor within 3 cm of
        // the pillar's face (x = -1) against the floor around the centre.
        const auto ambientOcclusion = [&](const math::vec2 &minimum, const math::vec2 &maximum) {
            return floor_luminance(image, clipFromWorld, minimum, maximum);
        };
        const f32 besidePillar = ambientOcclusion(math::vec2(-0.99f, -0.3f), math::vec2(-0.97f, 0.3f));
        const f32 openFloor = ambientOcclusion(math::vec2(-0.3f, -0.3f), math::vec2(0.3f, 0.3f));
        CAPTURE(besidePillar);
        CAPTURE(openFloor);
        CHECK(besidePillar < 0.8f);
        CHECK(openFloor > 0.95f);
        const core::rgba8 open = pixel_at(image, clipFromWorld, math::vec3(0.0f));
        CHECK(open.r == open.g);
        CHECK(open.g == open.b);
        const core::rgba8 empty = image.pixel(1, 1);
        CHECK(empty.r == 255);
        CHECK(empty.g == 255);
        CHECK(empty.b == 255);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX [gpu] the AO view of a floor seen from eye height is white in the "
              "open, dark at a wall's foot and even out to the screen's edges") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The view of the ssao_only golden scene: an eye 1.6 m over the floor pitched 10 degrees down at a wall 5 m
        // away. The GTAO pass read the two horizons of each slice on the wrong sides, so open floor seen at this
        // angle read grey (0.55 linear) at every distance from the wall, the floor at the wall's foot no darker,
        // and the screen's edges, where one side of the search leaves the screen, brighter than the middle.
        log_capture logs = {};
        const eye_height_ao rendered = render_eye_height_ao(1.0f, true);
        const core::image &image = rendered.image;
        const math::mat4 &clipFromWorld = rendered.clipFromWorld;
        constexpr math::uvec2 SIZE = EYE_HEIGHT_AO_SIZE;
        CHECK(rendered.gtaoExecuted);

        // The read-back is the AO term as grey.
        const f32 open = floor_luminance(image, clipFromWorld, math::vec2(-0.3f, 0.6f), math::vec2(0.3f, 1.0f));
        const f32 farOpen = floor_luminance(image, clipFromWorld, math::vec2(-0.3f, -0.4f), math::vec2(0.3f, -0.2f));
        const f32 crease = floor_luminance(
          image,
          clipFromWorld,
          math::vec2(-0.5f, EYE_HEIGHT_WALL_Z + 0.02f),
          math::vec2(0.5f, EYE_HEIGHT_WALL_Z + 0.05f)
        );
        CAPTURE(open);
        CAPTURE(farOpen);
        CAPTURE(crease);
        CHECK(open > 0.97f);
        CHECK(farOpen > 0.95f);
        CHECK(crease < open - 0.1f);

        // The floor's row through z = 0.8 m: eight columns at each edge of the target against eight at the centre.
        const math::uvec2 middle = project_to_pixel(clipFromWorld, math::vec3(0.0f, 0.0f, 0.8f), SIZE);
        REQUIRE(middle.y != std::numeric_limits<u32>::max());
        const auto columnsLuminance = [&](u32 firstColumn) {
            f32 sum = 0.0f;
            for (u32 x = firstColumn; x < firstColumn + 8; ++x) {
                sum += linear_luminance(image.pixel(x, middle.y));
            }
            return sum / 8.0f;
        };
        const f32 left = columnsLuminance(0);
        const f32 centre = columnsLuminance(SIZE.x / 2 - 4);
        const f32 right = columnsLuminance(SIZE.x - 8);
        CAPTURE(left);
        CAPTURE(centre);
        CAPTURE(right);
        CHECK(std::fabs(left - centre) < 0.03f);
        CHECK(std::fabs(right - centre) < 0.03f);

        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX [gpu] open floor receding from eye height reads white in every row "
              "and at the screen's edges") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The eye-height view without the wall: the floor recedes to its far edge 23 m away, so neighbouring AO
        // rows lie at very different depths. The blur's four taps must still cover every rotation of the GTAO
        // pattern alike, each rotation scattering by up to about 20 %: weighing a tap against the centre texel's
        // own depth, instead of the depth the centre's plane has at the tap, left stripes of a few percent across
        // the distant floor, and repeating the border texel at the screen's edges left those pixels off.
        log_capture logs = {};
        const eye_height_ao rendered = render_eye_height_ao(1.0f, false);
        const core::image &image = rendered.image;
        constexpr math::uvec2 SIZE = EYE_HEIGHT_AO_SIZE;
        CHECK(rendered.gtaoExecuted);

        // The floor from z = -12 m, 15.5 m away and 8 m before its far edge, down to the bottom of the screen. The
        // open floor reads 1 (white): each row, and the screen's left, right and bottom edges, where the blur's
        // window meets the texture's border, within a fifth of an 8-bit level of it.
        const math::uvec2 distant = project_to_pixel(rendered.clipFromWorld, math::vec3(0.0f, 0.0f, -12.0f), SIZE);
        REQUIRE(distant.y != std::numeric_limits<u32>::max());
        const u32 rowCount = SIZE.y - distant.y;
        const auto rowMean = [&](u32 y) {
            f32 sum = 0.0f;
            for (u32 x = 0; x < SIZE.x; ++x) {
                sum += linear_luminance(image.pixel(x, y));
            }
            return sum / static_cast<f32>(SIZE.x);
        };
        const auto columnMean = [&](u32 x) {
            f32 sum = 0.0f;
            for (u32 y = distant.y; y < SIZE.y; ++y) {
                sum += linear_luminance(image.pixel(x, y));
            }
            return sum / static_cast<f32>(rowCount);
        };
        f32 darkestRow = 1.0f;
        f32 largestStep = 0.0f;
        for (u32 y = distant.y; y < SIZE.y; ++y) {
            darkestRow = std::min(darkestRow, rowMean(y));
            if (y + 1 < SIZE.y) {
                largestStep = std::max(largestStep, std::fabs(rowMean(y + 1) - rowMean(y)));
            }
        }
        const f32 firstColumn = columnMean(0);
        const f32 lastColumn = columnMean(SIZE.x - 1);
        const f32 bottomRow = rowMean(SIZE.y - 1);
        CAPTURE(distant.y);
        CAPTURE(darkestRow);
        CAPTURE(largestStep);
        CAPTURE(firstColumn);
        CAPTURE(lastColumn);
        CAPTURE(bottomRow);
        CHECK(darkestRow > 0.99f);
        CHECK(largestStep < 0.01f);
        CHECK(firstColumn > 0.998f);
        CHECK(lastColumn > 0.998f);
        CHECK(bottomRow > 0.998f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX [gpu] intensity 0 turns the AO term off, the wall's foot included") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The vertical blur applies pow(ao, intensity) to the clamped mean; intensity 0 writes 1 without pow, whose
        // pow(0, 0) is undefined on the GPU.
        log_capture logs = {};
        const eye_height_ao rendered = render_eye_height_ao(0.0f, true);
        CHECK(rendered.gtaoExecuted);
        u32 darker = 0;
        u8 darkest = 255;
        for (u32 y = 0; y < EYE_HEIGHT_AO_SIZE.y; ++y) {
            for (u32 x = 0; x < EYE_HEIGHT_AO_SIZE.x; ++x) {
                const core::rgba8 pixel = rendered.image.pixel(x, y);
                darkest = std::min(darkest, pixel.r);
                darker += pixel.r != 255 || pixel.g != 255 || pixel.b != 255 ? 1u : 0u;
            }
        }
        CAPTURE(darkest);
        CHECK(darker == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W5-POINT-SHADOW-SEAM [gpu] a point light's soft shadow on the floor is "
              "continuous across the cube's -Y/+X and -Y/-Z edges") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The point light of the shadows_spot_point_soft golden scene, 2.5 m over the floor at (-2.5, 1.5): its -Y
        // face meets +X along the floor line x = 0 and -Z along z = -1. A plate 1.25 m up, halfway to the light,
        // shadows the -Y side of one edge and a little past it, so the receivers on both sides of the edge filter
        // the same shadow. The lookup picked the face from the surface point but projected the point pushed along
        // the normal, a lit band on the -Y side of the edge; it clamped a filter tap that crossed the edge to the
        // edge texel of the receiver's face, so the two sides filtered different texels; and it read up to half a
        // texel into the neighbouring atlas tile at a tile's border. A camera 1 m over the edge looks straight down
        // at it, the image is averaged along the edge into a profile across it, and the profile must have no step
        // anywhere from where the receivers change face through the far side of the edge. A few rows into the
        // far face, wide PCSS taps used to count the floor as a blocker and shadow the floor itself.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        constexpr u32 ACROSS_PIXELS = 256;
        constexpr u32 ALONG_PIXELS = 768;
        constexpr f32 PIXEL_SIZE = 0.6f / static_cast<f32>(ACROSS_PIXELS);   // 2.3 mm of floor
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), mesh_asset::unit_cube());
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        light lamp = {};
        lamp.type = light_type::POINT;
        lamp.position = math::vec3(-2.5f, 2.5f, 1.5f);
        lamp.range = 12.0f;
        lamp.intensity = 25.0f;
        lamp.castsShadows = true;
        lamp.sourceRadius = 0.1f;
        lamp.shadowResolution = 1024;

        struct edge_case {
            const char *name = "";
            bool alongZ = false;   // the cube's edge on the floor runs along z (x = 0) or along x (z = -1)
            math::vec3 centre = math::vec3(0.0f);
        };
        const std::array<edge_case, 2> edges = {{
          {"-Y/+X at x = 0", true, math::vec3(0.0f, 0.0f, 1.0f)},
          {"-Y/-Z at z = -1", false, math::vec3(-2.0f, 0.0f, -1.0f)},
        }};
        struct filter_case {
            shadow_filter filter = shadow_filter::HARD;
            f32 edgeOutside = 0.0f;   // how far past the cube's edge the plate's shadow reaches, metres
            bool penumbra = false;    // whether the profile around the cube's edge lies in the shadow's penumbra
            u32 pastEdge = 64;        // pixels past the cube's edge to check (64 covers 15 cm)
            const char *suffix = "";
        };
        // The normal offset (1.5 texels, about 4 cm here) moves where a receiver changes face, and every shadow
        // edge, about 4 cm onto the -Y side. Beside that, PCF and PCSS put the cube's edge into the penumbra of a
        // shadow reaching 3 cm past it. Keep the original HARD check through +4 pixels. For the wider check,
        // extend the plate so the actual hard shadow boundary stays beyond the window and its neighbours.
        const std::array<filter_case, 4> filters = {{
          {shadow_filter::HARD, 0.15f, false, 4},
          {shadow_filter::PCF, 0.03f, true},
          {shadow_filter::PCSS, 0.03f, true},
          {shadow_filter::HARD, 0.24f, false, 64, " (wide)"},
        }};
        for (const filter_case &filter : filters) {
            for (const edge_case &edge : edges) {
                const std::string name = std::string(to_string(filter.filter)) + " across " + edge.name + filter.suffix;
                SUBCASE(name.c_str()) {
                    // The floor the plate shadows, reaching edgeOutside past the cube's edge; a point 1.25 m up
                    // projects from the light onto the floor at twice its offset from the light's foot.
                    math::vec2 shadowMinimum = math::vec2(-3.5f, -0.5f);
                    math::vec2 shadowMaximum = math::vec2(filter.edgeOutside, 2.5f);
                    if (!edge.alongZ) {
                        shadowMinimum = math::vec2(-3.5f, -1.0f - filter.edgeOutside);
                        shadowMaximum = math::vec2(-0.5f, 1.0f);
                    }
                    const math::vec2 lightFoot = math::vec2(lamp.position.x, lamp.position.z);
                    const math::vec2 plateMinimum = 0.5f * (shadowMinimum + lightFoot);
                    const math::vec2 plateMaximum = 0.5f * (shadowMaximum + lightFoot);
                    render_scene scene = {};
                    scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
                    scene.meshes.push_back(box_between(
                      cube,
                      material,
                      math::vec3(plateMinimum.x, 1.2f, plateMinimum.y),
                      math::vec3(plateMaximum.x, 1.25f, plateMaximum.y)
                    ));
                    lamp.filter = filter.filter;
                    scene.lights.push_back(lamp);
                    scene.ssao.enabled = false;

                    // Straight down from 1 m, under the plate, with -Z up on screen: 0.6 m across the edge and
                    // 1.8 m along it.
                    const math::uvec2 size = edge.alongZ ? math::uvec2(ACROSS_PIXELS, ALONG_PIXELS)
                                                         : math::uvec2(ALONG_PIXELS, ACROSS_PIXELS);
                    const render_target_id target = make_target(*fixture, size);
                    const f32 halfHeight = 0.5f * PIXEL_SIZE * static_cast<f32>(size.y);
                    const math::vec3 eye = edge.centre + math::vec3(0.0f, 1.0f, 0.0f);
                    render_view view = look_at_view(eye, edge.centre, target, 2.0f * std::atan(halfHeight));
                    view.viewFromWorld = math::look_at(eye, edge.centre, math::vec3(0.0f, 0.0f, -1.0f));
                    view.flags = view_flags::NO_POST_PROCESS;
                    scene.views.push_back(view);
                    const core::image image = render_and_read(*fixture, scene, target);

                    // The cube's edge is the boundary between the two middle columns (rows) of the image. The
                    // profile across it runs from the -Y side (smaller x; larger z, lower on screen) to the other
                    // face's, each entry the mean along the edge without eight pixels at each end.
                    std::array<f32, ACROSS_PIXELS> profile = {};
                    for (u32 index = 0; index < ACROSS_PIXELS; ++index) {
                        f32 sum = 0.0f;
                        u32 count = 0;
                        for (u32 along = 8; along + 8 < ALONG_PIXELS; ++along) {
                            const u32 across = edge.alongZ ? index : ACROSS_PIXELS - 1 - index;
                            const core::rgba8 pixel = edge.alongZ ? image.pixel(across, along)
                                                                  : image.pixel(along, across);
                            sum += linear_luminance(pixel);
                            ++count;
                        }
                        profile[index] = sum / static_cast<f32>(count);
                    }
                    // A step in the profile: its change from one entry to the next against the mean of the mean
                    // changes over the four entries on each side, which a smooth profile matches to second order.
                    // Start 32 entries (7.5 cm) on the -Y side, before the receivers change face. The wide
                    // window includes both PCSS steps at +39 and +45 pixels on the far face.
                    constexpr u32 SEAM = ACROSS_PIXELS / 2;   // the first entry past the cube's edge
                    constexpr u32 NEIGHBOURS = 4;
                    const auto change = [&](u32 index) {
                        return profile[index] - profile[index - 1];
                    };
                    f32 largestStep = 0.0f;
                    u32 largestStepIndex = 0;
                    for (u32 index = SEAM - 32; index <= SEAM + filter.pastEdge; ++index) {
                        f32 changeBefore = 0.0f;
                        f32 changeAfter = 0.0f;
                        for (u32 offset = 1; offset <= NEIGHBOURS; ++offset) {
                            changeBefore += change(index - offset) / static_cast<f32>(NEIGHBOURS);
                            changeAfter += change(index + offset) / static_cast<f32>(NEIGHBOURS);
                        }
                        const f32 step = std::fabs(change(index) - 0.5f * (changeBefore + changeAfter));
                        if (step > largestStep) {
                            largestStep = step;
                            largestStepIndex = index;
                        }
                    }
                    const f32 atEdge = profile[SEAM - 1];
                    const f32 lit = profile.back();
                    CAPTURE(profile.front());
                    CAPTURE(atEdge);
                    CAPTURE(lit);
                    CAPTURE(largestStepIndex);
                    CAPTURE(largestStep);
                    // The shadow reaches past the cube's edge, its penumbra around it for PCF and PCSS.
                    CHECK(atEdge < lit - 0.1f);
                    if (filter.penumbra) {
                        CHECK(profile.front() < atEdge - 0.05f);
                    }
                    // About two 8-bit levels at mid grey.
                    CHECK(largestStep < 0.01f);
                }
            }
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a camera's tonemap NONE override clips the emissive quad where ACES compresses it [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id sceneTarget = make_target(*fixture, TARGET_SIZE);
        const render_target_id overrideTarget = make_target(*fixture, TARGET_SIZE);
        const mesh_asset quadMesh = mesh_asset::quad(1.0f);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);
        material_asset glowing = {};
        glowing.desc().unlit = true;
        glowing.desc().baseColourFactor = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        glowing.desc().emissiveFactor = math::vec3(1.0f, 0.5f, 0.0f);
        glowing.desc().emissiveStrength = 4.0f;
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), glowing);

        // Exposure 1 / 1.2 makes the quad (3.3, 1.7, 0): NONE clips red and green alike, ACES keeps them
        // apart below white.
        render_scene scene = {};
        scene.meshes.push_back(instance_at(quad, material, math::vec3(0.0f), quadMesh.bounds()));
        scene.postProcess.exposure = exposure_mode::MANUAL;
        scene.postProcess.manualEv100 = 0.0f;
        scene.postProcess.bloomEnabled = false;
        scene.postProcess.tonemap = tonemap_operator::ACES_FITTED;
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        const render_view sceneView = look_at_view(math::vec3(0.0f, 0.0f, 3.0f), math::vec3(0.0f), sceneTarget, 0.9f);
        render_view overrideView = sceneView;
        overrideView.target = overrideTarget;
        overrideView.settingsOverride = view_settings_override_flags::POST_PROCESS;
        overrideView.postProcess = scene.postProcess;
        overrideView.postProcess.tonemap = tonemap_operator::NONE;
        scene.views.push_back(sceneView);
        scene.views.push_back(overrideView);

        const core::image sceneImage = render_and_read(*fixture, scene, sceneTarget);
        core::result<core::image> overrideImage = fixture->read_back(overrideTarget);
        CONJURE_REQUIRE_OK(overrideImage);
        CHECK(fixture->stats().viewsRendered == 2);
        const math::mat4 clipFromWorld = clip_from_world_of(sceneView);
        const core::rgba8 compressed = pixel_at(sceneImage, clipFromWorld, math::vec3(0.0f));
        const core::rgba8 clipped = pixel_at(overrideImage.value(), clipFromWorld, math::vec3(0.0f));
        CAPTURE(static_cast<int>(compressed.r));
        CAPTURE(static_cast<int>(compressed.g));
        CHECK(clipped.r == 255);
        CHECK(clipped.g == 255);
        CHECK(clipped.b == 0);
        CHECK(compressed.r > compressed.g);
        CHECK(compressed.g < 250);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - real-window RW2: a view reads back opaque where nothing drew and over a solid material "
              "of alpha 0.5 [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        // The tonemap writes an RGBA8_SRGB target itself; the other formats take the blit, BGRA8_SRGB as into a
        // swapchain back buffer (which cannot be read back), RGBA8_UNORM as into every swapchain (its blit
        // encodes sRGB, code sweep F400 option B). R11G11B10_FLOAT has no alpha to check.
        const std::array<target_format_case, 4> formats = {{
          {rhi::texture_format::RGBA8_SRGB, "RGBA8_SRGB", 188},
          {rhi::texture_format::BGRA8_SRGB, "BGRA8_SRGB", 188},
          {rhi::texture_format::RGBA8_UNORM, "RGBA8_UNORM", 188},
          {rhi::texture_format::RGBA16_FLOAT, "RGBA16_FLOAT", 188},
        }};
        std::array<render_target_id, 4> targets = {};
        for (usize index = 0; index < formats.size(); ++index) {
            targets[index] = make_target(*fixture, TARGET_SIZE, true, formats[index].format);
        }
        const mesh_asset quadMesh = mesh_asset::quad(0.5f);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);
        // Unlit white at half alpha: a SOLID quad left of the centre, a BLEND one right of it.
        material_asset solid = {};
        solid.desc().unlit = true;
        solid.desc().baseColourFactor = math::vec4(1.0f, 1.0f, 1.0f, 0.5f);
        material_asset blended = solid;
        blended.desc().alphaMode = alpha_mode::BLEND;
        const gpu_material_id solidMaterial = fixture->upload_material(test_asset_id(2), solid);
        const gpu_material_id blendedMaterial = fixture->upload_material(test_asset_id(3), blended);

        // From 6 m a 0.9 rad view covers 2.9 m to each side of the centre, so the quads lie 22 pixels either side
        // of it, and the image corners and the half-transparent SCREEN sprite in the lower left are over nothing.
        const math::vec3 solidCentre = math::vec3(-1.0f, 0.0f, 0.0f);
        const math::vec3 blendedCentre = math::vec3(1.0f, 0.0f, 0.0f);
        const math::uvec2 spritePixel = math::uvec2(20, 108);
        render_scene scene = {};
        scene.meshes.push_back(instance_at(quad, solidMaterial, solidCentre, quadMesh.bounds()));
        scene.meshes.push_back(instance_at(quad, blendedMaterial, blendedCentre, quadMesh.bounds()));
        sprite overlay = {};
        overlay.space = sprite_space::SCREEN;
        overlay.worldFromLocal = glm::translate(
          math::mat4(1.0f),
          math::vec3(static_cast<f32>(spritePixel.x) + 0.5f, static_cast<f32>(spritePixel.y) + 0.5f, 0.0f)
        );
        overlay.size = math::vec2(16.0f);
        overlay.colour = math::vec4(1.0f, 1.0f, 1.0f, 0.5f);
        scene.sprites.push_back(overlay);
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;

        view_flags flags = view_flags::NONE;
        SUBCASE("without post-processing the tonemap pass still writes the image, with exposure 1 and no curve") {
            flags = view_flags::NO_POST_PROCESS;
        }
        SUBCASE("post-processed with automatic exposure, bloom and ACES") {
            scene.postProcess.exposure = exposure_mode::AUTOMATIC;
            scene.postProcess.bloomEnabled = true;
            scene.postProcess.tonemap = tonemap_operator::ACES_FITTED;
        }
        const bool postProcessed = flags == view_flags::NONE;
        CAPTURE(postProcessed);
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), render_target_id(), 0.9f);
        view.flags = flags;
        for (const render_target_id target : targets) {
            view.target = target;
            scene.views.push_back(view);
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == formats.size());
        CHECK(fixture->stats().executed("tonemap"));
        CHECK(fixture->stats().executed("blit"));
        CHECK(fixture->stats().executed("screen_sprites"));
        CHECK(fixture->stats().executed("bloom_down_0") == postProcessed);

        const math::mat4 clipFromWorld = clip_from_world_of(view);
        for (usize index = 0; index < formats.size(); ++index) {
            const target_format_case &formatCase = formats[index];
            CAPTURE(formatCase.name);
            core::result<core::image> readBack = fixture->read_back(targets[index]);
            CONJURE_REQUIRE_OK(readBack);
            const core::image &image = readBack.value();
            const core::rgba8 empty = image.pixel(2, 2);
            const core::rgba8 solidColour = pixel_at(image, clipFromWorld, solidCentre);
            const core::rgba8 blendedColour = pixel_at(image, clipFromWorld, blendedCentre);
            const core::rgba8 spriteColour = image.pixel(spritePixel.x, spritePixel.y);
            CHECK(translucent_pixel_count(image) == 0);
            CHECK(empty.a == 255);
            // The tonemap's alpha 1 alone keeps this at 255: the forward pass's own rule that SOLID and MASK draws
            // write alpha 1 into the HDR frame (forward_pbr.hlsl output_alpha) cannot be seen through read_back,
            // and was proven once by reverting the tonemap alone (the solid quad stayed at 255, the rest fell).
            CHECK(solidColour.a == 255);
            CHECK(blendedColour.a == 255);
            CHECK(spriteColour.a == 255);
            if (postProcessed) {
                continue;
            }
            // Colour is untouched without post-processing: black where nothing drew, the solid quad white whatever
            // its alpha, and the blended quad and the sprite half way to white, so they still blend by their alpha.
            CAPTURE(static_cast<i32>(blendedColour.r));
            CAPTURE(static_cast<i32>(spriteColour.r));
            CHECK(empty.r == 0);
            CHECK(solidColour.r == 255);
            CHECK(std::abs(static_cast<i32>(blendedColour.r) - formatCase.halfByte) <= 2);
            CHECK(std::abs(static_cast<i32>(spriteColour.r) - formatCase.halfByte) <= 2);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - real-window RW2: a view's background shows exactly where nothing drew, the sky covers it "
              "[gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        // The Scene view's grey into the tonemap's own RGBA8_SRGB target, through the blit into BGRA8_SRGB, and into
        // RGBA16_FLOAT (read_back encodes it as sRGB); the last target keeps the default background.
        constexpr core::rgba8 GREY = {30, 31, 36, 255};
        const std::array<target_format_case, 3> formats = {{
          {rhi::texture_format::RGBA8_SRGB, "RGBA8_SRGB", 0},
          {rhi::texture_format::BGRA8_SRGB, "BGRA8_SRGB", 0},
          {rhi::texture_format::RGBA16_FLOAT, "RGBA16_FLOAT", 0},
        }};
        std::array<render_target_id, 3> greyTargets = {};
        for (usize index = 0; index < formats.size(); ++index) {
            greyTargets[index] = make_target(*fixture, TARGET_SIZE, true, formats[index].format);
        }
        const render_target_id blackTarget = make_target(*fixture, TARGET_SIZE);
        const mesh_asset quadMesh = mesh_asset::quad(0.5f);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);
        material_asset white = {};
        white.desc().unlit = true;
        const gpu_material_id whiteMaterial = fixture->upload_material(test_asset_id(2), white);
        const gpu_environment_id sky = fixture->upload_environment(
          test_asset_id(3),
          environment_asset::uniform(math::vec3(0.5f), 4)
        );

        render_scene scene = {};
        scene.meshes.push_back(instance_at(quad, whiteMaterial, math::vec3(0.0f), quadMesh.bounds()));
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        scene.postProcess.bloomEnabled = false;
        view_flags flags = view_flags::NO_POST_PROCESS;
        bool withSky = false;
        SUBCASE("without post-processing") {}
        SUBCASE("post-processed: a strong manual exposure and ACES leave the background alone") {
            flags = view_flags::NONE;
            scene.postProcess.exposure = exposure_mode::MANUAL;
            scene.postProcess.manualEv100 = -2.0f;
            scene.postProcess.tonemap = tonemap_operator::ACES_FITTED;
        }
        SUBCASE("an environment's sky covers the background") {
            withSky = true;
            scene.environment.environment = sky;
        }
        CAPTURE(withSky);
        CAPTURE(flags == view_flags::NONE);
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), blackTarget, 0.9f);
        view.flags = flags;
        scene.views.push_back(view);
        view.background = GREY;
        for (const render_target_id target : greyTargets) {
            view.target = target;
            scene.views.push_back(view);
        }
        const core::image black = render_and_read(*fixture, scene, blackTarget);
        CHECK(fixture->stats().viewsRendered == formats.size() + 1);
        CHECK(fixture->stats().executed("skybox") == withSky);

        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const core::rgba8 blackCorner = black.pixel(2, 2);
        const core::rgba8 blackCentre = pixel_at(black, clipFromWorld, math::vec3(0.0f));
        CAPTURE(static_cast<i32>(blackCorner.r));
        CHECK(blackCentre.a == 255);
        if (withSky) {
            // A uniform sky of linear 0.5: sRGB 188 on every channel.
            CHECK(std::abs(static_cast<i32>(blackCorner.r) - 188) <= 2);
            CHECK(blackCorner.r == blackCorner.b);
            CHECK(blackCorner.a == 255);
        } else {
            CHECK(blackCorner == core::rgba8{});
        }
        for (usize index = 0; index < formats.size(); ++index) {
            CAPTURE(formats[index].name);
            core::result<core::image> readBack = fixture->read_back(greyTargets[index]);
            CONJURE_REQUIRE_OK(readBack);
            const core::image &image = readBack.value();
            const core::rgba8 corner = image.pixel(2, 2);
            const core::rgba8 farCorner = image.pixel(TARGET_SIZE.x - 3, TARGET_SIZE.y - 3);
            const core::rgba8 centre = pixel_at(image, clipFromWorld, math::vec3(0.0f));
            CAPTURE(static_cast<i32>(corner.r));
            CAPTURE(static_cast<i32>(corner.g));
            CAPTURE(static_cast<i32>(corner.b));
            CAPTURE(static_cast<i32>(corner.a));
            CHECK(translucent_pixel_count(image) == 0);
            // Where nothing drew: exactly the background, or the sky that covers it.
            CHECK(corner == (withSky ? blackCorner : GREY));
            CHECK(farCorner == corner);
            // A solid surface covers the background completely: the quad reads as in the black view.
            CHECK(centre == blackCentre);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("particle - additive light leaves coverage untouched after opacity [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = exposure_scene(target, exposure_mode::MANUAL);
        scene.views[0].flags = view_flags::NO_POST_PROCESS | view_flags::KEEP_COVERAGE_ALPHA;
        particle &spark = scene.particles.emplace_back();
        spark.size = 1.0f;
        spark.colour = math::vec4(0.25f, 0.5f, 0.125f, 0.5f);
        i32 expected = 0;
        SUBCASE("additive light contributes no coverage") {}
        SUBCASE("ordinary alpha still covers half") {
            spark.additive = false;
            expected = 128;
        }
        const core::image image = render_and_read(*fixture, scene, target);
        const core::rgba8 centre = image.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2);
        CHECK(centre.g > centre.r);
        CHECK(std::abs(static_cast<i32>(centre.a) - expected) <= 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("ribbon - a solid wall hides a stroke but glass is drawn before it [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = exposure_scene(target, exposure_mode::MANUAL);
        scene.views.front().flags = view_flags::NO_POST_PROCESS;
        const auto centre = [&] {
            return render_and_read(*fixture, scene, target).pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2);
        };
        scene.ribbonPoints = {{{-1, 0, -1}, 0.0f}, {{1, 0, -1}, 1.0f}};
        auto &strip = scene.ribbons.emplace_back();
        strip.count = 2;
        strip.startColour = math::vec4(0, 1, 0, 1);
        strip.endColour = strip.startColour;
        strip.startWidth = 0.5f;
        strip.endWidth = 0.5f;
        const auto bare = centre();
        REQUIRE(bare.g > bare.r);

        auto surface = unlit_emissive(math::vec3(1, 0, 0), 1.0f);
        const auto quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const auto wall = fixture->upload_material(test_asset_id(2), surface);
        scene.meshes.push_back(slanted_quad(quad, wall, 1.0f, 0.0f, 0.0f));
        const auto hidden = centre();
        CHECK(hidden.r > hidden.g);

        surface.desc().alphaMode = alpha_mode::BLEND;
        surface.desc().baseColourFactor.a = 0.5f;
        const auto glass = fixture->upload_material(test_asset_id(3), surface);
        scene.meshes.front() = slanted_quad(quad, glass, 1.0f, 0.0f, 0.0f);
        const auto visible = centre();
        CHECK(visible.g == bare.g);
        CHECK(visible.r == bare.r);
        scene.ribbons.clear();
        const auto glassOnly = centre();
        CHECK(glassOnly.r > glassOnly.g);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("particle - dim additive dust preserves Game and Scene coverage beside a metered surface [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        scene.views[0].background = core::rgba8{30, 31, 36, 255};
        bool panel = false;
        bool sky = false;
        SUBCASE("Game without sky") {}
        SUBCASE("Game with sky") {
            sky = true;
        }
        SUBCASE("Scene without sky") {
            panel = true;
        }
        SUBCASE("Scene with sky") {
            panel = true;
            sky = true;
        }
        if (panel) {
            scene.views[0].flags = view_flags::KEEP_COVERAGE_ALPHA;
        }
        if (sky) {
            scene.environment.environment = fixture->upload_environment(
              test_asset_id(4), environment_asset::uniform(math::vec3(EXPOSURE_SURFACE_LUMINANCE), 4)
            );
        }
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(60.0f), math::vec2(68.0f)));
        // Cover a patch on the left, clear of the centre. If a dim texel contributes its own
        // brightness as coverage, the exposure meter sees it as white over an empty backdrop.
        particle &dust = scene.particles.emplace_back();
        dust.position.x = -0.22f;
        dust.size = 0.32f;
        dust.texture = fixture->upload_texture(
          test_asset_id(3),
          texture_asset::solid_colour(core::rgba8{13, 13, 13, 255}, texture_colour_space::LINEAR, 4, 4)
        );
        dust.textureKey = 3;
        const core::image picture = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("exposure_adapt"));
        CHECK(fixture->stats().particleBindings == 1);
        const auto lit = picture.pixel(32, 64);
        const auto bare = picture.pixel(96, 64);
        CHECK(lit.r > bare.r);
        CHECK(lit.a == bare.a);
        CHECK(lit.a == (panel && !sky ? 0 : 255));
        const f32 brightness = linear_luminance(picture.pixel(64, 64));
        CHECK(brightness / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("particle - black additive texels leave the backdrop and automatic exposure alone [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = exposure_scene(target, exposure_mode::AUTOMATIC);
        scene.views[0].background = core::rgba8{30, 31, 36, 255};
        SUBCASE("Game") {}
        SUBCASE("Scene") {
            scene.views[0].flags = view_flags::KEEP_COVERAGE_ALPHA;
        }
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id material = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), EXPOSURE_SURFACE_LUMINANCE)
        );
        scene.meshes.push_back(quad_over_pixels(quad, material, math::vec2(60.0f), math::vec2(68.0f)));
        const core::image before = render_and_read(*fixture, scene, target);
        particle &spark = scene.particles.emplace_back();
        spark.size = 8.0f;
        spark.texture = fixture->upload_texture(
          test_asset_id(3),
          texture_asset::solid_colour(core::rgba8{0, 0, 0, 255}, texture_colour_space::LINEAR, 4, 4)
        );
        spark.textureKey = 3;
        const core::image after = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("exposure_adapt"));
        CHECK(fixture->stats().particleBindings == 1);
        CHECK(after.pixel(4, 4) == before.pixel(4, 4));
        const f32 brightness = linear_luminance(after.pixel(TARGET_SIZE.x / 2, TARGET_SIZE.y / 2));
        CHECK(brightness / METERED_BRIGHTNESS == doctest::Approx(1.0f).epsilon(0.05));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("render_view - KEEP_COVERAGE_ALPHA leaves the image transparent where nothing drew, without the "
              "background [gpu]") {
        // The editor's Scene panel paints its themed backdrop and grid under its picture (04_editor.md 3.15): its
        // view keeps the coverage as alpha, while every other view, the Scene view's screenshots included, stays
        // opaque over its background (real-window RW2).
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        // The tonemap's own RGBA8_SRGB target, and RGBA8_UNORM through the encoding blit (code sweep F400 option B).
        constexpr core::rgba8 GREY = {30, 31, 36, 255};
        const std::array<target_format_case, 2> formats = {{
          {rhi::texture_format::RGBA8_SRGB, "RGBA8_SRGB", 0},
          {rhi::texture_format::RGBA8_UNORM, "RGBA8_UNORM", 0},
        }};
        std::array<render_target_id, 2> coverageTargets = {};
        for (usize index = 0; index < formats.size(); ++index) {
            coverageTargets[index] = make_target(*fixture, TARGET_SIZE, true, formats[index].format);
        }
        const render_target_id opaqueTarget = make_target(*fixture, TARGET_SIZE);
        const mesh_asset quadMesh = mesh_asset::quad(0.5f);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), quadMesh);
        material_asset white = {};
        white.desc().unlit = true;
        const gpu_material_id whiteMaterial = fixture->upload_material(test_asset_id(2), white);

        render_scene scene = {};
        scene.meshes.push_back(instance_at(quad, whiteMaterial, math::vec3(0.0f), quadMesh.bounds()));
        scene.ssao.enabled = false;
        scene.shadows.enabled = false;
        view_flags flags = view_flags::NO_POST_PROCESS;
        SUBCASE("without post-processing, as the 2D Scene view draws") {}
        SUBCASE("post-processed with automatic exposure, bloom and ACES, as the 3D Scene view draws") {
            flags = view_flags::NONE;
            scene.postProcess.exposure = exposure_mode::AUTOMATIC;
            scene.postProcess.bloomEnabled = true;
            scene.postProcess.tonemap = tonemap_operator::ACES_FITTED;
        }
        CAPTURE(flags == view_flags::NONE);
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), opaqueTarget, 0.9f);
        view.flags = flags;
        view.background = GREY;
        scene.views.push_back(view);
        view.flags = flags | view_flags::KEEP_COVERAGE_ALPHA;
        for (const render_target_id target : coverageTargets) {
            view.target = target;
            scene.views.push_back(view);
        }
        const core::image opaque = render_and_read(*fixture, scene, opaqueTarget);
        CHECK(fixture->stats().viewsRendered == formats.size() + 1);

        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const core::rgba8 opaqueCentre = pixel_at(opaque, clipFromWorld, math::vec3(0.0f));
        // Without the flag: opaque, the background where nothing drew (bloom spilling past the quad adds to it when
        // post-processed, so the exact grey is checked without).
        CHECK(translucent_pixel_count(opaque) == 0);
        CHECK(opaqueCentre.a == 255);
        if (flags != view_flags::NONE) {
            CHECK(opaque.pixel(2, 2) == GREY);
        }
        for (usize index = 0; index < formats.size(); ++index) {
            CAPTURE(formats[index].name);
            core::result<core::image> readBack = fixture->read_back(coverageTargets[index]);
            CONJURE_REQUIRE_OK(readBack);
            const core::image &image = readBack.value();
            const core::rgba8 corner = image.pixel(2, 2);
            const core::rgba8 farCorner = image.pixel(TARGET_SIZE.x - 3, TARGET_SIZE.y - 3);
            const core::rgba8 centre = pixel_at(image, clipFromWorld, math::vec3(0.0f));
            CAPTURE(static_cast<i32>(corner.r));
            CAPTURE(static_cast<i32>(corner.a));
            CAPTURE(static_cast<i32>(centre.r));
            CAPTURE(static_cast<i32>(centre.a));
            // Where nothing drew: no coverage and no background, so what lies under the picture shows.
            CHECK(corner.a == 0);
            CHECK(farCorner.a == 0);
            CHECK(translucent_pixel_count(image) > 0);
            // A solid surface is fully covered.
            CHECK(centre.a == 255);
            if (flags == view_flags::NONE) {
                continue;
            }
            // Colour is untouched without post-processing: nothing where nothing drew, not the grey, and the quad
            // reads as in the opaque view.
            CHECK(corner == core::rgba8{0, 0, 0, 0});
            CHECK(centre == opaqueCentre);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - MSAA 4x gives a slanted edge of an unlit quad intermediate pixels and leaves interior and "
              "exterior exact [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id white = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), 1.0f)
        );
        // Without post-processing the read-back is the unlit colour as it is: white on black.
        render_scene scene = {};
        render_view view = edge_view(target);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(slanted_quad(quad, white, 1.0f, 0.3f, 0.0f));
        scene.shadows.enabled = false;

        // The 1x control: every pixel is the quad or the background.
        const core::image single = render_and_read(*fixture, scene, target);
        CHECK(intermediate_pixel_count(single) == 0);

        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        const core::image multisampled = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().msaaSampleCount == 4);
        CHECK(intermediate_pixel_count(multisampled) > 32);
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        CHECK(pixel_at(multisampled, clipFromWorld, math::vec3(0.0f)).r == 255);
        CHECK(multisampled.pixel(1, 1).r == 0);
        // Wherever no edge crosses the pixel the resolve is exact: the image is the single-sample one.
        const filter_changes changes = changes_of_filter(multisampled, single);
        CHECK(changes.flatPixels > TARGET_SIZE.x * TARGET_SIZE.y / 2);
        CHECK(changes.changedFlatPixels == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - FXAA blends a hard diagonal edge and returns flat regions and alpha bit-identical to the "
              "unfiltered frame [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id white = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), 2.0f)
        );
        render_scene scene = {};
        plain_post_processing(scene);
        scene.views.push_back(edge_view(target));
        scene.meshes.push_back(slanted_quad(quad, white, 1.0f, 0.3f, 0.0f));

        const core::image unfiltered = render_and_read(*fixture, scene, target);
        CHECK_FALSE(fixture->stats().executed("fxaa"));
        CHECK(intermediate_pixel_count(unfiltered) == 0);

        // The default sub-pixel amount (0.75), none (edges only) and the most (softest): each blends the edge and
        // leaves flat regions and alpha bit-identical, and the amount reaches the shader, so none and the most
        // filter some edge pixel differently.
        const std::array<f32, 3> subpixelAmounts = {anti_aliasing_settings{}.fxaaSubpixel, 0.0f, 1.0f};
        std::array<core::image, 3> filtered = {};
        for (usize index = 0; index < subpixelAmounts.size(); ++index) {
            CAPTURE(subpixelAmounts[index]);
            fixture->set_anti_aliasing(
              anti_aliasing_settings{.post = post_anti_aliasing::FXAA, .fxaaSubpixel = subpixelAmounts[index]}
            );
            filtered[index] = render_and_read(*fixture, scene, target);
            CHECK(fixture->stats().executed("fxaa"));
            CHECK(intermediate_pixel_count(filtered[index]) > 16);
            const filter_changes changes = changes_of_filter(filtered[index], unfiltered);
            CHECK(changes.flatPixels > TARGET_SIZE.x * TARGET_SIZE.y / 2);
            CHECK(changes.changedFlatPixels == 0);
            CHECK(changes.changedAlpha == 0);
        }
        u32 subpixelDifferences = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                subpixelDifferences += filtered[1].pixel(x, y) != filtered[2].pixel(x, y) ? 1u : 0u;
            }
        }
        CHECK(subpixelDifferences > 0);

        // Without the override the scene's antiAliasing group supplies the amount, and it reaches the shader as the
        // override's does: the most and none through the scene give the images they gave through the override.
        fixture->clear_anti_aliasing_override();
        const std::array<usize, 2> sceneAmountIndices = {2, 1};
        for (const usize index : sceneAmountIndices) {
            CAPTURE(subpixelAmounts[index]);
            scene.antiAliasing = anti_aliasing_settings{
              .post = post_anti_aliasing::FXAA,
              .fxaaSubpixel = subpixelAmounts[index]
            };
            const core::image throughScene = render_and_read(*fixture, scene, target);
            CHECK(fixture->stats().executed("fxaa"));
            const bool sameAsOverride = throughScene == filtered[index];
            CHECK(sameAsOverride);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - FXAA leaves screen sprites untouched [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        // An untextured (white) screen sprite turned 0.5 rad about its centre: hard slanted edges FXAA would blend.
        render_scene scene = {};
        plain_post_processing(scene);
        scene.views.push_back(edge_view(target));
        sprite hud = {};
        hud.space = sprite_space::SCREEN;
        hud.size = math::vec2(48.0f);
        const math::mat4 centred = glm::translate(math::mat4(1.0f), math::vec3(64.0f, 64.0f, 0.0f));
        hud.worldFromLocal = glm::rotate(centred, 0.5f, math::vec3(0.0f, 0.0f, 1.0f));
        scene.sprites.push_back(hud);

        const core::image unfiltered = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().spritesDrawn == 1);
        CHECK(unfiltered.pixel(64, 64).r == 255);
        fixture->set_anti_aliasing(anti_aliasing_settings{.post = post_anti_aliasing::FXAA});
        const core::image filtered = render_and_read(*fixture, scene, target);
        const render_stats &stats = fixture->stats();
        const std::vector<std::string_view> passes(stats.passNames.begin(), stats.passNames.end());
        CHECK(passes == std::vector<std::string_view>{"tonemap", "fxaa", "screen_sprites"});
        u32 changed = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                changed += filtered.pixel(x, y) != unfiltered.pixel(x, y) ? 1u : 0u;
            }
        }
        CHECK(changed == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W3-AA-L4 [gpu] under MSAA a target's depth read-back equals the 1x read-back "
              "away from edges and holds the nearer surface on edges") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // Under MSAA the scene passes draw into a multisampled depth buffer; the target's own depth is written by
        // msaa_depth_resolve, with the closest sample of each pixel. Without it the read-back would hold the far
        // plane everywhere (the end-of-view clear of a depth no pass wrote).
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id white = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), 1.0f)
        );
        render_scene scene = {};
        render_view view = edge_view(target);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        // A slanted quad at z = 0 in front of one at z = -2 that fills the view: both face the camera, so each has
        // one depth over all its pixels and samples.
        scene.meshes.push_back(slanted_quad(quad, white, 0.6f, 0.3f, 0.0f));
        scene.meshes.push_back(slanted_quad(quad, white, 4.0f, 0.0f, -2.0f));
        scene.shadows.enabled = false;
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const math::vec4 nearClip = clipFromWorld * math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        const math::vec4 farClip = clipFromWorld * math::vec4(0.0f, 0.0f, -2.0f, 1.0f);
        const f32 nearDepth = nearClip.z / nearClip.w;
        const f32 farDepth = farClip.z / farClip.w;
        REQUIRE(nearDepth > farDepth);   // reverse-Z: nearer is larger
        const auto readDepth = [&]() {
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            core::result<depth_read_back> depth = fixture->read_back_depth(target);
            CONJURE_REQUIRE_OK(depth);
            REQUIRE(depth.value().size == TARGET_SIZE);
            return std::move(depth).value().depth;
        };
        const auto isNear = [nearDepth, farDepth](f32 depth) {
            return std::abs(depth - nearDepth) < std::abs(depth - farDepth);
        };

        const std::vector<f32> single = readDepth();
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        const std::vector<f32> multisampled = readDepth();
        CHECK(fixture->stats().executed("msaa_depth_resolve"));
        u32 nearSingle = 0;
        u32 nearMultisampled = 0;
        u32 flatPixels = 0;
        u32 changedFlatPixels = 0;
        u32 fartherPixels = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                const usize index = static_cast<usize>(y) * TARGET_SIZE.x + x;
                nearSingle += isNear(single[index]) ? 1u : 0u;
                nearMultisampled += isNear(multisampled[index]) ? 1u : 0u;
                // A pixel the 1x read-back places on the far quad while the 4x one gives it the near one is an edge
                // pixel whose closest sample lies on the near quad; the reverse would be a farther surface.
                fartherPixels += isNear(single[index]) && !isNear(multisampled[index]) ? 1u : 0u;
                bool flat = true;
                for (i32 dy = -1; dy <= 1; ++dy) {
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const i32 nx = std::clamp(static_cast<i32>(x) + dx, 0, static_cast<i32>(TARGET_SIZE.x) - 1);
                        const i32 ny = std::clamp(static_cast<i32>(y) + dy, 0, static_cast<i32>(TARGET_SIZE.y) - 1);
                        const usize neighbour = static_cast<usize>(ny) * TARGET_SIZE.x + static_cast<usize>(nx);
                        flat = flat && isNear(single[neighbour]) == isNear(single[index]);
                    }
                }
                if (!flat) {
                    continue;
                }
                ++flatPixels;
                changedFlatPixels += multisampled[index] == doctest::Approx(single[index]).epsilon(1.0e-5) ? 0u : 1u;
            }
        }
        CAPTURE(nearSingle);
        CAPTURE(nearMultisampled);
        CHECK(nearSingle > 200);
        CHECK(flatPixels > TARGET_SIZE.x * TARGET_SIZE.y / 2);
        CHECK(changedFlatPixels == 0);
        CHECK(fartherPixels == 0);
        CHECK(nearMultisampled > nearSingle);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a lit, AO-shaded floor under MSAA 4x matches 1x within 1/255 away from edges [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // Inside a surface every sample of a pixel is the same, so the HDR resolve is exact, and the light lists
        // and the AO see equivalent inputs (every depth sample, the closest-sample depth and normal).
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), mesh_asset::unit_cube());
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());
        render_scene scene = {};
        plain_post_processing(scene);
        scene.ssao.enabled = true;
        scene.shadows.enabled = true;
        const render_view view = look_at_view(math::vec3(0.0f, 4.0f, 6.0f), math::vec3(0.0f), target, 0.9f);
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        scene.meshes.push_back(pillar_at(cube, material, math::vec3(0.0f)));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = glm::normalize(math::vec3(0.4f, -1.0f, -0.3f));
        sun.intensity = 2.0f;
        sun.castsShadows = true;
        scene.lights.push_back(sun);
        light lamp = {};
        lamp.type = light_type::POINT;
        lamp.position = math::vec3(-1.5f, 1.0f, 1.0f);
        lamp.range = 4.0f;
        lamp.intensity = 4.0f;
        scene.lights.push_back(lamp);

        const core::image single = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("ssao_gtao"));
        CHECK(fixture->stats().executed("light_cull"));
        core::result<depth_read_back> singleDepth = fixture->read_back_depth(target);
        CONJURE_REQUIRE_OK(singleDepth);
        const std::vector<f32> &depth = singleDepth.value().depth;
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        const core::image multisampled = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("msaa_depth_resolve"));
        CHECK(fixture->stats().executed("ssao_gtao"));

        // Away from edges: pixels whose 3 x 3 neighbourhood at 1x varies by at most 2 levels per channel (no edge
        // between surfaces, such as the crease at the pillar's foot, which MSAA rightly blends), at least EDGE_MARGIN
        // pixels from the image border and from every depth discontinuity of the 1x frame (the pillar's silhouette,
        // the floor's far end against the empty background). Nearer a discontinuity than that, the AO differs by
        // design: the resolved depth is each pixel's closest sample, which moves a silhouette in the AO input by up
        // to a pixel, and the half-resolution AO with its blur and depth-aware upsample carries that onto the floor
        // around it (measured on WARP: up to 5 levels).
        constexpr i32 EDGE_MARGIN = 8;
        constexpr i32 width = static_cast<i32>(TARGET_SIZE.x);
        constexpr i32 height = static_cast<i32>(TARGET_SIZE.y);
        const auto depthAt = [&depth](i32 x, i32 y) {
            return depth[static_cast<usize>(y) * static_cast<usize>(width) + static_cast<usize>(x)];
        };
        std::vector<u8> nearEdge(static_cast<usize>(width) * static_cast<usize>(height), 0);
        for (i32 y = 0; y < height; ++y) {
            for (i32 x = 0; x < width; ++x) {
                const bool border = x < EDGE_MARGIN || y < EDGE_MARGIN || x >= width - EDGE_MARGIN ||
                  y >= height - EDGE_MARGIN;
                // Reverse-Z depth is 1 / distance up to a scale: neighbours on one surface differ by a few percent at
                // most here, a silhouette or the background (0) by far more.
                const f32 here = depthAt(x, y);
                const f32 right = depthAt(std::min(x + 1, width - 1), y);
                const f32 below = depthAt(x, std::min(y + 1, height - 1));
                const f32 largest = std::max({here, right, below});
                const f32 smallest = std::min({here, right, below});
                const bool discontinuity = largest > 0.0f && smallest < largest * 0.9f;
                if (!border && !discontinuity) {
                    continue;
                }
                for (i32 dy = -EDGE_MARGIN; dy <= EDGE_MARGIN; ++dy) {
                    for (i32 dx = -EDGE_MARGIN; dx <= EDGE_MARGIN; ++dx) {
                        const i32 nx = std::clamp(x + dx, 0, width - 1);
                        const i32 ny = std::clamp(y + dy, 0, height - 1);
                        nearEdge[static_cast<usize>(ny) * static_cast<usize>(width) + static_cast<usize>(nx)] = 1;
                    }
                }
            }
        }
        u32 compared = 0;
        u32 differing = 0;
        i32 largestDifference = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                if (nearEdge[static_cast<usize>(y) * TARGET_SIZE.x + x] != 0 || !smooth_at(single, x, y, 2)) {
                    continue;
                }
                ++compared;
                const core::rgba8 centre = single.pixel(x, y);
                const core::rgba8 resolved = multisampled.pixel(x, y);
                const i32 difference = std::max({
                  std::abs(static_cast<i32>(resolved.r) - static_cast<i32>(centre.r)),
                  std::abs(static_cast<i32>(resolved.g) - static_cast<i32>(centre.g)),
                  std::abs(static_cast<i32>(resolved.b) - static_cast<i32>(centre.b)),
                });
                largestDifference = std::max(largestDifference, difference);
                differing += difference > 1 ? 1u : 0u;
            }
        }
        CAPTURE(compared);
        CAPTURE(largestDifference);
        CHECK(compared > TARGET_SIZE.x * TARGET_SIZE.y / 4);
        CHECK(differing == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - the HDR resolve keeps a bright-on-dark edge from aliasing [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // A quad 50 times brighter than white on black, without post-processing (exposure 1, values clipped at 1).
        // A box resolve makes a pixel with one covered sample of four 12.5: still white, so the edge would be as
        // hard as at 1x. Weighting each sample by 1 / (1 + its exposed brightness) gives that pixel about a third.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_material_id bright = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), 50.0f)
        );
        render_scene scene = {};
        render_view view = edge_view(target);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(slanted_quad(quad, bright, 1.0f, 0.3f, 0.0f));
        scene.shadows.enabled = false;
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
        const core::image resolved = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("msaa_hdr_resolve"));
        u32 softEdgePixels = 0;
        for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                const u8 red = resolved.pixel(x, y).r;
                softEdgePixels += red > 0 && red < 230 ? 1u : 0u;
            }
        }
        CAPTURE(softEdgePixels);
        CHECK(softEdgePixels > 16);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W3-AA-L4 [gpu] a sub-viewport view under MSAA with bloom has zero HDR and no "
              "bloom outside its viewport") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The HDR resolve writes every pixel of the view's single-sample HDR, as the single-sample path's clear does.
        // The view's size is no multiple of the dispatch's 8 x 8 groups: a resolve that left out its last columns or
        // rows would show them black in the bright view without bloom. The dark view then gets the pooled textures the
        // bright one filled, and none of that light may stay in them for bloom to carry on.
        constexpr math::uvec2 VIEW_SIZE = math::uvec2(61, 101);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        const gpu_mesh_id fillingQuad = fixture->upload_mesh(test_asset_id(4), mesh_asset::quad(4.0f));
        const gpu_material_id bright = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), 20.0f)
        );
        const gpu_material_id black = fixture->upload_material(
          test_asset_id(3),
          unlit_emissive(math::vec3(0.0f), 0.0f)
        );
        render_scene scene = {};
        plain_post_processing(scene);
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});

        render_view left = edge_view(target);
        left.viewport = math::urect{0, 0, VIEW_SIZE.x, VIEW_SIZE.y};
        scene.views = {left};
        scene.meshes.push_back(slanted_quad(fillingQuad, bright, 4.0f, 0.0f, 0.0f));
        const core::image resolved = render_and_read(*fixture, scene, target);
        CHECK(resolved.pixel(VIEW_SIZE.x - 1, 0).r == 255);
        CHECK(resolved.pixel(0, VIEW_SIZE.y - 1).r == 255);
        scene.postProcess.bloomEnabled = true;
        const core::image lightened = render_and_read(*fixture, scene, target);
        CHECK(lightened.pixel(VIEW_SIZE.x - 1, VIEW_SIZE.y - 1).r == 255);

        // The same view with a black quad only: everything it shows is black.
        scene.meshes = {slanted_quad(quad, black, 0.2f, 0.0f, 0.0f)};
        const core::image dark = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().executed("msaa_hdr_resolve"));
        CHECK(fixture->stats().executed("bloom_down_0"));
        u32 lit = 0;
        for (u32 y = 0; y < VIEW_SIZE.y; ++y) {
            for (u32 x = 0; x < VIEW_SIZE.x; ++x) {
                const core::rgba8 pixel = dark.pixel(x, y);
                lit += (pixel.r | pixel.g | pixel.b) != 0 ? 1u : 0u;
            }
        }
        CHECK(lit == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a split-screen view's FXAA does not read across its viewport [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The left view sees nothing and stays black up to its edge, next to the right view's white, after a frame
        // in which both views, at the same sizes, filled their textures with white: the pool hands those back, so
        // light left in one would show. That each view shows what it shows alone is code sweep F047's cases, below.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(4.0f));
        const gpu_material_id white = fixture->upload_material(
          test_asset_id(2),
          unlit_emissive(math::vec3(1.0f), 2.0f)
        );
        render_scene scene = {};
        plain_post_processing(scene);
        scene.meshes.push_back(slanted_quad(quad, white, 4.0f, 0.0f, 0.0f));
        fixture->set_anti_aliasing(anti_aliasing_settings{.post = post_anti_aliasing::FXAA});
        constexpr u32 LEFT_WIDTH = 61;
        constexpr u32 HEIGHT = 101;
        render_view left = edge_view(target);
        left.viewport = math::urect{0, 0, LEFT_WIDTH, HEIGHT};
        render_view right = edge_view(target);
        right.viewport = math::urect{LEFT_WIDTH, 0, TARGET_SIZE.x - LEFT_WIDTH, HEIGHT};
        scene.views = {left, right};
        const core::image whiteViews = render_and_read(*fixture, scene, target);
        CHECK(whiteViews.pixel(LEFT_WIDTH - 1, HEIGHT - 1).r == 255);

        scene.views[0].layerMask = 0;   // sees nothing: black
        const core::image split = render_and_read(*fixture, scene, target);
        CHECK(fixture->stats().count("fxaa") == 2);
        u32 litOnLeft = 0;
        u32 whiteOnRight = 0;
        for (u32 y = 0; y < HEIGHT; ++y) {
            for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                const core::rgba8 pixel = split.pixel(x, y);
                if (x < LEFT_WIDTH) {
                    litOnLeft += (pixel.r | pixel.g | pixel.b) != 0 ? 1u : 0u;
                } else {
                    whiteOnRight += pixel.r == 255 ? 1u : 0u;
                }
            }
        }
        CHECK(litOnLeft == 0);
        CHECK(whiteOnRight > 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F047 [gpu] a view at an odd pixel of a larger target shows what it shows "
              "alone") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The view's textures used to have the target's size: light tiles, SSAO and screen sprites were placed
        // against the target, bloom read past the view and tonemap squeezed the whole target into the viewport.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        check_placed_view(fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F047 [gpu] split-screen views each show what they show alone") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // Two cameras side by side, the left one narrower: neither reads the other's pixels, tiles or bloom.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        render_scene scene = placement_scene(*fixture);
        constexpr math::uvec2 LEFT = math::uvec2(61, 75);
        constexpr rhi::texture_format FORMAT = rhi::texture_format::RGBA8_UNORM;
        const render_target_id leftTarget = make_target(*fixture, LEFT, true, FORMAT);
        const render_target_id rightTarget = make_target(*fixture, PLACED_VIEW_SIZE, true, FORMAT);
        const render_target_id shared = make_target(
          *fixture,
          math::uvec2(LEFT.x + PLACED_VIEW_SIZE.x, PLACED_VIEW_SIZE.y),
          true,
          FORMAT
        );
        render_view left = placement_view(-1.5f, shared);
        left.viewport = math::urect{0, 0, LEFT.x, LEFT.y};
        render_view right = placement_view(1.5f, shared);
        right.viewport = math::urect{LEFT.x, 0, PLACED_VIEW_SIZE.x, PLACED_VIEW_SIZE.y};
        scene.views = {
          placement_view(-1.5f, leftTarget),
          placement_view(1.5f, rightTarget),
          left,
          right,
        };
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().viewsRendered == 4);
        const core::result<core::image> leftAlone = fixture->read_back(leftTarget);
        const core::result<core::image> rightAlone = fixture->read_back(rightTarget);
        const core::result<core::image> both = fixture->read_back(shared);
        CONJURE_REQUIRE_OK(leftAlone);
        CONJURE_REQUIRE_OK(rightAlone);
        CONJURE_REQUIRE_OK(both);
        CHECK(colour_count(leftAlone.value()) > 200);
        CHECK(colour_count(rightAlone.value()) > 200);
        CHECK(differing_pixels(both.value(), math::uvec2(0, 0), leftAlone.value()) == 0);
        CHECK(differing_pixels(both.value(), math::uvec2(LEFT.x, 0), rightAlone.value()) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - CLEAR_TARGET leaves opaque black around a view smaller than its target [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        constexpr math::urect PLACE = math::urect{13, 7, PLACED_VIEW_SIZE.x, PLACED_VIEW_SIZE.y};
        for (const rhi::texture_format format : {rhi::texture_format::RGBA8_UNORM, rhi::texture_format::RGBA8_SRGB}) {
            CAPTURE(rhi::to_string(format));
            const render_target_id aloneTarget = make_target(*fixture, PLACED_VIEW_SIZE, true, format);
            const render_target_id target = make_target(*fixture, math::uvec2(131, 101), true, format);
            render_scene scene = placement_scene(*fixture);
            // The bars' pixels that are not opaque black.
            const auto unclear = [&](const core::image &image) {
                u32 count = 0;
                for (u32 y = 0; y < image.height(); ++y) {
                    for (u32 x = 0; x < image.width(); ++x) {
                        const bool inside = x >= PLACE.x && x < PLACE.x + PLACE.width && y >= PLACE.y
                          && y < PLACE.y + PLACE.height;
                        count += !inside && image.pixel(x, y) != core::rgba8{0, 0, 0, 255} ? 1u : 0u;
                    }
                }
                return count;
            };

            // A frame that fills the target, then the smaller view without the flag: it leaves the rest alone.
            render_view whole = placement_view(0.0f, target);
            whole.background = core::rgba8{200, 40, 40, 255};
            scene.views = {whole};
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            render_view placed = placement_view(0.0f, target);
            placed.viewport = PLACE;
            scene.views = {placement_view(0.0f, aloneTarget), placed};
            CONJURE_REQUIRE_OK(fixture->render(scene));
            core::result<core::image> image = fixture->read_back(target);
            CONJURE_REQUIRE_OK(image);
            CHECK(unclear(image.value()) > 1000);

            // With it the rest is black, and the view shows what it shows alone.
            scene.views[1].flags |= view_flags::CLEAR_TARGET;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            image = fixture->read_back(target);
            CONJURE_REQUIRE_OK(image);
            CHECK(unclear(image.value()) == 0);
            const core::result<core::image> alone = fixture->read_back(aloneTarget);
            CONJURE_REQUIRE_OK(alone);
            CHECK(differing_pixels(image.value(), math::uvec2(PLACE.x, PLACE.y), alone.value()) == 0);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - a view smaller than its target leaves the target's depth at the far plane [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // The target's depth has the target's size, so a smaller view renders with a depth of its own; the target's
        // does not keep what an earlier frame drew.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        render_scene scene = placement_scene(*fixture);
        scene.views = {placement_view(0.0f, target)};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const auto nearestDepth = [&fixture, target]() {
            const core::result<depth_read_back> depth = fixture->read_back_depth(target);
            CONJURE_REQUIRE_OK(depth);
            return *std::max_element(depth.value().depth.begin(), depth.value().depth.end());
        };
        CHECK(nearestDepth() > 0.0f);
        scene.views[0].viewport = math::urect{13, 7, PLACED_VIEW_SIZE.x, PLACED_VIEW_SIZE.y};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(nearestDepth() == 0.0f);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W3-AA-L6 [gpu] specular AA lowers the frame-to-frame variance of a finely "
              "normal-mapped sphere's highlight") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // A glossy grey metal sphere (perceptual roughness 0.1, a GGX lobe under a degree wide) with 20 degree bumps
        // about ten pixels apart, lit from behind the camera by a light source far smaller than the bumps' spread of
        // reflected directions. Each bump reflects it in a glint a fraction of a pixel wide: without specular AA a
        // pixel shows it only when its centre happens to fall on it, so moving the camera by half a pixel switches
        // glints on and off all over the disc. The normal's change across each 2x2 quad widens the lobe to about a
        // pixel, so the same move changes each pixel only part of the way.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        static_cast<void>(fixture->upload_texture(test_asset_id(2), egg_crate_normal_map(glm::radians(20.0f), 8)));
        material_asset bumped = grey_metal(0.1f);
        bumped.desc().normalScale = 1.0f;
        bumped.desc().textures[static_cast<usize>(material_texture::NORMAL)] =
          assets::asset_ref<texture_asset>(test_asset_id(2));
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), bumped);

        render_scene scene = {};
        scene.meshes.push_back(instance_at(sphere, material, math::vec3(0.0f), sphereMesh.bounds()));
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;

        // Two cameras a quarter of a pixel either side of the axis, measured at the sphere's front 4 m away, and the
        // disc three pixels in from the rim, so the silhouette's own edge stays out of the measure.
        constexpr f32 VERTICAL_FOV = 0.6f;
        const f32 metresPerPixel = 2.0f * 4.0f * std::tan(0.5f * VERTICAL_FOV) / static_cast<f32>(TARGET_SIZE.y);
        const std::array<f32, 2> offsets = {-0.25f * metresPerPixel, 0.25f * metresPerPixel};
        const render_view centred = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target, VERTICAL_FOV);
        const sphere_disc disc = unit_sphere_disc(clip_from_world_of(centred), 3.0f);
        const auto changeBetweenOffsets = [&]() {
            std::array<core::image, 2> frames = {};
            for (usize index = 0; index < offsets.size(); ++index) {
                CAPTURE(index);
                const math::vec3 shift(offsets[index], 0.0f, 0.0f);
                render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f) + shift, shift, target, VERTICAL_FOV);
                view.flags = view_flags::NO_POST_PROCESS;
                scene.views = {view};
                frames[index] = render_and_read(*fixture, scene, target);
            }
            return change_between(frames[0], frames[1], disc);
        };

        SUBCASE("under a sun from the camera: the direct lights read the widened roughness") {
            light sun = {};
            sun.type = light_type::DIRECTIONAL;
            sun.direction = math::vec3(0.0f, 0.0f, -1.0f);   // from the camera toward the sphere
            sun.intensity = 0.5f;
            sun.castsShadows = false;
            scene.lights.push_back(sun);
            scene.environment = black_environment(*fixture, 4);   // the highlight alone
            const frame_change change = changeBetweenOffsets();
            const f32 relativeChange = change.meanDifference / std::max(change.meanLuminance, 1e-6f);
            CAPTURE(change.meanLuminance);
            CAPTURE(change.meanDifference);
            CAPTURE(relativeChange);
            // The glints are there in both frames (about 0.026; the unfiltered ones clip and miss to under 0.002), so
            // the measure is not of a black disc. The relative change is about 0.48 on WARP, 1.48 without specular AA.
            // Bound rule (both subcases): the geometric mean of the filtered and unfiltered change, halfway between
            // them in ratio. Here that is sqrt(0.48 * 1.48) = 0.84; the bound stays at 0.75, the tighter choice,
            // which still leaves the filtered change a factor 1.6 below it and the unfiltered one a factor 2 above.
            CHECK(change.meanLuminance > 0.005f);
            CHECK(relativeChange < 0.75f);
        }

        SUBCASE("lit by a small bright patch of the environment alone: the prefiltered mip and the BRDF table read the "
                "widened roughness") {
            // No light: a 5 degree patch of radiance 20 behind the camera, the environment's only light, is what the
            // bumps reflect. Its glints come from the prefiltered mip the roughness picks (mip 0.5 of 5 at roughness
            // 0.1, where the patch is sharp) and from the BRDF table.
            scene.environment = patch_environment(*fixture, 4, glm::radians(5.0f), 20.0f);
            const frame_change change = changeBetweenOffsets();
            const f32 relativeChange = change.meanDifference / std::max(change.meanLuminance, 1e-6f);
            CAPTURE(change.meanLuminance);
            CAPTURE(change.meanDifference);
            CAPTURE(relativeChange);
            // About 0.019 and 0.47 on WARP; with the image-based reads at the material's roughness, about 0.009 and
            // 0.99. The bound by the rule of the sun subcase: sqrt(0.47 * 0.99) = 0.68, a factor 1.45 from each.
            CHECK(change.meanLuminance > 0.005f);
            CHECK(relativeChange < 0.68f);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("gpu - specular AA leaves the highlight of a flat glossy metal quad at the analytic GGX peak [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // A flat face has the same normal in every pixel, so the variance kernel is zero and the lobe keeps the
        // material's roughness: the sharp highlight of the existing flat-surface cases is unchanged. With the sun
        // and the camera on the quad's axis, the centre pixel sees the lobe's peak, F0 * D(0) * V * E with
        // D(0) = 1 / (pi * alpha^2) and V = 1 / 4 at N.L = N.V = 1.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const gpu_mesh_id quad = fixture->upload_mesh(test_asset_id(1), mesh_asset::quad(1.0f));
        constexpr f32 ROUGHNESS = 0.2f;
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), grey_metal(ROUGHNESS));

        render_scene scene = {};
        render_view view = edge_view(target);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(quad, material, math::vec3(0.0f), mesh_asset::quad(1.0f).bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);
        sun.intensity = 0.02f;
        sun.castsShadows = false;
        scene.lights.push_back(sun);
        scene.environment = black_environment(*fixture, 3);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        const core::image image = render_and_read(*fixture, scene, target);

        const f32 alpha = ROUGHNESS * ROUGHNESS;
        const f32 peak = 0.5f / (math::PI * alpha * alpha) * 0.25f * sun.intensity;   // about 0.5
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const f32 centre = linear_luminance(pixel_at(image, clipFromWorld, math::vec3(0.0f)));
        // Half a metre off the axis the half vector is about 5 degrees from the normal: a few percent of the peak.
        const f32 offPeak = linear_luminance(pixel_at(image, clipFromWorld, math::vec3(0.5f, 0.0f, 0.0f)));
        CAPTURE(peak);
        CAPTURE(centre);
        CAPTURE(offPeak);
        CHECK(centre == doctest::Approx(peak).epsilon(0.05));   // 0.49 on WARP
        CHECK(offPeak < 0.1f * centre);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W3-AA-L6 [gpu] under MSAA 4x an atlas tile's edge pixels sample its texture "
              "inside the tile") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // Under MSAA a pixel on a triangle's edge can have samples inside the triangle and its centre outside, where
        // UVs interpolated at the centre lie past the tile's edge, in the neighbouring tiles. The depth prepass and
        // the forward pass interpolate the UVs at the centroid of the covered samples instead, which is inside.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer(true);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset tileMesh = atlas_tile_quad();
        const gpu_mesh_id tile = fixture->upload_mesh(test_asset_id(1), tileMesh);
        render_scene scene = {};
        render_view view = edge_view(target);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.shadows.enabled = false;

        SUBCASE("an opaque tile's edge pixels take no colour from the neighbouring red tiles") {
            static_cast<void>(fixture->upload_texture(test_asset_id(2), atlas_texture(core::rgba8{255, 0, 0, 255})));
            material_asset atlas = {};
            atlas.desc().unlit = true;
            atlas.desc().textures[static_cast<usize>(material_texture::BASE_COLOUR)] =
              assets::asset_ref<texture_asset>(test_asset_id(2));
            const gpu_material_id material = fixture->upload_material(test_asset_id(3), atlas);
            scene.meshes.push_back(slanted_quad(tile, material, 1.0f, 0.3f, 0.0f));

            // The 1x control: every pixel centre the quad covers is inside the tile.
            const core::image single = render_and_read(*fixture, scene, target);
            CHECK(neighbour_tile_pixel_count(single) == 0);

            fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});
            const core::image multisampled = render_and_read(*fixture, scene, target);
            CHECK(fixture->stats().msaaSampleCount == 4);
            CHECK(intermediate_pixel_count(multisampled) > 32);
            const u32 neighbourPixels = neighbour_tile_pixel_count(multisampled);
            CAPTURE(neighbourPixels);
            CHECK(neighbourPixels == 0);   // about 90 on WARP with the UVs interpolated at the pixel centre
        }

        SUBCASE("a masked tile keeps every edge pixel the same opaque quad covers") {
            // White everywhere, transparent outside the tile. A masked surface whose UVs reach past the tile's edge
            // would discard the edge pixel in the prepass or the forward pass and leave a gap in its coverage.
            static_cast<void>(
              fixture->upload_texture(test_asset_id(2), atlas_texture(core::rgba8{255, 255, 255, 0}))
            );
            material_asset masked = {};
            masked.desc().unlit = true;
            masked.desc().alphaMode = alpha_mode::MASK;
            masked.desc().alphaCutoff = 0.25f;   // inside the tile bilinear filtering keeps alpha at 0.5 or more
            masked.desc().textures[static_cast<usize>(material_texture::BASE_COLOUR)] =
              assets::asset_ref<texture_asset>(test_asset_id(2));
            const gpu_material_id maskedMaterial = fixture->upload_material(test_asset_id(3), masked);
            material_asset opaque = {};
            opaque.desc().unlit = true;
            const gpu_material_id opaqueMaterial = fixture->upload_material(test_asset_id(4), opaque);
            fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 4});

            scene.meshes = {slanted_quad(tile, opaqueMaterial, 1.0f, 0.3f, 0.0f)};
            const core::image reference = render_and_read(*fixture, scene, target);
            CHECK(intermediate_pixel_count(reference) > 32);
            scene.meshes = {slanted_quad(tile, maskedMaterial, 1.0f, 0.3f, 0.0f)};
            const core::image cut = render_and_read(*fixture, scene, target);
            CHECK(fixture->stats().msaaSampleCount == 4);
            u32 differentPixels = 0;
            for (u32 y = 0; y < TARGET_SIZE.y; ++y) {
                for (u32 x = 0; x < TARGET_SIZE.x; ++x) {
                    differentPixels += cut.pixel(x, y) != reference.pixel(x, y) ? 1u : 0u;
                }
            }
            CAPTURE(differentPixels);
            CHECK(differentPixels == 0);   // about 80 on WARP with either pass interpolating at the pixel centre
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

#if CONJURE_RHI_VULKAN
    // Registered only where the Vulkan backend is compiled, as the rhi recording case is: elsewhere the two cases
    // would only skip, and a Windows leg allows no [gpu] skip.
    // Code sweep W5-VULKAN-MESHES: every perspective frame on lavapipe was black. glslang, unlike dxc, has no -Zpr, so
    // the SPIR-V read every matrix of a buffer transposed and threw each projected vertex out of the clip volume; only
    // orthographic frames without translation survived. The two cases below fail without common.hlsli's row-major
    // pragma (and, under the validation layer, without its register-free push-constant block and shadows.hlsli's
    // hook reads, whose SPIR-V the layer refuses).
    TEST_CASE("regression - code sweep W5-VULKAN-MESHES [gpu] two lit spheres in perspective on the software Vulkan "
              "adapter show in their own colours where they project") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset sphereMesh = mesh_asset::uv_sphere(1.0f, 32, 64);
        const gpu_mesh_id sphere = fixture->upload_mesh(test_asset_id(1), sphereMesh);
        const gpu_material_id white = fixture->upload_material(test_asset_id(2), white_rough());
        material_asset redAsset = white_rough();
        redAsset.desc().baseColourFactor = math::vec4(1.0f, 0.05f, 0.05f, 1.0f);
        const gpu_material_id red = fixture->upload_material(test_asset_id(3), redAsset);

        // Two materials make two draws, so the second reads its instance through a non-zero gDrawFirstInstance in the
        // push constants: were they lost, it would draw the first sphere again in red and leave its own place empty.
        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        const math::vec3 whiteCentre(-1.3f, 0.0f, 0.0f);
        const math::vec3 redCentre(1.3f, 0.0f, 0.0f);
        scene.meshes.push_back(instance_at(sphere, white, whiteCentre, sphereMesh.bounds()));
        scene.meshes.push_back(instance_at(sphere, red, redCentre, sphereMesh.bounds()));
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, 0.0f, -1.0f);   // from the camera toward the spheres
        sun.intensity = math::HALF_PI;                    // Lambert: albedo / pi * E = 0.5 facing the camera
        scene.lights.push_back(sun);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;

        const core::image image = render_and_read(*fixture, scene, target);
        REQUIRE(image.width() == TARGET_SIZE.x);
        REQUIRE(image.height() == TARGET_SIZE.y);
        const math::mat4 clipFromWorld = clip_from_world_of(view);
        const core::rgba8 whiteFront = pixel_at(image, clipFromWorld, whiteCentre + math::vec3(0.0f, 0.0f, 1.0f));
        const core::rgba8 redFront = pixel_at(image, clipFromWorld, redCentre + math::vec3(0.0f, 0.0f, 1.0f));
        const core::rgba8 between = pixel_at(image, clipFromWorld, math::vec3(0.0f));
        const core::rgba8 corner = image.pixel(2, 2);
        CAPTURE(static_cast<i32>(whiteFront.r));
        CAPTURE(static_cast<i32>(redFront.r));
        CAPTURE(static_cast<i32>(redFront.g));

        // The white sphere: Lambert plus the fallback ambient (0.5 + 0.25), grey.
        CHECK(linear_luminance(whiteFront) == doctest::Approx(0.75f).epsilon(0.25));
        CHECK(std::abs(static_cast<i32>(whiteFront.r) - static_cast<i32>(whiteFront.b)) <= 2);
        // The red sphere in its own place and colour.
        CHECK(redFront.r > 150);
        CHECK(static_cast<i32>(redFront.r) > 2 * static_cast<i32>(redFront.g));
        CHECK(std::abs(static_cast<i32>(redFront.g) - static_cast<i32>(redFront.b)) <= 2);
        // The gap between them and the corner show the black background.
        const std::array<std::pair<std::string_view, core::rgba8>, 2> backgrounds = {{
          {"between the spheres", between},
          {"corner", corner},
        }};
        for (const std::pair<std::string_view, core::rgba8> &sample : backgrounds) {
            CAPTURE(sample.first);
            CHECK(sample.second.r == 0);
            CHECK(sample.second.g == 0);
            CHECK(sample.second.b == 0);
            CHECK(sample.second.a == 255);
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep W5-VULKAN-MESHES [gpu] a cube's shadow darkens the floor under the sun's "
              "cascades and a spot's and a point light's atlas tiles on the software Vulkan adapter") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        const render_target_id target = make_target(*fixture, TARGET_SIZE);
        const mesh_asset floorMesh = floor_mesh();
        const mesh_asset cubeMesh = mesh_asset::unit_cube();
        const gpu_mesh_id floor = fixture->upload_mesh(test_asset_id(1), floorMesh);
        const gpu_mesh_id cube = fixture->upload_mesh(test_asset_id(2), cubeMesh);
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), white_rough());

        render_scene scene = {};
        render_view view = look_at_view(math::vec3(0.0f, 6.0f, 6.0f), math::vec3(0.0f), target, 0.8f);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        scene.meshes.push_back(instance_at(floor, material, math::vec3(0.0f), floorMesh.bounds()));
        scene.meshes.push_back(instance_at(cube, material, math::vec3(0.0f, 1.5f, 0.0f), cubeMesh.bounds()));
        scene.ssao.enabled = false;
        scene.shadows.distance = 50.0f;
        const math::mat4 clipFromWorld = clip_from_world_of(view);

        // The sun reads the cascades through gView.cascadeClipFromWorld, the spot and the point light their atlas
        // tiles through the matrices of the gShadowTiles structured buffer: both kinds of buffer matrix.
        light sun = {};
        sun.type = light_type::DIRECTIONAL;
        sun.direction = math::vec3(0.0f, -1.0f, 0.0f);
        sun.intensity = math::PI;
        light spot = {};
        spot.type = light_type::SPOT;
        spot.position = math::vec3(0.0f, 5.0f, 0.0f);
        spot.direction = math::vec3(0.0f, -1.0f, 0.0f);
        spot.range = 12.0f;
        spot.innerConeRadians = 0.8f;
        spot.outerConeRadians = 0.9f;
        spot.intensity = 25.0f * math::PI;   // about 1 on the floor straight below, 0.5 at (3, 0, 0), before the window
        light point = spot;
        point.type = light_type::POINT;
        for (light shadowing : {sun, spot, point}) {
            for (const shadow_filter filter : {shadow_filter::HARD, shadow_filter::PCF, shadow_filter::PCSS}) {
                CAPTURE(static_cast<int>(shadowing.type));
                CAPTURE(static_cast<int>(filter));
                shadowing.castsShadows = true;
                shadowing.filter = filter;
                scene.lights = {shadowing};
                const core::image image = render_and_read(*fixture, scene, target);
                const f32 under = linear_luminance(pixel_at(image, clipFromWorld, math::vec3(0.0f)));
                const f32 open = linear_luminance(pixel_at(image, clipFromWorld, math::vec3(3.0f, 0.0f, 0.0f)));
                CAPTURE(under);
                CAPTURE(open);
                CHECK(open > 0.4f);              // the light on a white floor plus the ambient
                CHECK(under < open * 0.6f);      // only the ambient remains in the shadow
                CHECK(under > 0.05f);            // and keeps it from being black
            }
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - #248 [gpu] Vulkan SSAO and bloom write storage images without format mismatches") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        const render_target_id target = make_target(*fixture, PLACED_VIEW_SIZE);
        render_scene scene = placement_scene(*fixture);
        scene.views.push_back(placement_view(0.0f, target));
        for (const u32 samples : {1u, 4u}) {
            CAPTURE(samples);
            fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = samples});
            const core::image image = render_and_read(*fixture, scene, target);
            CHECK(colour_count(image) > 200);
            const render_stats &stats = fixture->stats();
            CHECK(stats.executed("ssao_gtao"));
            CHECK(stats.executed("ssao_blur_h"));
            CHECK(stats.executed("ssao_blur_v"));
            CHECK(stats.executed("bloom_down_0"));
            CHECK(stats.executed("bloom_up_0"));
            CHECK(stats.executed("msaa_hdr_resolve") == (samples > 1));
        }
        CHECK_FALSE(logs.contains("StorageImage-FormatMismatch"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F047 [gpu] Vulkan a view at an odd pixel of a larger target shows what it "
              "shows alone") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        headless_renderer fixture = make_software_vulkan_renderer();
        note_missing_validation(logs);
        check_placed_view(fixture);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif
}
