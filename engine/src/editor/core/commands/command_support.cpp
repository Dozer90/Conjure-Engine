#include "editor/core/commands/command_support.h"
#include "editor/core/path_text.h"
#include "editor/core/component_access.h"
#include "editor/core/scene_view_items.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/assert.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace conjure::editor::support {

    /*===========================================================================*/
    /*===========================================================================*/
    // Errors

    core::error invalid_args(std::string message) {
        return core::make_error(protocol_error_code::INVALID_ARGS, std::move(message));
    }

    core::error not_available(std::string message) {
        return core::make_error(protocol_error_code::NOT_AVAILABLE, std::move(message));
    }

    core::error io_error(std::string message) {
        return core::make_error(protocol_error_code::IO_ERROR, std::move(message));
    }

    core::error path_not_found(std::string message) {
        return core::make_error(protocol_error_code::PATH_NOT_FOUND, std::move(message));
    }

    core::error internal(std::string message) {
        return core::make_error(protocol_error_code::INTERNAL, std::move(message));
    }

    core::error unusable_path(const std::filesystem::path &path, std::string_view reason) {
        std::error_code error = {};
        const std::filesystem::file_status status = std::filesystem::status(core::native_path(path), error);
        if (status.type() == std::filesystem::file_type::not_found) {
            return path_not_found(std::format("cannot read '{}': no such file or folder", shown_path(path)));
        }
        // file_type::none: status() itself failed for a reason other than "not found", and that reason says more
        // than the caller's.
        if (status.type() == std::filesystem::file_type::none && error) {
            return io_error(std::format(
              "cannot read '{}': {}", shown_path(path), core::system_error_message(error)
            ));
        }
        if (reason.empty()) {
            return io_error(std::format("cannot read '{}'", shown_path(path)));
        }
        return io_error(std::format("cannot read '{}': {}", shown_path(path), reason));
    }

    core::error read_failure(std::string_view path, const core::error &failure) {
        std::string message = std::format("cannot read '{}': {}", path, failure.message());
        if (failure.generic_code() == core::error_code::NOT_FOUND) {
            return path_not_found(std::move(message));
        }
        return io_error(std::move(message));
    }

    /// <summary>
    /// A uuid string or an asset path.
    /// </summary>
    core::result<assets::asset_id> resolve_asset(assets::asset_database &database, std::string_view text) {
        if (text.empty()) {
            return invalid_args("an asset reference must not be empty");
        }
        const std::optional<core::uuid> parsed = core::uuid::parse(text);
        if (parsed.has_value()) {
            if (!database.contains(*parsed)) {
                return core::make_error(
                  protocol_error_code::ASSET_NOT_FOUND,
                  std::format("no asset {}", parsed->to_string())
                );
            }
            return *parsed;
        }
        const std::string path = normalise_asset_path(text);
        const std::optional<assets::asset_id> found = database.find_by_path(path);
        if (!found.has_value()) {
            return core::make_error(protocol_error_code::ASSET_NOT_FOUND, std::format("no asset at '{}'", path));
        }
        return *found;
    }

    source_presence presence_of(editor_context &context, const assets::asset_id &id) {
        const assets::asset_database *database = context.asset_database();
        if (database == nullptr) {
            return source_presence::THERE;
        }
        if (database->is_shadowed(id)) {
            return source_presence::TAKEN;
        }
        // A read-only mount can have its own file system without a matching scheme in the project's mount table.
        const std::optional<std::string> path = database->file_path_of(id);
        if (!path.has_value()) {
            return source_presence::THERE;
        }
        const core::result<core::vfs::file_stat> stat = source_files(*database, id).stat(*path);
        const bool gone = !stat.has_value() && stat.get_error().generic_code() == core::error_code::NOT_FOUND;
        return gone ? source_presence::GONE : source_presence::THERE;
    }

    bool has_source(editor_context &context, const assets::asset_id &id) {
        const auto *database = context.asset_database();
        const auto record = database ? database->find(id) : std::nullopt;
        const bool part = record && record->is_sub_asset();
        return presence_of(context, part ? record->parentId : id) == source_presence::THERE;
    }

    std::filesystem::path project_relative_path(const editor_context &context, std::filesystem::path path) {
        const engine::project *project = context.project();
        if (path.empty() || path.is_absolute() || project == nullptr) {
            return path;
        }
        return project->root_directory() / path;
    }

    std::filesystem::path project_relative_path(const editor_context &context, std::string_view text) {
        return project_relative_path(context, path_from(text));
    }

    core::error wrap(const core::error &failure) {
        if (failure.is_category<protocol_error_code>()) {
            return failure;
        }
        return core::make_error(classify_error(failure), failure.to_string());
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Arguments

    core::result<std::string_view> require_string(const core::json::value &args, std::string_view key) {
        const core::json::value value = args[key];
        if (!value.is_string()) {
            return invalid_args(std::format("args.{}: expected a string", key));
        }
        return value.as_string();
    }

    std::string_view string_or(const core::json::value &args, std::string_view key, std::string_view fallback) {
        const core::json::value value = args[key];
        return value.is_string() ? value.as_string() : fallback;
    }

    bool bool_or(const core::json::value &args, std::string_view key, bool fallback) {
        const core::json::value value = args[key];
        return value.is_bool() ? value.as_bool() : fallback;
    }

    core::result<u32> u32_or(const core::json::value &args, std::string_view key, u32 fallback) {
        const core::json::value value = args[key];
        if (!value.is_valid()) {
            return fallback;
        }
        // A whole real such as 2.0 counts, as the schema's "integer" does; as_i64 answers -1 for 2.5 and for
        // anything outside i64.
        if (!value.is_number() || value.as_i64(-1) < 0 || value.as_u64() > 0xFFFFFFFFull) {
            return invalid_args(std::format("args.{}: expected a non-negative integer", key));
        }
        return static_cast<u32>(value.as_u64());
    }

    core::result<f32> f32_or(const core::json::value &args, std::string_view key, f32 fallback) {
        const core::json::value value = args[key];
        if (!value.is_valid()) {
            return fallback;
        }
        // as_f32 answers its fallback for a non-number and for a number outside the f32 range, so a NaN fallback
        // turns both into a refusal instead of a silent 0.
        const f32 number = value.as_f32(std::numeric_limits<f32>::quiet_NaN());
        if (!std::isfinite(number)) {
            return invalid_args(std::format("args.{}: expected a finite number within the f32 range", key));
        }
        return number;
    }

    core::result<math::vec3> read_vec3(const core::json::value &value, std::string_view name) {
        if (!value.is_array() || value.size() != 3) {
            return invalid_args(std::format("{}: expected [x, y, z]", name));
        }
        math::vec3 result = math::vec3(0.0f);
        for (usize index = 0; index < 3; ++index) {
            const f32 component = value[index].as_f32(std::numeric_limits<f32>::quiet_NaN());
            if (!std::isfinite(component)) {
                return invalid_args(std::format("{}: expected finite numbers within the f32 range", name));
            }
            result[static_cast<glm::length_t>(index)] = component;
        }
        return result;
    }

    core::result<math::quat> read_rotation(const core::json::value &value, std::string_view name, bool restoring) {
        if (!value.is_array() || (value.size() != 3 && value.size() != 4)) {
            return invalid_args(std::format("{}: expected [x, y, z, w] or euler degrees [x, y, z]", name));
        }
        std::array<f32, 4> components = {0.0f, 0.0f, 0.0f, 1.0f};
        for (usize index = 0; index < value.size(); ++index) {
            const f32 component = value[index].as_f32(std::numeric_limits<f32>::quiet_NaN());
            if (!std::isfinite(component)) {
                return invalid_args(std::format("{}: expected finite numbers within the f32 range", name));
            }
            components[index] = component;
        }
        if (value.size() == 3) {
            const math::vec3 radians = math::vec3(
              math::radians(components[0]),
              math::radians(components[1]),
              math::radians(components[2])
            );
            return glm::normalize(math::quat(radians));
        }
        const math::quat rotation(components[3], components[0], components[1], components[2]);
        if (restoring) {
            return rotation;
        }
        const std::optional<math::quat> stored = scene::storable_rotation(rotation);
        if (!stored.has_value()) {
            return invalid_args(std::format(
              "{} ({}, {}, {}, {}) is unusable", name, rotation.x, rotation.y, rotation.z, rotation.w
            ));
        }
        return *stored;
    }

    core::result<math::transform> read_transform(
      const core::json::value &value,
      std::string_view name,
      const math::transform &base,
      bool restoring
    ) {
        if (!value.is_object()) {
            return invalid_args(std::format("{}: expected {{position, rotation, scale}}", name));
        }
        math::transform result = base;
        if (value.contains("position")) {
            CONJURE_TRY_ASSIGN(result.position, read_vec3(value["position"], std::format("{}.position", name)));
        }
        if (value.contains("rotation")) {
            CONJURE_TRY_ASSIGN(
              result.rotation,
              read_rotation(value["rotation"], std::format("{}.rotation", name), restoring)
            );
        }
        if (value.contains("scale")) {
            CONJURE_TRY_ASSIGN(result.scale, read_vec3(value["scale"], std::format("{}.scale", name)));
        }
        return result;
    }

    namespace {
        // Match the reflected float encoding for stored poses, bounds and gizmo edits.
        core::json::init_value coordinate(f32 number) {
            if (std::isnan(number)) {
                return nullptr;
            }
            if (std::isinf(number)) {
                return number > 0.0f ? "inf" : "-inf";
            }
            return number;
        }
    }

    core::json::document vec3_json(const math::vec3 &value) {
        return core::json::array({coordinate(value.x), coordinate(value.y), coordinate(value.z)});
    }

    core::json::document quat_json(const math::quat &value) {
        return core::json::array({coordinate(value.x), coordinate(value.y), coordinate(value.z), coordinate(value.w)});
    }

    core::json::document transform_json(const math::transform &value) {
        return core::json::object({
          {"position", vec3_json(value.position)},
          {"rotation", quat_json(value.rotation)},
          {"scale", vec3_json(value.scale)},
        });
    }

    core::json::document aabb_json(const math::aabb &value) {
        return core::json::object({{"min", vec3_json(value.min)}, {"max", vec3_json(value.max)}});
    }

    core::json::document string_array(std::span<const std::string> values) {
        core::json::document array = core::json::document::array();
        for (const std::string &value : values) {
            array.push_back(std::string_view(value));
        }
        return array;
    }

    core::json::document guid_array(std::span<const core::uuid> values) {
        core::json::document array = core::json::document::array();
        for (const core::uuid &value : values) {
            array.push_back(value.to_string());
        }
        return array;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Entities

    core::result<void> check_entity_name(std::string_view name, std::string_view argument) {
        if (name.empty()) {
            return invalid_args(std::format("{}: an entity name must not be empty", argument));
        }
        if (name.find('/') != std::string_view::npos) {
            return invalid_args(std::format(
              "{}: an entity name must not contain '/' (hierarchy paths use it as the separator)",
              argument
            ));
        }
        return core::result<void>::success();
    }

    core::result<ecs::entity> resolve_entity(command_invocation &invocation, const core::json::value &reference) {
        return entity_ref::resolve(reference, invocation.context.scene(), &invocation.errorDetails);
    }

    core::result<std::string> guid_string(scene::scene &scene, ecs::entity entity) {
        CONJURE_TRY_ASSIGN(const core::uuid guid, entity_ref::guid_of(scene, entity));
        return guid.to_string();
    }

    std::string guid_or_empty(const scene::scene &scene, ecs::entity entity) {
        if (entity.is_null() || !scene.contains(entity)) {
            return "";
        }
        const std::optional<core::uuid> guid = scene.guid_of(entity);
        return guid.has_value() ? guid->to_string() : std::string("");
    }

    core::json::document entity_summary(scene::scene &scene, ecs::entity entity) {
        core::json::document summary = core::json::document::object();
        summary.set("guid", guid_or_empty(scene, entity));
        summary.set("name", scene.name_of(entity).to_string());
        summary.set("path", entity_ref::path_of(scene, entity));
        return summary;
    }

    std::optional<core::uuid> saved_prefab_owner(const scene::scene &scene, ecs::entity owner) {
        if (owner.is_null()) {
            return std::nullopt;
        }
        return scene.guid_of(owner).value_or(core::uuid{});
    }

    std::optional<ecs::entity> restored_prefab_owner(
      const scene::scene &scene, ecs::entity member, std::optional<core::uuid> guid
    ) {
        if (!guid) {
            return ecs::NULL_ENTITY;
        }
        const auto owner = scene.find_guid(*guid);
        if (scene.contains(owner) && (owner == member || scene.tree().is_ancestor_of(owner, member))) {
            return owner;
        }
        return std::nullopt;
    }

    namespace {
        // The file image stays v1. Session history also needs the owner of a single captured part,
        // which can be outside the archive. Record identities, never world handles.
        void keep_prefab_owners(
          core::json::document &archive, const scene::scene &scene, ecs::entity root, bool single
        ) {
            std::optional<core::json::document> owners = std::nullopt;
            const auto keep = [&](ecs::entity member) {
                const auto *link = scene.world().get<scene::prefab_link>(member);
                // Only an unset owner is legacy. A dead handle must still leave a row, with an empty owner guid.
                if (link == nullptr || link->owner.is_null()) {
                    return;
                }
                if (!owners) {
                    owners = core::json::document::array();
                }
                owners->push_back(core::json::object({
                  {"entry", guid_or_empty(scene, member)}, {"owner", guid_or_empty(scene, link->owner)}
                }));
            };
            if (single) {
                keep(root);
            } else if (scene.world().instance_count(scene.ids().prefabLink) != 0) {
                scene.tree().for_each_in_subtree(root, keep);
            }
            if (owners) {
                archive.set("prefabOwners", *owners);
            }
        }
    }

    core::result<core::json::document> capture_subtree(const scene::scene &scene, ecs::entity root) {
        core::json::writer out = {};
        const core::result<void> saved = scene::scene_serializer::save_subtree(scene, root, out);
        if (!saved.has_value()) {
            return wrap(saved.get_error());
        }
        core::result<core::json::document> parsed = core::json::document::parse(out.finish());
        if (!parsed.has_value()) {
            return internal(std::format("subtree capture produced invalid JSON: {}", parsed.get_error().message()));
        }
        keep_prefab_owners(parsed.value(), scene, root, false);
        return parsed;
    }

    core::result<core::json::document> capture_entity(const scene::scene &scene, ecs::entity entity) {
        core::json::writer out = {};
        const core::result<void> saved = scene::scene_serializer::save_entity(scene, entity, out);
        if (!saved.has_value()) {
            return wrap(saved.get_error());
        }
        core::result<core::json::document> parsed = core::json::document::parse(out.finish());
        if (!parsed.has_value()) {
            return internal(std::format("entity capture produced invalid JSON: {}", parsed.get_error().message()));
        }
        keep_prefab_owners(parsed.value(), scene, entity, true);
        return parsed;
    }

    core::result<ecs::entity> restore_subtree(
      scene::scene &scene,
      const core::json::value &archive,
      ecs::entity parent,
      u32 index
    ) {
        if (!archive.is_object()) {
            return invalid_args("args.archive: expected a prefab-format object");
        }
        const core::result<ecs::entity> restored = scene::scene_serializer::instantiate_subtree(
          scene,
          archive,
          parent,
          true,
          index
        );
        if (!restored.has_value()) {
            if (restored.get_error().is(scene::scene_error::DUPLICATE_GUID)) {
                return invalid_args("args.archive: an object with one of its guids is already in the scene");
            }
            return wrap(restored.get_error());
        }
        for (const auto row : archive["prefabOwners"]) {
            const auto id = core::uuid::parse(row["entry"].as_string());
            if (!id) {
                continue;
            }
            const auto member = scene.find_guid(*id);
            if (member != restored.value() && !scene.tree().is_ancestor_of(restored.value(), member)) {
                continue;
            }
            auto *link = scene.world().get<scene::prefab_link>(member);
            if (link == nullptr) {
                continue;
            }
            // The subtree is attached now. An explicit tie that cannot follow its part must not turn
            // into a legacy link that the nearest instance would adopt.
            const auto guid = core::uuid::parse(row["owner"].as_string()).value_or(core::uuid{});
            if (const auto owner = restored_prefab_owner(scene, member, guid)) {
                link->owner = *owner;
                continue;
            }
            const auto removed = scene.world().remove<scene::prefab_link>(member);
            if (!removed.has_value()) {
                (void) scene.destroy_now(*restored);
                return wrap(removed.get_error());
            }
        }
        return restored.value();
    }

    std::vector<ecs::entity> outermost(const scene::scene &scene, std::span<const ecs::entity> entities) {
        // Undo of a bulk create sends every created entity through here: look ancestors up in a set while
        // walking upwards (bounded by the hierarchy depth) instead of testing every pair.
        const std::unordered_set<ecs::entity> requested(entities.begin(), entities.end());
        std::unordered_set<ecs::entity> seen = {};
        seen.reserve(entities.size());
        std::vector<ecs::entity> result = {};
        for (const ecs::entity entity : entities) {
            if (!seen.insert(entity).second) {
                continue;
            }
            bool nested = false;
            ecs::entity ancestor = scene.tree().parent_of(entity);
            for (u32 depth = 0; !ancestor.is_null() && depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
                if (requested.contains(ancestor)) {
                    nested = true;
                    break;
                }
                ancestor = scene.tree().parent_of(ancestor);
            }
            if (!nested) {
                result.push_back(entity);
            }
        }
        return result;
    }

    u32 tree_position(const scene::scene &scene, ecs::entity entity) noexcept {
        if (entity.is_null() || !scene.contains(entity)) {
            return scene::APPEND_CHILD;
        }
        if (!scene.tree().parent_of(entity).is_null()) {
            return scene.tree().sibling_index(entity);
        }
        const std::span<const scene::root_entry> roots = scene.roots();
        for (usize index = 0; index < roots.size(); ++index) {
            if (roots[index].entity == entity) {
                return static_cast<u32>(index);
            }
        }
        return scene::APPEND_CHILD;
    }

    core::result<command_inverse> restore_inverse(scene::scene &scene, ecs::entity root) {
        return restore_inverse(scene, root, tree_position(scene, root));
    }

    core::result<command_inverse> restore_inverse(scene::scene &scene, ecs::entity root, u32 position) {
        CONJURE_TRY_ASSIGN(core::json::document archive, capture_subtree(scene, root));
        const ecs::entity parent = scene.tree().parent_of(root);
        command_inverse inverse = {};
        inverse.name = "entity.restore";
        inverse.args = core::json::document::object();
        inverse.args.set("archive", archive);
        if (!parent.is_null()) {
            inverse.args.set("parent", guid_or_empty(scene, parent));
        }
        inverse.args.set("index", position);
        return inverse;
    }

    subtree_box subtree_bounds_or_boxes(const scene::scene &scene, ecs::entity root) {
        subtree_box result = {};
        scene.tree().for_each_in_subtree(root, [&scene, &result](ecs::entity member) {
            if (const auto bounds = picture_bounds(scene, member)) {
                result.bounds.expand(*bounds);
            }
        });
        if (result.bounds.is_valid()) {
            result.fromRenderBounds = true;
            return result;
        }
        scene.tree().for_each_in_subtree(root, [&scene, &result](ecs::entity member) {
            const auto pose = picture_matrix(scene, member);
            const auto position = pose ? math::vec3((*pose)[3]) : math::vec3(0.0f);
            result.bounds.expand(math::aabb::from_center_extents(position, math::vec3(0.5f)));
        });
        return result;
    }

    core::json::document batch_args(std::span<const command_inverse> children, std::string_view label) {
        core::json::document commands = core::json::document::array();
        for (const command_inverse &child : children) {
            core::json::document entry = core::json::document::object();
            entry.set("cmd", std::string_view(child.name));
            entry.set("args", child.args);
            commands.push_back(entry);
        }
        core::json::document args = core::json::document::object();
        args.set("commands", commands);
        args.set("label", label);
        args.set("atomic", true);
        return args;
    }

    core::result<u32> prefab_override_count(const scene::scene &scene, ecs::entity root) {
        CONJURE_TRY_ASSIGN(const scene::prefab_diff changes, scene::prefab::diff(scene, root));
        const ecs::component_registry &registry = scene.world().registry();
        const scene::scene_component_ids &ids = scene.ids();
        // The registered names of what revert keeps on the root.
        const std::array<core::string_id, 3> kept = {
            registry.info(ids.name).name,
            registry.info(ids.localTransform).name,
            registry.info(ids.parent).name,
        };
        u32 count = 0;
        for (const scene::entity_diff &entry : changes.entries) {
            if (entry.kind != scene::entity_diff_kind::MODIFIED) {
                ++count;
                continue;
            }
            for (const core::string_id component : entry.components) {
                const bool keptOnRoot = entry.instanceEntity == root &&
                  std::find(kept.begin(), kept.end(), component) != kept.end();
                if (!keptOnRoot) {
                    ++count;
                }
            }
        }
        return count;
    }

    bool steps_go_by_text(const editor_context &context) {
        const std::shared_ptr<const scene::scene_text> &kept = context.kept_scene_text();
        return kept != nullptr && kept->file.version == scene::NESTED_FORMAT_VERSION && context.play().is_editing();
    }

    bool plays_by_text(const editor_context &context) {
        const std::shared_ptr<const scene::scene_text> &kept = context.kept_scene_text();
        return kept != nullptr && kept->file.version == scene::NESTED_FORMAT_VERSION && !context.play().is_editing();
    }

    core::result<u32> prefab_override_count(editor_context &context, ecs::entity root) {
        if (!steps_go_by_text(context)) {
            return prefab_override_count(context.scene(), root);
        }
        return scene::count_scene_changes(
          context.scene(),
          *context.kept_scene_text(),
          root,
          scene::published_prefabs(context.assets())
        );
    }

    core::result<ecs::entity> apply_restore_inverse(scene::scene &scene, const command_inverse &inverse) {
        const core::json::value args = inverse.args.root();
        ecs::entity parent = ecs::NULL_ENTITY;
        const core::json::value parentValue = args["parent"];
        if (parentValue.is_string()) {
            const std::optional<core::uuid> parentGuid = core::uuid::parse(parentValue.as_string());
            if (!parentGuid.has_value()) {
                return invalid_args("archive parent: not a guid");
            }
            parent = scene.find_guid(*parentGuid);
            if (parent.is_null()) {
                return core::make_error(protocol_error_code::ENTITY_NOT_FOUND, "archive parent: no such entity");
            }
        }
        const core::json::value indexValue = args["index"];
        const u32 index = indexValue.is_integer() ? static_cast<u32>(indexValue.as_u64()) : scene::APPEND_CHILD;
        return restore_subtree(scene, args["archive"], parent, index);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Component paths

    ecs::component_id qualified_component(const ecs::component_registry &registry, reflection_path &path) {
        const std::span<const path_segment> segments = path.segments();
        for (usize count = segments.size(); count >= 2; --count) {
            std::string candidate = "";
            bool indexed = false;
            for (usize index = 0; index < count; ++index) {
                indexed = indexed || segments[index].index.has_value();
                if (index > 0) {
                    candidate += '.';
                }
                candidate += segments[index].name;
            }
            if (indexed) {
                continue;
            }
            const auto found = registry.find(core::string_id::from_hash(core::hash::fnv1a64(candidate)));
            if (found.is_valid() && path.merge_component(count)) {
                return found;
            }
        }
        return ecs::component_id{};
    }

    core::result<resolved_path> resolve_path(
      editor_context &context,
      std::string_view pathText,
      core::json::document *outDetails
    ) {
        resolved_path resolved = {};
        CONJURE_TRY_ASSIGN(resolved.path, reflection_path::parse(pathText));
        // A full registered name wins over an alias, short-name or suffix reading of its first segment, as in
        // resolve_component_type's exact-first rule: "transform.rig.weight" with a registered "transform.rig" is
        // that type's field, not a field of the transform alias.
        if (pathText.ends_with(ecs::OFF_TAG_SUFFIX)) {
            return invalid_args("internal switch tag: use component.set_enabled");
        }
        const ecs::component_id qualified = qualified_component(context.components(), resolved.path);
        if (qualified.is_valid()) {
            resolved.component = qualified;
        } else {
            core::json::document details = core::json::document::object();
            core::result<ecs::component_id> component =
              access::resolve_component_type(context.components(), resolved.path.component(), &details);
            if (!component.has_value() && outDetails != nullptr) {
                *outDetails = std::move(details);
            }
            CONJURE_TRY_ASSIGN(resolved.component, std::move(component));
        }
        CONJURE_TRY_ASSIGN(
          resolved.reference,
          resolved.path.resolve(access::reflection_of(context.components(), resolved.component))
        );
        resolved.typeName = access::component_name(context.components(), resolved.component);
        return resolved;
    }

    core::result<resolved_path> resolve_path(command_invocation &invocation, std::string_view pathText) {
        return resolve_path(invocation.context, pathText, &invocation.errorDetails);
    }

    namespace {
        // The members of a script entry that hold the state of a running script (is_script_runtime_state).
        constexpr std::array<std::string_view, 2> SCRIPT_RUNTIME_STATE = {"started", "created"};
    }

    bool is_script_runtime_state(std::string_view key) noexcept {
        return std::ranges::find(SCRIPT_RUNTIME_STATE, key) != SCRIPT_RUNTIME_STATE.end();
    }

    void strip_script_runtime_state(std::string_view component, core::json::document &value) {
        // Spelled here: the editor builds without the scripting module as well.
        constexpr std::string_view SCRIPT_COMPONENT_NAME = "conjure.scripting.script_component";
        if (component != SCRIPT_COMPONENT_NAME) {
            return;
        }
        const core::json::value scripts = value.root()["scripts"];
        if (!scripts.is_array()) {
            return;
        }
        core::json::document cleaned = core::json::document::array();
        for (const core::json::value item : scripts) {
            core::json::document copy = core::json::document::from_value(item);
            if (copy.root().is_object()) {
                for (const std::string_view key : SCRIPT_RUNTIME_STATE) {
                    copy.erase(key);
                }
            }
            cleaned.push_back(copy);
        }
        value.set("scripts", cleaned);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The open scene

    core::result<void> require_clean_or_discard(const command_invocation &invocation) {
        const editor_context &context = invocation.context;
        if (!context.has_scene() || !context.scene_dirty()) {
            return core::result<void>::success();
        }
        if (bool_or(invocation.args, "discard", false)) {
            return require_current_discard(invocation);
        }
        return invalid_args("the scene has unsaved changes: save it or pass discard: true");
    }

    core::result<void> require_applied_imports_or_discard(const command_invocation &invocation) {
        if (!bool_or(invocation.args, "discard", false)) {
            const auto files = invocation.context.pending_import_files();
            const auto lists = invocation.context.pending_list_question();
            if (!lists.empty()) {
                const auto imports = files.empty() ? std::string{} :
                  std::format(" Import settings are waiting for {}.", files);
                return invalid_args(std::format(
                  "{}{} Apply the changes before leaving the project or pass discard: true.", lists, imports
                ));
            }
            if (!files.empty()) {
                return invalid_args(std::format(
                  "Import settings are waiting for {}. Apply them in Properties or pass discard: true.", files
                ));
            }
        }
        return core::status::success();
    }

    bool waits_for_drag(const command_descriptor &descriptor) noexcept {
        const std::string_view name = descriptor.name;
        return has_flag(descriptor.flags, command_flags::MUTATES) || name == "history.undo" ||
          name == "history.redo" || name == "history.clear" || name == "scene.open" || name == "scene.close" ||
          name == "selection.set" || name == "selection.box" || name == "selection.clear";
    }

    core::result<void> require_no_transaction(const command_invocation &invocation, std::string_view command) {
        auto &history = invocation.context.undo();
        if (invocation.clientId == 0 && !history.has_transaction(0)) {
            history.split_client_groups();
        }
        if (!history.has_open_transaction()) {
            return core::result<void>::success();
        }
        return core::make_error(
          protocol_error_code::INVALID_REQUEST,
          std::format("{} is refused while a transaction is open; end it first", command)
        );
    }

    void tell_history(command_invocation &invocation, bool unchanged) {
        if (invocation.takingBack || invocation.context.dispatcher().in_batch()) {
            invocation.errorDetails.set("unchanged", unchanged);
        }
    }

    core::result<void> require_current_discard(const command_invocation &invocation) {
        const editor_context &context = invocation.context;
        const bool isUnsaved = context.has_scene() && context.scene_dirty();
        if (invocation.mayDiscard || !isUnsaved || !bool_or(invocation.args, "discard", false)) {
            return core::result<void>::success();
        }
        return invalid_args(
          "the scene was changed while the request waited, and discard does not count for those "
          "changes: save the scene, or ask the person and send the request again"
        );
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Assets

    core::result<std::string> contained_relative_path(std::string_view text, const assets::asset_path_parts &parts) {
        const std::string relative = core::vfs::path_utils::normalize(parts.relativePath);
        const bool leavesMount = relative == ".." || core::str::starts_with(relative, "../") ||
          core::vfs::path_utils::is_absolute(relative);
        if (leavesMount) {
            return invalid_args(std::format("'{}' leaves the {}:// root", text, parts.mount));
        }
        if (relative.empty()) {
            return invalid_args(std::format("'{}' names no path inside the {}:// root", text, parts.mount));
        }
        return relative;
    }

    std::string normalise_asset_path(std::string_view text) {
        std::string path = std::string(core::str::trim(text));
        if (path.find("://") == std::string::npos) {
            while (!path.empty() && (path.front() == '/' || path.front() == '\\')) {
                path.erase(path.begin());
            }
            path = "assets://" + core::str::replace_all(path, "\\", "/");
        }
        return path;
    }

    core::result<std::string> checked_asset_path(std::string_view text) {
        const std::string path = normalise_asset_path(text);
        const std::optional<assets::asset_path_parts> parts = assets::split_asset_path(path);
        if (!parts.has_value()) {
            return invalid_args(std::format("'{}' is not an asset path (mount://relative)", text));
        }
        CONJURE_TRY_ASSIGN(const std::string relative, contained_relative_path(text, *parts));
        return assets::make_asset_path(parts->mount, relative, parts->subPath);
    }

    namespace {
        /// <summary>
        /// Only called after stat found this name. On a case-sensitive volume several names may fold to the
        /// same text, so an exact entry always wins. A hard link with a different name is a different entry.
        /// </summary>
        [[nodiscard]] core::result<std::string> asset_entry_spelling(
          core::vfs::file_system &files,
          std::string_view parent,
          std::string_view wanted
        ) {
            std::string match = {};
            bool ambiguous = false;
            const auto inspect = [&](std::string_view entry, const core::vfs::file_stat &) {
                const std::string_view name = core::vfs::path_utils::filename(entry);
                if (name == wanted) {
                    match = name;
                    ambiguous = false;
                } else if (match != wanted && core::str::icontains_unicode(name, wanted) &&
                           core::str::icontains_unicode(wanted, name)) {
                    ambiguous = !match.empty();
                    match = name;
                }
            };
            const auto listed = files.enumerate(parent, core::vfs::enumerate_flags::NONE, inspect);
            if (!listed.has_value()) {
                return read_failure(parent, listed.get_error());
            }
            if (match.empty() || ambiguous) {
                return io_error(std::format("cannot identify the spelling of '{}' in '{}'", wanted, parent));
            }
            return match;
        }

        /// <summary>
        /// Resolve existing folders even when the file is new. The first missing name and everything below
        /// it keep the caller's spelling. For a missing source, a remaining .meta still owns its spelling.
        /// </summary>
        [[nodiscard]] core::result<std::string> asset_write_spelling(
          core::vfs::file_system &files,
          std::string_view path,
          asset_write_target target
        ) {
            const usize scheme = path.find("://");
            if (scheme == std::string_view::npos) {
                return invalid_args(std::format("'{}' is not a path inside a mount", path));
            }
            std::string spelled(path.substr(0, scheme + 3));
            path.remove_prefix(spelled.size());
            while (!path.empty()) {
                if (path.front() == '/') {
                    path.remove_prefix(1);
                    continue;
                }
                const usize slash = path.find('/');
                const bool last = slash == std::string_view::npos;
                std::string probe = spelled;
                probe.append(path.substr(0, slash));
                auto status = files.stat(probe);
                const bool sidecar = last && target != asset_write_target::NEW_FOLDER && !status.has_value() &&
                  status.get_error().generic_code() == core::error_code::NOT_FOUND;
                if (sidecar) {
                    probe = assets::meta_path_of(probe);
                    status = files.stat(probe);
                }
                if (!status.has_value()) {
                    if (status.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        return read_failure(probe, status.get_error());
                    }
                    spelled.append(path);
                    break;
                }
                CONJURE_TRY_ASSIGN(
                  const std::string name,
                  asset_entry_spelling(files, spelled, core::vfs::path_utils::filename(probe))
                );
                spelled.append(sidecar ? core::vfs::path_utils::stem(name) : std::string_view(name));
                if (last) {
                    break;
                }
                spelled.push_back('/');
                path.remove_prefix(slash + 1);
            }
            return spelled;
        }
    }

    bool names_its_prefabs(std::string_view text) {
        const core::result<core::json::document> parsed = core::json::document::parse(text);
        return parsed.has_value() && parsed.value().root().is_object() &&
          parsed.value().root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION;
    }

    core::result<void> keep_prefab_names(
      core::vfs::file_system &files,
      std::string_view filePath,
      std::string_view assetPath,
      std::string_view text,
      std::string_view replacement
    ) {
        if (!core::str::iends_with(filePath, scene::PREFAB_FILE_EXTENSION)) {
            return core::result<void>::success();
        }
        // Only a text that is an older prefab's. What is no prefab at all is another refusal's business.
        const core::result<core::json::document> parsed = core::json::document::parse(text);
        if (!parsed.has_value() || !parsed.value().root().is_object() ||
          parsed.value().root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION) {
            return core::result<void>::success();
        }
        const core::result<std::string> now = files.read_text_file(filePath);
        if (!now.has_value() || !names_its_prefabs(now.value())) {
            return core::result<void>::success();
        }
        return invalid_args(std::format(
          "'{}' is newer than {}. Replacing it would lose its connections to other prefabs, so nothing was changed.",
          assetPath,
          replacement
        ));
    }

    core::result<void> prepare_asset_write(editor_context &context, std::string &path, asset_write_target target) {
        CONJURE_TRY(require_writable(context, path));
        core::vfs::file_system &files = context.filesystem();
        const assets::asset_database *database = context.asset_database();
        const auto registered = [&]() { return database != nullptr && database->find_by_path(path).has_value(); };
        if (!registered()) {
            CONJURE_TRY_ASSIGN(std::string spelled, asset_write_spelling(files, path, target));
            if (spelled != path) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Using '{}' for '{}' to keep the spelling on disk.", spelled, path);
                path = std::move(spelled);
            }
        }
        if (target == asset_write_target::SOURCE) {
            return core::result<void>::success();
        }
        if (files.exists(path) || (target == asset_write_target::NEW_SOURCE && registered())) {
            return invalid_args(std::format("'{}' already exists", path));
        }
        if (target == asset_write_target::NEW_SOURCE && files.exists(assets::meta_path_of(path))) {
            return invalid_args(std::format("'{}' already has a .meta file", path));
        }
        return core::result<void>::success();
    }

    core::vfs::file_system &source_files(const assets::asset_database &database, const assets::asset_id &id) {
        const std::optional<assets::asset_record> record = database.find(id);
        const std::span<const assets::asset_mount> mounts = database.mounts();
        const bool known = record.has_value() && record->mountIndex < mounts.size() &&
          mounts[record->mountIndex].fileSystem != nullptr;
        if (!known) {
            return database.vfs();
        }
        return *mounts[record->mountIndex].fileSystem;
    }

    core::result<void> require_writable(editor_context &context, std::string_view assetPath) {
        const assets::asset_database *database = context.asset_database();
        const std::optional<assets::asset_path_parts> parts = assets::split_asset_path(assetPath);
        if (database == nullptr || !parts.has_value()) {
            return core::result<void>::success();
        }
        for (const assets::asset_mount &mount : database->mounts()) {
            if (mount.name != parts->mount) {
                continue;
            }
            if (mount.readOnly) {
                return core::make_error(
                  READ_ONLY_MOUNT_CODE,
                  std::format(
                    "'{}' lies in the read-only {}:// mount (the engine's content), which no command changes; make a "
                    "copy under assets:// to change it",
                    assetPath,
                    mount.name
                  )
                );
            }
            // The commands write through the project's file system, where this mount's paths name other files.
            if (mount.fileSystem != &database->vfs()) {
                return core::make_error(
                  READ_ONLY_MOUNT_CODE,
                  std::format(
                    "'{}' lies in the {}:// mount (a module's content), which no command changes; edit the file in the "
                    "module's own folder",
                    assetPath,
                    mount.name
                  )
                );
            }
        }
        return core::result<void>::success();
    }

    core::result<std::string> file_path_for(assets::asset_database &database, std::string_view assetPath) {
        const std::optional<assets::asset_path_parts> parts = assets::split_asset_path(assetPath);
        if (!parts.has_value()) {
            return invalid_args(std::format("'{}' is not an asset path (mount://relative)", assetPath));
        }
        CONJURE_TRY_ASSIGN(const std::string relative, contained_relative_path(assetPath, *parts));
        for (const assets::asset_mount &mount : database.mounts()) {
            if (mount.name == parts->mount) {
                if (mount.rootPath.empty()) {
                    return relative;
                }
                return mount.rootPath + "/" + relative;
            }
        }
        return core::make_error(
          protocol_error_code::ASSET_NOT_FOUND,
          std::format("unknown asset mount '{}'", parts->mount)
        );
    }

    void refresh_imported_asset(editor_context &context, const assets::asset_id &id) {
        assets::asset_manager *manager = context.assets();
        if (manager == nullptr) {
            return;
        }
        if (manager->state_of(id) == assets::asset_state::FAILED) {
            manager->retry_failed(id);
        } else {
            manager->reload(id);
        }
    }

    core::result<void> take_up_returned_source(
      assets::asset_database &database,
      const assets::asset_id &id
    ) {
        const std::optional<assets::asset_record> record = database.find(id);
        const std::optional<std::string> filePath = database.file_path_of(id);
        if (!record.has_value() || !filePath.has_value() || record->is_sub_asset() ||
            record->status != assets::asset_record_status::MISSING_SOURCE) {
            return core::result<void>::success();
        }
        const core::result<void> present = database.mark_source_present(id);
        if (!present.has_value()) {
            return wrap(present.get_error());
        }
        const std::string metaPath = assets::meta_path_of(*filePath);
        if (database.vfs().exists(metaPath)) {
            return core::result<void>::success();
        }
        assets::asset_meta meta = {};
        meta.id = id;
        for (const assets::asset_record &other : database.records()) {
            if (other.parentId == id) {
                meta.subAssets.push_back({.subPath = other.subPath, .id = other.id});
            }
        }
        const core::result<void> written = assets::write_asset_meta(database.vfs(), metaPath, meta);
        if (!written.has_value()) {
            return wrap(written.get_error());
        }
        if (record->importerId.empty()) {
            return core::result<void>::success();
        }
        // Named after the table is there: set_importer keeps it and fills in the importer's default settings.
        const core::result<void> named = database.set_importer(id, record->importerId);
        return named.has_value() ? core::result<void>::success() : core::result<void>(wrap(named.get_error()));
    }

    core::result<void> import_now(
      editor_context &context,
      assets::asset_database &database,
      const assets::asset_id &id
    ) {
        if (context.engine_context().jobs == nullptr) {
            return not_available("no job system to import with");
        }
        const std::array<assets::asset_id, 1> ids = {id};
        const core::result<assets::import_report> imported = database.import(ids, *context.engine_context().jobs);
        if (!imported.has_value()) {
            return wrap(imported.get_error());
        }
        // Exactly one source was requested. For a sub-asset the database reports its primary's id.
        if (!imported.value().failures.empty()) {
            const auto &failure = imported.value().failures.front();
            return invalid_args(std::format("import of '{}' failed: {}", failure.assetPath, failure.message));
        }
        // Only this report names changed sub-assets. Callers decide whether the primary needs a reload.
        for (const assets::asset_id &changed : imported.value().changed) {
            if (changed != id) {
                refresh_imported_asset(context, changed);
            }
        }
        // Rebuilding a missing or corrupt blob with the same hash leaves it out of changed. Check the
        // imported source's own table, which can also retain IDs for children that no longer have a record.
        assets::asset_manager *manager = context.assets();
        if (manager == nullptr || manager->stats().failed == 0) {
            return core::result<void>::success();
        }
        const auto meta = database.read_meta(id);
        if (meta.has_value()) {
            for (const assets::sub_asset_entry &child : meta.value().subAssets) {
                if (child.id == id || manager->state_of(child.id) != assets::asset_state::FAILED) {
                    continue;
                }
                const auto record = database.find(child.id);
                if (record.has_value() && record->parentId == meta.value().id &&
                  record->status == assets::asset_record_status::OK) {
                    manager->retry_failed(child.id);
                }
            }
        }
        return core::result<void>::success();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Project settings

    namespace {
        // Display the setting in one line even for a key supplied by an extension.
        [[nodiscard]] std::string project_setting_name(std::string path) {
            if (path.empty()) {
                return "Project Settings";
            }
            for (char &letter : path) {
                if (letter == '_' || letter == '/' || letter == '\n' || letter == '\r') {
                    letter = ' ';
                }
            }
            path.front() = core::str::to_upper(path.front());
            return path;
        }

        [[nodiscard]] std::string first_project_setting(core::json::value patch) {
            std::string path = {};
            while (patch.is_object() && patch.size() > 0) {
                const auto first = *patch.members().begin();
                if (!path.empty()) {
                    path.push_back('/');
                }
                path += first.key;
                patch = first.item;
            }
            return project_setting_name(std::move(path));
        }

        // These three keys are one table. Merging one editor's rename with a second editor's pair edit
        // could lose a new pair or even give it a different meaning. Other extension keys remain independent.
        [[nodiscard]] bool same_collision_lists(const core::json::value &left, const core::json::value &right) {
            return left["names"] == right["names"] && left["ignore"] == right["ignore"]
              && left["retired"] == right["retired"];
        }

        [[nodiscard]] std::string setting_conflict(
          const core::json::value &expected,
          const core::json::value &current,
          const core::json::value &patch,
          const std::string &path = {},
          const core::json::value &kept = {}
        ) {
            if (expected == current || (kept.is_valid() && kept == current)) {
                return {};
            }
            if (path == "extensions/physics_layers" && !same_collision_lists(expected, current)
              && (patch.contains("names") || patch.contains("ignore") || patch.contains("retired"))) {
                return "Collision Layers";
            }
            if (!patch.is_object() || !expected.is_object() || !current.is_object()) {
                return project_setting_name(path);
            }
            for (const auto [key, item] : patch.members()) {
                const auto conflict = setting_conflict(
                  expected[key],
                  current[key],
                  item,
                  path.empty() ? std::string(key) : std::format("{}/{}", path, key),
                  kept[key]
                );
                if (!conflict.empty()) {
                    return conflict;
                }
            }
            return {};
        }

        /// <summary>
        /// Restore only the changes this pair made. Arrays and changes of type are single settings.
        /// Work in a separate document so a late conflict discards earlier changes too.
        /// </summary>
        [[nodiscard]] std::string restore_project_keys(
          const core::json::value &expected,
          const core::json::value &target,
          const core::json::value &current,
          const core::json::value &written,
          core::json::document &result,
          const std::string &path = {}
        ) {
            for (const auto [key, before] : expected.members()) {
                const auto after = target[key];
                if (before == after || current[key] == after) {
                    continue;
                }
                const auto live = current[key];
                const auto child = path.empty() ? std::string(key) : std::format("{}/{}", path, key);
                if (child == "extensions/physics_layers" && !same_collision_lists(before, after)
                  && !same_collision_lists(live, before) && !same_collision_lists(live, after)) {
                    return "Collision Layers";
                }
                if (before.is_object() && after.is_object() && live.is_object()) {
                    auto nested = core::json::document::from_value(result.root()[key]);
                    auto conflict = restore_project_keys(before, after, live, written[key], nested, child);
                    if (!conflict.empty()) {
                        return conflict;
                    }
                    result.set(key, nested);
                } else if (live != before) {
                    return project_setting_name(child);
                } else if (after.is_valid()) {
                    result.set(key, written[key]);
                } else {
                    (void) result.erase(key);
                }
            }
            for (const auto [key, after] : target.members()) {
                if (!expected.contains(key) && current[key] != after) {
                    if (current.contains(key)) {
                        return project_setting_name(std::format("{}/{}", path, key));
                    }
                    result.set(key, written[key]);
                }
            }
            return {};
        }

        [[nodiscard]] core::error project_write_refused(
          const engine::project &project,
          std::string_view setting
        ) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              "{} was changed outside Conjure. '{}' was not saved.",
              project.file_name(),
              setting
            );
        }

        [[nodiscard]] core::result<engine::project> parse_project_settings(
          const engine::project &project,
          const core::json::value &settings
        ) {
            return project.reparse(core::json::document::from_value(settings).to_string());
        }

        // Overlay the original members, including nulls. A JSON merge patch would erase those nulls.
        // At the root the project has already collected unknown keys under extensions and migrated
        // legacy rendering settings. Do not restore the old spellings of either.
        void keep_project_members(
          core::json::document &result,
          const core::json::value &raw,
          bool root,
          bool compare
        ) {
            for (const auto &member : raw.members()) {
                const auto key = member.key;
                const auto item = raw[key];   // The project reader takes the first of any duplicate keys.
                const auto saved = result.root()[key];
                if (root && (!saved.is_valid() || key == "extensions" ||
                  (key == "rendering" && item.contains("anti_aliasing")))) {
                    continue;
                }
                if (item.is_object() && saved.is_object()) {
                    auto section = core::json::document::from_value(saved);
                    keep_project_members(section, item, false, compare);
                    result.set(key, section);
                } else if (!compare || !saved.is_valid()) {
                    result.set(key, item);
                } else if (item.is_array() && saved.is_array() && item.size() == saved.size() &&
                  item.size() != 0 && item[0].is_object()) {
                    // Audio groups have defaults too. Preserve unknown members of each group.
                    auto groups = core::json::document::array();
                    auto source = item.begin();
                    for (const auto group : saved) {
                        auto entry = core::json::document::from_value(group);
                        keep_project_members(entry, *source, false, true);
                        groups.push_back(entry);
                        ++source;
                    }
                    result.set(key, groups);
                }
            }
        }
    }

    core::json::document project_settings_for_write(const engine::project &project, const core::json::value &raw) {
        auto result = project.to_json();
        keep_project_members(result, raw, true, false);
        return result;
    }

    core::json::document project_settings_for_comparison(const engine::project &project, const core::json::value &raw) {
        auto result = project.to_json();
        keep_project_members(result, raw, true, true);
        // to_json rounds the rate. Compare the actual step in both history directions, never write it as a rate.
        (void) result.set_pointer("/time/fixed_hz", project.description().time.fixedDeltaSeconds);
        return result;
    }

    std::string project_setting_label(const core::json::value &patch, const core::json::value &before) {
        if (!before.is_object()) {
            return first_project_setting(patch);
        }
        const auto changed = setting_conflict(before, patch, patch);
        if (!changed.empty()) {
            return changed;
        }
        const auto removed = setting_conflict(patch, before, before);
        return removed.empty() ? "Project Settings" : removed;
    }

    core::result<core::file_lock> lock_project_settings(const std::filesystem::path &root) {
        // Keep the persistent lock beside the other editor state. It must not become project content after
        // Undo or a refused save. Never unlink an existing file, even after an unclean shutdown.
        const auto folder = root / ".conjure";
        std::error_code error = {};
        std::filesystem::create_directory(core::native_path(folder), error);
        const auto directory = core::vfs::native_kind_of(folder);
        if (error || !directory.has_value() || directory.value() != core::vfs::native_entry_kind::DIRECTORY) {
            return io_error("Cannot lock the project file. Check the project's .conjure folder.");
        }
        const auto path = folder / "project.json.lock";
        const auto kind = core::vfs::native_kind_of(path);
        if (kind.has_value() && kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
            return io_error("Cannot lock the project file. The lock path is not a regular file.");
        }
        auto lock = core::file_lock::try_acquire(path, core::file_lock_open::CREATE);
        if (!lock.has_value()) {
            return io_error(std::format("Cannot lock the project file. {}", lock.get_error().message()));
        }
        if (!lock.value().held()) {
            return io_error("Another editor is saving the project file. Try again.");
        }
        return lock;
    }

    engine::project with_extensions_on_disk(engine::project project) {
        core::vfs::native_file_system files(project.root_directory(), true);
        const auto text = files.read_text_file(project.file_name());
        if (!text.has_value()) {
            return project;
        }
        auto onDisk = project.reparse(text.value());
        if (onDisk.has_value()) {
            project.description().extensions = std::move(onDisk.value().description().extensions);
        }
        return project;
    }

    core::result<project_settings_file> read_project_settings(
      const engine::project &project,
      const core::json::value &patch,
      bool replace,
      bool replay
    ) {
        project_settings_file file = {};
        if (!replay) {
            auto lock = lock_project_settings(project.root_directory());
            if (!lock.has_value()) {
                return io_error(std::format(
                  "{} '{}' was not saved.", lock.get_error().message(), first_project_setting(patch)
                ));
            }
            file.lock = std::move(lock).value();
        }
        const auto kind = core::vfs::native_kind_of(project.file_path());
        core::vfs::native_file_system files(project.root_directory(), true);
        if (!kind.has_value() || kind.value() != core::vfs::native_entry_kind::REGULAR_FILE) {
            return io_error(std::format(
              "{} is missing or inaccessible. '{}' was not saved.",
              project.file_name(), first_project_setting(patch)
            ));
        }
        const auto bytes = files.read_file(project.file_name());
        if (!bytes.has_value() || bytes.value().empty()) {
            return io_error(std::format(
              "{} could not be read. '{}' was not saved.",
              project.file_name(), first_project_setting(patch)
            ));
        }
        file.text.assign(reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size());
        const auto raw = core::json::document::parse(file.text);
        auto onDisk = project.reparse(file.text);
        if (!raw.has_value() || !onDisk.has_value()) {
            if (replay) {
                return io_error(project.file_name() + " cannot be read yet. Project settings were not saved.");
            }
            return project_write_refused(project, first_project_setting(patch));
        }
        file.settings = project_settings_for_write(onDisk.value(), raw.value().root());
        if (!replay) {
            auto opened = project_settings_for_comparison(project, {});
            const auto normalized = project_settings_for_comparison(onDisk.value(), {});
            const auto reading = project_settings_for_comparison(onDisk.value(), raw.value().root());
            // A full save has no patch. A replacement must also account for raw members which the
            // parsed project cannot represent. A patch keeps all members outside its own keys.
            if (replace && opened != normalized) {
                return project_write_refused(project, project_setting_label(normalized.root(), opened.root()));
            }
            if (replace && patch.is_object() && reading != normalized) {
                // Arrays are compared as a unit. Supply the same defaults on both sides
                // while checking that a replacement keeps the group's unknown members.
                const auto parsed = parse_project_settings(project, patch);
                if (!parsed.has_value()) {
                    return core::make_error(protocol_error_code::INVALID_ARGS, parsed.get_error().message());
                }
                const auto retained = project_settings_for_comparison(parsed.value(), patch);
                const auto rawConflict = setting_conflict(
                  normalized.root(), reading.root(), reading.root(), {}, retained.root()
                );
                if (!rawConflict.empty()) {
                    return project_write_refused(project, rawConflict);
                }
            }
            if (!replace) {
                // Group edits keep the raw members of every retained row, including abbreviated defaults.
                // Compare the whole list with the copy opened by this editor before replacing it.
                if (patch["audio"].contains("groups")) {
                    if (project.description().sourceGroups != onDisk.value().description().sourceGroups) {
                        return project_write_refused(project, "Sound Groups");
                    }
                    (void)opened.set_pointer("/audio/groups", reading.root()["audio"]["groups"]);
                }
                const auto conflict = setting_conflict(opened.root(), reading.root(), patch);
                if (!conflict.empty()) {
                    return project_write_refused(project, conflict);
                }
            }
        }
        file.loaded = std::move(onDisk).value();
        // Preserve exact bytes, including unrounded fixed_hz, unless the legacy key needs migration.
        file.inverse = core::json::object({{"settings", file.settings}, {"replace", true}});
        if (!raw.value().root()["rendering"].contains("anti_aliasing")) {
            file.inverse.set("settings", raw.value());
            file.inverse.set("text", file.text);
        }
        return file;
    }

    core::result<bool> prepare_project_settings(
      const engine::project &project,
      const core::json::value &opposite,
      core::json::document &args
    ) {
        const auto expected = parse_project_settings(project, opposite["settings"]);
        const auto target = parse_project_settings(project, args.root()["settings"]);
        auto live = read_project_settings(project, {}, true, true);
        if (!live.has_value()) {
            return live.get_error();
        }
        if (!expected.has_value() || !target.has_value()) {
            return io_error(project.file_name() + " could not be verified. Project settings were left alone.");
        }
        const auto before = project_settings_for_comparison(expected.value(), opposite["settings"]);
        const auto after = project_settings_for_comparison(target.value(), args.root()["settings"]);
        const auto written = project_settings_for_write(target.value(), args.root()["settings"]);
        const auto reading = project_settings_for_comparison(live.value().loaded, live.value().settings.root());
        auto merged = std::move(live.value().settings);
        const auto conflict = restore_project_keys(
          before.root(), after.root(), reading.root(), written.root(), merged
        );
        if (!conflict.empty()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", project_write_refused(project, conflict).message());
            return false;
        }
        args = core::json::object({{"settings", merged}, {"replace", true}});
        return true;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Encodings and tool output

    namespace {
        constexpr std::string_view BASE64_CHARACTERS =
          "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        constexpr std::string_view FATAL_ERROR_MARKER = ": fatal error";
        constexpr std::string_view ERROR_MARKER = ": error";
        constexpr std::string_view WARNING_MARKER = ": warning";

        [[nodiscard]] bool all_digits(std::string_view text) noexcept {
            if (text.empty()) {
                return false;
            }
            for (const char character : text) {
                if (!core::str::is_digit(character)) {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] u32 parse_number(std::string_view text) noexcept {
            u32 value = 0;
            for (const char character : text) {
                value = value * 10 + static_cast<u32>(character - '0');
            }
            return value;
        }

        /// <summary>
        /// Splits "file(12,3)" (MSVC) or "file:12:3" / "file:12" (GCC/Clang) into its parts; a prefix in
        /// neither form is the file alone.
        /// </summary>
        void parse_location(std::string_view prefix, tool_diagnostic &out) {
            prefix = core::str::trim(prefix);
            if (!prefix.empty() && prefix.back() == ')') {
                const usize open = prefix.rfind('(');
                if (open != std::string_view::npos) {
                    const std::string_view inside = prefix.substr(open + 1, prefix.size() - open - 2);
                    const usize comma = inside.find(',');
                    const std::string_view lineText =
                      comma == std::string_view::npos ? inside : inside.substr(0, comma);
                    const std::string_view columnText = comma == std::string_view::npos ? "" : inside.substr(comma + 1);
                    if (all_digits(lineText) && (columnText.empty() || all_digits(columnText))) {
                        out.file = std::string(prefix.substr(0, open));
                        out.line = parse_number(lineText);
                        out.column = columnText.empty() ? 0 : parse_number(columnText);
                        return;
                    }
                }
            }
            // GCC/Clang: strip up to two trailing ":number" groups.
            std::string_view rest = prefix;
            std::array<u32, 2> numbers = {0, 0};
            u32 found = 0;
            while (found < 2) {
                const usize colon = rest.rfind(':');
                if (colon == std::string_view::npos || !all_digits(rest.substr(colon + 1))) {
                    break;
                }
                numbers[found] = parse_number(rest.substr(colon + 1));
                ++found;
                rest = rest.substr(0, colon);
            }
            out.file = std::string(rest);
            if (found == 1) {
                out.line = numbers[0];
            } else if (found == 2) {
                out.line = numbers[1];
                out.column = numbers[0];
            }
        }
    }

    std::string base64_encode(std::span<const std::byte> bytes) {
        std::string out = {};
        out.reserve((bytes.size() + 2) / 3 * 4);
        usize index = 0;
        while (index + 2 < bytes.size()) {
            const u32 triple = (static_cast<u32>(bytes[index]) << 16) | (static_cast<u32>(bytes[index + 1]) << 8) |
              static_cast<u32>(bytes[index + 2]);
            out.push_back(BASE64_CHARACTERS[(triple >> 18) & 63]);
            out.push_back(BASE64_CHARACTERS[(triple >> 12) & 63]);
            out.push_back(BASE64_CHARACTERS[(triple >> 6) & 63]);
            out.push_back(BASE64_CHARACTERS[triple & 63]);
            index += 3;
        }
        const usize rest = bytes.size() - index;
        if (rest == 1) {
            const u32 triple = static_cast<u32>(bytes[index]) << 16;
            out.push_back(BASE64_CHARACTERS[(triple >> 18) & 63]);
            out.push_back(BASE64_CHARACTERS[(triple >> 12) & 63]);
            out.append("==");
        } else if (rest == 2) {
            const u32 triple = (static_cast<u32>(bytes[index]) << 16) | (static_cast<u32>(bytes[index + 1]) << 8);
            out.push_back(BASE64_CHARACTERS[(triple >> 18) & 63]);
            out.push_back(BASE64_CHARACTERS[(triple >> 12) & 63]);
            out.push_back(BASE64_CHARACTERS[(triple >> 6) & 63]);
            out.push_back('=');
        }
        return out;
    }

    core::result<std::vector<std::byte>> base64_decode(std::string_view text) {
        std::vector<std::byte> out = {};
        out.reserve(text.size() / 4 * 3);
        u32 buffer = 0;
        u32 bits = 0;
        usize symbols = 0;
        u32 padding = 0;
        for (const char character : text) {
            if (core::str::is_space(character)) {
                continue;
            }
            ++symbols;
            if (character == '=') {
                ++padding;
                if (padding > 2) {
                    return invalid_args("base64: more than two padding characters");
                }
                continue;
            }
            if (padding > 0) {
                return invalid_args("base64: '=' is only allowed at the end");
            }
            const usize value = BASE64_CHARACTERS.find(character);
            if (value == std::string_view::npos) {
                return invalid_args("base64: invalid character");
            }
            buffer = (buffer << 6) | static_cast<u32>(value);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                out.push_back(static_cast<std::byte>((buffer >> bits) & 0xFFu));
            }
        }
        if (symbols % 4 != 0) {
            return invalid_args("base64: the length is not a multiple of 4");
        }
        // A canonical encoder leaves the bits after the last whole byte zero; anything else is a corrupted or
        // truncated payload.
        if (bits >= 6 || (buffer & ((1u << bits) - 1u)) != 0) {
            return invalid_args("base64: non-zero bits after the last byte");
        }
        return out;
    }

    std::optional<tool_diagnostic> parse_tool_diagnostic(std::string_view line) {
        const std::string_view trimmed = core::str::trim(line);
        tool_diagnostic diagnostic = {};
        if (core::str::starts_with(trimmed, "CMake Error")) {
            diagnostic.isError = true;
            diagnostic.message = std::string(trimmed);
            return diagnostic;
        }
        if (core::str::starts_with(trimmed, "CMake Warning") || core::str::starts_with(trimmed, "CMake Deprecation")) {
            diagnostic.message = std::string(trimmed);
            return diagnostic;
        }
        // The earliest marker wins so a message mentioning the other word does not change the severity.
        usize position = std::string_view::npos;
        std::string_view marker = {};
        for (const std::string_view candidate : {FATAL_ERROR_MARKER, ERROR_MARKER, WARNING_MARKER}) {
            const usize found = trimmed.find(candidate);
            if (found != std::string_view::npos && (position == std::string_view::npos || found < position)) {
                position = found;
                marker = candidate;
            }
        }
        if (position == std::string_view::npos) {
            return std::nullopt;
        }
        // ": error" is also the head of ": error_handling"; a diagnostic continues with a space or a colon.
        std::string_view after = trimmed.substr(position + marker.size());
        if (!after.empty() && after.front() != ' ' && after.front() != ':') {
            return std::nullopt;
        }
        diagnostic.isError = marker != WARNING_MARKER;
        parse_location(trimmed.substr(0, position), diagnostic);
        after = core::str::trim(after);
        if (!after.empty() && after.front() != ':') {
            // "C2065: message" (MSVC, linker): a short alphanumeric code before the colon.
            const usize colon = after.find(':');
            const std::string_view code = colon == std::string_view::npos ? after : after.substr(0, colon);
            bool codeLike = !code.empty() && code.size() <= 16;
            for (const char character : code) {
                codeLike = codeLike && core::str::is_alnum(character);
            }
            if (codeLike) {
                diagnostic.code = std::string(code);
                after = colon == std::string_view::npos ? std::string_view() : after.substr(colon);
            }
        }
        if (!after.empty() && after.front() == ':') {
            after.remove_prefix(1);
        }
        diagnostic.message = std::string(core::str::trim(after));
        return diagnostic;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The installed editor's player (ticket #101)

    std::vector<std::string> player_entries() {
        std::vector<std::string> entries = {
          engine::export_pipeline::runtime_executable_name(),
          core::dynamic_library::decorate_name("conjure_shared"),
        };
        // engine/src/editor/CMakeLists.txt: the MSVC build links the nethost import library into conjure_shared.
#if defined(CONJURE_PLAYER_LOADS_NETHOST_DLL) && CONJURE_PLAYER_LOADS_NETHOST_DLL
        entries.emplace_back("nethost.dll");
#endif
        entries.emplace_back("shaders/index.json");
        entries.emplace_back(engine::export_pipeline::NOTICES_FILE_NAME);
        for (std::string &file : engine::export_pipeline::runtime_component_files()) {
            entries.push_back(std::move(file));
        }
        return entries;
    }

    std::string missing_player_entry(const std::filesystem::path &directory) {
        for (const std::string &entry : player_entries()) {
            std::error_code ignored = {};
            if (!std::filesystem::is_regular_file(core::native_path(directory / entry), ignored)) {
                return entry;
            }
        }
        return {};
    }

    std::vector<engine::rhi_backend_choice> player_backends(const std::filesystem::path &directory) {
        if (!holds_player(directory)) {
            return {};
        }
        // The Distribution build writes one column per enabled RHI (ConjureShaders.cmake). An old blob
        // left by another build, or an API available to the editor itself, says nothing about this player.
        const auto shaders = directory / "shaders";
        const auto index = core::json::document::parse_file(shaders / "index.json");
        if (!index.has_value() || index.value().root()["version"].as_i64(0) != 1) {
            return {};
        }
        const auto rows = index.value().root()["shaders"];
        if (!rows.is_array() || rows.size() == 0) {
            return {};
        }
        const auto present = [&shaders](std::string_view name, std::string_view suffix) {
            // The package index names files directly under shaders/. Never follow paths out of that folder.
            if (!name.ends_with(suffix) || name.find_first_of("/\\:") != std::string_view::npos ||
                name.find('\0') != std::string_view::npos) {
                return false;
            }
            const auto file = core::native_path(shaders / std::u8string(name.begin(), name.end()));
            std::error_code error = {};
            return std::filesystem::is_regular_file(file, error) && std::filesystem::file_size(file, error) > 0 &&
              !error;
        };
        bool direct3D = CONJURE_PLATFORM_WINDOWS == 1;
        bool vulkan = true;
        for (const auto row : rows) {
            const auto stage = row["stage"].as_string();
            if (row["name"].as_string().empty() || row["entry"].as_string().empty() ||
                (stage != "vertex" && stage != "pixel" && stage != "compute")) {
                return {};
            }
            direct3D = direct3D && present(row["dxil"].as_string(), ".dxil");
            vulkan = vulkan && present(row["spirv"].as_string(), ".spv");
            if (!direct3D && !vulkan) {
                return {};
            }
        }
        std::vector<engine::rhi_backend_choice> choices = {};
        if (direct3D) {
            choices.push_back(engine::rhi_backend_choice::D3D12);
        }
        if (vulkan) {
            choices.push_back(engine::rhi_backend_choice::VULKAN);
        }
        return choices;
    }

    bool holds_player(const std::filesystem::path &directory) {
        return missing_player_entry(directory).empty();
    }

    std::filesystem::path player_directory(const editor_context &context) {
        return context.engine().engine_directory() / "player";
    }

    core::result<std::filesystem::path> default_distribution_directory(const std::filesystem::path &player) {
        // symlink_status: a dangling link where player/ should be is a broken install too, not an absent one.
        std::error_code ignored = {};
        const std::filesystem::file_status status = std::filesystem::symlink_status(core::native_path(player), ignored);
        if (status.type() == std::filesystem::file_type::not_found) {
            return std::filesystem::path();
        }
        const std::string missing = missing_player_entry(player);
        if (missing.empty()) {
            return player;
        }
        const std::u8string folder = player.generic_u8string();
        return path_not_found(std::format(
          "the editor's player folder '{}' has no {}, which an exported game can need to start: reinstall Conjure, or "
          "pass distributionDirectory (copyRuntime false exports without the runtime)",
          std::string(folder.begin(), folder.end()),
          missing
        ));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Registration

    command_descriptor make_command(
      std::string name,
      std::string title,
      std::string summary,
      std::string argsSchema,
      std::string resultSchema,
      command_flags flags,
      command_handler handler
    ) {
        command_descriptor descriptor = {};
        descriptor.name = std::move(name);
        descriptor.title = std::move(title);
        descriptor.summary = std::move(summary);
        descriptor.argsSchema = std::move(argsSchema);
        descriptor.resultSchema = std::move(resultSchema);
        descriptor.flags = flags;
        descriptor.owner = "editor";
        descriptor.handler = std::move(handler);
        return descriptor;
    }

    void add_command(command_registry &registry, command_descriptor descriptor) {
        const std::string name = descriptor.name;
        const core::result<void> added = registry.add(std::move(descriptor));
        if (!added.has_value()) {
            CONJURE_LOG_ERROR(
              LOG_EDITOR,
              "built-in command '{}' was not registered: {}",
              name,
              added.get_error().message()
            );
            CONJURE_ASSERT(false, "built-in command '{}' failed to register", name);
        }
    }
}
