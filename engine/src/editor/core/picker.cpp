#include "conjure/editor/picker.h"

#include "editor/core/scene_view_items.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/mesh_asset.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/physics_world.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace conjure::editor {

    namespace {
        constexpr f32 FIXED_HALF_EXTENT = 0.5f;
        constexpr usize PARALLEL_THRESHOLD = 4096;

        constexpr std::string_view MESH_RENDERER_NAME = "conjure.renderer.mesh_renderer";
        constexpr std::string_view SPRITE_NAME = "conjure.renderer.sprite";
        constexpr std::string_view CAMERA_NAME = "conjure.renderer.camera";
        constexpr std::string_view SKYLIGHT_NAME = "conjure.renderer.skylight";
        constexpr std::string_view LIGHT_NAME = "conjure.renderer.light";

        struct broad_hit {
            usize candidate = 0;
            f32 entry = 0.0f;
            f32 volume = 0.0f;
        };

        [[nodiscard]] math::aabb fixed_box(const math::vec3 &position) noexcept {
            return math::aabb::from_center_extents(position, math::vec3(FIXED_HALF_EXTENT));
        }

        [[nodiscard]] std::optional<f32> intersect_mesh(
          const math::ray &ray,
          const math::mat4 &worldMatrix,
          std::span<const math::vec3> positions,
          std::span<const u32> indices,
          math::vec3 &outNormal,
          usize &outFirstIndex
        ) {
            // Test in object space: transform the ray by the inverse world matrix.
            const math::mat4 objectFromWorld = glm::inverse(worldMatrix);
            const math::vec3 origin = math::vec3(objectFromWorld * math::vec4(ray.origin, 1.0f));
            const math::vec3 directionObject = math::vec3(objectFromWorld * math::vec4(ray.direction, 0.0f));
            const f32 scale = glm::length(directionObject);
            if (scale <= 0.0f) {
                return std::nullopt;
            }
            math::ray local = {};
            local.origin = origin;
            local.direction = directionObject / scale;
            std::optional<f32> best = std::nullopt;
            math::vec3 bestNormal = math::vec3(0.0f, 1.0f, 0.0f);
            for (usize index = 0; index + 2 < indices.size(); index += 3) {
                const u32 a = indices[index];
                const u32 b = indices[index + 1];
                const u32 c = indices[index + 2];
                if (a >= positions.size() || b >= positions.size() || c >= positions.size()) {
                    continue;
                }
                const std::optional<f32> hit = local.intersect_triangle(
                  positions[a],
                  positions[b],
                  positions[c],
                  false
                );
                if (hit.has_value() && (!best.has_value() || *hit < *best)) {
                    best = hit;
                    bestNormal = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
                    outFirstIndex = index;
                }
            }
            if (!best.has_value()) {
                return std::nullopt;
            }
            const math::vec3 worldNormal = math::vec3(glm::transpose(objectFromWorld) * math::vec4(bestNormal, 0.0f));
            outNormal = math::safe_normalize(worldNormal, math::vec3(0.0f, 1.0f, 0.0f));
            // The object-space distance is in object units along a direction of length 1 / scale world units.
            return *best / scale;
        }

        enum class narrow_result : u8 {
            NO_GEOMETRY,        // nothing resident to test: the bounds hit stands
            MISS,               // triangles present, the ray passes between them
            HIT
        };

        [[nodiscard]] narrow_result narrow_phase(
          const math::ray &ray,
          const pick_candidate &candidate,
          const pick_context &context,
          f32 &outDistance,
          math::vec3 &outNormal,
          std::optional<u32> &outMaterialSlot
        ) {
            if (context.scene == nullptr) {
                return narrow_result::NO_GEOMETRY;
            }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            const scene::scene &scene = *context.scene;
            const ecs::world &world = scene.world();
            const ecs::component_registry &registry = world.registry();
            const auto pose = picture_matrix(scene, candidate.entity);
            if (!pose.has_value()) {
                return narrow_result::NO_GEOMETRY;
            }
            const math::mat4 &worldMatrix = *pose;

            const ecs::component_id meshId = registry.find(core::string_id(MESH_RENDERER_NAME));
            if (meshId.is_valid() && world.is_component_enabled(candidate.entity, meshId)) {
                const void *raw = world.get_raw(candidate.entity, meshId);
                if (raw != nullptr) {
                    const renderer::mesh_renderer_component &component =
                      *static_cast<const renderer::mesh_renderer_component *>(raw);
                    const renderer::mesh_asset *mesh = component.mesh.get();
                    if (mesh != nullptr) {
                        const renderer::cpu_geometry_view geometry = mesh->cpu_geometry();
                        if (!geometry.positions.empty() && !geometry.indices.empty()) {
                            usize triangle = 0;
                            const std::optional<f32> hit = intersect_mesh(
                              ray, worldMatrix, geometry.positions, geometry.indices, outNormal, triangle
                            );
                            if (!hit.has_value()) {
                                return narrow_result::MISS;
                            }
                            for (const renderer::submesh &part : mesh->submeshes()) {
                                if (triangle >= part.firstIndex && triangle - part.firstIndex < part.indexCount) {
                                    outMaterialSlot = part.materialSlot;
                                    break;
                                }
                            }
                            outDistance = *hit;
                            return narrow_result::HIT;
                        }
                    }
                }
                return narrow_result::NO_GEOMETRY;
            }

            const ecs::component_id spriteId = registry.find(core::string_id(SPRITE_NAME));
            if (spriteId.is_valid() && world.is_component_enabled(candidate.entity, spriteId)) {
                const void *raw = world.get_raw(candidate.entity, spriteId);
                if (raw != nullptr) {
                    const renderer::sprite_component &sprite = *static_cast<const renderer::sprite_component *>(raw);
                    if (sprite.space == renderer::sprite_space::SCREEN) {
                        // A separate camera or light can still provide a framing box.
                        return narrow_result::NO_GEOMETRY;
                    }
                    const math::vec3 half(sprite.size.x * 0.5f, sprite.size.y * 0.5f, 0.0f);
                    const std::array<math::vec3, 4> corners = {
                        math::vec3(-half.x, -half.y, 0.0f),
                        math::vec3(half.x, -half.y, 0.0f),
                        math::vec3(half.x, half.y, 0.0f),
                        math::vec3(-half.x, half.y, 0.0f),
                    };
                    const std::array<u32, 6> indices = {0, 1, 2, 0, 2, 3};
                    usize triangle = 0;
                    const std::optional<f32> hit =
                      intersect_mesh(ray, worldMatrix, corners, indices, outNormal, triangle);
                    if (!hit.has_value()) {
                        return narrow_result::MISS;
                    }
                    outDistance = *hit;
                    return narrow_result::HIT;
                }
            }
#else
            (void) ray;
            (void) candidate;
            (void) outDistance;
            (void) outNormal;
            (void) outMaterialSlot;
#endif
            return narrow_result::NO_GEOMETRY;
        }

        [[nodiscard]] bool has_geometry(const pick_candidate &candidate, const pick_context &context) noexcept {
            if (context.scene == nullptr) {
                return false;
            }
            const ecs::world &world = context.scene->world();
            const ecs::component_registry &registry = world.registry();
            const ecs::component_id meshId = registry.find(core::string_id(MESH_RENDERER_NAME));
            const ecs::component_id spriteId = registry.find(core::string_id(SPRITE_NAME));
            return (meshId.is_valid() && world.is_component_enabled(candidate.entity, meshId)) ||
              (spriteId.is_valid() && world.is_component_enabled(candidate.entity, spriteId));
        }

        /// <summary>
        /// One entity's pick_box: its local_bounds for a mesh renderer or a sprite, else the mesh asset's or the sprite
        /// quad's own bounds, both placed by the world transform, else (a camera, a light, or a renderable whose
        /// geometry is unknown) the fixed box around its position; nullopt for an inactive entity, one without a world
        /// transform, or one with nothing drawn or framed.
        /// </summary>
        [[nodiscard]] std::optional<pick_box> box_of(
          const scene::scene &scene,
          const pick_components &ids,
          ecs::entity entity,
          const math::mat4 *prepared = nullptr
        ) {
            // A disabled entity, or one under a disabled ancestor, is not drawn, so it cannot be clicked either.
            if (prepared == nullptr && !scene.is_active(entity)) {
                return std::nullopt;
            }
            const auto computed = prepared == nullptr ? picture_matrix(scene, entity) : std::nullopt;
            if (prepared == nullptr && !computed) {
                return std::nullopt;
            }
            const ecs::world &world = scene.world();
            const ecs::component_mask mask = world.mask_of(entity);
            const auto has = [&mask](ecs::component_id id) {
                return id.is_valid() && mask.test(id);
            };
            const bool meshShown = has(ids.mesh) && world.is_component_enabled(entity, ids.mesh);
            const bool spriteShown = has(ids.sprite) && world.is_component_enabled(entity, ids.sprite);
            const bool renderable = meshShown || spriteShown;
            const bool framed = has(ids.camera) || has(ids.light) || has(ids.skylight) || has(ids.emitter);
            if (!renderable && !framed) {
                return std::nullopt;
            }
            const math::aabb local = renderable ? drawn_box(world, ids, mask, entity) : math::aabb{};
            const auto &matrix = prepared != nullptr ? *prepared : *computed;
            const auto origin = math::vec3(matrix[3]);
            if (!local.is_valid()) {
                return pick_box{.local = fixed_box(origin), .origin = origin, .drawn = renderable};
            }
            return pick_box{
              .local = local,
              .worldFromLocal = matrix,
              .origin = origin,
              .sprite = spriteShown && !meshShown,
            };
        }

        [[nodiscard]] std::optional<math::aabb> bounds_of(
          const scene::scene &scene,
          const pick_components &ids,
          ecs::entity entity
        ) {
            const std::optional<pick_box> box = box_of(scene, ids, entity);
            return box.has_value() ? std::optional(world_box(*box)) : std::nullopt;
        }
    }

    math::aabb world_box(const pick_box &box) noexcept {
        const math::aabb bounds = box.local.transformed(box.worldFromLocal);
        return bounds.is_valid() ? bounds : fixed_box(box.origin);
    }

    math::aabb drawn_box(
      const ecs::world &world,
      const pick_components &ids,
      const ecs::component_mask &mask,
      ecs::entity entity
    ) {
        math::aabb local = {};
        // Bounds can outlive a switched-off renderer. With a second, live renderer use its own geometry.
        const bool meshOff = ids.mesh.is_valid() && mask.test(ids.mesh) &&
          !world.is_component_enabled(entity, ids.mesh);
        const bool spriteOff = ids.sprite.is_valid() && mask.test(ids.sprite) &&
          !world.is_component_enabled(entity, ids.sprite);
        if (const auto *bounds = world.get<scene::local_bounds>(entity); bounds != nullptr && !meshOff && !spriteOff) {
            local = bounds->box;
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (!local.is_valid() && ids.mesh.is_valid() && mask.test(ids.mesh) && !meshOff) {
            const auto *component =
              static_cast<const renderer::mesh_renderer_component *>(world.get_raw(entity, ids.mesh));
            const renderer::mesh_asset *mesh = component == nullptr ? nullptr : component->mesh.get();
            if (mesh != nullptr) {
                local = mesh->bounds();
            }
        } else if (!local.is_valid() && ids.sprite.is_valid() && mask.test(ids.sprite) && !spriteOff) {
            const auto *sprite = static_cast<const renderer::sprite_component *>(world.get_raw(entity, ids.sprite));
            if (sprite != nullptr) {
                local = math::aabb::from_center_extents(
                  math::vec3(0.0f),
                  math::vec3(sprite->size.x * 0.5f, sprite->size.y * 0.5f, 0.001f)
                );
            }
        }
#else
        (void) ids;
        (void) mask;
#endif
        return local;
    }

    std::optional<pick_box> prepared_box(
      const scene::scene &scene,
      const pick_components &ids,
      ecs::entity entity,
      const math::mat4 &pose
    ) {
        return box_of(scene, ids, entity, &pose);
    }

    std::string_view to_string(pick_mode mode) noexcept {
        switch (mode) {
            case pick_mode::MESH:
                return "mesh";
            case pick_mode::BOUNDS:
                return "bounds";
            case pick_mode::PHYSICS:
                return "physics";
        }
        return "";
    }

    std::optional<pick_mode> parse_pick_mode(std::string_view text) noexcept {
        if (text == "mesh") {
            return pick_mode::MESH;
        }
        if (text == "bounds") {
            return pick_mode::BOUNDS;
        }
        if (text == "physics") {
            return pick_mode::PHYSICS;
        }
        return std::nullopt;
    }

    core::json::document pick_result::to_json() const {
        core::json::document document = core::json::document::object();
        document.set("hit", hit);
        document.set("guid", hit ? guid.to_string() : std::string(""));
        core::json::document pointArray = core::json::document::array();
        pointArray.push_back(point.x);
        pointArray.push_back(point.y);
        pointArray.push_back(point.z);
        document.set("point", pointArray);
        core::json::document normalArray = core::json::document::array();
        normalArray.push_back(normal.x);
        normalArray.push_back(normal.y);
        normalArray.push_back(normal.z);
        document.set("normal", normalArray);
        document.set("distance", distance);
        return document;
    }

    pick_components pick_component_ids(const scene::scene &scene) {
        const ecs::component_registry &registry = scene.world().registry();
        pick_components ids = {};
        ids.mesh = registry.find(core::string_id(MESH_RENDERER_NAME));
        ids.sprite = registry.find(core::string_id(SPRITE_NAME));
        ids.camera = registry.find(core::string_id(CAMERA_NAME));
        ids.light = registry.find(core::string_id(LIGHT_NAME));
        ids.skylight = registry.find(core::string_id(SKYLIGHT_NAME));
        ids.emitter = registry.find(core::string_id("conjure.renderer.particle_emitter"));
        return ids;
    }

    std::optional<math::aabb> pick_bounds(const scene::scene &scene, ecs::entity entity) {
        return bounds_of(scene, pick_component_ids(scene), entity);
    }

    std::optional<math::aabb> pick_bounds(
      const scene::scene &scene,
      const pick_components &components,
      ecs::entity entity
    ) {
        return bounds_of(scene, components, entity);
    }

    std::optional<pick_box> find_pick_box(
      const scene::scene &scene,
      const pick_components &components,
      ecs::entity entity
    ) {
        return box_of(scene, components, entity);
    }

    bool screen_sprite(const ecs::world &world, const pick_components &ids, ecs::entity entity) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (ids.sprite.is_valid() && world.is_component_enabled(entity, ids.sprite)) {
            const auto *sprite = static_cast<const renderer::sprite_component *>(world.get_raw(entity, ids.sprite));
            return sprite != nullptr && sprite->space == renderer::sprite_space::SCREEN;
        }
#else
        (void) world;
        (void) ids;
        (void) entity;
#endif
        return false;
    }

    std::vector<pick_candidate> gather_pick_candidates(const scene::scene &scene) {
        std::vector<pick_candidate> candidates = {};
        const pick_components ids = pick_component_ids(scene);
        std::vector<ecs::entity> entities = {};
        for (const scene::root_entry &root : scene.roots()) {
            scene.tree().collect_subtree(root.entity, entities);
        }
        candidates.reserve(entities.size());
        for (const ecs::entity entity : entities) {
            auto parts = ids;
            if (screen_sprite(scene.world(), ids, entity)) {
                parts.sprite = {};
            }
            const std::optional<math::aabb> bounds = bounds_of(scene, parts, entity);
            if (!bounds.has_value()) {
                continue;
            }
            pick_candidate candidate = {};
            candidate.entity = entity;
            candidate.guid = scene.guid_of(entity).value_or(core::uuid::null());
            candidate.worldBounds = *bounds;
            candidates.push_back(candidate);
        }
        return candidates;
    }

    pick_result pick(
      const math::ray &ray,
      std::span<const pick_candidate> candidates,
      pick_mode mode,
      const pick_context &context
    ) {
        pick_result result = {};
        if (mode == pick_mode::PHYSICS) {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (context.physics == nullptr || context.scene == nullptr) {
                return result;
            }
            const std::optional<physics::raycast_hit> hit = context.physics->raycast(ray, context.maxDistance);
            if (!hit.has_value()) {
                return result;
            }
            result.hit = true;
            result.point = hit->point;
            result.normal = hit->normal;
            result.distance = hit->distance;
            result.guid = context.scene->guid_of(hit->part).value_or(core::uuid::null());
#endif
            return result;
        }

        // Broad phase: slab test over every candidate, parallel above the threshold.
        std::vector<broad_hit> hits = {};
        std::vector<f32> entries(candidates.size(), -1.0f);
        const auto test = [&](usize begin, usize end) {
            for (usize index = begin; index < end; ++index) {
                const std::optional<f32> entry = ray.intersect(candidates[index].worldBounds);
                entries[index] = entry.has_value() ? *entry : -1.0f;
            }
        };
        if (context.jobs != nullptr && candidates.size() > PARALLEL_THRESHOLD) {
            context.jobs->parallel_for(candidates.size(), 1024, test);
        } else {
            test(0, candidates.size());
        }
        for (usize index = 0; index < candidates.size(); ++index) {
            if (entries[index] >= 0.0f && entries[index] <= context.maxDistance) {
                hits.push_back(broad_hit{index, entries[index], candidates[index].worldBounds.volume()});
            }
        }
        if (hits.empty()) {
            return result;
        }
        std::sort(hits.begin(), hits.end(), [](const broad_hit &left, const broad_hit &right) {
            if (left.entry != right.entry) {
                return left.entry < right.entry;
            }
            if (left.volume != right.volume) {
                return left.volume < right.volume;
            }
            return left.candidate < right.candidate;
        });

        // Narrow phase: in entry order until a confirmed hit is closer than the next entry distance. A
        // candidate without CPU geometry counts as hit at its entry distance.
        std::optional<f32> bestDistance = std::nullopt;
        f32 bestVolume = 0.0f;
        for (const broad_hit &hit : hits) {
            if (bestDistance.has_value() && hit.entry > *bestDistance) {
                break;
            }
            const pick_candidate &candidate = candidates[hit.candidate];
            f32 distance = hit.entry;
            math::vec3 normal = math::vec3(0.0f, 1.0f, 0.0f);
            std::optional<u32> materialSlot = std::nullopt;
            if (mode == pick_mode::MESH && has_geometry(candidate, context)) {
                const narrow_result tested = narrow_phase(ray, candidate, context, distance, normal, materialSlot);
                if (tested == narrow_result::MISS) {
                    continue;
                }
                if (tested == narrow_result::NO_GEOMETRY) {
                    distance = hit.entry;
                    normal = math::vec3(0.0f, 1.0f, 0.0f);
                }
            }
            // The bounds may start within reach while the surface itself lies beyond it.
            if (distance > context.maxDistance) {
                continue;
            }
            const bool closer = !bestDistance.has_value() || distance < *bestDistance ||
              (distance == *bestDistance && hit.volume < bestVolume);
            if (closer) {
                bestDistance = distance;
                bestVolume = hit.volume;
                result.hit = true;
                result.guid = candidate.guid;
                result.distance = distance;
                result.point = ray.at(distance);
                result.normal = normal;
                result.materialSlot = materialSlot;
            }
        }
        return result;
    }
}
