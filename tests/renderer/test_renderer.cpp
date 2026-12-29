#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "renderer_test_support.h"

#include "renderer/display_encoding.h"

#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/imgui_renderer.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/rhi_error.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/swapchain.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// renderer.h (docs/design/02_renderer.md 1, 3, 5, 6): creation, the upload / find / release
// contract of the GPU mirrors, the extraction pair, read-back, statistics, the anti-aliasing state and asset
// registration.
// The frame itself is covered by test_renderer_null_frame.cpp and the failure paths by
// test_renderer_failures.cpp.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::renderer_support;

TEST_SUITE("renderer/renderer") {

    TEST_CASE("renderer - create builds every pipeline up front and reports the description") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        CHECK(&fixture->device() == fixture.device.get());
        CHECK(fixture->desc().device == fixture.device.get());
        CHECK(fixture->desc().shaders == fixture.shaders.get());
        CHECK(fixture->desc().swapchain == nullptr);
        CHECK(fixture->desc().cascadeResolution == 512);
        CHECK(fixture->desc().atlasResolution == 1024);
        CHECK_FALSE(fixture->is_lost());
        CHECK(fixture->frame_count() == 0);
        CHECK(fixture->pending_upload_count() == 0);
        CHECK(fixture->imgui() == nullptr);
        CHECK(logs.contains(core::log_level::INFO, "renderer created"));
        CHECK(logs.contains("headless"));
        const std::optional<rhi::null_device_stats> stats = fixture.device->null_stats();
        REQUIRE(stats.has_value());
        // Every graphics variant, the mesh ones twice, and every compute variant (the four anti-aliasing variants
        // included); no blit yet (headless).
        CHECK(stats->graphicsPipelinesCreated >= 23);
        CHECK(stats->computePipelinesCreated == 10);
        CHECK(stats->bindingLayoutsCreated >= 11);
        CHECK(stats->commandListsSubmitted >= 1);   // the BRDF LUT bake
        CHECK(stats->draws >= 1);
    }

    TEST_CASE("renderer - the loaded shader count stays bounded to the permutations the pipelines need") {
        headless_renderer fixture = make_headless_renderer();
        CHECK(fixture.shaders->entry_count() >= 30);
        CHECK(fixture.shaders->loaded_blob_count() >= 28);
        CHECK(fixture.shaders->loaded_blob_count() <= fixture.shaders->entry_count());
    }

    TEST_CASE(
      "renderer - uploads are queued from the caller, resolve to the fallback until the next frame and are findable"
    ) {
        headless_renderer fixture = make_headless_renderer();
        const assets::asset_id meshAsset = test_asset_id(1);
        const assets::asset_id textureAsset = test_asset_id(2);
        const assets::asset_id materialAsset = test_asset_id(3);
        const assets::asset_id environmentAsset = test_asset_id(4);
        CHECK_FALSE(fixture->find_mesh(meshAsset).is_valid());

        const gpu_mesh_id mesh = fixture->upload_mesh(meshAsset, mesh_asset::unit_cube());
        const gpu_texture_id texture = fixture->upload_texture(
          textureAsset,
          texture_asset::checker(core::rgba8{}, core::rgba8{255, 255, 255, 255}, 4, 2)
        );
        material_asset materialValue = {};
        materialValue.desc().textures[0] = assets::asset_ref<texture_asset>(textureAsset);
        const gpu_material_id material = fixture->upload_material(materialAsset, materialValue);
        const gpu_environment_id environment = fixture->upload_environment(
          environmentAsset,
          environment_asset::uniform(math::vec3(0.5f), 4)
        );
        CHECK(mesh.is_valid());
        CHECK(texture.is_valid());
        CHECK(material.is_valid());
        CHECK(environment.is_valid());
        CHECK(fixture->pending_upload_count() == 4);
        CHECK(fixture->find_mesh(meshAsset) == mesh);
        CHECK(fixture->find_texture(textureAsset) == texture);
        // Known, but nothing to draw until its upload has run.
        CHECK_FALSE(fixture->is_texture_ready(texture));
        CHECK_FALSE(fixture->is_texture_ready(gpu_texture_id()));
        CHECK(fixture->find_material(materialAsset) == material);
        CHECK(fixture->find_environment(environmentAsset) == environment);
        CHECK_FALSE(fixture->find_mesh(test_asset_id(99)).is_valid());

        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        CHECK(fixture->pending_upload_count() == 0);
        CHECK(fixture->stats().uploadsCompleted == 4);
        CHECK(fixture->is_texture_ready(texture));
        CHECK(fixture->stats().uploadsPending == 0);
        CHECK(fixture->stats().uploadBytes > 0);
        CHECK(fixture->frame_count() == 1);

        // Uploading again under the same asset id keeps the id.
        const gpu_mesh_id again = fixture->upload_mesh(meshAsset, mesh_asset::quad());
        CHECK(again == mesh);
        CHECK(fixture->pending_upload_count() == 1);
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        CHECK(fixture->stats().uploadsCompleted == 1);
        // A null asset id is accepted (anonymous upload) and not findable.
        const gpu_mesh_id anonymous = fixture->upload_mesh(assets::asset_id(), mesh_asset::quad());
        CHECK(anonymous.is_valid());
        CHECK(anonymous != mesh);
        CHECK_FALSE(fixture->find_mesh(assets::asset_id()).is_valid());
    }

    TEST_CASE("renderer - #445 a replacement waits for its mesh and all referenced textures to be drawable") {
        headless_renderer fixture = make_headless_renderer();
        const assets::asset_id mesh = test_asset_id(1);
        const assets::asset_id material = test_asset_id(2);
        const assets::asset_id texture = test_asset_id(3);
        material_asset surface = {};
        surface.desc().textures.back() = assets::asset_ref<texture_asset>(texture);
        const auto meshId = fixture->upload_mesh(mesh, mesh_asset::unit_cube());
        const auto materialId = fixture->upload_material(material, surface);
        REQUIRE(meshId.is_valid());
        REQUIRE(materialId.is_valid());
        CHECK(fixture->mesh_upload(mesh) == upload_state::PENDING);
        CHECK(fixture->material_upload(material) == upload_state::PENDING);
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        CHECK(fixture->mesh_upload(mesh) == upload_state::READY);
        CHECK(fixture->material_upload(material) == upload_state::PENDING);
        const auto textureId = fixture->upload_texture(
          texture,
          texture_asset::checker(core::rgba8{}, core::rgba8{255, 255, 255, 255}, 4, 2)
        );
        CHECK(fixture->material_upload(material) == upload_state::PENDING);
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        CHECK(fixture->material_upload(material) == upload_state::READY);
        // An existing GPU id may still draw the old contents during a reload.
        CHECK(fixture->upload_mesh(mesh, mesh_asset::quad()) == meshId);
        CHECK(fixture->upload_material(material, surface) == materialId);
        CHECK(fixture->mesh_upload(mesh) == upload_state::PENDING);
        CHECK(fixture->material_upload(material) == upload_state::PENDING);
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        CHECK(fixture->mesh_upload(mesh) == upload_state::READY);
        CHECK(fixture->material_upload(material) == upload_state::READY);
        fixture->release_texture(textureId);
        CHECK(fixture->material_upload(material) != upload_state::READY);
        fixture->release_mesh(meshId);
        CHECK(fixture->mesh_upload(mesh) != upload_state::READY);
    }

    TEST_CASE("renderer - preview leaves two objects sharing one material ready in both views") {
        headless_renderer fixture = make_headless_renderer();
        const auto mesh = fixture->upload_mesh(test_asset_id(1), mesh_asset::unit_cube());
        const auto asset = test_asset_id(2);
        const auto id = fixture->upload_material(asset, material_asset());
        render_scene scene = {};
        for (const f32 x : {-0.75f, 0.75f}) {
            render_target_desc desc = {};
            desc.size = math::uvec2(64, 64);
            const auto target = fixture->create_render_target(desc);
            CONJURE_REQUIRE_OK(target);
            scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), *target));
            scene.meshes.push_back(instance_at(mesh, id, math::vec3(x, 0.0f, 0.0f), mesh_asset::unit_cube().bounds()));
        }
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const auto before = fixture->stats().fallbacksUsed;
        material_desc paint = {};
        paint.metallicFactor = 0.0f;
        fixture->preview_material(asset, paint);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().instancesDrawn >= 4);
        CHECK(fixture->stats().fallbacksUsed == before);
        CHECK(fixture->stats().uploadsCompleted == 0);
        CHECK(fixture->find_material(asset) == id);
        fixture->preview_material({}, {});
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().fallbacksUsed == before);
    }

    TEST_CASE("renderer - release makes the id stale at once and drawing it uses the fallback with one WARN") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const assets::asset_id meshAsset = test_asset_id(1);
        const gpu_mesh_id mesh = fixture->upload_mesh(meshAsset, mesh_asset::unit_cube());
        const gpu_texture_id texture = fixture->upload_texture(
          test_asset_id(2),
          texture_asset::solid_colour(core::rgba8{}, texture_colour_space::SRGB)
        );
        const gpu_material_id material = fixture->upload_material(test_asset_id(3), material_asset());
        const gpu_environment_id environment = fixture->upload_environment(
          test_asset_id(4),
          environment_asset::uniform(math::vec3(0.5f), 4)
        );
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        fixture->release_mesh(mesh);
        fixture->release_texture(texture);
        fixture->release_material(material);
        fixture->release_environment(environment);
        CHECK_FALSE(fixture->find_mesh(meshAsset).is_valid());
        fixture->release_mesh(mesh);   // stale releases are ignored
        fixture->release_mesh(gpu_mesh_id());

        render_target_desc desc = {};
        desc.size = math::uvec2(32, 32);
        core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target.value()));
        scene.meshes.push_back(instance_at(mesh, material, math::vec3(0.0f), mesh_asset::unit_cube().bounds()));
        scene.environment.environment = environment;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().fallbacksUsed >= 2);
        CHECK(fixture->stats().instancesDrawn >= 1);
        CHECK(logs.contains(core::log_level::WARN, "stale or unknown"));
        const u32 warnings = logs.count(core::log_level::WARN);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(logs.count(core::log_level::WARN) == warnings);   // once per id
        CHECK(fixture->stats().fallbacksUsed >= 2);
    }

    TEST_CASE("renderer - an id used before its upload flushed draws the fallback without a WARN") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        render_target_desc desc = {};
        desc.size = math::uvec2(32, 32);
        core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target.value()));
        // A stale (never issued) id: WARN and fallback.
        gpu_mesh_id never = {};
        never.index = 1234;
        never.generation = 7;
        scene.meshes.push_back(
          instance_at(never, gpu_material_id(), math::vec3(0.0f), mesh_asset::unit_cube().bounds())
        );
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().fallbacksUsed >= 1);
        CHECK(fixture->stats().instancesDrawn >= 1);
        CHECK(logs.count(core::log_level::WARN) >= 1);
    }

    TEST_CASE("renderer - the extraction pair clears, swaps and renders the read slot") {
        headless_renderer fixture = make_headless_renderer();
        render_target_desc desc = {};
        desc.size = math::uvec2(16, 16);
        core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        render_scene &write = fixture->begin_extract();
        write.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target.value()));
        write.frameIndex = 5;
        fixture->end_extract();
        CONJURE_REQUIRE_OK(fixture->render_frame());
        CHECK(fixture->stats().viewsRendered == 1);
        CHECK(fixture->frame_count() == 1);
        // The next extraction gets the other, cleared slot.
        render_scene &next = fixture->begin_extract();
        CHECK(&next != &write);
        CHECK(next.views.empty());
        CHECK(next.frameIndex == 0);
        fixture->end_extract();
        CONJURE_REQUIRE_OK(fixture->render_frame());
        CHECK(fixture->stats().viewsRendered == 0);
        CHECK(fixture->frame_count() == 2);
    }

    TEST_CASE("renderer - each view's draw calls and timings are its own, and the null device times nothing") {
        headless_renderer fixture = make_headless_renderer();
        render_target_desc desc = {};
        desc.size = math::uvec2(16, 16);
        const core::result<render_target_id> scene = fixture->create_render_target(desc);
        const core::result<render_target_id> game = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(scene);
        CONJURE_REQUIRE_OK(game);
        const auto frame = [&]() {
            render_scene &write = fixture->begin_extract();
            write.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), scene.value()));
            render_view plain = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), game.value());
            plain.flags = view_flags::NO_POST_PROCESS;
            write.views.push_back(plain);
            fixture->end_extract();
            CONJURE_REQUIRE_OK(fixture->render_frame());
        };
        frame();
        const render_stats &stats = fixture->stats();
        REQUIRE(stats.views.size() == 2);
        CHECK(stats.views[0].target == scene.value());
        CHECK(stats.views[1].target == game.value());
        // Headless: no swapchain to clear and no ImGui, so every draw call of the frame is one view's.
        CHECK(stats.views[0].drawCalls > 0);
        CHECK(stats.views[1].drawCalls > 0);
        CHECK(stats.views[0].drawCalls + stats.views[1].drawCalls == stats.drawCalls);
        REQUIRE(stats.view_of(scene.value()) != nullptr);
        CHECK(stats.view_of(scene.value()) == &stats.views[0]);
        CHECK(stats.view_of(game.value()) == &stats.views[1]);
        CHECK(stats.view_of(render_target_id()) == nullptr);

        // Once the timer queries of the first frame resolve, each timing names its view's target; the null device's
        // read 0 and are no measurement, so no view claims a GPU time.
        for (int index = 0; index < 4; ++index) {
            frame();
        }
        CHECK_FALSE(stats.gpuTimed);
        for (const view_stats &view : stats.views) {
            CHECK_FALSE(view.gpuTimed);
            CHECK(view.gpuMilliseconds == 0.0f);
        }
        for (const pass_timing &timing : stats.passTimings) {
            CHECK((timing.target == scene.value() || timing.target == game.value()));
        }
        // A frame without views has none.
        render_scene &empty = fixture->begin_extract();
        (void) empty;
        fixture->end_extract();
        CONJURE_REQUIRE_OK(fixture->render_frame());
        CHECK(stats.views.empty());
    }

    TEST_CASE("renderer - read_back returns a zero-filled image of the target size on the null device") {
        headless_renderer fixture = make_headless_renderer();
        render_target_desc desc = {};
        desc.size = math::uvec2(24, 12);
        core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        core::result<core::image> image = fixture->read_back(target.value());
        CONJURE_REQUIRE_OK(image);
        CHECK(image.value().width() == 24);
        CHECK(image.value().height() == 12);
        CHECK(image.value().pixels().size() == 24 * 12 * 4);
        bool allZero = true;
        for (const std::byte value : image.value().pixels()) {
            allZero = allZero && value == std::byte{0};
        }
        CHECK(allZero);
        CONJURE_CHECK_ERROR(fixture->read_back(render_target_id()), core::error_code::NOT_FOUND);
        // The read-back works for every colour format.
        desc.colourFormat = rhi::texture_format::RGBA16_FLOAT;
        core::result<render_target_id> half = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(half);
        CONJURE_CHECK_OK(fixture->read_back(half.value()));
        desc.colourFormat = rhi::texture_format::R11G11B10_FLOAT;
        core::result<render_target_id> packed = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(packed);
        CONJURE_CHECK_OK(fixture->read_back(packed.value()));
    }

    TEST_CASE("renderer - read_back_depth returns the target's depth size with zeros on the null device") {
        headless_renderer fixture = make_headless_renderer();
        render_target_desc desc = {};
        desc.size = math::uvec2(24, 12);
        core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        const auto expectFarPlane = [](const depth_read_back &depth, math::uvec2 size) {
            CHECK(depth.size == size);
            CHECK(depth.depth.size() == static_cast<usize>(size.x) * size.y);
            bool allFar = true;
            for (const f32 value : depth.depth) {
                allFar = allFar && value == 0.0f;
            }
            CHECK(allFar);
        };

        // No view has rendered into the target yet: its texture has no defined contents on every backend,
        // so the far plane is returned without a copy.
        fixture.device->reset_null_stats();
        core::result<depth_read_back> fresh = fixture->read_back_depth(target.value());
        CONJURE_REQUIRE_OK(fresh);
        expectFarPlane(fresh.value(), desc.size);
        CHECK(fixture.device->null_stats().value().stagingTexturesCreated == 0);
        CHECK(fixture.device->null_stats().value().textureCopies == 0);

        // After a frame with a view into the target the depth texture is copied back.
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target.value()));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        fixture.device->reset_null_stats();
        core::result<depth_read_back> rendered = fixture->read_back_depth(target.value());
        CONJURE_REQUIRE_OK(rendered);
        expectFarPlane(rendered.value(), desc.size);
        CHECK(fixture.device->null_stats().value().stagingTexturesCreated == 1);
        CHECK(fixture.device->null_stats().value().textureCopies == 1);

        // A resize replaces the depth texture: the new size, and no copy until a view renders again.
        CONJURE_REQUIRE_OK(fixture->resize_render_target(target.value(), math::uvec2(8, 1)));
        fixture.device->reset_null_stats();
        core::result<depth_read_back> resized = fixture->read_back_depth(target.value());
        CONJURE_REQUIRE_OK(resized);
        expectFarPlane(resized.value(), math::uvec2(8, 1));
        CHECK(fixture.device->null_stats().value().stagingTexturesCreated == 0);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        core::result<depth_read_back> again = fixture->read_back_depth(target.value());
        CONJURE_REQUIRE_OK(again);
        expectFarPlane(again.value(), math::uvec2(8, 1));
        CHECK(fixture.device->null_stats().value().stagingTexturesCreated == 1);
    }

    TEST_CASE("render_stats - reset clears everything while executed and count query the pass names") {
        render_stats stats = {};
        CHECK(stats.viewsSkipped == 0);
        CHECK(stats.lightsDropped == 0);
        CHECK(stats.spritesDropped == 0);
        CHECK(stats.msaaSampleCount == 1);
        stats.drawCalls = 4;
        stats.msaaSampleCount = 4;
        stats.uploadBytes = 10;
        stats.viewsSkipped = 1;
        stats.lightsDropped = 2;
        stats.spritesDropped = 3;
        stats.passNames.push_back("depth_prepass");
        stats.passNames.push_back("bloom_down_0");
        stats.passNames.push_back("bloom_down_0");
        pass_timing timing = {};
        timing.name = "depth_prepass";
        timing.gpuMilliseconds = 1.5f;
        stats.passTimings.push_back(timing);
        CHECK(stats.executed("depth_prepass"));
        CHECK(stats.executed("bloom_down_0"));
        CHECK_FALSE(stats.executed("bloom_down"));
        CHECK_FALSE(stats.executed(""));
        CHECK(stats.count("bloom_down_0") == 2);
        CHECK(stats.count("depth_prepass") == 1);
        CHECK(stats.count("tonemap") == 0);
        stats.reset();
        CHECK(stats.drawCalls == 0);
        CHECK(stats.uploadBytes == 0);
        CHECK(stats.viewsSkipped == 0);
        CHECK(stats.lightsDropped == 0);
        CHECK(stats.spritesDropped == 0);
        CHECK(stats.msaaSampleCount == 1);
        CHECK(stats.passNames.empty());
        CHECK(stats.passTimings.empty());
        CHECK_FALSE(stats.executed("depth_prepass"));
    }

    TEST_CASE("renderer - with a swapchain the frame acquires and presents and the blit pipeline exists") {
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 64;
        swapchainDesc.height = 32;
        swapchainDesc.bufferCount = 2;
        swapchainDesc.format = rhi::texture_format::RGBA8_SRGB;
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
        CHECK(instance.desc().swapchain == swapchain.value().get());

        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        device->reset_null_stats();
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(instance.stats().viewsRendered == 1);
        CHECK(instance.stats().viewsSkipped == 0);
        CHECK(instance.stats().executed("tonemap"));
        CHECK_FALSE(instance.stats().executed("blit"));   // RGBA8_SRGB: tonemap writes the back buffer
        const std::optional<rhi::null_device_stats> stats = device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->acquires == 1);
        CHECK(stats->presents == 1);
        CHECK(stats->commandListsSubmitted == 1);
        // The renderer resizes its swapchain; the next frame still renders.
        CONJURE_REQUIRE_OK(instance.resize_swapchain(math::uvec2(128, 64)));
        CHECK(swapchain.value()->desc().width == 128);
        CHECK(swapchain.value()->desc().height == 64);
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(instance.stats().viewsRendered == 1);
        created.value().reset();
    }

    TEST_CASE("regression - code sweep F044 resize_swapchain drops the back-buffer framebuffers before the resize") {
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 64;
        swapchainDesc.height = 32;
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

        // One frame per back buffer, so the framebuffer cache holds a framebuffer over each of them.
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        for (u32 frame = 0; frame < swapchain.value()->buffer_count(); ++frame) {
            CONJURE_REQUIRE_OK(instance.render(scene));
        }

        // The order the engine used to follow (resize, then tell the renderer): the swapchain refuses, as
        // IDXGISwapChain::ResizeBuffers does on a real window, and stays as it was.
        const core::result<void> refused = swapchain.value()->resize(128, 64);
        CONJURE_CHECK_ERROR(refused, rhi::rhi_error::SWAPCHAIN_CREATION_FAILED);
        CHECK(swapchain.value()->desc().width == 64);

        // Through the renderer the framebuffers go first and the resize succeeds, again and again.
        const std::array<math::uvec2, 3> sizes = {math::uvec2(128, 64), math::uvec2(31, 17), math::uvec2(640, 360)};
        for (const math::uvec2 size : sizes) {
            CAPTURE(size.x);
            CONJURE_REQUIRE_OK(instance.resize_swapchain(size));
            CHECK(swapchain.value()->desc().width == size.x);
            CHECK(swapchain.value()->desc().height == size.y);
            CONJURE_REQUIRE_OK(instance.render(scene));
            CONJURE_REQUIRE_OK(instance.render(scene));
            CHECK(instance.stats().viewsRendered == 1);
            CHECK(instance.stats().viewsSkipped == 0);
        }

        // A zero size is the swapchain's INVALID_DESC and leaves the renderer rendering.
        CONJURE_CHECK_ERROR(instance.resize_swapchain(math::uvec2(0, 64)), rhi::rhi_error::INVALID_DESC);
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(instance.stats().viewsRendered == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
        created.value().reset();
    }

    // The order against the ImGui pass is checked where ImGui draw data can be built: test_imgui_renderer.cpp,
    // "imgui_renderer - the renderer owns a backend only with a swapchain in editor builds and draws it after
    // the views".
    TEST_CASE("regression - code sweep F374 the back buffer is cleared before every view") {
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 64;
        swapchainDesc.height = 32;
        swapchainDesc.bufferCount = 2;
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
        CHECK_FALSE(instance.back_buffer_clear().has_value());

        // A frame with no view at all is where the stale pixels used to show: with a colour it clears once.
        const math::vec4 panel = math::vec4(0.1f, 0.2f, 0.3f, 1.0f);
        instance.set_back_buffer_clear(panel);
        REQUIRE(instance.back_buffer_clear().has_value());
        CHECK(*instance.back_buffer_clear() == panel);   // as given, not converted
        device->reset_null_stats();
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().backBufferCleared);
        std::optional<rhi::null_device_stats> stats = device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->textureClears == 1);
        CHECK(stats->presents == 1);
        REQUIRE(stats->markerNames.size() == 1);
        CHECK(stats->markerNames[0] == "clear_back_buffer");

        // With a view into the back buffer the clear is the first thing recorded, the view's passes after it.
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        device->reset_null_stats();
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(instance.stats().backBufferCleared);
        CHECK(instance.stats().viewsRendered == 1);
        stats = device->null_stats();
        REQUIRE(stats.has_value());
        REQUIRE(stats->markerNames.size() >= 2);
        CHECK(stats->markerNames.front() == "clear_back_buffer");
        CHECK(std::count(stats->markerNames.begin(), stats->markerNames.end(), "clear_back_buffer") == 1);
        CHECK(std::find(stats->markerNames.begin(), stats->markerNames.end(), "tonemap") != stats->markerNames.end());
        const u32 clearsWithColour = stats->textureClears;

        // The same frame without a colour records exactly one clear less: nothing else depends on it.
        instance.set_back_buffer_clear(std::nullopt);
        CHECK_FALSE(instance.back_buffer_clear().has_value());
        device->reset_null_stats();
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK_FALSE(instance.stats().backBufferCleared);
        stats = device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->textureClears == clearsWithColour - 1);
        const auto clearMarker = std::find(stats->markerNames.begin(), stats->markerNames.end(), "clear_back_buffer");
        CHECK(clearMarker == stats->markerNames.end());
        CHECK(logs.count(core::log_level::ERR) == 0);
        created.value().reset();
    }

    TEST_CASE("renderer - the back buffer is cleared with the colour in the swapchain's encoding") {
        // set_back_buffer_clear takes a display-referred colour and the clear stores it in the swapchain's
        // encoding: as given on the editor's RGBA8_UNORM swapchain, linearised on an RGBA8_SRGB one (the
        // hardware encodes it back on write). The value checked is the one the null device recorded.
        log_capture logs = {};
        const math::vec4 panel = math::vec4(0.5f, 0.0f, 1.0f, 0.25f);
        constexpr std::array<rhi::texture_format, 2> FORMATS = {
          rhi::texture_format::RGBA8_UNORM,
          rhi::texture_format::RGBA8_SRGB,
        };
        std::array<std::array<f32, 4>, 2> recorded = {};
        for (usize index = 0; index < FORMATS.size(); ++index) {
            CAPTURE(rhi::to_string(FORMATS[index]));
            std::unique_ptr<rhi::device> device = make_device();
            std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
            rhi::swapchain_desc swapchainDesc = {};
            swapchainDesc.width = 32;
            swapchainDesc.height = 16;
            swapchainDesc.format = FORMATS[index];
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
            created.value()->set_back_buffer_clear(panel);
            device->reset_null_stats();
            CONJURE_REQUIRE_OK(created.value()->render(render_scene()));
            CHECK(created.value()->stats().backBufferCleared);
            const std::optional<rhi::null_device_stats> stats = device->null_stats();
            REQUIRE(stats.has_value());
            REQUIRE(stats->textureClears == 1);
            recorded[index] = stats->lastTextureClearColour;
            const math::vec4 expected = display_clear_value(panel, FORMATS[index]);
            CHECK(recorded[index][0] == doctest::Approx(expected.x));
            CHECK(recorded[index][1] == doctest::Approx(expected.y));
            CHECK(recorded[index][2] == doctest::Approx(expected.z));
            CHECK(recorded[index][3] == doctest::Approx(expected.w));
            created.value().reset();
        }
        // Spelled out: sRGB 0.5 stays 0.5 on the UNORM swapchain and is 21.4 % linear light on the sRGB one;
        // 0 and 1 are fixed points and alpha is never converted.
        CHECK(recorded[0][0] == doctest::Approx(0.5f));
        CHECK(recorded[1][0] == doctest::Approx(0.214041f).epsilon(1.0e-4));
        CHECK(recorded[0][2] == doctest::Approx(1.0f));
        CHECK(recorded[1][2] == doctest::Approx(1.0f));
        CHECK(recorded[0][3] == doctest::Approx(0.25f));
        CHECK(recorded[1][3] == doctest::Approx(0.25f));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("renderer - back buffers that cannot be transfer destinations are cleared through a render pass") {
        // A Vulkan surface may not offer TRANSFER_DST usage, and clearTextureFloat is then invalid on its back
        // buffers. The null device simulates such a surface and reports any transfer into one as an ERROR, so
        // the clear must be the fullscreen draw of clear.hlsl, with the same converted colour in its constants.
        log_capture logs = {};
        rhi::device_desc deviceDesc = null_device_desc(true);
        deviceDesc.nullBackBufferTransferDestination = false;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device.value());
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 64;
        swapchainDesc.height = 32;
        swapchainDesc.bufferCount = 2;
        swapchainDesc.format = rhi::texture_format::RGBA8_UNORM;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device.value(),
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        REQUIRE_FALSE(swapchain.value()->back_buffer_transfer_destination());
        renderer_desc desc = headless_desc(*device.value(), *shaders);
        desc.swapchain = swapchain.value().get();
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        const math::vec4 panel = math::vec4(30.0f / 255.0f, 31.0f / 255.0f, 36.0f / 255.0f, 1.0f);
        instance.set_back_buffer_clear(panel);

        // A frame with no view: the clear is one draw inside its marker and no transfer at all.
        device.value()->reset_null_stats();
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().backBufferCleared);
        CHECK(instance.stats().drawCalls == 1);
        std::optional<rhi::null_device_stats> stats = device.value()->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->textureClears == 0);
        CHECK(stats->draws == 1);
        CHECK(stats->presents == 1);
        REQUIRE(stats->markerNames.size() == 1);
        CHECK(stats->markerNames[0] == "clear_back_buffer");
        REQUIRE(stats->lastPushConstantBytes == sizeof(math::vec4));
        math::vec4 pushed = math::vec4(0.0f);
        std::memcpy(&pushed, stats->lastPushConstants.data(), sizeof(pushed));
        const math::vec4 expected = display_clear_value(panel, rhi::texture_format::RGBA8_UNORM);
        CHECK(pushed.x == doctest::Approx(expected.x));
        CHECK(pushed.y == doctest::Approx(expected.y));
        CHECK(pushed.z == doctest::Approx(expected.z));
        CHECK(pushed.w == doctest::Approx(expected.w));

        // With a view into the back buffer, on every back buffer in turn: the clear is still first and the
        // view's passes and blit follow it without a transfer into the back buffer.
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            device.value()->reset_null_stats();
            CONJURE_REQUIRE_OK(instance.render(scene));
            CHECK(instance.stats().backBufferCleared);
            CHECK(instance.stats().executed("blit"));
            stats = device.value()->null_stats();
            REQUIRE(stats.has_value());
            REQUIRE_FALSE(stats->markerNames.empty());
            CHECK(stats->markerNames.front() == "clear_back_buffer");
        }

        // A resize keeps the capability and the render-pass clear.
        CONJURE_REQUIRE_OK(instance.resize_swapchain(math::uvec2(48, 24)));
        CHECK_FALSE(swapchain.value()->back_buffer_transfer_destination());
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().backBufferCleared);
        CHECK(logs.count(core::log_level::ERR) == 0);
        created.value().reset();
    }

    TEST_CASE("renderer - the back buffer is not cleared without a colour or without a swapchain") {
        log_capture logs = {};
        // Unset (the runtime): a zero-view frame on a swapchain still records no clear.
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 32;
        swapchainDesc.height = 32;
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
        device->reset_null_stats();
        CONJURE_REQUIRE_OK(created.value()->render(render_scene()));
        CHECK_FALSE(created.value()->stats().backBufferCleared);
        CHECK(device->null_stats()->textureClears == 0);
        CHECK(device->null_stats()->presents == 1);
        created.value().reset();

        // Headless: a colour is kept but there is no back buffer to clear, and the zero-view frame stays a no-op.
        headless_renderer fixture = make_headless_renderer();
        fixture->set_back_buffer_clear(math::vec4(1.0f));
        CHECK(fixture->back_buffer_clear().has_value());
        fixture.device->reset_null_stats();
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        CHECK_FALSE(fixture->stats().backBufferCleared);
        CHECK(fixture.device->null_stats()->textureClears == 0);
        CHECK(fixture.device->null_stats()->draws == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("renderer - a lost device records no back-buffer clear and the frame fails with DEVICE_LOST") {
        log_capture logs = {};
        logs.allow_errors();
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 32;
        swapchainDesc.height = 32;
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
        instance.set_back_buffer_clear(math::vec4(0.5f, 0.5f, 0.5f, 1.0f));
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().backBufferCleared);
        device->simulate_device_loss();
        device->reset_null_stats();
        CONJURE_CHECK_ERROR(instance.render(render_scene()), rhi::rhi_error::DEVICE_LOST);
        CHECK(device->null_stats()->textureClears == 0);
        CHECK(device->null_stats()->acquires == 0);
        created.value().reset();
    }

    TEST_CASE("renderer - an RGBA8_UNORM swapchain is drawn through the blit and its ImGui backend targets it") {
        // Code sweep F400 option B (every swapchain): the tonemap writes its transient RGBA8_SRGB LDR
        // and the blit encodes into the back buffer, so the back buffer never holds linear values. NVRHI's
        // validation layer checks every pipeline against its framebuffer's formats, so no ERROR also means
        // the blit and the ImGui pipeline were built for RGBA8_UNORM.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 64;
        swapchainDesc.height = 32;
        swapchainDesc.format = rhi::texture_format::RGBA8_UNORM;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device,
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device, *shaders);
        desc.swapchain = swapchain.value().get();
        desc.enableImGui = true;
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
        REQUIRE(instance.imgui() != nullptr);
        CHECK(instance.imgui()->target_format() == rhi::texture_format::RGBA8_UNORM);
#endif
        instance.set_back_buffer_clear(math::vec4(0.25f, 0.5f, 0.75f, 1.0f));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), render_target_id()));
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(instance.stats().viewsRendered == 1);
        CHECK(instance.stats().executed("tonemap"));
        CHECK(instance.stats().executed("blit"));
        CHECK(instance.stats().backBufferCleared);
        CHECK(logs.count(core::log_level::ERR) == 0);
        created.value().reset();
    }

    TEST_CASE("regression - code sweep F104 a submitted view joins the next extracted scene for one frame") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(64, 32);
        const core::result<render_target_id> target = fixture->create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        const render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target.value());

        // Queued before the frame's extraction opens (the editor's tick) and while it is open (a panel
        // drawing): both join the scene EXTRACT wrote, which had no view of its own here.
        fixture->submit_view(view);
        CHECK(fixture->submitted_view_count() == 1);
        const render_scene &writing = fixture->begin_extract();
        CHECK(writing.views.empty());
        fixture->submit_view(view);
        CHECK(fixture->submitted_view_count() == 2);
        fixture->end_extract();
        CHECK(fixture->submitted_view_count() == 0);
        CONJURE_REQUIRE_OK(fixture->render_frame());
        CHECK(fixture->stats().viewsRendered == 2);
        CHECK(fixture->stats().viewsSkipped == 0);
        REQUIRE(fixture->get_render_target(target.value()) != nullptr);
        CHECK(fixture->get_render_target(target.value())->frames_rendered() == 2);

        // A view is drawn for one frame per submit_view: the next frame has none.
        static_cast<void>(fixture->begin_extract());
        fixture->end_extract();
        CONJURE_REQUIRE_OK(fixture->render_frame());
        CHECK(fixture->stats().viewsRendered == 0);
        CHECK(fixture->get_render_target(target.value())->frames_rendered() == 2);

        // A view whose target was destroyed in the meantime is skipped and counted, not drawn elsewhere.
        fixture->destroy_render_target(target.value());
        fixture->submit_view(view);
        static_cast<void>(fixture->begin_extract());
        fixture->end_extract();
        CONJURE_REQUIRE_OK(fixture->render_frame());
        CHECK(fixture->stats().viewsRendered == 0);
        CHECK(fixture->stats().viewsSkipped == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("renderer - finishing one queued pose during extraction leaves the other view alone") {
        headless_renderer fixture = make_headless_renderer();
        const auto &reader = *fixture;
        render_view feed = {};
        feed.poseCamera = 0x1'0000'0002ull;
        fixture->submit_view(feed);
        static_cast<void>(fixture->begin_extract());
        fixture->submit_view(render_view{});
        auto pending = fixture->submitted_views();
        REQUIRE(pending.size() == 2);
        CHECK(pending.front().poseCamera == feed.poseCamera);
        const auto pose = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), {});
        pending.front().cameraPosition = pose.cameraPosition;
        pending.front().viewFromWorld = pose.viewFromWorld;
        const auto views = reader.submitted_views();
        REQUIRE(views.size() == 2);
        CHECK(views.front().cameraPosition == pose.cameraPosition);
        CHECK(views.front().viewFromWorld == pose.viewFromWorld);
        CHECK(views.back().poseCamera == 0);
        CHECK(views.back().cameraPosition == math::vec3(0.0f));
        CHECK(views.back().viewFromWorld == math::mat4(1.0f));
        fixture->end_extract();
        CHECK(reader.submitted_views().empty());
    }

    TEST_CASE("renderer - resize_swapchain without a swapchain is INVALID_ARGUMENT") {
        headless_renderer fixture = make_headless_renderer();
        CONJURE_CHECK_ERROR(fixture->resize_swapchain(math::uvec2(64, 64)), core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F375 a non-power-of-two atlasResolution is rounded down with one WARN and "
      "local shadows still allocate"
    ) {
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        renderer_desc desc = headless_desc(*device, *shaders);
        desc.atlasResolution = 3000;
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        CHECK(warning_count(logs, "atlasResolution") == 1);
        CHECK(logs.contains(core::log_level::WARN, "using 2048"));
        CHECK(instance.desc().atlasResolution == 3000);   // the description as given

        render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(32, 32);
        core::result<render_target_id> target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target.value()));
        light spot = {};
        spot.type = light_type::SPOT;
        spot.position = math::vec3(0.0f, 2.0f, 0.0f);
        spot.castsShadows = true;
        spot.shadowResolution = 1024;
        scene.lights.push_back(spot);
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(instance.stats().shadowTilesAllocated == 1);
        CHECK(instance.stats().shadowTilesDropped == 0);

        // A power of two in range is taken as it is, without a WARN.
        log_capture quiet = {};
        desc.atlasResolution = 2048;
        core::result<std::unique_ptr<renderer_type>> exact = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(exact);
        CHECK(quiet.count(core::log_level::WARN) == 0);
        created.value().reset();
        exact.value().reset();
    }

    TEST_CASE("regression - F051 every submesh of a large mesh draws once per instance in each mesh pass") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        render_target_desc desc = {};
        desc.size = math::uvec2(32, 32);
        const core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target.value()));

        // Measure the mesh pass count with a single triangle. Other passes contribute fixed draws and triangles.
        mesh_geometry geometry = {};
        geometry.positions = {math::vec3(0.0f), math::vec3(1.0f, 0.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f)};
        geometry.indices = {0, 1, 2};
        const core::result<mesh_asset> triangle = mesh_asset::from_geometry(geometry);
        CONJURE_REQUIRE_OK(triangle);
        const gpu_mesh_id single = fixture->upload_mesh(test_asset_id(1), triangle.value());
        const math::aabb bounds = triangle.value().bounds();
        scene.meshes.push_back(instance_at(single, gpu_material_id(), math::vec3(0.0f), bounds));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 passes = fixture->stats().instancesDrawn;
        const u32 draws = fixture->stats().drawCalls;
        const u32 triangles = fixture->stats().trianglesDrawn;
        CHECK(passes > 0);

        constexpr std::array<u32, 4> PART_COUNTS = {8, 16, 17, 300};
        for (const u32 parts : PART_COUNTS) {
            CAPTURE(parts);
            // Only the last range has two triangles. Reusing an earlier range would change the total.
            geometry.indices.clear();
            for (u32 index = 0; index < parts + 1; ++index) {
                geometry.indices.insert(geometry.indices.end(), {0, 1, 2});
            }
            geometry.submeshIndexCounts.assign(parts, 3);
            geometry.submeshIndexCounts.back() = 6;
            const core::result<mesh_asset> packed = mesh_asset::from_geometry(geometry);
            CONJURE_REQUIRE_OK(packed);
            const gpu_mesh_id mesh = fixture->upload_mesh(test_asset_id(parts), packed.value());
            scene.meshes.clear();
            scene.meshes.push_back(instance_at(mesh, gpu_material_id(), math::vec3(-1.0f, 0.0f, 0.0f), bounds));
            scene.meshes.push_back(instance_at(mesh, gpu_material_id(), math::vec3(1.0f, 0.0f, 0.0f), bounds));
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().instancesDrawn == 2 * parts * passes);
            CHECK(fixture->stats().drawCalls == draws + (parts - 1) * passes);
            CHECK(fixture->stats().trianglesDrawn == triangles + (2 * parts + 1) * passes);
        }
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F378 a stale mesh id and a live id that reuses its slot are drawn as "
      "separate batches"
    ) {
        // Batches keyed on the slot index alone: a stale id and the live id that reuses its slot merged
        // into one batch drawn with a single mesh. A stale id must batch exactly like an invalid one.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const gpu_mesh_id first = fixture->upload_mesh(test_asset_id(1), mesh_asset::unit_cube());
        const gpu_material_id material = fixture->upload_material(test_asset_id(2), material_asset());
        CONJURE_REQUIRE_OK(fixture->render(render_scene()));
        fixture->release_mesh(first);
        const gpu_mesh_id second = fixture->upload_mesh(test_asset_id(3), mesh_asset::uv_sphere(0.5f, 8, 16));
        REQUIRE(second.index == first.index);
        REQUIRE(second != first);

        render_target_desc desc = {};
        desc.size = math::uvec2(32, 32);
        core::result<render_target_id> target = fixture->create_render_target(desc);
        CONJURE_REQUIRE_OK(target);
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 6.0f), math::vec3(0.0f), target.value()));
        const math::aabb bounds = mesh_asset::unit_cube().bounds();
        scene.meshes.push_back(instance_at(gpu_mesh_id(), material, math::vec3(-1.0f, 0.0f, 0.0f), bounds));
        scene.meshes.push_back(instance_at(second, material, math::vec3(1.0f, 0.0f, 0.0f), bounds));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        const u32 expectedDrawCalls = fixture->stats().drawCalls;
        const u32 expectedTriangles = fixture->stats().trianglesDrawn;

        scene.meshes[0].mesh = first;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls == expectedDrawCalls);
        CHECK(fixture->stats().trianglesDrawn == expectedTriangles);
        CHECK(fixture->stats().instancesDrawn >= 2);

        // Each mesh pass draws two batches: one instance alone is one batch fewer per pass.
        scene.meshes.resize(1);
        scene.meshes[0].mesh = second;
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().drawCalls < expectedDrawCalls);
    }

    TEST_CASE("renderer - anti_aliasing is the description's value until set_anti_aliasing replaces it, sanitised") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        CHECK(fixture->desc().antiAliasing == anti_aliasing_settings{});
        CHECK(fixture->anti_aliasing() == anti_aliasing_settings{});

        struct sanitise_row {
            const char *name = "";
            anti_aliasing_settings given = {};
            anti_aliasing_settings expected = {};
        };
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const post_anti_aliasing unknownPost = static_cast<post_anti_aliasing>(7);
        const std::array<sanitise_row, 10> rows = {{
          {"4x with FXAA, kept", {4, post_anti_aliasing::FXAA, 0.5f}, {4, post_anti_aliasing::FXAA, 0.5f}},
          {"8x, kept", {8, post_anti_aliasing::NONE, 0.0f}, {8, post_anti_aliasing::NONE, 0.0f}},
          {"3 rounds down to 2", {3, post_anti_aliasing::NONE, 0.75f}, {2, post_anti_aliasing::NONE, 0.75f}},
          {"0 becomes 1", {0, post_anti_aliasing::NONE, 0.75f}, {1, post_anti_aliasing::NONE, 0.75f}},
          {"above 8 becomes 8", {64, post_anti_aliasing::NONE, 0.75f}, {8, post_anti_aliasing::NONE, 0.75f}},
          {"sub-pixel above 1", {1, post_anti_aliasing::FXAA, 2.0f}, {1, post_anti_aliasing::FXAA, 1.0f}},
          {"negative sub-pixel", {1, post_anti_aliasing::FXAA, -1.0f}, {1, post_anti_aliasing::FXAA, 0.0f}},
          {"NaN sub-pixel", {1, post_anti_aliasing::FXAA, nan}, {1, post_anti_aliasing::FXAA, 0.75f}},
          {"infinite sub-pixel", {1, post_anti_aliasing::FXAA, infinity}, {1, post_anti_aliasing::FXAA, 1.0f}},
          {"post filter outside its enum", {2, unknownPost, 0.75f}, {2, post_anti_aliasing::NONE, 0.75f}},
        }};
        for (const sanitise_row &row : rows) {
            const std::string rowName = row.name;   // doctest prints a const char * member as its address
            CAPTURE(rowName);
            fixture->set_anti_aliasing(row.given);
            CHECK(fixture->anti_aliasing() == row.expected);
        }
        CHECK(fixture->desc().antiAliasing == anti_aliasing_settings{});   // the description as given
    }

    TEST_CASE("renderer - set_anti_aliasing warns once when it clamps, until a call gives a valid value") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        anti_aliasing_settings outOfRange = {};
        outOfRange.msaaSampleCount = 3;
        fixture->set_anti_aliasing(outOfRange);
        CHECK(warning_count(logs, "set_anti_aliasing") == 1);
        CHECK(logs.contains(core::log_level::WARN, "msaa_sample_count"));

        // Still out of range, by another field: the same condition, no new WARN.
        outOfRange.msaaSampleCount = 4;
        outOfRange.fxaaSubpixel = 5.0f;
        fixture->set_anti_aliasing(outOfRange);
        CHECK(warning_count(logs, "set_anti_aliasing") == 1);

        fixture->set_anti_aliasing(anti_aliasing_settings{});
        fixture->set_anti_aliasing(outOfRange);
        CHECK(warning_count(logs, "set_anti_aliasing") == 2);
        CHECK(logs.contains(core::log_level::WARN, "fxaa_subpixel"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("renderer - supported_msaa_sample_counts is the device's counts, with one sample always among them") {
        headless_renderer fixture = make_headless_renderer();
        const u32 supported = fixture->supported_msaa_sample_counts();
        CHECK((supported & 1u) != 0);
        CHECK(supported == fixture->device().capabilities().msaaSampleCounts);
        CHECK(supported == rhi::MSAA_SAMPLE_COUNTS_ALL);   // the null device's default report
    }

    TEST_CASE("renderer - renderer_desc::antiAliasing creates the pipelines of its MSAA sample count at create") {
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        renderer_desc desc = headless_desc(*device, *shaders);
        core::result<std::unique_ptr<renderer_type>> single = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(single);
        const u32 singleSamplePipelines = graphics_pipelines_created(*device);
        single.value().reset();

        // The configured count's pipelines exist straight after create. A count out of range is sanitised first,
        // with one WARN (3 is not a sample count: 2x is created), and the description keeps it as given.
        u32 requested = 1;
        u32 created = 1;
        SUBCASE("4x") {
            requested = 4;
            created = 4;
        }
        SUBCASE("3, rounded down to 2x") {
            requested = 3;
            created = 2;
        }
        desc.antiAliasing.msaaSampleCount = requested;
        desc.antiAliasing.post = post_anti_aliasing::FXAA;
        device->reset_null_stats();
        core::result<std::unique_ptr<renderer_type>> multisampled = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(multisampled);
        renderer_type &instance = *multisampled.value();
        // Ten multisampled variants, the five mesh ones in both cull modes, and two blend modes for sprites.
        CHECK(graphics_pipelines_created(*device) == singleSamplePipelines + 15);
        CHECK(instance.desc().antiAliasing.msaaSampleCount == requested);
        CHECK(instance.anti_aliasing().msaaSampleCount == created);
        CHECK(instance.anti_aliasing().post == post_anti_aliasing::FXAA);
        CHECK(warning_count(logs, "renderer_desc::antiAliasing") == (requested == created ? 0u : 1u));

        // The first frame renders at that count without creating a pipeline, given the scene the engine's extraction
        // hands it: the same project value as its anti-aliasing group.
        const render_target_id target = make_target(instance, math::uvec2(32, 32));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        scene.antiAliasing = desc.antiAliasing;
        device->reset_null_stats();
        CONJURE_REQUIRE_OK(instance.render(scene));
        CHECK(graphics_pipelines_created(*device) == 0);
        CHECK(instance.stats().msaaSampleCount == created);
        CHECK(instance.stats().executed("fxaa"));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE(
      "renderer - a scene's anti-aliasing renders from the frame that carries it, and set_anti_aliasing overrides it "
      "until clear_anti_aliasing_override"
    ) {
        // Anti-aliasing design 2.5: the scene layer reaches the picture, and the run-time override sits above it.
        // The sample count is settled once per frame, before the command list opens (decision 3), from the scene
        // that frame renders: a change takes effect with the next render() and holds for all of it.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, math::uvec2(32, 32));
        render_scene scene = {};
        scene.views.push_back(look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target));
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().msaaSampleCount == 1);
        CHECK_FALSE(fixture->stats().executed("fxaa"));

        scene.antiAliasing = anti_aliasing_settings{.msaaSampleCount = 4, .post = post_anti_aliasing::FXAA,
          .fxaaSubpixel = 0.5f};
        CHECK(fixture->anti_aliasing() == anti_aliasing_settings{});   // not before the frame that carries it
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().msaaSampleCount == 4);
        CHECK(fixture->stats().executed("fxaa"));
        CHECK(fixture->anti_aliasing() == scene.antiAliasing);

        // The override is in effect at once, renders from the next frame and wins over every scene after it.
        fixture->set_anti_aliasing(anti_aliasing_settings{.msaaSampleCount = 2});
        CHECK(fixture->anti_aliasing() == anti_aliasing_settings{.msaaSampleCount = 2});
        for (u32 frame = 0; frame < 2; ++frame) {
            CAPTURE(frame);
            scene.antiAliasing.msaaSampleCount = frame == 0 ? 4u : 8u;
            CONJURE_REQUIRE_OK(fixture->render(scene));
            CHECK(fixture->stats().msaaSampleCount == 2);
            CHECK_FALSE(fixture->stats().executed("fxaa"));
            CHECK(fixture->anti_aliasing() == anti_aliasing_settings{.msaaSampleCount = 2});
        }

        // Cleared: the value in effect is the last frame's scene group again, and the next frame renders it.
        fixture->clear_anti_aliasing_override();
        CHECK(fixture->anti_aliasing() == scene.antiAliasing);
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().msaaSampleCount == 8);
        CHECK(fixture->stats().executed("fxaa"));

        // A scene back at the engine defaults renders one sample without the filter.
        scene.antiAliasing = anti_aliasing_settings{};
        CONJURE_REQUIRE_OK(fixture->render(scene));
        CHECK(fixture->stats().msaaSampleCount == 1);
        CHECK_FALSE(fixture->stats().executed("fxaa"));
        CHECK(fixture->anti_aliasing() == anti_aliasing_settings{});
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("register_asset_types - registers the five types and four importers once") {
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(renderer_type::register_asset_types(types, importers));
        CHECK(types.size() == 5);
        CHECK(types.find(MESH_ASSET_TYPE_NAME) != nullptr);
        CHECK(types.find(TEXTURE_ASSET_TYPE_NAME) != nullptr);
        CHECK(types.find(MATERIAL_ASSET_TYPE_NAME) != nullptr);
        CHECK(types.find(MODEL_ASSET_TYPE_NAME) != nullptr);
        CHECK(types.find(ENVIRONMENT_ASSET_TYPE_NAME) != nullptr);
        CHECK(types.find_loader(assets::asset_type_traits<mesh_asset>::id()) != nullptr);
        CHECK(types.find(MESH_ASSET_TYPE_NAME)->version == MESH_BLOB_VERSION);
        CHECK(types.find(TEXTURE_ASSET_TYPE_NAME)->version == TEXTURE_BLOB_VERSION);
        CHECK(importers.importers().size() == 4);
        CHECK(importers.find(GLTF_IMPORTER_ID) != nullptr);
        CHECK(importers.find(TEXTURE_IMPORTER_ID) != nullptr);
        CHECK(importers.find(MATERIAL_IMPORTER_ID) != nullptr);
        CHECK(importers.find(ENVIRONMENT_IMPORTER_ID) != nullptr);
        CHECK(importers.find_for_extension(".glb") == importers.find(GLTF_IMPORTER_ID));
        CHECK(importers.find_for_extension(".PNG") == importers.find(TEXTURE_IMPORTER_ID));
        CHECK(importers.find_for_extension(".cmat") == importers.find(MATERIAL_IMPORTER_ID));
        CHECK(importers.find_for_extension(".hdr") == importers.find(ENVIRONMENT_IMPORTER_ID));
        // Registering twice reports the type registry's duplicate error.
        CONJURE_CHECK_ERROR(
          renderer_type::register_asset_types(types, importers),
          assets::assets_error::TYPE_DUPLICATE
        );
        CHECK(types.size() == 5);
        CHECK(importers.importers().size() == 4);
    }
}
