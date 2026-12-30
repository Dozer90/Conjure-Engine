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

void conjure::engine::apply_volume_settings(
  const ecs::world &world,
  const std::variant<ecs::entity, math::vec3> &camera,
  renderer::resolved_render_settings &resolved
) {
    using volume = renderer::post_process_volume_component;
    const auto &registry = world.registry();
    const auto volumeId = registry.id_of<volume>();
    if (!volumeId.is_valid()) {
        return;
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
        return;
    }
    renderer::render_view view = {};
    if (const auto *entity = std::get_if<ecs::entity>(&camera)) {
        const auto matrix = volume_world_matrix(world, *entity);
        if (!matrix) {
            return;
        }
        view.cameraPosition = math::vec3((*matrix)[3]);
    } else if (const auto *position = std::get_if<math::vec3>(&camera)) {
        view.cameraPosition = *position;
    } else {
        return;
    }
    std::sort(candidates.begin(), candidates.end(), volume_precedes<live_volume>);
    core::small_vector<renderer::post_process_region, 8> regions = {};
    for (const auto &item : candidates) {
        const auto matrix = volume_world_matrix(world, item.entity);
        if (matrix) {
            if (const auto region = renderer::make_post_process_region(*item.component, *matrix)) {
                regions.push_back(*region);
            }
        }
    }
    if (regions.empty()) {
        return;
    }
    // The query reports the configured groups even for a camera with post-processing turned off.
    // A region outside the fade or a switch below half weight leaves the previous source intact.
    auto &settings = resolved.settings;
    const auto blended = renderer::effective_view_settings(settings.postProcess, settings.ssao, view, regions);
    if (blended.postProcess != settings.postProcess) {
        settings.postProcess = blended.postProcess;
        resolved.source[static_cast<usize>(renderer::render_settings_group::POST_PROCESS)] =
          renderer::render_settings_source::VOLUME;
    }
    if (blended.ssao != settings.ssao) {
        settings.ssao = blended.ssao;
        resolved.source[static_cast<usize>(renderer::render_settings_group::SSAO)] =
          renderer::render_settings_source::VOLUME;
    }
}
