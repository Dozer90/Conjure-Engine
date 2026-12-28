#include "editor/core/scene_view_items.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/selection_set.h"

#include "conjure/core/string_id.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/particles.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>

namespace conjure::editor {

    namespace {
        // Scene propagation composes from the root down. Keep only the current path, even for a wide tree.
        struct branch {
            math::mat4 pose = math::mat4(1.0f);
            std::span<const ecs::entity> remaining = {};
        };

        /// <summary>
        /// The Far the camera needs to show 'point', at most 0 for a point behind it. The far limit of a perspective
        /// view is a distance, so a point off to the side needs more than its depth (02_renderer.md R22).
        /// </summary>
        [[nodiscard]] f64 far_for(const math::vec3 &point, const editor_camera &camera, const math::vec3 &forward) {
            const glm::dvec3 offset = glm::dvec3(point) - glm::dvec3(camera.position());
            const f64 depth = glm::dot(offset, glm::dvec3(forward));
            const f64 reach = depth > 0.0 && !camera.is_orthographic() ? glm::length(offset) : depth;
            return std::isfinite(reach) ? reach : 0.0;
        }

        // The farthest point of the upright box around 'box' as 'pose' places it, without its eight corners.
        [[nodiscard]] math::vec3 farthest_of(const math::aabb &box, const math::mat4 &pose, const math::vec3 &toward) {
            const math::vec3 half = box.extents();
            const math::vec3 reach = glm::abs(math::vec3(pose[0])) * half.x + glm::abs(math::vec3(pose[1])) * half.y +
              glm::abs(math::vec3(pose[2])) * half.z;
            return math::vec3(pose * math::vec4(box.center(), 1.0f)) + reach * toward;
        }

        struct icon_source {
            ecs::component_id id = {};
            bool enabled = false;
        };

        // Choose once for both the mark and its shape. Keep the first present source if all are off.
        [[nodiscard]] icon_source choose_icon_source(
          const ecs::world &world,
          ecs::entity entity,
          const ecs::component_mask &mask,
          const pick_components &ids,
          ecs::component_id sound
        ) {
            icon_source first = {};
            for (const auto id : std::array{ids.light, ids.camera, sound, ids.emitter}) {
                if (!id.is_valid() || !mask.test(id)) {
                    continue;
                }
                if (world.is_component_enabled(entity, id)) {
                    return {id, true};
                }
                if (!first.id.is_valid()) {
                    first.id = id;
                }
            }
            return first;
        }

        [[nodiscard]] scene_icon icon_of(
          const ecs::world &world, ecs::entity entity, ecs::component_id source, const pick_components &ids
        ) {
            scene_icon icon = {};
            if (!source.is_valid()) {
                return icon;
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (source == ids.light) {
                const auto *lamp = static_cast<const renderer::light_component *>(world.get_raw(entity, ids.light));
                if (lamp != nullptr) {
                    switch (lamp->lightData.type) {
                        case renderer::light_type::DIRECTIONAL:
                            icon.name = "entity.light.directional";
                            break;
                        case renderer::light_type::POINT:
                            icon.name = "entity.light.point";
                            break;
                        case renderer::light_type::SPOT:
                            icon.name = "entity.light.spot";
                            break;
                    }
                    icon.tint = lamp->lightData.colour;
                }
                return icon;
            }
            if (source == ids.emitter) {
                icon.name = "entity.particles";
                return icon;
            }
            if (source == ids.camera) {
                icon.name = "entity.camera";
                return icon;
            }
#else
            (void) world;
            (void) entity;
            (void) ids;
#endif
            icon.name = "tile.sound";
            return icon;
        }
    }

    void scene_view_items::collect(editor_context &context, bool overlays, bool precise, bool includeIcons) {
        mTargets.clear();
        mBounds.clear();
        mIcons.clear();
        mShapes.clear();
        mTarget.reset();
        mMarks.clear();
        mWalk = {};
        auto &camera = context.camera();
        const bool fit = context.current_view_mode() != editor_context::view_mode::TWO_D;
        const bool bounds = overlays && context.debug_draw().bounds;
        const bool icons = includeIcons && context.debug_draw().icons;
        if (!context.has_scene() || (!fit && !bounds && !icons && !precise)) {
            camera.fit_far(0.0);
            return;
        }

        const auto &scene = context.scene();
        const auto &world = scene.world();
        const pick_components ids = overlay_pick_components(scene);
        const core::uuid primary = icons && fit && context.debug_draw().gizmos ?
          context.selection().primary() : core::uuid{};
        constexpr core::string_id SOUND("conjure.audio.audio_source");
        const auto sound = icons ? world.registry().find(SOUND) : ecs::component_id{};
        const math::vec3 forward = camera.forward();
        const math::vec3 eye = camera.position();
        const math::vec3 toward =
          glm::mix(math::vec3(-1.0f), math::vec3(1.0f), glm::greaterThanEqual(forward, math::vec3(0.0f)));
        f64 reach = 0.0;
        // Every frame asks this of every object, so an object's component set is looked up once.
        const auto include = [&](ecs::entity entity, const ecs::component_mask &mask, const math::mat4 &pose) {
            const auto has = [&mask](ecs::component_id id) {
                return id.is_valid() && mask.test(id);
            };
            const bool renderable = (has(ids.mesh) && world.is_component_enabled(entity, ids.mesh)) ||
              (has(ids.sprite) && world.is_component_enabled(entity, ids.sprite));
            const bool shown = renderable || has(ids.camera) || has(ids.light) || has(ids.emitter);
            math::aabb local = {};
            if (fit) {
                const auto originReach = far_for(math::vec3(pose[3]), camera, forward);
                reach = std::max(reach, originReach);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                if (has(ids.emitter) && world.is_component_enabled(entity, ids.emitter) && scene.is_active(entity)) {
                    // Don't sacrifice depth precision across the scene to one unusually long-lived effect.
                    constexpr f32 MAX_TRAVEL = 10000.0f;
                    const auto *settings =
                      static_cast<const renderer::particle_emitter_component *>(world.get_raw(entity, ids.emitter));
                    if (settings != nullptr) {
                        const f64 travel = std::min(MAX_TRAVEL, renderer::particle_reach(*settings));
                        // A spray can enter the picture from behind the eye.
                        const f64 start = originReach <= 0.0 && originReach + travel > 0.0 && !camera.is_orthographic()
                          ? glm::distance(glm::dvec3(pose[3]), glm::dvec3(eye)) : originReach;
                        reach = std::max(reach, start + travel);
                    }
                }
#endif
                // The Bounds overlay works the box out itself, so only an object it leaves out is asked here.
                if ((renderable && !bounds) || (!shown && has(scene.ids().localBounds))) {
                    local = drawn_box(world, ids, mask, entity);
                }
                if (local.is_valid()) {
                    reach = std::max(reach, far_for(farthest_of(local, pose, toward), camera, forward));
                }
            }
            const auto box = shown && (bounds || (fit && !local.is_valid())) ?
              prepared_box(scene, ids, entity, pose) : std::optional<pick_box>{};
            const math::aabb upright = box ? world_box(*box) : math::aabb{};
            if (fit && box) {
                reach = std::max(reach, far_for(upright.center() + upright.extents() * toward, camera, forward));
            }
            if (bounds && box && scene.is_active(entity)) {
                if (mWalk.visited >= MAX_OVERLAY_ENTITIES) {
                    mWalk.complete = false;
                } else {
                    ++mWalk.visited;
                    mBounds.push_back({upright, scene.guid_of(entity).value_or(core::uuid{}), sphere_of(*box)});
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
                    const auto &pose = node.pose;
                    const usize iconCount = mIcons.size();
                    if (icons) {
                        const auto source = choose_icon_source(world, entity, mask, ids, sound);
                        auto icon = icon_of(world, entity, source.id, ids);
                        if (!icon.name.empty()) {
                            const auto guid = scene.guid_of(entity);
                            if (guid) {
                                icon.guid = *guid;
                                icon.position = math::vec3(pose[3]);
                                icon.active = source.enabled && scene.is_active(entity);
                                mIcons.push_back(icon);
                                if (overlays) {
                                    ecs::component_mask selected = {};
                                    selected.set(source.id);
                                    if (auto shape = object_shape_of(world, entity, selected, ids, pose)) {
                                        shape->guid = icon.guid;
                                        shape->active = icon.active;
                                        mShapes.push_back(*shape);
                                        if (icon.guid == primary && (shape->kind == object_shape_kind::SPHERE ||
                                          shape->kind == object_shape_kind::CONE)) {
                                            mTarget = shape_target{*shape, entity, ids.light, shape_axes(*shape, pose)};
                                        }
                                    }
                                }
                            }
                        }
                    }
                    const bool marked = iconCount != mIcons.size();
                    if (precise || marked) {
                        const bool framed = (ids.camera.is_valid() && mask.test(ids.camera)) ||
                          (ids.light.is_valid() && mask.test(ids.light)) ||
                          (ids.emitter.is_valid() && mask.test(ids.emitter));
                        const bool drawn = (ids.mesh.is_valid() && mask.test(ids.mesh) &&
                            world.is_component_enabled(entity, ids.mesh)) ||
                          (ids.sprite.is_valid() && mask.test(ids.sprite) &&
                            world.is_component_enabled(entity, ids.sprite));
                        const bool hasBox = (drawn || framed) && scene.is_active(entity);
                        if (precise && hasBox) {
                            mTargets.push_back({entity, pose});
                        }
                        if (marked) {
                            mIcons.back().hasBox = hasBox;
                        }
                    }
                    if (fit || bounds) {
                        include(entity, mask, pose);
                    }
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
        if ((fit || bounds) && visited < world.entity_count()) {
            for (const auto *group : world.archetypes()) {
                if (group == nullptr || !group->has(scene.ids().localTransform) || group->has(scene.ids().parent)) {
                    continue;
                }
                const bool mesh = ids.mesh.is_valid() && group->is_enabled(ids.mesh);
                const bool sprite = ids.sprite.is_valid() && group->is_enabled(ids.sprite);
                const bool emitter = ids.emitter.is_valid() && group->is_enabled(ids.emitter);
                if (!mesh && !sprite && !emitter) {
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
        // A crowded view draws only the first shapes, so those of the nearest objects come first.
        std::ranges::sort(mShapes, {}, [&eye](const object_shape &shape) {
            const math::vec3 away = shape.position - eye;
            return std::pair(glm::dot(away, away), shape.guid);
        });
        camera.fit_far(reach);
    }

    void scene_view_items::project(
      const math::mat4 &clipFromWorld, bool show, bool twoD, const view_range &range
    ) {
        mMarks.clear();
        if (!show) {
            return;
        }
        const bool clipDepth = !twoD;
        for (usize index = 0; index < mIcons.size(); ++index) {
            const scene_icon &icon = mIcons[index];
            if (!range.reaches(icon.position)) {
                continue;
            }
            const math::vec4 clip = clipFromWorld * math::vec4(icon.position, 1.0f);
            if (!(clip.w > 1.0e-6f && std::isfinite(clip.w) &&
              std::abs(clip.x) <= clip.w && std::abs(clip.y) <= clip.w)) {
                continue;
            }
            const f32 depth = clip.z / clip.w;
            if (!std::isfinite(depth) || (clipDepth && (clip.z < 0.0f || clip.z > clip.w))) {
                continue;
            }
            const math::vec2 uv = math::vec2(clip.x, -clip.y) * (0.5f / clip.w) + math::vec2(0.5f);
            mMarks.push_back({icon.guid, uv, depth, index});
        }
        // Paint back to front in reverse Z. The hit test reads the same order backwards.
        std::sort(mMarks.begin(), mMarks.end(), [](const scene_mark &a, const scene_mark &b) {
            return a.depth == b.depth ? a.guid > b.guid : a.depth < b.depth;
        });
    }

    usize scene_view_items::candidates(usize boxes) const noexcept {
        for (const auto &mark : mMarks) {
            if (!mIcons[mark.index].hasBox) {
                ++boxes;
            }
        }
        return boxes;
    }

    std::optional<core::uuid> scene_view_items::hit(
      const math::vec2 &uv, const math::vec2 &size, f32 diameter
    ) const {
        for (auto it = mMarks.rbegin(); it != mMarks.rend(); ++it) {
            const auto offset = glm::abs((uv - it->uv) * size);
            if (std::max(offset.x, offset.y) <= diameter * 0.5f) {
                return it->guid;
            }
        }
        return std::nullopt;
    }

    overlay_walk scene_view_items::draw_bounds(
      const selection_set &selection, overlay_line_sink &sink, const view_range &range
    ) const {
        overlay_walk walk = mWalk;
        for (const auto &item : mBounds) {
            if (!item.box.is_valid() || !range.reaches(item.sphere) || !sink.sees(item.box)) {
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
        items.collect(context, false, false, false);
    }
}
