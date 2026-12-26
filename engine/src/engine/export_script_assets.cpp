#include "engine/export_script_assets.h"

#include "conjure/engine/engine_error.h"
#include "conjure/engine/script_source.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/script_component.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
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

    /// <summary>
    /// All script entries and the id- or path-shaped values of their fields, read together from the cooked archive.
    /// The hash is authoritative, as it is when loading an entry in the runtime.
    /// </summary>
    [[nodiscard]] core::result<engine::detail::script_document> read_script_document(
      std::span<const std::byte> payload
    ) {
        const std::string_view text(reinterpret_cast<const char *>(payload.data()), payload.size());
        CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse(text));
        engine::detail::script_document found = {};
        for (const value entity : document.root()["archive"]["entities"]) {
            const value components = entity["components"];
            for (const value script : components[scripting::SCRIPT_COMPONENT_NAME]["scripts"]) {
                engine::detail::script_asset_value where = {
                    .entity = std::string(components[NAME_COMPONENT]["value"].as_string()),
                    .script = std::string(script["class"].as_string()),
                };
                const u64 named = where.script.empty() ? 0 : core::hash::fnv1a64(where.script);
                const u64 hash = script["hash"].is_number() ? script["hash"].as_u64() : named;
                if (hash != 0) {
                    found.entries.push_back({where.entity, named == hash ? where.script : "", hash});
                }
                for (const auto field : script["fields"].members()) {
                    if (names_entities(script, field.key)) {
                        continue;
                    }
                    where.field = std::string(field.key);
                    collect_values(field.item, where, found.values);
                }
            }
        }
        return found;
    }

    struct export_script_class {
        std::string name = {};
        script_section_facts facts = {.mayBeMissing = true};
        bool changedFile = false;
    };

    /// <summary>
    /// An export never loads project code. A name the compiler alone saw, or a file that has changed since it saw
    /// the name, is not proof of a missing script. Keep the noted names too, for older scenes that stored only hashes.
    /// </summary>
    [[nodiscard]] bool read_export_classes(
      const std::filesystem::path &projectRoot,
      std::span<const project_script> scripts,
      std::map<u64, export_script_class> &classes
    ) {
        std::map<std::string_view, u64> hashes = {};
        for (const project_script &script : scripts) {
            const csharp::source_file file = csharp::read_project_source(script);
            if (!file.isComplete) {
                return false;
            }
            hashes.emplace(script.assetPath, script.hash);
            for (const csharp::class_declaration &declaration : file.classes) {
                if (!declaration.isFileLocal) {
                    classes[core::hash::fnv1a64(declaration.fullName)].facts.isDeclared = true;
                }
            }
        }
        const core::result<core::json::document> noted =
          core::json::document::parse_file(script_artifacts_folder(projectRoot) / "classes.json");
        if (!noted.has_value() || noted.value().root()["schema_version"].as_u64() != 1) {
            return true;
        }
        for (const value entry : noted.value().root()["classes"]) {
            const std::string_view name = entry["name"].as_string();
            if (name.empty()) {
                continue;
            }
            export_script_class &known = classes[core::hash::fnv1a64(name)];
            known.name = name;
            const std::string_view path = entry["file"].as_string();
            const auto current = hashes.find(path);
            const std::optional<u64> hash = core::str::parse_integer<u64>(entry["hash"].as_string(), 16);
            known.facts.mayBeMissing = !path.empty() && (current == hashes.end() || hash == current->second);
            known.changedFile = !path.empty() && current != hashes.end() && hash.has_value() &&
              *hash != current->second;
        }
        return true;
    }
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
    mScriptDocuments.clear();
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
            core::result<script_document> values = read_script_document(blob.value().payload);
            if (!values.has_value()) {
                return core::make_error(
                  engine_error::EXPORT_FAILED,
                  std::format("reading the script fields of '{}': {}", path, values.get_error().to_string())
                );
            }
            read = mRead.emplace(id, std::move(values).value()).first;
        }
        if (!read->second.entries.empty()) {
            mScriptDocuments.push_back(id);
        }
        std::vector<const script_asset_value *> missing = {};
        for (const script_asset_value &where : read->second.values) {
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

void engine::detail::script_asset_use::warn_missing_scripts(
  const std::filesystem::path &projectRoot,
  std::span<const project_script> scripts,
  std::span<const u64> loadedClasses,
  std::vector<std::string> &warnings,
  std::vector<std::string> &afterBuild
) const {
    if (mScriptDocuments.empty()) {
        return;
    }
    // A module can supply a loaded class absent from the project's note. For a noted class, its own file decides.
    std::map<u64, export_script_class> classes = {};
    for (const u64 hash : loadedClasses) {
        classes[hash].facts.mayBeMissing = false;
    }
    if (!read_export_classes(projectRoot, scripts, classes)) {
        return;
    }
    for (const assets::asset_id &id : mScriptDocuments) {
        const std::string path = mDatabase->asset_path_of(id).value_or(std::string());
        for (const script_reference &entry : mRead.find(id)->second.entries) {
            const export_script_class &known = classes[entry.hash];
            // An edit in the last known file is settled only if this export builds the project's scripts.
            script_section_facts facts = known.facts;
            facts.mayBeMissing = facts.mayBeMissing || known.changedFile;
            if (script_section_status(facts) != script_section_state::MISSING) {
                continue;
            }
            const std::string &name = entry.name.empty() ? known.name : entry.name;
            const std::string object = entry.entity.empty() ? "an unnamed object" : std::format("'{}'", entry.entity);
            auto &destination = known.changedFile ? afterBuild : warnings;
            destination.push_back(std::format(
              "Missing Script: {} on {} in '{}'.", name.empty() ? "unknown class" : name, object, path
            ));
        }
    }
}
