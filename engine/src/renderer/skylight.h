#pragma once

#include "renderer/gpu_types.h"
#include "renderer/pipeline_cache.h"

#include "conjure/renderer/limits.h"

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <nvrhi/nvrhi.h>

#include <array>

namespace conjure::renderer {
    struct render_scene;
    struct renderer_state;

    /// <summary>
    /// One atmosphere per renderer. No GPU objects until a scene uses a Skylight. Build all
    /// pipelines before acquiring the frame and update the table at most once before its views.
    /// </summary>
    class skylight_resources {
        private:
            using sky_parameters = std::array<math::vec4, 6>;
            sky_parameters mLast = {};
            bool mReady = false;
            nvrhi::BufferHandle mParameters = nullptr;
            struct sky_table {
                nvrhi::TextureHandle texture = nullptr;
                nvrhi::BindingLayoutHandle layout = nullptr;
                nvrhi::ComputePipelineHandle pipeline = nullptr;
                nvrhi::BindingSetHandle bindings = nullptr;
            };
            sky_table mTransmission = {};
            sky_table mMultiple = {};
            sky_table mTable = {};
            // Indexed by the settled sample count, one of 1, 2, 4 or 8.
            std::array<nvrhi::GraphicsPipelineHandle, 9> mBackground = {};

            static constexpr u32 LEVELS = ENVIRONMENT_MIP_COUNT;
            nvrhi::BufferHandle mCoefficients = nullptr;
            nvrhi::TextureHandle mReflections = nullptr;
            nvrhi::BindingLayoutHandle mDiffuseLayout = nullptr;
            nvrhi::BindingLayoutHandle mSpecularLayout = nullptr;
            nvrhi::ComputePipelineHandle mDiffusePipeline = nullptr;
            nvrhi::ComputePipelineHandle mSpecularPipeline = nullptr;
            nvrhi::BindingSetHandle mDiffuseSet = nullptr;
            std::array<nvrhi::BindingSetHandle, LEVELS> mSpecularSets = {};

            // Forward uses a GPU-copyable constant buffer for the live SH coefficients. Keep
            // the original PBR shaders and the same three raster states for each material mode.
            using raster_states = std::array<nvrhi::GraphicsPipelineHandle, 3>;
            using forward_states = std::array<raster_states, 3>;
            std::array<forward_states, 9> mForward = {};
            nvrhi::BufferHandle mConstants = nullptr;
            nvrhi::BindingLayoutHandle mForwardLayout = nullptr;

            [[nodiscard]] core::result<void> create_tables(renderer_state &state);
            [[nodiscard]] core::result<void> create_lighting(renderer_state &state);
            [[nodiscard]] core::result<void> prepare_forward(renderer_state &state, u32 samples);

        public:
            // The source that supplied each exposure buffer's previous measurement.
            std::array<bool, MAX_VIEWS> meteredSky = {};

            [[nodiscard]] core::result<void> prepare(renderer_state &state);
            void update(renderer_state &state, const render_scene &scene);

            void prepare_view(nvrhi::ICommandList &commands, const gpu::view_constants &view) const;

            [[nodiscard]] static constexpr f32 last_level() noexcept {
                return static_cast<f32>(LEVELS - 1);
            }

            [[nodiscard]] nvrhi::IGraphicsPipeline *forward(
              graphics_variant variant, bool doubleSided, u32 samples, bool mirrored
            ) const noexcept;

            [[nodiscard]] nvrhi::IBindingLayout *forward_layout() const noexcept {
                return mForwardLayout;
            }

            [[nodiscard]] nvrhi::IBuffer *constants() const noexcept {
                return mConstants;
            }

            [[nodiscard]] nvrhi::ITexture *reflections() const noexcept {
                return mReflections;
            }

            [[nodiscard]] nvrhi::ITexture *table() const noexcept {
                return mTable.texture;
            }

            [[nodiscard]] nvrhi::IBuffer *parameters() const noexcept {
                return mParameters;
            }

            [[nodiscard]] nvrhi::IGraphicsPipeline *background(u32 samples) const noexcept {
                return mBackground[samples];
            }
    };
}
