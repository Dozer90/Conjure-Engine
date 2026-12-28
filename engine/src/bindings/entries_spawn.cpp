#include "bindings/entry_support.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/enum_flags.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/component.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_runtime.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

// entity_spawn (wave 3 GAP-CSHARP 2.3): 'count' entities with up to eight components each in one call, the
// values in place before their ADDED observers run, except a local_transform of scene entities outside a query
// scope: the scene creates it as the identity (its ADDED observers see that) and the given value is set after, as
// entity_create_many and component_set do. The result equals a reference sequence by world_hash:
// - bare (no flags): count x (entity_create, then component_add per component in order), in or out of a query
//   scope. Outside a scope it is one ecs::world::create_entities placement, the transform companions of a
//   local_transform included in the mask (nothing can touch the ids before the call returns); inside one only
//   the requested components are recorded and the scene's observer adds the companions at the flush;
// - SCENE_ENTITIES: entity_create_many(count, parent), then component_set of local_transform when it is among
//   the components, then component_add of every other one.
// Everything is validated before anything is created or bound. Asset references are bound (bind_slot) in a
// staged copy before the create, so observers see bound slots; a slot is permanent and unreferenced, so one
// bound for a spawn that fails later stays, which is harmless. Outside a scope a failure leaves no entity behind:
// a bare request places nothing, a scene request destroys the entities it created again (their ADDED and
// destroyed observers have run by then). Inside one the requests are recorded behind the creates and a failure at
// the flush is logged, as for the reference sequence. 'outEntities' is written only on success.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {

    /// <summary>
    /// The most entities one entity_spawn creates (conjure_spawn_desc::count, Entity.MaxSpawnCount in C#).
    /// </summary>
    constexpr int32_t SPAWN_MAX_COUNT = 65536;

    /// <summary>
    /// The most components one entity_spawn request carries (conjure_spawn_desc::component_count).
    /// </summary>
    constexpr int32_t SPAWN_MAX_COMPONENTS = scripting::QUERY_MAX_COMPONENTS;

    constexpr usize SPAWN_COMPONENT_CAPACITY = static_cast<usize>(SPAWN_MAX_COMPONENTS);

    /// <summary>
    /// The bytes of an assets::asset_ref the binding writes through: the uuid leads and the slot pointer follows
    /// (05_assets.md 2.3, R25).
    /// </summary>
    struct asset_ref_bytes {
        assets::asset_id id = {};
        const assets::asset_slot *slot = nullptr;
    };

    static_assert(std::is_trivially_copyable_v<asset_ref_bytes>);
    static_assert(sizeof(asset_ref_bytes) == sizeof(assets::asset_ref<assets::binary_asset>));
    static_assert(offsetof(asset_ref_bytes, slot) == sizeof(assets::asset_id), "the slot pointer follows the uuid");

    /// <summary>
    /// One validated component of a request.
    /// </summary>
    struct spawn_part {
        ecs::component_id id = {};
        const std::byte *data = nullptr;       // nullptr: the registered default value (always for a tag)
        u32 stride = 0;                        // 0: 'data' is the value of every entity
        u32 size = 0;                          // the component's size, 0 for a tag
    };

    /// <summary>
    /// The validated request: its parts in the caller's order and where local_transform sits among them.
    /// </summary>
    struct spawn_plan {
        std::array<spawn_part, SPAWN_COMPONENT_CAPACITY> parts = {};
        usize partCount = 0;
        usize localTransformIndex = SPAWN_COMPONENT_CAPACITY;    // SPAWN_COMPONENT_CAPACITY: not among them
        u32 count = 0;
        bool sceneEntities = false;

        [[nodiscard]] std::span<const spawn_part> view() const noexcept {
            return std::span<const spawn_part>(parts.data(), partCount);
        }

        [[nodiscard]] bool has_local_transform() const noexcept {
            return localTransformIndex < partCount;
        }
    };

    /// <summary>
    /// Temporary copies for asset bindings and normalised poses. Main-thread only, one buffer per part.
    /// Capacity is kept across calls.
    /// </summary>
    [[nodiscard]] std::array<std::vector<std::byte>, SPAWN_COMPONENT_CAPACITY> &staging() noexcept {
        static std::array<std::vector<std::byte>, SPAWN_COMPONENT_CAPACITY> sBuffers = {};
        return sBuffers;
    }

    /// <summary>
    /// The value of entity 'index' of a part; an empty span for the default value or a tag.
    /// </summary>
    [[nodiscard]] std::span<const std::byte> value_of(const spawn_part &part, u32 index) noexcept {
        if (part.data == nullptr || part.size == 0) {
            return {};
        }
        return std::span<const std::byte>(part.data + static_cast<usize>(part.stride) * index, part.size);
    }

    /// <summary>
    /// Every local transform is checked before assets are bound or ids are reserved. Only a rotation
    /// outside tolerance needs a copy. A broadcast stays a broadcast even when it is normalised.
    /// </summary>
    [[nodiscard]] bool stage_spawn_poses(native_function_id id, spawn_plan &plan, int32_t &status) {
        if (!plan.has_local_transform()) {
            return true;
        }
        spawn_part &part = plan.parts[plan.localTransformIndex];
        if (part.data == nullptr) {
            return true;
        }
        const u32 count = part.stride == 0 ? 1u : plan.count;
        std::vector<std::byte> &buffer = staging()[plan.localTransformIndex];
        bool staged = false;
        for (u32 index = 0; index < count; ++index) {
            // Caller strides need not preserve float alignment.
            conjure_transform value = {};
            std::memcpy(&value, value_of(part, index).data(), sizeof(value));
            conjure_transform scratch = {};
            const auto *pose =
              storable_pose(id, value, scratch, status, static_cast<int32_t>(plan.localTransformIndex));
            if (pose == nullptr) {
                return false;
            }
            if (!staged) {
                if (pose == &value) {
                    continue;
                }
                buffer.resize(static_cast<usize>(count) * part.size);
                for (u32 earlier = 0; earlier < index; ++earlier) {
                    std::byte *to = buffer.data() + static_cast<usize>(earlier) * part.size;
                    std::memcpy(to, value_of(part, earlier).data(), part.size);
                }
                staged = true;
            }
            std::memcpy(buffer.data() + static_cast<usize>(index) * part.size, pose, sizeof(*pose));
        }
        if (staged) {
            part.data = buffer.data();
            part.stride = part.stride == 0 ? 0u : part.size;
        }
        return true;
    }

    /// <summary>
    /// True for a component the scene or the script runtime maintains on every entity it concerns, which no
    /// spawn may set: the hierarchy (parent, the children cache, the depth tags), the inactive tag, the guid,
    /// the prefab components and script_component (scripts go through script_add).
    /// </summary>
    [[nodiscard]] bool maintained(
      const scene::scene_component_ids &ids,
      ecs::component_id id,
      ecs::component_id script
    ) noexcept {
        if (id == ids.parent || id == ids.children || id == ids.inactive || id == ids.guid || id == ids.prefabInstance
          || id == ids.prefabLink || id == script) {
            return true;
        }
        for (const ecs::component_id depth : ids.depth) {
            if (depth.is_valid() && id == depth) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// True for one of the four transform companions the scene adds beside a local_transform.
    /// </summary>
    [[nodiscard]] bool companion(const scene::scene_component_ids &ids, ecs::component_id id) noexcept {
        return id == ids.worldTransform || id == ids.renderWorldTransform || id == ids.transformState
          || id == ids.transformDirty;
    }

    /// <summary>
    /// Validates the descriptor into 'plan'; records the failure and returns false otherwise. Nothing is created
    /// or bound here.
    /// </summary>
    [[nodiscard]] bool validate(
      native_function_id id,
      const conjure_spawn_desc &desc,
      const scene::scene &active,
      spawn_plan &plan,
      int32_t &status
    ) noexcept {
        if (desc.count < 1 || desc.count > SPAWN_MAX_COUNT) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "count must be 1..65536");
            return false;
        }
        if (desc.component_count < 0 || desc.component_count > SPAWN_MAX_COMPONENTS) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "component_count must be 0..8");
            return false;
        }
        if (desc.component_count > 0 && desc.components == nullptr) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "components");
            return false;
        }
        const conjure_spawn_flags flags = static_cast<conjure_spawn_flags>(desc.flags);
        if ((desc.flags & ~static_cast<uint32_t>(conjure_spawn_flags::SCENE_ENTITIES)) != 0) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "flags");
            return false;
        }
        plan.sceneEntities = has_flag(flags, conjure_spawn_flags::SCENE_ENTITIES);
        if (desc.parent != 0 && !plan.sceneEntities) {
            status = fail_entry(id, bindings_error::INVALID_ARGUMENT, "parent needs SCENE_ENTITIES");
            return false;
        }
        plan.count = static_cast<u32>(desc.count);

        const ecs::component_registry &registry = active.world().registry();
        const scene::scene_component_ids &ids = active.ids();
        const ecs::component_id script = registry.id_of<scripting::script_component>();
        for (int32_t index = 0; index < desc.component_count; ++index) {
            const conjure_spawn_component &requested = desc.components[index];
            const ecs::component_id component =
              requested.type_id < ecs::MAX_COMPONENTS ? ecs::component_id{static_cast<u16>(requested.type_id)}
                                                       : ecs::component_id{};
            if (requested.type_id == 0 || !registry.is_registered(component)) {
                status = refuse_component(id, index, "type_id is not a registered component");
                return false;
            }
            for (const spawn_part &earlier : plan.view()) {
                if (earlier.id == component) {
                    status = refuse_component(id, index, "the component is listed twice");
                    return false;
                }
            }
            if (maintained(ids, component, script)) {
                status = refuse_component(id, index, "the scene or the script runtime maintains this component");
                return false;
            }
            const ecs::component_info &info = registry.info(component);
            spawn_part part = {};
            part.id = component;
            if (!info.is_tag()) {
                if (requested.stride != 0 && requested.stride < info.size) {
                    status = refuse_component(id, index, "stride must be 0 or at least the component size");
                    return false;
                }
                if (requested.data != nullptr && !info.is_trivial()) {
                    status = refuse_component(id, index, "a value of a component that is not blittable");
                    return false;
                }
                part.data = static_cast<const std::byte *>(requested.data);
                part.stride = requested.stride;
                part.size = info.size;
            }
            if (component == ids.localTransform) {
                plan.localTransformIndex = plan.partCount;
            }
            plan.parts[plan.partCount] = part;
            ++plan.partCount;
        }
        // The companions are added with every local_transform: given beside one, or on a scene entity, they
        // would be set twice. On a bare entity without one they are ordinary components.
        if (plan.has_local_transform() || plan.sceneEntities) {
            for (usize index = 0; index < plan.partCount; ++index) {
                if (companion(ids, plan.parts[index].id)) {
                    status = refuse_component(
                      id,
                      static_cast<int32_t>(index),
                      "a transform companion is added with local_transform"
                    );
                    return false;
                }
            }
        }
        return stage_spawn_poses(id, plan, status);
    }

    /// <summary>
    /// Binds the asset references of every part with a value: the values are copied to a staging buffer (one for
    /// a broadcast, 'count' for a strided part), each non-null uuid is bound there (one bind_slot per run of
    /// equal uuids in a field) and the part reads from the copy. The caller's memory is never written. Without an
    /// asset manager the references stay unbound.
    /// </summary>
    void stage_asset_refs(spawn_plan &plan, const ecs::component_registry &registry) {
        assets::asset_manager *manager = active_context().assets;
        if (manager == nullptr) {
            return;
        }
        std::array<std::vector<std::byte>, SPAWN_COMPONENT_CAPACITY> &buffers = staging();
        for (usize index = 0; index < plan.partCount; ++index) {
            spawn_part &part = plan.parts[index];
            const ecs::component_info &info = registry.info(part.id);
            if (part.data == nullptr || info.assetRefFieldOffsets.empty()) {
                continue;
            }
            const u32 values = part.stride == 0 ? 1u : plan.count;
            std::vector<std::byte> &buffer = buffers[index];
            buffer.resize(static_cast<usize>(values) * part.size);
            for (u32 value = 0; value < values; ++value) {
                std::byte *copy = buffer.data() + static_cast<usize>(value) * part.size;
                std::memcpy(copy, value_of(part, value).data(), part.size);
            }
            for (const u32 offset : info.assetRefFieldOffsets) {
                if (offset + sizeof(asset_ref_bytes) > part.size) {
                    continue;
                }
                assets::asset_id lastId = {};
                const assets::asset_slot *lastSlot = nullptr;
                for (u32 value = 0; value < values; ++value) {
                    std::byte *field = buffer.data() + static_cast<usize>(value) * part.size + offset;
                    asset_ref_bytes reference = {};
                    std::memcpy(&reference, field, sizeof(reference));
                    if (reference.id.is_null()) {
                        reference.slot = nullptr;
                    } else {
                        if (lastSlot == nullptr || reference.id != lastId) {
                            lastId = reference.id;
                            lastSlot = manager->bind_slot(reference.id);
                        }
                        reference.slot = lastSlot;
                    }
                    std::memcpy(field, &reference, sizeof(reference));
                }
            }
            part.data = buffer.data();
            part.stride = part.stride == 0 ? 0u : part.size;
        }
    }

    /// <summary>
    /// Writes the created ids to the caller's array.
    /// </summary>
    void write_out(std::span<const ecs::entity> created, uint64_t *out) noexcept {
        for (usize index = 0; index < created.size(); ++index) {
            out[index] = marshal::from_entity(created[index]);
        }
    }

    /// <summary>
    /// Bare entities outside a query scope: one placement of every entity with its values, the transform
    /// companions in the mask when local_transform is given (the scene's observer then finds them present).
    /// </summary>
    [[nodiscard]] int32_t spawn_bare(
      native_function_id id,
      const spawn_plan &plan,
      scene::scene &active,
      uint64_t *out
    ) {
        ecs::component_mask mask = {};
        std::array<ecs::component_init, SPAWN_COMPONENT_CAPACITY> inits = {};
        usize initCount = 0;
        for (const spawn_part &part : plan.view()) {
            mask.set(part.id);
            if (part.data != nullptr) {
                inits[initCount] = ecs::component_init{part.id, part.data, part.stride};
                ++initCount;
            }
        }
        if (plan.has_local_transform()) {
            const scene::scene_component_ids &ids = active.ids();
            for (const ecs::component_id added :
              {ids.worldTransform, ids.renderWorldTransform, ids.transformState, ids.transformDirty}) {
                if (added.is_valid()) {
                    mask.set(added);
                }
            }
        }
        std::vector<ecs::entity> &created = scratch_entities();
        created.resize(plan.count);
        const core::result<void> placed = active.world().create_entities(
          mask,
          created,
          std::span<const ecs::component_init>(inits.data(), initCount)
        );
        if (!placed.has_value()) {
            return fail_entry(id, placed.get_error());
        }
        write_out(created, out);
        return static_cast<int32_t>(plan.count);
    }

    /// <summary>
    /// Records every entity of the request in the runtime's deferred buffer behind its create, with its values,
    /// and notes each id as reserved so the component, script and destroy entries take requests on it. Only the
    /// requested components are recorded: the scene's local_transform observer adds the transform companions at
    /// the flush, as it does for the reference sequence, so a later request on a reserved id (removing its
    /// local_transform, setting a companion) has the same effect as on the reference. A scene request without a
    /// local_transform records the identity one before the caller's components (a given one is recorded in the
    /// caller's order with its value; the flush folds each entity into one placement, so the order does not
    /// change the result) and is adopted by an ATTACH fixup at query_end, as entity_create_many does. The ids
    /// reach 'out' only when every create succeeded.
    /// </summary>
    [[nodiscard]] int32_t spawn_deferred(
      native_function_id id,
      const spawn_plan &plan,
      marshal::structural_guard &guard,
      const scene::scene &active,
      ecs::entity parent,
      uint64_t *out
    ) {
        ecs::command_buffer &commands = guard.commands();
        const ecs::component_id localTransform = active.ids().localTransform;
        std::array<ecs::component_id, SPAWN_COMPONENT_CAPACITY + 1> recorded = {};
        usize recordedCount = 0;
        if (plan.sceneEntities && !plan.has_local_transform()) {
            recorded[recordedCount] = localTransform;
            ++recordedCount;
        }
        for (const spawn_part &part : plan.view()) {
            recorded[recordedCount] = part.id;
            ++recordedCount;
        }
        const std::span<const ecs::component_id> recordedIds(recorded.data(), recordedCount);
        std::vector<ecs::entity> &created = scratch_entities();
        for (u32 index = 0; index < plan.count; ++index) {
            const ecs::entity entity = commands.create_entity();
            if (entity.is_null()) {
                // Atomic: a destroy recorded on a reserved id wins over everything recorded on it, so the flush
                // places none of them (their ATTACH fixups then find them dead and are skipped).
                for (const ecs::entity undo : created) {
                    commands.destroy_entity(undo);
                }
                return fail_entry(id, bindings_error::INTERNAL, "entity id space exhausted");
            }
            if (plan.sceneEntities && !plan.has_local_transform()) {
                commands.add_raw(entity, localTransform);
            }
            for (const spawn_part &part : plan.view()) {
                commands.add_raw(entity, part.id, value_of(part, index));
            }
            guard.runtime->note_deferred_reserved(entity, recordedIds);
            if (plan.sceneEntities) {
                scene_fixup fixup = {};
                fixup.operation = scene_fixup::kind::ATTACH;
                fixup.entity = entity;
                fixup.parent = parent;
                fixup.index = scene::APPEND_CHILD;
                queue_fixup(fixup);
            }
            created.push_back(entity);
        }
        write_out(created, out);
        return static_cast<int32_t>(plan.count);
    }

    /// <summary>
    /// Destroys the scene entities a failed spawn created, so the call leaves none behind.
    /// </summary>
    void undo_scene_entities(scene::scene &active, std::span<const ecs::entity> created) noexcept {
        for (const ecs::entity entity : created) {
            if (active.world().is_alive(entity)) {
                const core::result<void> destroyed = active.destroy_now(entity);
                static_cast<void>(destroyed);
            }
        }
    }

    /// <summary>
    /// Scene entities outside a query scope: scene::create_entities under 'parent' (identity local transforms
    /// and their companions), then one command buffer with the caller's local_transform as a set and every
    /// other component as an add, applied in one flush (one move per entity). A failure destroys them all.
    /// </summary>
    [[nodiscard]] int32_t spawn_scene(
      native_function_id id,
      const spawn_plan &plan,
      scene::scene &active,
      ecs::entity parent,
      uint64_t *out
    ) {
        ecs::world &world = active.world();
        std::vector<ecs::entity> &created = scratch_entities();
        created.resize(plan.count);
        const core::result<scene::instantiate_report> report =
          active.create_entities(plan.count, ecs::NULL_ENTITY, parent, created);
        if (!report.has_value()) {
            return fail_entry(id, report.get_error());
        }
        const bool setsTransform = plan.has_local_transform() && plan.parts[plan.localTransformIndex].data != nullptr;
        const bool addsComponents = plan.partCount > (plan.has_local_transform() ? 1u : 0u);
        if (!setsTransform && !addsComponents) {
            write_out(created, out);
            return static_cast<int32_t>(plan.count);
        }
        if (addsComponents) {
            // Every created entity shares one archetype: a target that cannot hold a row fails here, before the
            // flush would skip every move with a WARN.
            ecs::component_mask target = world.mask_of(created.front());
            for (const spawn_part &part : plan.view()) {
                target.set(part.id);
            }
            const core::result<ecs::chunk_layout> layout = ecs::chunk_layout::compute(target, world.registry());
            if (!layout.has_value()) {
                undo_scene_entities(active, created);
                return fail_entry(id, layout.get_error());
            }
        }
        ecs::command_buffer commands(world);
        for (u32 index = 0; index < plan.count; ++index) {
            const ecs::entity entity = created[index];
            for (const spawn_part &part : plan.view()) {
                if (part.id != active.ids().localTransform) {
                    commands.add_raw(entity, part.id, value_of(part, index));
                } else if (part.data != nullptr) {
                    commands.set_raw(entity, part.id, value_of(part, index));
                }
            }
        }
        const ecs::flush_report flushed = world.flush(commands);
        if (flushed.skipped != 0) {
            undo_scene_entities(active, created);
            return fail_entry(id, bindings_error::INTERNAL, "the components could not be added (the log says why)");
        }
        write_out(created, out);
        return static_cast<int32_t>(plan.count);
    }
}

int32_t conjure::bindings::entries::entity_spawn(const conjure_spawn_desc *desc, uint64_t *outEntities) {
    constexpr native_function_id ID = native_function_id::entity_spawn;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (desc == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "desc");
    }
    if (outEntities == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "outEntities");
    }
    if (active_scene() == nullptr) {
        return unavailable(ID, "scene");
    }
    scene::scene &active = *active_scene();
    int32_t status = 0;
    spawn_plan plan = {};
    if (!validate(ID, *desc, active, plan, status)) {
        return status;
    }
    ecs::entity parent = ecs::NULL_ENTITY;
    if (!resolve_parent(ID, desc->parent, parent, status)) {
        return status;
    }
    marshal::structural_guard guard = structural();
    if (guard.deferred() && !guard.can_defer()) {
        return fail_entry(ID, bindings_error::STRUCTURE_LOCKED, "no deferred command buffer");
    }
    stage_asset_refs(plan, active.world().registry());
    if (guard.deferred()) {
        status = spawn_deferred(ID, plan, guard, active, parent, outEntities);
    } else if (plan.sceneEntities) {
        status = spawn_scene(ID, plan, active, parent, outEntities);
    } else {
        status = spawn_bare(ID, plan, active, outEntities);
    }
    auto *runtime = active_context().scripting;
    if (status > 0 && runtime != nullptr && runtime->on_asset_write.is_bound()) {
        for (const auto &part : plan.view()) {
            if (!active.world().registry().info(part.id).assetRefFieldOffsets.empty()) {
                for (i32 row = 0; row < status; ++row) {
                    runtime->on_asset_write(ecs::entity::from_u64(outEntities[row]), part.id, true);
                }
            }
        }
    }
    return status;
}
