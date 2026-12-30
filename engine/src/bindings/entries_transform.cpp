#include "bindings/entry_support.h"

#include "conjure/core/math/transform.h"
#include "conjure/engine/engine_time.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/transform_system.h"

#include <array>
#include <cstring>
#include <optional>

// transform_* (docs/design/15_bindings.md 2.3, 3.2, 3.3): local and world transforms of scene entities and
// the reparenting entries (structural, routed through deferred_commands() while a query scope is open).

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

    constexpr std::string_view LOCAL_TRANSFORM = "local_transform";

    struct draw_path {
        std::array<const scene::local_transform *, scene::MAX_HIERARCHY_DEPTH> locals = {};
        usize count = 0;
        std::optional<math::transform> driven = {};
    };

    [[nodiscard]] const engine::engine_time *blend_time(const binding_context &context) noexcept {
        const engine::engine_time *time = context.time;
        if (time != nullptr && !time->inFixedStep && context.scenes != nullptr &&
          context.scenes->transforms().interpolation_enabled(time->fixedStepIndex)) {
            return time;
        }
        return nullptr;
    }

    // UPDATE runs before TRANSFORM. Stop at the nearest driven pose, already in world space.
    [[nodiscard]] bool collect_draw_path(
      const scene::scene &target,
      ecs::entity entity,
      const engine::engine_time *blend,
      draw_path &path
    ) noexcept {
        const ecs::world &world = target.world();
        ecs::entity current = entity;
        for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH && !current.is_null(); ++depth) {
            const auto *local = world.get<scene::local_transform>(current);
            if (local != nullptr) {
                if (blend != nullptr) {
                    const auto *poses = world.get<scene::interpolated_transform>(current);
                    if (poses != nullptr) {
                        path.driven = math::transform::lerp(poses->previous, poses->current, blend->interpolationAlpha);
                        return true;
                    }
                }
                path.locals[path.count++] = local;
            } else if (current == entity) {
                return false;
            }
            // A transformless ancestor contributes the identity.
            current = target.tree().parent_of(current);
        }
        return path.count > 0;
    }

    [[nodiscard]] std::optional<math::transform> drawn_pose(
      const scene::scene &target,
      ecs::entity entity,
      const engine::engine_time &blend
    ) {
        draw_path path = {};
        if (!collect_draw_path(target, entity, &blend, path)) {
            return std::nullopt;
        }
        if (!path.driven) {
            // Same bottom-up composition as World, without walking the hierarchy a second time.
            math::transform result = path.locals[0]->to_transform();
            for (usize index = 1; index < path.count; ++index) {
                result = path.locals[index]->to_transform() * result;
            }
            return result;
        }

        if (path.count == 0) {
            return path.driven;
        }
        // A matrix loses the rotation of a collapsed axis and the axis of a reflection. Compose rotation
        // and signed scale as World does, and take only the drawn position from the matrix.
        math::transform composed = *path.driven;
        math::mat4 matrix = composed.to_matrix();
        while (path.count > 0) {
            const math::transform local = path.locals[--path.count]->to_transform();
            composed = composed * local;
            matrix = matrix * local.to_matrix();
        }
        composed.position = math::vec3(matrix[3]);
        return composed;
    }

    [[nodiscard]] int32_t write_world(native_function_id id, uint64_t packed, conjure_transform *out) noexcept {
        if (out == nullptr) {
            return fail_entry(id, bindings_error::INVALID_ARGUMENT, "out");
        }
        int32_t status = 0;
        const ecs::entity entity = resolve_alive(id, packed, status);
        if (entity.is_null()) {
            return status;
        }
        const binding_context &context = active_context();
        if (context.scenes == nullptr) {
            return unavailable(id, "scene");
        }
        const scene::scene &target = context.scenes->active();
        const auto *blend = id == native_function_id::transform_get_interpolated ? blend_time(context) : nullptr;
        const std::optional<math::transform> world =
          blend != nullptr ? drawn_pose(target, entity, *blend) : target.world_transform_of(entity);
        if (!world.has_value()) {
            return fail_entry(id, bindings_error::COMPONENT_MISSING, LOCAL_TRANSFORM);
        }
        *out = marshal::from_transform(*world);
        return 0;
    }

    [[nodiscard]] int32_t reparent(
      native_function_id id,
      uint64_t packed,
      uint64_t parentPacked,
      bool keepWorld,
      int32_t index
    ) noexcept {
        int32_t status = 0;
        const ecs::entity entity = resolve_alive(id, packed, status);
        if (entity.is_null()) {
            return status;
        }
        ecs::entity parent = ecs::NULL_ENTITY;
        if (!resolve_parent(id, parentPacked, parent, status)) {
            return status;
        }
        const u32 position = index < 0 ? scene::APPEND_CHILD : static_cast<u32>(index);
        scene::scene &target = *active_scene();
        marshal::structural_guard guard = structural();
        if (guard.deferred()) {
            if (!guard.can_defer()) {
                return fail_entry(id, bindings_error::STRUCTURE_LOCKED, "no deferred command buffer");
            }
            // Self-parenting is wrong whatever the tree looks like at the flush, so it is refused now. Cycle and
            // depth checks are not: earlier fixups of the same scope may still change the tree they depend on.
            if (parent == entity) {
                return fail_entry(id, bindings_error::INVALID_ARGUMENT, "an entity cannot be its own parent");
            }
            // Reparenting is a scene operation (children cache, depth tags, roots): it runs through the real
            // API once the scope's flush unlocked the world, in call order with the other fixups (3.3).
            scene_fixup fixup = {};
            fixup.operation = scene_fixup::kind::ATTACH;
            fixup.entity = entity;
            fixup.parent = parent;
            fixup.index = position;
            fixup.keepWorld = keepWorld;
            queue_fixup(fixup);
            return 0;
        }
        const scene::reparent_mode mode =
          keepWorld ? scene::reparent_mode::KEEP_WORLD : scene::reparent_mode::KEEP_LOCAL;
        const core::result<void> moved = target.set_parent(entity, parent, mode, position);
        if (!moved.has_value()) {
            return fail_entry(id, moved.get_error());
        }
        return 0;
    }
}

bool conjure::bindings::detail::drawn_world_matrix(
  const scene::scene &target,
  ecs::entity entity,
  math::mat4 &out
) noexcept {
    draw_path path = {};
    if (!collect_draw_path(target, entity, blend_time(active_context()), path)) {
        return false;
    }
    // Keep the full matrix, including shear. Match transform_system::process_chunk even without a body.
    out = path.driven ? path.driven->to_matrix() : path.locals[--path.count]->to_transform().to_matrix();
    while (path.count > 0) {
        out = out * path.locals[--path.count]->to_transform().to_matrix();
    }
    return true;
}

int32_t conjure::bindings::entries::transform_get_local(uint64_t entity, conjure_transform *out) {
    constexpr native_function_id ID = native_function_id::transform_get_local;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    int32_t status = 0;
    const scene::local_transform *local =
      component_for_read<scene::local_transform>(ID, entity, LOCAL_TRANSFORM, status);
    if (local == nullptr) {
        return status;
    }
    std::memcpy(out, local, sizeof(conjure_transform));
    return 0;
}

int32_t conjure::bindings::entries::transform_set_local(uint64_t entity, const conjure_transform *value) {
    constexpr native_function_id ID = native_function_id::transform_set_local;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    int32_t status = 0;
    conjure_transform scratch = {};
    if (!pose_ready(*value)) {
        // A refused write must not stamp the column. Read first only on the exceptional path.
        const auto *live = component_for_read<scene::local_transform>(ID, entity, LOCAL_TRANSFORM, status);
        if (live == nullptr) {
            return status;
        }
        value = check_slow_pose(ID, *value, scratch, status, -1, live);
        if (value == nullptr) {
            return status;
        }
    }
    scene::local_transform *local = component_for_write<scene::local_transform>(ID, entity, LOCAL_TRANSFORM, status);
    if (local == nullptr) {
        return status;
    }
    // Non-structural: the column is stamped by the write and the value lands even inside a query scope.
    // Through void *: see bindings::to_transform (GCC's class-memaccess check).
    std::memcpy(static_cast<void *>(local), value, sizeof(conjure_transform));
    return 0;
}

int32_t conjure::bindings::entries::transform_get_world_matrix(uint64_t entity, conjure_mat4 *out) {
    constexpr native_function_id ID = native_function_id::transform_get_world_matrix;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "out");
    }
    conjure_transform world = {};
    const int32_t status = write_world(ID, entity, &world);
    if (status < 0) {
        return status;
    }
    *out = marshal::from_mat4(marshal::to_transform(world).to_matrix());
    return 0;
}

int32_t conjure::bindings::entries::transform_get_world(uint64_t entity, conjure_transform *out) {
    constexpr native_function_id ID = native_function_id::transform_get_world;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return write_world(ID, entity, out);
}

int32_t conjure::bindings::entries::transform_set_world(uint64_t entity, const conjure_transform *value) {
    constexpr native_function_id ID = native_function_id::transform_set_world;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (value == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "value");
    }
    int32_t status = 0;
    const ecs::entity target = resolve_alive(ID, entity, status);
    if (target.is_null()) {
        return status;
    }
    // Let the scene report a missing transform before diagnosing the supplied pose.
    conjure_transform scratch = {};
    if (active_world()->has<scene::local_transform>(target)) {
        value = storable_pose(ID, *value, scratch, status);
        if (value == nullptr) {
            return status;
        }
    }
    const auto written = active_scene()->set_world_transform(target, marshal::to_transform(*value));
    if (!written.has_value()) {
        return fail_entry(ID, written.get_error());
    }
    return 0;
}

int32_t conjure::bindings::entries::transform_set_parent_ex(
  uint64_t entity,
  uint64_t parent,
  int32_t keepWorld,
  int32_t index
) {
    constexpr native_function_id ID = native_function_id::transform_set_parent_ex;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return reparent(ID, entity, parent, keepWorld != 0, index);
}

int32_t conjure::bindings::entries::transform_get_interpolated(uint64_t entity, conjure_transform *out) {
    constexpr native_function_id ID = native_function_id::transform_get_interpolated;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    return write_world(ID, entity, out);
}
