#include "engine/export_script_assets.h"

#include "conjure/engine/engine_error.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/script_component.h"

#include <algorithm>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    using core::json::value;

    constexpr std::string_view NAME_COMPONENT = "conjure.scene.name";

    /// <summary>
    /// Adds the ids and paths in 'item' and in what it holds; 'where' names the entity, the script and the field.
    /// </summary>
    void collect_values(
      const value &item,
      const engine::detail::script_asset_value &where,
      std::vector<engine::detail::script_asset_value> &out
    ) {
        if (item.is_string()) {
            const std::string_view text = item.as_string();
            const std::optional<core::uuid> id = core::uuid::parse(text);
            if (id.has_value() && !id->is_null()) {
                out.push_back(where);
                out.back().id = *id;
            } else if (core::vfs::mount_table::split(text).has_value()) {
                out.push_back(where);
                out.back().path = std::string(text);
            }
            return;
        }
        if (item.is_array()) {
            for (const value element : item) {
                collect_values(element, where, out);
            }
            return;
        }
        for (const auto member : item.members()) {
            collect_values(member.item, where, out);
        }
    }

    [[nodiscard]] bool names_entities(const value &script, std::string_view field) {
        for (const value name : script["entityFields"]) {
            if (name.as_string() == field) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// A script field as the export's messages name it, in the scene or prefab 'documentPath'.
    /// </summary>
    [[nodiscard]] std::string script_field_text(
      const engine::detail::script_asset_value &where,
      std::string_view documentPath
    ) {
        const std::string script = where.script.empty() ? "a script" : std::format("script '{}'", where.script);
        const std::string entity = where.entity.empty() ? "an entity" : std::format("'{}'", where.entity);
        return std::format("field '{}' of {} on {} in '{}'", where.field, script, entity, documentPath);
    }

    [[nodiscard]] std::string missing_asset_text(
      const engine::detail::script_asset_value &where,
      std::string_view documentPath
    ) {
        // The field may be any text that looks like an id, so no more is said than what is known.
        const std::string held =
          where.path.empty() ? std::format("the id {}", where.id) : std::format("the path '{}'", where.path);
        return std::format(
          "{} holds {}, which is no asset of this project",
          script_field_text(where, documentPath),
          held
        );
    }

    /// <summary>
    /// True when 'path' begins with the name of a mount of 'database' ("assets://"), so that it can only mean an asset.
    /// </summary>
    [[nodiscard]] bool is_in_a_mount(const assets::asset_database &database, std::string_view path) {
        const auto parts = core::vfs::mount_table::split(path);
        const std::span<const assets::asset_mount> mounts = database.mounts();
        const auto isItsMount = [&parts](const assets::asset_mount &mount) {
            return mount.name == parts.value().first;
        };
        return parts.has_value() && std::any_of(mounts.begin(), mounts.end(), isItsMount);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Free functions

core::result<std::vector<engine::detail::script_asset_value>> conjure::engine::detail::read_script_asset_values(
  std::span<const std::byte> payload
) {
    const std::string_view text(reinterpret_cast<const char *>(payload.data()), payload.size());
    CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse(text));
    std::vector<script_asset_value> found = {};
    for (const value entity : document.root()["archive"]["entities"]) {
        const value components = entity["components"];
        for (const value script : components[scripting::SCRIPT_COMPONENT_NAME]["scripts"]) {
            script_asset_value where = {};
            where.entity = std::string(components[NAME_COMPONENT]["value"].as_string());
            where.script = std::string(script["class"].as_string());
            for (const auto field : script["fields"].members()) {
                if (names_entities(script, field.key)) {
                    continue;
                }
                where.field = std::string(field.key);
                collect_values(field.item, where, found);
            }
        }
    }
    return found;
}


/*===========================================================================*/
/*===========================================================================*/
// script_asset_use

engine::detail::script_asset_use::script_asset_use(
  const assets::asset_database &database,
  const assets::asset_cache &cache
) noexcept :
    mDatabase(&database),
    mCache(&cache) {}

core::result<std::vector<assets::asset_id>> engine::detail::script_asset_use::extend(
  std::span<const assets::asset_id> closure
) {
    constexpr assets::asset_type_id SCENE_TYPE = assets::make_asset_type_id(scene::SCENE_ASSET_TYPE_NAME);
    constexpr assets::asset_type_id PREFAB_TYPE = assets::make_asset_type_id(scene::PREFAB_ASSET_TYPE_NAME);
    mWarnings.clear();
    mUsers.clear();
    std::vector<assets::asset_id> named = {};
    for (const assets::asset_id &id : closure) {
        const std::optional<assets::asset_record> record = mDatabase->find(id);
        // A member whose last import failed keeps its previous blob, and the cook fails it with that import's error.
        if (!record.has_value() || (record->type != SCENE_TYPE && record->type != PREFAB_TYPE)
            || record->status != assets::asset_record_status::OK) {
            continue;
        }
        const std::string path = mDatabase->asset_path_of(id).value_or(std::string());
        auto read = mRead.find(id);
        if (read == mRead.end()) {
            const core::result<assets::cooked_blob> blob = mCache->read(id);
            if (!blob.has_value()) {
                // A member without a cooked blob fails the cook itself.
                continue;
            }
            core::result<std::vector<script_asset_value>> values = read_script_asset_values(blob.value().payload);
            if (!values.has_value()) {
                return core::make_error(
                  engine_error::EXPORT_FAILED,
                  std::format("reading the script fields of '{}': {}", path, values.get_error().to_string())
                );
            }
            read = mRead.emplace(id, std::move(values).value()).first;
        }
        std::vector<const script_asset_value *> missing = {};
        for (const script_asset_value &where : read->second) {
            const std::optional<assets::asset_id> asked =
              where.path.empty() ? std::optional(where.id) : mDatabase->find_by_path(where.path);
            const std::optional<assets::asset_record> target =
              asked.has_value() ? mDatabase->find(*asked) : std::nullopt;
            if (target.has_value() && target->status != assets::asset_record_status::MISSING_SOURCE) {
                named.push_back(*asked);
                mUsers[*asked].push_back(script_field_text(where, path));
                continue;
            }
            const bool isKnown = std::any_of(missing.begin(), missing.end(), [&where](const script_asset_value *known) {
                return known->id == where.id && known->path == where.path;
            });
            if (!isKnown && (where.path.empty() || is_in_a_mount(*mDatabase, where.path))) {
                missing.push_back(&where);
                mWarnings.push_back(missing_asset_text(where, path));
            }
        }
    }
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    return named;
}
