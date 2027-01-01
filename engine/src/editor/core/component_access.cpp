#include "editor/core/component_access.h"

#include "conjure/editor/editor_error.h"

#include "conjure/core/assert.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/reflect/type_registry.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/components.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_component.h"
#endif

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::editor::access {

    namespace {
        using core::reflect::field_info;
        using core::reflect::field_kind;
        using core::reflect::type_info;

        struct alias_entry {
            std::string_view alias = "";
            std::string_view name = "";
        };

        constexpr std::array<alias_entry, 27> ALIASES = {
            alias_entry{"transform", "conjure.scene.local_transform"},
            alias_entry{"local_transform", "conjure.scene.local_transform"},
            alias_entry{"name", "conjure.scene.name"},
            alias_entry{"tag", "conjure.scene.tag"},
            alias_entry{"layer", "conjure.scene.layer"},
            alias_entry{"guid", "conjure.scene.guid"},
            alias_entry{"disabled", "conjure.scene.disabled"},
            alias_entry{"prefab_instance", "conjure.scene.prefab_instance"},
            alias_entry{"prefab_link", "conjure.scene.prefab_link"},
            alias_entry{"mesh_renderer", "conjure.renderer.mesh_renderer"},
            alias_entry{"sprite", "conjure.renderer.sprite"},
            alias_entry{"sprite_renderer", "conjure.renderer.sprite"},
            alias_entry{"camera", "conjure.renderer.camera"},
            alias_entry{"light", "conjure.renderer.light"},
            alias_entry{"environment", "conjure.renderer.environment"},
            alias_entry{"render_settings", "conjure.renderer.render_settings"},
            alias_entry{"post_process", "conjure.renderer.post_process"},
            alias_entry{"post_process_volume", "conjure.renderer.post_process_volume"},
            alias_entry{"rigid_body", "conjure.physics.rigid_body"},
            alias_entry{"box_collider", "conjure.physics.box_collider"},
            alias_entry{"sphere_collider", "conjure.physics.sphere_collider"},
            alias_entry{"capsule_collider", "conjure.physics.capsule_collider"},
            alias_entry{"character_controller", "conjure.physics.character_controller"},
            alias_entry{"script", "conjure.scripting.script_component"},
            alias_entry{"script_component", "conjure.scripting.script_component"},
            alias_entry{"sprite_animation", "conjure.renderer.sprite_animation"},
            alias_entry{"particle_emitter", "conjure.renderer.particle_emitter"},
        };

        /// <summary>
        /// Walks a reflected type alongside its JSON form and calls 'visit(pointer)' for every ENTITY value.
        /// </summary>
        template <typename Visitor>
        void visit_entity_fields(const type_info &type, const std::string &prefix, Visitor &&visit) {
            for (const field_info &field : type.fields) {
                // Escape only this token. A literal "a~1b" must not address the field "a/b".
                std::string pointer = prefix + "/";
                if (field.name.find_first_of("~/") == std::string::npos) {
                    pointer += field.name;
                } else {
                    pointer += core::str::replace_all(core::str::replace_all(field.name, "~", "~0"), "/", "~1");
                }
                if (field.kind == field_kind::ENTITY) {
                    visit(pointer);
                } else if (field.kind == field_kind::STRUCT && field.structType != nullptr) {
                    visit_entity_fields(*field.structType, pointer, visit);
                } else if (field.kind == field_kind::ARRAY) {
                    for (u32 index = 0; index < field.arrayCount; ++index) {
                        const std::string element = std::format("{}/{}", pointer, index);
                        if (field.elementKind == field_kind::ENTITY) {
                            visit(element);
                        } else if (field.elementKind == field_kind::STRUCT && field.structType != nullptr) {
                            visit_entity_fields(*field.structType, element, visit);
                        }
                    }
                }
            }
        }

        [[nodiscard]] ecs::entity parse_external(std::string_view text) noexcept {
            const usize colon = text.find(':');
            if (colon == std::string_view::npos) {
                return ecs::NULL_ENTITY;
            }
            const std::optional<u64> index = core::str::parse_uint(text.substr(0, colon));
            const std::optional<u64> generation = core::str::parse_uint(text.substr(colon + 1));
            if (!index.has_value() || !generation.has_value()) {
                return ecs::NULL_ENTITY;
            }
            ecs::entity entity = {};
            entity.index = static_cast<u32>(*index);
            entity.generation = static_cast<u32>(*generation);
            return entity;
        }

        /// <summary>
        /// Writes the layer component through scene::set_layer, which owns the 0..31 range that every capture
        /// (snapshot, save, duplicate, prefab) relies on; the reflected range is only an inspector hint. The value
        /// is read into a copy first, so a refused write leaves the component as it was.
        /// </summary>
        [[nodiscard]] core::result<void> write_layer(
          scene::scene &scene,
          ecs::entity entity,
          const ecs::component_info &info,
          const core::json::value &in
        ) {
            const ecs::world &world = scene.world();
            const scene::layer *current = world.get<scene::layer>(entity);
            scene::layer value = current != nullptr ? *current : scene::layer{};
            const core::result<void> read = ecs::read_component_json(info, &value, in);
            if (!read.has_value()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, read.get_error().message());
            }
            const core::result<void> layered = scene.set_layer(entity, value.index);
            if (!layered.has_value()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, layered.get_error().message());
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Writes the name component through scene::set_name, so the scene sees a rename as its own (code sweep
        /// F087). The value is read into a copy first, as write_layer does.
        /// </summary>
        [[nodiscard]] core::result<void> write_name(
          scene::scene &scene,
          ecs::entity entity,
          const ecs::component_info &info,
          const core::json::value &in
        ) {
            const ecs::world &world = scene.world();
            const scene::name *current = world.get<scene::name>(entity);
            scene::name value = current != nullptr ? *current : scene::name{};
            const core::result<void> read = ecs::read_component_json(info, &value, in);
            if (!read.has_value()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, read.get_error().message());
            }
            const core::result<void> named = scene.set_name(entity, value.value);
            if (!named.has_value()) {
                return core::make_error(classify_error(named.get_error()), named.get_error().message());
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Writes the guid component through scene::set_guid, which rebinds the scene's guid index (code sweep
        /// F087): entity.create and entity.create_many may give a copy its guid this way. A guid another entity
        /// carries is refused (INVALID_ARGS), and so is the null uuid.
        /// </summary>
        [[nodiscard]] core::result<void> write_guid(
          scene::scene &scene,
          ecs::entity entity,
          const ecs::component_info &info,
          const core::json::value &in
        ) {
            const ecs::world &world = scene.world();
            const scene::guid *current = world.get<scene::guid>(entity);
            scene::guid value = current != nullptr ? *current : scene::guid{};
            const core::result<void> read = ecs::read_component_json(info, &value, in);
            if (!read.has_value()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, read.get_error().message());
            }
            if (value.value.is_null()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "the guid component needs a non-null uuid");
            }
            if (current != nullptr && current->value == value.value) {
                return core::result<void>::success();
            }
            const core::result<void> set = scene.set_guid(entity, value.value);
            if (!set.has_value()) {
                if (set.get_error().is(scene::scene_error::DUPLICATE_GUID)) {
                    return core::make_error(
                      protocol_error_code::INVALID_ARGS,
                      std::format(
                        "guid.value already belongs to {}", describe_entity(scene, scene.find_guid(value.value))
                      )
                    );
                }
                return core::make_error(classify_error(set.get_error()), set.get_error().message());
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Adds or removes the disabled tag through scene::set_enabled, which also updates the inactive tag of every
        /// descendant (code sweep F087).
        /// </summary>
        [[nodiscard]] core::result<void> set_disabled(scene::scene &scene, ecs::entity entity, bool disabled) {
            const core::result<void> changed = scene.set_enabled(entity, !disabled);
            if (!changed.has_value()) {
                return core::make_error(classify_error(changed.get_error()), changed.get_error().message());
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// What a component command does to a component.
        /// </summary>
        enum class component_change : u8 {
            WRITE,
            ADD,
            REMOVE
        };

        /// <summary>
        /// INVALID_ARGS for a component the scene keeps state of its own for, which a raw write, add or remove would
        /// leave stale (code sweep F087): the parent link and the children cache (the hierarchy), a write of a prefab
        /// marker (an instance's link to its asset) and the removal of the guid (every scene entity keeps one). The
        /// message names the command that makes the change. A prefab marker can still be added and removed: undoing
        /// prefab.unpack puts the markers back through component.add, the undo of that add is a component.remove,
        /// and the scene keeps no index of the markers that either would leave stale. The guid, the name and the
        /// disabled tag are routed through the scene instead (write_guid, write_name, set_disabled); is_editable()
        /// still lists every one of them, so entity.get and the Inspector show them.
        /// </summary>
        [[nodiscard]] core::result<void> refuse_scene_managed(
          const scene::scene &scene,
          ecs::component_id id,
          component_change change
        ) {
            const scene::scene_component_ids &ids = scene.ids();
            if (id == ids.guid && change == component_change::REMOVE) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  "the guid component identifies the entity in the scene and cannot be removed"
                );
            }
            if (id == ids.parent || id == ids.children) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format(
                    "the '{}' component belongs to the scene's hierarchy: use entity.set_parent",
                    component_name(scene.world().registry(), id)
                  )
                );
            }
            const bool marker = id == ids.prefabInstance || id == ids.prefabLink;
            if (marker && change == component_change::WRITE) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format(
                    "the '{}' component links a prefab instance to its asset: use prefab.apply, prefab.revert or "
                    "prefab.unpack",
                    component_name(scene.world().registry(), id)
                  )
                );
            }
            return core::result<void>::success();
        }
    }

    core::result<ecs::component_id> resolve_component_type(
      const ecs::component_registry &registry,
      std::string_view name,
      core::json::document *details
    ) {
        if (name.empty()) {
            return core::make_error(protocol_error_code::INVALID_ARGS, "a component type name must not be empty");
        }
        if (name.ends_with(ecs::OFF_TAG_SUFFIX)) {
            return core::make_error(
              protocol_error_code::INVALID_ARGS, "internal switch tag: use component.set_enabled"
            );
        }
        const ecs::component_id exact = registry.find(core::string_id::from_hash(core::hash::fnv1a64(name)));
        if (exact.is_valid()) {
            return exact;
        }
        for (const alias_entry &entry : ALIASES) {
            if (entry.alias == name) {
                const ecs::component_id aliased = registry.find(core::string_id(entry.name));
                if (aliased.is_valid()) {
                    return aliased;
                }
                return core::make_error(
                  protocol_error_code::TYPE_NOT_FOUND,
                  std::format("component type '{}' ({}) is not registered in this build", name, entry.name)
                );
            }
        }
        // Unique suffix match: "rigid_body" -> "conjure.physics.rigid_body".
        const std::string suffix = "." + std::string(name);
        std::vector<const ecs::component_info *> matches = {};
        for (const ecs::component_info &info : registry.types()) {
            const std::string_view registered = info.name.view();
            if (core::str::ends_with(registered, suffix)) {
                matches.push_back(&info);
            }
        }
        if (matches.size() == 1) {
            return matches.front()->id;
        }
        if (matches.size() > 1) {
            if (details != nullptr) {
                core::json::document candidates = core::json::document::array();
                for (const ecs::component_info *info : matches) {
                    candidates.push_back(info->name.view());
                }
                details->set("candidates", candidates);
            }
            return core::make_error(
              protocol_error_code::INVALID_ARGS,
              std::format("component type '{}' is ambiguous ({} registered types end with it)", name, matches.size())
            );
        }
        return core::make_error(protocol_error_code::TYPE_NOT_FOUND, std::format("unknown component type '{}'", name));
    }

    std::string describe_entity(const scene::scene &scene, ecs::entity entity, std::string_view reference) {
        const auto name = scene.name_of(entity);
        const auto guid = scene.guid_of(entity);
        if (!name.is_null() && !name.view().empty()) {
            if (guid.has_value()) {
                return std::format("'{}' ({})", name.view(), guid->to_string());
            }
            return std::format("'{}'", name.view());
        }
        if (guid.has_value()) {
            return guid->to_string();
        }
        return reference.empty() ? "the unnamed object" : std::format("'{}'", reference);
    }

    std::string duplicate_script_message(
      const scene::scene &scene, ecs::entity entity, std::string_view fullName
    ) {
        const auto name = scene.name_of(entity).view();
        const auto dot = fullName.rfind('.');
        const auto title = dot == std::string_view::npos ? fullName : fullName.substr(dot + 1);
        if (!name.empty()) {
            return std::format("'{}' already has the script '{}'.", name, title);
        }
        const auto guid = scene.guid_of(entity);
        const auto object = guid.has_value() ? guid->to_string().substr(0, 8) : std::string("Unnamed");
        return std::format("'{}' already has the script '{}'.", object, title);
    }

    std::string component_name(const ecs::component_registry &registry, ecs::component_id id) {
        if (!registry.is_registered(id)) {
            return "";
        }
        return registry.info(id).name.to_string();
    }

    const type_info *reflection_of(const ecs::component_registry &registry, ecs::component_id id) {
        if (!registry.is_registered(id)) {
            return nullptr;
        }
        return registry.info(id).reflection;
    }

    bool is_editable(const ecs::component_info &info) noexcept {
        return !info.is_transient() && !has_flag(info.flags, ecs::component_flags::EDITOR_HIDDEN);
    }

    std::vector<ecs::component_id> components_of(const ecs::world &world, ecs::entity entity) {
        std::vector<ecs::component_id> ids = {};
        if (!world.is_alive(entity)) {
            return ids;
        }
        const ecs::component_registry &registry = world.registry();
        world.mask_of(entity).for_each_set([&](ecs::component_id id) {
            if (registry.is_registered(id) && is_editable(registry.info(id))) {
                ids.push_back(id);
            }
        });
        return ids;
    }

    core::result<core::json::document> read_component(
      const scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      std::vector<std::string> *missing
    ) {
        const ecs::world &world = scene.world();
        if (!world.is_alive(entity)) {
            return core::make_error(
              protocol_error_code::ENTITY_NOT_FOUND,
              "The object no longer exists."
            );
        }
        if (!world.has_raw(entity, id)) {
            return core::make_error(
              protocol_error_code::COMPONENT_NOT_FOUND,
              std::format(
                "{} has no '{}' component", describe_entity(scene, entity), component_name(world.registry(), id)
              )
            );
        }
        const ecs::component_info &info = world.registry().info(id);
        if (info.is_tag()) {
            return core::json::document::object();
        }
        core::json::writer out = {};
        const core::result<void> written = ecs::component_to_json(world, entity, id, out);
        if (!written.has_value()) {
            return core::make_error(protocol_error_code::INTERNAL, written.get_error().message());
        }
        core::result<core::json::document> parsed = core::json::document::parse(out.finish());
        if (!parsed.has_value()) {
            return core::make_error(protocol_error_code::INTERNAL, parsed.get_error().message());
        }
        core::json::document document = std::move(parsed).value();
        if (!document.root().is_object()) {
            document = core::json::document::object();
        }
        externalise_entity_refs(document, info.reflection, scene, missing);
        return document;
    }

    core::status check_enum_number(
      const core::reflect::enum_info &info,
      const core::json::value &value,
      std::string_view path
    ) {
        if (!value.is_number()) {
            return core::result<void>::success();
        }
        // Reflection stores unsigned 64-bit enumerators as their bit pattern in an i64. Keep the
        // distinction between a genuine negative number and a positive number past INT64_MAX.
        const bool negative = value.as_f64() < 0.0;
        const i64 number = negative ? value.as_i64() : static_cast<i64>(value.as_u64());
        const bool fitsSign = info.isSigned ? negative || number >= 0 : !negative;
        if (value.is_integer() && fitsSign && info.is_representable(number)) {
            if (info.isFlags) {
                // format_value can only split combinations into single-bit names. A composite name
                // such as XY still declares both bits, even when the writer needs a number for XY|Z.
                u64 declared = 0;
                for (const auto &entry : info.values) {
                    declared |= static_cast<u64>(entry.second);
                }
                if ((static_cast<u64>(number) & ~declared) == 0) {
                    return core::status::success();
                }
            } else if (info.format_value(number).has_value()) {
                return core::status::success();
            }
        }
        std::string names = {};
        for (const auto &entry : info.values) {
            if (!names.empty()) {
                names += ", ";
            }
            names += entry.first;
        }
        return core::make_error(
          protocol_error_code::INVALID_ARGS,
          std::format(
            "{}: {} is not a valid {}. Expected {}{}",
            path,
            core::json::document::from_value(value).to_string(),
            info.name,
            info.isFlags ? "a combination of " : "one of ",
            names
          )
        );
    }

    std::string_view field_hint(std::string_view type, std::string_view member) noexcept {
        // Keep in step with RENAMED_FIELDS in scene_json.cpp. Command values always use current units.
        if (type == "conjure.physics.character_controller" && member == "maxSlopeAngleDegrees") {
            return ". Use maxSlopeAngleRadians and give the angle in radians.";
        }
        return {};
    }

    namespace {
        // Build the argument path on failure only. Asset and entity references have their own
        // representations and are never interpreted as reflected structures.
        [[nodiscard]] bool has_members(const field_info &field) {
            return field.value_kind() == field_kind::TRANSFORM ||
              (field.value_kind() == field_kind::STRUCT && field.structType != nullptr);
        }

        // A transform has three JSON members but no reflected type description.
        [[nodiscard]] std::optional<std::string> unknown_in(
          const type_info *type, const core::json::value &value, bool array
        ) {
            if (array && value.is_array()) {
                usize index = 0;
                for (const auto element : value) {
                    if (auto bad = unknown_in(type, element, false)) {
                        return std::format("[{}]{}", index, *bad);
                    }
                    ++index;
                }
            } else if (value.is_object()) {
                for (const auto member : value.members()) {
                    if (type == nullptr) {
                        if (member.key != "position" && member.key != "rotation" && member.key != "scale") {
                            return std::format(".{}: unknown field", member.key);
                        }
                        continue;
                    }
                    const auto *field = type->find_field(member.key);
                    if (field == nullptr) {
                        return std::format(".{}: unknown field{}", member.key, field_hint(type->name, member.key));
                    }
                    if (has_members(*field)) {
                        if (auto bad = unknown_in(field->structType, member.item, field->is_array())) {
                            return std::format(".{}{}", member.key, *bad);
                        }
                    }
                }
            }
            return std::nullopt;
        }
    }

    std::optional<std::string> unknown_member(
      const ecs::component_info &info, const core::json::value &value, const field_ref &reference
    ) {
        if (info.reflection == nullptr || (!value.is_object() && !value.is_array())) {
            return std::nullopt;
        }
        // Direct registration uses the registry's type and installs the default typed reader.
        // Module descriptors get a deep copy instead. An explicit reader there owns the wire format.
        if (info.serializer.readJson != nullptr &&
            core::reflect::registry().find(info.reflection->type) != info.reflection) {
            return std::nullopt;
        }
        const auto *field = reference.field;
        if (field == nullptr) {
            return unknown_in(info.reflection, value, false);
        }
        // A transform coordinate still points at its enclosing field. Its own kind decides what is accepted.
        if (has_members(*field) && (reference.kind == field_kind::TRANSFORM || reference.kind == field_kind::ARRAY ||
          reference.kind == field_kind::STRUCT)) {
            return unknown_in(field->structType, value, reference.kind == field_kind::ARRAY);
        }
        return std::nullopt;
    }

    core::status check_enum_fields(
      const type_info &type,
      const core::json::value &object,
      const core::json::value &previous,
      std::string_view prefix
    ) {
        if (!object.is_object()) {
            return core::result<void>::success();
        }
        for (const core::json::member member : object.members()) {
            const field_info *field = type.find_field(member.key);
            if (field == nullptr ||
                (field->value_kind() != field_kind::STRUCT && field->value_kind() != field_kind::ENUM)) {
                continue;
            }
            const auto check = [&](const core::json::value &item, const core::json::value &old,
                                   const std::string &path) -> core::result<void> {
                if (field->value_kind() == field_kind::ENUM && field->enumType != nullptr) {
                    if (old.is_integer() && item.is_integer() && old == item) {
                        return core::status::success();
                    }
                    return check_enum_number(*field->enumType, item, path);
                }
                if (field->value_kind() == field_kind::STRUCT && field->structType != nullptr) {
                    return check_enum_fields(*field->structType, item, old, path);
                }
                return core::result<void>::success();
            };
            const std::string path = std::format("{}.{}", prefix.empty() ? type.name : prefix, field->name);
            const core::json::value old = previous[member.key];
            if (field->is_array()) {
                usize index = 0;
                for (const core::json::value item : member.item) {
                    CONJURE_TRY(check(item, old[index], std::format("{}[{}]", path, index)));
                    ++index;
                }
            } else {
                CONJURE_TRY(check(member.item, old, path));
            }
        }
        return core::result<void>::success();
    }

    core::result<scene::local_transform> read_pose(
      const ecs::component_info &info,
      const core::json::value &in,
      const scene::local_transform *current,
      write_source source
    ) {
        scene::local_transform pose = current != nullptr ? *current : scene::local_transform{};
        const core::result<void> read = ecs::read_component_json(info, &pose, in);
        if (!read.has_value()) {
            return core::make_error(protocol_error_code::INVALID_ARGS, read.get_error().message());
        }
        const math::quat &rotation = pose.rotation;
        if (source == write_source::SNAPSHOT || !in.contains("rotation")) {
            return pose;
        }
        if (source == write_source::EDIT && current != nullptr) {
            // A whole Inspector edit carries every coordinate back, including a NaN encoded as null.
            const auto same = [](f32 a, f32 b) {
                return a == b || (std::isnan(a) && std::isnan(b));
            };
            const math::quat &old = current->rotation;
            if (same(old.x, rotation.x) && same(old.y, rotation.y) &&
                same(old.z, rotation.z) && same(old.w, rotation.w)) {
                pose.rotation = old;
                return pose;
            }
        }
        const std::optional<math::quat> stored = scene::storable_rotation(rotation);
        if (!stored.has_value()) {
            return core::make_error(
              protocol_error_code::INVALID_ARGS,
              std::format("rotation ({}, {}, {}, {}) is unusable", rotation.x, rotation.y, rotation.z, rotation.w)
            );
        }
        pose.rotation = *stored;
        return pose;
    }

    namespace {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // An authored edit must fail before the add or write. The file reader deliberately repairs old data.
        [[nodiscard]] core::result<void> check_script_list(
          const scene::scene &scene, ecs::entity entity, ecs::component_id id, const core::json::value &value
        ) {
            if (scene.world().registry().info(id).name != core::string_id(scripting::SCRIPT_COMPONENT_NAME)) {
                return core::result<void>::success();
            }
            const auto list = value["scripts"];
            for (usize index = 0; index < list.size() && index <= scripting::MAX_SCRIPTS_PER_ENTITY; ++index) {
                const u64 key = scripting::stored_script_hash(list[index]);
                for (usize earlier = 0; key != 0 && earlier < index; ++earlier) {
                    if (key == scripting::stored_script_hash(list[earlier])) {
                        const auto name = list[index]["class"].as_string(list[earlier]["class"].as_string());
                        return core::make_error(
                          protocol_error_code::INVALID_ARGS,
                          duplicate_script_message(scene, entity, name.empty() ? std::format("{:#018x}", key) :
                            std::string(name))
                        );
                    }
                }
            }
            return core::result<void>::success();
        }
#endif

        /// <summary>
        /// The errors of a component value that come before its fields are read: the entity and the component exist and
        /// the value is an object.
        /// </summary>
        [[nodiscard]] core::result<void> check_target(
          const scene::scene &scene,
          ecs::entity entity,
          ecs::component_id id,
          const core::json::value &external
        ) {
            const ecs::world &world = scene.world();
            if (!world.is_alive(entity)) {
                return core::make_error(
                  protocol_error_code::ENTITY_NOT_FOUND,
                  "The object no longer exists."
                );
            }
            if (!world.has_raw(entity, id)) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  std::format(
                    "{} has no '{}' component", describe_entity(scene, entity), component_name(world.registry(), id)
                  )
                );
            }
            if (!external.is_object()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "a component value is a JSON object");
            }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            CONJURE_TRY(check_script_list(scene, entity, id, external));
#endif
            return core::result<void>::success();
        }

        /// <summary>
        /// The error of an enum number an edit of a reflected component brings in. A number that was already there may
        /// travel back unchanged.
        /// </summary>
        [[nodiscard]] core::result<void> check_enum_edit(
          const scene::scene &scene,
          ecs::entity entity,
          ecs::component_id id,
          const core::json::value &external
        ) {
            const ecs::component_info &info = scene.world().registry().info(id);
            // Only pay for a second serialisation when a legacy value might have travelled back unchanged.
            if (info.reflection == nullptr || check_enum_fields(*info.reflection, external).has_value()) {
                return core::result<void>::success();
            }
            CONJURE_TRY_ASSIGN(const auto before, read_component(scene, entity, id));
            CONJURE_TRY(check_enum_fields(*info.reflection, external, before.root()));
            return core::result<void>::success();
        }

        // The scene reader shares one error code across field types. Only this diagnostic needs
        // the editor's lookup commands, both for preflight and for the actual write.
        [[nodiscard]] core::error component_read_error(const core::error &failure) {
            constexpr std::string_view BAD_ASSET =
              ": asset reference is not a uuid. It takes the asset's uuid, not its path.";
            if (failure.is(ecs::ecs_error::SERIALIZATION_FAILED) && failure.message().ends_with(BAD_ASSET)) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS, "{} asset.info and asset.import return it.", failure.message()
                );
            }
            return core::make_error(protocol_error_code::INVALID_ARGS, failure.message());
        }

        /// <summary>
        /// write_component checked as 'change': the initial value component.add writes is checked as the add, not
        /// as a later write, so that undoing prefab.unpack puts a marker back with its value (code sweep F087).
        /// </summary>
        [[nodiscard]] core::result<void> write_value(
          scene::scene &scene,
          ecs::entity entity,
          ecs::component_id id,
          const core::json::value &external,
          component_change change,
          write_source source
        ) {
            ecs::world &world = scene.world();
            CONJURE_TRY(check_target(scene, entity, id, external));
            const ecs::component_info &info = world.registry().info(id);
            if (info.is_tag()) {
                return core::result<void>::success();
            }
            core::json::document internal = core::json::document::from_value(external);
            if (info.name == core::string_id("conjure.physics.joint") && external.contains("other") &&
              !external.contains("toWorld")) {
                internal.set("toWorld", external["other"].is_null());
            }
            CONJURE_TRY(internalise_entity_refs(internal, info.reflection, scene));
            CONJURE_TRY(refuse_scene_managed(scene, id, change));
            if (id == scene.ids().localTransform) {
                const auto *current = std::as_const(world).get<scene::local_transform>(entity);
                CONJURE_TRY_ASSIGN(const auto pose, read_pose(info, internal.root(), current, source));
                return scene.set_local_transform(entity, pose);
            }
            if (id == scene.ids().layer) {
                return write_layer(scene, entity, info, internal.root());
            }
            if (id == scene.ids().name) {
                return write_name(scene, entity, info, internal.root());
            }
            if (id == scene.ids().guid) {
                return write_guid(scene, entity, info, internal.root());
            }
            if (source != write_source::SNAPSHOT && change == component_change::WRITE) {
                CONJURE_TRY(check_enum_edit(scene, entity, id, external));
            }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
            if (source != write_source::SNAPSHOT && info.name == core::string_id("conjure.physics.joint")) {
                auto candidate = *std::as_const(world).get<physics::joint>(entity);
                const auto read = ecs::read_component_json(info, &candidate, internal.root());
                if (!read.has_value()) {
                    return core::make_error(protocol_error_code::INVALID_ARGS, read.get_error().message());
                }
                if (const char *rule = candidate.validation_error()) {
                    return core::make_error(protocol_error_code::INVALID_ARGS, rule);
                }
            }
#endif
            const core::result<void> applied = ecs::component_from_json(world, entity, id, internal.root());
            if (!applied.has_value()) {
                return component_read_error(applied.get_error());
            }
            if (scene.assets() != nullptr) {
                std::vector<assets::asset_id> bound = {};
                // Only what this write brought in: the entity's other components name what they named before.
                scene::scene_serializer::bind_entity(world, entity, *scene.assets(), &bound, id);
                if (!bound.empty()) {
                    scene.on_assets_bound().emit(std::span<const assets::asset_id>(bound));
                }
            }
            return core::result<void>::success();
        }
    }

    core::result<void> write_component(
      scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      const core::json::value &external,
      write_source source
    ) {
        return write_value(scene, entity, id, external, component_change::WRITE, source);
    }

    core::result<void> check_component(
      const scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      const core::json::value &external
    ) {
        const ecs::world &world = scene.world();
        CONJURE_TRY(check_target(scene, entity, id, external));
        const ecs::component_info &info = world.registry().info(id);
        if (info.is_tag()) {
            return core::result<void>::success();
        }
        core::json::document internal = core::json::document::from_value(external);
        CONJURE_TRY(internalise_entity_refs(internal, info.reflection, scene));
        CONJURE_TRY(refuse_scene_managed(scene, id, component_change::WRITE));
        if (id == scene.ids().localTransform) {
            const auto *current = world.get<scene::local_transform>(entity);
            CONJURE_TRY(read_pose(info, internal.root(), current, write_source::EDIT));
            return core::result<void>::success();
        }
        CONJURE_TRY(check_enum_edit(scene, entity, id, external));
        const core::result<void> read = ecs::check_component_json(world, entity, id, internal.root());
        if (!read.has_value()) {
            return component_read_error(read.get_error());
        }
        return core::result<void>::success();
    }

    core::result<core::json::document> default_component(const scene::scene &scene, ecs::component_id id) {
        const ecs::component_registry &registry = scene.world().registry();
        if (!registry.is_available(id)) {
            return core::make_error(
              protocol_error_code::TYPE_NOT_FOUND,
              std::format("the module of component '{}' is not loaded", component_name(registry, id))
            );
        }
        const ecs::component_info &info = registry.info(id);
        if (info.is_tag()) {
            return core::json::document::object();
        }
        alignas(ecs::MAX_COMPONENT_ALIGNMENT) std::array<std::byte, ecs::MAX_COMPONENT_SIZE> image = {};
        if (info.ops.constructDefault != nullptr) {
            info.ops.constructDefault(image.data(), 1);
        } else if (!info.defaultValue.empty()) {
            std::memcpy(image.data(), info.defaultValue.data(), info.defaultValue.size());
        }
        core::json::writer out = {};
        const core::result<void> written = ecs::write_component_json(info, image.data(), out);
        if (info.ops.destruct != nullptr) {
            info.ops.destruct(image.data(), 1);
        }
        if (!written.has_value()) {
            return core::make_error(protocol_error_code::INTERNAL, written.get_error().message());
        }
        CONJURE_TRY_ASSIGN(core::json::document document, core::json::document::parse(out.finish()));
        externalise_entity_refs(document, info.reflection, scene);
        return document;
    }

    core::result<void> add_component(
      scene::scene &scene,
      ecs::entity entity,
      ecs::component_id id,
      const core::json::value &initial,
      write_source source,
      bool enabled,
      std::string_view reference
    ) {
        ecs::world &world = scene.world();
        if (!world.is_alive(entity)) {
            return core::make_error(
              protocol_error_code::ENTITY_NOT_FOUND,
              "The object no longer exists."
            );
        }
        if (world.has_raw(entity, id)) {
            return core::make_error(
              protocol_error_code::INVALID_ARGS,
              std::format(
                "{} already has a '{}' component", describe_entity(scene, entity, reference),
                component_name(world.registry(), id)
              )
            );
        }
        CONJURE_TRY(refuse_scene_managed(scene, id, component_change::ADD));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CONJURE_TRY(check_script_list(scene, entity, id, initial));
#endif
        const ecs::component_info &info = world.registry().info(id);
        if (id == scene.ids().disabled) {
            return set_disabled(scene, entity, true);
        }
        if (id == scene.ids().guid) {
            // Only an entity without one gets here; the scene indexes the guid it is given, or generates one.
            if (initial.is_object() && initial.size() > 0) {
                return write_guid(scene, entity, info, initial);
            }
            const core::result<core::uuid> ensured = scene.ensure_guid(entity);
            if (!ensured.has_value()) {
                return core::make_error(classify_error(ensured.get_error()), ensured.get_error().message());
            }
            return core::result<void>::success();
        }
        if (id == scene.ids().localTransform) {
            if (!initial.is_object()) {
                return scene.add_transform(entity);
            }
            CONJURE_TRY_ASSIGN(const auto pose, read_pose(info, initial, nullptr, source));
            return scene.add_transform(entity, pose);
        }
        if (source != write_source::SNAPSHOT && info.reflection != nullptr) {
            CONJURE_TRY(check_enum_fields(*info.reflection, initial));
        }
        if (enabled) {
            const core::result<void *> added = world.add_raw(entity, id);
            if (!added.has_value()) {
                return core::make_error(classify_error(added.get_error()), added.get_error().message());
            }
        } else {
            // One structural change, so observers never see a live component for an off addition.
            if (!info.is_switchable() || world.is_locked()) {
                return core::make_error(protocol_error_code::INVALID_ARGS, "cannot add this component switched off");
            }
            ecs::command_buffer commands(world);
            commands.add_raw(entity, id);
            commands.set_component_enabled(entity, id, false);
            (void) world.flush(commands);
            if (!world.has_raw(entity, id) || world.is_component_enabled(entity, id)) {
                if (world.has_raw(entity, id)) {
                    (void) world.remove_raw(entity, id);
                }
                return core::make_error(protocol_error_code::INVALID_ARGS, "could not add the component switched off");
            }
        }
        if (initial.is_object() && !info.is_tag() && initial.size() > 0) {
            const core::result<void> written = write_value(scene, entity, id, initial, component_change::ADD, source);
            if (!written.has_value()) {
                // All or nothing: a malformed initial value leaves the entity as it was.
                const core::result<void> removed = world.remove_raw(entity, id);
                (void) removed;
                return written;
            }
        }
        return core::result<void>::success();
    }

    core::result<void> remove_component(scene::scene &scene, ecs::entity entity, ecs::component_id id) {
        ecs::world &world = scene.world();
        if (!world.is_alive(entity)) {
            return core::make_error(
              protocol_error_code::ENTITY_NOT_FOUND,
              "The object no longer exists."
            );
        }
        if (!world.has_raw(entity, id)) {
            return core::make_error(
              protocol_error_code::COMPONENT_NOT_FOUND,
              std::format(
                "{} has no '{}' component", describe_entity(scene, entity), component_name(world.registry(), id)
              )
            );
        }
        CONJURE_TRY(refuse_scene_managed(scene, id, component_change::REMOVE));
        if (id == scene.ids().disabled) {
            return set_disabled(scene, entity, false);
        }
        const core::result<void> removed = world.remove_raw(entity, id);
        if (!removed.has_value()) {
            return core::make_error(classify_error(removed.get_error()), removed.get_error().message());
        }
        return core::result<void>::success();
    }

    void externalise_entity_refs(
      core::json::document &document,
      const type_info *type,
      const scene::scene &scene,
      std::vector<std::string> *missing
    ) {
        if (type == nullptr) {
            return;
        }
        visit_entity_fields(*type, "", [&](const std::string &pointer) {
            const core::json::value current = document.at_pointer(pointer);
            if (!current.is_valid()) {
                return;
            }
            ecs::entity entity = ecs::NULL_ENTITY;
            if (current.is_object()) {
                entity = parse_external(current["external"].as_string());
            } else if (current.is_integer()) {
                entity = ecs::entity::from_u64(current.as_u64());
            }
            const std::optional<core::uuid> guid =
              !entity.is_null() && scene.contains(entity) ? scene.guid_of(entity) : std::nullopt;
            if (missing != nullptr && !entity.is_null() && !guid.has_value()) {
                missing->push_back(pointer);
            }
            const bool written = guid.has_value() ? document.set_pointer(pointer, guid->to_string())
                                                  : document.set_pointer(pointer, nullptr);
            CONJURE_VERIFY(written, "could not write the entity reference at '{}'", pointer);
        });
    }

    core::result<void> internalise_entity_refs(
      core::json::document &document,
      const type_info *type,
      const scene::scene &scene
    ) {
        if (type == nullptr) {
            return core::result<void>::success();
        }
        std::optional<core::error> failure = std::nullopt;
        visit_entity_fields(*type, "", [&](const std::string &pointer) {
            if (failure.has_value()) {
                return;
            }
            const core::json::value current = document.at_pointer(pointer);
            if (!current.is_valid()) {
                return;     // absent: keeps its value
            }
            if (current.is_null()) {
                return;
            }
            // Only guid strings cross the protocol (D5): the archive's {"external": "index:generation"} form
            // would let a client plant stale or foreign ecs::entity ids in a component.
            if (!current.is_string()) {
                failure = core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format("{}: an entity reference is a guid string or null", pointer)
                );
                return;
            }
            const std::optional<core::uuid> guid = core::uuid::parse(current.as_string());
            if (!guid.has_value()) {
                failure = core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format("{}: '{}' is not a guid", pointer, current.as_string())
                );
                return;
            }
            const ecs::entity entity = scene.find_guid(*guid);
            if (entity.is_null()) {
                failure = core::make_error(
                  protocol_error_code::ENTITY_NOT_FOUND,
                  std::format("{}: no entity carries guid {}", pointer, guid->to_string())
                );
                return;
            }
            const bool written = document.set_pointer(
              pointer,
              core::json::object({{"external", std::format("{}:{}", entity.index, entity.generation)}})
            );
            if (!written) {
                failure = core::make_error(
                  protocol_error_code::INTERNAL,
                  std::format("could not write the entity reference at '{}'", pointer)
                );
            }
        });
        if (failure.has_value()) {
            return *failure;
        }
        return core::result<void>::success();
    }

    std::vector<std::string> entity_field_pointers(const type_info *type) {
        std::vector<std::string> pointers = {};
        if (type == nullptr) {
            return pointers;
        }
        visit_entity_fields(*type, "", [&pointers](const std::string &pointer) {
            pointers.push_back(pointer);
        });
        return pointers;
    }

    core::json::document alias_table() {
        core::json::document table = core::json::document::object();
        for (const alias_entry &entry : ALIASES) {
            table.set(entry.alias, entry.name);
        }
        return table;
    }
}
