#pragma once

#include "renderer/binding_layouts.h"
#include "renderer/culling.h"
#include "renderer/draw_list_builder.h"
#include "renderer/frame_resources.h"
#include "renderer/gpu_resource_cache.h"
#include "renderer/gpu_types.h"
#include "renderer/particle_batch.h"
#include "renderer/pipeline_cache.h"
#include "renderer/render_graph.h"
#include "renderer/ribbon_batch.h"

#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_settings.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/ui_draw_list.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/types.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <optional>
#include <span>
#include <vector>

// The passes of one view (docs/design/02_renderer.md 3.3). Every pass object lives for the lifetime
// of the renderer; the renderer fills pass_shared for the current view, adds the passes that have
// work to the graph in declaration order, and the graph culls what nothing reads. Passes talk to each
// other only through view_graph_resources, which the first writer of each resource fills during setup.

namespace conjure::renderer {
    class skylight_resources;

    /// <summary>
    /// A contiguous region of the instance buffer with its sorted batches and the resolved mesh and
    /// material of every batch.
    /// </summary>
    struct draw_region {
        u32 firstInstance = 0;
        u32 instanceCount = 0;
        std::vector<draw_batch> batches = {};
        std::vector<const gpu_mesh *> meshes = {};
        std::vector<const gpu_material *> materials = {};

        void clear() noexcept {
            firstInstance = 0;
            instanceCount = 0;
            batches.clear();
            meshes.clear();
            materials.clear();
        }
    };

    struct selected_sprites {
        sprite_run run = {};
        u32 group = 0;
    };

    /// <summary>
    /// Spans into the main view's instance and sprite uploads. Keep adjacent selected instances batched
    /// even across group boundaries. The rasteriser chooses the nearest group in the shared mask.
    /// </summary>
    struct selection_draws {
        draw_region meshes = {};
        std::vector<selected_sprites> sprites = {};
        std::vector<math::urect> volumeBounds = {};
        std::vector<math::vec4> volumeData = {};
        math::urect bounds = {};
        f32 width = 0.0f;
        u32 samplesPerAxis = 1;

        void clear() noexcept {
            meshes.clear();
            sprites.clear();
            volumeBounds.clear();
            volumeData.clear();
            bounds = {};
        }
    };

    /// <summary>
    /// A shadow render of one cascade slice or one atlas tile.
    /// </summary>
    struct shadow_draw_list {
        u32 tileIndex = 0;                      // index into the view's shadow tile buffer
        draw_region region = {};
        u32 atlasX = 0;                         // atlas placement (atlas tiles only)
        u32 atlasY = 0;
        u32 atlasSize = 0;

        void clear() noexcept {
            tileIndex = 0;
            region.clear();
            atlasX = 0;
            atlasY = 0;
            atlasSize = 0;
        }
    };

    /// <summary>
    /// A UI list the renderer gave to a view (docs/design/19_ui_system.md 13.2, 13.3): ui_pass draws it after the
    /// view's blit. 'bounds' is the list's viewport resolved against the target (an empty viewport is the whole
    /// target), every command's scissor bound; the list's vertices and indices sit at firstVertex and firstIndex of
    /// ui_pass's buffers this frame.
    /// </summary>
    struct ui_list_draw {
        const ui_draw_list *list = nullptr;
        math::urect bounds = {};
        u32 firstVertex = 0;
        u32 firstIndex = 0;
    };

    /// <summary>
    /// What the renderer resolved for one view before building its graph. The renderer keeps these
    /// objects alive across frames and resets them in place (reset()), so the draw regions and the
    /// atlas tile lists keep their capacity and a steady-state frame allocates nothing.
    /// </summary>
    struct frame_view_state {
        // The scene's view; null for a UI-only view (uiOnly), which no camera makes.
        const render_view *view = nullptr;
        u32 viewIndex = 0;
        render_target_id target = {};           // invalid = the swapchain
        // A view the renderer added for a game picture no camera view renders into (19_ui_system.md 13.4, 13.18):
        // it clears the target to opaque black and runs ui_pass alone.
        bool uiOnly = false;
        // Where the view's image goes in the target, in target pixels. Only the pass that writes the target draws
        // there (pass_shared::placed_viewport_state): every texture of the view's graph has size(), not the target's,
        // so a view smaller than its target renders exactly what it renders alone (code sweep F047).
        math::urect viewport = {};
        math::uvec2 targetSize = math::uvec2(1, 1);
        rhi::texture_format targetFormat = rhi::texture_format::RGBA8_SRGB;
        nvrhi::ITexture *targetTexture = nullptr;
        // The render target's depth when this view owns it this frame (render_target.h): imported as the
        // graph's depth instead of a transient one when the view fills the target, else only cleared. Null for the
        // swapchain, a target without depth and a later view of the frame into the same target.
        nvrhi::ITexture *targetDepth = nullptr;
        gpu::view_constants constants = {};
        math::frustum frustum = {};
        // Perspective views: how far meshes and world sprites are drawn. Their projection has no far plane.
        std::optional<radial_far_limit> farLimit = std::nullopt;
        // With world sprites beyond farLimit the view draws these runs, without them (prepare_world_sprites),
        // in place of the frame's.
        std::vector<sprite_run> worldRuns = {};
        bool ownWorldRuns = false;
        ribbon_batch ribbons = {};
        bool hasRibbons = false;
        bool postProcess = true;
        bool autoExposure = false;
        bool bloom = false;
        bool ssao = false;
        bool shadows = false;
        bool hasEnvironment = false;
        bool drawDebug = false;
        bool clearsTarget = false;              // view_flags::CLEAR_TARGET of a view smaller than its target
        // render_view::debugMode is AMBIENT_OCCLUSION: the view shows the SSAO term
        bool debugAmbientOcclusion = false;
        const skylight_resources *sky = nullptr;
        const gpu_environment *environment = nullptr;
        // The post-process and SSAO groups this view renders with: the frame's sanitised groups with the
        // view's override groups (render_view::settingsOverride) sanitised over them.
        view_render_settings settings = {};
        // What the HDR target is cleared to before the first pass draws into it: black, or white in the
        // ambient-occlusion debug view, where an empty pixel means "nothing occludes".
        math::vec4 hdrClear = math::vec4(0.0f);

        draw_region main = {};                  // opaque and masked batches first, blended after
        selection_draws selection = {};
        u32 opaqueBatchCount = 0;
        std::array<shadow_draw_list, MAX_SHADOW_CASCADES> cascades = {};
        u32 cascadeCount = 0;
        std::vector<shadow_draw_list> atlasTiles = {};   // pool of lists; the first atlasTileCount are this frame's
        u32 atlasTileCount = 0;
        u32 lightCount = 0;
        u32 directionalLightCount = 0;
        u32 localLightCount = 0;
        bool worldSprites = false;
        bool screenSprites = false;
        std::vector<particle_draw> particleDraws = {};
        u32 debugDepthTestedVertices = 0;
        u32 debugOverlayVertices = 0;
        // Anti-aliasing, the same for every view of a frame (renderer::render step 0): the MSAA sample count the HDR,
        // depth and normal targets of the view have (1: single-sample, the graph of a renderer without MSAA), and
        // whether FXAA filters the tonemapped image (the post filter is FXAA and the view post-processes).
        u32 msaaSampleCount = 1;
        bool fxaa = false;
        // The UI lists drawn after this view's blit: those whose target is this view's and for which no later view
        // of the frame renders into it. uiVertexCount and uiIndexCount are their sums, which ui_pass uploads.
        std::vector<ui_list_draw> uiDraws = {};
        u32 uiVertexCount = 0;
        u32 uiIndexCount = 0;

        // Whether the HDR and depth attachments the scene passes bind (the multisampled ones under MSAA) have been
        // cleared this frame, and, under MSAA, whether msaa_depth_resolve wrote the single-sample depth.
        bool hdrCleared = false;
        bool depthCleared = false;
        bool resolvedDepthWritten = false;

        /// <summary>
        /// The view's own size in pixels: that of its viewport and of every texture its passes render into.
        /// </summary>
        [[nodiscard]] math::uvec2 size() const noexcept {
            return math::uvec2(viewport.width, viewport.height);
        }

        /// <summary>
        /// True when the view covers its whole target.
        /// </summary>
        [[nodiscard]] bool fills_target() const noexcept {
            return viewport.x == 0 && viewport.y == 0 && size() == targetSize;
        }

        /// <summary>
        /// The atlas tiles this frame renders through the view (shadow_atlas_pass).
        /// </summary>
        [[nodiscard]] std::span<const shadow_draw_list> atlas_tiles() const noexcept {
            return std::span<const shadow_draw_list>(atlasTiles.data(), atlasTileCount);
        }

        /// <summary>
        /// The next atlas tile list of this frame, reset in place; a list object is created only when
        /// the view has never rendered that many tiles.
        /// </summary>
        [[nodiscard]] shadow_draw_list &push_atlas_tile() {
            if (atlasTiles.size() <= atlasTileCount) {
                atlasTiles.emplace_back();
            }
            shadow_draw_list &list = atlasTiles[atlasTileCount];
            ++atlasTileCount;
            list.clear();
            return list;
        }

        /// <summary>
        /// Back to the default values with every list emptied and its capacity kept.
        /// </summary>
        void reset() noexcept {
            view = nullptr;
            viewIndex = 0;
            target = render_target_id{};
            uiOnly = false;
            viewport = math::urect{};
            targetSize = math::uvec2(1, 1);
            targetFormat = rhi::texture_format::RGBA8_SRGB;
            targetTexture = nullptr;
            targetDepth = nullptr;
            constants = gpu::view_constants{};
            frustum = math::frustum{};
            farLimit = std::nullopt;
            worldRuns.clear();
            ownWorldRuns = false;
            hasRibbons = false;
            postProcess = true;
            autoExposure = false;
            bloom = false;
            ssao = false;
            shadows = false;
            hasEnvironment = false;
            drawDebug = false;
            debugAmbientOcclusion = false;
            sky = nullptr;
            environment = nullptr;
            settings = view_render_settings{};
            hdrClear = math::vec4(0.0f);
            main.clear();
            selection.clear();
            opaqueBatchCount = 0;
            for (shadow_draw_list &cascade : cascades) {
                cascade.clear();
            }
            cascadeCount = 0;
            atlasTileCount = 0;
            lightCount = 0;
            directionalLightCount = 0;
            localLightCount = 0;
            worldSprites = false;
            screenSprites = false;
            particleDraws.clear();
            debugDepthTestedVertices = 0;
            debugOverlayVertices = 0;
            msaaSampleCount = 1;
            fxaa = false;
            uiDraws.clear();
            uiVertexCount = 0;
            uiIndexCount = 0;
            hdrCleared = false;
            depthCleared = false;
            resolvedDepthWritten = false;
        }
    };

    /// <summary>
    /// Graph resources of the current view, filled by the passes that create or import them.
    /// </summary>
    struct view_graph_resources {
        graph_resource selectionMask = INVALID_GRAPH_RESOURCE;
        graph_resource selectionVolumes = INVALID_GRAPH_RESOURCE;
        bool selectionCleared = false;          // never sample a pooled mask if its framebuffer was refused
        // The target's depth, imported before the passes when the view owns it (frame_view_state::targetDepth);
        // otherwise a transient created by the first pass that needs a depth buffer (msaa_depth_resolve under MSAA).
        // depth, viewNormals and hdr are always single-sample: under MSAA the resolves write them.
        graph_resource depth = INVALID_GRAPH_RESOURCE;
        graph_resource viewNormals = INVALID_GRAPH_RESOURCE;
        graph_resource hdr = INVALID_GRAPH_RESOURCE;
        // Under MSAA (frame_view_state::msaaSampleCount above 1): the multisampled depth, normals and HDR the prepass,
        // forward, skybox, world sprite and debug passes render into.
        graph_resource msaaDepth = INVALID_GRAPH_RESOURCE;
        graph_resource msaaNormals = INVALID_GRAPH_RESOURCE;
        graph_resource msaaHdr = INVALID_GRAPH_RESOURCE;
        // With FXAA: the tonemapped image the fxaa pass filters into ldr.
        graph_resource ldrScene = INVALID_GRAPH_RESOURCE;
        graph_resource ldr = INVALID_GRAPH_RESOURCE;
        graph_resource target = INVALID_GRAPH_RESOURCE;
        graph_resource aoHalf = INVALID_GRAPH_RESOURCE;
        graph_resource aoDepthHalf = INVALID_GRAPH_RESOURCE;     // half-resolution linear view depth of the AO
        graph_resource aoBlurredH = INVALID_GRAPH_RESOURCE;
        graph_resource aoBlurred = INVALID_GRAPH_RESOURCE;
        graph_resource tileLists = INVALID_GRAPH_RESOURCE;
        graph_resource shadowCascades = INVALID_GRAPH_RESOURCE;
        graph_resource shadowAtlas = INVALID_GRAPH_RESOURCE;
        graph_resource histogram = INVALID_GRAPH_RESOURCE;
        graph_resource exposureState = INVALID_GRAPH_RESOURCE;
        graph_resource instances = INVALID_GRAPH_RESOURCE;
        graph_resource lights = INVALID_GRAPH_RESOURCE;
        graph_resource shadowTiles = INVALID_GRAPH_RESOURCE;
        graph_resource spriteVertices = INVALID_GRAPH_RESOURCE;
        graph_resource debugVertices = INVALID_GRAPH_RESOURCE;
        std::array<graph_resource, BLOOM_MIP_COUNT> bloomMips = {};
        // The LDR image is the target itself: an RGBA8_SRGB target, except for FXAA in a view smaller than its
        // target (fxaa.hlsl reads ldr_scene at the pixel it writes, so both must start at the same pixel).
        bool ldrIsTarget = false;
    };

    /// <summary>
    /// Everything a pass reaches, set by the renderer before the graph of a view is built.
    /// </summary>
    struct pass_shared {
        nvrhi::IDevice *device = nullptr;
        const pipeline_cache *pipelines = nullptr;
        gpu_resource_cache *resources = nullptr;
        frame_resources *frame = nullptr;
        binding_set_cache *bindingSets = nullptr;
        const binding_layouts *layouts = nullptr;
        const render_scene *scene = nullptr;
        frame_view_state *view = nullptr;
        view_graph_resources graph = {};
        std::span<const sprite_run> spriteRuns = {};
        nvrhi::ISampler *shadowSampler = nullptr;
        nvrhi::ISampler *linearClampSampler = nullptr;
        nvrhi::ISampler *pointClampSampler = nullptr;
        u64 frameIndex = 0;
        bool localExposure = false;             // histories are keyed by camera and destination
        // nvrhi::BindingSetDesc holds a std::vector, so a description built per pass per frame would
        // allocate; every builder fills this one scratch instead (binding_desc()), whose capacity
        // persists. Mutable because the builders are const views of the shared state.
        mutable nvrhi::BindingSetDesc bindingScratch = {};

        /// <summary>
        /// The scratch binding set description, emptied and ready to be filled; valid until the next
        /// call, so a pass fills it, looks the set up in the cache and only then builds the next one.
        /// </summary>
        [[nodiscard]] nvrhi::BindingSetDesc &binding_desc() const noexcept {
            bindingScratch.bindings.clear();
            bindingScratch.trackLiveness = true;
            return bindingScratch;
        }

        /// <summary>
        /// The viewport and scissor covering the view's own textures: (0, 0) to frame_view_state::size().
        /// </summary>
        [[nodiscard]] nvrhi::ViewportState viewport_state() const noexcept;

        /// <summary>
        /// The viewport and scissor covering the view's place in its target (frame_view_state::viewport), for the
        /// pass that writes the target.
        /// </summary>
        [[nodiscard]] nvrhi::ViewportState placed_viewport_state() const noexcept;

        /// <summary>
        /// The viewport and scissor for a pass that draws into graph.ldr: the view's place in the target when that
        /// is the target itself, else the whole transient.
        /// </summary>
        [[nodiscard]] nvrhi::ViewportState ldr_viewport_state() const noexcept;

        /// <summary>
        /// Binding set 0 of the mesh passes for the current view; 'ambientOcclusion' is the blurred
        /// AO texture or nullptr (white) and 'ambientOcclusionDepth' its half-resolution view depth
        /// or nullptr (white).
        /// </summary>
        [[nodiscard]] nvrhi::IBindingSet *mesh_view_set(
          nvrhi::ITexture *ambientOcclusion,
          nvrhi::ITexture *ambientOcclusionDepth = nullptr,
          const skylight_resources *lighting = nullptr
        ) const;

        /// <summary>
        /// Binding set 0 of the shadow passes: mesh_view_set(nullptr) with stand-ins at t3 / t4 instead of the
        /// shadow maps. A shadow pass renders into one of the maps, and a subresource cannot be the depth target and
        /// a bound shader resource at once: NVRHI requests the binding set's ShaderResource after the framebuffer's
        /// DepthWrite, so the draw wrote depth into a shader-resource layout and the forward pass later sampled
        /// cascade slices left in the depth-write layout (D3D12 debug layer messages 1334 and 1358).
        /// </summary>
        [[nodiscard]] nvrhi::IBindingSet *shadow_view_set() const;

        /// <summary>
        /// Binding set of the fullscreen layout: b0 view constants, t0 / t1 textures, t2 buffer, s0 / s1.
        /// Null textures and buffers fall back to the white texture and the exposure state buffer.
        /// </summary>
        [[nodiscard]] nvrhi::IBindingSet *fullscreen_set(
          nvrhi::ITexture *texture0,
          nvrhi::ITexture *texture1,
          nvrhi::IBuffer *buffer2,
          nvrhi::ISampler *sampler0,
          nvrhi::ISampler *sampler1,
          bool shortLived = false
        ) const;

        /// <summary>
        /// Clears the whole HDR / depth attachments of the framebuffer (the multisampled ones under MSAA) the first
        /// time a pass of the view renders into them, HDR to the view's hdrClear and depth to the far plane (0).
        /// </summary>
        void clear_targets_once(pass_context &context, nvrhi::IFramebuffer *framebuffer, bool hdr, bool depth) const;

        /// <summary>
        /// The description of a render or depth target of the view's own size in 'format' with 'sampleCount'
        /// samples (1: single-sample), named 'debugName': the shape of every scene, resolve and LDR target.
        /// </summary>
        [[nodiscard]] graph_texture_desc target_desc(
          rhi::texture_format format,
          u32 sampleCount,
          const char *debugName
        ) const noexcept;

        /// <summary>
        /// The scene colour target with the optimized clear value of this view, including an empty view
        /// where tonemap creates the target itself.
        /// </summary>
        [[nodiscard]] graph_texture_desc hdr_desc(u32 sampleCount) const noexcept;

        /// <summary>
        /// The graphics pipeline of 'variant' at 'sampleCount' samples (pipeline_cache::graphics). Step 0 of
        /// renderer::render creates any missing mirrored, selection and multisampled variants before recording.
        /// A nullptr means the frame requested a pipeline that was never settled: it asserts, and a
        /// build without asserts gets nullptr, on which the pass skips its draw.
        /// </summary>
        [[nodiscard]] nvrhi::IGraphicsPipeline *graphics_pipeline(
          graphics_variant variant,
          bool doubleSided = false,
          u32 sampleCount = 1,
          bool mirrored = false
        ) const noexcept;

        /// <summary>
        /// The colour attachment of the scene passes, created by the first pass that asks: the single-sample hdr
        /// (RGBA16_FLOAT, at the view's size) for a view without MSAA, msaaHdr with the view's sample count under
        /// MSAA.
        /// </summary>
        [[nodiscard]] graph_resource scene_colour_attachment(pass_builder &builder);

        /// <summary>
        /// The depth attachment of the scene passes, created by the first pass that asks: depth (the imported
        /// target depth when the view owns one, else a D32 transient) for a view without MSAA, msaaDepth with the
        /// view's sample count under MSAA, so an imported target depth is never a multisampled attachment.
        /// </summary>
        [[nodiscard]] graph_resource scene_depth_attachment(pass_builder &builder);

        /// <summary>
        /// The view normals the prepass writes, created by the first pass that asks: viewNormals (RG16_SNORM) for a
        /// view without MSAA, msaaNormals with the view's sample count under MSAA.
        /// </summary>
        [[nodiscard]] graph_resource normals_attachment(pass_builder &builder);

        /// <summary>
        /// The LDR image the view's last full-screen pass (tonemap, or fxaa with FXAA) writes and the screen sprites
        /// and the blit use: the target itself when ldrIsTarget, else an RGBA8_SRGB transient of the view's size.
        /// Sets graph.ldr.
        /// </summary>
        [[nodiscard]] graph_resource ldr_output(pass_builder &builder);

        /// <summary>
        /// True when the view renders its scene passes multisampled (frame_view_state::msaaSampleCount above 1).
        /// </summary>
        [[nodiscard]] bool multisampled() const noexcept {
            return view->msaaSampleCount > 1;
        }

        /// <summary>
        /// Binding sets from the cache for a compute pass.
        /// </summary>
        [[nodiscard]] nvrhi::IBindingSet *compute_set(
          nvrhi::IBindingLayout *layout,
          const nvrhi::BindingSetDesc &desc
        ) const;
    };

    /// <summary>
    /// Which pipeline family a mesh region is drawn with.
    /// </summary>
    enum class mesh_pass_kind : u8 {
        SHADOW,
        PREPASS,
        SELECTION,
        FORWARD_OPAQUE,
        FORWARD_BLEND
    };

    /// <summary>
    /// Issues the batches of a region: one drawIndexed per batch with the mesh's buffers and the
    /// material's binding set (set 1). The draw flags go into the push constants. SHADOW draws with the
    /// single-sample pipelines, every other kind with those of the view's msaaSampleCount (created by step 0 of
    /// renderer::render); a batch whose pipeline is missing asserts (pass_shared::graphics_pipeline) and is
    /// skipped.
    /// </summary>
    void draw_mesh_region(
      pass_context &context,
      const pass_shared &shared,
      nvrhi::IFramebuffer *framebuffer,
      const nvrhi::ViewportState &viewport,
      nvrhi::IBindingSet *viewSet,
      const draw_region &region,
      mesh_pass_kind kind,
      u32 drawFlags
    );

    /*-----------------------------------------------------------------------*/
    // Pass classes

    class shadow_cascade_pass final : public render_pass {
        private:
            pass_shared &mShared;
            u32 mCascade = 0;
            std::array<char, 24> mName = {};

        public:
            shadow_cascade_pass(pass_shared &shared, u32 cascade);
            ~shadow_cascade_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class shadow_atlas_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit shadow_atlas_pass(pass_shared &shared);
            ~shadow_atlas_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class depth_prepass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit depth_prepass(pass_shared &shared);
            ~depth_prepass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    /// <summary>
    /// Under MSAA, right after the prepass: the closest sample of the multisampled depth and that sample's normal
    /// into the single-sample depth (the imported target depth or a transient) and view_normals that SSAO and the
    /// render-target depth read-back use.
    /// </summary>
    class msaa_depth_resolve_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit msaa_depth_resolve_pass(pass_shared &shared);
            ~msaa_depth_resolve_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class light_cull_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit light_cull_pass(pass_shared &shared);
            ~light_cull_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class ssao_gtao_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit ssao_gtao_pass(pass_shared &shared);
            ~ssao_gtao_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class ssao_blur_pass final : public render_pass {
        private:
            pass_shared &mShared;
            bool mVertical = false;

        public:
            ssao_blur_pass(pass_shared &shared, bool vertical);
            ~ssao_blur_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class forward_pass final : public render_pass {
        private:
            pass_shared &mShared;
            bool mBlended = false;

        public:
            forward_pass(pass_shared &shared, bool blended);
            ~forward_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class skybox_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit skybox_pass(pass_shared &shared);
            ~skybox_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    struct sprite_binding {
        nvrhi::IBindingSet *set = nullptr;
        bool point = false;
    };

    class sprite_pass final : public render_pass {
        private:
            pass_shared &mShared;
            sprite_space mSpace = sprite_space::WORLD;
            core::flat_hash_map<u64, sprite_binding> mParticleBindings = {};

        public:
            sprite_pass(pass_shared &shared, sprite_space space);
            ~sprite_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    /// <summary>
    /// Draw a range of the frame's sprite indices. A nonzero group writes the mask instead of sprite colour.
    /// </summary>
    void draw_sprite_run(
      pass_context &context,
      const pass_shared &shared,
      nvrhi::IFramebuffer *framebuffer,
      nvrhi::IGraphicsPipeline *pipeline,
      const nvrhi::ViewportState &viewport,
      const sprite_run &run,
      u32 group,
      nvrhi::ITexture *sceneDepth,
      u32 firstVertex = 0,
      const sprite_binding *prepared = nullptr,
      bool ribbonDraw = false
    );

    /// <summary>
    /// True when the sprite with these four vertices is drawn in the view: a world sprite beyond the view's
    /// farLimit is not.
    /// </summary>
    [[nodiscard]] bool sprite_in_range(
      const frame_view_state &view,
      sprite_space space,
      std::span<const sprite_vertex> quad
    ) noexcept;

    /// <summary>
    /// Keeps one draw for each run of a view that has world sprites beyond its farLimit: the indices of the others go
    /// behind those already in 'frameIndices', and the view gets runs of its own over them. 'frameIndices' is empty
    /// until the first such view, which puts the sprites' shared indices in front. A view with every world sprite in
    /// range only tests them and draws the shared runs.
    /// </summary>
    void prepare_world_sprites(
      frame_view_state &view,
      const sprite_batcher &sprites,
      std::vector<u32> &frameIndices
    );

    /// <summary>
    /// Select from the sorted main list while it still names the scene's instances. Tags the unused
    /// component of normal2 only in the selected view's instance range, before the single frame upload.
    /// </summary>
    void prepare_selection(
      frame_view_state &view,
      const render_scene &scene,
      std::span<const draw_item> items,
      std::span<gpu::instance> instances,
      const sprite_batcher &sprites,
      const math::mat4 &clipFromWorld,
      u32 maxDimension
    );

    class selection_mask_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit selection_mask_pass(pass_shared &shared);
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class selection_edge_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit selection_edge_pass(pass_shared &shared);
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class debug_draw_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit debug_draw_pass(pass_shared &shared);
            ~debug_draw_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    /// <summary>
    /// Under MSAA, after the last pass that draws into the multisampled HDR: the exposure-weighted resolve into
    /// the single-sample hdr every later pass reads, dispatched over the whole view.
    /// </summary>
    class msaa_hdr_resolve_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit msaa_hdr_resolve_pass(pass_shared &shared);
            ~msaa_hdr_resolve_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class exposure_histogram_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit exposure_histogram_pass(pass_shared &shared);
            ~exposure_histogram_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class exposure_adapt_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit exposure_adapt_pass(pass_shared &shared);
            ~exposure_adapt_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class bloom_down_pass final : public render_pass {
        private:
            pass_shared &mShared;
            u32 mMip = 0;
            std::array<char, 24> mName = {};

        public:
            bloom_down_pass(pass_shared &shared, u32 mip);
            ~bloom_down_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class bloom_up_pass final : public render_pass {
        private:
            pass_shared &mShared;
            u32 mMip = 0;
            std::array<char, 24> mName = {};

        public:
            bloom_up_pass(pass_shared &shared, u32 mip);
            ~bloom_up_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    class tonemap_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit tonemap_pass(pass_shared &shared);
            ~tonemap_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    /// <summary>
    /// FXAA of a post-processing view: the tonemapped ldr_scene filtered into ldr (the target itself when it is
    /// RGBA8_SRGB), before the screen sprites, so the HUD stays sharp.
    /// </summary>
    class fxaa_pass final : public render_pass {
        private:
            pass_shared &mShared;

        public:
            explicit fxaa_pass(pass_shared &shared);
            ~fxaa_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;
    };

    /// <summary>
    /// The game UI (docs/design/19_ui_system.md 13.3): after the blit, or alone after a UI-only view's clear
    /// (frame_view_state::uiOnly), into the view's display-referred target, the UI lists the renderer gave the view
    /// (frame_view_state::uiDraws). It uploads them into its own vertex and index buffers (one write of each per
    /// list), then per command sets the graphics state once with the command's scissor (ui_command_scissor), pushes
    /// ui_constants and draws. A command with a bad index range, an index past the list's vertices, an unknown
    /// material or an SDF edge gain out of range is refused and counted (render_stats::uiCommandsRefused); an
    /// SDF_TEXT or COVERAGE_TEXT command whose page is not ready draws nothing until it is.
    /// </summary>
    class ui_pass final : public render_pass {
        private:
            pass_shared &mShared;
            nvrhi::IGraphicsPipeline *mPipeline = nullptr;
            nvrhi::BufferHandle mVertices = nullptr;
            nvrhi::BufferHandle mIndices = nullptr;
            u32 mVertexCapacity = 0;
            u32 mIndexCapacity = 0;

        public:
            explicit ui_pass(pass_shared &shared);
            ~ui_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;

            /// <summary>
            /// The UI pipeline of the view's target format, chosen by the renderer per view (null: nothing draws).
            /// </summary>
            void set_pipeline(nvrhi::IGraphicsPipeline *pipeline) noexcept {
                mPipeline = pipeline;
            }

            /// <summary>
            /// Grows the pass's vertex and index buffers to hold a view's UI (frame_view_state::uiVertexCount and
            /// uiIndexCount); the renderer calls it before it adds the pass to a graph. False when the device refuses
            /// a buffer: the view's lists are then not drawn, and the renderer counts them as refused.
            /// </summary>
            [[nodiscard]] bool reserve(u32 vertexCount, u32 indexCount);

        private:
            void draw_list(pass_context &context, nvrhi::IFramebuffer &framebuffer, const ui_list_draw &draw);
    };

    class blit_pass final : public render_pass {
        private:
            pass_shared &mShared;
            nvrhi::IGraphicsPipeline *mPipeline = nullptr;

        public:
            explicit blit_pass(pass_shared &shared);
            ~blit_pass() override;

        public:
            [[nodiscard]] const char *name() const noexcept override;
            void setup(pass_builder &builder) override;
            void execute(pass_context &context) override;

            /// <summary>
            /// The blit pipeline matching the target format, chosen by the renderer per view.
            /// </summary>
            void set_pipeline(nvrhi::IGraphicsPipeline *pipeline) noexcept {
                mPipeline = pipeline;
            }
    };
}
