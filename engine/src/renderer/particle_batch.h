#pragma once

#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/sprite_batch.h"
#include "renderer/culling.h"

#include "conjure/core/math/frustum.h"

#include <optional>
#include <span>
#include <vector>

namespace conjure::renderer {

    struct particle_draw {
        sprite_run run = {};
        u32 firstVertex = 0;
        bool additive = false;
    };

    // Reused between cameras and blend modes. Only the runs and their uploaded ranges survive preparation.
    class particle_batch {
        private:
            struct sort_item {
                f32 depth = 0.0f;
                u32 index = 0;
            };

            std::vector<sort_item> mOrder = {};
            std::vector<sprite> mQuads = {};
            sprite_batcher mBatch = {};
            u32 mCulled = 0;

        public:
            particle_batch();
            ~particle_batch();

        public:
            [[nodiscard]] const sprite_batcher &build(
              std::span<const particle> particles,
              const math::mat4 &viewFromWorld,
              bool additive,
              const math::frustum *frustum = nullptr,
              std::span<const particle_group> groups = {},
              const std::optional<radial_far_limit> &farLimit = std::nullopt
            );
            void append_runs(
              std::vector<particle_draw> &draws, u32 firstQuad, bool additive, u32 extraIndices = 0
            ) const;
            [[nodiscard]] u32 groups_culled() const noexcept {
                return mCulled;
            }
    };

}
