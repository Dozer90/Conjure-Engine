#pragma once

#include "editor/core/box_select.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <array>
#include <map>
#include <mutex>
#include <span>
#include <tuple>
#include <vector>

namespace conjure::assets {
    class asset_manager;
}

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::renderer {
    struct mesh_renderer_component;
    struct sprite_component;
    struct sprite_playbacks;
}

namespace conjure::editor {

    // Only the non-transparent extent of a frame, in unit quad coordinates. Lives for one drag or
    // command and retains no pointer into an asset. A publication or a different frame gets a new key.
    struct box_frame_cache {
        using key = std::tuple<core::uuid, u32, std::array<f32, 4>>;
        std::map<key, math::vec4> visible = {};
        std::mutex mutex = {};
    };

    // One precise Intersect query. Reads published asset memory on this frame only. No loads or GPU reads.
    struct box_precision {
        box_view view = {};
        box_area area = {};
        u32 viewportHeight = 720;
        const assets::asset_manager *assets = nullptr;
        box_frame_cache *frames = nullptr;
        core::jobs::job_system *jobs = nullptr;
        const renderer::sprite_playbacks *playbacks = nullptr;

        [[nodiscard]] std::vector<core::uuid> select(
          const scene::scene &scene, std::span<const box_target> targets, std::span<const scene_mark> marks
        ) const;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        [[nodiscard]] static math::aabb sprite_box(const math::vec2 &size) noexcept {
            return math::aabb::from_center_extents(math::vec3(0.0f), math::vec3(glm::abs(size * 0.5f), 0.0f));
        }

        [[nodiscard]] math::mat4 screen_projection() const noexcept;
        [[nodiscard]] bool sprite(const renderer::sprite_component &picture, const math::mat4 &pose) const;
        [[nodiscard]] bool mesh(const renderer::mesh_renderer_component &model, const math::mat4 &pose) const;
#endif
    };
}
