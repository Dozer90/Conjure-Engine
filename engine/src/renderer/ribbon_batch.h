#pragma once

#include "renderer/culling.h"

#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/sprite_batch.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <optional>
#include <span>
#include <vector>

namespace conjure::renderer {

    struct frame_view_state;

    // A camera owns its cached geometry. Sprite filtering and particle uploads can change the
    // offsets every frame, so only the final merge uses absolute index offsets.
    class ribbon_batch {
        private:
            struct strip_run {
                sprite_run draw = {};
                i16 layer = 0;
                i16 order = 0;
            };

            std::vector<ribbon> mStrips = {};
            std::vector<ribbon_point> mPoints = {};
            math::frustum mFrustum = {};
            math::vec3 mFacing = math::vec3(0.0f);
            std::optional<math::vec3> mEye = std::nullopt;
            std::optional<radial_far_limit> mFar = std::nullopt;
            std::vector<sprite_vertex> mVertices = {};
            std::vector<u32> mIndices = {};
            std::vector<strip_run> mRuns = {};
            std::vector<sprite_run> mMerged = {};
            u32 mIndexBase = 0;
            u32 mVertexBase = 0;

        public:
            ribbon_batch();
            ~ribbon_batch();

        public:
            void build(const render_scene &scene, const frame_view_state &view);
            void merge(
              frame_view_state &view,
              const render_scene &scene,
              const sprite_batcher &sprites,
              std::span<const u32> indices,
              u32 vertexBase,
              u32 indexBase
            );

            [[nodiscard]] std::span<const sprite_vertex> vertices() const noexcept {
                return mVertices;
            }

            [[nodiscard]] std::span<const u32> indices() const noexcept {
                return mIndices;
            }

            [[nodiscard]] u32 first_vertex(const sprite_run &run) const noexcept {
                return run.firstIndex >= mIndexBase ? mVertexBase : 0;
            }

            [[nodiscard]] bool contains(const sprite_run &run) const noexcept {
                return run.firstIndex >= mIndexBase;
            }

        private:
            void append(const ribbon &strip);
    };
}
