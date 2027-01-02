#include "engine/subsystems/particle_system.h"

#include "engine/subsystems/renderer_components.h"

#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/scene/components.h"
#include "conjure/scene/transform_system.h"

#include <algorithm>
#include <limits>

using namespace conjure;
using namespace conjure::engine;

particle_system::emitter::emitter(renderer::particle_history &history) : simulation(history) {}

particle_system::particle_system() {}

particle_system::~particle_system() {}

void particle_system::connect(ecs::world &world) {
    const auto removed = [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
        forget(target);
    };
    const auto &registry = world.registry();
    mObservers.push_back(world.observe(
      registry.id_of<renderer::particle_emitter_component>(), ecs::component_event::ADDED,
      [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
          remember(target);
      }
    ));
    // A component switched off and back on before the next tick must still start a new spray.
    mObservers.push_back(world.observe(
      registry.id_of<renderer::particle_emitter_component>(), ecs::component_event::REMOVED, removed
    ));
    mObservers.push_back(world.observe(registry.id_of<scene::disabled>(), ecs::component_event::ADDED, removed));
    mObservers.push_back(world.observe(registry.id_of<scene::inactive>(), ecs::component_event::ADDED, removed));
    mObservers.push_back(world.observe_destroyed(
      [this](ecs::world &, ecs::entity target, ecs::command_buffer &) { forget(target); }
    ));
}

void particle_system::disconnect(ecs::world &world) {
    for (const auto id : mObservers) {
        world.unobserve(id);
    }
    mObservers.clear();
    mOrder.clear();
    mEmitters.clear();
    mRemainderStart = 0;
    mDirty = false;
}

particle_system::emitter &particle_system::remember(ecs::entity owner) {
    auto [at, inserted] = mEmitters.try_emplace(owner, mHistory);
    emitter &entry = at->second;
    if (inserted) {
        entry.owner = owner;
        entry.sequence = mNext++;
        mDirty = true;
    }
    return entry;
}

void particle_system::forget(ecs::entity target) {
    if (!mEmitters.empty() && mEmitters.erase(target) != 0) {
        mDirty = true;
    }
}

void particle_system::order() {
    if (!mDirty) {
        return;
    }
    mOrder.clear();
    for (auto &pair : mEmitters) {
        mOrder.push_back(&pair.second);
    }
    std::ranges::sort(mOrder, [](const emitter *left, const emitter *right) {
        return left->sequence < right->sequence;
    });
    mDirty = false;
}

core::result<void> particle_system::request(
  const scene::scene &active, ecs::entity owner, u32 count, bool running
) {
    const auto &world = active.world();
    if (!world.is_alive(owner)) {
        return core::make_error(ecs::ecs_error::ENTITY_NOT_ALIVE, "particle emitter object no longer exists");
    }
    if (!world.has<renderer::particle_emitter_component>(owner)) {
        return core::make_error(ecs::ecs_error::COMPONENT_NOT_PRESENT, "object has no Particle Emitter");
    }
    if (running && world.get_enabled<renderer::particle_emitter_component>(owner) != nullptr &&
        !world.has<scene::disabled>(owner) && !world.has<scene::inactive>(owner)) {
        emitter &entry = remember(owner);
        // Beyond the largest possible pool no request can be admitted. Count it for the warning only.
        constexpr u32 MAX_BIRTHS = 4096;
        if (entry.pending < MAX_BIRTHS) {
            const auto pose = scene::compute_world_transform(active, owner);
            const auto recorded = std::min(count, MAX_BIRTHS - entry.pending);
            if (!entry.calls.empty() && entry.calls.back().pose == pose) {
                entry.calls.back().count += recorded;
            } else {
                entry.calls.push_back({pose, recorded});
            }
        }
        entry.pending += std::min(count, std::numeric_limits<u32>::max() - entry.pending);
    }
    return core::result<void>::success();
}

// Find the greatest equal allowance that fits. Rotate the first claim on any spare slots once per tick.
// No per-slot loop or temporary lists. An unconstrained world needs only the demand and grant passes.
void particle_system::share(u32 &available, bool continuous) {
    if (available == 0) {
        return;
    }
    u64 total = 0;
    u32 high = 0;
    for (emitter *entry : mOrder) {
        entry->demand = entry->active ? entry->simulation.wanted(entry->pending, continuous) : 0;
        total += entry->demand;
        high = std::max(high, entry->demand);
    }
    u32 low = 0;
    u64 used = 0;
    if (total <= available) {
        low = high;
        used = total;
    }
    while (low < high) {
        const u32 limit = (low + high + 1) / 2;
        u64 sum = 0;
        for (const emitter *entry : mOrder) {
            sum += std::min(entry->demand, limit);
        }
        if (sum <= available) {
            low = limit;
            used = sum;
        } else {
            high = limit - 1;
        }
    }
    available -= static_cast<u32>(used);
    usize index = mRemainderStart;
    for (usize i = 0; i < mOrder.size(); ++i) {
        emitter *entry = mOrder[index];
        if (++index == mOrder.size()) {
            index = 0;
        }
        entry->granted += std::min(entry->demand, low);
        if (entry->demand > low && available > 0) {
            ++entry->granted;
            --available;
        }
    }
}

void particle_system::step(ecs::system_context &context, const scene::scene &active, bool presenting) {
    mHistory.begin_step(presenting);
    u32 available = renderer::MAX_WORLD_PARTICLES;
    const ecs::world &world = context.world();
    context.view<const renderer::particle_emitter_component>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity owner, const renderer::particle_emitter_component &settings) {
          emitter &entry = remember(owner);
          entry.active = true;
          entry.granted = 0;
          entry.simulation.advance(settings, context.frame().fixedDeltaTime);
          available -= entry.simulation.count();
      });

    order();
    if (mOrder.empty()) {
        mRemainderStart = 0;
        return;
    }
    if (mRemainderStart >= mOrder.size()) {
        mRemainderStart = 0;
    }
    share(available, false);
    share(available, true);
    ++mRemainderStart;
    for (emitter *entry : mOrder) {
        if (!entry->active) {
            continue;
        }
        const auto pose = scene::compute_world_transform(active, entry->owner);
        const auto *named = world.get<scene::name>(entry->owner);
        const auto *id = world.get<scene::guid>(entry->owner);
        // Include spare world slots so the warning distinguishes a local limit from a world limit.
        entry->simulation.emit(
          pose, entry->granted + available, entry->pending, entry->owner.index, entry->calls,
          named != nullptr ? named->value : core::string_id{}, false,
          id != nullptr ? id->value : core::uuid{}
        );
        entry->active = false;
        entry->pending = 0;
        entry->calls.clear();
    }
}

void particle_system::extract(
  const ecs::world &world,
  renderer::renderer &instance,
  renderer::render_scene &target,
  f32 lag
) {
    mHistory.begin_picture(lag);
    order();
    for (const emitter *entry : mOrder) {
        const auto *settings = world.get_enabled<renderer::particle_emitter_component>(entry->owner);
        if (settings == nullptr || world.has<scene::disabled>(entry->owner) ||
            world.has<scene::inactive>(entry->owner)) {
            continue;
        }
        const auto &id = settings->texture.id();
        const u64 hash = id.hash();
        const u32 key = static_cast<u32>(hash ^ (hash >> 32)) & 0x7FFF'FFFFu;
        const auto bounds = entry->simulation.append(target.particles, instance.find_texture(id), key, settings, lag);
        if (bounds.is_valid()) {
            target.particleGroups.push_back({bounds, static_cast<u32>(target.particles.size())});
        }
    }
    mHistory.finish_picture(target);
}
