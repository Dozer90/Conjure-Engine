#include "bindings/entry_support.h"

#include "conjure/core/platform_detect.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/reflect/type_info.h"
    #include "conjure/core/reflect/type_registry.h"
    #include "conjure/core/uuid.h"
    #include "conjure/ecs/chunk_view.h"
    #include "conjure/ecs/query.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/scene/components.h"

    #include <cstring>
    #include <span>
    #include <vector>
#endif

#include <cstdint>
#include <string_view>

// render_* (wave 3 GAP-RENDER-SETTINGS 3.5): the rendering settings in effect, resolved the way the engine's
// extraction resolves them. The project defaults (engine_context::renderDefaults), then per group the winner among
// the enabled render_settings components that override it (renderer::choose_scene_settings over the entities
// without the disabled and inactive tags), then for a camera its post_process groups and its postProcess switch
// (renderer::resolve_camera_settings). The result is written as one render_settings_component image whose
// override flags are all set, with each group's source and the scene layer's ambiguity in outSources. Built in
// every configuration: without CONJURE_WITH_RENDERER the entry answers -NOT_SUPPORTED itself. No configuration
// compiles that branch today: CONJURE_WITH_RENDERER OFF also drops rhi, and with it the engine and the bindings
// (engine/src/rhi/CMakeLists.txt, engine/src/engine/CMakeLists.txt).

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    constexpr std::string_view CAMERA = "camera";

    // The outSources layout (render-settings design 3.5): two bits of render_settings_source per group from bit 0
    // in render_settings_group order, the postProcessDisabled flag at bit 8 and one ambiguity bit per group from
    // bit 9. Bits 6-7 and 12 stay reserved for the anti-aliasing group.
    constexpr u32 SOURCE_BITS = 2;
    constexpr u32 POST_PROCESS_DISABLED_BIT = 1u << 8;
    constexpr u32 FIRST_AMBIGUOUS_BIT = 9;
    static_assert(
      renderer::SETTINGS_GROUP_COUNT * SOURCE_BITS <= 8 && FIRST_AMBIGUOUS_BIT + renderer::SETTINGS_GROUP_COUNT <= 13,
      "the outSources layout (render-settings design 3.5) holds at most four groups"
    );

    /// <summary>
    /// The candidates of the last call; main thread only, capacity kept across calls. The component pointers lead
    /// into chunk storage and are cleared before the entry returns.
    /// </summary>
    std::vector<renderer::scene_settings_candidate> sCandidates = {};

    /// <summary>
    /// Sets 'id' in 'mask' when the type is registered (an unregistered tag excludes nothing).
    /// </summary>
    void set_if_valid(ecs::component_mask &mask, ecs::component_id id) noexcept {
        if (id.is_valid()) {
            mask.set(id);
        }
    }

    /// <summary>
    /// Every enabled, active entity of the world carrying a render_settings_component, with its scene guid (null
    /// when it has none) and entity index, into sCandidates. Nothing when the component type is not registered.
    /// </summary>
    void gather_candidates(ecs::world &world) {
        sCandidates.clear();
        const ecs::component_id settingsId = component_id_of(renderer::RENDER_SETTINGS_COMPONENT_TYPE_NAME);
        if (!settingsId.is_valid()) {
            return;
        }
        const ecs::component_registry &registry = world.registry();
        const ecs::component_id guidId = registry.id_of<scene::guid>();
        ecs::query_desc desc = {};
        desc.with.set(settingsId);
        set_if_valid(desc.without, registry.id_of<scene::disabled>());
        set_if_valid(desc.without, registry.id_of<scene::inactive>());
        world.create_query(desc).for_each_chunk([settingsId, guidId](ecs::chunk_view &view) {
            const ecs::chunk_view &readOnly = view;
            const auto *settings = static_cast<const renderer::render_settings_component *>(
              readOnly.column_data(settingsId)
            );
            const auto *guids =
              guidId.is_valid() ? static_cast<const scene::guid *>(readOnly.column_data(guidId)) : nullptr;
            const std::span<const ecs::entity> entities = view.entities();
            for (u32 row = 0; row < view.count(); ++row) {
                renderer::scene_settings_candidate candidate = {};
                candidate.component = &settings[row];
                candidate.guid = guids != nullptr ? guids[row].value : core::uuid{};
                candidate.entityIndex = entities[row].index;
                sCandidates.push_back(candidate);
            }
        });
    }

    /// <summary>
    /// The outSources word of a resolution (render-settings design 3.5).
    /// </summary>
    [[nodiscard]] u32 encode_sources(const renderer::resolved_render_settings &resolved) noexcept {
        u32 bits = 0;
        for (usize group = 0; group < renderer::SETTINGS_GROUP_COUNT; ++group) {
            const u32 shift = static_cast<u32>(group) * SOURCE_BITS;
            bits |= static_cast<u32>(resolved.source[group]) << shift;
            if (resolved.ambiguous[group]) {
                bits |= 1u << (FIRST_AMBIGUOUS_BIT + static_cast<u32>(group));
            }
        }
        if (resolved.postProcessDisabled) {
            bits |= POST_PROCESS_DISABLED_BIT;
        }
        return bits;
    }
#endif
}

int32_t conjure::bindings::entries::render_resolve_settings(
  uint64_t camera,
  void *outSettings,
  int32_t size,
  uint64_t layoutHash,
  uint32_t *outSources
) {
    constexpr native_function_id ID = native_function_id::render_resolve_settings;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (outSettings == nullptr || outSources == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "null output");
    }
    constexpr usize IMAGE_SIZE = sizeof(renderer::render_settings_component);
    if (size < 0 || static_cast<usize>(size) != IMAGE_SIZE) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "size is not sizeof(render_settings_component)");
    }
    const core::reflect::type_info *info = core::reflect::type_info_of<renderer::render_settings_component>();
    if (info == nullptr || info->layout_hash() != layoutHash) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "layout hash differs from render_settings_component");
    }
    const renderer::render_defaults *defaults = active_context().renderDefaults;
    if (defaults == nullptr) {
        return unavailable(ID, "render defaults");
    }
    ecs::world *world = active_world();
    if (world == nullptr) {
        return unavailable(ID, "world");
    }

    // The camera first: a refused camera must not leave the scratch candidates holding chunk pointers.
    const renderer::camera_component *cameraComponent = nullptr;
    const renderer::post_process_component *overrides = nullptr;
    if (camera != 0) {
        int32_t status = 0;
        cameraComponent = named_component_for_read<renderer::camera_component>(
          ID, camera, renderer::CAMERA_COMPONENT_TYPE_NAME, CAMERA, status
        );
        if (cameraComponent == nullptr) {
            return status;
        }
        const ecs::component_id overridesId = component_id_of(renderer::POST_PROCESS_COMPONENT_TYPE_NAME);
        if (overridesId.is_valid()) {
            const ecs::world &readOnly = *world;
            overrides = static_cast<const renderer::post_process_component *>(
              readOnly.get_raw(marshal::to_entity(camera), overridesId)
            );
        }
    }

    gather_candidates(*world);
    const renderer::scene_settings_choice choice = renderer::choose_scene_settings(sCandidates);
    renderer::resolved_render_settings resolved =
      renderer::resolve_scene_settings(defaults->get(), sCandidates, choice);
    sCandidates.clear();
    if (cameraComponent != nullptr) {
        resolved = renderer::resolve_camera_settings(resolved, *cameraComponent, overrides);
    }

    renderer::render_settings_component image = {};
    image.priority = 0;
    image.overridePostProcess = true;
    image.overrideShadows = true;
    image.overrideSsao = true;
    image.postProcess = resolved.settings.postProcess;
    image.shadows = resolved.settings.shadows;
    image.ssao = resolved.settings.ssao;
    std::memcpy(outSettings, &image, IMAGE_SIZE);
    *outSources = encode_sources(resolved);
    return 0;
#else
    CONJURE_UNUSED(camera);
    CONJURE_UNUSED(outSettings);
    CONJURE_UNUSED(size);
    CONJURE_UNUSED(layoutHash);
    CONJURE_UNUSED(outSources);
    return unavailable(ID, "renderer");
#endif
}
