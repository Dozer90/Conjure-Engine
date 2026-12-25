#pragma once

#include "conjure/core/types.h"

// Fixed budgets of the renderer (docs/design/02_renderer.md 2.1). Those #defined in
// engine/shaders/shared/gpu_types.hlsli as CONJURE_<name> are compared with these by tests/renderer/test_gpu_types.cpp;
// the others (MAX_PASSES_PER_VIEW, the transient eviction windows and the upload budget among them) are CPU-only.

namespace conjure::renderer {

    inline constexpr u32 MAX_VIEWS = 8;
    inline constexpr u32 MAX_LIGHTS_PER_VIEW = 1024;
    inline constexpr u32 MAX_LIGHTS_PER_TILE = 64;
    inline constexpr u32 LIGHT_TILE_SIZE = 16;
    inline constexpr u32 MAX_SHADOW_CASCADES = 4;
    inline constexpr u32 MAX_SPRITES_PER_FRAME = 65536;
    inline constexpr u32 MAX_DEBUG_VERTICES = 1u << 20;
    inline constexpr u32 MAX_MATERIAL_SLOTS = 8;
    inline constexpr u32 INVALID_INDEX = 0xFFFFFFFFu;

    /// <summary>
    /// Maximum number of parts accepted in a mesh and ordered by the draw list builder.
    /// </summary>
    inline constexpr u32 MAX_MESH_SUBMESHES = 1u << 16;

    /// <summary>
    /// Number of texture slots of a material: base colour, metallic-roughness, normal, occlusion, emissive.
    /// </summary>
    inline constexpr u32 MATERIAL_TEXTURE_SLOTS = 5;

    /// <summary>
    /// Mip levels of the environment cubemaps (sky and prefiltered specular).
    /// </summary>
    inline constexpr u32 ENVIRONMENT_MIP_COUNT = 6;

    /// <summary>
    /// Faces of a cubemap, in the +X, -X, +Y, -Y, +Z, -Z order of D3D and Vulkan.
    /// </summary>
    inline constexpr u32 CUBEMAP_FACE_COUNT = 6;

    /// <summary>
    /// Bins of the auto-exposure luminance histogram.
    /// </summary>
    inline constexpr u32 EXPOSURE_HISTOGRAM_BINS = 256;

    /// <summary>
    /// Mip levels of the bloom chain.
    /// </summary>
    inline constexpr u32 BLOOM_MIP_COUNT = 6;

    /// <summary>
    /// Passes one view's render graph executes at most: a pass per shadow cascade, the bloom chain
    /// (BLOOM_MIP_COUNT down passes, one up pass fewer) and twenty-two single passes (shadow_atlas,
    /// depth_prepass, msaa_depth_resolve, light_cull, ssao_gtao, ssao_blur_h, ssao_blur_v, forward_opaque,
    /// skybox, forward_blend, world_sprites, debug_draw, msaa_hdr_resolve, exposure_histogram,
    /// exposure_adapt, tonemap, fxaa, screen_sprites, selection_mask, selection_edge, blit, ui_pass).
    /// The two resolves belong to MSAA, fxaa to the FXAA filter, the two selection passes to a view with
    /// an outline and ui_pass to a view that draws game UI (docs/design/19_ui_system.md 13.3).
    /// render_stats::passNames holds MAX_VIEWS times this many. CPU-only: not mirrored in gpu_types.hlsli.
    /// </summary>
    inline constexpr u32 MAX_PASSES_PER_VIEW = MAX_SHADOW_CASCADES + (2 * BLOOM_MIP_COUNT - 1) + 22;

    /// <summary>
    /// Frames a single-sample transient texture, and every transient buffer, may stay pooled without use: it
    /// is kept while it has been unused for at most this many frames and released by the next end_frame.
    /// </summary>
    inline constexpr u32 TRANSIENT_EVICTION_FRAMES = 120;

    /// <summary>
    /// TRANSIENT_EVICTION_FRAMES for multisampled transient textures. An MSAA set is large (about 133 MB per
    /// view at 1080p and 4x) and every view size is its own pool entry, so it is released quickly: when a
    /// view's size or sample count changes, the old set lives this many frames past its last use beside the new
    /// one, so at most two of that view's sets are alive once the new size has held for
    /// TRANSIENT_MSAA_EVICTION_FRAMES frames. A size that changes on every frame (a viewport drag) keeps the
    /// sets of at most the last TRANSIENT_MSAA_EVICTION_FRAMES + 2 frames of that view alive, instead of one per
    /// frame of the last TRANSIENT_EVICTION_FRAMES. The cached binding sets that reference a multisampled
    /// texture are released on this window too, so they do not keep it alive longer.
    /// </summary>
    inline constexpr u32 TRANSIENT_MSAA_EVICTION_FRAMES = 3;

    /// <summary>
    /// Bytes of asset payload uploaded per frame at most; the remainder waits for the next frame.
    /// </summary>
    inline constexpr u64 UPLOAD_BUDGET_BYTES_PER_FRAME = u64{64} * 1024 * 1024;
}
