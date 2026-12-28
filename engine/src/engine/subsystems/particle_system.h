#pragma once

#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/system.h"
#include "conjure/ecs/world.h"
#include "conjure/renderer/particles.h"
#include "conjure/renderer/renderer.h"
#include "conjure/scene/scene.h"

#include <unordered_map>
#include <vector>

namespace conjure::engine {

    // Main thread only. No scene or ECS pointer survives a tick. The map owns entries, and rehashing
    // leaves their addresses valid. Removal invalidates the sorted traversal until the next rebuild.
    class particle_system {
        private:
            struct emitter {
                explicit emitter(renderer::particle_history &history);
                ecs::entity owner = {};
                u64 sequence = 0;
                std::vector<renderer::particle_request> calls = {};
                u32 demand = 0;
                u32 granted = 0;
                bool active = false;
                renderer::particle_simulation simulation;
                u32 pending = 0;
            };

            renderer::particle_history mHistory = {};
            std::unordered_map<ecs::entity, emitter> mEmitters = {};
            std::vector<emitter *> mOrder = {};
            std::vector<ecs::observer_id> mObservers = {};
            u64 mNext = 0;
            usize mRemainderStart = 0;
            bool mDirty = false;

        public:
            particle_system();
            ~particle_system();

        public:
            void connect(ecs::world &world);
            void disconnect(ecs::world &world);
            [[nodiscard]] core::result<void> request(
              const scene::scene &active, ecs::entity owner, u32 count, bool running
            );
            void step(ecs::system_context &context, const scene::scene &active, bool presenting);
            void extract(
              const ecs::world &world, renderer::renderer &instance, renderer::render_scene &target, f32 lag
            );

        private:
            emitter &remember(ecs::entity owner);
            void forget(ecs::entity target);
            void share(u32 &available, bool continuous);
            void order();
    };

}
