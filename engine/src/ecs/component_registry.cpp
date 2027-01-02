#include "conjure/ecs/component_registry.h"

#include "conjure/ecs/component_type_desc.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/log_category.h"
#include "conjure/ecs/serialization.h"
#include "conjure/ecs/world.h"

#include "conjure/core/assert.h"
#include "conjure/core/log.h"
#include "conjure/core/math/math_utils.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_id.h"
#include "conjure/core/uuid.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::ecs;

namespace {
    std::atomic<u32> sNextSerial = 1;

    /// <summary>
    /// The field kind of a dynamic field's type id, or COUNT when the id is not a supported kind.
    /// Dynamic fields are primitives, math types or entity references (01_ecs.md 2.2).
    /// </summary>
    core::reflect::field_kind dynamic_field_kind(core::reflect::type_id type) noexcept {
        using core::reflect::field_kind;
        using core::reflect::type_id_of;
        struct kind_entry {
            core::reflect::type_id id = {};
            field_kind kind = field_kind::COUNT;
        };
        const kind_entry table[] = {
            {type_id_of<bool>(), field_kind::BOOL},
            {type_id_of<i8>(), field_kind::I8},
            {type_id_of<i16>(), field_kind::I16},
            {type_id_of<i32>(), field_kind::I32},
            {type_id_of<i64>(), field_kind::I64},
            {type_id_of<u8>(), field_kind::U8},
            {type_id_of<u16>(), field_kind::U16},
            {type_id_of<u32>(), field_kind::U32},
            {type_id_of<u64>(), field_kind::U64},
            {type_id_of<f32>(), field_kind::F32},
            {type_id_of<f64>(), field_kind::F64},
            {type_id_of<core::string_id>(), field_kind::STRING_ID},
            {type_id_of<core::uuid>(), field_kind::UUID},
            {type_id_of<math::vec2>(), field_kind::VEC2},
            {type_id_of<math::vec3>(), field_kind::VEC3},
            {type_id_of<math::vec4>(), field_kind::VEC4},
            {type_id_of<math::quat>(), field_kind::QUAT},
            {type_id_of<math::mat4>(), field_kind::MAT4},
            {type_id_of<math::transform>(), field_kind::TRANSFORM},
            {type_id_of<entity>(), field_kind::ENTITY},
        };
        for (const kind_entry &entry : table) {
            if (entry.id == type) {
                return entry.kind;
            }
        }
        return field_kind::COUNT;
    }

    u32 dynamic_field_size(core::reflect::field_kind kind) noexcept {
        if (kind == core::reflect::field_kind::ENTITY) {
            return static_cast<u32>(sizeof(entity));
        }
        return core::reflect::kind_size(kind);
    }

    /// <summary>
    /// True when two descriptions list the same fields in the same order: name, type, kind, offset and
    /// size. Two null descriptions match; a null and a non-null one do not.
    /// </summary>
    bool same_fields(const core::reflect::type_info *existing, const core::reflect::type_info *candidate) noexcept {
        if (existing == nullptr || candidate == nullptr) {
            return existing == candidate;
        }
        if (existing->fields.size() != candidate->fields.size()) {
            return false;
        }
        for (usize index = 0; index < existing->fields.size(); ++index) {
            const core::reflect::field_info &left = existing->fields[index];
            const core::reflect::field_info &right = candidate->fields[index];
            if (left.name != right.name || left.type != right.type || left.kind != right.kind ||
              left.offset != right.offset || left.size != right.size) {
                return false;
            }
        }
        return true;
    }

    /// <summary>
    /// The flags of a runtime-described type. One without fields is a tag, which has no value a switch could
    /// keep, so it is never SWITCHABLE.
    /// </summary>
    component_flags dynamic_flags(const dynamic_component_desc &desc) noexcept {
        const component_flags flags = desc.flags | component_flags::DYNAMIC | component_flags::TRIVIAL;
        if (desc.size == 0) {
            return (flags | component_flags::TAG) & ~component_flags::SWITCHABLE;
        }
        return flags;
    }

    /// <summary>
    /// The name of the tag that switches the type 'name' off.
    /// </summary>
    core::string_id off_tag_name(core::string_id name) {
        return core::string_id::intern(name.to_string() + std::string(OFF_TAG_SUFFIX));
    }

    // Typed registration appends the in-memory link after all reflected offsets. A module descriptor
    // cannot supply one. Ordinary reflected fields may still be revised on module reload.
    [[nodiscard]] std::optional<usize> archive_entity_offset(const component_info &info) noexcept {
        if (info.entityFieldOffsets.empty()) {
            return std::nullopt;
        }
        const usize offset = info.entityFieldOffsets.back();
        if (info.reflection != nullptr) {
            for (const auto &field : info.reflection->fields) {
                if (field.offset <= offset && offset - field.offset < field.size) {
                    return std::nullopt;
                }
            }
        }
        return offset;
    }

    bool same_layout(const component_info &existing, const component_info &candidate) noexcept {
        // SWITCHABLE says what may be done with the type; its bytes are the same with and without it.
        const component_flags existingFlags = existing.flags & ~component_flags::SWITCHABLE;
        const component_flags candidateFlags = candidate.flags & ~component_flags::SWITCHABLE;
        if (existing.size != candidate.size || existing.alignment != candidate.alignment ||
          existingFlags != candidateFlags) {
            return false;
        }
        // A runtime-described (C#) type is defined by its fields: the same name and size with reordered,
        // renamed or retyped fields is another layout, which redefine_dynamic replaces.
        const bool bothDynamic =
          has_flag(existing.flags, component_flags::DYNAMIC) && has_flag(candidate.flags, component_flags::DYNAMIC);
        if (bothDynamic && !same_fields(existing.reflection, candidate.reflection)) {
            return false;
        }
        return true;
    }

    /// <summary>
    /// The field of 'type' that takes the value of 'field' of an earlier description; null without one. It does not
    /// look inside a struct field: no [EcsComponent] holds one (LayoutHash.cs refuses it). Allow them, and this must
    /// compare their fields too.
    /// </summary>
    const core::reflect::field_info *field_taking(
      const component_info &type,
      const core::reflect::field_info &field
    ) noexcept {
        if (type.reflection == nullptr) {
            return nullptr;
        }
        const std::vector<core::reflect::field_info> &fields = type.reflection->fields;
        const auto found = std::ranges::find_if(fields, [&field](const core::reflect::field_info &candidate) {
            return candidate.name == field.name && candidate.type == field.type && candidate.kind == field.kind &&
              candidate.size == field.size;
        });
        return found != fields.end() ? &*found : nullptr;
    }

    /// <summary>
    /// True when a component built from either image starts with the same bytes. An empty image is
    /// zero-fill, so it equals an image of zeros.
    /// </summary>
    bool same_starting_values(const std::vector<std::byte> &first, const std::vector<std::byte> &second) noexcept {
        if (first.empty() == second.empty()) {
            return first == second;
        }
        const std::vector<std::byte> &given = first.empty() ? second : first;
        return std::all_of(given.begin(), given.end(), [](std::byte value) {
            return value == std::byte{0};
        });
    }

    /// <summary>
    /// The registry's own copy of a record's starting values, so they are not read from the module's memory
    /// once it has unloaded (code sweep F008). The bytes are copied as they are: an address inside the module
    /// among them would outlive it (component_type_desc.h). Empty for a record without them.
    /// INVALID_ARGUMENT when the record's pointer and size disagree with each other or with the component's
    /// size.
    /// </summary>
    core::result<std::vector<std::byte>> copy_starting_values(const component_type_desc &desc) {
        if ((desc.defaultValue == nullptr) != (desc.defaultValueSize == 0)) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format("component '{}': starting values need both a pointer and a size", desc.name)
            );
        }
        if (desc.defaultValue == nullptr) {
            return std::vector<std::byte>();
        }
        if (desc.defaultValueSize != desc.size) {
            return core::error(
              core::error_code::INVALID_ARGUMENT,
              std::format(
                "component '{}': the size of the starting values ({}) differs from the component size ({})",
                desc.name,
                desc.defaultValueSize,
                desc.size
              )
            );
        }
        return std::vector<std::byte>(desc.defaultValue, desc.defaultValue + desc.defaultValueSize);
    }

    /// <summary>
    /// Copies a description and, recursively, the nested struct and enum descriptions its fields point
    /// at, so nothing in the copy refers to memory the describing module owns. Descriptions cannot
    /// contain themselves by value, so the recursion is finite.
    /// </summary>
    const core::reflect::type_info *deep_copy_type(
      const core::reflect::type_info &source,
      std::vector<std::unique_ptr<core::reflect::type_info>> &types,
      std::vector<std::unique_ptr<core::reflect::enum_info>> &enums
    ) {
        std::unique_ptr<core::reflect::type_info> copy = std::make_unique<core::reflect::type_info>(source);
        for (core::reflect::field_info &field : copy->fields) {
            if (field.structType != nullptr) {
                field.structType = deep_copy_type(*field.structType, types, enums);
            }
            if (field.enumType != nullptr) {
                enums.push_back(std::make_unique<core::reflect::enum_info>(*field.enumType));
                field.enumType = enums.back().get();
            }
        }
        types.push_back(std::move(copy));
        return types.back().get();
    }

    /// <summary>
    /// Recursively records the entity and asset-reference field offsets of a description and rejects
    /// field kinds the serializer cannot handle.
    /// </summary>
    core::result<void> walk_fields(const core::reflect::type_info &type, u32 baseOffset, component_info &info) {
        using core::reflect::field_kind;
        for (const core::reflect::field_info &field : type.fields) {
            const u32 offset = baseOffset + field.offset;
            const field_kind kind = field.value_kind();
            const u32 elementSize = field.is_array() ? field.element_size() : field.size;
            const u32 elementCount = field.is_array() ? field.arrayCount : 1u;
            if (field.is_array() && field.elementKind == field_kind::ARRAY) {
                return core::make_error(ecs_error::UNSUPPORTED_FIELD, "field '" + field.name + "': nested arrays");
            }

            for (u32 element = 0; element < elementCount; ++element) {
                const u32 elementOffset = offset + element * elementSize;
                switch (kind) {
                    case field_kind::ENTITY:
                        if (elementSize != sizeof(entity)) {
                            return core::make_error(
                              ecs_error::UNSUPPORTED_FIELD,
                              "field '" + field.name + "': ENTITY fields must be ecs::entity (8 bytes)"
                            );
                        }
                        info.entityFieldOffsets.push_back(elementOffset);
                        break;
                    case field_kind::ASSET_REF:
                        if (elementSize < sizeof(core::uuid)) {
                            return core::make_error(
                              ecs_error::UNSUPPORTED_FIELD,
                              "field '" + field.name + "': ASSET_REF fields must start with a uuid"
                            );
                        }
                        info.assetRefFieldOffsets.push_back(elementOffset);
                        break;
                    case field_kind::STRUCT:
                        if (field.structType == nullptr) {
                            return core::make_error(
                              ecs_error::UNSUPPORTED_FIELD,
                              "field '" + field.name + "': nested struct without a description"
                            );
                        }
                        CONJURE_TRY(walk_fields(*field.structType, elementOffset, info));
                        break;
                    case field_kind::ENUM:
                        if (field.enumType == nullptr) {
                            return core::make_error(
                              ecs_error::UNSUPPORTED_FIELD,
                              "field '" + field.name + "': enum without a description"
                            );
                        }
                        break;
                    case field_kind::ARRAY:
                    case field_kind::COUNT:
                        return core::make_error(
                          ecs_error::UNSUPPORTED_FIELD,
                          "field '" + field.name + "': unknown kind"
                        );
                    default:
                        break;
                }
            }
        }
        return core::result<void>::success();
    }
}

/*===========================================================================*/
/*===========================================================================*/
// registry_read_scope and registry_redefinition_scope

registry_read_scope::registry_read_scope(const component_registry &registry) :
    mRegistry(&registry) {
    registry.open_read_scope();
}

registry_read_scope::~registry_read_scope() {
    mRegistry->close_read_scope();
}

registry_redefinition_scope::registry_redefinition_scope(const component_registry &registry) noexcept :
    mRegistry(&registry) {}

registry_redefinition_scope::~registry_redefinition_scope() {
    release();
}

registry_redefinition_scope::registry_redefinition_scope(registry_redefinition_scope &&other) noexcept :
    mRegistry(other.mRegistry) {
    other.mRegistry = nullptr;
}

registry_redefinition_scope &registry_redefinition_scope::operator=(registry_redefinition_scope &&other) noexcept {
    if (this != &other) {
        release();
        mRegistry = other.mRegistry;
        other.mRegistry = nullptr;
    }
    return *this;
}

void registry_redefinition_scope::release() noexcept {
    if (mRegistry == nullptr) {
        return;
    }
    mRegistry->release_redefinition();
    mRegistry = nullptr;
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

component_registry::component_registry() :
    mSerial(sNextSerial.fetch_add(1, std::memory_order_relaxed)) {
    mTypes.reserve(MAX_COMPONENTS);

    // Id 0 preserves unknown component data across a load/save round trip (01_ecs.md D11).
    component_info unresolved = {};
    unresolved.name = core::string_id(UNRESOLVED_COMPONENTS_NAME);
    unresolved.size = static_cast<u32>(sizeof(unresolved_components));
    unresolved.alignment = static_cast<u32>(alignof(unresolved_components));
    unresolved.flags = component_flags::EDITOR_HIDDEN;
    unresolved.ops = make_component_ops<unresolved_components>();
    unresolved.serializer.writeJson = &detail::write_unresolved_components;
    unresolved.serializer.readJson = &detail::read_unresolved_components;
    const core::result<component_id> registered = register_info(std::move(unresolved));
    CONJURE_ASSERT(registered.has_value() && registered.value().value == 0, "unresolved_components must be id 0");
}

component_registry::~component_registry() {
    CONJURE_ASSERT(mWorlds.empty(), "component_registry destroyed while {} world(s) still use it", mWorlds.size());
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<component_id> component_registry::register_described(const component_type_desc &desc) {
    return register_described(desc, "Plugin");
}

core::result<component_id> component_registry::register_described(
  const component_type_desc &desc,
  std::string_view menuGroup
) {
    if (desc.name == nullptr) {
        return core::error(core::error_code::INVALID_ARGUMENT, "component_type_desc has no name");
    }
    component_info info = {};
    info.name = core::string_id(std::string_view(desc.name));
    info.menuGroup = core::string_id::intern(menuGroup.empty() ? "Plugin" : menuGroup);
    info.size = desc.size;
    info.alignment = desc.alignment;
    info.flags = desc.flags;
    info.ops = desc.ops;
    info.serializer = desc.serializer;
    CONJURE_TRY_ASSIGN(info.defaultValue, copy_starting_values(desc));

    // The module may unload: the registry keeps a private deep copy of the description. The copy is
    // owned locally until registration succeeds so a refused type leaves nothing behind.
    std::vector<std::unique_ptr<core::reflect::type_info>> copiedTypes = {};
    std::vector<std::unique_ptr<core::reflect::enum_info>> copiedEnums = {};
    if (desc.reflection != nullptr) {
        info.reflection = deep_copy_type(*desc.reflection, copiedTypes, copiedEnums);
    }
    const core::result<component_id> registered = register_info(std::move(info));
    if (!registered.has_value()) {
        return registered.get_error();
    }
    if (desc.reflection != nullptr && this->info(registered.value()).reflection == copiedTypes.back().get()) {
        // A re-registration of a known name returns the existing id and keeps its own description.
        const std::scoped_lock lock(mMutex);
        for (std::unique_ptr<core::reflect::type_info> &copy : copiedTypes) {
            mDynamicTypes.push_back(std::move(copy));
        }
        for (std::unique_ptr<core::reflect::enum_info> &copy : copiedEnums) {
            mDynamicEnums.push_back(std::move(copy));
        }
    }
    return registered.value();
}

core::result<component_id> component_registry::register_dynamic(const dynamic_component_desc &desc) {
    if (desc.name.is_null()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "dynamic component has no name");
    }
    if (desc.alignment == 0 || desc.alignment > 16 || !math::is_power_of_two(desc.alignment)) {
        return core::make_error(ecs_error::BAD_ALIGNMENT, "dynamic component alignment must be 1, 2, 4, 8 or 16");
    }
    if (desc.size > MAX_COMPONENT_SIZE) {
        return core::make_error(ecs_error::COMPONENT_TOO_LARGE, "dynamic component exceeds MAX_COMPONENT_SIZE");
    }
    if (!desc.defaultValue.empty() && desc.defaultValue.size() != desc.size) {
        return core::error(core::error_code::INVALID_ARGUMENT, "dynamic default value size differs from the type size");
    }
    CONJURE_TRY_ASSIGN(std::unique_ptr<core::reflect::type_info> type, build_dynamic_type(desc));

    component_info info = {};
    info.name = desc.name;
    info.size = desc.size;
    info.alignment = desc.alignment;
    info.flags = dynamic_flags(desc);
    // Beside "Scripts", the group of the classes an entity can run.
    info.menuGroup = core::string_id::intern("C# Components");
    info.reflection = type.get();
    info.defaultValue.assign(desc.defaultValue.begin(), desc.defaultValue.end());
    const core::result<component_id> registered = register_info(std::move(info));
    if (!registered.has_value()) {
        return registered.get_error();
    }
    if (this->info(registered.value()).reflection == type.get()) {
        // A re-registration of a known name returns the existing id and keeps its own description.
        const std::scoped_lock lock(mMutex);
        mDynamicTypes.push_back(std::move(type));
    }
    return registered.value();
}

core::result<void> component_registry::redefine_dynamic(component_id id, const dynamic_component_desc &desc) {
    if (!is_registered(id) || !has_flag(info(id).flags, component_flags::DYNAMIC)) {
        return core::make_error(ecs_error::UNKNOWN_COMPONENT, "redefine_dynamic needs a registered dynamic component");
    }
    if (!desc.name.is_null() && desc.name != info(id).name) {
        return core::make_error(ecs_error::NAME_CONFLICT, "redefine_dynamic cannot rename a component");
    }
    if (desc.alignment == 0 || desc.alignment > 16 || !math::is_power_of_two(desc.alignment)) {
        return core::make_error(ecs_error::BAD_ALIGNMENT, "dynamic component alignment must be 1, 2, 4, 8 or 16");
    }
    if (desc.size > MAX_COMPONENT_SIZE) {
        return core::make_error(ecs_error::COMPONENT_TOO_LARGE, "dynamic component exceeds MAX_COMPONENT_SIZE");
    }
    if (!desc.defaultValue.empty() && desc.defaultValue.size() != desc.size) {
        return core::error(core::error_code::INVALID_ARGUMENT, "dynamic default value size differs from the type size");
    }
    // Everything that can fail on the description alone is settled before the registry is checked for
    // quiescence, so the check and the swap below sit together under one lock.
    CONJURE_TRY_ASSIGN(std::unique_ptr<core::reflect::type_info> type, build_dynamic_type(desc));

    component_info replacement = {};
    replacement.id = id;
    replacement.name = info(id).name;
    replacement.menuGroup = info(id).menuGroup;
    replacement.size = desc.size;
    replacement.alignment = desc.alignment;
    replacement.flags = dynamic_flags(desc);
    replacement.offTag = info(id).offTag;
    replacement.reflection = type.get();
    replacement.defaultValue.assign(desc.defaultValue.begin(), desc.defaultValue.end());
    CONJURE_TRY(validate_layout(replacement));
    CONJURE_TRY(collect_field_offsets(replacement));

    std::vector<world *> worlds = {};
    component_id newTag = {};
    {
        const std::scoped_lock lock(mMutex);
        // The quiescent point (01_ecs.md 2.2): every world is unlocked and owned by this thread, so no
        // structural call can add an instance between the check below and the swap (structural calls run
        // on the owner thread), no stage is reading the description through a locked world, and no
        // off-thread reader holds a registry_read_scope (a new one waits for this lock, so it reads the
        // replacement).
        if (!is_quiescent_locked()) {
            return core::make_error(
              ecs_error::REGISTRY_BUSY,
              "redefine_dynamic needs every world unlocked and owned by the calling thread and no open reader"
            );
        }
        if (has_instances_locked(id)) {
            return core::make_error(
              ecs_error::COMPONENT_IN_USE,
              "redefine_dynamic while instances exist; remove_from_all first"
            );
        }
        CONJURE_TRY(check_off_tag_room(replacement, count()));
        // The superseded description stays in mDynamicTypes: readers that kept its address (archives,
        // inspector caches, script mirrors) must not dangle.
        mDynamicTypes.push_back(std::move(type));
        mTypes[id.value] = std::move(replacement);
        newTag = add_missing_off_tag(id);
        worlds = mWorlds;
    }
    // Empty archetypes that still carry the old layout must be laid out again before reuse; each world is
    // owned by this thread and unlocked, as checked above.
    for (world *target : worlds) {
        target->relayout_archetypes(id);
    }
    // A world locked during the work means another thread began iterating while the description was being
    // replaced: the caller broke the quiescent contract, and that reader may have seen a torn description.
    for (const world *target : worlds) {
        if (target->is_locked()) {
            CONJURE_ASSERT(
              false,
              "redefine_dynamic: a world was locked for iteration while component {} changed",
              id.value
            );
            CONJURE_LOG_ERROR(LOG_ECS, "component {} was redefined while a world was being iterated", id.value);
            break;
        }
    }
    if (newTag.is_valid()) {
        mOnRegistered.emit(mTypes[newTag.value]);
    }
    mOnRedefined.emit(mTypes[id.value]);
    return core::result<void>::success();
}

core::result<void> component_registry::rebind_ops(component_id id, const component_type_desc &desc) {
    if (!is_registered(id) || id.value == 0 || has_flag(info(id).flags, component_flags::DYNAMIC)) {
        return core::make_error(
          ecs_error::UNKNOWN_COMPONENT,
          "rebind_ops needs a registered type that is neither dynamic nor unresolved_components"
        );
    }
    const component_info &current = info(id);
    if (desc.name == nullptr || core::string_id(std::string_view(desc.name)) != current.name) {
        return core::make_error(ecs_error::NAME_CONFLICT, "rebind_ops cannot rename a component");
    }

    component_info replacement = {};
    replacement.id = id;
    replacement.name = current.name;
    replacement.menuGroup = current.menuGroup;
    replacement.menuTitle = current.menuTitle;
    replacement.size = desc.size;
    replacement.alignment = desc.alignment;
    replacement.flags = desc.flags;
    replacement.offTag = current.offTag;
    replacement.switches = current.switches;
    replacement.ops = desc.ops;
    replacement.serializer = desc.serializer;
    // The starting values come with the code: a module rebuilt with other member initialisers starts new
    // components from them after its reload (code sweep F008).
    CONJURE_TRY_ASSIGN(replacement.defaultValue, copy_starting_values(desc));
    if (!same_layout(current, replacement)) {
        return core::make_error(
          ecs_error::NAME_CONFLICT,
          "component '" + current.name.to_string() + "' cannot be rebound to a different layout"
        );
    }
    // Everything that can fail on the description alone is settled before the quiescent check, so the check
    // and the swap sit together under one lock (as in redefine_dynamic).
    std::vector<std::unique_ptr<core::reflect::type_info>> copiedTypes = {};
    std::vector<std::unique_ptr<core::reflect::enum_info>> copiedEnums = {};
    if (desc.reflection != nullptr) {
        replacement.reflection = deep_copy_type(*desc.reflection, copiedTypes, copiedEnums);
    }
    CONJURE_TRY(validate_layout(replacement));
    CONJURE_TRY(collect_field_offsets(replacement));

    if (archive_entity_offset(current)) {
        return core::make_error(ecs_error::NAME_CONFLICT,
          "component '{}': rebinding would change its entity offsets", current.name.view());
    }
    const bool switchLost = current.is_switchable() && !replacement.is_switchable();
    std::vector<world *> worlds = {};
    component_id newTag = {};
    {
        const std::scoped_lock lock(mMutex);
        if (!is_quiescent_locked()) {
            return core::make_error(
              ecs_error::REGISTRY_BUSY,
              "rebind_ops needs every world unlocked and owned by the calling thread and no open reader"
            );
        }
        // The instances of an unavailable type that is not trivial were made without its code (worlds refuse
        // them, so none should exist); trivial bytes, such as the columns a module reload keeps, need none.
        if (mUnavailable.test(id) && !replacement.is_trivial() && has_instances_locked(id)) {
            return core::make_error(
              ecs_error::COMPONENT_IN_USE,
              "rebind_ops of an unavailable, non-trivial type while instances exist; remove_from_all first"
            );
        }
        CONJURE_TRY(check_off_tag_room(replacement, count()));
        // The superseded description stays alive: archives and inspector caches may still point at it.
        for (std::unique_ptr<core::reflect::type_info> &copy : copiedTypes) {
            mDynamicTypes.push_back(std::move(copy));
        }
        for (std::unique_ptr<core::reflect::enum_info> &copy : copiedEnums) {
            mDynamicEnums.push_back(std::move(copy));
        }
        mTypes[id.value] = std::move(replacement);
        newTag = add_missing_off_tag(id);
        if (mUnavailable.test(id)) {
            mUnavailable.clear(id);
            mUnavailableCount.fetch_sub(1, std::memory_order_release);
        }
        if (switchLost) {
            worlds = mWorlds;
        }
    }
    // A type that lost its switch is on everywhere: an entity left off could not be switched on again. The
    // worlds are unlocked and owned by this thread, as checked above.
    for (world *target : worlds) {
        const core::result<void> switchedOn = target->remove_from_all(mTypes[id.value].offTag);
        if (!switchedOn.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_ECS,
              "component '{}' can no longer be switched, but stays off on some entities of world '{}': {}",
              mTypes[id.value].name,
              target->name(),
              switchedOn.get_error().message()
            );
        }
    }
    if (newTag.is_valid()) {
        mOnRegistered.emit(mTypes[newTag.value]);
    }
    CONJURE_LOG_DEBUG(LOG_ECS, "component '{}' (id {}) rebound to new code", mTypes[id.value].name, id.value);
    mOnRedefined.emit(mTypes[id.value]);
    return core::result<void>::success();
}

core::result<void> component_registry::detach_ops(component_id id) {
    if (!is_registered(id) || id.value == 0 || has_flag(info(id).flags, component_flags::DYNAMIC)) {
        return core::make_error(
          ecs_error::UNKNOWN_COMPONENT,
          "detach_ops needs a registered type that is neither dynamic nor unresolved_components"
        );
    }
    const std::scoped_lock lock(mMutex);
    if (mUnavailable.test(id)) {
        return core::result<void>::success();
    }
    if (!is_quiescent_locked()) {
        return core::make_error(
          ecs_error::REGISTRY_BUSY,
          "detach_ops needs every world unlocked and owned by the calling thread and no open reader"
        );
    }
    component_info &target = mTypes[id.value];
    if (!target.is_trivial() && has_instances_locked(id)) {
        return core::make_error(
          ecs_error::COMPONENT_IN_USE,
          "detach_ops while instances of a non-trivial type exist; remove_from_all first"
        );
    }
    target.ops = {};
    target.serializer = {};
    mUnavailable.set(id);
    mUnavailableCount.fetch_add(1, std::memory_order_release);
    return core::result<void>::success();
}

bool component_registry::is_available(component_id id) const {
    if (!is_registered(id)) {
        return false;
    }
    if (mUnavailableCount.load(std::memory_order_acquire) == 0) {
        return true;
    }
    const std::scoped_lock lock(mMutex);
    return !mUnavailable.test(id);
}

component_id component_registry::first_unavailable(const component_mask &mask) const {
    if (mUnavailableCount.load(std::memory_order_acquire) == 0) {
        return component_id{};
    }
    const std::scoped_lock lock(mMutex);
    if (!mask.contains_any(mUnavailable)) {
        return component_id{};
    }
    const u32 registered = count();
    for (u32 index = 1; index < registered; ++index) {
        const component_id candidate{static_cast<u16>(index)};
        if (mask.test(candidate) && mUnavailable.test(candidate)) {
            return candidate;
        }
    }
    return component_id{};
}

component_mask component_registry::tidied(const component_mask &mask) const noexcept {
    component_mask result = mask;
    mask.for_each_set([&](component_id id) {
        if (!is_registered(id)) {
            return;
        }
        const component_id switched = info(id).switches;
        if (switched.is_valid() && !(mask.test(switched) && info(switched).is_switchable())) {
            result.clear(id);
        }
    });
    return result;
}

component_mask component_registry::active_mask(const component_mask &mask) const noexcept {
    component_mask result = mask;
    mask.for_each_set([&](component_id id) {
        if (is_registered(id) && info(id).switches.is_valid()) {
            result.clear(info(id).switches);
        }
    });
    return result;
}

component_id component_registry::find(core::string_id name) const noexcept {
    const std::scoped_lock lock(mMutex);
    const auto found = mByName.find(name);
    if (found == mByName.end()) {
        return component_id{};
    }
    return found->second;
}

const component_info &component_registry::info(component_id id) const noexcept {
    // Through data(), as types() reads: a checked build's operator[] also reads the vector's end, which a registration
    // on another thread moves.
    const component_info *const registered = mTypes.data();
    if (!is_registered(id)) {
        CONJURE_ASSERT(false, "component_registry::info with an unregistered id {}", id.value);
        return registered[0];
    }
    return registered[id.value];
}

std::span<const component_info> component_registry::types() const noexcept {
    return std::span<const component_info>(mTypes.data(), count());
}

bool component_registry::has_instances(component_id id) const {
    if (!is_registered(id)) {
        return false;
    }
    const std::scoped_lock lock(mMutex);
    return has_instances_locked(id);
}

bool component_registry::is_quiescent() const {
    const std::scoped_lock lock(mMutex);
    return is_quiescent_locked();
}

core::result<registry_redefinition_scope> component_registry::hold_for_redefinition() const {
    const std::scoped_lock lock(mMutex);
    if (mRedefinitionHolder != std::thread::id()) {
        return core::make_error(ecs_error::REGISTRY_BUSY, "a redefinition of this registry is already held");
    }
    if (!is_quiescent_locked()) {
        return core::make_error(
          ecs_error::REGISTRY_BUSY,
          "hold_for_redefinition needs every world unlocked and owned by the calling thread and no open reader"
        );
    }
    mRedefinitionHolder = std::this_thread::get_id();
    return registry_redefinition_scope(*this);
}

bool component_registry::holds_redefinition() const {
    const std::scoped_lock lock(mMutex);
    return mRedefinitionHolder == std::this_thread::get_id();
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

core::result<component_id> component_registry::register_info(
  component_info info, std::optional<usize> archiveEntityOffset
) {
    if (info.name.is_null()) {
        return core::error(core::error_code::INVALID_ARGUMENT, "component has no name");
    }
    CONJURE_TRY(validate_layout(info));
    CONJURE_TRY(collect_field_offsets(info));
    if (archiveEntityOffset) {
        const usize offset = *archiveEntityOffset;
        if (offset > info.size || sizeof(entity) > info.size - offset) {
            return core::make_error(core::error_code::INVALID_ARGUMENT,
              "component '{}': archive entity is outside the component", info.name.view());
        }
        if (info.alignment < alignof(entity) || offset % alignof(entity) != 0) {
            return core::make_error(core::error_code::INVALID_ARGUMENT,
              "component '{}': archive entity is misaligned", info.name.view());
        }
        if (info.reflection != nullptr) {
            for (const auto &field : info.reflection->fields) {
                if (field.offset < offset + sizeof(entity) && offset < static_cast<usize>(field.offset) + field.size) {
                    return core::make_error(core::error_code::INVALID_ARGUMENT,
                      "component '{}': archive entity overlaps field '{}'", info.name.view(), field.name);
                }
            }
        }
        info.entityFieldOffsets.push_back(static_cast<u32>(offset));
    }

    const component_info *registered = nullptr;
    component_id created = {};
    component_id offTag = {};
    component_id known = {};
    bool otherStartingValues = false;
    {
        const std::scoped_lock lock(mMutex);
        const auto existing = mByName.find(info.name);
        if (existing != mByName.end()) {
            const component_info &current = mTypes[existing->second.value];
            if (!same_layout(current, info) || archive_entity_offset(current) != archiveEntityOffset) {
                return core::make_error(
                  ecs_error::NAME_CONFLICT,
                  "component '" + info.name.to_string() + "' is already registered with a different layout"
                );
            }
            known = existing->second;
            otherStartingValues = !same_starting_values(current.defaultValue, info.defaultValue);
        } else {
            const u32 count = mCount.load(std::memory_order_relaxed);
            if (count >= MAX_COMPONENTS) {
                return core::make_error(ecs_error::COMPONENT_LIMIT_REACHED, "MAX_COMPONENTS types are registered");
            }
            CONJURE_TRY(check_off_tag_room(info, count + 1));
            created = component_id{static_cast<u16>(count)};
            info.id = created;
            mTypes.push_back(std::move(info));
            registered = &mTypes.back();
            mByName.emplace(registered->name, registered->id);
            // One store publishes the type and its off tag, so no reader sees the one without the other.
            const u32 added = registered->is_switchable() ? 2 : 1;
            if (added == 2) {
                push_off_tag(mTypes.back());
            }
            offTag = registered->offTag;
            mCount.store(count + added, std::memory_order_release);
        }
    }
    if (known.is_valid()) {
        if (otherStartingValues) {
            // The registered type keeps its starting values, like its code. The caller's own code builds the
            // component with others, so the difference is said once instead of being dropped (code sweep
            // F008); rebind_ops and redefine_dynamic are how a type takes new ones.
            CONJURE_LOG_WARN(
              LOG_ECS,
              "component '{}' is registered again with other starting values; it keeps the ones it has. Every "
              "binary that registers the component should give its members the same initialisers",
              info.name
            );
        }
        return known;
    }

    CONJURE_LOG_TRACE(LOG_ECS, "registered component '{}' as id {}", registered->name, registered->id.value);
    mOnRegistered.emit(*registered);
    if (offTag.is_valid()) {
        mOnRegistered.emit(mTypes[offTag.value]);
    }
    return created;
}

core::result<void> component_registry::check_off_tag_room(const component_info &info, u32 firstFreeId) const {
    if (!info.is_switchable() || info.offTag.is_valid()) {
        return core::result<void>::success();
    }
    if (firstFreeId >= MAX_COMPONENTS) {
        return core::make_error(
          ecs_error::COMPONENT_LIMIT_REACHED,
          "component '" + info.name.to_string() + "' can be switched off, which takes a second id, and none is left"
        );
    }
    const core::string_id tagName = off_tag_name(info.name);
    if (mByName.contains(tagName)) {
        return core::make_error(
          ecs_error::NAME_CONFLICT,
          "component '" + tagName.to_string() + "' is registered, but the registry needs that name for itself"
        );
    }
    return core::result<void>::success();
}

void component_registry::push_off_tag(component_info &type) {
    component_info tag = {};
    tag.id = component_id{static_cast<u16>(mTypes.size())};
    tag.name = off_tag_name(type.name);
    tag.flags = component_flags::TAG | component_flags::TRIVIAL | component_flags::EDITOR_HIDDEN;
    tag.switches = type.id;
    type.offTag = tag.id;
    mByName.emplace(tag.name, tag.id);
    // mTypes is reserved to MAX_COMPONENTS, so 'type', which lives in it, stays where it is.
    mTypes.push_back(std::move(tag));
}

component_id component_registry::add_missing_off_tag(component_id id) {
    component_info &type = mTypes[id.value];
    if (!type.is_switchable() || type.offTag.is_valid()) {
        return component_id{};
    }
    push_off_tag(type);
    mCount.store(static_cast<u32>(mTypes.size()), std::memory_order_release);
    return type.offTag;
}

core::result<void> component_registry::validate_layout(const component_info &info) const {
    if (info.size > MAX_COMPONENT_SIZE) {
        return core::make_error(
          ecs_error::COMPONENT_TOO_LARGE,
          "component '" + info.name.to_string() + "' exceeds 4096 bytes"
        );
    }
    if (info.alignment == 0 || info.alignment > MAX_COMPONENT_ALIGNMENT || !math::is_power_of_two(info.alignment)) {
        return core::make_error(
          ecs_error::BAD_ALIGNMENT,
          "component '" + info.name.to_string() + "' has a bad alignment"
        );
    }
    if (!info.is_trivial() && info.alignment > 16) {
        // Archive payloads live in std::vector<std::byte> storage, which only guarantees 16 bytes.
        return core::make_error(
          ecs_error::BAD_ALIGNMENT,
          "non-trivial components must not need more than 16 byte alignment"
        );
    }
    if (info.is_tag() && info.size != 0) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "component '" + info.name.to_string() + "': a TAG component must have size 0"
        );
    }
    if (!info.is_tag() && info.size == 0) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "component '" + info.name.to_string() + "': a component with size 0 must be a TAG"
        );
    }
    if (info.is_switchable() && (info.is_tag() || info.is_transient())) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "component '" + info.name.to_string() + "': a TAG or TRANSIENT component cannot be SWITCHABLE"
        );
    }
    if (!info.defaultValue.empty() && info.defaultValue.size() != info.size) {
        return core::error(core::error_code::INVALID_ARGUMENT, "default value size differs from the component size");
    }
    if (!info.defaultValue.empty() && info.ops.constructDefault != nullptr) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          "component '" + info.name.to_string() +
            "' has starting values and a constructDefault hook; the hook builds the component, so the values "
            "would never be used"
        );
    }

    const bool hasCustomHooks = info.serializer.writeJson != nullptr && info.serializer.readJson != nullptr;
    if (info.reflection == nullptr && !info.is_tag() && !info.is_transient() && !hasCustomHooks) {
        return core::make_error(
          ecs_error::UNSUPPORTED_FIELD,
          "component '" + info.name.to_string() + "' has no reflection description and no serializer hooks"
        );
    }
    if (info.reflection != nullptr && !info.is_tag() && info.reflection->size != info.size) {
        return core::make_error(
          ecs_error::UNSUPPORTED_FIELD,
          "component '" + info.name.to_string() + "': reflection size differs from the component size"
        );
    }
    return core::result<void>::success();
}

core::result<void> component_registry::collect_field_offsets(component_info &info) const {
    info.entityFieldOffsets.clear();
    info.assetRefFieldOffsets.clear();
    if (info.reflection == nullptr) {
        return core::result<void>::success();
    }
    const core::result<void> walked = walk_fields(*info.reflection, 0, info);
    if (!walked.has_value()) {
        if (info.is_transient()) {
            // Never serialised: the description is informational only.
            info.entityFieldOffsets.clear();
            info.assetRefFieldOffsets.clear();
            return core::result<void>::success();
        }
        return core::make_error(
          ecs_error::UNSUPPORTED_FIELD,
          "component '" + info.name.to_string() + "': " + walked.get_error().message()
        );
    }
    return core::result<void>::success();
}

core::result<std::unique_ptr<core::reflect::type_info>> component_registry::build_dynamic_type(
  const dynamic_component_desc &desc
) const {
    std::vector<core::reflect::field_info> fields = {};
    fields.reserve(desc.fields.size());
    for (const dynamic_field_desc &field : desc.fields) {
        const core::reflect::field_kind kind = dynamic_field_kind(field.type);
        if (kind == core::reflect::field_kind::COUNT) {
            return core::make_error(
              ecs_error::UNSUPPORTED_FIELD,
              "dynamic field '" + field.name.to_string() + "' has an unsupported type"
            );
        }
        core::reflect::field_info described = {};
        described.name = field.name.to_string();
        described.type = field.type;
        described.kind = kind;
        described.offset = field.offset;
        described.size = dynamic_field_size(kind);
        fields.push_back(std::move(described));
    }

    core::result<core::reflect::type_info> built =
      core::reflect::build_type_info(desc.name.to_string(), desc.size, desc.alignment, fields);
    if (!built.has_value()) {
        return core::make_error(ecs_error::UNSUPPORTED_FIELD, built.get_error().message());
    }
    return std::make_unique<core::reflect::type_info>(std::move(built).value());
}

void component_registry::attach_world(world *target) const {
    const std::scoped_lock lock(mMutex);
    mWorlds.push_back(target);
}

void component_registry::detach_world(world *target) const {
    const std::scoped_lock lock(mMutex);
    std::erase(mWorlds, target);
}

bool component_registry::is_quiescent_locked() const {
    const std::thread::id caller = std::this_thread::get_id();
    // An off-thread reader (an asset loader decoding scene JSON) holds component_info references the swap
    // would invalidate; a redefinition held by another thread is that thread's to make.
    if (mReadScopes > 0) {
        return false;
    }
    if (mRedefinitionHolder != std::thread::id() && mRedefinitionHolder != caller) {
        return false;
    }
    for (const world *target : mWorlds) {
        if (target->is_locked() || target->owner_thread() != caller) {
            return false;
        }
    }
    return true;
}

bool component_registry::has_instances_locked(component_id id) const {
    for (const world *target : mWorlds) {
        if (target->instance_count(id) > 0) {
            return true;
        }
    }
    return false;
}

void component_registry::open_read_scope() const {
    std::unique_lock lock(mMutex);
    // A reader on the holding thread does not wait for itself; it counts like any other, so a redefinition
    // on that thread is refused while it reads.
    const std::thread::id caller = std::this_thread::get_id();
    mRedefinitionEnded.wait(lock, [this, caller]() {
        return mRedefinitionHolder == std::thread::id() || mRedefinitionHolder == caller;
    });
    ++mReadScopes;
}

void component_registry::close_read_scope() const {
    const std::scoped_lock lock(mMutex);
    CONJURE_ASSERT(mReadScopes > 0, "component_registry: a read scope closed more often than opened");
    if (mReadScopes > 0) {
        --mReadScopes;
    }
}

void component_registry::release_redefinition() const noexcept {
    {
        const std::scoped_lock lock(mMutex);
        mRedefinitionHolder = std::thread::id();
    }
    mRedefinitionEnded.notify_all();
}


/*===========================================================================*/
/*===========================================================================*/
// Values across a redefinition

std::vector<std::string> conjure::ecs::dropped_fields(const core::reflect::type_info &from, const component_info &to) {
    std::vector<std::string> names = {};
    for (const core::reflect::field_info &field : from.fields) {
        if (field_taking(to, field) == nullptr) {
            names.push_back(field.name);
        }
    }
    return names;
}

std::vector<std::byte> conjure::ecs::convert_component(
  const core::reflect::type_info &from,
  std::span<const std::byte> bytes,
  const component_info &to
) {
    std::vector<std::byte> image(to.size, std::byte{0});
    if (to.defaultValue.size() == image.size()) {
        image = to.defaultValue;
    }
    for (const core::reflect::field_info &field : from.fields) {
        const core::reflect::field_info *target = field_taking(to, field);
        const bool fits = target != nullptr && static_cast<usize>(field.offset) + field.size <= bytes.size() &&
          static_cast<usize>(target->offset) + target->size <= image.size();
        if (fits) {
            std::memcpy(image.data() + target->offset, bytes.data() + field.offset, field.size);
        }
    }
    return image;
}
