#include "bindings/entry_support.h"

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/marshal.h"
#include "conjure/bindings/native_api_entries.h"

#include "conjure/core/types.h"
#include "conjure/ecs/world.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/limits.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/mesh_asset.h"
#endif

#include <cmath>
#include <cstdint>

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
namespace {
    using mesh_component = renderer::mesh_renderer_component;
    constexpr int32_t MESH_SLOT = -1;

    // The engine registers renderer components by name. The renderer itself has no ECS dependency.
    [[nodiscard]] const mesh_component *read_mesh(native_function_id id, u64 entity, int32_t &status) noexcept {
        return named_component_for_read<mesh_component>(
          id, entity, renderer::MESH_RENDERER_COMPONENT_TYPE_NAME, "Mesh Renderer", status
        );
    }

    [[nodiscard]] mesh_component *write_mesh(native_function_id id, u64 entity, int32_t &status) noexcept {
        return named_component_for_write<mesh_component>(
          id, entity, renderer::MESH_RENDERER_COMPONENT_TYPE_NAME, "Mesh Renderer", status
        );
    }

    [[nodiscard]] bool valid_mesh_slot(int32_t slot) noexcept {
        return slot == MESH_SLOT || (slot >= 0 && static_cast<usize>(slot) < renderer::MAX_MATERIAL_SLOTS);
    }

    template <typename Asset>
    [[nodiscard]] int32_t set_mesh_reference(
      assets::asset_ref<Asset> &field,
      assets::asset_id id,
      const char *expected
    ) {
        constexpr native_function_id ID = native_function_id::render_mesh_set_asset;
        if (id.is_null()) {
            field = {};
            return 0;
        }
        assets::asset_manager *manager = active_context().assets;
        if (manager == nullptr) {
            return unavailable(ID, "assets");
        }
        const auto type = manager->type_of(id);
        if (!type.has_value()) {
            return fail_entry(ID, bindings_error::NOT_FOUND, "unknown asset");
        }
        if (*type != assets::asset_type_traits<Asset>::id()) {
            return fail_entry(ID, bindings_error::ASSET_TYPE_MISMATCH, expected);
        }
        const assets::asset_ref<Asset> bound = manager->bind<Asset>(id);
        if (bound.get() == nullptr) {
            return fail_entry(ID, bindings_error::ASSET_NOT_LOADED, "the asset is not loaded");
        }
        field = bound;
        return 0;
    }
}
#endif

int32_t conjure::bindings::entries::render_mesh_exists(uint64_t entity) {
    constexpr native_function_id ID = native_function_id::render_mesh_exists;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const auto id = component_id_of(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME);
    return id.is_valid() && active_world()->has_raw(marshal::to_entity(entity), id) ? 1 : 0;
#else
    CONJURE_UNUSED(entity);
    return 0;
#endif
}

int32_t conjure::bindings::entries::render_mesh_get_asset(uint64_t entity, int32_t slot, conjure_uuid *out) {
    constexpr native_function_id ID = native_function_id::render_mesh_get_asset;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (out == nullptr || !valid_mesh_slot(slot)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "expected an output and a mesh or material slot");
    }
    int32_t status = 0;
    const auto *mesh = read_mesh(ID, entity, status);
    if (mesh == nullptr) {
        return status;
    }
    *out = marshal::from_uuid(slot == MESH_SLOT ? mesh->mesh.id() : mesh->materials[static_cast<usize>(slot)].id());
    return 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(slot);
    CONJURE_UNUSED(out);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::render_mesh_set_asset(uint64_t entity, int32_t slot, const conjure_uuid *value) {
    constexpr native_function_id ID = native_function_id::render_mesh_set_asset;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (value == nullptr || !valid_mesh_slot(slot)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "expected a UUID and a mesh or material slot");
    }
    int32_t status = 0;
    auto *mesh = write_mesh(ID, entity, status);
    if (mesh == nullptr) {
        return status;
    }
    const assets::asset_id id = marshal::to_uuid(*value);
    if (slot == MESH_SLOT) {
        return set_mesh_reference(mesh->mesh, id, "expected a mesh");
    }
    return set_mesh_reference(mesh->materials[static_cast<usize>(slot)], id, "expected a material");
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(slot);
    CONJURE_UNUSED(value);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::render_mesh_get_shadow(uint64_t entity, int32_t shadow) {
    constexpr native_function_id ID = native_function_id::render_mesh_get_shadow;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (shadow != 0 && shadow != 1) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "shadow switch");
    }
    int32_t status = 0;
    const auto *mesh = read_mesh(ID, entity, status);
    if (mesh == nullptr) {
        return status;
    }
    return (shadow == 0 ? mesh->castsShadows : mesh->receivesShadows) ? 1 : 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(shadow);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::render_mesh_set_shadow(uint64_t entity, int32_t shadow, int32_t enabled) {
    constexpr native_function_id ID = native_function_id::render_mesh_set_shadow;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if ((shadow != 0 && shadow != 1) || (enabled != 0 && enabled != 1)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "shadow switch or value");
    }
    int32_t status = 0;
    auto *mesh = write_mesh(ID, entity, status);
    if (mesh == nullptr) {
        return status;
    }
    bool &field = shadow == 0 ? mesh->castsShadows : mesh->receivesShadows;
    field = enabled != 0;
    return 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(shadow);
    CONJURE_UNUSED(enabled);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::render_mesh_get_colour(uint64_t entity, conjure_vec4 *out) {
    constexpr native_function_id ID = native_function_id::render_mesh_get_colour;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (out == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "colour output");
    }
    int32_t status = 0;
    const auto *mesh = read_mesh(ID, entity, status);
    if (mesh == nullptr) {
        return status;
    }
    *out = marshal::from_vec4(mesh->colour);
    return 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(out);
    return unavailable(ID, "renderer");
#endif
}

int32_t conjure::bindings::entries::render_mesh_set_colour(uint64_t entity, const conjure_vec4 *value) {
    constexpr native_function_id ID = native_function_id::render_mesh_set_colour;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (value == nullptr || !std::isfinite(value->x) || !std::isfinite(value->y) || !std::isfinite(value->z)
        || !std::isfinite(value->w)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "expected four finite colour channels");
    }
    int32_t status = 0;
    auto *mesh = write_mesh(ID, entity, status);
    if (mesh == nullptr) {
        return status;
    }
    mesh->colour = marshal::to_vec4(*value);
    return 0;
#else
    CONJURE_UNUSED(entity);
    CONJURE_UNUSED(value);
    return unavailable(ID, "renderer");
#endif
}
