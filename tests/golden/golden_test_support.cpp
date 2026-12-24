#include "golden_test_support.h"

#include "conjure/testing/doctest.h"
#include "conjure/testing/golden_image.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "gltf_test_builder.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/math/aabb.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/view.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/renderer.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/ui/ui_runtime.h"
#include "engine/subsystems/renderer_components.h"
#include "engine/subsystems/renderer_subsystem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::golden_test;
using namespace conjure::testing;

/*===========================================================================*/
/*===========================================================================*/
// Helpers

namespace {
    constexpr std::string_view META_EXTENSION = ".meta";

    // The sphere every sphere scene places: 1 m across, 64 segments around and 32 rings from pole to pole.
    constexpr f32 SPHERE_RADIUS = 0.5f;
    constexpr u32 SPHERE_SEGMENTS = 64;
    constexpr u32 SPHERE_RINGS = 32;
    constexpr f32 PLANE_HALF_SIZE = 20.0f;

    constexpr u32 SPRITE_SIZE = 32;
    constexpr u32 SPRITE_CHECKER_CELL = 4;
    constexpr u32 SPRITE_CIRCLE_RADIUS = 15;

    // The sky: a gradient from the zenith to the horizon over a constant dark ground, and a sun disc of radius 2.5
    // pixels (about 7 degrees) 22.5 degrees above the horizon and 28 degrees beside the seam, so the ibl_only camera
    // (looking at the seam, 60 x 91 degrees) sees it above its spheres.
    constexpr u32 SKY_WIDTH = 128;
    constexpr u32 SKY_HEIGHT = 64;
    constexpr f32 SUN_CENTRE_X = 10.0f;
    constexpr f32 SUN_CENTRE_Y = 24.0f;
    constexpr f32 SUN_RADIUS = 2.5f;
    const math::vec3 SKY_ZENITH = math::vec3(0.25f, 0.45f, 0.95f);
    const math::vec3 SKY_HORIZON = math::vec3(0.9f, 0.85f, 0.8f);
    const math::vec3 SKY_GROUND = math::vec3(0.12f, 0.1f, 0.08f);
    const math::vec3 SKY_SUN = math::vec3(40.0f, 36.0f, 30.0f);

    // Radiance .hdr run-length chunks hold at most 128 literal bytes.
    constexpr usize HDR_MAX_LITERAL_RUN = 128;

    // The shadow and ambient-occlusion scenes compare with the looser limits of 08_testing.md 6.2.
    constexpr u8 LOOSE_CHANNEL_TOLERANCE = 8;
    constexpr f32 LOOSE_MISMATCH_FRACTION = 0.02f;

    constexpr core::string_id STATISTICS_SYSTEM("golden.statistics_probe");
    constexpr core::string_id DEBUG_DRAW_SYSTEM("golden.debug_draw");
    constexpr core::string_id SHOW_HUD_SYSTEM("golden.show_hud");

    // framed_hud's project settings: a square picture in the 640 x 360 target, and the HUD below.
    constexpr std::string_view FRAMED_HUD_PROJECT = R"({"schema_version": 1, "name": "golden", "version": "0.1.0",
      "assets_root": "assets", "scripting": {"enabled": false}, "window": {"aspect_ratio": "1:1"},
      "ui": {"registry": "assets://ui/framed_hud.uiregistry.json"}})";

    constexpr std::string_view FRAMED_HUD_REGISTRY = R"({"format": "conjure.ui_registry", "version": 1,
      "instances": [{"name": "Hud", "asset": "assets://ui/framed_hud.ui.json", "create": "STARTUP"}]})";

    // Plain shapes, so no font is involved: a translucent strip much wider than the picture along its lower edge,
    // which the picture must cut off, and an opaque square in each upper corner.
    constexpr std::string_view FRAMED_HUD = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 5, "nextMemberId": 1, "contract": {"name": "FramedHud", "properties": [], "events": []},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [0, 0, 0, 0], "children": [
        {"id": 2, "type": "panel", "name": "Strip", "colour": [0.1, 0.5, 0.9, 0.5],
          "layout": {"pivot": [0.5, 1], "x": {"anchor": 0.5, "position": 0, "size": {"mode": "FIXED", "value": 6000}},
            "y": {"anchor": 1, "position": 0, "size": {"mode": "FIXED", "value": 160}}}},
        {"id": 3, "type": "panel", "name": "Left", "colour": [0.9, 0.2, 0.2, 1],
          "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 160}},
            "y": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 160}}}},
        {"id": 4, "type": "panel", "name": "Right", "colour": [0.2, 0.9, 0.3, 1],
          "layout": {"pivot": [1, 0], "x": {"anchor": 1, "position": 0, "size": {"mode": "FIXED", "value": 160}},
            "y": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 160}}}}]},
      "bindings": [], "routes": []})";

    /// <summary>
    /// What the statistics probe saw in the last frame of a render. The probe overwrites it every frame it runs
    /// (FRAME_END, after the extraction), so after render_offscreen it describes the frame that was read back.
    /// </summary>
    struct frame_statistics {
        // A failed registration in the warm-up application must survive a successful second registration.
        bool probeRegistrationFailed = false;
        bool drawRegistrationFailed = false;
        u32 frames = 0;                             // frames the probe ran in
        bool rendererFound = false;                 // the application had a renderer subsystem
        engine::render_extract_stats extract = {};
        u32 unresolvedAssets = 0;                   // named meshes, materials, sprite textures and environments
                                                    // not uploaded (unresolved_assets)
        u32 debugDrawFrames = 0;                    // frames the debug-draw system found the drawer and drew
        bool hudShown = false;                      // the HUD of framed_hud was found and shown
    };

    // Written by the systems the registerSystems hooks add, read by check_scene once the render has returned. The
    // systems run on the main thread (MAIN_THREAD), so nothing else touches them while a frame runs.
    frame_statistics sStatistics = {};

    /// <summary>
    /// One material of the golden project, written as materials/<name>.cmat.
    /// </summary>
    struct golden_material {
        std::string name = {};
        math::vec3 baseColour = math::vec3(1.0f);
        f32 metallic = 0.0f;
        f32 roughness = 1.0f;
        math::vec3 emissive = math::vec3(0.0f);
        f32 emissiveStrength = 1.0f;
    };

    /// <summary>
    /// Every material the scenes name. pbr_m<metallic>_r<roughness>: metallic 0, 0.5 and 1 (rows 0 to 2) and
    /// roughness 0.1 to 1 in four equal steps (columns 0 to 4); the dielectric row is red (0.8, 0.2, 0.2), the
    /// metal row gold (1.0, 0.766, 0.336) and the half-metallic row halfway between them.
    /// </summary>
    [[nodiscard]] std::vector<golden_material> golden_materials() {
        const std::array<math::vec3, 3> rowColours = {
          math::vec3(0.8f, 0.2f, 0.2f), math::vec3(0.9f, 0.483f, 0.268f), math::vec3(1.0f, 0.766f, 0.336f)
        };
        const std::array<f32, 3> rowMetallic = {0.0f, 0.5f, 1.0f};
        std::vector<golden_material> materials = {};
        for (u32 row = 0; row < 3; ++row) {
            for (u32 column = 0; column < 5; ++column) {
                golden_material sphere = {};
                sphere.name = std::format("pbr_m{}_r{}", row, column);
                sphere.baseColour = rowColours[row];
                sphere.metallic = rowMetallic[row];
                sphere.roughness = 0.1f + 0.225f * static_cast<f32>(column);
                materials.push_back(std::move(sphere));
            }
        }
        for (const u32 strength : {1u, 4u, 16u, 64u}) {
            golden_material glow = {};
            glow.name = std::format("emissive_{}", strength);
            glow.baseColour = math::vec3(0.05f);
            glow.roughness = 0.5f;
            glow.emissive = math::vec3(1.0f, 0.45f, 0.15f);
            glow.emissiveStrength = static_cast<f32>(strength);
            materials.push_back(std::move(glow));
        }
        golden_material ground = {};
        ground.name = "ground";
        ground.baseColour = math::vec3(0.5f);
        ground.roughness = 0.9f;
        materials.push_back(std::move(ground));
        golden_material darkGround = {};
        darkGround.name = "dark_ground";
        darkGround.baseColour = math::vec3(0.04f);
        darkGround.roughness = 0.9f;
        materials.push_back(std::move(darkGround));
        golden_material stone = {};
        stone.name = "stone";
        stone.baseColour = math::vec3(0.7f);
        stone.roughness = 0.7f;
        materials.push_back(std::move(stone));
        return materials;
    }

    [[nodiscard]] std::string material_json(const golden_material &source) {
        renderer::material_desc desc = {};
        desc.baseColourFactor = math::vec4(source.baseColour, 1.0f);
        desc.metallicFactor = source.metallic;
        desc.roughnessFactor = source.roughness;
        desc.emissiveFactor = source.emissive;
        desc.emissiveStrength = source.emissiveStrength;
        return renderer::material_asset(desc, source.name).to_json();
    }

    /// <summary>
    /// A .gltf holding one mesh and one node that carries it.
    /// </summary>
    [[nodiscard]] std::string single_mesh_gltf(testing::gltf_builder::mesh_input mesh) {
        testing::gltf_builder::gltf_test_builder builder = {};
        testing::gltf_builder::node_input node = {};
        node.name = mesh.name;
        node.mesh = builder.add_mesh(std::move(mesh));
        static_cast<void>(builder.add_node(node));
        return builder.build_embedded();
    }

    /// <summary>
    /// The UV sphere: (SPHERE_RINGS + 1) x (SPHERE_SEGMENTS + 1) vertices, the seam duplicated, counter-clockwise
    /// seen from outside, without the degenerate triangles at the poles.
    /// </summary>
    [[nodiscard]] std::string sphere_gltf() {
        testing::gltf_builder::mesh_input sphere = {};
        sphere.name = "sphere";
        for (u32 ring = 0; ring <= SPHERE_RINGS; ++ring) {
            const f32 polar = std::numbers::pi_v<f32> * static_cast<f32>(ring) / static_cast<f32>(SPHERE_RINGS);
            for (u32 segment = 0; segment <= SPHERE_SEGMENTS; ++segment) {
                const f32 azimuth =
                  2.0f * std::numbers::pi_v<f32> * static_cast<f32>(segment) / static_cast<f32>(SPHERE_SEGMENTS);
                const math::vec3 normal(
                  std::sin(polar) * std::cos(azimuth),
                  std::cos(polar),
                  std::sin(polar) * std::sin(azimuth)
                );
                sphere.positions.push_back(normal * SPHERE_RADIUS);
                sphere.normals.push_back(normal);
                sphere.uv0.push_back(math::vec2(
                  static_cast<f32>(segment) / static_cast<f32>(SPHERE_SEGMENTS),
                  static_cast<f32>(ring) / static_cast<f32>(SPHERE_RINGS)
                ));
            }
        }
        const u32 rowLength = SPHERE_SEGMENTS + 1;
        for (u32 ring = 0; ring < SPHERE_RINGS; ++ring) {
            for (u32 segment = 0; segment < SPHERE_SEGMENTS; ++segment) {
                const u32 upperLeft = ring * rowLength + segment;
                const u32 lowerLeft = upperLeft + rowLength;
                const u32 lowerRight = lowerLeft + 1;
                const u32 upperRight = upperLeft + 1;
                if (ring + 1 < SPHERE_RINGS) {
                    sphere.indices.insert(sphere.indices.end(), {upperLeft, lowerRight, lowerLeft});
                }
                if (ring > 0) {
                    sphere.indices.insert(sphere.indices.end(), {upperLeft, upperRight, lowerRight});
                }
            }
        }
        return single_mesh_gltf(std::move(sphere));
    }

    /// <summary>
    /// The ground: two triangles in the XZ plane facing +Y, the uvs covering the texture once.
    /// </summary>
    [[nodiscard]] std::string plane_gltf() {
        testing::gltf_builder::mesh_input plane = {};
        plane.name = "plane";
        plane.positions = {
          math::vec3(-PLANE_HALF_SIZE, 0.0f, PLANE_HALF_SIZE),
          math::vec3(PLANE_HALF_SIZE, 0.0f, PLANE_HALF_SIZE),
          math::vec3(PLANE_HALF_SIZE, 0.0f, -PLANE_HALF_SIZE),
          math::vec3(-PLANE_HALF_SIZE, 0.0f, -PLANE_HALF_SIZE),
        };
        plane.normals.assign(4, math::vec3(0.0f, 1.0f, 0.0f));
        plane.uv0 = {math::vec2(0.0f, 1.0f), math::vec2(1.0f, 1.0f), math::vec2(1.0f, 0.0f), math::vec2(0.0f, 0.0f)};
        plane.indices = {0, 1, 2, 0, 2, 3};
        return single_mesh_gltf(std::move(plane));
    }

    /// <summary>
    /// The sprite texture: a checker of SPRITE_CHECKER_CELL-pixel cells, white and grey, inside an opaque circle of
    /// radius SPRITE_CIRCLE_RADIUS about the centre, fully transparent outside it. Integer arithmetic only.
    /// </summary>
    [[nodiscard]] core::image sprite_image() {
        core::image sprite(SPRITE_SIZE, SPRITE_SIZE);
        const u32 diameter = 2 * SPRITE_CIRCLE_RADIUS;
        for (u32 y = 0; y < SPRITE_SIZE; ++y) {
            for (u32 x = 0; x < SPRITE_SIZE; ++x) {
                // Doubled coordinates of the pixel centre relative to the image centre.
                const i32 offsetX = static_cast<i32>(2 * x + 1) - static_cast<i32>(SPRITE_SIZE);
                const i32 offsetY = static_cast<i32>(2 * y + 1) - static_cast<i32>(SPRITE_SIZE);
                const bool inside = offsetX * offsetX + offsetY * offsetY <= static_cast<i32>(diameter * diameter);
                const bool light = ((x / SPRITE_CHECKER_CELL) + (y / SPRITE_CHECKER_CELL)) % 2 == 0;
                const u8 grey = light ? u8{255} : u8{150};
                sprite.set_pixel(x, y, core::rgba8{grey, grey, grey, inside ? u8{255} : u8{0}});
            }
        }
        return sprite;
    }

    /// <summary>
    /// The radiance of one sky texel; row 0 is the zenith, the middle of the image the horizon.
    /// </summary>
    [[nodiscard]] math::vec3 sky_radiance(u32 x, u32 y) {
        const f32 centreX = static_cast<f32>(x) + 0.5f;
        const f32 centreY = static_cast<f32>(y) + 0.5f;
        const f32 sunX = centreX - SUN_CENTRE_X;
        const f32 sunY = centreY - SUN_CENTRE_Y;
        if (sunX * sunX + sunY * sunY <= SUN_RADIUS * SUN_RADIUS) {
            return SKY_SUN;
        }
        const f32 down = centreY / static_cast<f32>(SKY_HEIGHT);
        if (down >= 0.5f) {
            return SKY_GROUND;
        }
        return SKY_ZENITH + (SKY_HORIZON - SKY_ZENITH) * (down * 2.0f);
    }

    /// <summary>
    /// The shared-exponent RGBE bytes of a non-negative radiance (Radiance's float2rgbe).
    /// </summary>
    [[nodiscard]] std::array<u8, 4> rgbe(const math::vec3 &radiance) {
        const f32 largest = std::max(radiance.x, std::max(radiance.y, radiance.z));
        if (largest < 1.0e-32f) {
            return {0, 0, 0, 0};
        }
        int exponent = 0;
        static_cast<void>(std::frexp(largest, &exponent));
        const f32 scale = 256.0f / std::ldexp(1.0f, exponent);
        return {
          static_cast<u8>(radiance.x * scale),
          static_cast<u8>(radiance.y * scale),
          static_cast<u8>(radiance.z * scale),
          static_cast<u8>(exponent + 128)
        };
    }

    void append_text(std::vector<std::byte> &out, std::string_view text) {
        for (const char character : text) {
            out.push_back(static_cast<std::byte>(character));
        }
    }

    /// <summary>
    /// The sky as a Radiance .hdr with new-style run-length scanlines (2, 2, width) whose channels are written as
    /// literal chunks only, which every reader accepts at this width.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> sky_hdr() {
        std::vector<std::byte> bytes = {};
        append_text(bytes, std::format("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {} +X {}\n", SKY_HEIGHT, SKY_WIDTH));
        std::array<std::vector<u8>, 4> channels = {};
        for (u32 y = 0; y < SKY_HEIGHT; ++y) {
            for (std::vector<u8> &channel : channels) {
                channel.clear();
            }
            for (u32 x = 0; x < SKY_WIDTH; ++x) {
                const std::array<u8, 4> texel = rgbe(sky_radiance(x, y));
                for (usize component = 0; component < channels.size(); ++component) {
                    channels[component].push_back(texel[component]);
                }
            }
            bytes.push_back(std::byte{2});
            bytes.push_back(std::byte{2});
            bytes.push_back(static_cast<std::byte>(SKY_WIDTH >> 8));
            bytes.push_back(static_cast<std::byte>(SKY_WIDTH & 0xFFu));
            for (const std::vector<u8> &channel : channels) {
                for (usize start = 0; start < channel.size(); start += HDR_MAX_LITERAL_RUN) {
                    const usize count = std::min(HDR_MAX_LITERAL_RUN, channel.size() - start);
                    bytes.push_back(static_cast<std::byte>(count));
                    for (usize index = start; index < start + count; ++index) {
                        bytes.push_back(static_cast<std::byte>(channel[index]));
                    }
                }
            }
        }
        return bytes;
    }

    void write_file(const std::filesystem::path &path, std::span<const std::byte> bytes) {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        REQUIRE_MESSAGE(stream.is_open(), "cannot create " << path.string());
        stream.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        REQUIRE_MESSAGE(!stream.fail(), "cannot write " << path.string());
    }

    void write_text(const std::filesystem::path &path, std::string_view text) {
        const std::byte *begin = reinterpret_cast<const std::byte *>(text.data());
        write_file(path, std::span<const std::byte>(begin, text.size()));
    }

    /// <summary>
    /// The SOFTWARE_GPU_ADAPTER probe of conjure_golden_tests: the software adapter of the platform's golden
    /// backend (golden_image::platform_backend_name(): D3D12's WARP on Windows, the CPU Vulkan driver the loader
    /// picks elsewhere), tried once per process. False where that backend is not compiled; the nightly golden jobs
    /// allow no skip, so a missing adapter fails them.
    /// </summary>
    bool software_gpu_available() noexcept {
        static const bool available = []() noexcept {
            const rhi::graphics_backend backend = golden_backend();
            if (!rhi::is_backend_compiled(backend)) {
                return false;
            }
            rhi::device_desc desc = {};
            desc.backend = backend;
            desc.preferSoftwareAdapter = true;
            const bool consoleWasEnabled = core::log::console_enabled();
            core::log::set_console_enabled(false);
            const core::result<std::unique_ptr<rhi::device>> probe = rhi::device::create(desc);
            core::log::set_console_enabled(consoleWasEnabled);
            return probe.has_value();
        }();
        return available;
    }

    struct probe_installer {
        probe_installer() {
            set_precondition_probe(precondition::SOFTWARE_GPU_ADAPTER, &software_gpu_available);
        }
    };

    const probe_installer sProbeInstaller = {};

    /// <summary>
    /// unresolved_assets over the views 'source' hands out: a system's context (the statistics probe) or the world
    /// itself (the editor cases, between frames).
    /// </summary>
    template <typename ViewSource>
    [[nodiscard]] u32 count_unresolved(ViewSource &source, const renderer::renderer &instance) {
        u32 unresolved = 0;
        source.template view<const renderer::mesh_renderer_component>().for_each(
          [&](ecs::entity, const renderer::mesh_renderer_component &meshRenderer) {
              const assets::asset_id &meshId = meshRenderer.mesh.id();
              if (!meshId.is_null() && !instance.find_mesh(meshId).is_valid()) {
                  ++unresolved;
              }
              for (const auto &material : meshRenderer.materials) {
                  if (!material.id().is_null() && !instance.find_material(material.id()).is_valid()) {
                      ++unresolved;
                  }
              }
          }
        );
        source.template view<const renderer::sprite_component>().for_each(
          [&](ecs::entity, const renderer::sprite_component &sprite) {
              if (!sprite.texture.id().is_null() && !instance.find_texture(sprite.texture.id()).is_valid()) {
                  ++unresolved;
              }
          }
        );
        source.template view<const renderer::environment_component>().for_each(
          [&](ecs::entity, const renderer::environment_component &environment) {
              const assets::asset_id &id = environment.environment.id();
              if (!id.is_null() && !instance.find_environment(id).is_valid()) {
                  ++unresolved;
              }
          }
        );
        return unresolved;
    }

    /// <summary>
    /// The registerSystems hook of every golden scene: a MAIN_THREAD FRAME_END system that records the renderer
    /// subsystem's extraction counters of the frame and the assets it could not resolve into sStatistics.
    /// </summary>
    void register_statistics_probe(ecs::scheduler &scheduler, engine::engine_context &context) {
        engine::engine_context *engineContext = &context;
        ecs::system_desc probe = ecs::make_system<
          const renderer::mesh_renderer_component,
          const renderer::sprite_component,
          const renderer::environment_component>(
          STATISTICS_SYSTEM,
          ecs::system_phase::FRAME_END,
          [engineContext](ecs::system_context &systemContext) {
              ++sStatistics.frames;
              const engine::renderer_subsystem *subsystem =
                engine::renderer_subsystem::find(engineContext->app->subsystems());
              sStatistics.rendererFound = subsystem != nullptr;
              if (subsystem != nullptr) {
                  sStatistics.extract = subsystem->stats();
              }
              if (engineContext->renderer != nullptr) {
                  sStatistics.unresolvedAssets = count_unresolved(systemContext, *engineContext->renderer);
              }
          }
        );
        probe.flags = ecs::system_flags::MAIN_THREAD;
        if (!scheduler.add_system(std::move(probe)).has_value()) {
            sStatistics.probeRegistrationFailed = true;
        }
    }

    /// <summary>
    /// The registerSystems hook of debug_draw: the statistics probe and a MAIN_THREAD UPDATE system that draws a
    /// line, a box, a sphere and a line of text through the engine's debug drawer every frame (immediate shapes,
    /// drawn by that frame's extraction). The text is drawn on top (OVERLAY), the shapes depth-tested; nothing lies in
    /// the ground plane, where a depth-tested line would fight with it.
    /// </summary>
    void register_debug_draw_systems(ecs::scheduler &scheduler, engine::engine_context &context) {
        register_statistics_probe(scheduler, context);
        engine::engine_context *engineContext = &context;
        ecs::system_desc draw = {};
        draw.name = DEBUG_DRAW_SYSTEM;
        draw.phase = ecs::system_phase::UPDATE;
        draw.flags = ecs::system_flags::MAIN_THREAD;
        draw.run = [engineContext](ecs::system_context &) {
            renderer::debug_draw *drawer = engineContext->debugDraw;
            if (drawer == nullptr) {
                return;
            }
            const math::vec4 red(1.0f, 0.2f, 0.2f, 1.0f);
            const math::vec4 yellow(1.0f, 0.9f, 0.2f, 1.0f);
            drawer->line(math::vec3(-3.0f, 0.1f, 1.5f), math::vec3(3.0f, 0.1f, 1.5f), red);
            drawer->line(math::vec3(0.0f, 0.1f, -2.0f), math::vec3(0.0f, 2.5f, -2.0f), yellow);
            drawer->box(
              math::aabb{math::vec3(-2.5f, 0.1f, -1.0f), math::vec3(-1.3f, 1.3f, 0.2f)},
              math::vec4(0.2f, 0.9f, 0.3f, 1.0f)
            );
            drawer->sphere(math::vec3(2.0f, 0.9f, -0.5f), 0.8f, math::vec4(0.3f, 0.5f, 1.0f, 1.0f));
            drawer->text(math::vec3(0.0f, 2.2f, 0.0f), "Conjure golden", math::vec4(1.0f, 1.0f, 1.0f, 1.0f));
            ++sStatistics.debugDrawFrames;
        };
        if (!scheduler.add_system(std::move(draw)).has_value()) {
            sStatistics.drawRegistrationFailed = true;
        }
    }

    /// <summary>
    /// The registerSystems hook of framed_hud: the statistics probe and a MAIN_THREAD UPDATE system that shows the HUD
    /// in the first frame.
    /// </summary>
    void register_hud_systems(ecs::scheduler &scheduler, engine::engine_context &context) {
        register_statistics_probe(scheduler, context);
        engine::engine_context *engineContext = &context;
        ecs::system_desc show = {};
        show.name = SHOW_HUD_SYSTEM;
        show.phase = ecs::system_phase::UPDATE;
        show.flags = ecs::system_flags::MAIN_THREAD;
        show.run = [engineContext](ecs::system_context &) {
            ui::ui_runtime *runtime = engineContext->ui;
            if (sStatistics.hudShown || runtime == nullptr) {
                return;
            }
            const ui::instance_handle hud = runtime->find_registered(ui::GAME_CONTEXT, "Hud");
            sStatistics.hudShown = hud.is_valid() && runtime->show_screen(hud).has_value();
        };
        if (!scheduler.add_system(std::move(show)).has_value()) {
            sStatistics.drawRegistrationFailed = true;
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Public helpers

rhi::graphics_backend conjure::golden_test::golden_backend() noexcept {
    if (golden_image::platform_backend_name() == "d3d12") {
        return rhi::graphics_backend::D3D12;
    }
    return rhi::graphics_backend::VULKAN;
}

std::filesystem::path conjure::golden_test::shader_directory() {
    return std::filesystem::path(CONJURE_TEST_SHADER_DIR);
}

void conjure::golden_test::require_golden_run() {
    REQUIRE(golden_image::platform_backend_name() == std::string_view(CONJURE_GOLDEN_BACKEND));
    REQUIRE_MESSAGE(
      environment().goldenEnabled,
      "golden images are disabled in this build (configure with CONJURE_TEST_GOLDEN_IMAGES=ON)"
    );
    std::error_code failure = {};
    REQUIRE_MESSAGE(
      std::filesystem::is_regular_file(shader_directory() / "index.json", failure),
      "conjure_shaders wrote no index.json into " << shader_directory().string()
    );
}

u32 conjure::golden_test::unresolved_assets(ecs::world &world, const renderer::renderer &instance) {
    return count_unresolved(world, instance);
}

std::filesystem::path conjure::golden_test::stage_project(const std::filesystem::path &destination) {
    const std::filesystem::path source(CONJURE_GOLDEN_PROJECT_DIR);
    std::error_code failure = {};
    std::filesystem::copy(source, destination, std::filesystem::copy_options::recursive, failure);
    REQUIRE_MESSAGE(!failure, "copying " << source.string() << " failed: " << failure.message());

    // Every payload beside its committed .meta file.
    const std::filesystem::path assets = destination / "assets";
    std::vector<std::filesystem::path> written = {};
    const auto stage = [&](std::string_view relativePath) {
        const std::filesystem::path target = assets / std::filesystem::path(relativePath);
        written.push_back(target);
        return target;
    };
    write_text(stage("meshes/sphere.gltf"), sphere_gltf());
    write_text(stage("meshes/cube.gltf"), single_mesh_gltf(testing::gltf_builder::gltf_test_builder::cube()));
    write_text(stage("meshes/plane.gltf"), plane_gltf());
    write_text(stage("meshes/quad.gltf"), single_mesh_gltf(testing::gltf_builder::gltf_test_builder::quad()));
    const std::vector<std::byte> sky = sky_hdr();
    write_file(stage("environments/sky.hdr"), sky);
    CONJURE_REQUIRE_OK(sprite_image().save_png(stage("textures/sprite.png")));
    for (const golden_material &material : golden_materials()) {
        write_text(stage(std::format("materials/{}.cmat", material.name)), material_json(material));
    }

    // The committed .meta files and the generated payloads pair up one to one.
    for (const std::filesystem::path &payload : written) {
        CAPTURE(payload.string());
        std::filesystem::path meta = payload;
        meta += META_EXTENSION;
        CHECK_MESSAGE(std::filesystem::is_regular_file(meta, failure), "a generated payload has no committed .meta");
    }
    for (const std::filesystem::path &meta : committed_metas(destination)) {
        std::filesystem::path payload = meta;
        payload.replace_extension();
        CAPTURE(payload.string());
        CHECK_MESSAGE(std::filesystem::is_regular_file(payload, failure), "a committed .meta has no payload");
    }
    return destination;
}

std::vector<std::filesystem::path> conjure::golden_test::committed_metas(
  const std::filesystem::path &projectDirectory
) {
    const std::filesystem::path assets = projectDirectory / "assets";
    std::vector<std::filesystem::path> metas = {};
    std::error_code listing = {};
    std::filesystem::recursive_directory_iterator entry(assets, listing);
    for (; !listing && entry != std::filesystem::recursive_directory_iterator(); entry.increment(listing)) {
        std::error_code status = {};
        const bool regular = entry->is_regular_file(status);
        REQUIRE_MESSAGE(!status, "reading " << entry->path().string() << " failed: " << status.message());
        if (regular && entry->path().extension() == META_EXTENSION) {
            metas.push_back(entry->path());
        }
    }
    REQUIRE_MESSAGE(!listing, "listing " << assets.string() << " failed: " << listing.message());
    std::sort(metas.begin(), metas.end());
    return metas;
}

std::string conjure::golden_test::scene_uuid(
  const std::filesystem::path &projectDirectory,
  std::string_view sceneName
) {
    const std::filesystem::path meta =
      projectDirectory / "assets" / "scenes" / std::format("{}.scene.json{}", sceneName, META_EXTENSION);
    const core::result<core::json::document> document = core::json::document::parse_file(meta);
    CONJURE_REQUIRE_OK(document);
    const std::optional<core::uuid> id = core::uuid::parse(document->root()["uuid"].as_string());
    REQUIRE_MESSAGE(id.has_value(), meta.string() << " holds no valid \"uuid\"");
    REQUIRE_FALSE(id->is_null());
    return id->to_string();
}

void conjure::golden_test::check_scene(std::string_view sceneName, const scene_expectation &expected) {
    CAPTURE(sceneName);
    require_golden_run();

    temp_directory scratch("golden");
    const std::filesystem::path project = stage_project(scratch.path());
    const std::string sceneId = scene_uuid(project, expected.scene.empty() ? sceneName : expected.scene);
    if (expected.framedHud) {
        const std::filesystem::path hud = project / "assets" / "ui";
        std::error_code failure = {};
        std::filesystem::create_directories(hud, failure);
        REQUIRE_MESSAGE(!failure, "creating " << hud.string() << " failed: " << failure.message());
        write_text(project / "project.json", FRAMED_HUD_PROJECT);
        write_text(hud / "framed_hud.uiregistry.json", FRAMED_HUD_REGISTRY);
        write_text(hud / "framed_hud.ui.json", FRAMED_HUD);
    }

    golden_options options = {};
    options.backendName = std::string(golden_image::platform_backend_name());
    options.projectDirectory = project;
    options.aoDebugView = expected.aoDebugView;
    options.registerSystems = expected.debugDraw ? &register_debug_draw_systems : &register_statistics_probe;
    if (expected.framedHud) {
        options.registerSystems = &register_hud_systems;
    }
    if (expected.looseTolerance) {
        options.channelTolerance = LOOSE_CHANNEL_TOLERANCE;
        options.maxMismatchFraction = LOOSE_MISMATCH_FRACTION;
    }

    sStatistics = {};
    const core::result<core::image> actual = golden_image::render_offscreen(sceneId, options);
    REQUIRE_FALSE(sStatistics.probeRegistrationFailed);
    REQUIRE_FALSE(sStatistics.drawRegistrationFailed);
    CONJURE_REQUIRE_OK(actual);

    // The frame that was read back drew what the scene holds, with every asset it names on the GPU.
    const frame_statistics seen = sStatistics;
    CHECK(seen.frames == options.settleFrames);
    REQUIRE(seen.rendererFound);
    CHECK(seen.extract.views == 1);
    CHECK(seen.extract.meshes == expected.meshes);
    CHECK(seen.extract.meshesSkipped == 0);
    CHECK(seen.extract.lights == expected.lights);
    CHECK(seen.extract.sprites == expected.sprites);
    CHECK(seen.extract.environmentSeen == expected.environment);
    CHECK(seen.unresolvedAssets == 0);
    CHECK(seen.debugDrawFrames == (expected.debugDraw ? options.settleFrames : 0u));
    CHECK(seen.hudShown == expected.framedHud);

    const golden_result verdict = golden_image::compare(sceneName, actual.value(), options);
    CHECK_MESSAGE(verdict.passed, verdict.message);
}
