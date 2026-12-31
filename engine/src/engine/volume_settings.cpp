#include "engine/volume_settings.h"

#include "engine/subsystems/renderer_components.h"

#include "conjure/core/containers/small_vector.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/world.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <array>
#include <optional>
#include <type_traits>

using namespace conjure;

namespace {
    struct live_volume {
        const renderer::post_process_volume_component *component = nullptr;
        core::uuid guid = {};
        ecs::entity entity = {};
    };

    // Scripts can move either a camera or a volume before transform propagation. Compose matrices root
    // first as propagation does, preserving shear and skipping transformless ancestors. A module may
    // supply a render pose directly instead of a local transform.
    [[nodiscard]] std::optional<math::mat4> volume_world_matrix(const ecs::world &world, ecs::entity entity) {
        std::array<const scene::local_transform *, scene::MAX_HIERARCHY_DEPTH> chain = {};
        usize count = 0;
        while (!entity.is_null()) {
            if (count == chain.size()) {
                return std::nullopt;
            }
            const auto *local = world.get<scene::local_transform>(entity);
            if (count == 0 && local == nullptr) {
                const auto *rendered = world.get<scene::render_world_transform>(entity);
                if (rendered == nullptr) {
                    return std::nullopt;
                }
                return rendered->matrix;
            }
            chain[count++] = local;
            const auto *parent = world.get<scene::parent>(entity);
            entity = parent != nullptr ? parent->value : ecs::NULL_ENTITY;
        }
        math::mat4 matrix(1.0f);
        while (count > 0) {
            const auto *local = chain[--count];
            if (local != nullptr) {
                matrix = matrix * local->to_transform().to_matrix();
            }
        }
        return matrix;
    }
}

bool conjure::engine::apply_volume_settings(
  const ecs::world &world,
  const std::variant<ecs::entity, math::vec3> &camera,
  renderer::resolved_render_settings &resolved,
  std::vector<volume_setting> *layers
) {
    if (layers != nullptr) {
        layers->clear();
    }
    using volume = renderer::post_process_volume_component;
    const auto &registry = world.registry();
    const auto volumeId = registry.id_of<volume>();
    if (!volumeId.is_valid()) {
        return false;
    }
    const auto disabled = registry.id_of<scene::disabled>();
    const auto inactive = registry.id_of<scene::inactive>();
    core::small_vector<live_volume, 8> candidates = {};
    for (const ecs::archetype *type : world.archetypes()) {
        if (!type->is_enabled(volumeId) || type->has(disabled) || type->has(inactive)) {
            continue;
        }
        for (u32 chunk = 0; chunk < type->chunk_count(); ++chunk) {
            const auto entities = type->chunk_entities(chunk);
            const auto *values = static_cast<const volume *>(type->chunk_column(chunk, volumeId));
            for (usize row = 0; row < entities.size(); ++row) {
                const auto *id = world.get<scene::guid>(entities[row]);
                candidates.push_back({&values[row], id != nullptr ? id->value : core::uuid{}, entities[row]});
            }
        }
    }
    if (candidates.empty()) {
        return false;
    }
    renderer::render_view view = {};
    if (const auto *entity = std::get_if<ecs::entity>(&camera)) {
        const auto matrix = volume_world_matrix(world, *entity);
        if (!matrix) {
            return true;
        }
        view.cameraPosition = math::vec3((*matrix)[3]);
    } else if (const auto *position = std::get_if<math::vec3>(&camera)) {
        view.cameraPosition = *position;
    } else {
        return false;
    }
    std::sort(candidates.begin(), candidates.end(), volume_precedes<live_volume>);
    core::small_vector<renderer::post_process_region, 8> regions = {};
    for (const auto &item : candidates) {
        const auto matrix = volume_world_matrix(world, item.entity);
        if (matrix) {
            if (const auto region = renderer::make_post_process_region(*item.component, *matrix)) {
                // Keep the owner of each accepted region, discarding any earlier invalid candidates.
                candidates[regions.size()].entity = item.entity;
                regions.push_back(*region);
            }
        }
    }
    if (regions.empty()) {
        return false;
    }
    // The query reports the configured groups even for a camera with post-processing turned off.
    // A region outside the fade or a switch below half weight leaves the previous source intact.
    auto &settings = resolved.settings;
    using group = renderer::render_settings_group;
    using source = renderer::render_settings_source;
    using flags = renderer::view_settings_override_flags;
    auto &post = resolved.source[static_cast<usize>(group::POST_PROCESS)];
    auto &ao = resolved.source[static_cast<usize>(group::SSAO)];
    view.postProcessPriority = resolved.postProcessPriority;
    if (post == source::CAMERA) {
        view.settingsOverride |= flags::POST_PROCESS;
        view.postProcess = settings.postProcess;
    }
    if (ao == source::CAMERA) {
        view.settingsOverride |= flags::SSAO;
        view.ssao = settings.ssao;
    }
    const auto blended = renderer::effective_view_settings(settings.postProcess, settings.ssao, view, regions);
    // Keep the historical changed-group rule for the scene layer. For competing camera and volume
    // settings, even an identical value has a winner. Report it independently of the numeric comparison.
    if (layers != nullptr || view.settingsOverride != flags::NONE) {
        const usize split = renderer::camera_layer_index(regions, view.postProcessPriority);
        for (usize i = layers != nullptr ? 0 : split; i < regions.size(); ++i) {
            const auto &region = regions[i];
            const f32 weight = renderer::region_weight(region, view.cameraPosition);
            if (weight <= 0.0f) {
                continue;
            }
            region.visit_settings(weight, [&]<typename Group, typename Value>(
              std::string_view field, Value Group::*, Value, f32 strength
            ) {
                constexpr bool isAo = std::is_same_v<Group, renderer::ssao_settings>;
                auto &origin = isAo ? ao : post;
                if (i >= split && origin == source::CAMERA) {
                    origin = source::VOLUME;
                }
                if (layers != nullptr) {
                    layers->push_back({
                      candidates[i].entity, field, isAo ? group::SSAO : group::POST_PROCESS,
                      region.priority, strength, i >= split,
                    });
                }
            });
        }
    }
    if (blended.postProcess != settings.postProcess) {
        settings.postProcess = blended.postProcess;
        post = source::VOLUME;
    }
    if (blended.ssao != settings.ssao) {
        settings.ssao = blended.ssao;
        ao = source::VOLUME;
    }
    return true;
}
