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

        // The farthest point of the upright box around 'box' as 'pose' places it, without its eight corners.
        [[nodiscard]] math::vec3 farthest_of(const math::aabb &box, const math::mat4 &pose, const math::vec3 &toward) {
            const math::vec3 half = box.extents();
            const math::vec3 reach = glm::abs(math::vec3(pose[0])) * half.x + glm::abs(math::vec3(pose[1])) * half.y +
              glm::abs(math::vec3(pose[2])) * half.z;
            return math::vec3(pose * math::vec4(box.center(), 1.0f)) + reach * toward;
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
        const math::vec3 toward =
          glm::mix(math::vec3(-1.0f), math::vec3(1.0f), glm::greaterThanEqual(forward, math::vec3(0.0f)));
        f64 depth = 0.0;
        // Every frame asks this of every object, so an object's component set is looked up once.
        const auto include = [&](ecs::entity entity, const ecs::component_mask &mask, const math::mat4 &pose) {
            const auto has = [&mask](ecs::component_id id) {
                return id.is_valid() && mask.test(id);
            };
            const bool renderable = has(ids.mesh) || has(ids.sprite);
            const bool shown = renderable || has(ids.camera) || has(ids.light);
            math::aabb local = {};
            if (fit) {
                depth = std::max(depth, depth_of(math::vec3(pose[3]), eye, forward));
                // The Bounds overlay works the box out itself, so only an object it leaves out is asked here.
                if ((renderable && !bounds) || (!shown && has(scene.ids().localBounds))) {
                    local = drawn_box(world, ids, mask, entity);
                }
                if (local.is_valid()) {
                    depth = std::max(depth, depth_of(farthest_of(local, pose, toward), eye, forward));
                }
            }
            const auto box = shown && (bounds || (fit && !local.is_valid())) ?
              prepared_bounds(scene, ids, entity, pose) : std::optional<math::aabb>{};
            if (fit && box) {
                depth = std::max(depth, depth_of(box->center() + box->extents() * toward, eye, forward));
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
                const ecs::component_mask mask = world.mask_of(entity);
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
                    include(entity, mask, node.pose);
                }
                node.remaining = mask.test(scene.ids().children) ? scene.tree().children_of(entity) :
                                                                   std::span<const ecs::entity>{};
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
                            include(entity, group->mask(), local->to_transform().to_matrix());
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
