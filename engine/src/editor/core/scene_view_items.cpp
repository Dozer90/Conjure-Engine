#include "editor/core/scene_view_items.h"

#include "editor/core/prefab_view.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_slot.h"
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
#include <atomic>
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

        // An interpolated body publishes an absolute render pose. Its component can remain attached
        // while interpolation is disabled, when the editor must use the current local transform again.
        [[nodiscard]] const scene::render_world_transform *published_pose(
          const scene::scene &scene, ecs::entity entity
        ) {
            const auto &world = scene.world();
            const auto &ids = scene.ids();
            const auto *state = static_cast<const scene::transform_state *>(world.get_raw(entity, ids.transformState));
            if (state == nullptr || !has_flag(state->flags, scene::transform_state_flags::INTERPOLATED_SUBTREE)) {
                return nullptr;
            }
            return static_cast<const scene::render_world_transform *>(world.get_raw(entity, ids.renderWorldTransform));
        }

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
            for (const auto id : std::array{ids.skylight, ids.light, ids.camera, sound, ids.emitter}) {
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
            if (source == ids.skylight) {
                const auto *sun = static_cast<const renderer::skylight_component *>(world.get_raw(entity, source));
                if (sun != nullptr) {
                    icon.name = "entity.light.skylight";
                    icon.tint = sun->colour;
                }
                return icon;
            }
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

    std::optional<math::mat4> picture_matrix(const scene::scene &scene, ecs::entity entity) {
        const auto &world = scene.world();
        const auto &ids = scene.ids();
        // Only a single branch, even during a drag. Keep the multiplication order of the full
        // placement walk below, including the rounding of translations at large coordinates.
        std::array<const scene::local_transform *, scene::MAX_HIERARCHY_DEPTH> path = {};
        usize count = 0;
        math::mat4 result(1.0f);
        for (u32 level = 0; ; ++level) {
            if (level == scene::MAX_HIERARCHY_DEPTH || entity.is_null()) {
                return std::nullopt;
            }
            const auto *local = static_cast<const scene::local_transform *>(world.get_raw(entity, ids.localTransform));
            if (level == 0 && local == nullptr) {
                return std::nullopt;
            }
            if (world.has_raw(entity, ids.interpolatedTransform)) {
                if (const auto *drawn = published_pose(scene, entity)) {
                    result = drawn->matrix;
                    break;
                }
            }
            const auto parent = scene.tree().parent_of(entity);
            if (parent.is_null()) {
                if (local != nullptr) {
                    result = local->to_transform().to_matrix();
                }
                break;
            }
            if (local != nullptr) {
                path[count++] = local;
            }
            entity = parent;
        }
        while (count != 0) {
            result = result * path[--count]->to_transform().to_matrix();
        }
        return result;
    }

    std::optional<math::aabb> picture_bounds(const scene::scene &scene, ecs::entity entity) {
        const auto *local = static_cast<const scene::local_bounds *>(
          scene.world().get_raw(entity, scene.ids().localBounds)
        );
        if (local != nullptr && local->box.is_valid()) {
            if (const auto matrix = picture_matrix(scene, entity)) {
                return local->box.transformed(*matrix);
            }
        }
        return std::nullopt;
    }

    bool scene_view_items::current(const scene::scene &scene) const {
        const auto &world = scene.world();
        // A removal can empty the last chunk, leaving no newer stamp to see. Population and
        // structure cover deletions, and this count covers a loose drawable losing its pose.
        if (world.version() < mSince || world.instance_count(scene.ids().localTransform) != mTransforms) {
            return false;
        }
        for (const auto *group : world.archetypes()) {
            // The picture can change between fixed steps without any local transform being written.
            const auto &ids = scene.ids();
            if (group->has(ids.interpolatedTransform) && group->has(ids.renderWorldTransform)) {
                for (u32 chunk = 0; chunk < group->chunk_count(); ++chunk) {
                    if (group->chunk_column_version(chunk, ids.renderWorldTransform) >= mSince) {
                        return false;
                    }
                }
            }
            for (const auto id : mColumns) {
                if (!id.is_valid() || !group->has(id)) {
                    continue;
                }
                for (u32 chunk = 0; chunk < group->chunk_count(); ++chunk) {
                    if (group->chunk_column_version(chunk, id) >= mSince) {
                        return false;
                    }
                }
            }
        }
        // The manager owns these stable slots. Never keep a pointer to a mesh payload, which
        // can arrive, be replaced or disappear without any change to the ECS binding.
        for (const auto &mesh : mMeshes) {
            if (mesh.slot->version.load(std::memory_order_acquire) != mesh.version) {
                return false;
            }
        }
        return true;
    }

    void scene_view_items::fit_view(editor_camera &camera, bool rebuilt) {
        const auto forward = camera.forward();
        const auto eye = camera.position();
        if (rebuilt || eye != mEye) {
            // A crowded view draws only the first shapes, so nearest objects come first.
            std::ranges::sort(mShapes, {}, [&eye](const object_shape &shape) {
                const math::vec3 away = shape.position - eye;
                return std::pair(glm::dot(away, away), shape.guid);
            });
        }
        if (rebuilt || eye != mEye || forward != mForward || camera.is_orthographic() != mOrthographic) {
            mEye = eye;
            mForward = forward;
            mOrthographic = camera.is_orthographic();
            mReach = 0.0;
            for (const auto &entry : mOrigins) {
                const auto depth = far_for(entry.point, camera, forward);
                mReach = std::max(mReach, depth);
                if (entry.travel > 0.0f) {
                    // A spray can enter the picture from behind the eye.
                    const f64 travel = static_cast<f64>(entry.travel);
                    const f64 start = depth <= 0.0 && depth + travel > 0.0 && !mOrthographic ?
                      glm::distance(glm::dvec3(entry.point), glm::dvec3(eye)) : depth;
                    mReach = std::max(mReach, start + travel);
                }
            }
            const auto toward =
              glm::mix(math::vec3(-1.0f), math::vec3(1.0f), glm::greaterThanEqual(forward, math::vec3(0.0f)));
            for (const auto &box : mPlaced) {
                mReach = std::max(mReach, far_for(box.centre + box.extent * toward, camera, forward));
            }
        }
        camera.fit_far(mReach);
    }

    void scene_view_items::collect(
      editor_context &context, bool overlays, bool precise, bool includeIcons, bool keepRings, prefab_view *preview
    ) {
        mMarks.clear();
        mVisible = 0;
        mKeepRings = keepRings;
        auto &camera = preview ? preview->camera : context.camera();
        const auto mode = preview ? preview->mode : context.current_view_mode();
        const auto &flags = preview ? preview->flags : context.debug_draw();
        const auto &selection = preview ? preview->selection : context.selection();
        const bool fit = mode != editor_context::view_mode::TWO_D;
        const bool bounds = overlays && flags.bounds;
        const bool icons = includeIcons && (flags.icons || keepRings);
        const core::uuid primary = icons && fit && flags.gizmos ? selection.primary() : core::uuid{};
        const bool needed = (preview || context.has_scene()) && (fit || bounds || icons || precise);
        auto *document = !needed ? nullptr : preview ? &preview->scene : &context.scene();
        const inputs request = {
          .source = document,
          .assets = needed ? context.assets() : nullptr,
          .moment = needed ? context.moment() : scene_moment{},
          .previewToken = preview ? preview->token : 0,
          .structure = needed ? document->structure_version() : 0,
          .population = needed ? document->world().entity_count() : 0,
          .primary = primary,
          .fit = fit,
          .bounds = bounds,
          .icons = icons,
          .shapes = icons && overlays && flags.icons,
          .precise = precise,
        };
        if (needed && request == mInputs && current(*request.source)) {
            fit_view(camera, false);
            return;
        }
        mInputs = request;
        mTargets.clear();
        mBounds.clear();
        mIcons.clear();
        mShapes.clear();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        mVolumes.clear();
#endif
        mTarget.reset();
        mWalk = {};
        mOrigins.clear();
        mPlaced.clear();
        mMeshes.clear();
        if (!needed) {
            camera.fit_far(0.0);
            return;
        }

        const auto &scene = *request.source;
        const auto &world = scene.world();
        const pick_components ids = overlay_pick_components(scene);
        constexpr core::string_id SOUND("conjure.audio.audio_source");
        const auto volume = icons ? world.registry().find(core::string_id("conjure.renderer.post_process_volume")) :
          ecs::component_id{};
        const auto sound = icons ? world.registry().find(SOUND) : ecs::component_id{};
        const auto include = [&](ecs::entity entity, const ecs::component_mask &mask, const math::mat4 &pose) {
            const auto has = [&mask](ecs::component_id id) {
                return id.is_valid() && mask.test(id);
            };
            const bool renderable = (has(ids.mesh) && world.is_component_enabled(entity, ids.mesh)) ||
              (has(ids.sprite) && world.is_component_enabled(entity, ids.sprite));
            const bool shown = renderable || has(ids.camera) || has(ids.light) ||
              has(ids.skylight) || has(ids.emitter);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (has(ids.mesh) && world.is_component_enabled(entity, ids.mesh)) {
                const auto *model =
                  static_cast<const renderer::mesh_renderer_component *>(world.get_raw(entity, ids.mesh));
                const auto *slot = model != nullptr ? model->mesh.slot() : nullptr;
                if (slot != nullptr && (mMeshes.empty() || mMeshes.back().slot != slot)) {
                    mMeshes.push_back({slot, model->mesh.version()});
                }
            }
#endif
            math::aabb local = {};
            if (fit) {
                mOrigins.push_back({math::vec3(pose[3])});
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                if (has(ids.emitter) && world.is_component_enabled(entity, ids.emitter) && scene.is_active(entity)) {
                    // Don't sacrifice depth precision across the scene to one unusually long-lived effect.
                    constexpr f32 MAX_TRAVEL = 10000.0f;
                    const auto *settings =
                      static_cast<const renderer::particle_emitter_component *>(world.get_raw(entity, ids.emitter));
                    if (settings != nullptr) {
                        mOrigins.back().travel = std::min(MAX_TRAVEL, renderer::particle_reach(*settings));
                    }
                }
#endif
                // The Bounds overlay works the box out itself, so only an object it leaves out is asked here.
                if ((renderable && !bounds) || (!shown && has(scene.ids().localBounds))) {
                    local = drawn_box(world, ids, mask, entity);
                }
                if (local.is_valid()) {
                    // Keep the axes' full scale and shear. Do not round-trip the centre and extent
                    // through min/max before fitting a camera at a large coordinate.
                    const math::vec3 half = local.extents();
                    const auto extent = glm::abs(math::vec3(pose[0])) * half.x +
                      glm::abs(math::vec3(pose[1])) * half.y + glm::abs(math::vec3(pose[2])) * half.z;
                    mPlaced.push_back({math::vec3(pose * math::vec4(local.center(), 1.0f)), extent});
                }
            }
            const auto box = shown && (bounds || (fit && !local.is_valid())) ?
              prepared_box(scene, ids, entity, pose) : std::optional<pick_box>{};
            const math::aabb upright = box ? world_box(*box) : math::aabb{};
            if (fit && box) {
                mPlaced.push_back({upright.center(), upright.extents()});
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
                const auto *drawnPose = mask.test(scene.ids().interpolatedTransform) ?
                  published_pose(scene, entity) : nullptr;
                if (drawnPose != nullptr) {
                    node.pose = drawnPose->matrix;
                } else {
                    node.pose = local == nullptr ? math::mat4(1.0f) : local->to_transform().to_matrix();
                    if (level != 0) {
                        node.pose = path[level - 1].pose * node.pose;
                    }
                }
                ++visited;
                if (local != nullptr) {
                    const auto &pose = node.pose;
                    const usize iconCount = mIcons.size();
                    if (icons) {
                        const auto source = choose_icon_source(world, entity, mask, ids, sound);
                        auto icon = icon_of(world, entity, source.id, ids);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                        if (volume.is_valid() && mask.test(volume)) {
                            const auto guid = scene.guid_of(entity);
                            const auto *data = static_cast<const renderer::post_process_volume_component *>(
                              world.get_raw(entity, volume)
                            );
                            if (data != nullptr && guid && icon.name.empty()) {
                                icon.name = "view.bounds";
                            }
                            // With Icons off only the ring of a selected volume is left, as for lights.
                            if (request.shapes && data != nullptr && guid) {
                                const auto transform = math::transform::from_matrix(pose);
                                const bool active =
                                  world.is_component_enabled(entity, volume) && scene.is_active(entity);
                                mVolumes.push_back({
                                  renderer::make_post_process_shape(*data, transform), *guid, entity, volume,
                                  transform.scale, data->size, data->offset, data->radius,
                                  data->shape == renderer::volume_shape::SPHERE, active
                                });
                            }
                        }
#endif
                        if (!icon.name.empty()) {
                            const auto guid = scene.guid_of(entity);
                            if (guid) {
                                icon.guid = *guid;
                                icon.position = math::vec3(pose[3]);
                                const bool enabled = source.id.is_valid() ? source.enabled :
                                  world.is_component_enabled(entity, volume);
                                icon.active = enabled && scene.is_active(entity);
                                mIcons.push_back(icon);
                                if (request.shapes && source.id.is_valid()) {
                                    ecs::component_mask selected = {};
                                    selected.set(source.id);
                                    if (auto shape = object_shape_of(world, entity, selected, ids, pose)) {
                                        shape->guid = icon.guid;
                                        shape->active = icon.active;
                                        mShapes.push_back(*shape);
                                        if (icon.guid == primary && (source.id == ids.skylight ||
                                          shape->kind == object_shape_kind::SPHERE ||
                                          shape->kind == object_shape_kind::CONE)) {
                                            mTarget = shape_target{*shape, entity, source.id, shape_axes(*shape, pose)};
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
                          (ids.skylight.is_valid() && mask.test(ids.skylight)) ||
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
        // Alternating instances of the same meshes still cost one version read per asset
        // in a still view. The common run of identical instances was folded on insertion.
        if (mMeshes.size() > 1) {
            std::ranges::sort(mMeshes, {}, &publication::slot);
            const auto duplicates = std::ranges::unique(mMeshes, {}, &publication::slot);
            mMeshes.erase(duplicates.begin(), duplicates.end());
        }
        const auto &types = scene.ids();
        mTransforms = world.instance_count(types.localTransform);
        mColumns = {
          types.localTransform, types.localBounds, types.parent, types.children,
          mIcons.empty() && mBounds.empty() ? ecs::component_id{} : types.guid,
          ids.mesh, ids.sprite, ids.camera, ids.light, ids.skylight, ids.emitter, volume,
        };
        // Mutable component access stamps the current version, even between two panel draws
        // in one frame. Open the next interval only after a full placement, never on a hit.
        mSince = document->world().bump_version();
        fit_view(camera, true);
    }

    scene_icon_scale icon_scale_for(editor_context &context, f32 height, f32 scale, const prefab_view *preview) {
        const auto &settings = preview ? preview->options : context.user_settings();
        const f32 factor = static_cast<f32>(settings.sceneIconSize) / 100.0f;
        if (settings.sameSizeIcons) {
            return {24.0f * scale * factor, false};
        }
        // Half a metre, projected onto half the image height per clip unit. Only perspective divides by depth.
        const auto &camera = preview ? preview->camera : context.camera();
        const f32 vertical = std::abs(camera.projection_matrix(1.0f)[1][1]);
        return {0.5f * factor * vertical * (height * 0.5f), true, scale};
    }

    void scene_view_items::project(
      const math::mat4 &clipFromWorld, bool show, bool twoD, const view_range &range, scene_icon_scale scale
    ) {
        mMarks.clear();
        mVisible = 0;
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
            f32 diameter = scale.pixels;
            bool visible = show;
            if (scale.world) {
                const f32 projected = diameter / clip.w;
                if (!std::isfinite(projected)) {
                    continue;
                }
                const f32 minimum = 4.0f * scale.interface;
                if (projected < minimum) {
                    if (!mKeepRings) {
                        continue;
                    }
                    diameter = minimum;
                    visible = false;
                } else {
                    // Whole pixels bound the number of tessellations cached during a dolly.
                    diameter = std::round(std::min(projected, 64.0f * scale.interface));
                }
            }
            mMarks.push_back({icon.guid, uv, depth, index, diameter});
            if (visible) {
                // Keep ring-only placements out of the span used for clicks and both kinds of box.
                if (mVisible != mMarks.size() - 1) {
                    std::swap(mMarks[mVisible], mMarks.back());
                }
                ++mVisible;
            }
        }
        // Paint back to front in reverse Z. The hit test reads the same order backwards.
        const auto icons = std::span(mMarks).first(mVisible);
        std::sort(icons.begin(), icons.end(), [](const scene_mark &a, const scene_mark &b) {
            return a.depth == b.depth ? a.guid > b.guid : a.depth < b.depth;
        });
    }

    usize scene_view_items::candidates(usize boxes) const noexcept {
        for (const auto &mark : marks()) {
            if (!mIcons[mark.index].hasBox) {
                ++boxes;
            }
        }
        return boxes;
    }

    std::optional<core::uuid> scene_view_items::hit(
      const math::vec2 &uv, const math::vec2 &size, f32 diameter
    ) const {
        const auto visible = marks();
        for (auto it = visible.rbegin(); it != visible.rend(); ++it) {
            const auto offset = glm::abs((uv - it->uv) * size);
            const f32 pixels = it->diameter > 0.0f ? it->diameter : diameter;
            if (std::max(offset.x, offset.y) <= pixels * 0.5f) {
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
