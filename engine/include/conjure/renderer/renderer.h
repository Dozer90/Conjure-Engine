#pragma once

#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/containers/small_vector.h"
#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/swapchain.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>

// The renderer (docs/design/02_renderer.md 1, 3, 4.2, 5, 6, 7): a render graph over the rhi that
// turns a render_scene into one command list per frame. Owns the render_scene_pair (R8), every GPU
// mirror of the renderer asset types (R10), the render targets and the ImGui backend (R16).
//
// Threading: create, render, destroy, find_*, create_render_target, read_back, read_back_depth, set_anti_aliasing,
// clear_anti_aliasing_override, anti_aliasing, supported_msaa_sample_counts and the extract calls belong to the
// render thread (the main thread in v1). upload_* and release_* may be called from any thread: the payload is
// copied at enqueue time and the GPU objects are created at the start of the next render(). Culling, sorting and
// instance filling run on jobs inside render().

struct ImDrawData;

namespace conjure::renderer {

    class imgui_renderer;

    struct renderer_desc {
        rhi::device *device = nullptr;              // non-owning, must outlive the renderer
        rhi::swapchain *swapchain = nullptr;        // null = headless (views must target render targets)
        rhi::shader_library *shaders = nullptr;     // non-owning
        core::jobs::job_system *jobs = nullptr;     // null = serial culling / sorting
        u32 cascadeResolution = 2048;               // texels per cascade slice
        // Edge of the local-light shadow atlas; clamped to [256, 16384] and rounded down to a power of
        // two (WARN when changed). desc() reports the value given here.
        u32 atlasResolution = 4096;
        // The anti-aliasing the renderer is created for (the engine passes the project's default): anti_aliasing()
        // until the first render() brings a scene's group or set_anti_aliasing() an override. create() sanitises it
        // (WARN when changed) and builds the MSAA pipelines of the count the device gives for it
        // (effective_msaa_sample_count over rhi::device_capabilities::msaaSampleCounts, so a count the device lacks
        // creates at the largest supported one below it without failing). desc() reports the value given here.
        anti_aliasing_settings antiAliasing = {};
        bool enableImGui = true;                    // ignored outside editor builds
    };

    /// <summary>
    /// GPU time of one executed pass (Development builds, devices with timer queries).
    /// </summary>
    struct pass_timing {
        const char *name = "";
        f32 gpuMilliseconds = 0.0f;
        render_target_id target = {};       // the target of the view the pass drew; invalid = the swapchain
    };

    /// <summary>
    /// What one view of the last render() drew, in the order it was rendered: the draw calls it recorded and, where
    /// render_stats::gpuTimed, the GPU time of the passes timed into its target, from the frame passTimings
    /// resolved (four submitted frames back: render() has waited for that frame to leave the GPU before it reads its
    /// timer queries, and a frame skipped at the acquire does not count).
    /// </summary>
    struct view_stats {
        render_target_id target = {};       // invalid = the swapchain
        u32 drawCalls = 0;
        f32 gpuMilliseconds = 0.0f;         // 0 unless gpuTimed
        bool gpuTimed = false;              // the device measures (gpuTimed), a timing of this target resolved and
                                            // no pass of it went untimed in that frame (never a partial sum)
    };

    /// <summary>
    /// What the last render() did. Fully populated on the null device too, which is how the tests
    /// observe the renderer. The counters of what a frame clamped (viewsSkipped, lightsDropped,
    /// spritesDropped, shadowTilesDropped, settingsClamped) are filled every frame. The log says less: the
    /// WARN about views, lights or sprites beyond their budget, about an unknown render target or about a
    /// settings group out of its range is logged when the problem starts and not again while it lasts
    /// (renderer::render), and dropped shadow tiles are not logged at all. Read the counters to follow a
    /// problem that lasts. A frame whose back buffer could not be acquired counts every view of the scene
    /// as skipped and the scene's settings groups it clamped (settingsClamped), sets swapchainOutOfDate when the
    /// swapchain answered OUT_OF_DATE, and fills nothing else.
    /// </summary>
    struct CONJURE_API render_stats {
        u32 viewsRendered = 0;
        // views not drawn: beyond MAX_VIEWS, an unknown render target, the swapchain of a headless
        // renderer, or every view of a frame whose back buffer could not be acquired
        u32 viewsSkipped = 0;
        u32 passesExecuted = 0;
        u32 passesCulled = 0;
        u32 drawCalls = 0;                  // every draw of the frame, the game UI's and ImGui's included
        u32 dispatches = 0;
        // instance records referenced by draws (summed over every pass, view and shadow map)
        u32 instancesDrawn = 0;
        u32 instancesCulled = 0;            // instances rejected by frustum or layer tests (sum over views)
        u32 trianglesDrawn = 0;             // the game UI's triangles included
        u32 lightsRendered = 0;
        u32 lightsDropped = 0;              // lights beyond MAX_LIGHTS_PER_VIEW (sum over the prepared views)
        u32 shadowCascadesRendered = 0;
        u32 shadowTilesAllocated = 0;
        u32 shadowTilesDropped = 0;
        u32 shadowTilesReused = 0;          // atlas tiles kept at last frame's coordinates (stable shadow maps)
        // settings groups clamped into their ranges (sanitise): each of the scene's groups once per frame,
        // however many views render it, plus each override group of a drawn view (render_view::settingsOverride)
        u32 settingsClamped = 0;
        u32 spritesDrawn = 0;
        // Per-view particle work: whole sprays rejected before individual tests and distinct texture bindings.
        u32 particleGroupsCulled = 0;
        u32 particleBindings = 0;
        // sprites of the scene beyond MAX_SPRITES_PER_FRAME (both spaces, counted once per frame, not per view)
        u32 spritesDropped = 0;
        u32 debugVerticesDrawn = 0;
        // Game UI (docs/design/19_ui_system.md 13.3). Lists ui_pass drew; lists not drawn: a target that is not
        // display-referred (renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED), a target no view of the frame rendered
        // into, 2^32 vertices or indices or more in one view, or a UI pipeline or buffer the device refused; commands
        // refused for an index range past the list, an index past its vertices, an unknown material or an SDF edge
        // gain out of range. Each refusal WARNs once until a frame without it.
        u32 uiListsDrawn = 0;
        u32 uiListsRefused = 0;
        u32 uiCommandsRefused = 0;
        // Game pictures no camera view rendered into, each given one UI-only view: cleared to opaque black, its game
        // UI drawn on it (19 13.4, 13.18). Not in viewsRendered or views, which count camera views.
        u32 uiOnlyViews = 0;
        u32 uploadsCompleted = 0;
        u32 uploadsPending = 0;
        // Resolutions to a fallback: a stale or unknown id, or a broken material reference (magenta). An empty
        // material slot, or one whose material is still loading or uploading, draws the default grey material and
        // is not counted.
        u32 fallbacksUsed = 0;
        u32 transientTexturesLive = 0;
        u32 transientTexturesCreated = 0;
        u64 uploadBytes = 0;
        // The MSAA sample count the frame's views rendered with: the requested count lowered to what the device
        // supports and the renderer has not refused (renderer::render); 1 when no view rendered.
        u32 msaaSampleCount = 1;
        bool backBufferCleared = false;     // set_back_buffer_clear's colour was cleared into the back buffer
        // The swapchain refused this frame's acquire or present with rhi_error::OUT_OF_DATE ("resize and try
        // again"). The engine's frame loop answers it with a resize to the window's framebuffer size in its next
        // frame, after the event pump; a host that drives render() itself calls resize_swapchain.
        bool swapchainOutOfDate = false;
        bool presented = false;             // swapchain accepted the frame, independent of VSync
        // Executed passes in order (every view); holds the largest frame, MAX_VIEWS full view graphs.
        core::small_vector<const char *, MAX_VIEWS * MAX_PASSES_PER_VIEW> passNames = {};
        core::small_vector<pass_timing, 48> passTimings = {};    // Development builds with timer queries
        // Every view rendered, its draw calls and GPU time (ImGui's draws, the back-buffer clear and uploads are
        // the frame's alone).
        core::small_vector<view_stats, MAX_VIEWS> views = {};
        // passTimings are a GPU's measurements: a timer ring exists (Development and Debug builds on a device with
        // timer queries) and the device is not the null device, whose queries create and resolve but read 0.
        bool gpuTimed = false;
        // Every pass of the frame passTimings came from was timed: none went past the timer ring's per-frame cap or
        // found its query refused or not ready, so their sum is the frame's whole GPU time.
        bool passTimingsWhole = false;

        /// <summary>
        /// Resets every counter and list.
        /// </summary>
        void reset() noexcept;

        /// <summary>
        /// True when a pass of this name executed.
        /// </summary>
        [[nodiscard]] bool executed(std::string_view passName) const noexcept;

        /// <summary>
        /// Number of executed passes with this name.
        /// </summary>
        [[nodiscard]] u32 count(std::string_view passName) const noexcept;

        /// <summary>
        /// The first view rendered into 'target' (invalid: the swapchain), or nullptr when none was.
        /// </summary>
        [[nodiscard]] const view_stats *view_of(render_target_id target) const noexcept;
    };

    class CONJURE_API renderer {
        private:
            struct impl;
            struct create_tag {};

            std::unique_ptr<impl> mImpl{};

        public:
            explicit renderer(create_tag);
            ~renderer();

            renderer(const renderer &) = delete;
            renderer &operator=(const renderer &) = delete;

        public:
            /// <summary>
            /// The first frame with a mirrored mesh requests the reversed winding pipelines for its sample count.
            /// This factory creates the initial pipelines, binding layouts, fallback resources, and BRDF LUT,
            /// including the multisampled pipelines for the count selected from desc.antiAliasing on this device
            /// (a count the device lacks is lowered, never a failure). A missing shader permutation fails creation
            /// with renderer_error::SHADER_NOT_FOUND naming the key; a device refusal with PIPELINE_CREATION_FAILED
            /// (naming the variant and, for a multisampled pipeline, the sample count) or RESOURCE_CREATION_FAILED;
            /// a missing device or shader library with INVALID_ARGUMENT.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<renderer>> create(const renderer_desc &desc);

            /// <summary>
            /// Queues an upload; safe from any thread. The payload bytes are copied into the upload record
            /// at enqueue time (R10). The returned id resolves to the fallback until the upload has run at
            /// the start of a later render(). Uploading again under an asset id already known replaces the
            /// GPU mirror and keeps the id.
            /// </summary>
            [[nodiscard]] gpu_mesh_id upload_mesh(const assets::asset_id &id, const mesh_asset &mesh);
            [[nodiscard]] gpu_texture_id upload_texture(const assets::asset_id &id, const texture_asset &texture);
            [[nodiscard]] gpu_material_id upload_material(const assets::asset_id &id, const material_asset &material);

            /// <summary>
            /// Preview one material's numbers and colours in every view. The next render uses the latest sample,
            /// keeping texture bindings and draw state. A null asset restores the latest uploaded values.
            /// </summary>
            void preview_material(const assets::asset_id &id, const material_desc &values);

            [[nodiscard]] gpu_environment_id upload_environment(
              const assets::asset_id &id,
              const environment_asset &env
            );

            /// <summary>
            /// Queues a page of the game UI's glyphs (docs/design/19_ui_system.md 13.2): width x height bytes, rows
            /// top to bottom, as an R8_UNORM texture with one mip, sampled with clamped edges, bilinearly unless the
            /// command sets ui_draw_command::nearest; a UI command names it as its texture, and an SDF_TEXT or
            /// COVERAGE_TEXT command draws nothing until the page is ready. The page goes up whole, like
            /// upload_texture. A page uploaded again under the same asset id keeps the id: one of the same size is
            /// rewritten in place, a new size replaces the texture. A size of 0, past texture_asset::MAX_DIMENSION or
            /// not matching the bytes is refused with a WARN and an invalid id. Safe from any thread, like the other
            /// upload_* calls.
            /// </summary>
            [[nodiscard]] gpu_texture_id upload_glyph_page(
              const assets::asset_id &id,
              u32 width,
              u32 height,
              std::span<const std::byte> pixels
            );

            /// <summary>
            /// Releases a GPU mirror. The id becomes stale at once. If the last upload flush was at
            /// frame N, the cache drops its deferred references at the first collection on or after
            /// frame N + bufferCount + 2 (N + 4 without a swapchain).
            /// Safe from any thread. Unknown or stale ids are ignored.
            /// </summary>
            void release_mesh(gpu_mesh_id id);
            void release_texture(gpu_texture_id id);
            void release_material(gpu_material_id id);
            void release_environment(gpu_environment_id id);

            /// <summary>
            /// Returns the gpu id previously uploaded for the asset, or an invalid id. Render thread.
            /// </summary>
            [[nodiscard]] gpu_mesh_id find_mesh(const assets::asset_id &id) const noexcept;
            [[nodiscard]] gpu_texture_id find_texture(const assets::asset_id &id) const noexcept;
            [[nodiscard]] gpu_material_id find_material(const assets::asset_id &id) const noexcept;
            [[nodiscard]] gpu_environment_id find_environment(const assets::asset_id &id) const noexcept;

            /// <summary>
            /// True once the texture's upload has run, so that drawing it shows it and no fallback; false for an id
            /// that is unknown, released or still queued. Whoever draws a texture through the ImGui renderer asks
            /// first: there a texture that is not ready draws the font atlas. Render thread.
            /// </summary>
            [[nodiscard]] bool is_texture_ready(gpu_texture_id id) const noexcept;

            /// <summary>
            /// Whether the asset's latest upload can replace an object's mesh without showing a fallback.
            /// Safe from any thread. An unknown asset is pending.
            /// </summary>
            [[nodiscard]] upload_state mesh_upload(const assets::asset_id &id) const noexcept;

            /// <summary>
            /// Readiness of the material and all its referenced textures together. Safe from any thread.
            /// An unknown asset is pending.
            /// </summary>
            [[nodiscard]] upload_state material_upload(const assets::asset_id &id) const noexcept;

            /// <summary>
            /// Creates an off-screen target. Fails with INVALID_ARGUMENT for a zero size or an unsupported
            /// colour format and RESOURCE_CREATION_FAILED / PIPELINE_CREATION_FAILED when the device refuses.
            /// </summary>
            [[nodiscard]] core::result<render_target_id> create_render_target(const render_target_desc &desc);

            /// <summary>
            /// Recreates the target's textures at a new size (waiting for the GPU to go idle). The target id
            /// and its colour_texture() id stay the same; the id resolves to the new texture from here on.
            /// Fails with NOT_FOUND for an unknown id and INVALID_ARGUMENT for a zero size.
            /// </summary>
            [[nodiscard]] core::result<void> resize_render_target(render_target_id id, math::uvec2 size);

            /// <summary>
            /// Destroys a target; unknown ids are ignored.
            /// </summary>
            void destroy_render_target(render_target_id id);

            /// <summary>
            /// The target, or nullptr for an unknown id. The pointer is valid until destroy_render_target.
            /// </summary>
            [[nodiscard]] render_target *get_render_target(render_target_id id) noexcept;

            /// <summary>
            /// Clears the write slot of the owned render_scene_pair and returns it for EXTRACT (R8).
            /// </summary>
            [[nodiscard]] render_scene &begin_extract();

            /// <summary>
            /// Appends the views queued by submit_view() to the scene being written, then swaps the pair;
            /// the extracted scene is immutable from here on.
            /// </summary>
            void end_extract();

            /// <summary>
            /// Discards the adaptation of a removed camera on every destination. Use before reusing
            /// the same nonzero render_view::exposureCamera identity. Render thread only.
            /// </summary>
            void forget_camera_exposure(u64 camera) noexcept;

            /// <summary>
            /// Queues an extra view, such as a second picture through a scene camera or the editor viewport.
            /// The next end_extract() appends the queued views after the scene's own and forgets them,
            /// so each call renders the view for one frame. Call it again every frame the view should
            /// be drawn, before that frame's end_extract(). The views render in submission order before
            /// the ImGui pass, so a panel can show a target in the frame it was drawn into. A view normally names a
            /// render target (an invalid one means the swapchain); one whose target was destroyed is
            /// skipped and counted in render_stats::viewsSkipped every frame, with a WARN when that
            /// starts (render). Render thread.
            /// </summary>
            void submit_view(const render_view &view);

            /// <summary>
            /// Views queued by submit_view() that no end_extract() has taken yet.
            /// </summary>
            [[nodiscard]] u32 submitted_view_count() const noexcept;

            /// <summary>
            /// Pending views in submission order, for laying out overlays before extraction. Render thread only.
            /// Valid until the next submit_view or end_extract.
            /// </summary>
            [[nodiscard]] std::span<const render_view> submitted_views() const noexcept;

            /// <summary>
            /// Pending views for the engine to finish their camera poses during extraction. Leave the target
            /// and framing used to lay out overlays intact. Same lifetime and thread as the read-only span.
            /// </summary>
            [[nodiscard]] std::span<render_view> submitted_views() noexcept;

            /// <summary>
            /// Renders the last extracted scene: render(pair.read()). Render thread only.
            /// </summary>
            [[nodiscard]] core::result<void> render_frame();

            /// <summary>
            /// Renders one scene. Render thread only. Fails only with rhi_error::DEVICE_LOST; everything
            /// else is clamped and logged so a bad scene never aborts a frame. A problem that lasts is
            /// logged (WARN) by the frame in which it starts and not again until a frame has seen it end,
            /// whatever its size does in between: more views than MAX_VIEWS, more lights than
            /// MAX_LIGHTS_PER_VIEW, more sprites than MAX_SPRITES_PER_FRAME; per settings group, a scene
            /// group (render_scene::postProcess, shadows, ssao, antiAliasing) out of its range; per view index and
            /// group, a camera that had to be clamped, an override group out of its range
            /// (render_view::settingsOverride) or a render target the renderer does not know; a swapchain
            /// that refuses the acquire (the frame is skipped) or the present. Out-of-range settings are
            /// clamped (sanitise): the scene's groups once per frame, before the acquire (so also in a frame the
            /// acquire skips), a view's override groups once per view. Only a frame that looks at a problem can see
            /// it end: a frame skipped by a refused acquire looks at nothing but the scene's groups and the
            /// anti-aliasing it settles before the acquire (the MSAA fallback below), the per-view problems are
            /// looked at only while the scene has a view at that index (the camera and the override groups only when
            /// that view is drawn), and the light budget only when a view is drawn. A view with
            /// debugMode AMBIENT_OCCLUSION renders the SSAO term instead of its lit output; a view with any
            /// debugMode but NONE draws no shadows (as SKIP_SHADOWS).
            /// A view targeting the swapchain of a renderer without one is logged once per renderer.
            /// stats() counts what every frame clamped.
            /// Anti-aliasing (anti_aliasing(): the set_anti_aliasing override while one is set, else this scene's
            /// antiAliasing group) is settled before the back buffer is acquired, for every view of the frame alike,
            /// so a scene that changes the group renders the new count from its own frame on: the requested MSAA
            /// sample count is lowered to the largest the device supports and the renderer has not refused (one
            /// WARN when that starts, armed again by a frame that renders the requested count), and a count whose
            /// pipelines do not exist yet is created then. Refusals are kept for the renderer's lifetime and never
            /// retried, and the renderer logs each once: a count the device refuses a pipeline of falls back to the
            /// next lower count in the same frame (one ERROR); a multisampled frame target the device refuses skips
            /// the passes that need it in that frame (the render graph logs that skip with an ERROR of its own) and
            /// refuses its count and every lower count above one (one ERROR from the renderer), so the next frame
            /// renders at one sample. FXAA runs on every view that post-processes (not NO_POST_PROCESS, not the
            /// ambient-occlusion debug view); MSAA on every view.
            /// render_stats::msaaSampleCount reports the count used.
            /// At most four frames are in flight, with or without a swapchain: before it records, a frame waits for
            /// the GPU to finish the frame submitted four frames earlier (a frame the acquire skipped submits
            /// nothing and does not count). A swapchain that answers OUT_OF_DATE sets
            /// render_stats::swapchainOutOfDate.
            /// </summary>
            [[nodiscard]] core::result<void> render(const render_scene &scene);

            /// <summary>
            /// Resizes the swapchain the renderer presents to; the engine calls it for a framebuffer resize
            /// instead of swapchain::resize. The renderer holds framebuffers over the back buffers (the
            /// view targets and the ImGui pass), and a swapchain cannot recreate buffers that are still
            /// referenced, so this waits for the GPU, drops those framebuffers and the binding sets and
            /// only then resizes. Fails with INVALID_ARGUMENT without a swapchain and otherwise with what
            /// swapchain::resize reports; after a failure the caches are empty and refill on the next frame.
            /// </summary>
            [[nodiscard]] core::result<void> resize_swapchain(math::uvec2 size);

            /// <summary>
            /// Device loss: stops recording and drops the GPU mirrors; every later render() fails with
            /// DEVICE_LOST and the engine quits (R8).
            /// </summary>
            void on_device_lost();

            /// <summary>
            /// Editor builds: draw data produced by engine::imgui_layer, drawn after the views of the
            /// next render() into the swapchain. Ignored without a swapchain or outside editor builds.
            /// </summary>
            void set_imgui_draw_data(ImDrawData *drawData) noexcept;

            /// <summary>
            /// Clears the swapchain's back buffer to a colour at the start of every render(), right after it
            /// is acquired and before any view or the ImGui pass, so pixels that no view and no panel covers
            /// show that colour instead of an older frame (code sweep F374; the editor clears to its theme's
            /// panel colour, 04_editor.md 3.14). The colour is display-referred sRGB in 0 to 1, as a theme
            /// author writes it; the renderer converts it to the swapchain's encoding (linear for an *_SRGB or
            /// float swapchain, unchanged for RGBA8_UNORM). Channels are clamped to [0, 1], a NaN channel reads
            /// 0. std::nullopt (the default) clears nothing, which suits a game whose cameras cover the whole
            /// window. Without a swapchain nothing is cleared. The clear is a transfer clear, or, where the back
            /// buffers cannot be transfer destinations (rhi::swapchain::back_buffer_transfer_destination, a
            /// Vulkan surface without TRANSFER_DST), a render pass that draws the colour over the whole back
            /// buffer (one more draw call); both store the same value. render_stats::backBufferCleared reports
            /// the clear. Render thread.
            /// </summary>
            void set_back_buffer_clear(std::optional<math::vec4> colour) noexcept;

            /// <summary>
            /// The colour given to set_back_buffer_clear, as given (display-referred), or std::nullopt.
            /// </summary>
            [[nodiscard]] std::optional<math::vec4> back_buffer_clear() const noexcept;

            /// <summary>
            /// Overrides the anti-aliasing of every view from the next render() on (one value for every view and
            /// target): the value replaces the scene's antiAliasing group, whatever later scenes carry, until
            /// clear_anti_aliasing_override() or another call. The value is sanitised first (the sanitise() of
            /// anti_aliasing_settings: the sample count becomes the largest of 1, 2, 4 or 8 not above it (0 becomes
            /// 1), a post filter outside the enum NONE, and the FXAA sub-pixel amount is clamped to [0, 1]), with
            /// one WARN when a call changes it, armed again by a call whose value is already valid. A sample count
            /// the device cannot give is lowered by render(), not here. Render thread.
            /// </summary>
            void set_anti_aliasing(const anti_aliasing_settings &settings) noexcept;

            /// <summary>
            /// Drops the set_anti_aliasing override, if any: from the next render() on, every view renders the
            /// scene's antiAliasing group again. Render thread.
            /// </summary>
            void clear_anti_aliasing_override() noexcept;

            /// <summary>
            /// The anti-aliasing in effect, as sanitised: the set_anti_aliasing override while one is set, otherwise
            /// the antiAliasing group of the scene the last render() was given (renderer_desc::antiAliasing before
            /// the first render()). Not lowered to what the device supports: render_stats::msaaSampleCount reports
            /// the count a frame used. Render thread.
            /// </summary>
            [[nodiscard]] const anti_aliasing_settings &anti_aliasing() const noexcept;

            /// <summary>
            /// The MSAA sample counts this renderer can render with, as a mask whose bit value is the count (4 =
            /// 4x): those the device supports (rhi::device_capabilities::msaaSampleCounts) that no refusal has
            /// removed (render). Bit 1 is always set. Render thread: render() adds the refusals.
            /// </summary>
            [[nodiscard]] u32 supported_msaa_sample_counts() const noexcept;

            /// <summary>
            /// Registers this module's asset types (mesh, texture, material, model, environment) and
            /// importers (glTF, texture, .cmat, .hdr); called by the engine's renderer_subsystem. The
            /// optional job system lets the environment importer bake faces in parallel. Errors are those
            /// of the two registries.
            /// </summary>
            [[nodiscard]] static core::result<void> register_asset_types(
              assets::asset_type_registry &types,
              assets::importer_registry &importers,
              core::jobs::job_system *jobs = nullptr,
              gltf_collision_cooker cookCollision = nullptr
            );

            /// <summary>
            /// Synchronous readback of a render target's colour texture as RGBA8 (waits for the GPU).
            /// Every pixel inside the viewport of a view that drew into the target is opaque (alpha 255),
            /// holding what that view drew, the sky, or the view's background colour where neither is
            /// (render_view::background); pixels outside every such viewport are not written by the frame. A
            /// target only the game UI drew into (render_stats::uiOnlyViews) is opaque black under the UI.
            /// On the null device the image is zero-filled and the right size. Fails with NOT_FOUND for
            /// an unknown target, rhi_error::DEVICE_LOST on a lost device and
            /// renderer_error::RESOURCE_CREATION_FAILED when the staging texture cannot be created or mapped.
            /// </summary>
            [[nodiscard]] core::result<core::image> read_back(render_target_id target);

            /// <summary>
            /// Synchronous readback of a render target's depth (waits for the GPU): the scene depth the first
            /// view of the last frame with a view into the target drew (render_target.h), reverse-Z. In a perspective
            /// view a depth is near / the distance along the view direction, and 0 means that nothing was drawn (R22).
            /// All zeros when that view's viewport was smaller than the target. A target no view has rendered into
            /// since its creation or last resize reads as all zeros without a GPU copy, and on the null device every
            /// value is zero. Fails with NOT_FOUND for an unknown target, INVALID_ARGUMENT for a target created
            /// without depth, rhi_error::DEVICE_LOST on a lost device and renderer_error::RESOURCE_CREATION_FAILED
            /// when the staging texture cannot be created or mapped. Render thread.
            /// </summary>
            [[nodiscard]] core::result<depth_read_back> read_back_depth(render_target_id target);

            /// <summary>
            /// Statistics of the last render().
            /// </summary>
            [[nodiscard]] const render_stats &stats() const noexcept;

            /// <summary>
            /// True after the device refuses the outline pipelines, until a later request succeeds. The Scene
            /// view can show its fallback marks while continuing to submit the selection for a retry.
            /// </summary>
            [[nodiscard]] bool selection_unavailable() const noexcept;

            /// <summary>
            /// The ImGui backend; null in Distribution builds, without a swapchain or when disabled.
            /// </summary>
            [[nodiscard]] imgui_renderer *imgui() noexcept;

            /// <summary>
            /// The device the renderer was created on.
            /// </summary>
            [[nodiscard]] rhi::device &device() const noexcept;

            /// <summary>
            /// The description the renderer was created from.
            /// </summary>
            [[nodiscard]] const renderer_desc &desc() const noexcept;

            /// <summary>
            /// True after on_device_lost() or after the device reported loss during a frame.
            /// </summary>
            [[nodiscard]] bool is_lost() const noexcept;

            /// <summary>
            /// Uploads queued but not yet flushed by a render().
            /// </summary>
            [[nodiscard]] u32 pending_upload_count() const;

            /// <summary>
            /// Number of frames rendered. Render thread only, like render(), which advances it.
            /// </summary>
            [[nodiscard]] u64 frame_count() const noexcept;
    };
}
