#include "bindings/entry_support.h"
#include "bindings/mesh_assignments.h"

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
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/observer.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/gpu_ids.h"
    #include "conjure/renderer/limits.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <cmath>
#include <cstdint>
#include <utility>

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

    [[nodiscard]] assets::asset_id mesh_reference(const mesh_component &mesh, usize index) noexcept {
        return index == 0 ? mesh.mesh.id() : mesh.materials[index - 1].id();
    }

    [[nodiscard]] assets::asset_type_id mesh_slot_type(usize index) noexcept {
        return index == 0 ? assets::asset_type_traits<renderer::mesh_asset>::id()
                          : assets::asset_type_traits<renderer::material_asset>::id();
    }

    void publish_mesh_reference(mesh_component &mesh, usize index, const assets::asset_handle &handle) {
        if (index == 0) {
            mesh.mesh = handle.ref<renderer::mesh_asset>();
        } else {
            mesh.materials[index - 1] = handle.ref<renderer::material_asset>();
        }
    }

    [[nodiscard]] renderer::upload_state mesh_assignment_state(
      const binding_context &context,
      usize index,
      const assets::asset_handle &handle
    ) {
        using renderer::upload_state;
        const auto state = handle.state();
        if (state == assets::asset_state::FAILED || state == assets::asset_state::UNLOADED) {
            return upload_state::FAILED;
        }
        if (state != assets::asset_state::LOADED && state != assets::asset_state::RELOADING) {
            return upload_state::PENDING;
        }
        if (handle.type() != mesh_slot_type(index)) {
            return upload_state::FAILED;
        }
        if (context.renderer == nullptr) {
            return upload_state::READY;
        }
        if (index == 0) {
            return context.renderer->mesh_upload(handle.id());
        }
        // A material can finish loading with a failed dependency. No texture upload will ever arrive for it.
        const auto *material = handle.get<renderer::material_asset>();
        if (material == nullptr) {
            return upload_state::FAILED;
        }
        for (const auto &texture : material->desc().textures) {
            if (!texture.id().is_null() && context.assets->state_of(texture.id()) == assets::asset_state::FAILED) {
                return upload_state::FAILED;
            }
        }
        return context.renderer->material_upload(handle.id());
    }
}

mesh_assignments::mesh_assignments(const binding_context &context) :
    mContext(context) {
    mComponent = context.world->registry().find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME));
    if (mComponent.is_valid()) {
        mRemoved = context.world->observe(
          mComponent,
          ecs::component_event::REMOVED,
          [this](ecs::world &, ecs::entity target, ecs::component_id, ecs::command_buffer &) {
              // Removing an enabled component or switching it off cancels its requests. Removing
              // an already disabled component sends no event. Recheck applied holds once after the
              // move, when we can distinguish a missing component from a disabled one.
              const u64 key = target.to_u64();
              for (usize index = 0; index < mSlots.size(); ++index) {
                  auto &slots = mSlots[index];
                  const auto found = slots.find(key);
                  if (found != slots.end()) {
                      found->second.pending.reset();
                      mQueued[index].insert(key);
                  }
              }
          }
        );
        mDestroyed = context.world->observe_destroyed(
          [this](ecs::world &, ecs::entity target, ecs::command_buffer &) {
              // Release even disabled components before scene unload collects unreferenced assets.
              const u64 key = target.to_u64();
              for (usize index = 0; index < mSlots.size(); ++index) {
                  if (mSlots[index].erase(key)) {
                      mQueued[index].erase(key);
                  }
              }
          }
        );
    }
}

mesh_assignments::~mesh_assignments() {
    if (mDestroyed.is_valid()) {
        mContext.world->unobserve(mDestroyed);
    }
    if (mRemoved.is_valid()) {
        mContext.world->unobserve(mRemoved);
    }
}

int32_t mesh_assignments::set(ecs::entity target, int32_t slot, assets::asset_id id) {
    constexpr native_function_id ID = native_function_id::render_mesh_set_asset;
    const auto key = target.to_u64();
    const usize index = static_cast<usize>(slot + 1);
    auto &slots = mSlots[index];
    int32_t status = 0;
    const auto *mesh = read_mesh(ID, key, status);
    if (mesh == nullptr) {
        return status;
    }
    if (id.is_null()) {
        mQueued[index].erase(key);
        slots.erase(key);
        publish_mesh_reference(*write_mesh(ID, key, status), index, {});
        return 0;
    }
    // Check before creating a slot, stamping the column, or replacing a valid pending request.
    auto &manager = *mContext.assets;
    const auto type = manager.type_of(id);
    if (!type.has_value()) {
        return fail_entry(ID, bindings_error::NOT_FOUND, "unknown asset");
    }
    if (*type != mesh_slot_type(index)) {
        return fail_entry(
          ID, bindings_error::ASSET_TYPE_MISMATCH, index == 0 ? "expected a mesh" : "expected a material"
        );
    }
    const auto original = mesh_reference(*mesh, index);
    change &item = slots[key];
    if (item.original != original) {
        item = {};
        item.original = original;
        if (!original.is_null() && manager.find_slot(original) != nullptr) {
            item.current = manager.make_handle(original);
        }
    }
    // A failed reimport can leave the previous payload drawable. The handle decides readiness.
    item.pending = manager.load(id);
    if (!advance(item, target, index)) {
        mQueued[index].erase(key);
        slots.erase(key);
    } else if (item.pending.is_bound()) {
        mQueued[index].insert(key);
    } else {
        mQueued[index].erase(key);
    }
    return 0;
}

bool mesh_assignments::advance(change &item, ecs::entity target, usize index) {
    const auto &world = std::as_const(*mContext.world);
    const auto *mesh = static_cast<const mesh_component *>(world.get_raw(target, mComponent));
    if (mesh == nullptr || mesh_reference(*mesh, index) != item.original) {
        return false;
    }
    if (item.pending.is_bound()) {
        switch (mesh_assignment_state(mContext, index, item.pending)) {
            case renderer::upload_state::PENDING:
                return true;
            case renderer::upload_state::FAILED:
                item.pending.reset();
                break;
            case renderer::upload_state::READY: {
                auto *destination = static_cast<mesh_component *>(mContext.world->get_raw(target, mComponent, true));
                publish_mesh_reference(*destination, index, item.pending);
                item.current = std::move(item.pending);
                item.original = item.current.id();
                break;
            }
        }
    }
    return item.current.is_bound();
}

usize mesh_assignments::queued_count() const noexcept {
    usize count = 0;
    for (const auto &keys : mQueued) {
        count += keys.size();
    }
    return count;
}

void mesh_assignments::update() {
    for (usize index = 0; index < mQueued.size(); ++index) {
        auto &keys = mQueued[index];
        if (keys.empty()) {
            continue;
        }
        auto &slots = mSlots[index];
        for (auto it = keys.begin(); it != keys.end();) {
            const auto found = slots.find(*it);
            if (!advance(found->second, ecs::entity::from_u64(*it), index)) {
                slots.erase(found);
            } else if (found->second.pending.is_bound()) {
                ++it;
                continue;
            }
            it = keys.erase(it);
        }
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
    auto *assignments = active_context().meshAssignments;
    if (assignments == nullptr) {
        return unavailable(ID, "mesh asset loading");
    }
    return assignments->set(marshal::to_entity(entity), slot, marshal::to_uuid(*value));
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
