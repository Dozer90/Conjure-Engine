#include "conjure/testing/doctest.h"

#include "conjure/testing/golden_image.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "golden_test_support.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/shader_library.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::golden_test;
using namespace conjure::testing;

namespace {

    // Midnight's viewport backdrop and accent at 100% scale.
    constexpr core::rgba8 SELECTION_BACKDROP = {0x26, 0x29, 0x2f, 0xff};
    constexpr core::rgba8 SELECTION_ACCENT = {0x4c, 0x8d, 0xff, 0xff};
    // Unsaved coverage measurements need a full red channel against the blue and teal geometry.
    constexpr core::rgba8 EDGE_PROBE = {0xff, 0, 0, 0xff};
    constexpr math::uvec2 SELECTION_SINGLE_SIZE = math::uvec2(640, 384);
    constexpr math::uvec2 SELECTION_GROUP_SIZE = math::uvec2(1280, 768);

    // The cutout and the sprite share a texture. Both have a hole of radius 48. The translucent rim
    // from 96 to 112 passes the default cutoff of 0.5, but only the sprite should show it here.
    [[nodiscard]] renderer::texture_asset selection_ring() {
        core::image pixels(256, 256);
        for (u32 y = 0; y < pixels.height(); ++y) {
            for (u32 x = 0; x < pixels.width(); ++x) {
                const f32 dx = static_cast<f32>(x) - 127.5f;
                const f32 dy = static_cast<f32>(y) - 127.5f;
                const f32 squared = dx * dx + dy * dy;
                if (squared >= 48.0f * 48.0f && squared < 112.0f * 112.0f) {
                    const u8 alpha = squared < 96.0f * 96.0f ? u8{255} : u8{160};
                    pixels.set_pixel(x, y, {69, 191, 177, alpha});
                }
            }
        }
        auto texture = renderer::texture_asset::from_image(pixels, renderer::texture_colour_space::SRGB, false);
        CONJURE_REQUIRE_OK(texture);
        texture->set_wrap(renderer::texture_wrap::CLAMP);
        texture->set_filter(renderer::sampler_filter::POINT);
        return std::move(texture).value();
    }

    [[nodiscard]] core::image selection_frame(renderer::renderer &instance, renderer::render_scene &scene) {
        ++scene.frameIndex;
        CONJURE_REQUIRE_OK(instance.render(scene));
        auto result = instance.read_back(scene.views.front().target);
        CONJURE_REQUIRE_OK(result);
        CHECK(instance.stats().viewsRendered == 1);
        CHECK(instance.stats().msaaSampleCount == scene.antiAliasing.msaaSampleCount);
        CHECK(instance.stats().fallbacksUsed == 0);
        CHECK(instance.stats().instancesCulled == 0);
        return std::move(result).value();
    }

    void check_selection_reference(std::string_view name, const core::image &picture) {
        golden_options options = {};
        options.backendName = std::string(golden_image::platform_backend_name());
        options.width = picture.width();
        options.height = picture.height();
        const golden_result verdict = golden_image::compare(name, picture, options);
        CHECK_MESSAGE(verdict.passed, verdict.message);
        MESSAGE(std::format("{} mismatching pixels = {}", name, verdict.mismatchPixelCount));
        const bool exact = verdict.passed && !verdict.referenceWritten && verdict.meanAbsoluteError == 0.0f;
        MESSAGE(std::format("{} exact RGBA match = {}", name, exact));
        if (environment().updateGoldens) {
            // Also leave a full-size preview that can be inspected without a JPEG XL viewer.
            const std::filesystem::path output = golden_image::output_directory(name, options);
            std::error_code error = {};
            std::filesystem::create_directories(output, error);
            REQUIRE(error.value() == 0);
            CONJURE_REQUIRE_OK(picture.save_png(output / "preview.png"));
        }
    }

    // A missing line between two objects can fit entirely inside the whole-picture error budget.
    // Measure the probe's added red on each side of a known boundary.
    void check_selection_edges(const core::image &plain, const core::image &selected) {
        REQUIRE(plain.width() == SELECTION_GROUP_SIZE.x);
        REQUIRE(plain.height() == SELECTION_GROUP_SIZE.y);
        REQUIRE(selected.width() == plain.width());
        REQUIRE(selected.height() == plain.height());
        const auto gain = [&](u32 x, u32 y) {
            int peak = 0;
            for (u32 column = x - 5; column <= x + 5; ++column) {
                peak = std::max(peak, selected.pixel(column, y).r - plain.pixel(column, y).r);
            }
            return peak;
        };
        const auto vertical_gain = [&](u32 x, u32 y) {
            int peak = 0;
            for (u32 row = y - 5; row <= y + 5; ++row) {
                peak = std::max(peak, selected.pixel(x, row).r - plain.pixel(x, row).r);
            }
            return peak;
        };
        CHECK(vertical_gain(1056, 80) > 80);    // Above and below the unselected bar across cube 4.
        CHECK(vertical_gain(1056, 304) > 80);
        CHECK(vertical_gain(704, 80) > 80);     // Top of each touching root.
        CHECK(vertical_gain(576, 144) > 80);
        CHECK(gain(640, 192) > 80);   // Two selected roots meet here.
        CHECK(gain(224, 576) == 0);   // The same geometry under a single selected parent.
        CHECK(gain(96, 576) > 80);
        const int exposed = gain(960, 128);
        const int hidden = gain(960, 192);
        CAPTURE(exposed);
        CAPTURE(hidden);
        CHECK(exposed > 80);
        CHECK(hidden > 15);
        CHECK(hidden + 25 < exposed);
        CHECK(gain(904, 192) == 0);   // The nearer bar was never selected.
        CHECK(gain(640 + 48, 576) > 80);
        CHECK(gain(640 + 96, 576) > 80);
        CHECK(gain(640 + 112, 576) == 0);
        CHECK(gain(1056 + 48, 576) > 80);
        CHECK(gain(1056 + 112, 576) > 80);
        CHECK(gain(1056 + 128, 576) == 0);   // No outline along the sprite quad.
    }

    // A missing accent edge could still gain red when the probe draws it. Compare Midnight directly
    // with the unselected picture along each of the same short runs, including both kinds of seam.
    void check_accent_edges(const core::image &plain, const core::image &accent) {
        REQUIRE(accent.width() == plain.width());
        REQUIRE(accent.height() == plain.height());
        const auto changed = [&](u32 x, u32 y, bool vertical = false) {
            for (u32 step = 0; step <= 10; ++step) {
                const u32 column = vertical ? x : x - 5 + step;
                const u32 row = vertical ? y - 5 + step : y;
                if (accent.pixel(column, row) != plain.pixel(column, row)) {
                    return true;
                }
            }
            return false;
        };
        CHECK(changed(1056, 80, true));
        CHECK(changed(1056, 304, true));
        CHECK(changed(704, 80, true));
        CHECK(changed(576, 144, true));
        CHECK(changed(640, 192));          // Two touching roots.
        CHECK_FALSE(changed(224, 576));    // One selected parent.
        CHECK(changed(96, 576));
        CHECK(changed(960, 128));
        CHECK(changed(960, 192));          // Behind the bar.
        CHECK_FALSE(changed(904, 192));
        CHECK(changed(640 + 48, 576));
        CHECK(changed(640 + 96, 576));
        CHECK_FALSE(changed(640 + 112, 576));
        CHECK(changed(1056 + 48, 576));
        CHECK(changed(1056 + 112, 576));
        CHECK_FALSE(changed(1056 + 128, 576));
    }

    // The probes use the same target as selection_single but no saved pictures. Black unlit geometry
    // over black makes the red channel a measure of the outline alone, even across an occluder.
    [[nodiscard]] renderer::render_scene selection_probe_scene(renderer::render_target_id target) {
        renderer::render_scene scene = {};
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        renderer::render_view &view = scene.views.emplace_back();
        view.target = target;
        view.flags = renderer::view_flags::NO_POST_PROCESS | renderer::view_flags::SKIP_SHADOWS;
        renderer::selection_outline selection = {.members = {{1, 1}}, .colour = EDGE_PROBE};
        view.outline = std::make_shared<const renderer::selection_outline>(std::move(selection));
        return scene;
    }

    void check_selection_contact(
      renderer::renderer &instance,
      renderer::render_target_id target,
      renderer::gpu_mesh_id cube,
      renderer::gpu_material_id black
    ) {
        renderer::render_scene scene = selection_probe_scene(target);
        renderer::render_view &view = scene.views.front();
        const auto box = [&](u32 entity, math::vec3 centre, math::vec3 size) {
            renderer::mesh_instance &item = scene.meshes.emplace_back();
            item.entityId = entity;
            item.mesh = cube;
            item.materials[0] = black;
            item.worldFromLocal = glm::scale(glm::translate(math::mat4(1.0f), centre), size);
            item.worldBounds = math::aabb::from_center_extents(centre, size * 0.5f);
        };
        const auto lower_edge = [](const core::image &picture) {
            u8 peak = 0;
            for (u32 row = picture.height() / 2; row < picture.height(); ++row) {
                peak = std::max(peak, picture.pixel(picture.width() / 2, row).r);
            }
            return static_cast<int>(peak);
        };

        // A low, off-axis eye puts the front contact at many different subpixel heights across the box.
        // The floor at y = 0 must leave every sample of the visible outline as bright as it was in isolation.
        view.cameraPosition = math::vec3(1.25f, 1.5f, 8.0f);
        view.viewFromWorld = glm::lookAt(
          view.cameraPosition,
          math::vec3(0.0f, 0.5f, 0.0f),
          math::vec3(0.0f, 1.0f, 0.0f)
        );
        for (const u32 samples : {1u, 4u}) {
            CAPTURE(samples);
            scene.antiAliasing.msaaSampleCount = samples;
            scene.meshes.clear();
            box(1, {0.0f, 0.5f, 0.0f}, {4.0f, 1.0f, 1.0f});
            const core::image alone = selection_frame(instance, scene);
            box(2, {0.0f, -0.5f, 0.0f}, {12.0f, 1.0f, 10.0f});
            const core::image standing = selection_frame(instance, scene);
            CHECK(standing == alone);

            // A wall in front of the contact must dim the same line without erasing it.
            box(3, {0.0f, 1.0f, 2.0f}, {6.0f, 2.0f, 0.25f});
            const core::image behind = selection_frame(instance, scene);
            const int visible = lower_edge(standing);
            const int hidden = lower_edge(behind);
            CAPTURE(visible);
            CAPTURE(hidden);
            CHECK(visible > 190);
            CHECK(hidden > 90);
            CHECK(hidden < 170);
        }

        // At a focal length of 935 px the top face spans rows 215.09 to 215.67. Its first mask
        // sample lies at 215.25, over a metre behind the wall. An uncapped slope lights it up.
        scene.meshes.clear();
        scene.antiAliasing.msaaSampleCount = 1;
        view.cameraPosition = math::vec3(0.0f);
        view.viewFromWorld = math::mat4(1.0f);
        view.cameraData.verticalFovRadians = 2.0f * std::atan(192.0f / 935.0f);
        box(1, {0.0f, -2.0f, -40.0f}, {6.0f, 2.0f, 1.0f});
        box(2, {0.0f, -2.0f, -39.25f}, {8.0f, 4.0f, 0.5f});
        const core::image shallow = selection_frame(instance, scene);
        const int rim = shallow.pixel(320, 215).r;
        CAPTURE(rim);
        CHECK(rim > 130);
        CHECK(rim < 170);

        // Orthographic, 50 px per metre, slope 0.6 px per metre of depth. The top spans rows
        // 242.07 to 242.67. At 242.25 the wall is 1.2 m nearer than the sample, more than 2% of
        // the viewing distance but far less than 2% of the remaining distance to the far plane.
        view.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
        view.cameraData.orthographicHeight = 7.68f;
        view.cameraPosition = math::vec3(0.0f, 0.4875f, 0.0f);
        view.viewFromWorld = glm::lookAt(
          view.cameraPosition,
          view.cameraPosition + math::vec3(0.0f, -0.012f, -1.0f),
          math::vec3(0.0f, 1.0f, 0.0f)
        );
        const int smallGap = selection_frame(instance, scene).pixel(320, 242).r;
        // Bring the wall another four metres towards the eye, beyond even the uncapped slope allowance.
        scene.meshes.pop_back();
        box(2, {0.0f, -2.0f, -35.25f}, {8.0f, 4.0f, 0.5f});
        const int largeGap = selection_frame(instance, scene).pixel(320, 242).r;
        CAPTURE(smallGap);
        CAPTURE(largeGap);
        CHECK(largeGap > 130);
        CHECK(largeGap < 170);
        CHECK(smallGap == largeGap);
    }

    void check_selection_sprites(renderer::renderer &instance, renderer::render_target_id target) {
        renderer::render_scene scene = selection_probe_scene(target);
        renderer::render_view &view = scene.views.front();
        view.cameraPosition = math::vec3(1.15f, 1.3f, 4.4f);
        view.viewFromWorld = glm::lookAt(view.cameraPosition, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        renderer::sprite &cover = scene.sprites.emplace_back();
        cover.entityId = 1;
        cover.layer = 2;
        cover.size = math::vec2(3.9f, 2.7f);
        cover.colour = math::vec4(0.0f, 1.0f, 0.0f, 1.0f);
        const core::image alone = selection_frame(instance, scene);
        CHECK(alone.pixel(320, 192).g == 255);
        u32 stroke = 0;
        for (u32 x = 0; x < alone.width(); ++x) {
            stroke += alone.pixel(x, 192).r > 100 ? 1u : 0u;
        }
        CHECK(stroke >= 2);

        // The later layer completely covers the lower one. Drawing both groups must add no seam,
        // even when the two interpolated depths disagree on a tilted plane or the lower layer is nearer.
        renderer::sprite &covered = scene.sprites.emplace_back();
        covered.entityId = 2;
        covered.layer = 1;
        covered.size = math::vec2(1.7f, 1.4f);
        covered.colour = math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        renderer::selection_outline both = {.members = {{1, 1}, {2, 2}}, .colour = EDGE_PROBE};
        view.outline = std::make_shared<const renderer::selection_outline>(std::move(both));
        for (const f32 z : {0.0f, 0.125f}) {
            CAPTURE(z);
            covered.worldFromLocal = glm::translate(math::mat4(1.0f), math::vec3(0.27f, -0.05f, z));
            const core::image layered = selection_frame(instance, scene);
            CHECK(layered == alone);
        }
    }

    void check_selection_back_face(
      renderer::renderer &instance,
      renderer::render_target_id target,
      renderer::gpu_mesh_id quad,
      renderer::gpu_material_id slate
    ) {
        renderer::render_scene scene = selection_probe_scene(target);
        renderer::render_view &view = scene.views.front();
        view.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
        view.cameraData.orthographicHeight = 3.0f;
        view.flags |= renderer::view_flags::KEEP_COVERAGE_ALPHA;
        renderer::mesh_instance &sheet = scene.meshes.emplace_back();
        sheet.mesh = quad;
        sheet.materials[0] = slate;
        sheet.entityId = 1;
        const math::vec3 centre = math::vec3(0.0f, 0.0f, -6.0f);
        sheet.worldFromLocal = glm::translate(math::mat4(1.0f), centre);
        sheet.worldBounds = math::aabb::from_center_extents(centre, math::vec3(1.0f, 1.0f, 0.0f));
        const core::image front = selection_frame(instance, scene);
        // A half turn about Y preserves the bounds. Only the mask may draw the back of this one-sided quad.
        sheet.worldFromLocal = glm::scale(sheet.worldFromLocal, math::vec3(-1.0f, 1.0f, -1.0f));
        const core::image back = selection_frame(instance, scene);
        CHECK(front.pixel(320, 192).a == 255);
        CHECK(back.pixel(320, 192).a == 0);
        CHECK(front.pixel(192, 192).r == 255);
        CHECK(back.pixel(192, 192) == front.pixel(192, 192));
    }
}

TEST_SUITE("golden/selection") {

    TEST_CASE("golden - selection outlines match their " CONJURE_GOLDEN_BACKEND " references") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        require_golden_run();
        log_capture logs = {};
        auto device = rhi::device::create({.backend = golden_backend(), .preferSoftwareAdapter = true});
        CONJURE_REQUIRE_OK(device);
        REQUIRE(device.value()->backend() == golden_backend());
        auto shaders = rhi::shader_library::open(*device.value(), shader_directory());
        CONJURE_REQUIRE_OK(shaders);
        const renderer::renderer_desc desc = {
            .device = device.value().get(),
            .shaders = shaders.value().get(),
            .cascadeResolution = 512,
            .atlasResolution = 1024,
            .enableImGui = false
        };
        auto created = renderer::renderer::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer::renderer &instance = *created.value();
        const auto target = instance.create_render_target({.size = SELECTION_SINGLE_SIZE});
        CONJURE_REQUIRE_OK(target);

        const renderer::mesh_asset cube = renderer::mesh_asset::unit_cube();
        const renderer::mesh_asset quad = renderer::mesh_asset::quad(1.0f);
        const renderer::gpu_mesh_id cubeId = instance.upload_mesh(core::uuid(277, 1), cube);
        const renderer::gpu_mesh_id quadId = instance.upload_mesh(core::uuid(277, 2), quad);
        const core::uuid ringId(277, 3);
        const renderer::gpu_texture_id ring = instance.upload_texture(ringId, selection_ring());
        renderer::material_asset blue = {};
        blue.desc().baseColourFactor = math::vec4(0.08f, 0.29f, 0.58f, 1.0f);
        blue.desc().metallicFactor = 0.0f;
        const renderer::gpu_material_id blueId = instance.upload_material(core::uuid(277, 4), blue);
        renderer::material_asset slate = {};
        slate.desc().unlit = true;
        slate.desc().baseColourFactor = math::vec4(0.075f, 0.09f, 0.12f, 1.0f);
        const renderer::gpu_material_id slateId = instance.upload_material(core::uuid(277, 5), slate);
        renderer::material_asset masked = {};
        masked.desc().unlit = true;
        masked.desc().alphaMode = renderer::alpha_mode::MASK;
        masked.desc().alphaCutoff = 0.75f;
        masked.desc().textures[static_cast<usize>(renderer::material_texture::BASE_COLOUR)] =
          assets::asset_ref<renderer::texture_asset>(ringId);
        const renderer::gpu_material_id maskedId = instance.upload_material(core::uuid(277, 6), masked);
        renderer::material_asset black = {};
        black.desc().unlit = true;
        black.desc().baseColourFactor = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        const renderer::gpu_material_id blackId = instance.upload_material(core::uuid(277, 7), black);
        REQUIRE(cubeId.is_valid());
        REQUIRE(quadId.is_valid());
        REQUIRE(ring.is_valid());
        REQUIRE(blueId.is_valid());
        REQUIRE(slateId.is_valid());
        REQUIRE(maskedId.is_valid());
        REQUIRE(blackId.is_valid());

        renderer::render_scene scene = {};
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        scene.lights.push_back({
            .type = renderer::light_type::DIRECTIONAL,
            .direction = glm::normalize(math::vec3(0.6f, -0.9f, -1.0f)),
            .intensity = 2.8f
        });
        renderer::render_view &view = scene.views.emplace_back();
        view.target = target.value();
        view.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
        view.cameraData.orthographicHeight = 3.0f;
        view.cameraData.farPlane = 20.0f;
        view.flags = renderer::view_flags::NO_POST_PROCESS | renderer::view_flags::SKIP_SHADOWS;
        view.background = SELECTION_BACKDROP;

        // Both views cover 128 pixels per metre. Put the first cube at a slant so its contour is
        // visibly different from its bounds, and keep the coverage alpha the Scene panel samples.
        const auto place = [](f32 x, f32 y, f32 z = -6.0f) {
            return glm::translate(math::mat4(1.0f), math::vec3(x, y, z));
        };
        const auto addCube = [&](u32 entity, const math::mat4 &transform, renderer::gpu_material_id material) {
            renderer::mesh_instance &item = scene.meshes.emplace_back();
            item.mesh = cubeId;
            item.materials[0] = material;
            item.worldFromLocal = transform;
            item.worldBounds = cube.bounds().transformed(transform);
            item.entityId = entity;
        };
        const math::mat4 tilt = glm::rotate(math::mat4(1.0f), 0.55f, math::vec3(1.0f, 0.0f, 0.0f));
        const math::mat4 turn = glm::rotate(tilt, -0.7f, math::vec3(0.0f, 1.0f, 0.0f));
        const math::mat4 pose = glm::scale(turn, math::vec3(1.3f));
        addCube(1, place(0.0f, 0.0f) * pose, blueId);
        view.flags |= renderer::view_flags::KEEP_COVERAGE_ALPHA;
        ++scene.frameIndex;
        CONJURE_REQUIRE_OK(instance.render(scene));   // Flush the uploads.
        const core::image plain = selection_frame(instance, scene);
        renderer::selection_outline selection = {.members = {{1, 1}}, .colour = SELECTION_ACCENT, .width = 2.0f};
        view.outline = std::make_shared<const renderer::selection_outline>(selection);
        const core::image single = selection_frame(instance, scene);
        REQUIRE(plain.width() == single.width());
        REQUIRE(plain.height() == single.height());
        REQUIRE(single.width() == SELECTION_SINGLE_SIZE.x);
        REQUIRE(single.height() == SELECTION_SINGLE_SIZE.y);
        CHECK(single.pixel(0, 0).a == 0);
        CHECK(single.pixel(320, 192).a == 255);
        u32 outerPixels = 0;
        for (u32 y = 0; y < single.height(); ++y) {
            for (u32 x = 0; x < single.width(); ++x) {
                if (plain.pixel(x, y).a == 0 && single.pixel(x, y).a > 64 && single.pixel(x, y).b > 128) {
                    ++outerPixels;
                }
            }
        }
        MESSAGE(std::format("selection_single outer pixels = {}", outerPixels));
        CHECK(outerPixels > 650);
        const core::image next = selection_frame(instance, scene);
        CHECK(next == single);

        // Top row: the same pose, touching instances and a partly hidden selection. Bottom row:
        // touching children of one parent, a masked mesh and a world sprite with the same texture.
        CONJURE_REQUIRE_OK(instance.resize_render_target(target.value(), SELECTION_GROUP_SIZE));
        view.cameraData.orthographicHeight = 6.0f;
        view.flags = renderer::view_flags::NO_POST_PROCESS | renderer::view_flags::SKIP_SHADOWS;
        view.outline.reset();
        scene.antiAliasing.msaaSampleCount = 4;
        scene.meshes.clear();
        addCube(1, place(-3.25f, 1.5f) * pose, blueId);
        const auto addPair = [&](u32 first, f32 x, f32 y) {
            addCube(first, glm::scale(place(x - 0.5f, y - 0.25f), math::vec3(1.0f, 1.25f, 1.0f)), blueId);
            addCube(first + 1, glm::scale(place(x + 0.5f, y), math::vec3(1.0f, 1.75f, 1.0f)), blueId);
        };
        addPair(2, 0.0f, 1.5f);
        addCube(4, glm::scale(place(3.25f, 1.5f), math::vec3(1.5f, 1.75f, 1.0f)), blueId);
        addCube(5, glm::scale(place(3.25f, 1.5f, -4.0f), math::vec3(2.375f, 0.75f, 0.25f)), slateId);
        addPair(6, -3.25f, -1.5f);
        renderer::mesh_instance &cutout = scene.meshes.emplace_back();
        cutout.mesh = quadId;
        cutout.materials[0] = maskedId;
        cutout.worldFromLocal = place(0.0f, -1.5f);
        cutout.worldBounds = quad.bounds().transformed(cutout.worldFromLocal);
        cutout.entityId = 8;
        renderer::sprite &sprite = scene.sprites.emplace_back();
        sprite.texture = ring;
        sprite.size = math::vec2(2.0f);
        sprite.worldFromLocal = place(3.25f, -1.5f);
        sprite.entityId = 9;

        const core::image withoutSelection = selection_frame(instance, scene);
        selection.members = {{1, 1}, {2, 2}, {3, 3}, {4, 4}, {6, 5}, {7, 5}, {8, 6}, {9, 7}};
        view.outline = std::make_shared<const renderer::selection_outline>(selection);
        const core::image group = selection_frame(instance, scene);
        CHECK(group != withoutSelection);
        selection.colour = EDGE_PROBE;
        view.outline = std::make_shared<const renderer::selection_outline>(selection);
        const core::image probe = selection_frame(instance, scene);
        check_selection_edges(withoutSelection, probe);
        check_accent_edges(withoutSelection, group);
        // Changing just the tint from Midnight to the probe must reveal the same boundaries.
        check_selection_edges(group, probe);
        CHECK(group != probe);
        // Two pixels span the seam at x=640. At 125% the next pixel on each side is partly covered,
        // at 200% it is fully covered. Rounding the width to a whole pixel loses the middle result.
        selection.width = 2.5f;
        view.outline = std::make_shared<const renderer::selection_outline>(selection);
        const core::image fractional = selection_frame(instance, scene);
        selection.width = 4.0f;
        view.outline = std::make_shared<const renderer::selection_outline>(selection);
        const core::image doubled = selection_frame(instance, scene);
        CHECK(probe.pixel(638, 192).r < fractional.pixel(638, 192).r);
        CHECK(fractional.pixel(638, 192).r < doubled.pixel(638, 192).r);
        view.outline.reset();
        const core::image cleared = selection_frame(instance, scene);
        CHECK(cleared == withoutSelection);

        // #445. The selected ring's instance alpha takes even its solid texels below the cutoff.
        // Its outline must disappear along with the surface. No saved picture uses this probe.
        cutout.colour = math::vec4(0.3f, 1.0f, 0.7f, 0.5f);
        const core::image tinted = selection_frame(instance, scene);
        REQUIRE(tinted != cleared);
        selection.members = {{8, 6}};
        view.outline = std::make_shared<const renderer::selection_outline>(selection);
        CHECK(selection_frame(instance, scene) == tinted);
        cutout.colour.a = 1.0f;
        const core::image outlined = selection_frame(instance, scene);
        view.outline.reset();
        CHECK(selection_frame(instance, scene) != outlined);

        CONJURE_REQUIRE_OK(instance.resize_render_target(target.value(), SELECTION_SINGLE_SIZE));
        check_selection_contact(instance, target.value(), cubeId, blackId);
        check_selection_sprites(instance, target.value());
        check_selection_back_face(instance, target.value(), quadId, slateId);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);

        check_selection_reference("selection_single", single);
    }
}
