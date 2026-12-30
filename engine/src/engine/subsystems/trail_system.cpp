#include "engine/subsystems/trail_system.h"

#include "engine/subsystems/renderer_components.h"
#include "engine/subsystems/ribbon_style.h"

#include "conjure/core/error.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/view.h"
#include "conjure/scene/components.h"

using namespace conjure;
using namespace conjure::engine;

trail_system::trail_system() {}
trail_system::~trail_system() {}

void trail_system::connect(ecs::world &world, std::vector<ecs::observer_id> &observers) {
    const auto id = world.registry().id_of<renderer::trail_component>();
    if (world.instance_count(id) != 0) {
        world.view<const renderer::trail_component>().for_each(
          [this](ecs::entity, const renderer::trail_component &) { ++mEnabled; }
        );
    }
    observers.push_back(world.observe(
      id, ecs::component_event::ADDED,
      [this](ecs::world &, ecs::entity, ecs::component_id, ecs::command_buffer &) { ++mEnabled; }
    ));
    observers.push_back(world.observe(
      id, ecs::component_event::REMOVED,
      [this](ecs::world &, ecs::entity owner, ecs::component_id, ecs::command_buffer &) {
          --mEnabled;
          mTrails.erase(owner);
      }
    ));
    const auto off = [this](ecs::world &, ecs::entity owner, ecs::component_id, ecs::command_buffer &) {
        if (!mTrails.empty()) {
            mTrails.erase(owner);
        }
    };
    observers.push_back(world.observe(world.registry().id_of<scene::inactive>(), ecs::component_event::ADDED, off));
    observers.push_back(world.observe(world.registry().id_of<scene::disabled>(), ecs::component_event::ADDED, off));
}

void trail_system::reset() {
    mEnabled = 0;
    mTrails.clear();
}

core::result<void> trail_system::clear(const ecs::world &world, ecs::entity owner) {
    if (!world.is_alive(owner)) {
        return core::make_error(ecs::ecs_error::ENTITY_NOT_ALIVE, "trail object no longer exists");
    }
    if (!world.has<renderer::trail_component>(owner)) {
        return core::make_error(ecs::ecs_error::COMPONENT_NOT_PRESENT, "object has no Trail");
    }
    mTrails.erase(owner);
    return core::result<void>::success();
}

void trail_system::stop_emitting(ecs::entity owner) {
    if (const auto entry = mTrails.find(owner); entry != mTrails.end()) {
        entry->second.stop();
    }
}

void trail_system::history::age(f32 delta, f32 lifetime) {
    for (u32 i = 0; i < count; ++i) {
        points[(oldest + i) % CAPACITY].age += delta;
    }
    // Keep one step for an interpolated camera that still shows the previous pose.
    while (count != 0 && points[oldest].age >= lifetime + delta) {
        oldest = (oldest + 1) % CAPACITY;
        --count;
    }
}

void trail_system::history::record(math::vec3 position, f32 minDistance) {
    if (emitting && count != 0) {
        const auto previous = points[(oldest + count - 1) % CAPACITY].position;
        if (position == previous || glm::distance(previous, position) < minDistance) {
            return;
        }
    }
    const u32 slot = (oldest + count) % CAPACITY;
    if (count == CAPACITY) {
        oldest = (oldest + 1) % CAPACITY;
    } else {
        ++count;
    }
    points[slot] = {position, 0.0f};
    starts[slot] = !emitting;
    emitting = true;
}

void trail_system::step(ecs::system_context &context) {
    if (mEnabled == 0) {
        return;
    }
    const auto &world = context.world();
    const f32 delta = context.frame().fixedDeltaTime;
    context.view<const renderer::trail_component>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](ecs::entity owner, const renderer::trail_component &settings) {
          if (!(settings.lifetime > 0.0f)) {
              mTrails.erase(owner);
              return;
          }
          if (!settings.emitting && !mTrails.contains(owner)) {
              return;
          }
          auto &trail = mTrails[owner];
          trail.age(delta, settings.lifetime);
          if (!settings.emitting) {
              trail.stop();
              if (trail.count == 0) {
                  mTrails.erase(owner);
              }
              return;
          }

          // The world matrix is propagated later. Apply local poses to the point in
          // child-to-parent order, stopping at the first world-space physics pose.
          math::vec3 position(0.0f);
          ecs::entity node = owner;
          ecs::entity body = ecs::NULL_ENTITY;
          for (u32 depth = 0; depth <= scene::MAX_HIERARCHY_DEPTH && !node.is_null(); ++depth) {
              if (const auto *pose = world.get<scene::interpolated_transform>(node); pose != nullptr) {
                  body = node;
                  // A continuous step starts at the last pose even for a fast turn. A teleport
                  // can move a child emitter by rotation alone. Either quaternion sign is valid.
                  const auto &previous = pose->previous;
                  const bool sameRotation = trail.lastBodyRotation == previous.rotation ||
                    trail.lastBodyRotation == -previous.rotation;
                  if (trail.body == node && (trail.lastBodyPosition != previous.position || !sameRotation)) {
                      trail.count = 0;
                  }
                  trail.lastBodyPosition = pose->current.position;
                  trail.lastBodyRotation = pose->current.rotation;
                  position = pose->current.transform_point(position);
                  break;
              }
              if (const auto *local = world.get<scene::local_transform>(node); local != nullptr) {
                  position = local->to_transform().transform_point(position);
              }
              const auto *parent = world.get<scene::parent>(node);
              node = parent != nullptr ? parent->value : ecs::NULL_ENTITY;
          }
          if (trail.emitting && body != trail.body) {
              trail.count = 0;
          }
          trail.body = body;
          trail.record(position, settings.minDistance);
      });
}

void trail_system::history::append(
  renderer::render_scene &target,
  renderer::ribbon strip,
  const renderer::trail_component &settings,
  math::vec3 tip,
  f32 lag
) const {
    auto &output = target.ribbonPoints;
    strip.first = static_cast<u32>(output.size());
    const auto finish = [&]() {
        strip.count = static_cast<u32>(output.size()) - strip.first;
        if (strip.count >= 2) {
            target.ribbons.push_back(strip);
        } else {
            output.resize(strip.first);
        }
        strip.first = static_cast<u32>(output.size());
    };
    // Walk newest first: the start cap, width, and colour belong to the live tip.
    if (settings.emitting && emitting) {
        output.push_back({tip, 0.0f});
    }
    const f32 delay = body.is_null() ? 0.0f : lag;
    for (u32 i = 0; i < count; ++i) {
        const u32 slot = (oldest + count - 1 - i) % CAPACITY;
        const auto &point = points[slot];
        const f32 ageSeconds = point.age - delay;
        if (ageSeconds >= settings.lifetime) {
            break;
        }
        // The last fixed sample may still be ahead of the interpolated head.
        if (ageSeconds >= 0.0f && (output.size() == strip.first || point.position != output.back().position)) {
            output.push_back({point.position, ageSeconds / settings.lifetime});
        }
        if (starts[slot]) {
            finish();
        }
    }
    finish();
}

void trail_system::extract(
  ecs::system_context &context,
  renderer::renderer &instance,
  renderer::render_scene &target,
  f32 lag
) {
    if (mTrails.empty()) {
        return;
    }
    context.view<const renderer::trail_component, const scene::render_world_transform>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](
        ecs::entity owner,
        const renderer::trail_component &settings,
        const scene::render_world_transform &pose
      ) {
          const auto entry = mTrails.find(owner);
          if (entry == mTrails.end()) {
              return;
          }
          // The Inspector can switch emission off and back on while fixed steps are paused.
          auto &trail = entry->second;
          if (!settings.emitting) {
              trail.stop();
          }
          if (settings.lifetime > 0.0f) {
              trail.append(target, ribbon_style(settings, instance), settings, math::vec3(pose.matrix[3]), lag);
          }
      });
}
