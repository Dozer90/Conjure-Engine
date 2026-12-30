#pragma once

#include "conjure/bindings/bindings_error.h"
#include "conjure/bindings/call_counters.h"
#include "conjure/bindings/marshal.h"
#include "conjure/bindings/native_api_entries.h"

#include "conjure/assets/asset_slot.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scripting/script_runtime.h"

#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

// Helpers shared by the entries_<group>.cpp files: the active context, the thread guard every entry
// opens with, entity resolution with the ENTITY_NOT_ALIVE / COMPONENT_MISSING distinction of
// 15_bindings.md 3.2 and a main-thread scratch vector for the entries that gather entity lists.

namespace conjure::bindings::detail {

    /// <summary>
    /// False when the caller is not the main thread (asserting in Debug and Development and logging at ERROR);
    /// the guard macros then return the WRONG_THREAD status. The last-error buffer and the per-frame log bits
    /// are not written on that path: only the main thread owns them (15_bindings.md 5).
    /// </summary>
    [[nodiscard]] bool check_main_thread(native_function_id id) noexcept;

    /// <summary>
    /// The scene of the active context, or nullptr when the scene manager is absent.
    /// </summary>
    [[nodiscard]] scene::scene *active_scene() noexcept;

    /// <summary>
    /// Compose the matrix propagation will draw from the active scene's current inputs, before TRANSFORM.
    /// Returns false when the entity has no local transform.
    /// </summary>
    [[nodiscard]] bool drawn_world_matrix(const scene::scene &target, ecs::entity entity, math::mat4 &out) noexcept;

    /// <summary>
    /// Refuses a payload missing component values after a code module change. Otherwise returns zero.
    /// </summary>
    [[nodiscard]] int32_t check_asset_payload(native_function_id id, const assets::asset_slot *slot) noexcept;

    /// <summary>
    /// The world of the active context, or nullptr.
    /// </summary>
    [[nodiscard]] ecs::world *active_world() noexcept;

    [[nodiscard]] inline bool finite_vec3(const conjure_vec3 &value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    /// <summary>
    /// Records invalid input, prefixing a spawn component's index when one is supplied.
    /// </summary>
    [[nodiscard]] int32_t refuse_component(native_function_id id, int32_t index, std::string_view reason) noexcept;

    /// <summary>
    /// Refuses a non-finite input, naming the vector and its components in the script's exception.
    /// </summary>
    [[nodiscard]] int32_t refuse_vector(
      native_function_id id,
      std::string_view field,
      const conjure_vec3 &value,
      int32_t componentIndex = -1
    ) noexcept;

    /// <summary>
    /// Reports a quaternion refused by scene::storable_rotation, including the values the script passed.
    /// </summary>
    [[nodiscard]] int32_t refuse_rotation(
      native_function_id id,
      const conjure_quat_xyzw &value,
      int32_t componentIndex = -1
    ) noexcept;

    /// <summary>
    /// The usual pose can be stored as supplied. The sum of six finite floats always fits in a double.
    /// Use the same precision and order as scene::storable_rotation for the tolerance boundary.
    /// </summary>
    [[nodiscard]] inline bool pose_ready(const conjure_transform &value) noexcept {
        const conjure_vec3 &p = value.position;
        const conjure_vec3 &s = value.scale;
        const f64 vectors = static_cast<f64>(p.x) + static_cast<f64>(p.y) + static_cast<f64>(p.z)
          + static_cast<f64>(s.x) + static_cast<f64>(s.y) + static_cast<f64>(s.z);
        const f64 x = static_cast<f64>(value.rotation.x);
        const f64 y = static_cast<f64>(value.rotation.y);
        const f64 z = static_cast<f64>(value.rotation.z);
        const f64 w = static_cast<f64>(value.rotation.w);
        const f64 squared = x * x + y * y + z * z + w * w;
        return std::isfinite(vectors) && std::abs(squared - 1.0) <= static_cast<f64>(scene::ROTATION_UNIT_TOLERANCE);
    }

    /// <summary>
    /// Normalise into scratch or diagnose the invalid field. Only a local edit may carry an existing
    /// unusable rotation through unchanged. On failure records the reason, sets status and returns nullptr.
    /// </summary>
    [[nodiscard]] const conjure_transform *check_slow_pose(
      native_function_id id,
      const conjure_transform &value,
      conjure_transform &scratch,
      int32_t &status,
      int32_t componentIndex,
      const scene::local_transform *live = nullptr
    ) noexcept;

    /// <summary>
    /// Borrows the input for a ready pose, otherwise the caller's scratch space for a normalised copy.
    /// </summary>
    [[nodiscard]] inline const conjure_transform *storable_pose(
      native_function_id id,
      const conjure_transform &value,
      conjure_transform &scratch,
      int32_t &status,
      int32_t componentIndex = -1
    ) noexcept {
        return pose_ready(value) ? &value : check_slow_pose(id, value, scratch, status, componentIndex);
    }

    /// <summary>
    /// The packed id as a live entity of the active world; records ENTITY_NOT_ALIVE and yields
    /// NULL_ENTITY otherwise (also when no world is attached, which records NOT_SUPPORTED).
    /// </summary>
    [[nodiscard]] ecs::entity resolve_alive(native_function_id id, uint64_t packed, int32_t &status) noexcept;

    /// <summary>
    /// Resolves a parent argument: 0 is "no parent" (NULL_ENTITY, true); anything else must be a live entity, and
    /// otherwise resolve_alive records ENTITY_NOT_ALIVE (NOT_SUPPORTED without a world) into 'status' and this
    /// returns false.
    /// </summary>
    [[nodiscard]] bool resolve_parent(
      native_function_id id,
      uint64_t packed,
      ecs::entity &parent,
      int32_t &status
    ) noexcept;

    /// <summary>
    /// The component of a live entity for writing (stamps the column); records COMPONENT_MISSING naming
    /// the component, or ENTITY_NOT_ALIVE, and yields nullptr otherwise.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] ComponentType *component_for_write(
      native_function_id id,
      uint64_t packed,
      std::string_view componentName,
      int32_t &status
    ) noexcept {
        const ecs::entity entity = resolve_alive(id, packed, status);
        if (entity.is_null()) {
            return nullptr;
        }
        ComponentType *component = active_world()->template get<ComponentType>(entity);
        if (component == nullptr) {
            status = fail_entry(id, bindings_error::COMPONENT_MISSING, componentName);
            return nullptr;
        }
        return component;
    }

    /// <summary>
    /// The component of a live entity for reading (never stamps); errors as component_for_write.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] const ComponentType *component_for_read(
      native_function_id id,
      uint64_t packed,
      std::string_view componentName,
      int32_t &status
    ) noexcept {
        const ecs::entity entity = resolve_alive(id, packed, status);
        if (entity.is_null()) {
            return nullptr;
        }
        const ecs::world &world = *active_world();
        const ComponentType *component = world.template get<ComponentType>(entity);
        if (component == nullptr) {
            status = fail_entry(id, bindings_error::COMPONENT_MISSING, componentName);
            return nullptr;
        }
        return component;
    }

    /// <summary>
    /// The id of a component registered under 'registeredName' in the active world's registry (INVALID when
    /// unregistered or without a world). For types another module registers by name only (the engine's
    /// audio components, R7): no component_name specialisation is needed here.
    /// </summary>
    [[nodiscard]] ecs::component_id component_id_of(std::string_view registeredName) noexcept;

    /// <summary>
    /// component_for_write for a component addressed by its registered name.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] ComponentType *named_component_for_write(
      native_function_id id,
      uint64_t packed,
      std::string_view registeredName,
      std::string_view componentName,
      int32_t &status
    ) noexcept {
        const ecs::entity entity = resolve_alive(id, packed, status);
        if (entity.is_null()) {
            return nullptr;
        }
        const ecs::component_id componentId = component_id_of(registeredName);
        void *component = componentId.is_valid() ? active_world()->get_raw(entity, componentId, true) : nullptr;
        if (component == nullptr) {
            status = fail_entry(id, bindings_error::COMPONENT_MISSING, componentName);
            return nullptr;
        }
        return static_cast<ComponentType *>(component);
    }

    /// <summary>
    /// component_for_read for a component addressed by its registered name.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] const ComponentType *named_component_for_read(
      native_function_id id,
      uint64_t packed,
      std::string_view registeredName,
      std::string_view componentName,
      int32_t &status
    ) noexcept {
        const ecs::entity entity = resolve_alive(id, packed, status);
        if (entity.is_null()) {
            return nullptr;
        }
        const ecs::component_id componentId = component_id_of(registeredName);
        const ecs::world &world = *active_world();
        const void *component = componentId.is_valid() ? world.get_raw(entity, componentId) : nullptr;
        if (component == nullptr) {
            status = fail_entry(id, bindings_error::COMPONENT_MISSING, componentName);
            return nullptr;
        }
        return static_cast<const ComponentType *>(component);
    }

    /// <summary>
    /// A cleared scratch list for entity gathering (main thread only; capacity is kept across calls).
    /// </summary>
    [[nodiscard]] std::vector<ecs::entity> &scratch_entities() noexcept;

    /// <summary>
    /// The structural guard of the active context (world and script runtime).
    /// </summary>
    [[nodiscard]] marshal::structural_guard structural() noexcept;

    /// <summary>
    /// The entity_name_source over the active scene's name component (entries_entity.cpp) that fill_native_table
    /// installs on the script runtime; it keeps the names of the active context's world only.
    /// </summary>
    [[nodiscard]] scripting::entity_name_source &scene_name_source() noexcept;

    /// <summary>
    /// Records NOT_SUPPORTED naming the entry and the missing subsystem.
    /// </summary>
    [[nodiscard]] int32_t unavailable(native_function_id id, std::string_view subsystem) noexcept;

    /// <summary>
    /// A scene-level operation a locked entry could not express as ECS commands (15_bindings.md 3.3): it is
    /// applied through the real scene API as soon as the world is unlocked again (right after the
    /// deferred_commands() flush of query_end, or at the next entry call / begin_frame after a force-close).
    /// ATTACH adopts an entity (a reserved id made alive by the flush, or a reparented one) under 'parent'
    /// (NULL_ENTITY = root) at 'index'; SET_ENABLED toggles the disabled tag and the descendants' inactive tags.
    /// ADOPT_INSTANCE is ATTACH for the root of a prefab copy the scene was told to expect
    /// (scene::expect_adoption): prefab::adopt_deferred first gives the copy fresh guids and its prefab_link
    /// markers; a root that never came alive releases the announcement instead.
    /// </summary>
    struct scene_fixup {
        enum class kind : u8 {
            ATTACH,
            SET_ENABLED,
            ADOPT_INSTANCE
        };

        kind operation = kind::ATTACH;
        ecs::entity entity = {};
        ecs::entity parent = {};
        u32 index = 0xFFFFFFFFu;
        bool keepWorld = false;
        bool enabled = true;
    };

    /// <summary>
    /// Queues a fixup for the next apply_pending_fixups.
    /// </summary>
    void queue_fixup(const scene_fixup &fixup);

    /// <summary>
    /// Applies every queued fixup in order while the world is unlocked (entities dead by then are skipped with
    /// a DEBUG log, a fixup the scene refuses is logged at WARN); does nothing while it is locked. Returns the
    /// number applied. The queue swaps storage with a scratch queue, so neither loses its capacity.
    /// </summary>
    u32 apply_pending_fixups() noexcept;

    /// <summary>
    /// Fixups still waiting for an unlocked world.
    /// </summary>
    [[nodiscard]] usize pending_fixup_count() noexcept;
}

// Opens an int32_t entry: WRONG_THREAD off the main thread.
#define CONJURE_BINDINGS_GUARD_STATUS(id)                                                                   \
    do {                                                                                                    \
        if (!::conjure::bindings::detail::check_main_thread(id)) {                                          \
            return ::conjure::bindings::to_status(::conjure::bindings::bindings_error::WRONG_THREAD);       \
        }                                                                                                   \
    } while (false)

// Opens a uint64_t entry: 0 (NULL_ENTITY) off the main thread.
#define CONJURE_BINDINGS_GUARD_ENTITY(id)                                                                   \
    do {                                                                                                    \
        if (!::conjure::bindings::detail::check_main_thread(id)) {                                          \
            return 0;                                                                                       \
        }                                                                                                   \
    } while (false)
