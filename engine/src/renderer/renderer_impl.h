#pragma once

#include "renderer/binding_layouts.h"
#include "renderer/culling.h"
#include "renderer/draw_list_builder.h"
#include "renderer/exposure_math.h"
#include "renderer/frame_resources.h"
#include "renderer/framebuffer_cache.h"
#include "renderer/gpu_resource_cache.h"
#include "renderer/gpu_types.h"
#include "renderer/particle_batch.h"
#include "renderer/passes/passes.h"
#include "renderer/pipeline_cache.h"
#include "renderer/render_graph.h"
#include "renderer/render_target_impl.h"
#include "renderer/shadows/shadow_atlas_allocator.h"
#include "renderer/skylight.h"
#include "renderer/timer_ring.h"
#include "renderer/transient_pool.h"
#include "renderer/warn_latch.h"

#include "conjure/renderer/imgui_renderer.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/sprite_batch.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/containers/slot_map.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <vector>

// The private state of renderer (renderer.cpp). Members are declared in reverse destruction order:
// the pass objects and caches that hold NVRHI handles die before the device-owning rhi objects the
// renderer borrows, and the resource cache dies after the render targets that registered textures in it.
// Every per-frame list below is scratch that persists across frames and is reset in place, so a
// steady-state frame allocates nothing (02_renderer.md "steady-state frames do not allocate").

namespace conjure::renderer {

    /// <summary>
    /// The settings groups of the frame: the scene's groups as the frame renders them, copied from
    /// render_scene and sanitised once at the start of the frame, and the warnings of the clamps. A clamp is
    /// logged when it starts and not again until the group has been seen valid (R19).
    /// </summary>
    struct frame_settings {
        render_settings settings = {};
        // One per render_settings_group: the scene's group was clamped.
        std::array<warn_latch, static_cast<usize>(render_settings_group::COUNT)> sceneClampWarnings = {};
        view_warn_latch viewPostProcessClampWarning = {};   // per view index: its post-process override was clamped
        view_warn_latch viewSsaoClampWarning = {};          // per view index: its SSAO override was clamped
    };

    struct renderer_state {
        renderer_desc desc = {};
        nvrhi::IDevice *device = nullptr;
        bool lost = false;
        u64 frameIndex = 0;
        std::thread::id renderThread = {};
        render_stats stats = {};

        binding_layouts layouts = {};
        std::unique_ptr<pipeline_cache> pipelines = nullptr;
        std::unique_ptr<framebuffer_cache> framebuffers = nullptr;
        std::unique_ptr<transient_pool> pool = nullptr;
        std::unique_ptr<binding_set_cache> bindingSets = nullptr;
        std::unique_ptr<gpu_resource_cache> resources = nullptr;
        std::unique_ptr<skylight_resources> sky = nullptr;
        frame_resources frame = {};
        exposure::histories exposureHistory = {};
        std::unique_ptr<timer_ring> timers = nullptr;
        // One event query and submission id per frame in flight, set after each submitted frame: render() waits
        // for the slot's frame (submitted MAX_FRAMES_IN_FLIGHT frames earlier) through rhi::device::wait_for_submission
        // before it records (code sweep A6-2). A submission id of 0 is a slot no frame has used yet.
        std::array<nvrhi::EventQueryHandle, MAX_FRAMES_IN_FLIGHT> frameEvents = {};
        std::array<u64, MAX_FRAMES_IN_FLIGHT> frameSubmissions = {};
        u64 framesSubmitted = 0;                                  // frames whose command list render() executed
        nvrhi::CommandListHandle commandList = nullptr;
        nvrhi::SamplerHandle shadowSampler = nullptr;
        nvrhi::SamplerHandle linearClampSampler = nullptr;
        nvrhi::SamplerHandle pointClampSampler = nullptr;

        render_scene_pair pair = {};
        std::vector<render_view> submittedViews = {};             // submit_view(): taken by the next end_extract()
        core::slot_map<std::unique_ptr<render_target>, render_target_id> targets = {};
        sprite_batcher sprites = {};
        // The sprite indices of a frame with a view that draws only some of the world sprites (prepare_world_sprites):
        // the batcher's, then each such view's own. Empty in every other frame, which uploads the batcher's.
        std::vector<u32> spriteIndices = {};
        particle_batch particles = {};
        shadow_atlas_allocator atlas;
        std::vector<gpu::instance> instanceData = {};
        std::vector<u8> meshMirrored = {};                        // one sign per submitted mesh across all views
        std::vector<frame_view_state> views = {};                 // pool; the first preparedViewCount are this frame's
        u32 preparedViewCount = 0;
        std::vector<u32> visible = {};
        cull_scratch cullScratch = {};
        std::vector<u32> lightOrder = {};
        draw_list_builder drawLists = {};
        std::vector<gpu::light> lightData = {};
        std::vector<gpu::shadow_tile> tileData = {};
        std::vector<gpu::shadow_tile> atlasTileData = {};        // scene-wide atlas tiles of this frame
        std::vector<u32> lightTileBase = {};                      // per scene light: first atlas tile or INVALID_INDEX
        std::vector<u32> shadowCasters = {};                      // scene indices of the local casters, by importance
        std::vector<atlas_request> atlasRequests = {};
        std::vector<u32> atlasRequestLights = {};                 // scene light index per request
        core::flat_hash_map<u64, u32> atlasKeyOccurrences = {};  // lights sharing an atlas key this frame
        // The atlas content key (prepare_frame, prepare_view): a view's caster mask (its own layerMask with
        // ISOLATED_SHADOWS, else atlasSharedMask) ANDed with atlasCasterLayers. A view prepared with shadows
        // re-renders the atlas when its key differs from the one the atlas holds after the views before it.
        u32 atlasSharedMask = 0;                                  // OR of the shadowing views' masks, isolated aside
        u32 atlasCasterLayers = ~0u;                              // OR of the casting meshes' masks; ~0u: not scanned
        u32 atlasContentKey = 0;                                  // key of the last atlas render recorded this frame
        bool atlasContentValid = false;                           // a prepared view recorded an atlas render
        bool atlasMultiKey = false;                               // the shadowing views have more than one key
        u32 atlasCandidateMask = 0;                               // OR of the keys: the first render culls with it
        // Multi-key frames: the first atlas render's per-tile casters under atlasCandidateMask, which later
        // renders filter by their key instead of culling the scene again. Tile t's candidates are
        // [atlasCandidateOffsets[t], atlasCandidateOffsets[t + 1]); both keep their capacity across frames.
        std::vector<u32> atlasCandidates = {};
        std::vector<u32> atlasCandidateOffsets = {};
        // The warnings of the frame path: each is logged when its condition starts and armed again once
        // the condition has been seen to end (warn_latch.h, 02_renderer.md R19).
        warn_latch viewOverflowWarning = {};                      // more views than MAX_VIEWS
        warn_latch lightOverflowWarning = {};                     // more lights than MAX_LIGHTS_PER_VIEW
        warn_latch acquireFailureWarning = {};                    // swapchain::acquire refused, device not lost
        warn_latch presentFailureWarning = {};                    // swapchain::present refused, device not lost
        view_warn_latch invalidCameraWarning = {};                // per view index: the camera was clamped
        view_warn_latch unknownTargetWarning = {};                // per view index: the render target is unknown
        // Game UI (docs/design/19_ui_system.md 13.3): a list names a target that is not display-referred, a list
        // names a target no view rendered into, a view's lists hold 2^32 vertices or indices or more, the device
        // refused a view's UI pipeline or buffers, a command was refused.
        warn_latch uiTargetFormatWarning = {};
        warn_latch uiWithoutViewWarning = {};
        warn_latch uiOversizedListWarning = {};
        warn_latch uiDeviceRefusalWarning = {};
        warn_latch uiCommandWarning = {};
        warn_latch selectionWarning = {};
        warn_latch skylightWarning = {};
        warn_latch mirroredWarning = {};
        u64 retryMirroredAt = 0;                                 // next frame allowed to retry the 1x set
        // Filled by renderer::render before the views are prepared; the frame path reads the scene's
        // settings groups only from here, never from the render_scene. Holds the clamp warnings of R19.
        frame_settings frameSettings = {};
        bool warnedNoSwapchain = false;                           // once: a headless renderer stays headless
        // Anti-aliasing: the run-time override (set_anti_aliasing, sanitised; read only while
        // hasAntiAliasingOverride, which clear_anti_aliasing_override drops), above the scene's group in
        // frameSettings.settings.antiAliasing (renderer_desc::antiAliasing until the first frame); the sample counts
        // refused for the renderer's lifetime (bit value = count; a refused pipeline or multisampled frame target,
        // never retried, bit 1 never set); and the count step 0 of render() settled for this frame's views.
        anti_aliasing_settings antiAliasingOverride = {};
        bool hasAntiAliasingOverride = false;
        u32 refusedMsaaCounts = 0;
        u32 frameMsaaSampleCount = 1;
        warn_latch msaaFallbackWarning = {};                      // the frame renders fewer samples than requested
        warn_latch antiAliasingSanitizeWarning = {};              // desc or set_anti_aliasing value out of range

        pass_shared shared = {};
        render_graph graph = {};
        std::array<std::unique_ptr<shadow_cascade_pass>, MAX_SHADOW_CASCADES> cascadePasses = {};
        std::unique_ptr<shadow_atlas_pass> atlasPass = nullptr;
        std::unique_ptr<depth_prepass> prepass = nullptr;
        std::unique_ptr<msaa_depth_resolve_pass> msaaDepthResolve = nullptr;
        std::unique_ptr<light_cull_pass> lightCull = nullptr;
        std::unique_ptr<ssao_gtao_pass> ssao = nullptr;
        std::unique_ptr<ssao_blur_pass> ssaoBlurH = nullptr;
        std::unique_ptr<ssao_blur_pass> ssaoBlurV = nullptr;
        std::unique_ptr<forward_pass> forwardOpaque = nullptr;
        std::unique_ptr<skybox_pass> skybox = nullptr;
        std::unique_ptr<forward_pass> forwardBlend = nullptr;
        std::unique_ptr<sprite_pass> worldSprites = nullptr;
        std::unique_ptr<debug_draw_pass> debugDraw = nullptr;
        std::unique_ptr<msaa_hdr_resolve_pass> msaaHdrResolve = nullptr;
        std::unique_ptr<exposure_histogram_pass> exposureHistogram = nullptr;
        std::unique_ptr<exposure_adapt_pass> exposureAdapt = nullptr;
        std::array<std::unique_ptr<bloom_down_pass>, BLOOM_MIP_COUNT> bloomDown = {};
        std::array<std::unique_ptr<bloom_up_pass>, BLOOM_MIP_COUNT - 1> bloomUp = {};
        std::unique_ptr<tonemap_pass> tonemap = nullptr;
        std::unique_ptr<fxaa_pass> fxaa = nullptr;
        std::unique_ptr<selection_mask_pass> selectionMask = nullptr;
        std::unique_ptr<selection_edge_pass> selectionEdge = nullptr;
        std::unique_ptr<sprite_pass> screenSprites = nullptr;
        std::unique_ptr<blit_pass> blit = nullptr;
        std::unique_ptr<ui_pass> ui = nullptr;

        ImDrawData *imguiDrawData = nullptr;
        std::optional<math::vec4> backBufferClear = std::nullopt;     // set_back_buffer_clear(), display-referred
        math::vec4 backBufferClearValue = math::vec4(0.0f);           // the same colour in the swapchain's encoding
        // The render-pass clear of back buffers that cannot be transfer destinations (swapchain renderers only):
        // the pipeline belongs to the pipeline cache, the binding set holds its push constants.
        nvrhi::IGraphicsPipeline *backBufferClearPipeline = nullptr;
        nvrhi::BindingSetHandle backBufferClearBindings = nullptr;
#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
        std::unique_ptr<imgui_renderer> imgui = nullptr;
#endif

        explicit renderer_state(u32 atlasResolution) :
            atlas(atlasResolution) {}

        /// <summary>
        /// The views prepared this frame, in scene order.
        /// </summary>
        [[nodiscard]] std::span<frame_view_state> prepared_views() noexcept {
            return std::span<frame_view_state>(views.data(), preparedViewCount);
        }

        /// <summary>
        /// The next view state of this frame, reset in place; a state object is created only when
        /// the renderer has never prepared that many views. The caller commits it with
        /// ++preparedViewCount once the view is prepared, or leaves it for the next view when skipped.
        /// </summary>
        [[nodiscard]] frame_view_state &next_view_state() {
            if (views.size() <= preparedViewCount) {
                views.emplace_back();
            }
            frame_view_state &stateOfView = views[preparedViewCount];
            stateOfView.reset();
            return stateOfView;
        }
    };

    struct renderer::impl final : renderer_state {
        using renderer_state::renderer_state;
    };

    /// <summary>
    /// Lets renderer.cpp reach the private state of render_target (the access key named in its header).
    /// </summary>
    struct renderer_access {
        [[nodiscard]] static render_target::impl &state(render_target &target) noexcept {
            return *target.mImpl;
        }
    };
}
