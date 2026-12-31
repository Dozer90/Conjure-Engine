#include "engine/export_script_assets.h"

#include "conjure/engine/engine_error.h"
#include "conjure/engine/script_source.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/script_component.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_fields.h"
#endif

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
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
        const auto type = where.component ? "component" : "script";
        const std::string script = where.script.empty() ? "a script" : std::format("{} '{}'", type, where.script);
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

    void collect_components(
      const value &components,
      bool changes,
      const csharp::asset_members &schemas,
      const assets::asset_database &database,
      engine::detail::script_document &found
    ) {
        const value name = components[NAME_COMPONENT];
        const auto entity = (changes ? name["set"] : name)["value"].as_string();
        for (const auto component : components.members()) {
            const auto known = schemas.find(component.key);
            if (component.key.ends_with(":off") ||
                (known == schemas.end() ? component.key.starts_with("conjure.") : known->second.empty())) {
                continue;
            }
            const auto collect = [&](const value &values) {
                for (const auto field : values.members()) {
                    if (!field.item.is_string() || (known != schemas.end() && !known->second.contains(field.key))) {
                        continue;
                    }
                    // A component from an unavailable assembly has no schema. Only take a direct
                    // UUID the database knows. Never guess from an engine GUID or a nested value.
                    const auto id = core::uuid::parse(field.item.as_string());
                    if (!id || id->is_null() || (known == schemas.end() && !database.find(*id))) {
                        continue;
                    }
                    found.values.push_back({
                      .entity = std::string(entity),
                      .script = std::string(component.key),
                      .field = std::string(field.key),
                      .id = *id,
                      .component = true
                    });
                }
            };
            if (changes) {
                collect(component.item["set"]);
                collect(component.item["add"]);
            } else {
                collect(component.item);
            }
        }
    }

    void collect_defaults(
      const engine::detail::export_script_class &known,
      const value &script,
      engine::detail::script_asset_value where,
      engine::detail::script_document &found
    ) {
        using kind = scripting::script_field_kind;
        where.script = known.name;
        for (const auto &field : known.fields) {
            const auto scalar = field.kind == kind::LIST ? field.elementKind : field.kind;
            if ((scalar != kind::ASSET && scalar != kind::STRING) || names_entities(script, field.name)) {
                continue;
            }
            const auto own = script["fields"][field.name];
            // The existing walk already collected a compatible override. An empty id or list
            // is also an override. Only use the default the script would actually receive.
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (scripting::is_value_compatible(field.kind, field.elementKind, own)) {
                continue;
            }
#else
            if (field.kind == kind::LIST ? own.is_array() : own.is_string()) {
                continue;
            }
#endif
            where.field = field.name;
            where.textDefault = scalar == kind::STRING;
            collect_values(field.defaultValue.root(), where, found.values);
        }
    }

    /// <summary>
    /// The values of 'fields' that are no entity fields of 'from' (an entry, or the row of a change that sets them).
    /// </summary>
    void read_script_fields(
      const value &fields,
      const value &from,
      const engine::detail::export_script_class *known,
      engine::detail::script_asset_value where,
      engine::detail::script_document &found
    ) {
        for (const auto field : fields.members()) {
            if (names_entities(from, field.key)) {
                continue;
            }
            where.field = std::string(field.key);
            where.textField = known != nullptr &&
              std::ranges::any_of(known->fields, [&](const auto &member) {
                  using kind = scripting::script_field_kind;
                  const auto scalar = member.kind == kind::LIST ? member.elementKind : member.kind;
                  return member.name == field.key && scalar == kind::STRING;
              });
            collect_values(field.item, where, found.values);
        }
    }

    /// <summary>
    /// One script entry of the entity named 'entity', and the values of its fields. The hash is authoritative, as it
    /// is when loading an entry in the runtime.
    /// </summary>
    void read_script_entry(
      const value &script,
      std::string_view entity,
      const engine::detail::export_script_types &types,
      engine::detail::script_document &found
    ) {
        const engine::detail::script_asset_value where = {
            .entity = std::string(entity),
            .script = std::string(script["class"].as_string()),
        };
        const u64 named = where.script.empty() ? 0 : core::hash::fnv1a64(where.script);
        const u64 hash = script["hash"].is_number() ? script["hash"].as_u64() : named;
        const auto known = types.classes.find(hash);
        if (hash != 0) {
            found.entries.push_back({where.entity, named == hash ? where.script : "", hash});
            if (known != types.classes.end()) {
                collect_defaults(known->second, script, where, found);
            }
        }
        const auto *type = known == types.classes.end() ? nullptr : &known->second;
        read_script_fields(script["fields"], script, type, where, found);
    }

    /// <summary>
    /// The script entries of one entity's 'components', as an entity of either version and an added component hold
    /// them.
    /// </summary>
    void read_script_components(
      const value &components,
      const engine::detail::export_script_types &types,
      const assets::asset_database &database,
      engine::detail::script_document &found
    ) {
        collect_components(components, false, types.components, database, found);
        const std::string_view entity = components[NAME_COMPONENT]["value"].as_string();
        for (const value script : components[scripting::SCRIPT_COMPONENT_NAME]["scripts"]) {
            read_script_entry(script, entity, types, found);
        }
    }

    /// <summary>
    /// What one entry of "changes" says about the scripts of a part of a copy: a script component it adds or sets
    /// whole, an entry a list row adds, and the fields a list row sets on an entry of the prefab inside (that entry
    /// is the inner prefab's, so only the values are this file's). The part's name is known only if the change sets
    /// it.
    /// </summary>
    void read_script_change(
      const value &components,
      const engine::detail::export_script_types &types,
      const assets::asset_database &database,
      engine::detail::script_document &found
    ) {
        collect_components(components, true, types.components, database, found);
        const value name = components[NAME_COMPONENT]["set"]["value"];
        const std::string_view entity = name.is_string() ? name.as_string() : std::string_view();
        const value edit = components[scripting::SCRIPT_COMPONENT_NAME];
        for (const std::string_view whole : {"set", "add"}) {
            for (const value script : edit[whole]["scripts"]) {
                read_script_entry(script, entity, types, found);
            }
        }
        for (const value row : edit["list"]) {
            if (row["add"].is_object()) {
                read_script_entry(row["add"], entity, types, found);
            } else {
                // Defaults and class use belong to the prefab. This row supplies only the fields it sets.
                const auto known = types.classes.find(row["hash"].as_u64());
                const auto *type = known == types.classes.end() ? nullptr : &known->second;
                read_script_fields(row["set"], row, type, {.entity = std::string(entity)}, found);
            }
        }
    }

    /// <summary>
    /// All script entries and the id- or path-shaped values of their fields, read together from the cooked text of
    /// a scene or prefab of either version: the entities of a version 1 archive, or a version 2 file's own parts
    /// and its changes. Fails on a payload that is neither, so that a later layout is not read as a file without
    /// scripts.
    /// </summary>
    [[nodiscard]] core::result<engine::detail::script_document> read_script_document(
      std::span<const std::byte> payload,
      const engine::detail::export_script_types &types,
      const assets::asset_database &database
    ) {
        const std::string_view text(reinterpret_cast<const char *>(payload.data()), payload.size());
        CONJURE_TRY_ASSIGN(const core::json::document document, core::json::document::parse(text));
        const value root = document.root();
        engine::detail::script_document found = {};
        if (root["archive"].is_object()) {
            for (const value entity : root["archive"]["entities"]) {
                read_script_components(entity["components"], types, database, found);
            }
            return found;
        }
        CONJURE_TRY_ASSIGN(const u32 version, scene::read_file_version(root));
        if (version != scene::NESTED_FORMAT_VERSION) {
            return core::make_error(
              engine_error::EXPORT_FAILED,
              "a version {} file without an archive is no scene or prefab this export can read",
              version
            );
        }
        for (const value entity : root["entities"]) {
            read_script_components(entity["components"], types, database, found);
        }
        for (const value change : root["changes"]) {
            read_script_change(change["components"], types, database, found);
        }
        return found;
    }

    // The build note contains only data. Only a matching file and hash can supply defaults.
    void read_export_classes(
      const std::filesystem::path &projectRoot,
      const std::map<std::string_view, u64> &hashes,
      std::map<u64, engine::detail::export_script_class> &classes
    ) {
        const auto noted = core::json::document::parse_file(script_artifacts_folder(projectRoot) / "classes.json");
        if (!noted.has_value() || noted.value().root()["schema_version"].as_u64() != 1) {
            return;
        }
        for (const value entry : noted.value().root()["classes"]) {
            const std::string_view name = entry["name"].as_string();
            if (name.empty()) {
                continue;
            }
            auto &known = classes[core::hash::fnv1a64(name)];
            known.name = name;
            const std::string_view path = entry["file"].as_string();
            const auto current = hashes.find(path);
            const auto hash = core::str::parse_integer<u64>(entry["hash"].as_string(), 16);
            known.facts.mayBeMissing = !path.empty() && (current == hashes.end() || hash == current->second);
            known.changedFile = !path.empty() && current != hashes.end() && hash.has_value() &&
              *hash != current->second;
            if (path.empty() || current == hashes.end() || hash != current->second || !known.fields.empty()) {
                continue;
            }
            using kind = scripting::script_field_kind;
            for (const value item : entry["fields"]) {
                const bool list = item["kind"].as_string() == "LIST";
                const auto type = item[list ? "elementKind" : "kind"].as_string();
                if ((type != "ASSET" && type != "STRING") || item["name"].as_string().empty() ||
                    !item["default"].is_valid()) {
                    continue;
                }
                const auto scalar = type == "ASSET" ? kind::ASSET : kind::STRING;
                known.fields.push_back({
                  .name = std::string(item["name"].as_string()),
                  .kind = list ? kind::LIST : scalar,
                  .elementKind = scalar,
                  .defaultValue = core::json::document::from_value(item["default"])
                });
            }
        }
    }

    // Use the same fallback as the cooker for a new file or an unrecognised importer id.
    [[nodiscard]] const assets::asset_importer *packing_importer(
      const assets::asset_database &database, const assets::asset_record &record
    ) {
        if (record.status == assets::asset_record_status::MISSING_SOURCE) {
            return nullptr;
        }
        const auto *importer = database.importers().find(record.importerId);
        if (importer == nullptr) {
            importer = database.importers().find_for_path(record.relativePath);
        }
        return importer != nullptr && !importer->never_packed() ? importer : nullptr;
    }

    // Always Export names files, not their parts. On a cold export, a scene or prefab
    // can already be recognised by its importer even before its first successful import.
    class covered_paths {
        private:
            struct candidate {
                bool included = false;
                bool sceneFile = false;
                bool prefabFile = false;
            };
            std::map<std::string, candidate, std::less<>> mPaths = {};
            const assets::asset_database &mDatabase;
            std::span<const assets::asset_id> mIncluded;

            void index_files() {
                const std::set<assets::asset_id> included(mIncluded.begin(), mIncluded.end());
                for (const auto &record : mDatabase.records()) {
                    if (record.is_sub_asset()) {
                        continue;
                    }
                    const auto *importer = packing_importer(mDatabase, record);
                    if (importer == nullptr) {
                        continue;
                    }
                    if (const auto path = mDatabase.asset_path_of(record.id)) {
                        mPaths.emplace(*path, candidate{
                          included.contains(record.id),
                          importer->id() == scene::SCENE_IMPORTER_ID ||
                            record.type == assets::make_asset_type_id(scene::SCENE_ASSET_TYPE_NAME),
                          importer->id() == scene::PREFAB_IMPORTER_ID ||
                            record.type == assets::make_asset_type_id(scene::PREFAB_ASSET_TYPE_NAME)
                        });
                    }
                }
            }

        public:
            covered_paths(const assets::asset_database &database, std::span<const assets::asset_id> included) :
                mDatabase(database),
                mIncluded(included) {}

            [[nodiscard]] bool covers(std::string_view prefix, csharp::source_use use) {
                // The cooker includes every part of a listed model. The index contains the file only.
                prefix = prefix.substr(0, prefix.find('#'));
                if (mIncluded.empty()) {
                    return false;
                }
                if (mPaths.empty()) {
                    index_files();
                }
                bool matched = false;
                auto first = mPaths.lower_bound(prefix);
                for (; first != mPaths.end() && first->first.starts_with(prefix); ++first) {
                    const auto &file = first->second;
                    if ((use == csharp::source_use::SCENE_LOAD && !file.sceneFile) ||
                        (use == csharp::source_use::PREFAB_FIND && !file.prefabFile)) {
                        continue;
                    }
                    if (!file.included) {
                        return false;
                    }
                    matched = true;
                }
                return matched;
            }
    };

    // A class added only by code contributes no scene document. Keep its compiled default here
    // with the source location, provided that the declaration still matches the assembly.
    [[nodiscard]] bool source_defaults(
      const engine::detail::export_script_types &types,
      const csharp::asset_members &derived,
      const csharp::asset_site &site,
      std::vector<engine::detail::script_asset_value> &values
    ) {
        const auto read = [&](const engine::detail::export_script_class &known) {
            if (known.changedFile) {
                return false;
            }
            using kind = scripting::script_field_kind;
            for (const auto &field : known.fields) {
                const auto scalar = field.kind == kind::LIST ? field.elementKind : field.kind;
                if (field.name == site.name && scalar == kind::ASSET && field.defaultValue.root().is_valid()) {
                    collect_values(field.defaultValue.root(), {}, values);
                    return true;
                }
            }
            return false;
        };
        const auto &classes = types.classes;
        const auto entry = classes.find(core::hash::fnv1a64(site.owner));
        if (entry != classes.end() && entry->second.name == site.owner) {
            return read(entry->second);
        }

        // Abstract bases have no compiled entry. Each directly derived class may supply its own value.
        bool found = false;
        if (const auto children = derived.find(site.owner); children != derived.end()) {
            for (const auto &child : children->second) {
                const auto known = classes.find(core::hash::fnv1a64(child));
                if (known != classes.end() && known->second.name == child && read(known->second)) {
                    found = true;
                }
            }
        }
        return found;
    }

    [[nodiscard]] std::string code_owner(std::string owner) {
        std::replace(owner.begin(), owner.end(), '+', '.');
        return owner;
    }

    // The source spells a nested type with dots. The runtime keeps '+' in the class key.
    class source_names {
        private:
            csharp::asset_members mConstants = {};
            csharp::asset_members mBases = {};
            csharp::asset_members mReferences = {};
            csharp::asset_members mStrings = {};
            std::set<std::string, std::less<>> mDottedReferences = {};
            std::set<std::string, std::less<>> mDottedStrings = {};
            csharp::asset_members mReported = {};

            [[nodiscard]] bool in_scope(
              const csharp::asset_members &members, const std::string &owner, const std::string &symbol
            ) const {
                const auto declares = [&](const std::string &type) {
                    const auto names = members.find(type);
                    return names != members.end() && names->second.contains(symbol);
                };
                const auto bases = mBases.find(owner);
                return declares(owner) || (bases != mBases.end() && std::ranges::any_of(bases->second, declares));
            }

            [[nodiscard]] bool typed(const std::string &owner, const std::string &symbol) const {
                if (const auto dot = symbol.rfind('.'); dot != std::string::npos) {
                    // The receiver's type is unknown. A conflicting string declaration keeps the warning.
                    const auto last = std::string_view(symbol).substr(dot + 1);
                    return mDottedReferences.contains(last) && !mDottedStrings.contains(last);
                }
                return in_scope(mReferences, owner, symbol) && !in_scope(mStrings, owner, symbol);
            }

        public:
            void add_base(const std::string &owner, const std::string &base) {
                mBases[owner].insert(base);
            }

            void collect(const csharp::source_assets &code) {
                for (const auto &[owner, names] : code.references) {
                    mReferences[owner].insert(names.begin(), names.end());
                    mDottedReferences.insert(names.begin(), names.end());
                }
                for (const auto &[owner, names] : code.strings) {
                    mStrings[owner].insert(names.begin(), names.end());
                    mDottedStrings.insert(names.begin(), names.end());
                }
                for (const auto &[qualified, values] : code.constants) {
                    const auto key = code_owner(qualified);
                    std::string_view name = key;
                    for (;;) {
                        mConstants[std::string(name)].insert(values.begin(), values.end());
                        const auto dot = name.find('.');
                        if (dot == std::string_view::npos) {
                            break;
                        }
                        name.remove_prefix(dot + 1);
                    }
                }
            }

            [[nodiscard]] bool resolved(csharp::asset_site &site, const auto &pack) const {
                if (site.symbol.empty() || in_scope(mStrings, site.owner, site.symbol)) {
                    return false;
                }
                if (!site.prefixOnly && site.use == csharp::source_use::SCENE_LOAD) {
                    if (!site.alternative.empty()) {
                        return typed(site.owner, site.symbol) && typed(site.owner, site.alternative);
                    }
                    if (typed(site.owner, site.symbol)) {
                        return true;
                    }
                }
                auto constant = mConstants.find(code_owner(site.owner) + "." + site.symbol);
                if (constant == mConstants.end()) {
                    constant = mConstants.find(site.symbol);
                }
                if (constant == mConstants.end()) {
                    return false;
                }
                const auto &paths = constant->second;
                if (paths.size() != 1) {
                    // The receiver is unclear. Try every possible file, even after a miss.
                    if (site.suffix.empty()) {
                        return false;
                    }
                    bool complete = true;
                    for (const auto &prefix : paths) {
                        if (!pack(prefix + site.suffix)) {
                            complete = false;
                        }
                    }
                    return complete;
                }
                site.path = *paths.begin();
                return !site.prefixOnly;
            }

            // Both overloads may call Scene.Load(level). Once the name is ambiguous, warn once for it.
            [[nodiscard]] bool repeated_overload(const csharp::asset_site &site) {
                return site.use == csharp::source_use::SCENE_LOAD && !site.prefixOnly &&
                  in_scope(mReferences, site.owner, site.symbol) && in_scope(mStrings, site.owner, site.symbol) &&
                  !mReported[site.owner].insert(site.symbol).second;
            }
    };
}


/*===========================================================================*/
/*===========================================================================*/
// script_asset_use

engine::detail::script_asset_use::script_asset_use(
  const assets::asset_database &database,
  const assets::asset_cache &cache,
  export_script_types types,
  const std::filesystem::path &projectRoot,
  std::span<const project_script> scripts,
  std::span<const assets::asset_id> included,
  bool includeAll
) :
    mDatabase(&database),
    mCache(&cache),
    mTypes(std::move(types)) {
    covered_paths listed(database, included);
    source_names names = {};
    std::vector<std::pair<std::string_view, csharp::asset_site>> pending = {};
    std::map<std::string_view, u64> hashes = {};
    csharp::asset_members derived = {};
    const auto keep = [&](std::string_view path, const csharp::asset_site &site, const assets::asset_id &id) {
        const auto record = database.find(id);
        if (!record || packing_importer(database, *record) == nullptr) {
            return false;
        }
        mSourceUsers[id].push_back(std::format("{}, line {}, {}", path, site.line, site.name));
        return true;
    };
    for (const project_script &script : scripts) {
        csharp::source_assets code = {};
        const auto file = csharp::read_project_source(script, &code);
        if (!file.isComplete) {
            mComplete = false;
            if (!includeAll && script.use == script_use::COMPILED) {
                mFileHints.emplace(mSourceWarnings.size(), export_file_hint{});
                mSourceWarnings.push_back(std::format(
                  "Could not check all of {} for assets. Add files it uses to Always Export.", script.assetPath
                ));
            }
        } else {
            hashes.emplace(script.assetPath, script.hash);
        }
        for (const auto &declaration : file.classes) {
            if (!declaration.isFileLocal) {
                mTypes.classes[core::hash::fnv1a64(declaration.fullName)].facts.isDeclared = true;
                if (script.use == script_use::COMPILED) {
                    const auto &name = declaration.fullName;
                    for (const auto &base : declaration.baseNames) {
                        derived[base].insert(name);
                        names.add_base(name, base);
                        const auto dot = name.find_last_of(".+");
                        if (dot != std::string::npos && base.find('.') == std::string::npos) {
                            const std::string qualified = name.substr(0, dot + 1) + base;
                            derived[qualified].insert(name);
                            names.add_base(name, qualified);
                        }
                    }
                }
            }
        }
        if (script.use != script_use::COMPILED) {
            continue;
        }
        for (const auto &[name, members] : code.components) {
            auto &schema = mTypes.components[name];
            schema.insert(members.begin(), members.end());
        }
        names.collect(code);
        for (auto &site : code.sites) {
            if (site.use == csharp::source_use::UNREADABLE_PATH) {
                mFileHints.emplace(mSourceWarnings.size(), export_file_hint{.type = std::string(site.fileType)});
                mSourceWarnings.push_back(std::format(
                  "{}, line {}, {} cannot read the path {}. Add the file to Always Export.",
                  script.assetPath, site.line, site.name, site.path
                ));
                continue;
            }
            const bool called = site.use == csharp::source_use::PATH_LITERAL;
            if (!called && site.use != csharp::source_use::LITERAL) {
                if (!includeAll || site.use != csharp::source_use::FIELD_DEFAULT) {
                    pending.emplace_back(script.assetPath, std::move(site));
                }
                continue;
            }
            if (site.id.is_null() && !is_in_a_mount(database, site.path)) {
                continue;
            }
            const auto id = site.id.is_null() ? database.find_by_path(site.path) : std::optional(site.id);
            if ((!id || !keep(script.assetPath, site, *id)) && called) {
                mSourceWarnings.push_back(std::format(
                  "{}, line {}, {} cannot use '{}' in the export. Check the path, and that the file is imported.",
                  script.assetPath, site.line, site.name, site.path
                ));
            }
        }
    }
    read_export_classes(projectRoot, hashes, mTypes.classes);
    for (auto &[path, site] : pending) {
        if (site.use == csharp::source_use::FIELD_DEFAULT) {
            std::vector<script_asset_value> values = {};
            if (!source_defaults(mTypes, derived, site, values)) {
                mFileHints.emplace(mSourceWarnings.size(), export_file_hint{
                  .type = std::string(site.fileType), .line = site.line
                });
                mSourceWarnings.push_back(std::format(
                  "{}, line {}, {} has an unknown asset default. Add files it can use to Always Export.",
                  path, site.line, site.name
                ));
            }
            for (const auto &item : values) {
                const auto id = item.id.is_null() ? database.find_by_path(item.path) : std::optional(item.id);
                if (id) {
                    (void) keep(path, site, *id);
                }
            }
            continue;
        }
        const auto pack = [&](std::string_view file) {
            const auto id = database.find_by_path(file);
            return id && keep(path, site, *id);
        };
        if (names.resolved(site, pack)) {
            continue;
        }
        // Even a whole-project cook omits engine shapes and skies unless something asks for them.
        // The computed part can start inside the mount, even in the middle of "://".
        const auto partial = [prefix = std::string_view(site.path)](std::string_view mount) {
            return !prefix.empty() && (mount.starts_with(prefix) ||
              (prefix.starts_with(mount) && std::string_view("://").starts_with(prefix.substr(mount.size()))));
        };
        const bool enginePath = site.path.starts_with("engine://") || partial("engine");
        if (!enginePath && (includeAll || (!site.path.empty() && !is_in_a_mount(database, site.path) &&
          std::ranges::none_of(database.mounts(), partial, &assets::asset_mount::name)))) {
            continue;
        }
        if (!site.path.empty() && !site.suffix.empty() && pack(site.path + site.suffix)) {
            continue;
        }
        if (listed.covers(site.path, site.use) || names.repeated_overload(site)) {
            continue;
        }
        mFileHints.emplace(mSourceWarnings.size(), export_file_hint{
          .type = std::string(site.fileType), .prefix = site.path, .script = std::string(path), .line = site.line
        });
        const auto from = site.path.empty() ? std::string() : std::format(" from '{}'", site.path);
        mSourceWarnings.push_back(std::format(
          "{}, line {}, {} builds an asset path{}. Add the files it can use to Always Export.",
          path, site.line, site.name, from
        ));
    }
}

void engine::detail::script_asset_use::append_warnings(export_report &report) const {
    // extend() puts the source warnings first, ahead of the last closure's missing references.
    for (const auto &[index, hint] : mFileHints) {
        if (index < mWarnings.size()) {
            report.fileHints.emplace(report.warnings.size() + index, hint);
        }
    }
    report.warnings.insert(report.warnings.end(), mWarnings.begin(), mWarnings.end());
}

core::result<std::vector<assets::asset_id>> engine::detail::script_asset_use::extend(
  std::span<const assets::asset_id> closure
) {
    constexpr assets::asset_type_id SCENE_TYPE = assets::make_asset_type_id(scene::SCENE_ASSET_TYPE_NAME);
    constexpr assets::asset_type_id PREFAB_TYPE = assets::make_asset_type_id(scene::PREFAB_ASSET_TYPE_NAME);
    mWarnings = mSourceWarnings;
    mUsers = mSourceUsers;
    mScriptDocuments.clear();
    std::vector<assets::asset_id> named = {};
    for (const auto &entry : mSourceUsers) {
        named.push_back(entry.first);
    }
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
            auto values = read_script_document(blob.value().payload, mTypes, *mDatabase);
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
            if (where.textField && where.path.empty() && (!target ||
                target->status == assets::asset_record_status::MISSING_SOURCE ||
                packing_importer(*mDatabase, *target) == nullptr)) {
                continue;
            }
            if (where.textDefault && (!target || packing_importer(*mDatabase, *target) == nullptr)) {
                continue;
            }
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
  std::vector<std::string> &warnings,
  std::vector<std::string> &afterBuild
) const {
    if (!mComplete || mScriptDocuments.empty()) {
        return;
    }
    for (const assets::asset_id &id : mScriptDocuments) {
        const std::string path = mDatabase->asset_path_of(id).value_or(std::string());
        for (const script_reference &entry : mRead.find(id)->second.entries) {
            const auto found = mTypes.classes.find(entry.hash);
            const export_script_class unknown = {};
            const auto &known = found == mTypes.classes.end() ? unknown : found->second;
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
