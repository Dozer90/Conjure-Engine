#include "engine/subsystems/line_system.h"

#include "engine/subsystems/renderer_components.h"
#include "engine/subsystems/ribbon_style.h"

#include "conjure/core/error.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/view.h"
#include "conjure/renderer/components.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <cmath>

using namespace conjure;
using namespace conjure::engine;

namespace {
    void extract_line(
      renderer::render_scene &target,
      renderer::ribbon strip,
      const math::mat4 &pose,
      std::span<const math::vec3> points
    ) {
        if (points.size() < 2) {
            return;
        }
        strip.first = static_cast<u32>(target.ribbonPoints.size());
        f32 distance = 0.0f;
        for (const math::vec3 &point : points) {
            const math::vec3 position(pose * math::vec4(point, 1.0f));
            if (target.ribbonPoints.size() > strip.first) {
                const f32 step = glm::distance(target.ribbonPoints.back().position, position);
                if (step == 0.0f) {
                    continue;
                }
                distance += step;
            }
            target.ribbonPoints.push_back({position, distance});
        }
        strip.count = static_cast<u32>(target.ribbonPoints.size()) - strip.first;
        if (strip.closed && strip.count > 1 &&
            target.ribbonPoints.back().position == target.ribbonPoints[strip.first].position) {
            target.ribbonPoints.pop_back();
            --strip.count;
            distance = target.ribbonPoints.back().progress;
        }
        // Two corners have no last side to add: such a line is drawn as an open one instead of vanishing.
        strip.closed = strip.closed && strip.count > 2;
        if (strip.count < 2 || !std::isfinite(distance) || distance <= 0.0f) {
            target.ribbonPoints.resize(strip.first);
            return;
        }
        for (u32 index = strip.first; index < target.ribbonPoints.size(); ++index) {
            target.ribbonPoints[index].progress /= distance;
        }
        target.ribbons.push_back(strip);
    }
}

line_system::line_system() {}
line_system::~line_system() {}

void line_system::connect(ecs::world &world, std::vector<ecs::observer_id> &observers) {
    const auto id = world.registry().id_of<renderer::line_component>();
    if (world.instance_count(id) != 0) {
        world.view<const renderer::line_component>().for_each(
          [this](ecs::entity, const renderer::line_component &) { ++mEnabled; }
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
          mOverrides.erase(owner);
      }
    ));
}

void line_system::reset() {
    mEnabled = 0;
    mOverrides.clear();
}

core::result<void> line_system::set_points(
  const ecs::world &world,
  ecs::entity owner,
  std::span<const math::vec3> points
) {
    if (!world.is_alive(owner)) {
        return core::make_error(ecs::ecs_error::ENTITY_NOT_ALIVE, "line object no longer exists");
    }
    if (world.get_enabled<renderer::line_component>(owner) == nullptr) {
        return core::make_error(ecs::ecs_error::COMPONENT_NOT_PRESENT, "object has no enabled Line");
    }
    if (points.size() > renderer::MAX_LINE_POINTS) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT, "Line received {} points, maximum {}", points.size(),
          renderer::MAX_LINE_POINTS
        );
    }
    for (const auto &point : points) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            return core::make_error(core::error_code::INVALID_ARGUMENT, "Line points must be finite");
        }
    }
    if (points.empty()) {
        mOverrides.erase(owner);
    } else {
        mOverrides[owner].assign(points.begin(), points.end());
    }
    return core::result<void>::success();
}

void line_system::extract(
  ecs::system_context &context,
  renderer::renderer &instance,
  renderer::render_scene &target,
  bool attached
) const {
    if (attached && mEnabled == 0) {
        return;
    }
    context.view<const renderer::line_component, const scene::render_world_transform>()
      .without<scene::disabled>()
      .without<scene::inactive>()
      .for_each([&](
        ecs::entity owner,
        const renderer::line_component &line,
        const scene::render_world_transform &transform
      ) {
          auto strip = ribbon_style(line, instance);
          strip.closed = line.closed;
          const auto found = attached ? mOverrides.find(owner) : mOverrides.end();
          const std::span<const math::vec3> saved(line.points);
          const auto points = found == mOverrides.end() ?
            saved.first(std::min(line.pointCount, renderer::SAVED_LINE_POINTS)) :
            std::span<const math::vec3>(found->second);
          extract_line(target, strip, transform.matrix, points);
      });
}
