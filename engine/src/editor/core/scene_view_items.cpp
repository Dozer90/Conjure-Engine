#include "editor/core/scene_view_items.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/selection_set.h"

#include "conjure/ecs/archetype.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace conjure::editor {

    namespace {
        // Scene propagation composes from the root down. Keep only the current path, even for a wide tree.
        struct branch {
            math::mat4 pose = math::mat4(1.0f);
            std::span<const ecs::entity> remaining = {};
        };

        [[nodiscard]] f64 depth_of(const math::vec3 &point, const math::vec3 &eye, const math::vec3 &forward) {
            const f64 depth = glm::dot(glm::dvec3(point) - glm::dvec3(eye), glm::dvec3(forward));
            return std::isfinite(depth) ? depth : 0.0;
        }
    }

    void scene_view_items::collect(editor_context &context, bool overlays) {
        mBounds.clear();
        mWalk = {};
        auto &camera = context.camera();
        const bool fit = context.current_view_mode() != editor_context::view_mode::TWO_D;
        const bool bounds = overlays && context.debug_draw().bounds;
        if (!context.has_scene() || (!fit && !bounds)) {
            camera.fit_far(0.0);
            return;
        }

        const auto &scene = context.scene();
        const auto &world = scene.world();
        const pick_components ids = overlay_pick_components(scene);
        const math::vec3 forward = camera.forward();
        const math::vec3 eye = camera.position();
        const auto positive = glm::greaterThanEqual(forward, math::vec3(0.0f));
        f64 depth = 0.0;
        const auto include = [&](ecs::entity entity, const math::mat4 &pose) {
            const auto box = prepared_bounds(scene, ids, entity, pose);
            if (fit) {
                depth = std::max(depth, depth_of(math::vec3(pose[3]), eye, forward));
                const auto *authored =
                  static_cast<const scene::local_bounds *>(world.get_raw(entity, scene.ids().localBounds));
                if (authored != nullptr && authored->box.is_valid()) {
                    const auto placed = authored->box.transformed(pose);
                    depth = std::max(depth, depth_of(glm::mix(placed.min, placed.max, positive), eye, forward));
                } else if (box && box->is_valid()) {
                    depth = std::max(depth, depth_of(glm::mix(box->min, box->max, positive), eye, forward));
                }
            }
            if (bounds && box && scene.is_active(entity)) {
                if (mWalk.visited >= MAX_OVERLAY_ENTITIES) {
                    mWalk.complete = false;
                } else {
                    ++mWalk.visited;
                    mBounds.push_back({*box, scene.guid_of(entity).value_or(core::uuid{})});
                }
            }
        };
        usize visited = 0;
        std::array<branch, scene::MAX_HIERARCHY_DEPTH> path = {};
        for (const auto &root : scene.roots()) {
            usize level = 0;
            ecs::entity entity = root.entity;
            for (;;) {
                const auto *local =
                  static_cast<const scene::local_transform *>(world.get_raw(entity, scene.ids().localTransform));
                auto &node = path[level];
                // Multiplying TRS components would lose the scaled axes of a rotated child.
                node.pose = local == nullptr ? math::mat4(1.0f) : local->to_transform().to_matrix();
                if (level != 0) {
                    node.pose = path[level - 1].pose * node.pose;
                }
                ++visited;
                if (local != nullptr) {
                    include(entity, node.pose);
                }
                node.remaining = scene.tree().children_of(entity);
                if (!node.remaining.empty() && level + 1 < path.size()) {
                    ++level;
                } else {
                    while (level > 0 && path[level - 1].remaining.empty()) {
                        --level;
                    }
                    if (level == 0) {
                        break;
                    }
                }
                auto &siblings = path[level - 1].remaining;
                entity = siblings.front();
                siblings = siblings.subspan(1);
            }
        }
        // A bulk spawn need not join the hierarchy. Only look for loose drawables when
        // the root walk left entities out, and never count a parentless root twice.
        if (visited < world.entity_count()) {
            for (const auto *group : world.archetypes()) {
                if (group == nullptr || !group->has(scene.ids().localTransform) || group->has(scene.ids().parent)) {
                    continue;
                }
                const bool mesh = ids.mesh.is_valid() && group->has(ids.mesh);
                const bool sprite = ids.sprite.is_valid() && group->has(ids.sprite);
                if (!mesh && !sprite) {
                    continue;
                }
                for (u32 chunk = 0; chunk < group->chunk_count(); ++chunk) {
                    for (const auto entity : group->chunk_entities(chunk)) {
                        if (!scene.root_owner(entity)) {
                            const auto *local = static_cast<const scene::local_transform *>(
                              world.get_raw(entity, scene.ids().localTransform)
                            );
                            include(entity, local->to_transform().to_matrix());
                        }
                    }
                }
            }
        }
        camera.fit_far(depth);
    }

    overlay_walk scene_view_items::draw_bounds(const selection_set &selection, overlay_line_sink &sink) const {
        overlay_walk walk = mWalk;
        for (const auto &item : mBounds) {
            if (!item.box.is_valid() || !sink.sees(item.box)) {
                continue;
            }
            const auto mark = selection.contains(item.guid) ? overlay_mark::SELECTED_BOUNDS : overlay_mark::BOUNDS;
            if (!emit_aabb(item.box, mark, sink)) {
                walk.complete = false;
                break;
            }
            ++walk.shapes;
        }
        return walk;
    }

    void fit_editor_view(editor_context &context) {
        scene_view_items items = {};
        items.collect(context, false);
    }
}
