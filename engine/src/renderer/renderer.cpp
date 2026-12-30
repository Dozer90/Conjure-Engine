#include "conjure/renderer/renderer.h"
#include "conjure/renderer/camera.h"
#include "conjure/renderer/log_category.h"
#include "conjure/renderer/particles.h"
#include "conjure/renderer/renderer_error.h"
#include "renderer/culling.h"
#include "renderer/display_encoding.h"
#include "renderer/exposure_math.h"
#include "renderer/gpu_resource_cache.h"
#include "renderer/import/mip_generator.h"
#include "renderer/read_back_decode.h"
#include "renderer/render_target_impl.h"
#include "renderer/renderer_impl.h"
#include "renderer/shadows/cascade_builder.h"
#include "renderer/shadows/local_light_projection.h"

#include "rhi/texture_format_mapping.h"
#include "conjure/core/assert.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/parallel_for.h"
#include "conjure/core/platform_detect.h"
#include "conjure/rhi/rhi_error.h"

#include <nvrhi/utils.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <numeric>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

// The renderer (docs/design/02_renderer.md 3.1): the frame's MSAA sample count (anti-aliasing design 3.4),
// begin_frame (acquire, the back-buffer clear, uploads), prepare (resolve ids, cull, sort, fill instances,
// lights, shadow tiles), one render graph per view, ImGui, present.

namespace conjure::renderer {

namespace {
    constexpr u32 PARALLEL_FILL_THRESHOLD = 2048;
    constexpr u32 PARALLEL_FILL_GRAIN = 1024;
    constexpr f32 SPOT_FOV_MARGIN_RADIANS = 0.05f;

    // An invalid near plane is clamped into this range; the upper bound keeps near + the default depth
    // range representable, so the far plane derived from it always lies beyond the near plane.
    constexpr f32 MIN_CAMERA_NEAR = 1.0e-4f;
    constexpr f32 MAX_CAMERA_NEAR = 1.0e6f;

    // An invalid perspective field of view is clamped to [CAMERA_FOV_MARGIN_RADIANS, PI - CAMERA_FOV_MARGIN_RADIANS].
    constexpr f32 CAMERA_FOV_MARGIN_RADIANS = 0.01f;

    // What a UI-only view (19_ui_system.md 13.18) and a CLEAR_TARGET view clear their target to: opaque black, 0, 0,
    // 0, 1 in every encoding a target or back buffer has. A render target is created with it as its optimized clear
    // value, because that clear is the only one its colour texture receives: on D3D12 a clear to any other value
    // raises debug-layer message 820.
    constexpr math::vec4 OPAQUE_BLACK = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);

    /// <summary>
    /// The anti-aliasing in effect (anti-aliasing design 2.5): the run-time override while one is set
    /// (set_anti_aliasing), otherwise the scene's group as the last prepare_frame_settings sanitised it, which is
    /// renderer_desc::antiAliasing, sanitised, before the first frame.
    /// </summary>
    [[nodiscard]] const anti_aliasing_settings &effective_anti_aliasing(const renderer_state &state) noexcept {
        return state.hasAntiAliasingOverride ? state.antiAliasingOverride : state.frameSettings.settings.antiAliasing;
    }

    [[nodiscard]] u32 shadow_filter_bits(shadow_filter filter, shadow_filter fallback) noexcept {
        const shadow_filter resolved = filter == shadow_filter::DEFAULT ? fallback : filter;
        switch (resolved) {
            case shadow_filter::HARD:
                return 1;
            case shadow_filter::PCSS:
                return 3;
            case shadow_filter::PCF:
            case shadow_filter::DEFAULT:
                return 2;
        }
        return 2;
    }

    [[nodiscard]] f32 light_importance(const light &value, const math::vec3 &cameraPosition) noexcept {
        if (value.type == light_type::DIRECTIONAL) {
            return std::numeric_limits<f32>::max();
        }
        const math::vec3 offset = value.position - cameraPosition;
        const f32 distanceSquared = std::max(glm::dot(offset, offset), 1.0e-2f);
        const f32 importance = value.intensity * value.range * value.range / distanceSquared;
        // Intensity, range and position are user data and may be NaN, which compares neither greater
        // nor less than any value and would make the std::sort comparators below inconsistent (no
        // strict weak ordering, undefined behaviour). Such a light is the least important one.
        return std::isnan(importance) ? 0.0f : importance;
    }

    [[nodiscard]] draw_variant variant_of(alpha_mode mode) noexcept {
        switch (mode) {
            case alpha_mode::MASK:
                return draw_variant::MASKED;
            case alpha_mode::BLEND:
                return draw_variant::BLENDED;
            case alpha_mode::SOLID:
                break;
        }
        return draw_variant::OPAQUE_SURFACE;
    }

    [[nodiscard]] core::error device_lost_error() {
        return core::make_error(rhi::rhi_error::DEVICE_LOST, "the graphics device was lost");
    }

    /// <summary>
    /// True when clip_from_view accepts the camera (camera.cpp valid_camera, the aspect aside) and every
    /// field its projection uses is finite.
    /// </summary>
    [[nodiscard]] bool usable_camera(const camera &value) noexcept {
        const bool planes = std::isfinite(value.nearPlane) && std::isfinite(value.farPlane) && value.nearPlane > 0.0f
          && value.farPlane > value.nearPlane;
        if (!planes) {
            return false;
        }
        if (value.projection == projection_type::PERSPECTIVE) {
            return value.verticalFovRadians > 0.0f && value.verticalFovRadians < math::PI;
        }
        return std::isfinite(value.orthographicHeight) && value.orthographicHeight > 0.0f;
    }

    /// <summary>
    /// A usable camera unchanged; otherwise the camera with every field its projection uses clamped or
    /// reset to the default, so the result always passes usable_camera. The field the projection does
    /// not use is left untouched.
    /// </summary>
    [[nodiscard]] camera sanitised_camera(const camera &value) noexcept {
        if (usable_camera(value)) {
            return value;
        }
        const camera defaults = {};
        camera result = value;
        result.nearPlane = defaults.nearPlane;
        if (std::isfinite(value.nearPlane)) {
            result.nearPlane = math::clamp(value.nearPlane, MIN_CAMERA_NEAR, MAX_CAMERA_NEAR);
        }
        if (!std::isfinite(value.farPlane) || !(value.farPlane > result.nearPlane)) {
            result.farPlane = result.nearPlane + (defaults.farPlane - defaults.nearPlane);
        }

        // valid_camera treats every projection but PERSPECTIVE as orthographic.
        if (value.projection == projection_type::PERSPECTIVE) {
            result.verticalFovRadians = defaults.verticalFovRadians;
            if (std::isfinite(value.verticalFovRadians)) {
                const f32 maxFov = math::PI - CAMERA_FOV_MARGIN_RADIANS;
                result.verticalFovRadians = math::clamp(value.verticalFovRadians, CAMERA_FOV_MARGIN_RADIANS, maxFov);
            }
            return result;
        }
        if (!std::isfinite(value.orthographicHeight) || !(value.orthographicHeight > 0.0f)) {
            result.orthographicHeight = defaults.orthographicHeight;
        }
        return result;
    }

    /// <summary>
    /// The outer cone of a spot light as the light record and its shadow tile both use it: user data
    /// clamped to (0, PI / 2], NaN replaced by the default cone.
    /// </summary>
    [[nodiscard]] f32 spot_outer_cone(const light &value) noexcept {
        if (std::isnan(value.outerConeRadians)) {
            const light defaults = {};
            return defaults.outerConeRadians;
        }
        return math::clamp(value.outerConeRadians, 1.0e-3f, math::HALF_PI);
    }

    /// <summary>
    /// The HLSL-side light record of a scene light.
    /// </summary>
    [[nodiscard]] gpu::light make_gpu_light(const light &value, u32 tileIndex, shadow_filter defaultFilter) noexcept {
        gpu::light record = {};
        record.positionRange = math::vec4(value.position, std::max(value.range, 1.0e-3f));
        f32 cosInner = 0.0f;
        if (value.type == light_type::POINT) {
            const f32 inner = std::isfinite(value.innerRange) ? value.innerRange : 0.0f;
            // Not clamp: a NaN range is user data too, and only a number may be a limit.
            record.directionCosOuter.x = std::min(std::max(inner, 0.0f), record.positionRange.w);
            if (value.attenuation == light_attenuation::SMOOTH) {
                const f32 exponent = std::isfinite(value.falloff) ? value.falloff : 1.0f;
                record.directionCosOuter.y = math::clamp(exponent, 0.1f, 8.0f);
            }
        } else {
            const math::vec3 direction = math::safe_normalize(value.direction, math::vec3(0.0f, -1.0f, 0.0f));
            const f32 outer = spot_outer_cone(value);
            cosInner = std::cos(math::clamp(value.innerConeRadians, 0.0f, outer));
            record.directionCosOuter = math::vec4(direction, std::cos(outer));
        }
        record.colourIntensity = math::vec4(value.colour, std::max(value.intensity, 0.0f));
        record.params = math::vec4(
          cosInner,
          gpu::bits_as_float(static_cast<u32>(value.type)),
          gpu::bits_as_float(tileIndex),
          gpu::bits_as_float(shadow_filter_bits(value.filter, defaultFilter))
        );
        return record;
    }

    // The back buffer's format, or RGBA8_SRGB when the renderer has no swapchain, where it only picks the ImGui and
    // swapchain UI pipelines' format and the back buffer's clear value. Not the engine's swapchain format
    // (rhi_subsystem::swapchain_format, RGBA8_UNORM): the two are separate contracts.
    [[nodiscard]] rhi::texture_format swapchain_format(const rhi::swapchain *swapchain) noexcept {
        return swapchain != nullptr ? swapchain->desc().format : rhi::texture_format::RGBA8_SRGB;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// render_stats

void render_stats::reset() noexcept {
    *this = render_stats();
}

bool render_stats::executed(std::string_view passName) const noexcept {
    return count(passName) > 0;
}

u32 render_stats::count(std::string_view passName) const noexcept {
    u32 total = 0;
    for (const char *name : passNames) {
        if (passName == name) {
            ++total;
        }
    }
    return total;
}

const view_stats *render_stats::view_of(render_target_id target) const noexcept {
    for (const view_stats &view : views) {
        if (view.target == target) {
            return &view;
        }
    }
    return nullptr;
}

/*===========================================================================*/
/*===========================================================================*/
// Construction

renderer::renderer(create_tag) {}

renderer::~renderer() {
    if (mImpl == nullptr) {
        return;
    }
    // Everything recorded must have finished before the handles die (design 5).
    if (mImpl->desc.device != nullptr && !mImpl->lost) {
        mImpl->desc.device->wait_idle();
    }
    for (auto &[key, target] : mImpl->targets) {
        if (target != nullptr && mImpl->resources != nullptr) {
            const render_target::impl &targetState = renderer_access::state(*target);
            if (targetState.colourId.is_valid()) {
                mImpl->resources->unregister_external_texture(targetState.colourId);
            }
        }
    }
    mImpl->targets.clear();
}

core::result<std::unique_ptr<renderer>> renderer::create(const renderer_desc &desc) {
    if (desc.device == nullptr || desc.shaders == nullptr) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "renderer::create: a device and a shader library are required"
        );
    }
    if (desc.device->is_lost()) {
        return device_lost_error();
    }

    // The allocator's quadtree only grants tiles whose edge divides the atlas edge by a power of two,
    // and the allocator, the texture, the tile rectangles and the texel size must agree on one edge.
    const u32 atlasResolution = std::bit_floor(
      std::clamp<u32>(desc.atlasResolution, MIN_ATLAS_RESOLUTION, MAX_ATLAS_RESOLUTION)
    );
    if (atlasResolution != desc.atlasResolution) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "atlasResolution {} is not a power of two in [{}, {}]; using {}",
          desc.atlasResolution,
          MIN_ATLAS_RESOLUTION,
          MAX_ATLAS_RESOLUTION,
          atlasResolution
        );
    }
    std::unique_ptr<renderer> created = std::make_unique<renderer>(create_tag{});
    created->mImpl = std::make_unique<impl>(atlasResolution);
    impl &state = *created->mImpl;
    state.desc = desc;
    state.device = desc.device->native_device();
    state.renderThread = std::this_thread::get_id();
    nvrhi::IDevice &device = *state.device;

    state.commandList = device.createCommandList(nvrhi::CommandListParameters());
    if (state.commandList == nullptr) {
        return core::make_error(renderer_error::RESOURCE_CREATION_FAILED, "the device refused the frame command list");
    }
    CONJURE_TRY_ASSIGN(state.layouts, binding_layouts::create(device));
    CONJURE_TRY_ASSIGN(state.pipelines, pipeline_cache::create(device, *desc.shaders, state.layouts));
    // Anti-aliasing: the configured value, sanitised, in effect until the first frame brings the scene's group, and
    // the multisampled pipelines of the count the device gives for it, created here so a refusal fails creation
    // (R7); other counts are created by render() (step 0).
    anti_aliasing_settings &createdAntiAliasing = state.frameSettings.settings.antiAliasing;
    createdAntiAliasing = desc.antiAliasing;
    const std::string_view clampedField = sanitise(createdAntiAliasing);
    if (state.antiAliasingSanitizeWarning.update(!clampedField.empty())) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "renderer_desc::antiAliasing: {} is out of range and was clamped",
          clampedField
        );
    }
    const u32 createdSampleCount = effective_msaa_sample_count(
      createdAntiAliasing.msaaSampleCount,
      desc.device->capabilities().msaaSampleCounts
    );
    CONJURE_TRY(state.pipelines->ensure_sample_count(createdSampleCount));
    state.framebuffers = std::make_unique<framebuffer_cache>(device);
    state.pool = std::make_unique<transient_pool>(device, state.framebuffers.get());
    state.bindingSets = std::make_unique<binding_set_cache>(device);
    CONJURE_TRY(state.frame.create(device, desc.cascadeResolution, atlasResolution));

    // Samplers of the view sets: comparison (NVRHI compares with Less; shadows.hlsli inverts the
    // result for reverse-Z), linear clamp, point clamp.
    nvrhi::SamplerDesc shadowSampler = {};
    shadowSampler.setAllFilters(true);
    shadowSampler.setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
    shadowSampler.reductionType = nvrhi::SamplerReductionType::Comparison;
    state.shadowSampler = device.createSampler(shadowSampler);
    nvrhi::SamplerDesc linearClamp = {};
    linearClamp.setAllFilters(true);
    linearClamp.setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
    state.linearClampSampler = device.createSampler(linearClamp);
    nvrhi::SamplerDesc pointClamp = {};
    pointClamp.setAllFilters(false);
    pointClamp.setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
    state.pointClampSampler = device.createSampler(pointClamp);
    if (state.shadowSampler == nullptr || state.linearClampSampler == nullptr || state.pointClampSampler == nullptr) {
        return core::make_error(renderer_error::RESOURCE_CREATION_FAILED, "the device refused a view sampler");
    }

    const u32 releaseDelay = desc.swapchain != nullptr ? desc.swapchain->desc().bufferCount + 1 : 3;
    state.commandList->open();
    core::result<std::unique_ptr<gpu_resource_cache>> resources =
      gpu_resource_cache::create(device, state.layouts, *state.commandList, releaseDelay);
    if (!resources.has_value()) {
        state.commandList->close();
        return resources.get_error();
    }
    state.resources = std::move(resources).value();

    // Exposure states start at EV 0 with the "first frame" marker so the adapt pass snaps to the scene.
    for (u32 viewIndex = 0; viewIndex < MAX_VIEWS; ++viewIndex) {
        gpu::exposure_state initial = {};
        initial.exposure = exposure::exposure_from_ev100(0.0f);
        state.commandList->writeBuffer(state.frame.view(viewIndex).exposureState, &initial, sizeof(initial));
    }

    // The split-sum BRDF lookup table, baked once (design R13).
    {
        nvrhi::FramebufferDesc lutFramebuffer = {};
        lutFramebuffer.addColorAttachment(state.frame.brdf_lut());
        nvrhi::IFramebuffer *framebuffer = state.framebuffers->get(lutFramebuffer);
        nvrhi::ITexture *white = state.resources->fallback_texture(material_texture::BASE_COLOUR).texture.Get();
        nvrhi::BindingSetDesc setDesc = {};
        setDesc.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, state.frame.view_constants()));
        setDesc.addItem(nvrhi::BindingSetItem::PushConstants(1, gpu::DRAW_CONSTANTS_SIZE));
        setDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(0, white));
        setDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(1, white));
        setDesc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, state.frame.view(0).exposureState));
        setDesc.addItem(nvrhi::BindingSetItem::Sampler(0, state.linearClampSampler));
        setDesc.addItem(nvrhi::BindingSetItem::Sampler(1, state.pointClampSampler));
        nvrhi::IBindingSet *set = state.bindingSets->get(state.layouts.fullscreen, setDesc);
        if (framebuffer == nullptr || set == nullptr) {
            state.commandList->close();
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "the device refused the BRDF LUT framebuffer"
            );
        }
        const gpu::view_constants constants = {};
        state.commandList->writeBuffer(state.frame.view_constants(), &constants, sizeof(constants));
        nvrhi::GraphicsState graphics = {};
        graphics.pipeline = state.pipelines->graphics(graphics_variant::BRDF_LUT);
        graphics.framebuffer = framebuffer;
        graphics.viewport.addViewportAndScissorRect(
          nvrhi::Viewport(static_cast<f32>(BRDF_LUT_SIZE), static_cast<f32>(BRDF_LUT_SIZE))
        );
        graphics.addBindingSet(set);
        state.commandList->setGraphicsState(graphics);
        const gpu::draw_constants push = {};
        state.commandList->setPushConstants(&push, sizeof(push));
        nvrhi::DrawArguments arguments = {};
        arguments.vertexCount = 3;
        state.commandList->draw(arguments);
    }
    state.commandList->close();
    nvrhi::ICommandList *initialList = state.commandList.Get();
    device.executeCommandLists(&initialList, 1);

    if (desc.swapchain != nullptr) {
        const rhi::texture_format backBufferFormat = swapchain_format(desc.swapchain);
        CONJURE_TRY(state.pipelines->blit(backBufferFormat));
        // The game UI's pipeline where UI can draw into the back buffer (docs/design/19_ui_system.md 13.3).
        if (ui_target_is_display_referred(backBufferFormat)) {
            CONJURE_TRY(state.pipelines->ui(backBufferFormat));
        }
        // The back-buffer clear through a render pass, for back buffers that cannot be transfer destinations.
        // Built for every swapchain: the capability is read each frame, and a Vulkan resize may change it.
        CONJURE_TRY_ASSIGN(state.backBufferClearPipeline, state.pipelines->clear(backBufferFormat));
        nvrhi::BindingSetDesc clearBindings = {};
        clearBindings.addItem(nvrhi::BindingSetItem::PushConstants(1, gpu::DRAW_CONSTANTS_SIZE));
        state.backBufferClearBindings = device.createBindingSet(clearBindings, state.layouts.clear);
        if (state.backBufferClearBindings == nullptr) {
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "the device refused the binding set of the back-buffer clear"
            );
        }
    }

    if (CONJURE_DEV_TOOLS_ENABLED && desc.device->capabilities().timerQueries) {
        state.timers = std::make_unique<timer_ring>(device);
    }
    for (nvrhi::EventQueryHandle &event : state.frameEvents) {
        event = device.createEventQuery();
        if (event == nullptr) {
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "the device refused the event queries that bound the frames in flight"
            );
        }
    }

    // Pass objects (one per graph row, cascades and bloom mips enumerated).
    pass_shared &shared = state.shared;
    shared.device = state.device;
    shared.pipelines = state.pipelines.get();
    shared.resources = state.resources.get();
    shared.frame = &state.frame;
    shared.bindingSets = state.bindingSets.get();
    shared.layouts = &state.layouts;
    shared.shadowSampler = state.shadowSampler;
    shared.linearClampSampler = state.linearClampSampler;
    shared.pointClampSampler = state.pointClampSampler;
    for (u32 cascade = 0; cascade < MAX_SHADOW_CASCADES; ++cascade) {
        state.cascadePasses[cascade] = std::make_unique<shadow_cascade_pass>(shared, cascade);
    }
    state.atlasPass = std::make_unique<shadow_atlas_pass>(shared);
    state.prepass = std::make_unique<depth_prepass>(shared);
    state.msaaDepthResolve = std::make_unique<msaa_depth_resolve_pass>(shared);
    state.lightCull = std::make_unique<light_cull_pass>(shared);
    state.ssao = std::make_unique<ssao_gtao_pass>(shared);
    state.ssaoBlurH = std::make_unique<ssao_blur_pass>(shared, false);
    state.ssaoBlurV = std::make_unique<ssao_blur_pass>(shared, true);
    state.forwardOpaque = std::make_unique<forward_pass>(shared, false);
    state.skybox = std::make_unique<skybox_pass>(shared);
    state.forwardBlend = std::make_unique<forward_pass>(shared, true);
    state.worldSprites = std::make_unique<sprite_pass>(shared, sprite_space::WORLD);
    state.debugDraw = std::make_unique<debug_draw_pass>(shared);
    state.msaaHdrResolve = std::make_unique<msaa_hdr_resolve_pass>(shared);
    state.exposureHistogram = std::make_unique<exposure_histogram_pass>(shared);
    state.exposureAdapt = std::make_unique<exposure_adapt_pass>(shared);
    for (u32 mip = 0; mip < BLOOM_MIP_COUNT; ++mip) {
        state.bloomDown[mip] = std::make_unique<bloom_down_pass>(shared, mip);
    }
    for (u32 mip = 0; mip + 1 < BLOOM_MIP_COUNT; ++mip) {
        state.bloomUp[mip] = std::make_unique<bloom_up_pass>(shared, mip);
    }
    state.tonemap = std::make_unique<tonemap_pass>(shared);
    state.fxaa = std::make_unique<fxaa_pass>(shared);
    state.selectionMask = std::make_unique<selection_mask_pass>(shared);
    state.selectionEdge = std::make_unique<selection_edge_pass>(shared);
    state.screenSprites = std::make_unique<sprite_pass>(shared, sprite_space::SCREEN);
    state.blit = std::make_unique<blit_pass>(shared);
    state.ui = std::make_unique<ui_pass>(shared);

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    if (desc.enableImGui && desc.swapchain != nullptr) {
        gpu_resource_cache *cache = state.resources.get();
        imgui_texture_resolver resolver = [cache](gpu_texture_id id) -> imgui_sampled_texture {
            if (!cache->is_texture_ready(id)) {
                return {};
            }
            const gpu_texture &mirror = cache->resolve_texture(id);
            return {mirror.texture.Get(), mirror.filter};
        };
        CONJURE_TRY_ASSIGN(
          state.imgui,
          imgui_renderer::create(*desc.device, *desc.shaders, swapchain_format(desc.swapchain), std::move(resolver))
        );
    }
#endif

    desc.device->run_garbage_collection();
    CONJURE_LOG_INFO(
      LOG_RENDERER,
      "renderer created on {} ({} pipelines, cascades {}^2, atlas {}^2, {})",
      rhi::to_string(desc.device->backend()),
      state.pipelines->pipeline_count(),
      state.frame.cascade_resolution(),
      state.frame.atlas_resolution(),
      desc.swapchain != nullptr ? "swapchain" : "headless"
    );
    return created;
}

/*===========================================================================*/
/*===========================================================================*/
// Uploads and lookups

gpu_mesh_id renderer::upload_mesh(const assets::asset_id &id, const mesh_asset &mesh) {
    return mImpl->resources->enqueue_mesh(id, mesh);
}

gpu_texture_id renderer::upload_texture(const assets::asset_id &id, const texture_asset &texture) {
    return mImpl->resources->enqueue_texture(id, texture);
}

gpu_material_id renderer::upload_material(const assets::asset_id &id, const material_asset &material) {
    return mImpl->resources->enqueue_material(id, material);
}

void renderer::preview_material(const assets::asset_id &id, const material_desc &values) {
    mImpl->resources->preview_material(id, values);
}

gpu_environment_id renderer::upload_environment(const assets::asset_id &id, const environment_asset &env) {
    return mImpl->resources->enqueue_environment(id, env);
}

gpu_texture_id renderer::upload_glyph_page(
  const assets::asset_id &id,
  u32 width,
  u32 height,
  std::span<const std::byte> pixels
) {
    const bool sized = width > 0 && height > 0 && width <= texture_asset::MAX_DIMENSION
      && height <= texture_asset::MAX_DIMENSION;
    if (!sized || pixels.size() != usize{width} * height) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "upload_glyph_page: a {} x {} page of {} bytes is refused (each side 1 to {}, one byte per pixel)",
          width,
          height,
          pixels.size(),
          texture_asset::MAX_DIMENSION
        );
        return gpu_texture_id();
    }
    return mImpl->resources->enqueue_glyph_page(id, width, height, pixels);
}

// The release_* calls never read frameIndex, which render() increments on the render thread: the cache buries at the
// frame of its last flush, under its own mutex (code sweep F373).

void renderer::release_mesh(gpu_mesh_id id) {
    mImpl->resources->release_mesh(id);
}

void renderer::release_texture(gpu_texture_id id) {
    mImpl->resources->release_texture(id);
}

void renderer::release_material(gpu_material_id id) {
    mImpl->resources->release_material(id);
}

void renderer::release_environment(gpu_environment_id id) {
    mImpl->resources->release_environment(id);
}

gpu_mesh_id renderer::find_mesh(const assets::asset_id &id) const noexcept {
    return mImpl->resources->find_mesh(id);
}

gpu_texture_id renderer::find_texture(const assets::asset_id &id) const noexcept {
    return mImpl->resources->find_texture(id);
}

gpu_material_id renderer::find_material(const assets::asset_id &id) const noexcept {
    return mImpl->resources->find_material(id);
}

gpu_environment_id renderer::find_environment(const assets::asset_id &id) const noexcept {
    return mImpl->resources->find_environment(id);
}

upload_state renderer::mesh_upload(const assets::asset_id &id) const noexcept {
    return mImpl->resources->mesh_upload(id);
}

upload_state renderer::material_upload(const assets::asset_id &id) const noexcept {
    return mImpl->resources->material_upload(id);
}

bool renderer::is_texture_ready(gpu_texture_id id) const noexcept {
    return mImpl->resources->is_texture_ready(id);
}

/*===========================================================================*/
/*===========================================================================*/
// Render targets

core::result<render_target_id> renderer::create_render_target(const render_target_desc &desc) {
    if (desc.size.x == 0 || desc.size.y == 0) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "create_render_target: zero size");
    }
    if (!is_render_target_colour_format(desc.colourFormat)) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "create_render_target: {} is not a render target colour format",
          rhi::to_string(desc.colourFormat)
        );
    }
    if (mImpl->lost) {
        return device_lost_error();
    }
    CONJURE_TRY(mImpl->pipelines->blit(desc.colourFormat));
    if (ui_target_is_display_referred(desc.colourFormat)) {
        CONJURE_TRY(mImpl->pipelines->ui(desc.colourFormat));
    }

    std::unique_ptr<render_target> target = std::make_unique<render_target>();
    render_target::impl &targetState = renderer_access::state(*target);
    targetState.desc = desc;
    nvrhi::TextureDesc colour = {};
    colour.width = desc.size.x;
    colour.height = desc.size.y;
    colour.format = rhi::to_nvrhi_format(desc.colourFormat);
    colour.debugName = "render_target.colour";
    colour.isRenderTarget = true;
    colour.isShaderResource = true;
    colour.initialState = nvrhi::ResourceStates::ShaderResource;
    colour.keepInitialState = true;
    colour.useClearValue = true;
    colour.clearValue = nvrhi::Color(
      OPAQUE_BLACK.x,
      OPAQUE_BLACK.y,
      OPAQUE_BLACK.z,
      OPAQUE_BLACK.w
    );
    targetState.colour = mImpl->device->createTexture(colour);
    if (targetState.colour == nullptr) {
        return core::make_error(
          renderer_error::RESOURCE_CREATION_FAILED,
          "the device refused the render target colour texture"
        );
    }
    if (desc.withDepth) {
        nvrhi::TextureDesc depth = {};
        depth.width = desc.size.x;
        depth.height = desc.size.y;
        depth.format = nvrhi::Format::D32;
        depth.debugName = "render_target.depth";
        depth.isRenderTarget = true;
        depth.isShaderResource = true;
        depth.initialState = nvrhi::ResourceStates::ShaderResource;
        depth.keepInitialState = true;
        depth.useClearValue = true;
        depth.clearValue = nvrhi::Color(0.0f);
        targetState.depth = mImpl->device->createTexture(depth);
        if (targetState.depth == nullptr) {
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "the device refused the render target depth texture"
            );
        }
    }
    targetState.colourId = mImpl->resources->register_external_texture(
      targetState.colour.Get(),
      desc.colourFormat,
      desc.size.x,
      desc.size.y
    );
    return mImpl->targets.emplace(std::move(target));
}

core::result<void> renderer::resize_render_target(render_target_id id, math::uvec2 size) {
    std::unique_ptr<render_target> *slot = mImpl->targets.find(id);
    if (slot == nullptr || *slot == nullptr) {
        return core::make_error(core::error_code::NOT_FOUND, "resize_render_target: unknown target");
    }
    if (size.x == 0 || size.y == 0) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "resize_render_target: zero size");
    }
    render_target::impl &targetState = renderer_access::state(**slot);
    render_target_desc desc = targetState.desc;
    desc.size = size;
    // Build the replacement first so a refusal leaves the old target intact.
    core::result<render_target_id> replacement = create_render_target(desc);
    if (!replacement.has_value()) {
        return replacement.get_error();
    }
    std::unique_ptr<render_target> *created = mImpl->targets.find(replacement.value());
    if (!mImpl->lost) {
        mImpl->desc.device->wait_idle();
    }
    mImpl->framebuffers->remove_texture(targetState.colour.Get());
    if (targetState.depth != nullptr) {
        mImpl->framebuffers->remove_texture(targetState.depth.Get());
    }
    // The target keeps its colour id, so an ImGui handle or a sprite holding it follows the new texture
    // (both resolve the id every frame); the replacement's own id is the one retired.
    render_target::impl &createdState = renderer_access::state(**created);
    const gpu_texture_id colourId = targetState.colourId;
    const bool replaced = mImpl->resources->replace_external_texture(
      colourId,
      createdState.colour.Get(),
      desc.colourFormat,
      size.x,
      size.y
    );
    CONJURE_VERIFY(replaced, "resize_render_target: the target's colour id is not registered");
    mImpl->resources->unregister_external_texture(createdState.colourId);
    targetState = std::move(createdState);
    targetState.colourId = colourId;
    createdState = render_target::impl();
    static_cast<void>(mImpl->targets.erase(replacement.value()));
    return core::result<void>();
}

void renderer::destroy_render_target(render_target_id id) {
    std::unique_ptr<render_target> *slot = mImpl->targets.find(id);
    if (slot == nullptr || *slot == nullptr) {
        return;
    }
    render_target::impl &targetState = renderer_access::state(**slot);
    if (!mImpl->lost) {
        mImpl->desc.device->wait_idle();
    }
    mImpl->framebuffers->remove_texture(targetState.colour.Get());
    if (targetState.depth != nullptr) {
        mImpl->framebuffers->remove_texture(targetState.depth.Get());
    }
    mImpl->resources->unregister_external_texture(targetState.colourId);
    mImpl->exposureHistory.forget(id);
    static_cast<void>(mImpl->targets.erase(id));
}

render_target *renderer::get_render_target(render_target_id id) noexcept {
    std::unique_ptr<render_target> *slot = mImpl->targets.find(id);
    return slot == nullptr ? nullptr : slot->get();
}

/*===========================================================================*/
/*===========================================================================*/
// Extraction

render_scene &renderer::begin_extract() {
    return mImpl->pair.begin_extract();
}

void renderer::end_extract() {
    impl &state = *mImpl;
    // The submitted views join the scene after its own cameras, in submission order, and are forgotten: a
    // view is rendered for exactly one frame per submit_view().
    if (!state.submittedViews.empty()) {
        render_scene &scene = state.pair.write();
        scene.views.insert(scene.views.end(), state.submittedViews.begin(), state.submittedViews.end());
        state.submittedViews.clear();
    }
    state.pair.end_extract();
}

void renderer::forget_camera_exposure(u64 camera) noexcept {
    CONJURE_ASSERT(mImpl->renderThread == std::this_thread::get_id(), "forget_camera_exposure from a foreign thread");
    if (camera != 0) {
        mImpl->exposureHistory.forget(camera);
    }
}

void renderer::submit_view(const render_view &view) {
    impl &state = *mImpl;
    CONJURE_ASSERT(state.renderThread == std::this_thread::get_id(), "renderer::submit_view from a foreign thread");
    state.submittedViews.push_back(view);
}

u32 renderer::submitted_view_count() const noexcept {
    return static_cast<u32>(mImpl->submittedViews.size());
}

std::span<const render_view> renderer::submitted_views() const noexcept {
    return mImpl->submittedViews;
}

std::span<render_view> renderer::submitted_views() noexcept {
    return mImpl->submittedViews;
}

core::result<void> renderer::render_frame() {
    return render(mImpl->pair.read());
}

/*===========================================================================*/
/*===========================================================================*/
// Frame

namespace {

    void append_region_instances(
      renderer_state &state,
      draw_region &region,
      std::span<const draw_item> items,
      std::span<const draw_batch> batches,
      const render_scene &scene
    ) {
        region.firstInstance = static_cast<u32>(state.instanceData.size());
        region.instanceCount = static_cast<u32>(items.size());
        state.instanceData.resize(state.instanceData.size() + items.size());
        gpu::instance *destination = state.instanceData.data() + region.firstInstance;
        const auto fill = [&scene, items, destination](usize begin, usize end) {
            for (usize index = begin; index < end; ++index) {
                const mesh_instance &source = scene.meshes[items[index].instanceIndex];
                const u32 flags = (source.receivesShadows ? gpu::INSTANCE_FLAG_RECEIVES_SHADOWS : 0u) |
                  (items[index].mirrored ? gpu::INSTANCE_FLAG_MIRRORED : 0u);
                destination[index] = gpu::make_instance(source.worldFromLocal, source.entityId, flags, source.colour);
            }
        };
        core::jobs::job_system *jobs = state.desc.jobs;
        if (jobs != nullptr && jobs->worker_count() > 0 && items.size() > PARALLEL_FILL_THRESHOLD) {
            core::jobs::parallel_for_range(*jobs, items.size(), PARALLEL_FILL_GRAIN, fill);
        } else {
            fill(0, items.size());
        }
        region.batches.assign(batches.begin(), batches.end());
        region.meshes.clear();
        region.materials.clear();
        for (const draw_batch &batch : batches) {
            const draw_item &first = items[batch.firstItem];
            const mesh_instance &source = scene.meshes[first.instanceIndex];
            const gpu_mesh &mesh = state.resources->resolve_mesh(source.mesh);
            const u32 slot = std::min<u32>(first.materialSlot, MAX_MATERIAL_SLOTS - 1);
            const gpu_material &material = state.resources->resolve_material(source.materials[slot]);
            region.meshes.push_back(&mesh);
            region.materials.push_back(&material);
        }
    }

    /// <summary>
    /// Fills a region from the visible instances: one item per submesh, sorted and batched.
    /// </summary>
    void build_region(
      renderer_state &state,
      draw_region &region,
      std::span<const u32> visibleInstances,
      const render_scene &scene,
      const math::mat4 &viewFromWorld,
      f32 farPlane,
      bool shadowsOnly,
      u32 *opaqueBatchCount
    ) {
        draw_list_builder &builder = state.drawLists;
        builder.clear();
        for (const u32 instanceIndex : visibleInstances) {
            const mesh_instance &source = scene.meshes[instanceIndex];
            const gpu_mesh &mesh = state.resources->resolve_mesh(source.mesh);
            const bool meshLive = &mesh != &state.resources->fallback_mesh();
            // cull_instances rejects invalid bounds (box_intersects), so every visible instance has valid ones.
            CONJURE_ASSERT(source.worldBounds.is_valid(), "build_region: a visible instance has invalid bounds");
            const math::vec3 centre = source.worldBounds.center();
            const f32 viewDepth = -(viewFromWorld * math::vec4(centre, 1.0f)).z;
            for (u32 submeshIndex = 0; submeshIndex < mesh.submeshes.size(); ++submeshIndex) {
                const submesh &part = mesh.submeshes[submeshIndex];
                const u32 slot = std::min<u32>(part.materialSlot, MAX_MATERIAL_SLOTS - 1);
                const gpu_material_id materialId = source.materials[slot];
                const gpu_material &material = state.resources->resolve_material(materialId);
                draw_item item = {};
                item.instanceIndex = instanceIndex;
                item.submesh = submeshIndex;
                item.materialSlot = slot;
                // Batches key on the slot index alone, and a released id frees its slot at once: a stale
                // id and the live id that reuses its slot would merge into one batch. Every id that
                // resolves to the fallback (stale, unknown, pending or failed) shares the fallback's key
                // instead, and an empty slot (the null id, the default material, #261) has a key of its own,
                // so it never batches with the live material of index 0.
                item.meshIndex = meshLive ? source.mesh.index : MAX_DRAW_KEY_INDEX;
                item.materialIndex = MAX_DRAW_KEY_INDEX;
                if (&material == &state.resources->default_material()) {
                    item.materialIndex = DEFAULT_MATERIAL_DRAW_KEY_INDEX;
                } else if (&material != &state.resources->fallback_material()) {
                    CONJURE_ASSERT(
                      materialId.index < DEFAULT_MATERIAL_DRAW_KEY_INDEX,
                      "build_region: a live material index reaches the default material's draw key"
                    );
                    if (materialId.index < DEFAULT_MATERIAL_DRAW_KEY_INDEX) {
                        item.materialIndex = materialId.index;
                    }
                }
                item.variant = variant_of(material.alphaMode);
                item.doubleSided = material.doubleSided;
                item.mirrored = state.meshMirrored[instanceIndex] != 0;
                item.layer = 0;
                if (shadowsOnly && item.variant == draw_variant::BLENDED) {
                    continue;
                }
                builder.add(item, viewDepth, farPlane, source.entityId);
            }
        }
        builder.build();
        append_region_instances(state, region, builder.items(), builder.batches(), scene);
        if (opaqueBatchCount != nullptr) {
            u32 opaque = 0;
            for (const draw_batch &batch : region.batches) {
                if (batch.variant != draw_variant::BLENDED) {
                    ++opaque;
                }
            }
            *opaqueBatchCount = opaque;
        }
    }

    /// <summary>
    /// True when the view itself asks for shadows: neither SKIP_SHADOWS nor a debug mode (which draws without
    /// shadows, as SKIP_SHADOWS). Only such a view adds to the atlas's shared mask or has an atlas content key;
    /// it draws with shadows when the frame's shadow group is enabled too (prepare_view).
    /// </summary>
    [[nodiscard]] bool shadowing_view(const render_view &view) noexcept {
        return !has_flag(view.flags, view_flags::SKIP_SHADOWS) && view.debugMode == view_debug_mode::NONE;
    }

    /// <summary>
    /// The atlas content key of a shadowing view: its caster mask (its own layerMask with ISOLATED_SHADOWS,
    /// else the frame's shared mask) ANDed with atlasCasterLayers, the layers that hold shadow-casting meshes
    /// when prepare_frame scanned them, else ~0u (fewer than two shadowing views, or no isolated mask that
    /// differs from the shared one), which leaves the caster mask whole. Two views with the same key cull the
    /// same casters into every atlas tile, since a caster's mask lies inside those layers.
    /// </summary>
    [[nodiscard]] u32 atlas_content_key(const renderer_state &state, const render_view &view) noexcept {
        const u32 casterMask = has_flag(view.flags, view_flags::ISOLATED_SHADOWS) ? view.layerMask
                                                                                    : state.atlasSharedMask;
        return casterMask & state.atlasCasterLayers;
    }

    /// <summary>
    /// The OR of the layer masks of the meshes that cast shadows, stopping early once every layer is in it.
    /// </summary>
    [[nodiscard]] u32 caster_layers(std::span<const mesh_instance> meshes) noexcept {
        u32 layers = 0;
        for (const mesh_instance &instance : meshes) {
            if (!instance.castsShadows) {
                continue;
            }
            layers |= instance.layerMask;
            if (layers == ~0u) {
                break;
            }
        }
        return layers;
    }

    /// <summary>
    /// The candidates whose mesh lies on a layer of 'layerMask', in candidate order, into 'out' (cleared first,
    /// keeps its capacity). Candidates culled for a tile with a mask that contains 'layerMask' filter to exactly
    /// what cull_instances gives for that tile with 'layerMask', in the same ascending order.
    /// </summary>
    void filter_candidates(
      std::span<const mesh_instance> meshes,
      std::span<const u32> candidates,
      u32 layerMask,
      std::vector<u32> &out
    ) {
        out.clear();
        for (const u32 index : candidates) {
            if ((meshes[index].layerMask & layerMask) != 0) {
                out.push_back(index);
            }
        }
    }
}

namespace {

void prepare_view(renderer_state &state, frame_view_state &stateOfView, const render_scene &scene);
void prepare_ui_only_views(renderer_state &state, const render_scene &scene, nvrhi::ITexture *backBuffer);
void prepare_ui_lists(renderer_state &state, const render_scene &scene);
bool record_colour_clear(renderer_state &state, nvrhi::ITexture *texture, const math::vec4 &value, bool transferable);
void clear_target_to_black(renderer_state &state, const frame_view_state &stateOfView);

/// <summary>
/// Copies the scene's settings groups into the frame's (renderer_state::frameSettings) and sanitises each one
/// once, so every view of the frame reads the same clamped values and a group out of its range logs one
/// WARN when that starts, however many views render it (R19). render() calls it before step 0, which reads the
/// anti-aliasing group (anti-aliasing design 2.5).
/// </summary>
void prepare_frame_settings(renderer_state &state, const render_scene &scene) {
    static_assert(static_cast<usize>(render_settings_group::COUNT) == 4, "a new settings group is sanitised here");
    frame_settings &frameSettings = state.frameSettings;
    frameSettings.settings.postProcess = scene.postProcess;
    frameSettings.settings.shadows = scene.shadows;
    frameSettings.settings.ssao = scene.ssao;
    frameSettings.settings.antiAliasing = scene.antiAliasing;
    // Indexed by render_settings_group; a braced list is evaluated in order.
    const std::array<std::string_view, static_cast<usize>(render_settings_group::COUNT)> clampedFields = {
      sanitise(frameSettings.settings.postProcess),
      sanitise(frameSettings.settings.shadows),
      sanitise(frameSettings.settings.ssao),
      sanitise(frameSettings.settings.antiAliasing),
    };
    for (usize group = 0; group < clampedFields.size(); ++group) {
        const bool clamped = !clampedFields[group].empty();
        if (clamped) {
            ++state.stats.settingsClamped;
        }
        if (frameSettings.sceneClampWarnings[group].update(clamped)) {
            CONJURE_LOG_WARN(
              LOG_RENDERER,
              "scene {} settings: {} is out of range and was clamped (logged once until the group is in range, "
              "render_stats::settingsClamped counts every frame)",
              to_string(static_cast<render_settings_group>(group)),
              clampedFields[group]
            );
        }
    }
}

/// <summary>
/// Counts a view's override group that sanitise changed ('clampedField' is the field it names, or empty) and
/// logs one WARN per view index and group when that starts.
/// </summary>
void report_view_settings_clamp(
  renderer_state &state,
  view_warn_latch &latch,
  u32 viewIndex,
  render_settings_group group,
  std::string_view clampedField
) {
    const bool clamped = !clampedField.empty();
    if (clamped) {
        ++state.stats.settingsClamped;
    }
    if (latch.update(viewIndex, clamped)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "view {}: {} override: {} is out of range and was clamped (logged once until the view at this index "
          "overrides the group in range, render_stats::settingsClamped counts every frame)",
          viewIndex,
          to_string(group),
          clampedField
        );
    }
}

/// <summary>
/// The post-process and SSAO groups a view renders with: the frame's sanitised groups, with each group the
/// view names in settingsOverride replaced by the view's own and sanitised. A group the view does not
/// override counts as in range for its latch.
/// </summary>
[[nodiscard]] view_render_settings resolve_view_settings(
  renderer_state &state,
  const render_scene &scene,
  const render_view &view,
  u32 viewIndex
) {
    frame_settings &frameSettings = state.frameSettings;
    view_render_settings settings = effective_view_settings(
      frameSettings.settings.postProcess,
      frameSettings.settings.ssao,
      view,
      scene.regions
    );
    std::string_view postProcessField = {};
    if (has_flag(view.settingsOverride, view_settings_override_flags::POST_PROCESS)) {
        postProcessField = sanitise(settings.postProcess);
    }
    std::string_view ssaoField = {};
    if (has_flag(view.settingsOverride, view_settings_override_flags::SSAO)) {
        ssaoField = sanitise(settings.ssao);
    }
    report_view_settings_clamp(
      state,
      frameSettings.viewPostProcessClampWarning,
      viewIndex,
      render_settings_group::POST_PROCESS,
      postProcessField
    );
    report_view_settings_clamp(
      state,
      frameSettings.viewSsaoClampWarning,
      viewIndex,
      render_settings_group::SSAO,
      ssaoField
    );
    return settings;
}

// Prepare all cameras first. The shared sprite vertices stay at zero, but each view can add
// a list of indices for the world sprites it draws. Particle indices follow all of those lists.
void upload_sprites(renderer_state &state, const render_scene &scene) {
    const auto points_for = [&](const render_view &view) {
        const std::span<const particle> points = view.particlePreview ? *view.particlePreview : scene.particles;
        return points.first(std::min<usize>(points.size(), MAX_WORLD_PARTICLES));
    };
    u32 particleCount = 0;
    for (const auto &prepared : state.prepared_views()) {
        particleCount += static_cast<u32>(points_for(*prepared.view).size());
    }
    const auto vertices = state.sprites.vertices();
    const auto indices = state.spriteIndices.empty() ? state.sprites.indices()
      : std::span<const u32>(state.spriteIndices);
    const u32 vertexCount = static_cast<u32>(vertices.size());
    const u32 indexCount = static_cast<u32>(indices.size());
    // Reserve the particle ranges first. Ribbon indices start after them, even if culling
    // leaves holes. A failure to grow for ribbons must not cost any sprites or particles.
    u32 firstVertex = vertexCount + particleCount * 4;
    u32 firstIndex = indexCount + particleCount * 6;
    bool uploaded = false;
    if (!scene.ribbons.empty()) {
        usize endVertex = firstVertex;
        usize endIndex = firstIndex;
        for (auto &prepared : state.prepared_views()) {
            prepared.ribbons.build(scene, prepared);
            endVertex += prepared.ribbons.vertices().size();
            endIndex += prepared.ribbons.indices().size();
        }
        if (endIndex > firstIndex && endVertex <= std::numeric_limits<u32>::max() / sizeof(sprite_vertex) &&
            endIndex <= std::numeric_limits<u32>::max() / sizeof(u32) &&
            state.frame.ensure_sprite_capacity(static_cast<u32>(endVertex), static_cast<u32>(endIndex))) {
            for (auto &prepared : state.prepared_views()) {
                auto &batch = prepared.ribbons;
                if (batch.indices().empty()) {
                    continue;
                }
                state.commandList->writeBuffer(
                  state.frame.sprite_vertices(), batch.vertices().data(), batch.vertices().size_bytes(),
                  firstVertex * sizeof(sprite_vertex)
                );
                state.commandList->writeBuffer(
                  state.frame.sprite_indices(), batch.indices().data(), batch.indices().size_bytes(),
                  firstIndex * sizeof(u32)
                );
                batch.merge(prepared, scene, state.sprites, indices, firstVertex, firstIndex);
                prepared.hasRibbons = true;
                firstVertex += static_cast<u32>(batch.vertices().size());
                firstIndex += static_cast<u32>(batch.indices().size());
            }
            uploaded = true;
        }
    }
    const bool ready = uploaded || (particleCount > 0 && state.frame.ensure_sprite_capacity(firstVertex, firstIndex));
    if (vertexCount > 0) {
        if (!ready && !state.frame.ensure_sprite_capacity(vertexCount, indexCount)) {
            // Neither the colour passes nor the selection mask can use last frame's streams.
            for (auto &prepared : state.prepared_views()) {
                prepared.worldSprites = false;
                prepared.screenSprites = false;
                prepared.selection.sprites.clear();
                if (prepared.selection.meshes.batches.empty()) {
                    prepared.selection.bounds = {};
                }
            }
            return;
        }
        state.commandList->writeBuffer(state.frame.sprite_vertices(), vertices.data(), vertices.size_bytes());
        state.commandList->writeBuffer(state.frame.sprite_indices(), indices.data(), indices.size_bytes());
    }
    if (!ready || particleCount == 0) {
        return;
    }
    u32 firstQuad = state.sprites.sprite_count();
    const u32 extraIndices = indexCount - firstQuad * 6;
    for (auto &stateOfView : state.prepared_views()) {
        const render_view &view = *stateOfView.view;
        const auto points = points_for(view);
        if (!points.empty()) {
            const particle_group preview = {view.particlePreviewBounds, static_cast<u32>(points.size())};
            const std::span<const particle_group> groups = view.particlePreview ?
              std::span<const particle_group>(&preview, 1) : std::span<const particle_group>(scene.particleGroups);
            for (const bool additive : {false, true}) {
                const auto &batch = state.particles.build(
                  points, view.viewFromWorld, additive, &stateOfView.frustum, groups, stateOfView.farLimit
                );
                if (batch.sprite_count() != 0) {
                    state.commandList->writeBuffer(
                      state.frame.sprite_vertices(), batch.vertices().data(), batch.vertices().size_bytes(),
                      firstQuad * 4 * sizeof(sprite_vertex)
                    );
                    state.commandList->writeBuffer(
                      state.frame.sprite_indices(), batch.indices().data(), batch.indices().size_bytes(),
                      (firstQuad * 6 + extraIndices) * sizeof(u32)
                    );
                    state.particles.append_runs(stateOfView.particleDraws, firstQuad, additive, extraIndices);
                    firstQuad += batch.sprite_count();
                    stateOfView.worldSprites = true;
                }
            }
            // Both blend passes use the same group bounds.
            state.stats.particleGroupsCulled += state.particles.groups_culled();
        }
    }
}

[[nodiscard]] u64 exposure_camera(const render_view &view) noexcept {
    return view.exposureCamera != 0 ? view.exposureCamera : view.poseCamera;
}

void prepare_frame(
  renderer_state &state,
  const render_scene &scene,
  nvrhi::ITexture *backBuffer,
  const skylight_resources *preparedSky
) {
    state.preparedViewCount = 0;
    state.instanceData.clear();
    state.atlasTileData.clear();
    state.lightTileBase.assign(scene.lights.size(), INVALID_INDEX);

    // Views beyond the budget are dropped. The WARN is logged when the overflow starts and not again
    // until a frame within the budget has re-armed it, however the count moves in between (R19);
    // render_stats::viewsSkipped has this frame's count.
    const u32 viewCount = static_cast<u32>(std::min<usize>(scene.views.size(), MAX_VIEWS));
    const u32 viewOverflow = static_cast<u32>(scene.views.size()) - viewCount;
    if (state.viewOverflowWarning.update(viewOverflow > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{} views exceed MAX_VIEWS ({}); the last {} are skipped (logged once until a frame is within the "
          "limit, render_stats::viewsSkipped counts every frame)",
          scene.views.size(),
          MAX_VIEWS,
          viewOverflow
        );
    }
    state.stats.viewsSkipped += viewOverflow;

    // Sprites and debug lines are shared by every view: one upload each, that of the sprites once every view is
    // prepared. The batcher warns about its own overflow by the same rule; the count of this frame goes into the
    // statistics.
    state.sprites.build(scene.sprites);
    state.spriteIndices.clear();
    state.stats.spritesDropped = state.sprites.dropped_count();
    bool worldSprites = false;
    bool screenSprites = false;
    for (const sprite_run &run : state.sprites.runs()) {
        worldSprites = worldSprites || run.space == sprite_space::WORLD;
        screenSprites = screenSprites || run.space == sprite_space::SCREEN;
    }
    const std::span<const debug_vertex> depthTested = scene.debugDraw.depth_tested();
    const std::span<const debug_vertex> overlay = scene.debugDraw.overlay();
    const u32 debugVertexCount = static_cast<u32>(depthTested.size() + overlay.size());
    if (debugVertexCount > 0 && state.frame.ensure_debug_capacity(debugVertexCount)) {
        if (!depthTested.empty()) {
            state.commandList->writeBuffer(
              state.frame.debug_vertices(),
              depthTested.data(),
              depthTested.size_bytes(),
              0
            );
        }
        if (!overlay.empty()) {
            state.commandList->writeBuffer(
              state.frame.debug_vertices(),
              overlay.data(),
              overlay.size_bytes(),
              depthTested.size_bytes()
            );
        }
    }

    // Shadow atlas: one texture, its tiles allocated scene-wide with importance measured from the first
    // view's camera. A shadowing view (no SKIP_SHADOWS, no debug mode) without ISOLATED_SHADOWS takes its
    // local-light casters from the shared mask, the union of the layer masks of those views, so its shadows
    // do not depend on the view order: it sees at least its own casters' shadows, possibly also those of
    // casters on layers it does not render itself. An isolated view takes them from its own layerMask, as
    // its cascades do, and stays out of the union. The atlas content is keyed by the caster mask ANDed with
    // the layers that hold casting meshes (atlas_content_key). Those layers are scanned only when the frame
    // has two or more shadowing views and an isolated mask differs from the shared one: raw-equal masks give
    // equal keys anyway, and a lone shadowing view has the only key, under which ~0u culls the same casters
    // as the scanned layers would (so a lone isolated view, such as an editor Scene view over all layers, pays
    // no scan). prepare_view re-renders the atlas in each view whose key differs from what it holds. A frame
    // with more than one key caches the per-tile candidates of its first render under the union of the keys,
    // which later renders filter.
    const shadow_settings &shadowSettings = state.frameSettings.settings.shadows;
    const math::vec3 primaryCamera = viewCount > 0 ? scene.views[0].cameraPosition : math::vec3(0.0f);
    state.atlasRequests.clear();
    state.atlasRequestLights.clear();
    state.atlasKeyOccurrences.clear();
    state.atlasSharedMask = 0;
    state.atlasCasterLayers = ~0u;
    state.atlasContentKey = 0;
    state.atlasContentValid = false;
    state.atlasMultiKey = false;
    state.atlasCandidateMask = 0;
    if (shadowSettings.enabled) {
        // Views beyond MAX_VIEWS are not counted. Views skipped later (unknown target, headless swapchain) are
        // counted as before: a skipped shared view still adds its layers to the shared mask, so to the casters
        // of every shared view that is drawn; a skipped isolated view can still turn on the caster-layer scan
        // and the multi-key path; and any skipped view can only widen the candidates of a multi-key frame,
        // which the filter removes again.
        u32 shadowingViews = 0;
        for (u32 viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
            const render_view &view = scene.views[viewIndex];
            if (!shadowing_view(view)) {
                continue;
            }
            ++shadowingViews;
            if (!has_flag(view.flags, view_flags::ISOLATED_SHADOWS)) {
                state.atlasSharedMask |= view.layerMask;
            }
        }
        // Fewer than two shadowing views have at most one key, so atlasCasterLayers stays ~0u.
        if (shadowingViews >= 2) {
            bool isolatedMaskDiffers = false;
            for (u32 viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
                const render_view &view = scene.views[viewIndex];
                if (shadowing_view(view) && has_flag(view.flags, view_flags::ISOLATED_SHADOWS)) {
                    isolatedMaskDiffers = isolatedMaskDiffers || view.layerMask != state.atlasSharedMask;
                }
            }
            if (isolatedMaskDiffers) {
                state.atlasCasterLayers = caster_layers(scene.meshes);
            }
        }
        bool firstKeySeen = false;
        u32 firstKey = 0;
        for (u32 viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
            const render_view &view = scene.views[viewIndex];
            if (!shadowing_view(view)) {
                continue;
            }
            const u32 key = atlas_content_key(state, view);
            state.atlasCandidateMask |= key;
            if (!firstKeySeen) {
                firstKeySeen = true;
                firstKey = key;
            }
            state.atlasMultiKey = state.atlasMultiKey || key != firstKey;
        }
        std::vector<u32> &casters = state.shadowCasters;
        casters.clear();
        for (u32 index = 0; index < scene.lights.size(); ++index) {
            const light &value = scene.lights[index];
            if (value.castsShadows && value.type != light_type::DIRECTIONAL) {
                casters.push_back(index);
            }
        }
        // std::sort with the scene index as the tie-break is the stable order without the temporary
        // buffer std::stable_sort allocates.
        std::sort(casters.begin(), casters.end(), [&](u32 left, u32 right) {
            const f32 leftImportance = light_importance(scene.lights[left], primaryCamera);
            const f32 rightImportance = light_importance(scene.lights[right], primaryCamera);
            if (leftImportance != rightImportance) {
                return leftImportance > rightImportance;
            }
            return left < right;
        });
        for (const u32 index : casters) {
            const light &value = scene.lights[index];
            atlas_request request = {};
            // The key identifies the light across frames (stable tile coordinates), never its
            // position in scene.lights: inserting a light must not re-key the ones after it.
            const u64 baseKey = atlas_light_key(value);
            u32 &occurrences = state.atlasKeyOccurrences.try_emplace(baseKey, 0u).first->second;
            const u32 occurrence = occurrences;
            ++occurrences;
            request.lightKey = atlas_light_key_occurrence(baseKey, occurrence);
            request.size = clamp_shadow_resolution(value.shadowResolution);
            request.tileCount = value.type == light_type::POINT ? 6 : 1;
            state.atlasRequests.push_back(request);
            state.atlasRequestLights.push_back(index);
        }
    }
    state.atlas.allocate(state.atlasRequests);
    state.stats.shadowTilesDropped = state.atlas.dropped_count();
    state.stats.shadowTilesReused = state.atlas.reused_count();
    const std::span<const atlas_allocation> allocations = state.atlas.allocations();
    const std::span<const atlas_tile> tiles = state.atlas.tiles();
    for (usize request = 0; request < allocations.size(); ++request) {
        const atlas_allocation &allocation = allocations[request];
        if (allocation.tileCount == 0) {
            continue;
        }
        const u32 lightIndex = state.atlasRequestLights[request];
        const light &value = scene.lights[lightIndex];
        state.lightTileBase[lightIndex] = static_cast<u32>(state.atlasTileData.size());
        state.stats.shadowTilesAllocated += allocation.tileCount;
        // The cone is sanitised exactly as in the light record, so a negative or NaN cone of user data
        // never reaches clip_from_view.
        const f32 fov = value.type == light_type::POINT ? math::HALF_PI : std::min(
          2.0f * spot_outer_cone(value) + SPOT_FOV_MARGIN_RADIANS,
          math::PI - 0.1f
        );
        for (u8 face = 0; face < allocation.tileCount; ++face) {
            const atlas_tile &tile = tiles[allocation.firstTile + face];
            gpu::shadow_tile record = {};
            record.clipFromWorld = local_light_clip_from_world(value, face, fov);
            record.atlasRect = tile.uv_rect(state.atlas.atlas_size());
            const f32 texelUv = 1.0f / static_cast<f32>(std::max<u32>(tile.size, 1));
            // y: the light's source radius in world units (PCSS); w: the world size of one texel
            // per unit of distance from the light (perspective tiles).
            record.params = math::vec4(
              texelUv,
              std::max(value.sourceRadius, 0.0f),
              gpu::bits_as_float(shadow_filter_bits(value.filter, shadowSettings.defaultFilter)),
              2.0f * std::tan(fov * 0.5f) * texelUv
            );
            state.atlasTileData.push_back(record);
        }
    }

    // Per view preparation. The view states persist across frames (next_view_state resets one in
    // place), so their draw regions keep the capacity of earlier frames.
    for (u32 viewIndex = 0; viewIndex < viewCount; ++viewIndex) {
        const render_view &view = scene.views[viewIndex];
        frame_view_state &stateOfView = state.next_view_state();
        stateOfView.view = &view;
        stateOfView.viewIndex = viewIndex;
        stateOfView.target = view.target;
        stateOfView.worldSprites = worldSprites;
        stateOfView.screenSprites = screenSprites;
        stateOfView.debugDepthTestedVertices = static_cast<u32>(depthTested.size());
        stateOfView.debugOverlayVertices = static_cast<u32>(overlay.size());

        // Target. A view naming a render target the renderer does not have (destroyed, or never
        // created here) is skipped every frame it does so, with one WARN per view index when that
        // starts; a frame in which the index names a known target or the swapchain re-arms it (R19).
        std::unique_ptr<render_target> *slot = view.target.is_valid() ? state.targets.find(view.target) : nullptr;
        const bool unknownTarget = view.target.is_valid() && (slot == nullptr || *slot == nullptr);
        if (state.unknownTargetWarning.update(viewIndex, unknownTarget)) {
            CONJURE_LOG_WARN(
              LOG_RENDERER,
              "view {} targets an unknown render target (index {}, generation {}); skipped (logged once until "
              "the view at this index has a known target, render_stats::viewsSkipped counts every frame)",
              viewIndex,
              view.target.index,
              view.target.generation
            );
        }
        if (unknownTarget) {
            ++state.stats.viewsSkipped;
            continue;
        }
        if (view.target.is_valid()) {
            render_target::impl &targetState = renderer_access::state(**slot);
            stateOfView.targetTexture = targetState.colour.Get();
            stateOfView.targetSize = targetState.desc.size;
            stateOfView.targetFormat = targetState.desc.colourFormat;
            ++targetState.framesRendered;
            // The first view of the frame into the target owns its depth (render_target.h); a later view
            // into the same target renders with a transient depth buffer. No view is skipped once it gets
            // here, so the owner is always rendered.
            if (targetState.depth != nullptr && targetState.depthOwnerFrame != state.frameIndex) {
                targetState.depthOwnerFrame = state.frameIndex;
                stateOfView.targetDepth = targetState.depth.Get();
            }
        } else {
            if (backBuffer == nullptr) {
                if (!state.warnedNoSwapchain) {
                    CONJURE_LOG_WARN(
                      LOG_RENDERER,
                      "a view targets the swapchain but the renderer is headless; skipped"
                    );
                    state.warnedNoSwapchain = true;
                }
                ++state.stats.viewsSkipped;
                continue;
            }
            const rhi::swapchain_desc &swapchainDesc = state.desc.swapchain->desc();
            stateOfView.targetTexture = backBuffer;
            stateOfView.targetSize = math::uvec2(swapchainDesc.width, swapchainDesc.height);
            stateOfView.targetFormat = swapchainDesc.format;
        }
        math::urect viewport = view.viewport;
        if (viewport.is_empty()) {
            viewport = math::urect{0, 0, stateOfView.targetSize.x, stateOfView.targetSize.y};
        }
        viewport.x = std::min(viewport.x, stateOfView.targetSize.x - 1);
        viewport.y = std::min(viewport.y, stateOfView.targetSize.y - 1);
        viewport.width = std::min(viewport.width, stateOfView.targetSize.x - viewport.x);
        viewport.height = std::min(viewport.height, stateOfView.targetSize.y - viewport.y);
        stateOfView.viewport = viewport;
        stateOfView.sky = preparedSky;
        prepare_view(state, stateOfView, scene);
        ++state.preparedViewCount;
    }
    // Reserve returning cameras before assigning any new pairs. A capture at the head of a full
    // queue must not take the slot of a game view that is about to render.
    if (!scene.regions.empty() && state.preparedViewCount != 0) {
        state.exposureHistory.enable_local();
    }
    if (state.exposureHistory.local()) {
        for (const frame_view_state &prepared : state.prepared_views()) {
            state.exposureHistory.reserve(state.frameIndex, exposure_camera(*prepared.view), prepared.target);
        }
    }
    upload_sprites(state, scene);
    prepare_ui_only_views(state, scene, backBuffer);
    prepare_ui_lists(state, scene);

    // One instance upload for every region of every view.
    const u32 instanceCount = static_cast<u32>(state.instanceData.size());
    if (instanceCount > 0 && state.frame.ensure_instance_capacity(instanceCount)) {
        state.commandList->writeBuffer(
          state.frame.instances(),
          state.instanceData.data(),
          state.instanceData.size() * sizeof(gpu::instance)
        );
    }
}

/// <summary>
/// Adds one UI-only view (docs/design/19_ui_system.md 13.4, 13.18) for each target a game-picture list names
/// (ui_draw_list::gamePicture) when no camera view prepared this frame renders into it. The view clears the target to
/// opaque black and draws the lists prepare_ui_lists gives it, with no 3D, tonemap or blit. A game-picture list with
/// no command still takes the view, so a running game UI that draws nothing clears its picture; a frame with no such
/// list adds nothing. The view takes a view slot and counts as a frame rendered into a render target
/// (render_target::frames_rendered). An unknown target, the swapchain of a headless renderer and a target past the
/// last free slot get no view: their lists are refused by prepare_ui_lists as lists no view renders into.
/// </summary>
void prepare_ui_only_views(renderer_state &state, const render_scene &scene, nvrhi::ITexture *backBuffer) {
    for (const ui_draw_list &list : scene.ui_lists()) {
        if (!list.gamePicture || state.preparedViewCount >= MAX_VIEWS) {
            continue;
        }
        bool rendered = false;
        for (const frame_view_state &prepared : state.prepared_views()) {
            rendered = rendered || prepared.target == list.target;
        }
        if (rendered) {
            continue;
        }
        render_target::impl *targetState = nullptr;
        if (list.target.is_valid()) {
            std::unique_ptr<render_target> *slot = state.targets.find(list.target);
            if (slot == nullptr || *slot == nullptr) {
                continue;
            }
            targetState = &renderer_access::state(**slot);
        } else if (backBuffer == nullptr) {
            continue;
        }
        frame_view_state &stateOfView = state.next_view_state();
        stateOfView.uiOnly = true;
        stateOfView.viewIndex = state.preparedViewCount;
        stateOfView.target = list.target;
        if (targetState != nullptr) {
            stateOfView.targetTexture = targetState->colour.Get();
            stateOfView.targetSize = targetState->desc.size;
            stateOfView.targetFormat = targetState->desc.colourFormat;
            ++targetState->framesRendered;
        } else {
            const rhi::swapchain_desc &swapchainDesc = state.desc.swapchain->desc();
            stateOfView.targetTexture = backBuffer;
            stateOfView.targetSize = math::uvec2(swapchainDesc.width, swapchainDesc.height);
            stateOfView.targetFormat = swapchainDesc.format;
        }
        stateOfView.viewport = math::urect{0, 0, stateOfView.targetSize.x, stateOfView.targetSize.y};
        ++state.preparedViewCount;
        ++state.stats.uiOnlyViews;
    }
}

/// <summary>
/// Gives each of the frame's UI lists (render_scene::ui_lists) to the last prepared view that renders into its
/// target (docs/design/19_ui_system.md 13.2-13.4), a camera view or a UI-only view (prepare_ui_only_views), which
/// draws it after its blit or after its clear (ui_pass). A list is refused,
/// counted in render_stats::uiListsRefused and warned about once until a frame without the condition, when its
/// target is not display-referred (renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED: an RGBA8_SRGB target would
/// encode the display-referred colours a second time, 13.8), when no view of the frame renders into its target, or
/// when the view's lists together hold 2^32 vertices or indices or more. A list with no command or no index draws
/// nothing and is skipped silently; ui_pass checks each command's indices (a bad one refuses that command only).
/// </summary>
void prepare_ui_lists(renderer_state &state, const render_scene &scene) {
    u32 wrongFormat = 0;
    u32 withoutView = 0;
    u32 oversized = 0;
    rhi::texture_format firstWrongFormat = rhi::texture_format::UNKNOWN;
    const std::span<frame_view_state> views = state.prepared_views();
    for (const ui_draw_list &list : scene.ui_lists()) {
        if (list.commands.empty() || list.indices.empty()) {
            continue;
        }
        frame_view_state *owner = nullptr;
        for (usize index = views.size(); index > 0; --index) {
            frame_view_state &candidate = views[index - 1];
            if (candidate.target == list.target) {
                owner = &candidate;
                break;
            }
        }
        if (owner == nullptr) {
            ++withoutView;
            continue;
        }
        if (!ui_target_is_display_referred(owner->targetFormat)) {
            if (wrongFormat == 0) {
                firstWrongFormat = owner->targetFormat;
            }
            ++wrongFormat;
            continue;
        }
        const u64 vertexTotal = u64{owner->uiVertexCount} + list.vertices.size();
        const u64 indexTotal = u64{owner->uiIndexCount} + list.indices.size();
        if (vertexTotal > 0xFFFFFFFFull || indexTotal > 0xFFFFFFFFull) {
            ++oversized;
            continue;
        }
        const math::uvec2 size = owner->targetSize;
        math::urect bounds = list.viewport;
        if (bounds.is_empty()) {
            bounds = math::urect{0, 0, size.x, size.y};
        }
        bounds.x = std::min(bounds.x, size.x);
        bounds.y = std::min(bounds.y, size.y);
        bounds.width = std::min(bounds.width, size.x - bounds.x);
        bounds.height = std::min(bounds.height, size.y - bounds.y);
        ui_list_draw draw = {};
        draw.list = &list;
        draw.bounds = bounds;
        draw.firstVertex = owner->uiVertexCount;
        draw.firstIndex = owner->uiIndexCount;
        owner->uiDraws.push_back(draw);
        owner->uiVertexCount = static_cast<u32>(vertexTotal);
        owner->uiIndexCount = static_cast<u32>(indexTotal);
    }
    state.stats.uiListsRefused += wrongFormat + withoutView + oversized;
    if (state.uiTargetFormatWarning.update(wrongFormat > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{}: {} UI list(s) name a {} target; UI draws only into RGBA8_UNORM or BGRA8_UNORM, so they are refused "
          "(logged once until a frame without such a list, render_stats::uiListsRefused counts every frame)",
          renderer_error_name(renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED),
          wrongFormat,
          rhi::to_string(firstWrongFormat)
        );
    }
    if (state.uiWithoutViewWarning.update(withoutView > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{} UI list(s) name a target no view renders into this frame; not drawn (logged once until a frame "
          "without such a list, render_stats::uiListsRefused counts every frame)",
          withoutView
        );
    }
    if (state.uiOversizedListWarning.update(oversized > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{} UI list(s) would take one view past 2^32 UI vertices or indices; not drawn (logged once until a frame "
          "without such a list, render_stats::uiListsRefused counts every frame)",
          oversized
        );
    }
}

void prepare_view(renderer_state &state, frame_view_state &stateOfView, const render_scene &scene) {
    const render_view &view = *stateOfView.view;

    // A bad camera in the scene data is clamped with one WARN per view until it is valid again
    // (renderer.h: a bad scene never aborts a frame); clip_from_view would assert on it.
    const camera cameraData = sanitised_camera(view.cameraData);
    if (state.invalidCameraWarning.update(stateOfView.viewIndex, !usable_camera(view.cameraData))) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "view {}: invalid camera (near {}, far {}, fov {}, height {}) clamped",
          stateOfView.viewIndex,
          view.cameraData.nearPlane,
          view.cameraData.farPlane,
          view.cameraData.verticalFovRadians,
          view.cameraData.orthographicHeight
        );
    }

    const f32 aspect = static_cast<f32>(
      stateOfView.viewport.width
    ) / static_cast<f32>(std::max<u32>(stateOfView.viewport.height, 1));
    math::mat4 clipFromView = clip_from_view(cameraData, aspect);
    const math::mat4 worldFromView = glm::inverse(view.viewFromWorld);
    stateOfView.frustum = frustum_from_clip(clipFromView * view.viewFromWorld);
    stateOfView.farLimit = std::nullopt;
    if (cameraData.projection == projection_type::PERSPECTIVE) {
        // The camera's own position. The one in the inverted view matrix rounds differently for every direction, so
        // far from the origin an object at the limit would come and go while the camera only turns.
        stateOfView.farLimit = radial_far_limit{
          .cameraPosition = view.cameraPosition, .distance = cameraData.farPlane,
        };
        // The limit is all that ends the view (R22): a far plane would cut into what straddles it, and cut it
        // somewhere else as the camera turns. This is clip_from_view as the far plane goes to infinity:
        // depth = near / distance, still 1 at the near plane.
        clipFromView[2][2] = 0.0f;
        clipFromView[3][2] = cameraData.nearPlane;
    }
    const math::mat4 clipFromWorld = clipFromView * view.viewFromWorld;
    prepare_world_sprites(stateOfView, state.sprites, state.spriteIndices);

    // Settings: the frame's sanitised shadow group, and the view's post-process and SSAO groups.
    const shadow_settings &shadowSettings = state.frameSettings.settings.shadows;
    stateOfView.settings = resolve_view_settings(state, scene, view, stateOfView.viewIndex);
    const view_render_settings &settings = stateOfView.settings;

    // The ambient-occlusion debug view (render_view::debugMode AMBIENT_OCCLUSION) shows the SSAO term alone:
    // no shadows, automatic exposure or bloom, tonemapped as without post-processing (exposure 1, operator
    // NONE), and SSAO on whatever the settings or NO_POST_PROCESS say, so the term can be tuned while it is
    // off. Every debug mode draws without shadows, as SKIP_SHADOWS, and stays out of the atlas's shared mask
    // and content keys whatever ISOLATED_SHADOWS says (shadowing_view, prepare_frame).
    const bool debugAmbientOcclusion = view.debugMode == view_debug_mode::AMBIENT_OCCLUSION;
    const bool noPostProcess = has_flag(view.flags, view_flags::NO_POST_PROCESS) || debugAmbientOcclusion;
    stateOfView.debugAmbientOcclusion = debugAmbientOcclusion;
    stateOfView.hdrClear = debugAmbientOcclusion ? math::vec4(1.0f) : math::vec4(0.0f);
    stateOfView.postProcess = !noPostProcess;
    stateOfView.autoExposure = stateOfView.postProcess && settings.postProcess.exposure == exposure_mode::AUTOMATIC;
    stateOfView.bloom = stateOfView.postProcess && settings.postProcess.bloomEnabled;
    stateOfView.ssao = debugAmbientOcclusion || (settings.ssao.enabled && !noPostProcess);
    stateOfView.shadows = shadowSettings.enabled && shadowing_view(view);
    stateOfView.drawDebug = has_flag(view.flags, view_flags::DRAW_DEBUG);
    // Anti-aliasing is the renderer's, one value for every view (step 0 of render() settled the sample count).
    // FXAA is post-processing, so a view without it (NO_POST_PROCESS: camera_component::postProcess off, the
    // ambient-occlusion debug view) skips it; MSAA applies to every view.
    stateOfView.msaaSampleCount = state.frameMsaaSampleCount;
    stateOfView.fxaa = effective_anti_aliasing(state).post == post_anti_aliasing::FXAA && stateOfView.postProcess;
    if (stateOfView.sky) {
        stateOfView.hasEnvironment = true;
    } else if (scene.environment.environment.is_valid()) {
        stateOfView.environment = &state.resources->resolve_environment(scene.environment.environment);
        stateOfView.hasEnvironment = true;
    } else {
        stateOfView.environment = nullptr;
        stateOfView.hasEnvironment = false;
    }

    // Visibility and the main region.
    cull_options options = {};
    options.layerMask = view.layerMask;
    options.farLimit = stateOfView.farLimit;
    cull_instances(scene.meshes, stateOfView.frustum, options, state.desc.jobs, state.cullScratch, state.visible);
    state.stats.instancesCulled += static_cast<u32>(scene.meshes.size() - state.visible.size());
    build_region(
      state,
      stateOfView.main,
      state.visible,
      scene,
      view.viewFromWorld,
      cameraData.farPlane,
      false,
      &stateOfView.opaqueBatchCount
    );
    if (view.outline != nullptr && (!view.outline->members.empty() || !view.outline->volumes.empty())
      && state.pipelines->graphics(graphics_variant::SELECTION_EDGE) != nullptr) {
        prepare_selection(
          stateOfView,
          scene,
          state.drawLists.items(),
          state.instanceData,
          state.sprites,
          clipFromWorld,
          state.desc.device->capabilities().maxTextureDimension2d
        );
    }

    // Lights: directional first, then local lights by importance, clamped per view.
    std::vector<u32> &order = state.lightOrder;
    order.resize(scene.lights.size());
    std::iota(order.begin(), order.end(), 0u);
    // Scene order breaks ties, which makes std::sort produce the stable order without the temporary
    // buffer std::stable_sort allocates.
    std::sort(order.begin(), order.end(), [&](u32 left, u32 right) {
        const bool leftDirectional = scene.lights[left].type == light_type::DIRECTIONAL;
        const bool rightDirectional = scene.lights[right].type == light_type::DIRECTIONAL;
        if (leftDirectional != rightDirectional) {
            return leftDirectional;
        }
        const f32 leftImportance = light_importance(scene.lights[left], view.cameraPosition);
        const f32 rightImportance = light_importance(scene.lights[right], view.cameraPosition);
        if (leftImportance != rightImportance) {
            return leftImportance > rightImportance;
        }
        return left < right;
    });
    const u32 lightCount = static_cast<u32>(std::min<usize>(order.size(), MAX_LIGHTS_PER_VIEW));
    // The overflow is the scene's, the same for every view of the frame, so one latch serves all of
    // them: the WARN is logged by the first view prepared with too many lights and armed again by a
    // view prepared within the budget (R19). A frame that prepares no view does not look.
    const u32 lightOverflow = static_cast<u32>(order.size()) - lightCount;
    if (state.lightOverflowWarning.update(lightOverflow > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{} lights exceed MAX_LIGHTS_PER_VIEW ({}); the least important {} are dropped (logged once until a "
          "view is within the limit, render_stats::lightsDropped counts every frame)",
          order.size(),
          MAX_LIGHTS_PER_VIEW,
          lightOverflow
        );
    }
    state.stats.lightsDropped += lightOverflow;

    // Shadow tiles of this view: the scene's atlas tiles then the cascades.
    state.tileData = state.atlasTileData;
    u32 directionalShadowLight = INVALID_INDEX;
    u32 directionalShadowScene = INVALID_INDEX;
    state.lightData.clear();
    u32 directionalCount = 0;
    for (u32 slot = 0; slot < lightCount; ++slot) {
        const u32 sceneIndex = order[slot];
        const light &value = scene.lights[sceneIndex];
        u32 tileIndex = INVALID_INDEX;
        if (value.type == light_type::DIRECTIONAL) {
            ++directionalCount;
            if (stateOfView.shadows && value.castsShadows && directionalShadowLight == INVALID_INDEX) {
                directionalShadowLight = slot;
                directionalShadowScene = sceneIndex;
            }
        } else if (stateOfView.shadows) {
            tileIndex = state.lightTileBase[sceneIndex];
        }
        state.lightData.push_back(make_gpu_light(value, tileIndex, shadowSettings.defaultFilter));
    }
    stateOfView.lightCount = lightCount;
    stateOfView.directionalLightCount = directionalCount;
    stateOfView.localLightCount = lightCount - directionalCount;
    state.stats.lightsRendered += lightCount;

    // Cascades.
    stateOfView.cascadeCount = 0;
    f32 directionalSourceRadius = 0.0f;
    if (directionalShadowScene != INVALID_INDEX) {
        const light &sun = scene.lights[directionalShadowScene];
        directionalSourceRadius = std::max(sun.sourceRadius, 0.0f);
        const cascade_set cascades = build_cascades(
          cameraData,
          worldFromView,
          aspect,
          sun.direction,
          shadowSettings,
          state.frame.cascade_resolution()
        );
        stateOfView.cascadeCount = cascades.count;
        const u32 filterBits = shadow_filter_bits(sun.filter, shadowSettings.defaultFilter);
        for (u32 index = 0; index < cascades.count; ++index) {
            const cascade &slice = cascades.cascades[index];
            shadow_draw_list &list = stateOfView.cascades[index];
            list.tileIndex = static_cast<u32>(state.tileData.size());
            gpu::shadow_tile record = {};
            record.clipFromWorld = slice.clipFromWorld;
            record.atlasRect = math::vec4(static_cast<f32>(index), 0.0f, 1.0f, 1.0f);
            record.params = math::vec4(
              1.0f / static_cast<f32>(state.frame.cascade_resolution()),
              directionalSourceRadius,
              gpu::bits_as_float(filterBits),
              0.0f
            );
            state.tileData.push_back(record);
            stateOfView.constants.cascadeClipFromWorld[index] = slice.clipFromWorld;
            stateOfView.constants.cascadeSplits[static_cast<glm::length_t>(index)] = slice.farDistance;

            cull_options cascadeOptions = {};
            cascadeOptions.layerMask = view.layerMask;
            cascadeOptions.ignoreFarPlane = true;
            cascadeOptions.shadowCastersOnly = true;
            const math::frustum lightFrustum = frustum_from_clip(slice.clipFromWorld);
            cull_instances(
              scene.meshes,
              lightFrustum,
              cascadeOptions,
              state.desc.jobs,
              state.cullScratch,
              state.visible
            );
            build_region(
              state,
              list.region,
              state.visible,
              scene,
              slice.viewFromWorld,
              2.0f * slice.radius + shadowSettings.casterPadding,
              true,
              nullptr
            );
        }
        for (u32 index = cascades.count; index < MAX_SHADOW_CASCADES; ++index) {
            stateOfView.constants.cascadeSplits[static_cast<glm::length_t>(index)] = shadowSettings.distance;
        }
    }

    // Atlas tiles: the scene-wide allocation of prepare_frame, rendered by a view prepared with shadows whose
    // content key (atlas_content_key) differs from the one the atlas holds after the views prepared before
    // it, which are also the views executed before it. With one key in the frame (always so without an
    // isolated view) that is the first view prepared with shadows, and each tile is culled with the key. A
    // frame with several keys culls each tile once, in its first render, with the union of the keys, keeps
    // the result as the tile's candidates and filters them by the rendering view's key in every render.
    const u32 atlasKey = stateOfView.shadows ? atlas_content_key(state, view) : 0;
    const bool atlasStale = !state.atlasContentValid || state.atlasContentKey != atlasKey;
    if (stateOfView.shadows && !state.atlasTileData.empty() && atlasStale) {
        const bool firstRender = !state.atlasContentValid;
        state.atlasContentValid = true;
        state.atlasContentKey = atlasKey;
        if (firstRender && state.atlasMultiKey) {
            state.atlasCandidates.clear();
            state.atlasCandidateOffsets.clear();
            state.atlasCandidateOffsets.push_back(0);
        }
        const std::span<const atlas_allocation> allocations = state.atlas.allocations();
        const std::span<const atlas_tile> tiles = state.atlas.tiles();
        u32 tileOrdinal = 0;
        for (usize request = 0; request < allocations.size(); ++request) {
            const atlas_allocation &allocation = allocations[request];
            if (allocation.tileCount == 0) {
                continue;
            }
            const u32 lightIndex = state.atlasRequestLights[request];
            const u32 base = state.lightTileBase[lightIndex];
            for (u8 face = 0; face < allocation.tileCount; ++face) {
                const atlas_tile &tile = tiles[allocation.firstTile + face];
                shadow_draw_list &list = stateOfView.push_atlas_tile();
                list.tileIndex = base + face;
                list.atlasX = tile.x;
                list.atlasY = tile.y;
                list.atlasSize = tile.size;
                if (!state.atlasMultiKey || firstRender) {
                    cull_options tileOptions = {};
                    tileOptions.layerMask = state.atlasMultiKey ? state.atlasCandidateMask : atlasKey;
                    tileOptions.shadowCastersOnly = true;
                    const math::mat4 &clip = state.atlasTileData[base + face].clipFromWorld;
                    const math::frustum lightFrustum = frustum_from_clip(clip);
                    cull_instances(
                      scene.meshes,
                      lightFrustum,
                      tileOptions,
                      state.desc.jobs,
                      state.cullScratch,
                      state.visible
                    );
                    if (state.atlasMultiKey) {
                        std::vector<u32> &store = state.atlasCandidates;
                        store.insert(store.end(), state.visible.begin(), state.visible.end());
                        state.atlasCandidateOffsets.push_back(static_cast<u32>(store.size()));
                    }
                }
                if (state.atlasMultiKey) {
                    CONJURE_ASSERT(
                      tileOrdinal + 1 < state.atlasCandidateOffsets.size(),
                      "prepare_view: an atlas render has more tiles than the frame's first one"
                    );
                    const u32 first = state.atlasCandidateOffsets[tileOrdinal];
                    const u32 last = state.atlasCandidateOffsets[tileOrdinal + 1];
                    const std::span<const u32> candidates(state.atlasCandidates.data() + first, last - first);
                    filter_candidates(scene.meshes, candidates, atlasKey, state.visible);
                }
                ++tileOrdinal;
                const light &value = scene.lights[lightIndex];
                const math::mat4 lightView = math::look_at(
                  value.position,
                  value.position + (
                    value.type == light_type::POINT ? CUBE_FACE_FORWARD[face] : math::safe_normalize(value.direction)
                  ),
                  CUBE_FACE_UP[face]
                );
                build_region(state, list.region, state.visible, scene, lightView, value.range, true, nullptr);
            }
        }
    }

    // GPU buffers of this view.
    view_resources &resourcesOfView = state.frame.view(stateOfView.viewIndex);
    if (!state.lightData.empty()) {
        state.commandList->writeBuffer(
          resourcesOfView.lights,
          state.lightData.data(),
          state.lightData.size() * sizeof(gpu::light)
        );
    }
    const u32 tileCount = static_cast<u32>(state.tileData.size());
    if (tileCount > 0 && state.frame.ensure_shadow_tile_capacity(stateOfView.viewIndex, tileCount)) {
        state.commandList->writeBuffer(
          resourcesOfView.shadowTiles,
          state.tileData.data(),
          state.tileData.size() * sizeof(gpu::shadow_tile)
        );
    }
    const math::uvec2 viewSize = stateOfView.size();
    const u32 tilesX = (viewSize.x + LIGHT_TILE_SIZE - 1) / LIGHT_TILE_SIZE;
    const u32 tilesY = (viewSize.y + LIGHT_TILE_SIZE - 1) / LIGHT_TILE_SIZE;
    static_cast<void>(
      state.frame.ensure_tile_list_capacity(stateOfView.viewIndex, tilesX * tilesY * gpu::TILE_LIST_STRIDE)
    );

    // View constants.
    gpu::view_constants &constants = stateOfView.constants;
    constants.viewFromWorld = view.viewFromWorld;
    constants.clipFromView = clipFromView;
    constants.clipFromWorld = clipFromWorld;
    constants.worldFromClip = glm::inverse(clipFromWorld);
    constants.viewFromClip = glm::inverse(clipFromView);
    constants.cameraPosition = math::vec4(view.cameraPosition, 1.0f);
    constants.viewportSize = math::vec4(
      static_cast<f32>(viewSize.x),
      static_cast<f32>(viewSize.y),
      1.0f / static_cast<f32>(viewSize.x),
      1.0f / static_cast<f32>(viewSize.y)
    );
    f32 manualExposure = 1.0f;
    if (stateOfView.postProcess && settings.postProcess.exposure == exposure_mode::MANUAL) {
        // A compensation above 0 brightens, as on a camera: it lowers the EV100 the exposure comes from.
        manualExposure = exposure::exposure_from_ev100(
          settings.postProcess.manualEv100 - settings.postProcess.exposureCompensation
        );
    }
    constants.nearFarExposure = math::vec4(
      cameraData.nearPlane,
      cameraData.farPlane,
      manualExposure,
      scene.deltaSeconds
    );
    constants.counts = math::uvec4(tilesX, tilesY, lightCount, directionalCount);
    // Passes that need geometry (or an environment) are decided here so the view constants are
    // written exactly once per view (the volatile buffer holds one version per view and frame).
    const bool hasGeometry = !stateOfView.main.batches.empty();
    // Sprites and debug lines alone do not switch the metering on (02_renderer.md 3.8): 2D views stay at exposure 1.
    stateOfView.autoExposure = stateOfView.autoExposure && (hasGeometry || stateOfView.hasEnvironment);
    stateOfView.bloom = stateOfView.bloom && (hasGeometry || stateOfView.hasEnvironment);
    stateOfView.clearsTarget = has_flag(view.flags, view_flags::CLEAR_TARGET) && !stateOfView.fills_target();
    u32 flags = 0;
    flags |= noPostProcess ? gpu::VIEW_FLAG_NO_POST_PROCESS : 0u;
    flags |= stateOfView.shadows ? gpu::VIEW_FLAG_SHADOWS : 0u;
    flags |= (stateOfView.ssao && stateOfView.opaqueBatchCount > 0) ? gpu::VIEW_FLAG_SSAO : 0u;
    flags |= stateOfView.hasEnvironment ? gpu::VIEW_FLAG_ENVIRONMENT : 0u;
    flags |= stateOfView.autoExposure ? gpu::VIEW_FLAG_AUTO_EXPOSURE : 0u;
    flags |= stateOfView.bloom ? gpu::VIEW_FLAG_BLOOM : 0u;
    flags |= stateOfView.debugAmbientOcclusion ? gpu::VIEW_FLAG_DEBUG_AO : 0u;
    flags |= has_flag(view.flags, view_flags::KEEP_COVERAGE_ALPHA) ? gpu::VIEW_FLAG_KEEP_COVERAGE_ALPHA : 0u;
    constants.flags = math::uvec4(
      flags,
      stateOfView.cascadeCount,
      static_cast<u32>(state.frameIndex & 0xFFFFFFFFu),
      directionalShadowLight
    );
    constants.ssaoParams = math::vec4(settings.ssao.radius, settings.ssao.intensity, settings.ssao.thickness, 0.0f);
    const gpu_environment &environment = stateOfView.environment != nullptr ? *stateOfView.environment
      : state.resources->fallback_environment();
    constants.environmentParams = math::vec4(
      stateOfView.hasEnvironment ? scene.environment.intensity : 1.0f,
      scene.environment.rotationRadians,
      static_cast<f32>(std::max<u32>(environment.prefilteredMipCount, 1) - 1),
      0.0f
    );
    if (stateOfView.sky) {
        // Keep the camera-only halo out of the shared sky and reflection table keys.
        const f32 glow = scene.skylight->glow;
        constants.environmentParams = math::vec4(
          1.0f, 0.0f, skylight_resources::last_level(), std::isfinite(glow) ? std::clamp(glow, 0.0f, 10.0f) : 0.0f
        );
    }
    constants.shadowParams = math::vec4(
      1.0f / static_cast<f32>(state.frame.cascade_resolution()),
      shadowSettings.pcfRadiusTexels,
      shadowSettings.normalOffsetTexels,
      1.0f / static_cast<f32>(state.frame.atlas_resolution())
    );
    constants.shadowParams2 = math::vec4(directionalSourceRadius, 0.0f, 0.0f, 0.0f);
    const tonemap_operator operatorValue = noPostProcess ? tonemap_operator::NONE : settings.postProcess.tonemap;
    constants.postProcess = math::vec4(
      settings.postProcess.bloomIntensity,
      static_cast<f32>(static_cast<u8>(operatorValue)),
      settings.postProcess.reinhardWhitePoint,
      static_cast<f32>(static_cast<u8>(settings.postProcess.agxLook))
    );
    // SH9: nine vec3 packed into seven vec4 (27 floats in order).
    std::array<f32, 28> packed = {};
    for (usize coefficient = 0; coefficient < 9; ++coefficient) {
        packed[coefficient * 3] = environment.irradiance[coefficient].x;
        packed[coefficient * 3 + 1] = environment.irradiance[coefficient].y;
        packed[coefficient * 3 + 2] = environment.irradiance[coefficient].z;
    }
    for (usize entry = 0; entry < 7; ++entry) {
        constants.shCoefficients[entry] = math::vec4(
          packed[entry * 4],
          packed[entry * 4 + 1],
          packed[entry * 4 + 2],
          packed[entry * 4 + 3]
        );
    }
    constants.exposureParams = math::vec4(
      settings.postProcess.exposureCompensation,
      settings.postProcess.adaptationSpeedUp,
      settings.postProcess.adaptationSpeedDown,
      settings.postProcess.minEv100
    );
    // The background is a display colour (sRGB 8-bit); the tonemap pass writes linear values, which the sRGB image
    // encodes back to the same bytes.
    constants.exposureParams2 = math::vec4(
      settings.postProcess.maxEv100,
      detail::srgb_to_linear(static_cast<f32>(view.background.r) / 255.0f),
      detail::srgb_to_linear(static_cast<f32>(view.background.g) / 255.0f),
      detail::srgb_to_linear(static_cast<f32>(view.background.b) / 255.0f)
    );
    // The view's rectangle in its own textures (x1, y1 exclusive), which the MSAA resolve and FXAA address pixels
    // against, and the anti-aliasing the view renders with.
    constants.viewportRect = math::vec4(0.0f, 0.0f, static_cast<f32>(viewSize.x), static_cast<f32>(viewSize.y));
    constants.antiAliasingParams = math::vec4(
      static_cast<f32>(stateOfView.msaaSampleCount),
      effective_anti_aliasing(state).fxaaSubpixel,
      0.0f,
      0.0f
    );
}

/// <summary>
/// Every MSAA sample count above one up to 'count' (a power of two), as a mask whose bit value is the count.
/// </summary>
[[nodiscard]] constexpr u32 msaa_counts_up_to(u32 count) noexcept {
    return (2u * count - 1u) & ~1u;
}

/// <summary>
/// Step 0 of render(), before the back buffer is acquired and so before the frame's command list opens
/// (anti-aliasing design 3.4): the MSAA sample count of every view of the frame. The requested count is lowered
/// to the largest the device supports and the renderer has not refused; a count whose pipelines do not exist yet
/// is created here, and one the device refuses is refused for the renderer's lifetime with one ERROR and the next
/// lower count tried, down to one sample, which always exists. One WARN when the frame starts rendering fewer
/// samples than requested, armed again by a frame that renders the requested count (R19).
/// </summary>
[[nodiscard]] u32 settle_msaa_sample_count(renderer_state &state, bool needsMirrors) {
    const u32 requested = effective_anti_aliasing(state).msaaSampleCount;
    const u32 deviceCounts = state.desc.device->capabilities().msaaSampleCounts;
    u32 count = effective_msaa_sample_count(requested, deviceCounts & ~state.refusedMsaaCounts);
    while (count > 1) {
        core::result<void> created = state.pipelines->ensure_sample_count(count);
        if (created.has_value() && needsMirrors) {
            created = state.pipelines->ensure_mirrored(count);
        }
        if (created.has_value()) {
            break;
        }
        CONJURE_LOG_ERROR(
          LOG_RENDERER,
          "MSAA {}x is refused for the rest of this renderer's life: {}",
          count,
          created.get_error().message()
        );
        state.refusedMsaaCounts |= count;
        count = effective_msaa_sample_count(requested, deviceCounts & ~state.refusedMsaaCounts);
    }
    if (state.msaaFallbackWarning.update(count != requested)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "MSAA {}x was requested but the views render with {}x: the device lacks the count or the renderer refused "
          "it (logged once until the requested count renders, render_stats::msaaSampleCount has every frame's)",
          requested,
          count
        );
    }
    return count;
}

/// <summary>
/// After a multisampled view's graph compiled: when a multisampled target it uses is live without a texture (the
/// pool or the device refused it, and the graph skips the passes that need it with an ERROR of its own), the
/// view's sample count and every lower count above one are refused for the renderer's lifetime, with one ERROR,
/// so the next frame renders single-sample (anti-aliasing design 3.4, 7).
/// </summary>
void refuse_unavailable_msaa_targets(renderer_state &state, const frame_view_state &stateOfView) {
    const u32 count = stateOfView.msaaSampleCount;
    if (count <= 1) {
        return;
    }
    const view_graph_resources &resources = state.shared.graph;
    const std::array<graph_resource, 3> targets = {resources.msaaDepth, resources.msaaNormals, resources.msaaHdr};
    bool refused = false;
    for (const graph_resource resource : targets) {
        usize firstPass = 0;
        usize lastPass = 0;
        if (!state.graph.lifetime(resource, firstPass, lastPass)) {
            continue;
        }
        refused = refused || state.graph.texture(resource) == nullptr;
    }
    const u32 counts = msaa_counts_up_to(count);
    // A later view of the same frame may find its targets refused too: the counts are refused once.
    if (!refused || (state.refusedMsaaCounts & counts) == counts) {
        return;
    }
    state.refusedMsaaCounts |= counts;
    CONJURE_LOG_ERROR(
      LOG_RENDERER,
      "view {}: a {}x multisampled target was refused; MSAA up to {}x is refused for the rest of this renderer's "
      "life and the next frame renders single-sample",
      stateOfView.viewIndex,
      count,
      count
    );
}

/// <summary>
/// Adds ui_pass to the view's graph when prepare_ui_lists gave the view lists (19_ui_system.md 13.3): their targets
/// are display-referred (prepare_ui_lists refuses any other), so never the LDR image. Lists the device cannot draw
/// (no pipeline, no buffers) are refused and counted like the others, never dropped silently (13.8). True when the
/// pass was added.
/// </summary>
bool add_ui_pass(renderer_state &state, const frame_view_state &stateOfView) {
    if (stateOfView.uiDraws.empty()) {
        return false;
    }
    nvrhi::IGraphicsPipeline *uiPipeline = nullptr;
    if (ui_target_is_display_referred(stateOfView.targetFormat)) {
        core::result<nvrhi::IGraphicsPipeline *> found = state.pipelines->ui(stateOfView.targetFormat);
        uiPipeline = found.has_value() ? found.value() : nullptr;
    }
    if (uiPipeline != nullptr && state.ui->reserve(stateOfView.uiVertexCount, stateOfView.uiIndexCount)) {
        state.ui->set_pipeline(uiPipeline);
        state.graph.add_pass(*state.ui);
        return true;
    }
    state.stats.uiListsRefused += static_cast<u32>(stateOfView.uiDraws.size());
    return false;
}

[[nodiscard]] exposure::history_step exposure_for_view(renderer_state &state, const frame_view_state &prepared) {
    exposure::history_step step = {.slot = prepared.viewIndex};
    const auto &post = prepared.settings.postProcess;
    if (!prepared.postProcess || (!prepared.autoExposure && post.exposure != exposure_mode::MANUAL)) {
        return step;
    }
    const u64 camera = exposure_camera(*prepared.view);
    std::optional<f32> manual = std::nullopt;
    if (!prepared.autoExposure) {
        manual = post.manualEv100 - post.exposureCompensation;
    }
    if (!state.exposureHistory.local()) {
        state.exposureHistory.remember(step.slot, state.frameIndex, camera, prepared.target, manual);
        step.advance = prepared.autoExposure;
        return step;
    }
    return state.exposureHistory.select(state.frameIndex, camera, prepared.target, manual);
}

// A pass added to this graph must be counted in MAX_PASSES_PER_VIEW (limits.h), which sizes render_stats::passNames.
void render_view_graph(renderer_state &state, frame_view_state &stateOfView, const render_scene &scene) {
    pass_shared &shared = state.shared;
    shared.scene = &scene;
    shared.view = &stateOfView;
    shared.graph = view_graph_resources();
    shared.spriteRuns = state.sprites.runs();
    shared.frameIndex = state.frameIndex;
    stateOfView.hdrCleared = false;
    stateOfView.depthCleared = false;
    stateOfView.resolvedDepthWritten = false;

    state.commandList->writeBuffer(state.frame.view_constants(), &stateOfView.constants, sizeof(stateOfView.constants));

    if (stateOfView.sky && !stateOfView.main.batches.empty()) {
        stateOfView.sky->prepare_view(*state.commandList, stateOfView.constants);
    }
    if (stateOfView.clearsTarget) {
        // The whole target: the pass that writes it draws the view's place over the clear.
        state.commandList->beginMarker("clear_target");
        clear_target_to_black(state, stateOfView);
        state.commandList->endMarker();
    }

    render_graph &graph = state.graph;
    graph.reset();
    view_resources &resourcesOfView = state.frame.view(stateOfView.viewIndex);
    shared.graph.target = graph.import_texture(stateOfView.targetTexture, "target");
    const auto &volumeData = stateOfView.selection.volumeData;
    if (!volumeData.empty() && volumeData.size() <= std::numeric_limits<u32>::max() &&
      state.frame.ensure_volume_capacity(stateOfView.viewIndex, static_cast<u32>(volumeData.size()))) {
        state.commandList->writeBuffer(
          resourcesOfView.volumeData, volumeData.data(), volumeData.size() * sizeof(math::vec4)
        );
        shared.graph.selectionVolumes = graph.import_buffer(resourcesOfView.volumeData, "selection_volumes");
    }
    // A view smaller than its target renders with a transient depth of its own size.
    const bool drawsTargetDepth = stateOfView.targetDepth != nullptr && stateOfView.fills_target();
    if (drawsTargetDepth) {
        shared.graph.depth = graph.import_texture(stateOfView.targetDepth, "target_depth");
    }
    shared.graph.instances = graph.import_buffer(state.frame.instances(), "instances");
    shared.graph.lights = graph.import_buffer(resourcesOfView.lights, "lights");
    shared.graph.shadowTiles = graph.import_buffer(resourcesOfView.shadowTiles, "shadow_tiles");
    shared.graph.tileLists = graph.import_buffer(resourcesOfView.tileLists, "tile_lists");
    shared.graph.shadowCascades = graph.import_texture(state.frame.shadow_cascades(), "shadow_cascades");
    shared.graph.shadowAtlas = graph.import_texture(state.frame.shadow_atlas(), "shadow_atlas");
    shared.graph.histogram = graph.import_buffer(resourcesOfView.histogram, "histogram");
    const auto step = exposure_for_view(state, stateOfView);
    shared.localExposure = state.exposureHistory.local();
    nvrhi::IBuffer *exposureBuffer = state.frame.view(step.slot).exposureState;
    // Manual exposure leaves the GPU history untouched. Record only the source writing this
    // buffer. Meter a switch immediately unless a volume reset already supplies a starting EV.
    bool sourceChanged = false;
    if (state.sky && (step.advance || step.reset)) {
        auto &sky = state.sky->meteredSky[step.slot];
        sourceChanged = !step.reset && sky != (stateOfView.sky != nullptr);
        sky = stateOfView.sky != nullptr;
    }
    if (step.reset || sourceChanged) {
        // MSAA resolve consumes the previous brightness before the meter runs. Seed both the
        // multiplier and the EV before either pass, without reading back or replacing the buffer.
        gpu::exposure_state initial = {};
        initial.ev100 = step.seed.value_or(0.0f);
        initial.exposure = exposure::exposure_from_ev100(initial.ev100);
        initial.valid = step.seed ? 1u : 0u;
        state.commandList->writeBuffer(exposureBuffer, &initial, sizeof(initial));
    }
    shared.graph.exposureState = graph.import_buffer(exposureBuffer, "exposure_state");
    shared.graph.spriteVertices = graph.import_buffer(state.frame.sprite_vertices(), "sprite_vertices");
    shared.graph.debugVertices = graph.import_buffer(state.frame.debug_vertices(), "debug_vertices");
    shared.graph.ldrIsTarget = stateOfView.targetFormat == rhi::texture_format::RGBA8_SRGB
      && (stateOfView.fills_target() || !stateOfView.fxaa);

    const bool hasOpaque = stateOfView.opaqueBatchCount > 0;
    const bool hasBlended = stateOfView.main.batches.size() > stateOfView.opaqueBatchCount;
    // The ambient-occlusion debug view (render_view::debugMode AMBIENT_OCCLUSION) draws only what shows the
    // term: the depth prepass, SSAO, the opaque surfaces, the debug lines, the tonemap and the blit. Its
    // shadows, exposure and bloom are already off (prepare_view).
    const bool lit = !stateOfView.debugAmbientOcclusion;
    // Under MSAA the scene passes render into multisampled targets: msaa_depth_resolve follows the prepass and
    // msaa_hdr_resolve the last pass that drew into the multisampled HDR (anti-aliasing design 2.3). Without MSAA
    // neither is added and the graph is the single-sample one.
    const bool multisampled = stateOfView.msaaSampleCount > 1;
    bool multisampledHdr = false;
    const auto addPrepass = [&]() {
        graph.add_pass(*state.prepass);
        if (multisampled) {
            graph.add_pass(*state.msaaDepthResolve);
        }
    };

    for (u32 cascade = 0; cascade < stateOfView.cascadeCount; ++cascade) {
        graph.add_pass(*state.cascadePasses[cascade]);
    }
    if (stateOfView.atlasTileCount > 0) {
        graph.add_pass(*state.atlasPass);
    }
    if (hasOpaque) {
        addPrepass();
        if (lit && stateOfView.localLightCount > 0) {
            graph.add_pass(*state.lightCull);
        }
        if (stateOfView.ssao) {
            graph.add_pass(*state.ssao);
            graph.add_pass(*state.ssaoBlurH);
            graph.add_pass(*state.ssaoBlurV);
        }
        graph.add_pass(*state.forwardOpaque);
        multisampledHdr = true;
    }
    const bool hideSky = stateOfView.sky && has_flag(stateOfView.view->flags, view_flags::HIDE_SKYLIGHT_BACKGROUND);
    if (lit && stateOfView.hasEnvironment && !hideSky) {
        graph.add_pass(*state.skybox);
        multisampledHdr = true;
    }
    if (lit && hasBlended) {
        if (!hasOpaque) {
            // Blended geometry alone still needs a depth buffer and lights: the prepass lays down
            // nothing but clears depth, and the culler builds list B.
            addPrepass();
            if (stateOfView.localLightCount > 0) {
                graph.add_pass(*state.lightCull);
            }
        }
        graph.add_pass(*state.forwardBlend);
        multisampledHdr = true;
    }
    if (lit && stateOfView.worldSprites) {
        graph.add_pass(*state.worldSprites);
        multisampledHdr = true;
    }
    if (stateOfView.drawDebug && (stateOfView.debugDepthTestedVertices + stateOfView.debugOverlayVertices) > 0) {
        graph.add_pass(*state.debugDraw);
        multisampledHdr = true;
    }
    // With no pass in the multisampled HDR, tonemap creates and clears the single-sample hdr as without MSAA.
    if (multisampled && multisampledHdr) {
        graph.add_pass(*state.msaaHdrResolve);
    }
    if (step.advance) {
        graph.add_pass(*state.exposureHistogram);
        graph.add_pass(*state.exposureAdapt);
    }
    if (stateOfView.bloom) {
        for (u32 mip = 0; mip < BLOOM_MIP_COUNT; ++mip) {
            graph.add_pass(*state.bloomDown[mip]);
        }
        for (u32 mip = BLOOM_MIP_COUNT - 1; mip > 0; --mip) {
            graph.add_pass(*state.bloomUp[mip - 1]);
        }
    }
    graph.add_pass(*state.tonemap);
    if (stateOfView.fxaa) {
        graph.add_pass(*state.fxaa);
    }
    if (lit && stateOfView.screenSprites) {
        graph.add_pass(*state.screenSprites);
    }
    // Blend in the view's display space after AA. The ordinary blit still handles target encoding and placement.
    if (!stateOfView.selection.bounds.is_empty()) {
        graph.add_pass(*state.selectionMask);
    }
    if (!stateOfView.selection.bounds.is_empty() || shared.graph.selectionVolumes != INVALID_GRAPH_RESOURCE) {
        graph.add_pass(*state.selectionEdge);
    }
    if (!shared.graph.ldrIsTarget) {
        core::result<nvrhi::IGraphicsPipeline *> blitPipeline = state.pipelines->blit(stateOfView.targetFormat);
        state.blit->set_pipeline(blitPipeline.has_value() ? blitPipeline.value() : nullptr);
        graph.add_pass(*state.blit);
    }
    // The game UI after the blit (19_ui_system.md 13.3).
    static_cast<void>(add_ui_pass(state, stateOfView));

    graph.compile(*state.pool, state.frameIndex);
    refuse_unavailable_msaa_targets(state, stateOfView);
    // The view's own share of the frame: the draw calls its graph records, and the target its passes are timed
    // under (resolved into its view_stats when the frame ends).
    const render_target_id target = stateOfView.target;
    const u32 drawCallsBefore = state.stats.drawCalls;
    if (state.timers != nullptr) {
        state.timers->set_target(target);
    }
    graph.execute(*state.commandList, *state.framebuffers, stateOfView.constants, state.stats, state.timers.get());

    // The owned target depth holds this frame's scene depth even when no pass bound it (a view smaller than the
    // target or with nothing to draw, or a pass that skipped itself): cleared to the far plane (reverse-Z: 0)
    // instead of keeping an earlier frame's contents. Under MSAA only msaa_depth_resolve binds it (depthCleared then
    // tells of the multisampled depth), and it says so in resolvedDepthWritten.
    const bool depthWritten = multisampled ? stateOfView.resolvedDepthWritten : stateOfView.depthCleared;
    const bool targetDepthWritten = drawsTargetDepth && depthWritten;
    if (stateOfView.targetDepth != nullptr && !targetDepthWritten) {
        state.commandList->clearDepthStencilTexture(
          stateOfView.targetDepth,
          nvrhi::AllSubresources,
          true,
          0.0f,
          false,
          0
        );
        if (multisampled) {
            stateOfView.resolvedDepthWritten = true;
        } else {
            stateOfView.depthCleared = true;
        }
    }
    ++state.stats.viewsRendered;
    if (state.stats.views.size() < state.stats.views.INLINE_CAPACITY) {
        view_stats rendered = {};
        rendered.target = target;
        rendered.drawCalls = state.stats.drawCalls - drawCallsBefore;
        state.stats.views.push_back(rendered);
    }
}

/// <summary>
/// Clears 'texture' to 'value', already in its encoding. A transfer clear where 'transferable'; otherwise (a back
/// buffer that cannot be a transfer destination: a Vulkan surface may not offer TRANSFER_DST usage, and
/// clearTextureFloat would then be invalid) a render pass whose fullscreen triangle writes the colour through the
/// back-buffer clear pipeline. Both store the same value. False when the render pass could not be set up.
/// </summary>
bool record_colour_clear(renderer_state &state, nvrhi::ITexture *texture, const math::vec4 &value, bool transferable) {
    static_assert(sizeof(math::vec4) == gpu::DRAW_CONSTANTS_SIZE, "the clear pushes one float4");
    if (transferable) {
        state.commandList->clearTextureFloat(
          texture,
          nvrhi::AllSubresources,
          nvrhi::Color(value.x, value.y, value.z, value.w)
        );
        return true;
    }

    nvrhi::FramebufferDesc framebufferDesc = {};
    framebufferDesc.addColorAttachment(texture);
    nvrhi::IFramebuffer *framebuffer = state.framebuffers->get(framebufferDesc);
    if (framebuffer == nullptr || state.backBufferClearPipeline == nullptr) {
        return false;
    }
    nvrhi::GraphicsState graphics = {};
    graphics.pipeline = state.backBufferClearPipeline;
    graphics.framebuffer = framebuffer;
    graphics.viewport.addViewportAndScissorRect(framebuffer->getFramebufferInfo().getViewport());
    graphics.addBindingSet(state.backBufferClearBindings);
    state.commandList->setGraphicsState(graphics);
    state.commandList->setPushConstants(&value, sizeof(value));
    nvrhi::DrawArguments arguments = {};
    arguments.vertexCount = 3;
    state.commandList->draw(arguments);
    ++state.stats.drawCalls;
    return true;
}

/// <summary>
/// Clears the acquired back buffer to set_back_buffer_clear's colour, already in the swapchain's encoding
/// (code sweep F374), with record_colour_clear.
/// </summary>
void record_back_buffer_clear(renderer_state &state, const rhi::swapchain &swapchain, nvrhi::ITexture *backBuffer) {
    state.commandList->beginMarker("clear_back_buffer");
    const bool transferable = swapchain.back_buffer_transfer_destination();
    if (record_colour_clear(state, backBuffer, state.backBufferClearValue, transferable)) {
        state.stats.backBufferCleared = true;
    }
    state.commandList->endMarker();
}

/// <summary>
/// Clears the view's target to opaque black with record_colour_clear. A clear the device cannot record (no framebuffer
/// or no clear pipeline) is skipped without a WARN, as the back buffer's is.
/// </summary>
void clear_target_to_black(renderer_state &state, const frame_view_state &stateOfView) {
    const bool transferable = stateOfView.target.is_valid() || state.desc.swapchain->back_buffer_transfer_destination();
    record_colour_clear(state, stateOfView.targetTexture, OPAQUE_BLACK, transferable);
}

/// <summary>
/// A UI-only view (prepare_ui_only_views; 19_ui_system.md 13.4, 13.18): the target cleared to opaque black, then a
/// graph of ui_pass alone when the view has lists to draw. It is no camera view, so it adds nothing to
/// render_stats::viewsRendered or views; its passes are timed under its target. A clear the device cannot record (no
/// framebuffer or no clear pipeline) is skipped without a WARN, as the back buffer's is; the view still counts.
/// </summary>
void render_ui_only_view(renderer_state &state, frame_view_state &stateOfView, const render_scene &scene) {
    pass_shared &shared = state.shared;
    shared.scene = &scene;
    shared.view = &stateOfView;
    shared.graph = view_graph_resources();
    shared.frameIndex = state.frameIndex;

    state.commandList->beginMarker("clear_ui_only_view");
    clear_target_to_black(state, stateOfView);
    state.commandList->endMarker();

    render_graph &graph = state.graph;
    graph.reset();
    shared.graph.target = graph.import_texture(stateOfView.targetTexture, "target");
    shared.graph.ldrIsTarget = stateOfView.targetFormat == rhi::texture_format::RGBA8_SRGB;
    if (!add_ui_pass(state, stateOfView)) {
        return;
    }
    graph.compile(*state.pool, state.frameIndex);
    if (state.timers != nullptr) {
        state.timers->set_target(stateOfView.target);
    }
    graph.execute(*state.commandList, *state.framebuffers, stateOfView.constants, state.stats, state.timers.get());
}

}

core::result<void> renderer::render(const render_scene &scene) {
    impl &state = *mImpl;
    CONJURE_ASSERT(state.renderThread == std::this_thread::get_id(), "renderer::render from a foreign thread");
    // The draw data belongs to this render() alone: every exit (device lost, a skipped acquire, a drawn
    // frame) drops it, so a later frame never draws data ImGui has since freed.
    ImDrawData *const imguiDrawData = std::exchange(state.imguiDrawData, nullptr);
    if (state.lost || state.desc.device->is_lost()) {
        state.lost = true;
        return device_lost_error();
    }
    nvrhi::IDevice &device = *state.device;
    rhi::swapchain *swapchain = state.desc.swapchain;
    ++state.frameIndex;
    state.stats.reset();
    state.resources->reset_counters();
    state.pool->reset_counters();

    // The scene's settings groups are sanitised once here, before step 0 reads the anti-aliasing group and before
    // any view reads the others. A frame skipped at the acquire below has still sanitised them, counted the clamps
    // in render_stats::settingsClamped and logged their WARNs.
    prepare_frame_settings(state, scene);

    // One world determinant per mesh, shared by the views, cascades and atlas tiles. A pair of
    // reflections in a hierarchy cancels. A singular transform keeps the ordinary winding.
    state.meshMirrored.resize(scene.meshes.size());
    bool needsMirrors = false;
    for (usize index = 0; index < scene.meshes.size(); ++index) {
        const bool mirrored = glm::determinant(math::mat3(scene.meshes[index].worldFromLocal)) < 0.0f;
        state.meshMirrored[index] = static_cast<u8>(mirrored);
        needsMirrors = needsMirrors || mirrored;
    }

    // 0. Anti-aliasing, before the acquire and so before the command list opens: a sample count whose pipelines
    //    are created now, or refused, never leaves a half-recorded frame (anti-aliasing design 2.2 decision 3). The
    //    count is the override's when set_anti_aliasing gave one, else this scene's group's, and holds for every
    //    view of the frame: a scene that changes the group renders the new count from its own frame on.
    state.frameMsaaSampleCount = settle_msaa_sample_count(state, needsMirrors);
    bool usingMirrors = needsMirrors;
    if (needsMirrors && state.frameMsaaSampleCount == 1) {
        // A failed attempt can cost seven driver calls. Space retries one second apart at 60 fps.
        constexpr u64 RETRY_FRAMES = 60;
        if (state.frameIndex >= state.retryMirroredAt) {
            const core::result<void> ready = state.pipelines->ensure_mirrored(1);
            if (!ready.has_value()) {
                if (state.desc.device->is_lost()) {
                    state.lost = true;
                    return device_lost_error();
                }
                state.retryMirroredAt = state.frameIndex + RETRY_FRAMES;
                if (state.mirroredWarning.update(true)) {
                    CONJURE_LOG_WARN(
                      LOG_RENDERER,
                      "{}. Using ordinary winding for reflected meshes. Retrying in {} frames.",
                      ready.get_error().message(),
                      RETRY_FRAMES
                    );
                }
            }
        }
        if (state.frameIndex < state.retryMirroredAt) {
            // The same signs feed every draw list and instance flag, including both shadow paths.
            std::fill(state.meshMirrored.begin(), state.meshMirrored.end(), u8{0});
            usingMirrors = false;
        }
    }

    // Keep any resources already made for the next attempt. Only hand a complete set
    // to this frame's views, even if a previous sample count worked. The sun is a normal light.
    skylight_resources *preparedSky = nullptr;
    if (scene.skylight && !scene.lights.empty()) {
        if (!state.sky) {
            state.sky = std::make_unique<skylight_resources>();
        }
        const auto ready = state.sky->prepare(state);
        if (!ready.has_value() && (ready.get_error().is(rhi::rhi_error::DEVICE_LOST) || state.desc.device->is_lost())) {
            state.lost = true;
            return device_lost_error();
        }
        if (state.skylightWarning.update(!ready.has_value())) {
            CONJURE_LOG_WARN(
              LOG_RENDERER,
              "{}. Keeping sunlight and using the scene's sky picture if available. Retrying Skylight next frame.",
              ready.get_error().message()
            );
        }
        if (ready.has_value()) {
            preparedSky = state.sky.get();
        }
    }

    // As for MSAA, create every needed pipeline before opening the command list. On a device refusal
    // leave the view intact, omit only its outline and retry on the next request.
    if (state.pipelines->graphics(graphics_variant::SELECTION_EDGE) == nullptr) {
        for (const render_view &view : scene.views) {
            if (view.outline == nullptr || (view.outline->members.empty() && view.outline->volumes.empty())) {
                continue;
            }
            const core::result<void> ready = state.pipelines->ensure_selection();
            if (state.selectionWarning.update(!ready.has_value())) {
                CONJURE_LOG_WARN(LOG_RENDERER, "selection outline unavailable: {}", ready.get_error().message());
            }
            break;
        }
    }

    // 1. begin_frame.
    nvrhi::ITexture *backBuffer = nullptr;
    if (swapchain != nullptr) {
        core::result<u32> acquired = swapchain->acquire();
        if (!acquired.has_value() && acquired.get_error().is(rhi::rhi_error::DEVICE_LOST)) {
            state.lost = true;
            return device_lost_error();
        }
        // A swapchain that is out of date (a minimised window, a resize that has not completed)
        // refuses every frame until it is resized: the first skipped frame is logged, the ones that
        // follow are not, and the next acquire that succeeds re-arms the warning (R19).
        if (state.acquireFailureWarning.update(!acquired.has_value())) {
            CONJURE_LOG_WARN(
              LOG_RENDERER,
              "frame {} skipped: {} (logged once until an acquire succeeds, every such frame counts its views "
              "in render_stats::viewsSkipped)",
              state.frameIndex,
              acquired.get_error().message()
            );
        }
        if (!acquired.has_value()) {
            state.stats.viewsSkipped = static_cast<u32>(scene.views.size());
            // OUT_OF_DATE asks for a resize (swapchain::acquire); the engine's frame loop answers the flag with one
            // to the window's framebuffer size (code sweep L-port-1). Nothing else would: no window event comes
            // when the surface changes at the same size.
            state.stats.swapchainOutOfDate = acquired.get_error().is(rhi::rhi_error::OUT_OF_DATE);
            return core::result<void>();
        }
        backBuffer = swapchain->back_buffer(acquired.value());
    }

    // Frames in flight (code sweep A6-2): the frame submitted MAX_FRAMES_IN_FLIGHT frames ago must have left the GPU
    // before this one records. The swapchain does not throttle a headless renderer at all, and the volatile view
    // constants and the timer ring hold that many frames only. A frame skipped at the acquire above submits nothing,
    // so it neither waits nor takes a slot, and it leaves the timer ring where it was (code sweep A6-1): the ring
    // resolves a frame's queries MAX_FRAMES_IN_FLIGHT submitted frames on, right after that frame's wait.
    // The RHI wait reports a device lost while the CPU waits for the GPU. Stop before recording
    // another frame or reusing resources from the unfinished submission.
    const u64 frameSlot = state.framesSubmitted % MAX_FRAMES_IN_FLIGHT;
    nvrhi::IEventQuery *const frameEvent = state.frameEvents[frameSlot].Get();
    if (!state.desc.device->wait_for_submission(state.frameSubmissions[frameSlot], *frameEvent).has_value()) {
        state.lost = true;
        return device_lost_error();
    }
    device.resetEventQuery(frameEvent);
    if (state.timers != nullptr) {
        state.timers->begin_frame();
    }
    state.desc.device->run_garbage_collection();
    state.commandList->open();

    // The clear comes before every view and the ImGui pass (code sweep F374): what none of them covers
    // shows the requested colour instead of whatever an older frame left in this back buffer.
    if (backBuffer != nullptr && state.backBufferClear.has_value()) {
        record_back_buffer_clear(state, *swapchain, backBuffer);
    }
    const upload_report uploads = state.resources->flush_uploads(
      *state.commandList,
      state.frameIndex,
      UPLOAD_BUDGET_BYTES_PER_FRAME
    );
    state.stats.uploadsCompleted = uploads.completed;
    state.stats.uploadsPending = uploads.pending;
    state.stats.uploadBytes = uploads.bytes;
    state.resources->collect(state.frameIndex);

    // 2. prepare and 3. the graphs. No cache lock is held here: resolve_* lock per call and the
    //    references they return live until the next collect(), so jobs the render thread helps with
    //    inside parallel_for may call upload_* / release_* without deadlocking (design 5).
    if (preparedSky) {
        preparedSky->update(state, scene);
    }
    prepare_frame(state, scene, backBuffer, preparedSky);
    const u32 uiListsRefusedBeforeGraphs = state.stats.uiListsRefused;
    for (frame_view_state &view : state.prepared_views()) {
        if (view.uiOnly) {
            render_ui_only_view(state, view, scene);
        } else {
            render_view_graph(state, view, scene);
        }
    }
    const u32 uiListsUndrawable = state.stats.uiListsRefused - uiListsRefusedBeforeGraphs;
    if (state.uiDeviceRefusalWarning.update(uiListsUndrawable > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{} UI list(s) not drawn: the device refused the UI pipeline of their target or the UI buffers (logged "
          "once until a frame without such a list, render_stats::uiListsRefused counts every frame)",
          uiListsUndrawable
        );
    }
    if (state.uiCommandWarning.update(state.stats.uiCommandsRefused > 0)) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "{} UI command(s) refused: an index range past the list, an index past its vertices, an unknown material "
          "or an SDF edge gain that is negative, not finite or 2^20 or more (logged once until a frame without one, "
          "render_stats::uiCommandsRefused counts every frame)",
          state.stats.uiCommandsRefused
        );
    }
    state.stats.msaaSampleCount = state.stats.viewsRendered > 0 ? state.frameMsaaSampleCount : 1u;

    // 4. ImGui into the swapchain.
#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    if (state.imgui != nullptr && imguiDrawData != nullptr && backBuffer != nullptr) {
        nvrhi::FramebufferDesc desc = {};
        desc.addColorAttachment(backBuffer);
        nvrhi::IFramebuffer *framebuffer = state.framebuffers->get(desc);
        if (framebuffer != nullptr) {
            state.commandList->beginMarker("imgui");
            state.imgui->render(imguiDrawData, framebuffer, *state.commandList);
            state.commandList->endMarker();
            state.stats.drawCalls += state.imgui->stats().drawCalls;
        }
    }
#else
    CONJURE_UNUSED(imguiDrawData);
#endif

    // 5. end_frame.
    state.commandList->close();
    nvrhi::ICommandList *frameList = state.commandList.Get();
    state.frameSubmissions[frameSlot] = device.executeCommandLists(&frameList, 1);
    device.setEventQuery(frameEvent, nvrhi::CommandQueue::Graphics);
    ++state.framesSubmitted;
    if (swapchain != nullptr) {
        core::result<void> presented = swapchain->present();
        state.stats.presented = presented.has_value();
        if (!presented.has_value() && presented.get_error().is(rhi::rhi_error::DEVICE_LOST)) {
            state.lost = true;
            return device_lost_error();
        }
        if (!presented.has_value() && presented.get_error().is(rhi::rhi_error::OUT_OF_DATE)) {
            state.stats.swapchainOutOfDate = true;     // answered like an out-of-date acquire
        }
        // Like the acquire: logged when presenting starts to fail, armed again by a present that
        // succeeds (R19). The frame was recorded and executed either way.
        if (state.presentFailureWarning.update(!presented.has_value())) {
            CONJURE_LOG_WARN(
              LOG_RENDERER,
              "frame {}: present failed: {} (logged once until a present succeeds)",
              state.frameIndex,
              presented.get_error().message()
            );
        }
    }
    if (state.desc.device->is_lost()) {
        state.lost = true;
        return device_lost_error();
    }
    if (usingMirrors && state.stats.viewsRendered > 0 && (swapchain == nullptr || state.stats.presented)) {
        state.mirroredWarning = {};
    }
    state.pool->end_frame(state.frameIndex);
    state.bindingSets->end_frame(state.frameIndex);
    state.stats.transientTexturesLive = state.pool->live_texture_count();
    state.stats.transientTexturesCreated = state.pool->textures_created();
    state.stats.fallbacksUsed = state.resources->fallbacks_used();
    if (state.timers != nullptr) {
        for (const pass_timing &timing : state.timers->resolved()) {
            if (state.stats.passTimings.size() < state.stats.passTimings.INLINE_CAPACITY) {
                state.stats.passTimings.push_back(timing);
            }
        }
        // The null device creates and resolves timer queries but reads 0: its timings are no measurement.
        state.stats.gpuTimed = state.desc.device->backend() != rhi::graphics_backend::NULL_DEVICE;
        state.stats.passTimingsWhole = state.timers->whole();
        // A view loses its time only to a pass of its own that went untimed: another view's (one past the cap)
        // leaves it timed.
        state.timers->resolve_views(
          std::span<view_stats>(state.stats.views.data(), state.stats.views.size()),
          state.stats.gpuTimed
        );
    }
    return core::result<void>();
}

/*===========================================================================*/
/*===========================================================================*/
// Events

core::result<void> renderer::resize_swapchain(math::uvec2 size) {
    impl &state = *mImpl;
    CONJURE_ASSERT(
      state.renderThread == std::this_thread::get_id(),
      "renderer::resize_swapchain from a foreign thread"
    );
    rhi::swapchain *swapchain = state.desc.swapchain;
    if (swapchain == nullptr) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "resize_swapchain: the renderer has no swapchain");
    }
    // The order is the point (code sweep F044): the cached framebuffers reference the back buffers, and
    // neither DXGI nor the null backend recreates buffers that are still referenced. The last frame's command
    // list references the framebuffers in turn, so the GPU goes idle first and the collection that follows
    // lets the device release what that command list held.
    if (!state.desc.device->is_lost()) {
        state.desc.device->wait_idle();
    }
    state.framebuffers->clear();
    state.bindingSets->clear();
    state.desc.device->run_garbage_collection();
    return swapchain->resize(size.x, size.y);
}

void renderer::on_device_lost() {
    impl &state = *mImpl;
    state.lost = true;
    state.framebuffers->clear();
    state.bindingSets->clear();
    state.pool->clear();
    state.resources->drop_all();
    CONJURE_LOG_ERROR(LOG_RENDERER, "device lost: GPU mirrors dropped, rendering stopped");
}

void renderer::set_imgui_draw_data(ImDrawData *drawData) noexcept {
    mImpl->imguiDrawData = drawData;
}

void renderer::set_back_buffer_clear(std::optional<math::vec4> colour) noexcept {
    impl &state = *mImpl;
    state.backBufferClear = colour;
    if (colour.has_value()) {
        state.backBufferClearValue = display_clear_value(*colour, swapchain_format(state.desc.swapchain));
    }
}

void renderer::set_anti_aliasing(const anti_aliasing_settings &settings) noexcept {
    impl &state = *mImpl;
    CONJURE_ASSERT(
      state.renderThread == std::this_thread::get_id(),
      "renderer::set_anti_aliasing from a foreign thread"
    );
    anti_aliasing_settings value = settings;
    const std::string_view clampedField = sanitise(value);
    if (state.antiAliasingSanitizeWarning.update(!clampedField.empty())) {
        CONJURE_LOG_WARN(
          LOG_RENDERER,
          "set_anti_aliasing: {} is out of range and was clamped (logged once until a call gives a valid value)",
          clampedField
        );
    }
    state.antiAliasingOverride = value;
    state.hasAntiAliasingOverride = true;
}

void renderer::clear_anti_aliasing_override() noexcept {
    impl &state = *mImpl;
    CONJURE_ASSERT(
      state.renderThread == std::this_thread::get_id(),
      "renderer::clear_anti_aliasing_override from a foreign thread"
    );
    state.hasAntiAliasingOverride = false;
}

const anti_aliasing_settings &renderer::anti_aliasing() const noexcept {
    const impl &state = *mImpl;
    CONJURE_ASSERT(state.renderThread == std::this_thread::get_id(), "renderer::anti_aliasing from a foreign thread");
    return effective_anti_aliasing(state);
}

u32 renderer::supported_msaa_sample_counts() const noexcept {
    const impl &state = *mImpl;
    CONJURE_ASSERT(
      state.renderThread == std::this_thread::get_id(),
      "renderer::supported_msaa_sample_counts from a foreign thread"
    );
    return (state.desc.device->capabilities().msaaSampleCounts & ~state.refusedMsaaCounts) | 1u;
}

std::optional<math::vec4> renderer::back_buffer_clear() const noexcept {
    return mImpl->backBufferClear;
}

/*===========================================================================*/
/*===========================================================================*/
// Readback

namespace {

    /// <summary>
    /// A staging texture mapped for reading by map_staging; the caller unmaps it.
    /// </summary>
    struct mapped_staging {
        const std::byte *rows = nullptr;
        usize rowPitch = 0;
    };

    /// <summary>
    /// Copies a whole texture of the given size into a new CPU-readable staging texture and waits for the
    /// GPU. Fails with renderer_error::RESOURCE_CREATION_FAILED when the device refuses the staging texture
    /// or the command list and with rhi_error::DEVICE_LOST when the device is lost during the wait. The
    /// errors name 'caller'.
    /// </summary>
    [[nodiscard]] core::result<nvrhi::StagingTextureHandle> copy_to_staging(
      renderer_state &state,
      nvrhi::ITexture &texture,
      math::uvec2 size,
      std::string_view caller
    ) {
        nvrhi::TextureDesc stagingDesc = {};
        stagingDesc.width = size.x;
        stagingDesc.height = size.y;
        stagingDesc.format = texture.getDesc().format;
        stagingDesc.dimension = nvrhi::TextureDimension::Texture2D;
        stagingDesc.mipLevels = 1;
        stagingDesc.arraySize = 1;
        stagingDesc.debugName = "read_back.staging";
        nvrhi::StagingTextureHandle staging = state.device->createStagingTexture(
          stagingDesc,
          nvrhi::CpuAccessMode::Read
        );
        if (staging == nullptr) {
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "{}: the device refused the staging texture",
              caller
            );
        }
        nvrhi::CommandListHandle commandList = state.device->createCommandList();
        if (commandList == nullptr) {
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "{}: the device refused a command list",
              caller
            );
        }
        commandList->open();
        commandList->copyTexture(staging, nvrhi::TextureSlice(), &texture, nvrhi::TextureSlice());
        commandList->close();
        nvrhi::ICommandList *copyList = commandList.Get();
        state.device->executeCommandLists(&copyList, 1);
        state.desc.device->wait_idle();
        if (state.desc.device->is_lost()) {
            state.lost = true;
            return device_lost_error();
        }
        return staging;
    }

    /// <summary>
    /// Maps a staging texture copy_to_staging filled. Fails with rhi_error::DEVICE_LOST when the device was
    /// lost and renderer_error::RESOURCE_CREATION_FAILED (naming 'caller') when it cannot be mapped.
    /// </summary>
    [[nodiscard]] core::result<mapped_staging> map_staging(
      renderer_state &state,
      nvrhi::IStagingTexture &staging,
      std::string_view caller
    ) {
        size_t rowPitch = 0;
        const void *mapped = state.device->mapStagingTexture(
          &staging,
          nvrhi::TextureSlice(),
          nvrhi::CpuAccessMode::Read,
          &rowPitch
        );
        // A blank image would read as a successful capture of a black frame (or an empty depth buffer).
        if (mapped == nullptr) {
            if (state.desc.device->is_lost()) {
                state.lost = true;
                return device_lost_error();
            }
            return core::make_error(
              renderer_error::RESOURCE_CREATION_FAILED,
              "{}: the staging texture could not be mapped",
              caller
            );
        }
        mapped_staging result = {};
        result.rows = static_cast<const std::byte *>(mapped);
        result.rowPitch = rowPitch;
        return result;
    }
}

core::result<core::image> renderer::read_back(render_target_id target) {
    impl &state = *mImpl;
    std::unique_ptr<render_target> *slot = state.targets.find(target);
    if (slot == nullptr || *slot == nullptr) {
        return core::make_error(core::error_code::NOT_FOUND, "read_back: unknown render target");
    }
    if (state.lost || state.desc.device->is_lost()) {
        state.lost = true;
        return device_lost_error();
    }
    const render_target::impl &targetState = renderer_access::state(**slot);
    const math::uvec2 size = targetState.desc.size;
    const rhi::texture_format format = targetState.desc.colourFormat;

    CONJURE_TRY_ASSIGN(
      const nvrhi::StagingTextureHandle staging,
      copy_to_staging(state, *targetState.colour, size, "read_back")
    );
    CONJURE_TRY_ASSIGN(const mapped_staging mapped, map_staging(state, *staging, "read_back"));

    core::image image(size.x, size.y);
    const u32 bytesPerPixel = rhi::bytes_per_pixel(format);
    for (u32 y = 0; y < size.y; ++y) {
        const std::byte *row = mapped.rows + static_cast<usize>(y) * mapped.rowPitch;
        for (u32 x = 0; x < size.x; ++x) {
            const std::byte *texel = row + static_cast<usize>(x) * bytesPerPixel;
            image.set_pixel(x, y, decode_read_back_texel(format, texel));
        }
    }
    state.device->unmapStagingTexture(staging);
    return image;
}

core::result<depth_read_back> renderer::read_back_depth(render_target_id target) {
    impl &state = *mImpl;
    std::unique_ptr<render_target> *slot = state.targets.find(target);
    if (slot == nullptr || *slot == nullptr) {
        return core::make_error(core::error_code::NOT_FOUND, "read_back_depth: unknown render target");
    }
    const render_target::impl &targetState = renderer_access::state(**slot);
    if (targetState.depth == nullptr) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "read_back_depth: the render target was created without depth"
        );
    }
    if (state.lost || state.desc.device->is_lost()) {
        state.lost = true;
        return device_lost_error();
    }
    depth_read_back result = {};
    result.size = targetState.desc.size;
    const usize rowLength = static_cast<usize>(result.size.x);
    result.depth.assign(rowLength * static_cast<usize>(result.size.y), 0.0f);
    // A texture no view has rendered into has no defined contents on every backend: it reads as the far
    // plane, as the header promises, without a copy.
    if (targetState.depthOwnerFrame == 0) {
        return result;
    }

    CONJURE_TRY_ASSIGN(
      const nvrhi::StagingTextureHandle staging,
      copy_to_staging(state, *targetState.depth, result.size, "read_back_depth")
    );
    CONJURE_TRY_ASSIGN(const mapped_staging mapped, map_staging(state, *staging, "read_back_depth"));
    for (u32 y = 0; y < result.size.y; ++y) {
        const std::byte *row = mapped.rows + static_cast<usize>(y) * mapped.rowPitch;
        std::memcpy(result.depth.data() + static_cast<usize>(y) * rowLength, row, rowLength * sizeof(f32));
    }
    state.device->unmapStagingTexture(staging);
    return result;
}

/*===========================================================================*/
/*===========================================================================*/
// Accessors

const render_stats &renderer::stats() const noexcept {
    return mImpl->stats;
}

bool renderer::selection_unavailable() const noexcept {
    return mImpl->selectionWarning.active;
}

imgui_renderer *renderer::imgui() noexcept {
#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    return mImpl->imgui.get();
#else
    return nullptr;
#endif
}

rhi::device &renderer::device() const noexcept {
    return *mImpl->desc.device;
}

const renderer_desc &renderer::desc() const noexcept {
    return mImpl->desc;
}

bool renderer::is_lost() const noexcept {
    return mImpl->lost;
}

u32 renderer::pending_upload_count() const {
    return mImpl->resources->pending_count();
}

u64 renderer::frame_count() const noexcept {
    return mImpl->frameIndex;
}

}
