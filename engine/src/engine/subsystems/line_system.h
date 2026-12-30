#pragma once

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"

#include <span>
#include <unordered_map>
#include <vector>

namespace conjure::engine {

    // Each override belongs to one live component. Never serialize script points or share them
    // between the editing world and a new Play session.
    class line_system {
        private:
            std::unordered_map<ecs::entity, std::vector<math::vec3>> mOverrides = {};
            u32 mEnabled = 0;

        public:
            line_system();
            ~line_system();

        public:
            void connect(ecs::world &world, std::vector<ecs::observer_id> &observers);
            void reset();
            [[nodiscard]] core::result<void> set_points(
              const ecs::world &world,
              ecs::entity owner,
              std::span<const math::vec3> points
            );
            void extract(
              ecs::system_context &context,
              renderer::renderer &instance,
              renderer::render_scene &target,
              bool attached
            ) const;
    };
}
