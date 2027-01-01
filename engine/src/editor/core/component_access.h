#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/reflection_path.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/scene.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Component access for the commands (docs/design/04_editor.md 3.5, R40): type names resolved through the
// component registry (exact, alias, unique suffix), the component as JSON through ecs::component_to_json /
// component_from_json, and the protocol form of entity references (guid strings instead of the ECS archive
// encoding) applied on the way in and out.

namespace conjure::editor {
    // Transient, shared only by the synchronous steps of one Remove. The inverse restores
    // the JSON. The original places of those entries are session state, absent from JSON.
    struct script_removal {
        struct prior_set {
            ecs::entity object = {};
            u32 handle = 0;
            u8 place = 0;
            std::vector<std::optional<u8>> origins = {};
            std::vector<u64> identities = {};
        };

        struct target {
            ecs::entity object = {};
            u64 identity = 0;
        };
        std::vector<target> targets = {};
        std::vector<prior_set> removed = {};
    };
}

namespace conjure::editor::access {

    /// <summary>Identifies an entity in an error without giving it a guid or exposing a live handle.</summary>
    [[nodiscard]] std::string describe_entity(
      const scene::scene &scene, ecs::entity entity, std::string_view reference = {}
    );

    /// <summary>The same refusal for commands and editor controls that would attach a second script.</summary>
    [[nodiscard]] std::string duplicate_script_message(
      const scene::scene &scene, ecs::entity entity, std::string_view fullName
    );

    // Missing and World both show an empty partner. These rows share a single pin.
    [[nodiscard]] constexpr std::string_view pin_pointer(
      std::string_view component, std::string_view pointer
    ) noexcept {
        return component == "conjure.physics.joint" && pointer == "/toWorld" ? "/other" : pointer;
    }

    /// <summary>
    /// The registered component id for a protocol type name: the exact registered name, one of the aliases
    /// ("transform", "name", "script", "sprite_renderer", "camera", ...) or the unique registered name ending
    /// in ".<name>". TYPE_NOT_FOUND when nothing matches; INVALID_ARGS with details.candidates when several do.
    /// </summary>
    [[nodiscard]] core::result<ecs::component_id> resolve_component_type(
      const ecs::component_registry &registry,
      std::string_view name,
      core::json::document *details = nullptr
    );

    /// <summary>
    /// The registered name of a component ("conjure.scene.local_transform").
    /// </summary>
    [[nodiscard]] std::string component_name(const ecs::component_registry &registry, ecs::component_id id);

    /// <summary>
    /// The reflection description of a component, or nullptr (unreflected types such as the script component).
    /// </summary>
    [[nodiscard]] const core::reflect::type_info *reflection_of(
      const ecs::component_registry &registry,
      ecs::component_id id
    );

    /// <summary>
    /// False for TRANSIENT and EDITOR_HIDDEN types (not shown, not settable).
    /// </summary>
    [[nodiscard]] bool is_editable(const ecs::component_info &info) noexcept;

    /// <summary>
    /// The editable component types an entity carries, in id order.
    /// </summary>
    [[nodiscard]] std::vector<ecs::component_id> components_of(const ecs::world &world, ecs::entity entity);

    /// <summary>
    /// The component's JSON in protocol form (entity references as guid strings or null). The Inspector can
    /// also collect the pointers that were stale before conversion, to distinguish a lost reference from None.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> read_component(
      const scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      std::vector<std::string> *missing = nullptr
    );

    /// <summary>
    /// Check a direct enum edit, or the enum leaves in a component patch. Missing fields and unchanged
    /// numbers in a whole-component Inspector edit retain their existing values.
    /// </summary>
    [[nodiscard]] core::status check_enum_number(
      const core::reflect::enum_info &info,
      const core::json::value &value,
      std::string_view path
    );

    /// <summary>Advice for a retired field. Only the scene loader converts old values.</summary>
    [[nodiscard]] std::string_view field_hint(std::string_view type, std::string_view member) noexcept;

    /// <summary>First unknown member's path suffix and refusal, ready to append to the argument path.</summary>
    [[nodiscard]] std::optional<std::string> unknown_member(
      const ecs::component_info &info,
      const core::json::value &value,
      const field_ref &reference = {}
    );

    [[nodiscard]] core::status check_enum_fields(
      const core::reflect::type_info &type,
      const core::json::value &object,
      const core::json::value &previous = {},
      std::string_view prefix = {}
    );

    // Snapshots come only from dispatcher history, internal rollback or a seed from the render settings in effect.
    enum class write_source {
        EDIT,
        ROTATION_FIELD,
        SNAPSHOT,
    };

    /// <summary>
    /// Decode over the current pose, if any. A whole Inspector edit can carry a legacy rotation unchanged.
    /// </summary>
    [[nodiscard]] core::result<scene::local_transform> read_pose(
      const ecs::component_info &info,
      const core::json::value &in,
      const scene::local_transform *current,
      write_source source
    );

    /// <summary>
    /// Replaces the component's data from protocol-form JSON (missing members keep their value) and binds its
    /// asset references. COMPONENT_NOT_FOUND, INVALID_ARGS (with the field path) on malformed data. The scene keeps
    /// some components itself (code sweep F087): name, layer and guid are written through scene::set_name,
    /// set_layer and set_guid, so its indexes follow; parent, children, prefab_instance and prefab_link are
    /// refused with INVALID_ARGS naming the command to use (entity.set_parent; prefab.apply, prefab.revert or
    /// prefab.unpack).
    /// </summary>
    [[nodiscard]] core::result<void> write_component(
      scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      const core::json::value &external,
      write_source source = write_source::EDIT
    );

    /// <summary>
    /// The error write_component would answer for this edit, with nothing written. The scene's own refusals of a value
    /// it can read (a layer past the last one, a name the scene does not take) are not looked for, and a type without a
    /// reflection description answers no field error.
    /// </summary>
    [[nodiscard]] core::result<void> check_component(
      const scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      const core::json::value &external
    );

    /// <summary>
    /// The component's JSON, in protocol form, as one starts that is added without a value. TYPE_NOT_FOUND while the
    /// module that registered it is not loaded.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> default_component(
      const scene::scene &scene,
      ecs::component_id id
    );

    /// <summary>
    /// Adds a component with its default value, then writes 'initial' when it is an object. INVALID_ARGS when
    /// the entity already carries it, and for parent and children (use entity.set_parent). Routed through the
    /// scene (code sweep F087): disabled -> scene::set_enabled (the descendants' inactive tags follow), guid ->
    /// scene::set_guid with a value or ensure_guid without one, local_transform -> scene::add_transform. A prefab
    /// marker may be added (prefab.unpack's undo restores the markers this way).
    /// </summary>
    [[nodiscard]] core::result<void> add_component(
      scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      const core::json::value &initial,
      write_source source = write_source::EDIT,
      bool enabled = true,
      std::string_view reference = {}
    );

    /// <summary>
    /// Removes a component. COMPONENT_NOT_FOUND when absent; INVALID_ARGS for guid (it identifies the entity) and
    /// for parent and children (use entity.set_parent). Removing disabled goes through scene::set_enabled (code
    /// sweep F087); a prefab marker may be removed (the undo of its add).
    /// </summary>
    [[nodiscard]] core::result<void> remove_component(scene::scene &scene, ecs::entity entity, ecs::component_id id);

    /// <summary>
    /// Converts the archive encoding of entity fields ({"external":"i:g"}) to guid strings in place.
    /// </summary>
    void externalise_entity_refs(
      core::json::document &document,
      const core::reflect::type_info *type,
      const scene::scene &scene,
      std::vector<std::string> *missing = nullptr
    );

    /// <summary>
    /// Converts guid strings in entity fields back to the archive encoding in place.
    /// </summary>
    [[nodiscard]] core::result<void> internalise_entity_refs(
      core::json::document &document,
      const core::reflect::type_info *type,
      const scene::scene &scene
    );

    /// <summary>
    /// The JSON pointers of every entity value a reflected component holds (nested structs and fixed arrays
    /// included), the places externalise_entity_refs rewrites. Empty for nullptr (an unreflected component).
    /// </summary>
    [[nodiscard]] std::vector<std::string> entity_field_pointers(const core::reflect::type_info *type);

    /// <summary>
    /// The aliases the resolver accepts, for editor.schema and the SKILL file: {alias, registeredName}.
    /// </summary>
    [[nodiscard]] core::json::document alias_table();
}
