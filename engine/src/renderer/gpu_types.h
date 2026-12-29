#pragma once

#include "conjure/renderer/limits.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <cstddef>
#include <type_traits>

// C++ mirrors of engine/shaders/shared/gpu_types.hlsli (docs/design/02_renderer.md 2.5). Every struct
// is static_asserted against the byte size the HLSL header #defines, and tests/renderer/test_gpu_types.cpp
// re-reads the HLSL defines to prove both files agree. Matrices are glm column-major and uploaded
// verbatim; the shaders read them row by row (common.hlsli's pack_matrix pragma, -Zpr for dxc) and use
// mul(vector, matrix) (see the HLSL header).

namespace conjure::renderer::gpu {

    inline constexpr u32 VIEW_CONSTANTS_SIZE = 1024;
    inline constexpr u32 INSTANCE_SIZE = 112;
    inline constexpr u32 LIGHT_SIZE = 64;
    inline constexpr u32 SHADOW_TILE_SIZE = 96;
    inline constexpr u32 MATERIAL_CONSTANTS_SIZE = 64;
    inline constexpr u32 DRAW_CONSTANTS_SIZE = 16;
    inline constexpr u32 SPRITE_VERTEX_SIZE = 32;
    inline constexpr u32 DEBUG_VERTEX_SIZE = 16;
    inline constexpr u32 EXPOSURE_STATE_SIZE = 16;
    inline constexpr u32 TILE_LIST_STRIDE = 2 * (MAX_LIGHTS_PER_TILE + 1);
    inline constexpr u32 TILE_LIST_B_OFFSET = MAX_LIGHTS_PER_TILE + 1;

    inline constexpr u32 VIEW_FLAG_NO_POST_PROCESS = 1;
    inline constexpr u32 VIEW_FLAG_SHADOWS = 2;
    inline constexpr u32 VIEW_FLAG_SSAO = 4;
    inline constexpr u32 VIEW_FLAG_ENVIRONMENT = 8;
    inline constexpr u32 VIEW_FLAG_AUTO_EXPOSURE = 16;
    inline constexpr u32 VIEW_FLAG_BLOOM = 32;
    inline constexpr u32 VIEW_FLAG_DEBUG_AO = 64;              // render_view::debugMode AMBIENT_OCCLUSION
    inline constexpr u32 VIEW_FLAG_KEEP_COVERAGE_ALPHA = 128;  // view_flags::KEEP_COVERAGE_ALPHA

    inline constexpr u32 MATERIAL_FLAG_DOUBLE_SIDED = 1;
    inline constexpr u32 MATERIAL_FLAG_UNLIT = 2;
    // Lit by the diffuse (Lambert) term alone: no specular lobe and no specular IBL. Renderer-internal, set only on
    // the default material an empty material slot draws (gpu_resource_cache::default_material); no .cmat sets it.
    inline constexpr u32 MATERIAL_FLAG_DIFFUSE_ONLY = 4;
    inline constexpr u32 INSTANCE_FLAG_RECEIVES_SHADOWS = 1;
    inline constexpr u32 INSTANCE_FLAG_MIRRORED = 2;

    // Tile list B, set only by the blended forward pass, so the shader also reads it as "blended draw: write
    // the base-colour alpha" (forward_pbr.hlsl output_alpha; every other draw writes alpha 1).
    inline constexpr u32 DRAW_FLAG_LIGHT_LIST_B = 1;
    inline constexpr u32 DRAW_FLAG_SCREEN_SPACE = 2;
    inline constexpr u32 DRAW_FLAG_POINT_SAMPLER = 4;
    inline constexpr u32 DRAW_FLAG_KARIS_AVERAGE = 8;

    // imgui.hlsl declares its own push-constant block (CONJURE_IMGUI_CONSTANTS_SIZE, CONJURE_IMGUI_FLAG_*):
    // it cannot include gpu_types.hlsli, whose draw_constants block sits at the same register.
    inline constexpr u32 IMGUI_CONSTANTS_SIZE = 32;
    inline constexpr u32 IMGUI_FLAG_ENCODE_SRGB = 1;
    inline constexpr u32 IMGUI_FLAG_PREMULTIPLIED = 2;

    // ui.hlsl declares its own push-constant block for the same reason (CONJURE_UI_CONSTANTS_SIZE,
    // CONJURE_UI_MATERIAL_*, CONJURE_UI_FLAG_*). The material values are those of renderer::ui_material.
    inline constexpr u32 UI_CONSTANTS_SIZE = 32;
    inline constexpr u32 UI_MATERIAL_SOLID = 0;
    inline constexpr u32 UI_MATERIAL_IMAGE = 1;
    inline constexpr u32 UI_MATERIAL_SDF_TEXT = 2;
    inline constexpr u32 UI_MATERIAL_COVERAGE_TEXT = 3;
    inline constexpr u32 UI_FLAG_ENCODE_SRGB = 1;

    /// <summary>
    /// Near plane of every local-light shadow projection (CONJURE_LOCAL_SHADOW_NEAR_PLANE in the HLSL
    /// header): the shaders linearise the reverse-Z atlas depths with it for the PCSS penumbra.
    /// </summary>
    inline constexpr f32 LOCAL_SHADOW_NEAR_PLANE = 0.05f;

    struct view_constants {
        math::mat4 viewFromWorld = math::mat4(1.0f);
        math::mat4 clipFromView = math::mat4(1.0f);
        math::mat4 clipFromWorld = math::mat4(1.0f);
        math::mat4 worldFromClip = math::mat4(1.0f);
        math::mat4 viewFromClip = math::mat4(1.0f);
        math::vec4 cameraPosition = math::vec4(0.0f);
        math::vec4 viewportSize = math::vec4(0.0f);     // the view's size (its textures'), then its inverse
        math::vec4 nearFarExposure = math::vec4(0.0f);
        math::uvec4 counts = math::uvec4(0);
        math::uvec4 flags = math::uvec4(0);
        math::vec4 ssaoParams = math::vec4(0.0f);
        math::vec4 environmentParams = math::vec4(0.0f);
        math::vec4 shadowParams = math::vec4(0.0f);
        math::vec4 postProcess = math::vec4(0.0f);
        math::vec4 cascadeSplits = math::vec4(0.0f);
        std::array<math::mat4, MAX_SHADOW_CASCADES> cascadeClipFromWorld = {};
        std::array<math::vec4, 7> shCoefficients = {};
        math::vec4 exposureParams = math::vec4(0.0f);
        math::vec4 exposureParams2 = math::vec4(0.0f);  // max EV, background colour (linear rgb)
        math::vec4 shadowParams2 = math::vec4(0.0f);    // directional source radius (radians, PCSS), unused x3
        math::vec4 viewportRect = math::vec4(0.0f);     // x0, y0, x1, y1 in the view's textures (x1, y1 exclusive)
        math::vec4 antiAliasingParams = math::vec4(0.0f);  // MSAA sample count, FXAA sub-pixel, unused x2
        std::array<math::vec4, 6> reserved = {};
    };

    struct instance {
        math::vec4 world0 = math::vec4(0.0f);
        math::vec4 world1 = math::vec4(0.0f);
        math::vec4 world2 = math::vec4(0.0f);
        math::vec4 normal0 = math::vec4(0.0f);
        math::vec4 normal1 = math::vec4(0.0f);
        math::vec4 normal2 = math::vec4(0.0f);
        math::vec4 colour = math::vec4(1.0f);
    };

    struct light {
        math::vec4 positionRange = math::vec4(0.0f);
        // Point lights need no direction or cone. Store inner range in x and the Smooth exponent
        // in y (zero for Natural), leaving z and w unused.
        math::vec4 directionCosOuter = math::vec4(0.0f);
        math::vec4 colourIntensity = math::vec4(0.0f);
        math::vec4 params = math::vec4(0.0f);
    };

    struct shadow_tile {
        math::mat4 clipFromWorld = math::mat4(1.0f);
        math::vec4 atlasRect = math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        math::vec4 params = math::vec4(0.0f);
    };

    struct material_constants {
        math::vec4 baseColourFactor = math::vec4(1.0f);
        math::vec4 emissive = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        math::vec4 params = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
        math::uvec4 flags = math::uvec4(0);
    };

    struct draw_constants {
        u32 firstInstance = 0;
        u32 flags = 0;
        f32 param0 = 0.0f;
        f32 param1 = 0.0f;
    };

    struct exposure_state {
        f32 exposure = 1.0f;
        f32 ev100 = 0.0f;
        f32 lastTargetEv100 = 0.0f;
        f32 pad = 0.0f;
    };

    /// <summary>
    /// The push constants of imgui.hlsl: the display rectangle the vertices are projected from and the
    /// per-draw flags (IMGUI_FLAG_*). Scalars only, so the D3D12 and Vulkan layouts agree.
    /// </summary>
    struct imgui_constants {
        f32 displayX = 0.0f;
        f32 displayY = 0.0f;
        f32 sizeX = 1.0f;
        f32 sizeY = 1.0f;
        u32 flags = 0;
        u32 padding0 = 0;
        u32 padding1 = 0;
        u32 padding2 = 0;
    };

    /// <summary>
    /// The push constants of ui.hlsl (docs/design/19_ui_system.md 13.3): the target's size in pixels, which the
    /// vertices are projected from, the command's material (UI_MATERIAL_*), its flags (UI_FLAG_ENCODE_SRGB for an
    /// IMAGE whose texture samples linear) and its SDF edge gain. They reach the shader as push constants, never
    /// through the view constants, so the same pipeline can draw UI outside any view. Scalars only, so the D3D12
    /// and Vulkan layouts agree.
    /// </summary>
    struct ui_constants {
        f32 targetWidth = 1.0f;
        f32 targetHeight = 1.0f;
        u32 material = UI_MATERIAL_SOLID;
        u32 flags = 0;
        f32 edgeGain = 0.0f;
        u32 padding0 = 0;
        u32 padding1 = 0;
        u32 padding2 = 0;
    };

    static_assert(sizeof(view_constants) == VIEW_CONSTANTS_SIZE, "gpu_view_constants is 1024 bytes");
    static_assert(offsetof(view_constants, cameraPosition) == 320, "gpu_view_constants::cameraPosition offset");
    static_assert(offsetof(view_constants, counts) == 368, "gpu_view_constants::counts offset");
    static_assert(
      offsetof(view_constants, cascadeClipFromWorld) == 480,
      "gpu_view_constants::cascadeClipFromWorld offset"
    );
    static_assert(offsetof(view_constants, shCoefficients) == 736, "gpu_view_constants::shCoefficients offset");
    static_assert(offsetof(view_constants, exposureParams) == 848, "gpu_view_constants::exposureParams offset");
    static_assert(offsetof(view_constants, exposureParams2) == 864, "gpu_view_constants::exposureParams2 offset");
    static_assert(offsetof(view_constants, shadowParams2) == 880, "gpu_view_constants::shadowParams2 offset");
    static_assert(offsetof(view_constants, viewportRect) == 896, "gpu_view_constants::viewportRect offset");
    static_assert(
      offsetof(view_constants, antiAliasingParams) == 912,
      "gpu_view_constants::antiAliasingParams offset"
    );
    static_assert(offsetof(view_constants, reserved) == 928, "gpu_view_constants::reserved offset");
    static_assert(sizeof(instance) == INSTANCE_SIZE, "gpu_instance is 112 bytes");
    static_assert(sizeof(light) == LIGHT_SIZE, "gpu_light is 64 bytes");
    static_assert(sizeof(shadow_tile) == SHADOW_TILE_SIZE, "gpu_shadow_tile is 96 bytes");
    static_assert(sizeof(material_constants) == MATERIAL_CONSTANTS_SIZE, "gpu_material_constants is 64 bytes");
    static_assert(sizeof(draw_constants) == DRAW_CONSTANTS_SIZE, "gpu_draw_constants is 16 bytes");
    static_assert(sizeof(exposure_state) == EXPOSURE_STATE_SIZE, "gpu_exposure_state is 16 bytes");
    static_assert(sizeof(imgui_constants) == IMGUI_CONSTANTS_SIZE, "imgui_constants is 32 bytes");
    static_assert(sizeof(ui_constants) == UI_CONSTANTS_SIZE, "ui_constants is 32 bytes");
    static_assert(offsetof(ui_constants, material) == 8, "ui_constants::material offset");
    static_assert(offsetof(ui_constants, edgeGain) == 16, "ui_constants::edgeGain offset");
    static_assert(std::is_trivially_copyable_v<view_constants>, "view constants are uploaded verbatim");
    static_assert(std::is_trivially_copyable_v<instance>, "instances are uploaded verbatim");

    /// <summary>
    /// Fills the three row vectors of a world matrix and of its normal matrix (inverse transpose of
    /// the upper 3x3) into an instance record.
    /// </summary>
    [[nodiscard]] instance make_instance(
      const math::mat4 &worldFromLocal,
      u32 entityId,
      u32 flags,
      const math::vec4 &colour = math::vec4(1.0f)
    ) noexcept;

    /// <summary>
    /// Reinterprets an unsigned integer as the float that shares its bits (asfloat in HLSL).
    /// </summary>
    [[nodiscard]] f32 bits_as_float(u32 bits) noexcept;

    /// <summary>
    /// Inverse of bits_as_float (asuint in HLSL).
    /// </summary>
    [[nodiscard]] u32 float_as_bits(f32 value) noexcept;
}
