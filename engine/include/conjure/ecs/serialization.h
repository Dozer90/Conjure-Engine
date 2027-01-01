#pragma once

#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"

#include "conjure/core/api.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <string>
#include <vector>

// Serialisation (docs/design/01_ecs.md 3.7, 4.8, R40).
//
// Archives serialise as {"entities":[{"components":{"<name>":{...}}}]}. Entity fields are written as the
// integer local index of the referenced entry, null for NULL_ENTITY and {"external":"<index>:<generation>"}
// for a reference outside the archive; reading inverts the mapping. Component names that no type in the
// registry resolves are preserved verbatim in the built-in unresolved_components component (id 0) and
// re-emitted by write_archive_json, so data authored with an unloaded module survives a round trip.
//
// The keys of one entity's "components" object are written sorted by component name, in the byte order of
// the UTF-8 text (the order core::json's canonical form uses), preserved unknown names included. The text
// therefore does not depend on component ids, which follow registration order and so the set of modules
// and features a build happens to load (01_ecs.md D14). Reading accepts the keys in any order.
//
// A component that is switched off (component_flags::SWITCHABLE) has a second key beside its own,
// "<name>:off": {}. One that is on has none, so a file without switched off components says nothing about
// switches. The key goes where its component goes: beside a live component it is the live off tag, beside
// one that is preserved it is preserved too, and without its component it is dropped.
//
// The default serializer walks core::reflect::type_info fields: scalars, strings, string_id, uuid, the
// math types, enums, nested reflected structs and std::array of any of those through core::reflect;
// entity fields with the archive encoding above; asset_ref fields (reflection kind ASSET_REF) as the uuid
// string stored in the first 16 bytes of the handle, leaving the rest of the handle zero on read (the
// scene module's bind pass resolves them, R25).

namespace conjure::ecs {

    class component_registry;
    class entity_archive;
    class world;

    /// <summary>
    /// One component of an unknown type kept verbatim through a load/save round trip.
    /// </summary>
    struct unresolved_component {
        std::string name = {};
        std::string json = {};

        [[nodiscard]] bool operator==(const unresolved_component &) const = default;
    };

    /// <summary>
    /// The built-in component (id 0, EDITOR_HIDDEN, non-trivial) every registry registers so unknown
    /// component names on load are preserved and written back unchanged.
    /// </summary>
    struct unresolved_components {
        std::vector<unresolved_component> entries = {};

        [[nodiscard]] bool operator==(const unresolved_components &) const = default;
    };

    /// <summary>
    /// Registered name of the unresolved_components component.
    /// </summary>
    inline constexpr std::string_view UNRESOLVED_COMPONENTS_NAME = "conjure.ecs.unresolved_components";

    namespace detail {
        /// <summary>
        /// Writes a reflected component as a JSON object using the archive encoding for entity and
        /// asset reference fields.
        /// </summary>
        [[nodiscard]] CONJURE_API core::result<void> write_reflected_component(
          const core::reflect::type_info &type,
          const void *component,
          core::json::writer &out
        );

        /// <summary>
        /// Reads a reflected component from a JSON object; missing members keep their value. Errors
        /// name the field path.
        /// </summary>
        [[nodiscard]] CONJURE_API core::result<void> read_reflected_component(
          const core::reflect::type_info &type,
          void *component,
          const core::json::value &in
        );

        /// <summary>
        /// Rewrites every entity field a reflected type contains through the remap table.
        /// </summary>
        CONJURE_API void remap_reflected_entities(
          const core::reflect::type_info &type,
          void *component,
          const entity_remap &map
        );

        /// <summary>
        /// Serializer hooks of the unresolved_components component: an object mapping each preserved
        /// name to its verbatim JSON.
        /// </summary>
        [[nodiscard]] CONJURE_API core::result<void> write_unresolved_components(
          const void *component,
          core::json::writer &out
        );
        [[nodiscard]] CONJURE_API core::result<void> read_unresolved_components(
          void *component,
          const core::json::value &in
        );

        template <typename ComponentType>
        [[nodiscard]] core::result<void> write_typed_component(const void *component, core::json::writer &out) {
            const core::reflect::type_info *type = core::reflect::type_info_of<ComponentType>();
            if (type == nullptr) {
                return core::error(core::error_code::INVALID_STATE, "component type has no reflection description");
            }
            return write_reflected_component(*type, component, out);
        }

        template <typename ComponentType>
        [[nodiscard]] core::result<void> read_typed_component(void *component, const core::json::value &in) {
            const core::reflect::type_info *type = core::reflect::type_info_of<ComponentType>();
            if (type == nullptr) {
                return core::error(core::error_code::INVALID_STATE, "component type has no reflection description");
            }
            return read_reflected_component(*type, component, in);
        }

        template <typename ComponentType>
        void remap_typed_component(void *component, const entity_remap &map) {
            const core::reflect::type_info *type = core::reflect::type_info_of<ComponentType>();
            if (type == nullptr) {
                return;
            }
            remap_reflected_entities(*type, component, map);
        }
    }

    /// <summary>
    /// The reflection-driven serializer of a CONJURE_REFLECT_STRUCT component type. Types without a
    /// description get hooks that fail with INVALID_STATE.
    /// </summary>
    template <typename ComponentType>
    [[nodiscard]] component_serializer make_default_serializer() noexcept {
        component_serializer serializer = {};
        serializer.writeJson = &detail::write_typed_component<ComponentType>;
        serializer.readJson = &detail::read_typed_component<ComponentType>;
        serializer.remapEntities = &detail::remap_typed_component<ComponentType>;
        return serializer;
    }

    /// <summary>
    /// Writes one component instance through the type's serializer (custom hooks, else the reflection
    /// walker, else the unresolved_components encoding). SERIALIZATION_FAILED when the type cannot be
    /// serialised; TRANSIENT types write an empty object.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> write_component_json(
      const component_info &info,
      const void *component,
      core::json::writer &out
    );

    /// <summary>
    /// The source components of the entity being read on this thread, for diagnostics in a custom reader.
    /// Invalid outside an archive read. Borrowed for the duration of the hook only.
    /// </summary>
    [[nodiscard]] CONJURE_API core::json::value reading_archive_components() noexcept;

    /// <summary>
    /// Reads one component instance through the type's serializer. SERIALIZATION_FAILED with the
    /// failing field path when the JSON does not match the type.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> read_component_json(
      const component_info &info,
      void *component,
      const core::json::value &in
    );

    /// <summary>
    /// Emits {"entities":[{"components":{"<name>":{...}}}]} for the archive, entities in archive order
    /// and each entity's component keys sorted by name (byte order of the UTF-8 text), so two registries
    /// that assigned the ids in different orders write the same text. Unresolved components are
    /// re-emitted verbatim under their original names, in the same sorted order, except a preserved entry
    /// whose name now resolves to a (non-transient) component the entity holds: it is dropped in favour of
    /// that component, so the name is written once. A "<name>:off" key is only written beside the component it
    /// was made for (see the head of this file). ARCHIVE_CORRUPT for an unregistered component id, or
    /// the component serializer's error. On failure the writer holds partial, unbalanced output; reset()
    /// or discard it before reuse.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> write_archive_json(
      const entity_archive &archive,
      core::json::writer &out
    );

    /// <summary>
    /// Parses an archive written by write_archive_json. Unknown component names, and the names of types the
    /// registry holds unavailable (component_registry::detach_ops: their module is not loaded), are preserved
    /// in an unresolved_components component (one INFO log each). A "<name>:off" key without its component, or
    /// for a type that cannot be switched off, is dropped with a WARN log. Malformed component JSON fails the whole
    /// load with SERIALIZATION_FAILED and an "<entity index>/<component>/<field>" path; an entity
    /// reference outside the archive fails with ARCHIVE_CORRUPT. Pass PERSISTED for a file or cached
    /// payload so a serializer cannot bind a saved session id to a new entity when instantiated.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<entity_archive> read_archive_json(
      const core::json::value &in,
      const component_registry &registry,
      archive_source source = archive_source::SESSION
    );

    /// <summary>
    /// Serialises the live component 'id' of 'target' with its serializer (editor inspector and AI
    /// protocol, R40). Entity references are written as {"external":"<index>:<generation>"}.
    /// ENTITY_NOT_ALIVE / COMPONENT_NOT_PRESENT / UNKNOWN_COMPONENT when the component cannot be found.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> component_to_json(
      const world &source,
      entity target,
      component_id id,
      core::json::writer &out
    );

    /// <summary>
    /// Updates the live component 'id' of 'owner' from JSON (missing members keep their value) and
    /// stamps its column version. All or nothing for a reflected type: when the JSON cannot be read,
    /// the component keeps every member as it was and its column is not stamped. A type without a
    /// reflection description is read in place by its own readJson hook, which decides what a failure
    /// leaves behind (so is a type that is neither trivial nor copyable). An entity reference is null
    /// or {"external":"<index>:<generation>"}; an archive's bare local index is refused, because it
    /// names an entity only inside its archive (a custom readJson hook decides for the references it
    /// reads itself). Same lookup errors as component_to_json; SERIALIZATION_FAILED with the field
    /// path for malformed input.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> component_from_json(
      world &target,
      entity owner,
      component_id id,
      const core::json::value &in
    );

    /// <summary>
    /// The error component_from_json would answer for this JSON, with nothing written: the component and its column
    /// version stay as they are. A component read in place (a type without a reflection description, one that cannot be
    /// copied) is not tried: only the lookup errors are answered for it, as for a tag and a TRANSIENT component.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> check_component_json(
      const world &source,
      entity owner,
      component_id id,
      const core::json::value &in
    );
}
