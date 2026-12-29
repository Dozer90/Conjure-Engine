#include "editor/core/box_select.h"

#include "editor/core/box_precision.h"
#include "editor/core/scene_view_items.h"

#include "conjure/editor/selection_set.h"

#include "conjure/ecs/world.h"
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/jobs/parallel_for.h"
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/archetype.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/sprite_batch.h"
#endif

#include "conjure/scene/scene.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <iterator>
#include <limits>
#include <utility>

namespace conjure::editor {

    namespace {

        // Below this a clip-space w has no place in the view: at or behind a perspective camera's eye.
        constexpr f32 BOX_MIN_W = 1.0e-5f;

        // The corners of a box that differ in one axis: its twelve edges, by the bits of box_corners.
        constexpr std::array<std::array<u8, 2>, 12> BOX_EDGES = {{
          {0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7},
        }};

        [[nodiscard]] std::array<math::vec3, 8> box_corners(const pick_box &box) noexcept {
            std::array<math::vec3, 8> corners = {};
            for (u32 corner = 0; corner < 8; ++corner) {
                const math::vec3 point(
                  (corner & 1u) != 0 ? box.local.max.x : box.local.min.x,
                  (corner & 2u) != 0 ? box.local.max.y : box.local.min.y,
                  (corner & 4u) != 0 ? box.local.max.z : box.local.min.z
                );
                corners[corner] = math::vec3(box.worldFromLocal * math::vec4(point, 1.0f));
            }
            return corners;
        }

        /// <summary>
        /// How far a clip-space point lies inside each plane that cuts the view in depth: the eye, the far plane and
        /// the near one (reverse-Z: z from 0 at the far plane to w at the near one). Below 0 is outside. The picture
        /// of a perspective view has no far plane, so there z is above 0 everywhere.
        /// </summary>
        [[nodiscard]] std::array<f32, 3> box_depths(const math::vec4 &clip) noexcept {
            return {clip.w - BOX_MIN_W, clip.z, clip.w - clip.z};
        }

        /// <summary>
        /// Where a clip-space point in front of the eye is seen, in the view's coordinates.
        /// </summary>
        [[nodiscard]] math::vec2 box_seen_at(const math::vec4 &clip) noexcept {
            return math::vec2(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
        }

        [[nodiscard]] bool box_finite(const math::vec2 &point) noexcept {
            return std::isfinite(point.x) && std::isfinite(point.y);
        }

        /// <summary>
        /// Whether depth decides about the entity: not for a mark in a view whose clip-space w is the same everywhere,
        /// which is an orthographic one.
        /// </summary>
        [[nodiscard]] bool box_minds_depth(const box_candidate &candidate, const math::mat4 &clipFromWorld) noexcept {
            return candidate.drawn || scene_mark_uses_depth(clipFromWorld);
        }

        /// <summary>
        /// Where a world point is seen; nullopt for one the view's depth leaves out, where that counts.
        /// </summary>
        [[nodiscard]] std::optional<math::vec2> box_project(
          const math::mat4 &clipFromWorld,
          const math::vec3 &point,
          bool mindsDepth
        ) noexcept {
            const math::vec4 clip = clipFromWorld * math::vec4(point, 1.0f);
            if (mindsDepth) {
                for (const f32 depth : box_depths(clip)) {
                    if (!(depth >= 0.0f)) {
                        return std::nullopt;
                    }
                }
            }
            const math::vec2 seen = box_seen_at(clip);
            return box_finite(seen) ? std::optional(seen) : std::nullopt;
        }

        [[nodiscard]] f32 box_cross(
          const math::vec2 &origin,
          const math::vec2 &left,
          const math::vec2 &right
        ) noexcept {
            const math::vec2 first = left - origin;
            const math::vec2 second = right - origin;
            return first.x * second.y - first.y * second.x;
        }

        /// <summary>
        /// The outline of an entity's bounds as seen: the convex hull of what the view's depth leaves of their edges.
        /// </summary>
        struct box_outline {
            std::array<math::vec2, 25> points = {};     // two ends of each edge, and the first again while it is made
            usize count = 0;
        };

        [[nodiscard]] box_outline box_outline_of(
          const std::array<math::vec3, 8> &corners,
          const math::mat4 &clipFromWorld,
          bool mindsDepth
        ) noexcept {
            std::array<math::vec4, 8> clip = {};
            for (usize corner = 0; corner < corners.size(); ++corner) {
                clip[corner] = clipFromWorld * math::vec4(corners[corner], 1.0f);
            }
            std::array<math::vec2, 24> seen = {};
            usize count = 0;
            for (const std::array<u8, 2> &edge : BOX_EDGES) {
                const math::vec4 &start = clip[edge[0]];
                const math::vec4 &end = clip[edge[1]];
                const std::array<f32, 3> startDepths = box_depths(start);
                const std::array<f32, 3> endDepths = box_depths(end);
                f32 enter = 0.0f;
                f32 leave = 1.0f;
                bool shown = true;
                for (usize plane = 0; mindsDepth && plane < startDepths.size() && shown; ++plane) {
                    const f32 from = startDepths[plane];
                    const f32 to = endDepths[plane];
                    if (!(from >= 0.0f) && !(to >= 0.0f)) {
                        shown = false;
                    } else if (from < 0.0f) {
                        enter = std::max(enter, from / (from - to));
                    } else if (to < 0.0f) {
                        leave = std::min(leave, from / (from - to));
                    }
                }
                if (!shown || enter > leave) {
                    continue;
                }
                for (const f32 at : {enter, leave}) {
                    const math::vec2 point = box_seen_at(glm::mix(start, end, at));
                    if (box_finite(point)) {
                        seen[count] = point;
                        ++count;
                    }
                }
            }

            // Andrew's monotone chain, counter-clockwise by box_cross.
            box_outline outline = {};
            const auto before = [](const math::vec2 &left, const math::vec2 &right) {
                return left.x != right.x ? left.x < right.x : left.y < right.y;
            };
            const auto last = seen.begin() + static_cast<std::ptrdiff_t>(count);
            std::sort(seen.begin(), last, before);
            count = static_cast<usize>(std::unique(seen.begin(), last) - seen.begin());
            if (count < 3) {
                std::copy_n(seen.begin(), count, outline.points.begin());
                outline.count = count;
                return outline;
            }
            const auto extend = [&outline](const math::vec2 &point, usize least) {
                while (outline.count >= least &&
                       box_cross(outline.points[outline.count - 2], outline.points[outline.count - 1], point) <= 0.0f) {
                    --outline.count;
                }
                outline.points[outline.count] = point;
                ++outline.count;
            };
            for (usize index = 0; index < count; ++index) {
                extend(seen[index], 2);
            }
            const usize lower = outline.count + 1;
            for (usize index = count - 1; index > 0; --index) {
                extend(seen[index - 1], lower);
            }
            --outline.count;            // the first point came round again
            return outline;
        }

        [[nodiscard]] bool box_holds(const math::vec2 &low, const math::vec2 &high, const math::vec2 &point) noexcept {
            return point.x >= low.x && point.x <= high.x && point.y >= low.y && point.y <= high.y;
        }

        /// <summary>
        /// Distinguish a box strictly inside the outline from one meeting its edges.
        /// </summary>
        [[nodiscard]] box_relation outline_relation(
          const box_outline &outline,
          const math::vec2 &low,
          const math::vec2 &high
        ) noexcept {
            if (outline.count == 0) {
                return box_relation::OUTSIDE;
            }
            const std::span<const math::vec2> points(outline.points.data(), outline.count);
            math::vec2 least = points[0];
            math::vec2 most = points[0];
            for (const math::vec2 &point : points) {
                least = glm::min(least, point);
                most = glm::max(most, point);
            }
            if (least.x > high.x || most.x < low.x || least.y > high.y || most.y < low.y) {
                return box_relation::OUTSIDE;
            }
            const std::array<math::vec2, 4> corners = {low, math::vec2(high.x, low.y), high, math::vec2(low.x, high.y)};
            bool within = points.size() > 2;
            for (usize index = 0; index < points.size(); ++index) {
                const math::vec2 &start = points[index];
                const math::vec2 &end = points[(index + 1) % points.size()];
                usize inside = 0;
                usize outside = 0;
                for (const math::vec2 &corner : corners) {
                    const f32 side = box_cross(start, end, corner);
                    inside += side > 0.0f ? 1u : 0u;
                    outside += side < 0.0f ? 1u : 0u;
                }
                if (outside == corners.size()) {
                    // An edge of the outline has the whole box on its far side. Bounds seen end on are a line, which
                    // comes round twice, once from each end, so either side of it is a far one.
                    return box_relation::OUTSIDE;
                }
                within = within && inside == corners.size();
            }
            return within ? box_relation::SURROUNDS : box_relation::BOUNDARY;
        }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        [[nodiscard]] math::vec4 sprite_pose_uv(
          const renderer::sprite_component &picture, const renderer::sprite_animation_component &animation,
          const renderer::sprite_playbacks *playbacks, ecs::entity entity
        ) noexcept {
            if (playbacks != nullptr) {
                const auto found = playbacks->entries.find(entity.to_u64());
                if (found != playbacks->entries.end()) {
                    return found->second.uv(picture);
                }
            }
            return animation.authored_uv(picture);
        }

        // Match the parent-first matrix walk in scene_view_items. A world TRS would lose a
        // rotated child's shear below an uneven scale. Only pixel pictures need this extra walk.
        [[nodiscard]] std::optional<screen_picture> screen_pose(
          const scene::scene &scene, ecs::entity entity, const renderer::sprite_component &sprite
        ) {
            std::array<ecs::entity, scene::MAX_HIERARCHY_DEPTH> path = {};
            usize depth = 0;
            while (!entity.is_null()) {
                if (depth == path.size()) {
                    return std::nullopt;
                }
                path[depth++] = entity;
                entity = scene.tree().parent_of(entity);
            }
            screen_picture result = {.size = sprite.size};
            while (depth != 0) {
                const auto local = scene.local_transform_of(path[--depth]);
                if (!local) {
                    return std::nullopt;
                }
                result.pose = result.pose * local->to_matrix();
            }
            return result;
        }

        [[nodiscard]] box_relation screen_relation(const screen_picture &picture, const box_precision &query) {
            return classify_box(
              box_precision::sprite_box(picture.size), query.screen_projection() * picture.pose, query.area
            );
        }
#endif

        [[nodiscard]] std::optional<box_candidate> candidate_of(
          const scene::scene &scene, const pick_components &ids, ecs::entity entity
        ) {
            auto parts = ids;
            box_candidate result = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const auto &world = scene.world();
            if (screen_sprite(world, ids, entity)) {
                if (!scene.is_active(entity)) {
                    return std::nullopt;
                }
                const auto *sprite = static_cast<const renderer::sprite_component *>(world.get_raw(entity, ids.sprite));
                result.screen = screen_pose(scene, entity, *sprite);
                parts.sprite = {};
            }
#endif
            const auto box = find_pick_box(scene, parts, entity);
            if (box) {
                result.origin = box->origin;
                result.corners = box_corners(*box);
                result.drawn = box->drawn;
                result.sphere = sphere_of(*box);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            } else if (result.screen) {
                result.world = false;
#endif
            } else {
                return std::nullopt;
            }
            const auto guid = scene.guid_of(entity);
            if (!guid) {
                return std::nullopt;
            }
            result.guid = *guid;
            return result;
        }
    }

    std::vector<box_candidate> gather_box_candidates(const scene::scene &scene) {
        const pick_components ids = pick_component_ids(scene);
        std::vector<ecs::entity> entities = {};
        for (const scene::root_entry &root : scene.roots()) {
            scene.tree().collect_subtree(root.entity, entities);
        }
        std::vector<box_candidate> candidates = {};
        candidates.reserve(entities.size());
        for (const ecs::entity entity : entities) {
            if (const auto candidate = candidate_of(scene, ids, entity)) {
                candidates.push_back(*candidate);
            }
        }
        return candidates;
    }

    screen_hit pick_screen(const scene::scene &scene, const math::vec2 &uv, f32 aspect, u32 height) {
        screen_hit result = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const auto ids = pick_component_ids(scene);
        if (!ids.sprite.is_valid()) {
            return result;
        }
        const box_precision query = {.view = {.aspect = aspect}, .area = {uv, uv}, .viewportHeight = height};
        const auto &world = scene.world();
        u64 front = 0;
        // Extraction visits archetypes and rows in order. The batcher's stable sort paints the last
        // equal key on top. Scene hierarchy order can differ after a component changes.
        for (const auto *group : world.archetypes()) {
            if (!group->is_enabled(ids.sprite)) {
                continue;
            }
            const auto has = [group](ecs::component_id id) { return id.is_valid() && group->has(id); };
            const bool other = (has(ids.mesh) && group->is_enabled(ids.mesh)) ||
              has(ids.light) || has(ids.camera) || has(ids.emitter);
            for (u32 chunk = 0; chunk < group->chunk_count(); ++chunk) {
                for (const auto entity : group->chunk_entities(chunk)) {
                    const auto *sprite =
                      static_cast<const renderer::sprite_component *>(world.get_raw(entity, ids.sprite));
                    if (!sprite || sprite->space != renderer::sprite_space::SCREEN || !scene.is_active(entity)) {
                        continue;
                    }
                    const auto guid = scene.guid_of(entity);
                    const auto picture = screen_pose(scene, entity, *sprite);
                    if (!guid || !picture) {
                        continue;
                    }
                    if (!other) {
                        ++result.screenOnly;
                    }
                    const u64 hash = sprite->texture.id().hash();
                    const u64 key = renderer::sprite_batcher::sort_key({
                      .space = sprite->space, .layer = sprite->layer, .order = sprite->order,
                      .textureKey = static_cast<u32>(hash ^ (hash >> 32)),
                    });
                    if (key >= front && screen_relation(*picture, query) != box_relation::OUTSIDE) {
                        front = key;
                        result.guid = *guid;
                    }
                }
            }
        }
#else
        (void) scene;
        (void) uv;
        (void) aspect;
        (void) height;
#endif
        return result;
    }

    box_view box_view_of(const editor_camera &camera, f32 aspect, u32 height) noexcept {
        return {
          .clipFromWorld = picture_clip_from_world(camera, aspect),
          .aspect = aspect,
          .range = view_range_of(camera),
          .height = height,
        };
    }

    box_relation classify_box(
      const math::aabb &local, const math::mat4 &clipFromLocal, const box_area &area, bool submesh
    ) noexcept {
        const auto low = glm::min(area.from, area.to);
        const auto high = glm::max(area.from, area.to);
        const auto corners = box_corners({.local = local});
        bool enclosed = true;
        bool inFront = true;
        math::vec2 least(1.0f);
        math::vec2 most(0.0f);
        for (const auto &corner : corners) {
            const auto clip = clipFromLocal * math::vec4(corner, 1.0f);
            if (!std::isfinite(clip.x) || !std::isfinite(clip.y) ||
              !std::isfinite(clip.z) || !std::isfinite(clip.w)) {
                return box_relation::OUTSIDE;
            }
            if (!(clip.w >= BOX_MIN_W)) {
                inFront = false;
                enclosed = false;
                break;
            }
            const auto point = box_seen_at(clip);
            least = glm::min(least, point);
            most = glm::max(most, point);
            enclosed = enclosed && clip.z >= 0.0f && clip.z <= clip.w && box_holds(low, high, point);
        }
        if (enclosed) {
            return box_relation::ENCLOSED;
        }
        if (inFront && (least.x > high.x || most.x < low.x || least.y > high.y || most.y < low.y)) {
            return box_relation::OUTSIDE;
        }
        if (submesh) {
            return box_relation::BOUNDARY;  // Conservative rejection only, no submesh background exclusion.
        }
        return outline_relation(box_outline_of(corners, clipFromLocal, true), low, high);
    }

    namespace {
        [[nodiscard]] std::optional<math::vec2> screen_origin_if_taken(
          const box_candidate &candidate, const box_view &view, const box_area &area, box_selection style
        ) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (candidate.screen) {
                const box_precision query = {view, area, view.height};
                const auto origin = box_project(query.screen_projection(), math::vec3(candidate.screen->pose[3]), true);
                if (!origin) {
                    return std::nullopt;
                }
                if (style == box_selection::ORIGIN) {
                    return box_holds(glm::min(area.from, area.to), glm::max(area.from, area.to), *origin) ?
                      origin : std::nullopt;
                }
                const auto relation = screen_relation(*candidate.screen, query);
                if (relation == box_relation::ENCLOSED ||
                  (style == box_selection::INTERSECT && relation == box_relation::BOUNDARY)) {
                    return origin;
                }
            }
#else
            (void) candidate;
            (void) view;
            (void) area;
            (void) style;
#endif
            return std::nullopt;
        }

        [[nodiscard]] bool world_takes(
          const box_candidate &candidate,
          const box_view &view,
          const box_area &area,
          box_selection style
        ) noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (!candidate.world) {
                return false;
            }
#endif
            if (!view.range.reaches(candidate.sphere)) {
                return false;
            }
            const math::vec2 low = glm::min(area.from, area.to);
            const math::vec2 high = glm::max(area.from, area.to);
            const bool mindsDepth = box_minds_depth(candidate, view.clipFromWorld);
            switch (style) {
                case box_selection::INTERSECT:
                    return outline_relation(box_outline_of(candidate.corners, view.clipFromWorld, mindsDepth),
                      low, high) == box_relation::BOUNDARY;
                case box_selection::ORIGIN: {
                    const std::optional<math::vec2> origin =
                      box_project(view.clipFromWorld, candidate.origin, mindsDepth);
                    return origin.has_value() && box_holds(low, high, *origin);
                }
                case box_selection::ENCOMPASS:
                    return std::all_of(candidate.corners.begin(), candidate.corners.end(), [&](const auto &corner) {
                        const std::optional<math::vec2> seen = box_project(view.clipFromWorld, corner, mindsDepth);
                        return seen.has_value() && box_holds(low, high, *seen);
                    });
            }
            return false;
        }
        // Choose the primary among hits only. A screen picture supplies its origin in target pixels,
        // projected to the same view coordinates as a world object or an icon.
        struct box_hits {
            const box_view &view;
            const box_area &area;
            std::vector<core::uuid> taken = {};
            usize nearest = 0;
            f32 nearestDistance = std::numeric_limits<f32>::infinity();

            void add(core::uuid guid, const std::optional<math::vec2> &origin) {
                if (origin.has_value()) {
                    const math::vec2 away = (*origin - area.from) * math::vec2(view.aspect, 1.0f);
                    const f32 distance = glm::dot(away, away);
                    if (distance < nearestDistance) {
                        nearestDistance = distance;
                        nearest = taken.size();
                    }
                }
                taken.push_back(guid);
            }

            void consider(const box_candidate &candidate, box_selection style) {
                if (const auto pixel = screen_origin_if_taken(candidate, view, area, style)) {
                    add(candidate.guid, pixel);
                } else if (world_takes(candidate, view, area, style)) {
                    const bool depth = box_minds_depth(candidate, view.clipFromWorld);
                    add(candidate.guid, box_project(view.clipFromWorld, candidate.origin, depth));
                }
            }

            [[nodiscard]] std::vector<core::uuid> finish(std::span<const scene_mark> marks) {
                if (!marks.empty()) {
                    // At most one mark per object. Keep the geometry's stable order and primary rule.
                    auto geometry = taken;
                    std::sort(geometry.begin(), geometry.end());
                    const auto low = glm::min(area.from, area.to);
                    const auto high = glm::max(area.from, area.to);
                    for (const auto &mark : marks) {
                        if (mark.uv.x < low.x || mark.uv.y < low.y || mark.uv.x > high.x || mark.uv.y > high.y ||
                          std::binary_search(geometry.begin(), geometry.end(), mark.guid)) {
                            continue;
                        }
                        add(mark.guid, mark.uv);
                    }
                }
                if (!taken.empty()) {
                    const auto active = taken.begin() + static_cast<std::ptrdiff_t>(nearest);
                    std::rotate(active, active + 1, taken.end());
                }
                return std::move(taken);
            }
        };
    }

    bool box_takes(
      const box_candidate &candidate,
      const box_view &view,
      const box_area &area,
      box_selection style
    ) noexcept {
        return screen_origin_if_taken(candidate, view, area, style).has_value() ||
          world_takes(candidate, view, area, style);
    }

    std::vector<core::uuid> box_select(
      std::span<const box_candidate> candidates,
      const box_view &view,
      const box_area &area,
      box_selection style,
      std::span<const scene_mark> marks
    ) {
        box_hits hits = {view, area};
        for (const box_candidate &candidate : candidates) {
            hits.consider(candidate, style);
        }
        return hits.finish(marks);
    }

    std::vector<core::uuid> box_precision::select(
      const scene::scene &scene, std::span<const box_target> targets, std::span<const scene_mark> marks
    ) const {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        box_hits hits = {view, area};
        const auto ids = pick_component_ids(scene);
        const auto &world = scene.world();
        // Gather component pointers on the main thread. The scene and the asset slot table stay
        // read-only until all ranges have joined. Each range owns just its result entries.
        struct candidate {
            const renderer::mesh_renderer_component *model = nullptr;
            const renderer::sprite_component *picture = nullptr;
            bool hit = false;
            bool screen = false;
        };
        constexpr usize JOB_TRIANGLES = 32768;
        constexpr usize JOB_SPRITES = 256;
        std::vector<candidate> work(targets.size());
        const auto animation = world.registry().find(core::string_id("conjure.renderer.sprite_animation"));
        // Snapshot the frame at gather time, like renderer extraction. Only the main thread reads
        // playback clocks. A deque keeps the pictures stable while we gather the remaining sprites.
        std::optional<std::deque<renderer::sprite_component>> animated = std::nullopt;
        usize triangles = 0;
        usize sprites = 0;
        for (usize index = 0; index < targets.size(); ++index) {
            auto &item = work[index];
            const auto entity = targets[index].entity;
            if (ids.mesh.is_valid() && world.is_component_enabled(entity, ids.mesh)) {
                item.model = static_cast<const renderer::mesh_renderer_component *>(world.get_raw(entity, ids.mesh));
                if (item.model != nullptr && triangles < JOB_TRIANGLES) {
                    if (const auto *geometry = item.model->mesh.get()) {
                        triangles += geometry->triangle_count();
                    }
                }
            }
            if (ids.sprite.is_valid() && world.is_component_enabled(entity, ids.sprite)) {
                item.picture = static_cast<const renderer::sprite_component *>(world.get_raw(entity, ids.sprite));
                if (item.picture != nullptr && animation.is_valid() && world.is_component_enabled(entity, animation)) {
                    const auto *data = static_cast<const renderer::sprite_animation_component *>(
                      world.get_raw(entity, animation)
                    );
                    if (data != nullptr) {
                        if (!animated) {
                            animated.emplace();
                        }
                        auto &picture = animated->emplace_back(*item.picture);
                        picture.uvRect = sprite_pose_uv(picture, *data, playbacks, entity);
                        item.picture = &picture;
                    }
                }
                ++sprites;
            }
        }
        const auto refine = [&](usize begin, usize end) {
            for (usize index = begin; index < end; ++index) {
                auto &item = work[index];
                const auto &pose = targets[index].pose;
                if (item.model != nullptr && mesh(*item.model, pose)) {
                    item.hit = true;
                } else if (item.picture != nullptr && sprite(*item.picture, pose)) {
                    item.hit = true;
                    item.screen = item.picture->space == renderer::sprite_space::SCREEN;
                }
            }
        };
        if (jobs != nullptr && targets.size() > 1 && (triangles >= JOB_TRIANGLES || sprites >= JOB_SPRITES)) {
            // Dense parts of one model tend to be neighbours, even in a scene with many cheap objects.
            constexpr usize MESH_GRAIN = 4;
            const usize grain = triangles >= JOB_TRIANGLES ? MESH_GRAIN :
              core::jobs::default_grain(targets.size(), jobs->worker_count());
            core::jobs::parallel_for_range(*jobs, targets.size(), grain, refine);
        } else {
            refine(0, targets.size());
        }
        // Break ties in scene order, regardless of how the workers finished.
        for (usize index = 0; index < targets.size(); ++index) {
            if (work[index].hit) {
                const auto &target = targets[index];
                if (const auto guid = scene.guid_of(target.entity)) {
                    const auto &projection = work[index].screen ? screen_projection() : view.clipFromWorld;
                    hits.add(*guid, box_project(projection, math::vec3(target.pose[3]), true));
                }
            } else if (work[index].model == nullptr && work[index].picture == nullptr) {
                // No drawable to refine. Cameras and lights keep their ordinary fixed box and depth rule.
                if (const auto frame = candidate_of(scene, ids, targets[index].entity)) {
                    hits.consider(*frame, box_selection::INTERSECT);
                }
            }
        }
        return hits.finish(marks);
#else
        (void) targets;
        return box_select(gather_box_candidates(scene), view, area, box_selection::INTERSECT, marks);
#endif
    }

    std::string_view to_string(box_mode mode) noexcept {
        switch (mode) {
            case box_mode::REPLACE:
                return "replace";
            case box_mode::ADD:
                return "add";
            case box_mode::TOGGLE:
                return "toggle";
        }
        return "";
    }

    std::optional<box_mode> parse_box_mode(std::string_view text) noexcept {
        for (const box_mode mode : {box_mode::REPLACE, box_mode::ADD, box_mode::TOGGLE}) {
            if (text == to_string(mode)) {
                return mode;
            }
        }
        return std::nullopt;
    }

    std::vector<core::uuid> selection_after_box(
      const selection_set &selection,
      std::span<const core::uuid> taken,
      box_mode mode
    ) {
        const std::span<const core::uuid> before = selection.guids();       // sorted
        std::vector<core::uuid> after = {};
        after.reserve(before.size() + taken.size());
        if (mode == box_mode::ADD) {
            after.assign(before.begin(), before.end());
        } else if (mode == box_mode::TOGGLE) {
            std::vector<core::uuid> sorted(taken.begin(), taken.end());
            std::sort(sorted.begin(), sorted.end());
            std::set_difference(before.begin(), before.end(), sorted.begin(), sorted.end(), std::back_inserter(after));
        }
        const usize kept = after.size();
        for (const core::uuid &guid : taken) {
            if (mode == box_mode::REPLACE || !std::binary_search(before.begin(), before.end(), guid)) {
                after.push_back(guid);
            }
        }
        // selection_set::set takes the last guid for the active one.
        auto active = std::find(after.begin(), after.end(), selection.primary());
        if (active == after.end() && after.size() == kept) {
            active = after.begin();         // what is left of the selection is sorted
        }
        if (active != after.end()) {
            std::rotate(active, active + 1, after.end());
        }
        return after;
    }
}
