#pragma once

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"

#include <array>
#include <bitset>
#include <unordered_map>
#include <vector>

namespace conjure::engine {

    // Only fixed steps advance time. Extraction borrows the displayed tip for this picture
    // without adding samples for additional cameras, repaints, or frames while paused.
    class trail_system {
        private:
            static constexpr u32 CAPACITY = 256;

            struct sample {
                math::vec3 position = math::vec3(0.0f);
                f32 age = 0.0f;
            };

            struct history {
                std::array<sample, CAPACITY> points = {};
                std::bitset<CAPACITY> starts = {};
                u32 oldest = 0;
                u32 count = 0;
                bool emitting = false;
                ecs::entity body = ecs::NULL_ENTITY;
                math::vec3 lastBodyPosition = math::vec3(0.0f);
                math::quat lastBodyRotation = math::quat(1.0f, 0.0f, 0.0f, 0.0f);

                void stop() {
                    emitting = false;
                    body = ecs::NULL_ENTITY;
                }

                void age(f32 delta, f32 lifetime);
                void record(math::vec3 position, f32 minDistance);
                void append(
                  renderer::render_scene &target,
                  renderer::ribbon strip,
                  const renderer::trail_component &settings,
                  math::vec3 tip,
                  f32 lag
                ) const;
            };

            std::unordered_map<ecs::entity, history> mTrails = {};
            u32 mEnabled = 0;

        public:
            trail_system();
            ~trail_system();

        public:
            void connect(ecs::world &world, std::vector<ecs::observer_id> &observers);
            void reset();
            [[nodiscard]] core::result<void> clear(const ecs::world &world, ecs::entity owner);
            void stop_emitting(ecs::entity owner);
            void step(ecs::system_context &context);
            void extract(
              ecs::system_context &context,
              renderer::renderer &instance,
              renderer::render_scene &target,
              f32 lag
            );
    };
}
