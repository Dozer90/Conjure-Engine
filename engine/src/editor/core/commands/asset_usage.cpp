#include "editor/core/commands/asset_usage.h"

#include "editor/core/commands/asset_move.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/core/script_source.h"
#include "conjure/editor/editor_context.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/serialization.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <format>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace conjure::editor::resolving {

    namespace {

        constexpr std::string_view SCRIPT_TYPE = "conjure.scripting.script_component";
        constexpr std::string_view INSTANCE_TYPE = "conjure.scene.prefab_instance";
        constexpr std::string_view UNVERIFIED = "The field type is unknown. Keep this file or move it safely.";
        constexpr std::string_view NEEDED_BY_SOURCE = "Another source file needs this file.";

        [[nodiscard]] std::string token(std::string_view name) {
            return core::str::replace_all(core::str::replace_all(name, "~", "~0"), "/", "~1");
        }

        // Read ahead on the job system. A path in the text can warrant inspecting a broken document,
        // but a path alone is never a reason to trust the last import's IDs in a freshly saved one.
        struct source_text {
            std::string text = "";
            std::string folded = "";
            std::string problem = "";
            u64 stamp = 0;
            bool used = false;
            bool namesNone = false;

            [[nodiscard]] std::string_view search_text() {
                if (folded.empty() && !text.empty()) {
                    folded = core::str::fold_case_unicode(text);
                    if (folded.find("\\/") != std::string::npos) {
                        folded = core::str::replace_all(folded, "\\/", "/");
                    }
                }
                return folded;
            }
        };

        struct search_path {
            item &asset;
            std::string folded = "";
        };

        struct reader {
            editor_context &context;
            inventory items = {};
            std::map<std::string, std::string, std::less<>> keys = {};
            std::multimap<u64, std::string> classes = {};
            other_spellings spellings = {};
            std::vector<search_path> paths = {};
            std::unordered_map<const item *, std::unordered_set<std::string>> owners = {};    // the files in its sites
            site here = {};

            void add(item &asset, const std::string &pointer, storage kind, std::string_view reason = {}) {
                owners[&asset].insert(here.owner);
                auto &entry = asset.sites.emplace_back(here);
                entry.pointer = pointer;
                entry.kind = kind;
                entry.reason = reason;
            }

            void scalar(const core::json::value &value, const std::string &pointer, storage kind) {
                const auto id = core::uuid::parse(value.as_string());
                if (!id || id->is_null()) {
                    return;
                }
                const auto found = items.find(id->to_string());
                if (found != items.end()) {
                    add(found->second, pointer, kind, kind == storage::UNCERTAIN ? UNVERIFIED : std::string_view{});
                }
            }

            void script(const core::json::value &value, const std::string &prefix, bool editable) {
                const auto hash = value["hash"].as_u64(core::hash::fnv1a64(value["class"].as_string()));
                const auto [first, last] = classes.equal_range(hash);
                for (auto it = first; it != last; ++it) {
                    add(items.at(it->second), prefix, storage::UNCERTAIN,
                      "Deleting the class would leave a Missing Script.");
                }
                const auto entities = value["entityFields"];
                for (const auto member : value["fields"].members()) {
                    if (std::any_of(entities.begin(), entities.end(), [&](const auto field) {
                        return field.as_string() == member.key;
                    })) {
                        continue;
                    }
                    auto kind = storage::UNCERTAIN;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                    const auto *runtime = context.scripting();
                    const auto *schema = runtime ? runtime->classes().find(hash) : nullptr;
                    if (const auto *field = schema ? schema->find_field(member.key) : nullptr) {
                        using type = scripting::script_field_kind;
                        if (field->kind != type::ASSET &&
                            !(field->kind == type::LIST && field->elementKind == type::ASSET)) {
                            continue;
                        }
                        if (editable) {
                            kind = storage::SCRIPT;
                        }
                    }
#else
                    (void) editable;
#endif
                    const auto pointer = prefix + "/fields/" + token(member.key);
                    if (member.item.is_array()) {
                        usize index = 0;
                        for (const auto element : member.item) {
                            scalar(element, std::format("{}/{}", pointer, index++), kind);
                        }
                    } else {
                        scalar(member.item, pointer, kind);
                    }
                }
            }

            void reflected(
              const core::json::value &value, const core::reflect::type_info &type, const std::string &prefix
            ) {
                using kind = core::reflect::field_kind;
                for (const auto &field : type.fields) {
                    const auto child = value[field.name];
                    if (!child.is_valid()) {
                        continue;
                    }
                    const auto fieldPath = prefix + "/" + token(field.name);
                    const auto read = [&](const core::json::value &element, const std::string &path) {
                        if (field.value_kind() == kind::ASSET_REF) {
                            scalar(element, path, storage::ASSET);
                        } else if (field.value_kind() == kind::STRUCT && field.structType != nullptr) {
                            reflected(element, *field.structType, path);
                        }
                    };
                    if (field.kind == kind::ARRAY) {
                        for (u32 index = 0; index < field.arrayCount; ++index) {
                            read(child[index], std::format("{}/{}", fieldPath, index));
                        }
                    } else {
                        read(child, fieldPath);
                    }
                }
            }

            void component(std::string_view name, const core::json::value &value, const std::string &prefix) {
                if (name == SCRIPT_TYPE) {
                    usize index = 0;
                    for (const auto entry : value["scripts"]) {
                        script(entry, std::format("{}/scripts/{}", prefix, index++), true);
                    }
                    return;
                }
                if (name == INSTANCE_TYPE) {
                    scalar(value["prefab"], prefix + "/prefab", storage::INSTANCE);
                    return;
                }
                const auto &registry = context.components();
                const auto id = registry.find(core::string_id(name));
                if (id.is_valid()) {
                    if (const auto *type = access::reflection_of(registry, id)) {
                        reflected(value, *type, prefix);
                    }
                }
            }

            // Parsing every scene of a large project takes a while, and few of them name what is asked about. True when
            // the text holds one of the ids, may use one of the scripts, or spells characters as escapes.
            [[nodiscard]] bool may_use(std::string_view source) const {
                if (source.find("\\u") != std::string_view::npos ||
                    (!classes.empty() && source.find(SCRIPT_TYPE) != std::string_view::npos)) {
                    return true;
                }
                constexpr usize LENGTH = 36;
                constexpr usize FIRST_DASH = 8;
                for (usize at = source.find('-'); at != std::string_view::npos; at = source.find('-', at + 1)) {
                    if (at < FIRST_DASH || at - FIRST_DASH + LENGTH > source.size() || source[at + 5] != '-' ||
                        source[at + 10] != '-' || source[at + 15] != '-') {
                        continue;
                    }
                    const auto id = core::uuid::parse(source.substr(at - FIRST_DASH, LENGTH));
                    if (id && items.contains(id->to_string())) {
                        return true;
                    }
                }
                return false;
            }

            [[nodiscard]] bool mentions_path(std::string_view folded) const {
                return std::ranges::any_of(paths, [&](const auto &path) {
                    return folded.find(path.folded) != std::string_view::npos;
                });
            }

            void skipped(std::string_view reason, source_text *source = nullptr) {
                const auto text = source ? source->search_text() : std::string_view{};
                const bool relative = source && here.owner.starts_with("assets://") &&
                  core::str::iends_with(here.owner, ".gltf");
                const auto mentions = [&](const search_path &path) {
                    if (text.find(path.asset.key) != std::string_view::npos ||
                        text.find(path.folded) != std::string_view::npos) {
                        return true;
                    }
                    if (!relative) {
                        return false;
                    }
                    const auto folder = moving::native(std::string_view(here.owner).substr(9)).parent_path();
                    const auto name = std::string_view(path.asset.path).substr(9);
                    const auto uri = moving::text(moving::native(name).lexically_relative(folder));
                    return !uri.empty() && text.find(core::str::fold_case_unicode(uri)) != std::string_view::npos;
                };
                for (const auto &path : paths) {
                    auto &asset = path.asset;
                    // Neither a partial parse nor yesterday's dependency list justifies editing this file.
                    if (owners[&asset].erase(here.owner) != 0) {
                        std::erase_if(asset.sites, [&](const site &use) { return use.owner == here.owner; });
                    }
                    if (source && !mentions(path)) {
                        continue;
                    }
                    add(asset, "", storage::UNCHECKED, std::format(
                      "Skipped '{}'{}. Conjure could not check the file. {}",
                      here.owner, source ? ", which may use it" : "", reason
                    ));
                }
            }

            [[nodiscard]] bool document(const std::string &name, source_text &source) {
                if (name.empty() || moving::editable(name) || core::str::iends_with(name, ".cs")) {
                    const bool model = core::str::iends_with(name, ".gltf");
                    moving::changes probe = {};
                    probe.root.projectFile = context.project()->file_name();
                    std::unordered_set<std::string> required = {};
                    probe.required = [&](std::string_view pointer) { required.emplace(pointer); };
                    probe.observe = [&](std::string_view path, std::string_view pointer) {
                        if (path.starts_with("assets://")) {
                            path.remove_prefix(9);
                        }
                        const auto full = "assets://" + core::vfs::path_utils::normalize(path);
                        auto found = keys.find(full);
                        // Startup Scene also permits another spelling of the same file on this volume.
                        if (found == keys.end() && pointer == "/startup_scene") {
                            found = std::find_if(keys.begin(), keys.end(), [&](const auto &pair) {
                                const auto id = core::uuid::parse(pair.second);
                                return id && context.names_asset(full, *id);
                            });
                        }
                        if (found == keys.end() && model) {
                            found = keys.find(spellings.find(full));
                        }
                        if (found != keys.end()) {
                            // A derived widget needs its base, even if no inherited member is used.
                            const std::string sitePointer(pointer);
                            if (pointer.empty() || pointer == "/extends") {
                                add(items.at(found->second), sitePointer, storage::UNCERTAIN,
                                  "A source file needs this path. Keep it or move it safely.");
                            } else {
                                const auto kind = required.contains(sitePointer)
                                  ? storage::REQUIRED_PATH : storage::PATH;
                                add(items.at(found->second), sitePointer, kind);
                            }
                        }
                    };
                    probe.inherited = [&](std::string_view path, std::string_view base) {
                        if (const auto found = keys.find(path); found != keys.end()) {
                            add(items.at(found->second), std::string(base), storage::INHERITED);
                        }
                    };
                    const auto result = moving::visit_paths(probe, name, source.text, context.asset_database());
                    if (!result.has_value()) {
                        skipped(result.get_error().message(), &source);
                    }
                    return result.has_value();
                }
                std::string_view json = source.text;
                if (json.starts_with("\xEF\xBB\xBF")) {
                    json.remove_prefix(3);
                }
                const auto parsed = core::json::document::parse(json);
                if (!parsed.has_value()) {
                    skipped(parsed.get_error().message(), &source);
                    return false;
                }
                const auto root = parsed.value().root();
                if (core::str::iends_with(name, ".cmat")) {
                    for (const auto *slot : {"baseColour", "metallicRoughness", "normal", "occlusion", "emissive"}) {
                        scalar(root["textures"][slot], std::string("/textures/") + slot, storage::ASSET);
                    }
                    return true;
                }
                usize index = 0;
                for (const auto entity : root["archive"]["entities"]) {
                    const auto prefix = std::format("/archive/entities/{}/components/", index++);
                    for (const auto member : entity["components"].members()) {
                        component(member.key, member.item, prefix + token(member.key));
                    }
                }
                return true;
            }

            void live() {
                const auto &scene = context.scene();
                std::vector<ecs::entity> entities = {};
                scene::scene_serializer::collect_hierarchy_order(scene, entities);
                const auto unresolved = context.components().find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
                here = {.owner = context.scene_path().empty() ? std::string(scene.name()) :
                  std::string(context.scene_path())};
                for (const auto entity : entities) {
                    here.entity = scene.guid_of(entity).value_or(core::uuid::null()).to_string();
                    if (unresolved.is_valid() && scene.world().has_raw(entity, unresolved)) {
                        const auto *unknown = static_cast<const ecs::unresolved_components *>(
                          scene.world().get_raw(entity, unresolved)
                        );
                        if (unknown != nullptr) {
                            for (const auto &entry : unknown->entries) {
                                if (entry.name == SCRIPT_TYPE) {
                                    const auto parsed = core::json::document::parse(entry.json);
                                    if (parsed.has_value()) {
                                        for (const auto saved : parsed.value().root()["scripts"]) {
                                            script(saved, "", false);
                                        }
                                    }
                                }
                            }
                        }
                    }
                    for (const auto id : access::components_of(scene.world(), entity)) {
                        const auto &info = context.components().info(id);
                        const auto name = access::component_name(context.components(), id);
                        if (info.assetRefFieldOffsets.empty() && name != SCRIPT_TYPE) {
                            continue;
                        }
                        const auto json = access::read_component(scene, entity, id);
                        if (json.has_value()) {
                            here.component = name;
                            here.stamp = core::hash::fnv1a64(json.value().to_string());
                            component(name, json.value().root(), "");
                        }
                    }
                }
            }
        };

        [[nodiscard]] bool holds_ids(std::string_view name) {
            return core::str::iends_with(name, ".scene.json") || core::str::iends_with(name, ".prefab.json") ||
              core::str::iends_with(name, ".cmat");
        }

    }   // namespace

    void other_spellings::add(const std::string &path) {
        const auto [entry, added] = files.try_emplace(core::str::fold_case_unicode(path), path);
        if (!added && entry->second != path) {
            entry->second.clear();   // two files share it, so only the exact spelling can tell them apart
        }
    }

    std::string other_spellings::find(std::string_view path) const {
        constexpr std::string_view SCHEME = "assets://";
        const auto entry = files.find(core::str::fold_case_unicode(path));
        if (entry == files.end() || entry->second.empty() || entry->second == path || !path.starts_with(SCHEME)) {
            return {};
        }
        const auto file = [&](std::string_view name) {
            return assets / moving::native(name.substr(SCHEME.size()));
        };
        const auto named = file(path);
        const auto listed = file(entry->second);
        std::error_code error = {};
        if (std::filesystem::exists(core::native_path(named), error) &&
            !std::filesystem::equivalent(core::native_path(named), core::native_path(listed), error)) {
            return {};
        }
        return entry->second;
    }

    inventory inspect(
      editor_context &context, std::span<const assets::asset_id> ids, const std::set<std::string> &files
    ) {
        reader scan{context};
        const auto &database = *context.asset_database();
        const auto &project = *context.project();
        const moving::location root{project.root_directory(), project.assets_directory(), project.file_name()};
        for (const auto &id : ids) {
            const auto record = database.find(id);
            if (!record || database.mounts()[record->mountIndex].name != "assets") {
                continue;
            }
            const auto key = id.to_string();
            const auto path = "assets://" + record->relativePath;
            const auto *type = database.types().find(record->type);
            auto &entry = scan.items[key];
            entry.key = key;
            entry.path = path;
            entry.type = type ? type->name : "";
            entry.part = record->subPath;
            entry.missing = !support::has_source(context, id);
            scan.keys[database.asset_path_of(id).value_or(path)] = key;
        }
        for (const auto &path : files) {
            if (!scan.keys.contains(path) && !core::str::iends_with(path, ".meta")) {
                scan.keys[path] = path;
                scan.items[path] = {.key = path, .path = path};
            }
        }
        if (scan.items.empty()) {
            return {};
        }
        scan.spellings.assets = root.assets;
        for (const auto &[path, key] : scan.keys) {
            scan.spellings.add(path);
        }
        scan.paths.reserve(scan.items.size());
        for (auto &[key, entry] : scan.items) {
            scan.paths.push_back({entry, core::str::fold_case_unicode(std::string_view(entry.path).substr(9))});
            if (!entry.part.empty()) {
                continue;
            }
            if (core::str::iends_with(entry.path, ".cs")) {
                const auto text = moving::read_document(root, std::string_view(entry.path).substr(9));
                if (text.has_value()) {
                    for (const auto &type : csharp::read_source(text.value()).classes) {
                        if (!type.isFileLocal) {
                            scan.classes.emplace(core::hash::fnv1a64(type.fullName), key);
                        }
                    }
                }
            }
            for (const auto &owner : database.owners_of_side_file(entry.path)) {
                const auto path = database.asset_path_of(owner);
                if (path && support::has_source(context, owner)) {
                    scan.here = {.owner = *path};
                    scan.add(entry, "", storage::UNCERTAIN, NEEDED_BY_SOURCE);
                }
            }
        }
        const auto records = database.records();
        for (const auto &record : records) {
            if (record.is_sub_asset()) {
                continue;
            }
            for (const auto &side : database.side_files_of(record.id)) {
                const auto file = scan.keys.contains(side) ? std::string{} : scan.spellings.find(side);
                const auto found = scan.keys.find(file);
                const auto path = found == scan.keys.end() ? std::nullopt : database.asset_path_of(record.id);
                if (path && support::has_source(context, record.id)) {
                    scan.here = {.owner = *path};
                    scan.add(scan.items.at(found->second), "", storage::UNCERTAIN, NEEDED_BY_SOURCE);
                }
            }
        }
        auto projectText = moving::read_document(root, "");
        if (projectText.has_value()) {
            scan.here = {.owner = project.file_name(), .stamp = core::hash::fnv1a64(projectText.value())};
            source_text projectSource = {.text = std::move(projectText).value()};
            (void) scan.document("", projectSource);
        } else if (projectText.get_error().generic_code() != core::error_code::NOT_FOUND) {
            scan.here = {.owner = project.file_name()};
            scan.skipped(projectText.get_error().message());
        }
        std::vector<source_text> sources(records.size());
        const auto read = [&](usize begin, usize end) {
            for (usize index = begin; index < end; ++index) {
                const auto &record = records[index];
                const auto &name = record.relativePath;
                const bool holdsIds = holds_ids(name);
                if (record.is_sub_asset() || database.mounts()[record.mountIndex].name != "assets" ||
                    (!holdsIds && !core::str::iends_with(name, ".cs") && !moving::editable(name))) {
                    continue;
                }
                auto &source = sources[index];
                auto text = moving::read_document(root, name);
                if (!text.has_value()) {
                    if (text.get_error().generic_code() != core::error_code::NOT_FOUND) {
                        source.problem = text.get_error().message();
                    }
                    continue;
                }
                source_text file = {.text = std::move(text).value()};
                source.stamp = core::hash::fnv1a64(file.text);
                source.namesNone = holdsIds && !scan.may_use(file.text);
                source.used = !source.namesNone || moving::editable(name) || scan.mentions_path(file.search_text());
                if (source.used) {
                    source.text = std::move(file.text);
                    source.folded = std::move(file.folded);
                }
            }
        };
        // Opening the files takes longest, a few thousand of them in a large project.
        if (core::jobs::job_system *jobs = context.engine_context().jobs; jobs != nullptr) {
            constexpr usize FILES_AT_ONCE = 16;
            jobs->parallel_for(records.size(), FILES_AT_ONCE, read);
        } else {
            read(0, records.size());
        }
        for (usize index = 0; index < records.size(); ++index) {
            const auto &record = records[index];
            const auto &name = record.relativePath;
            if (database.mounts()[record.mountIndex].name != "assets") {
                continue;
            }
            scan.here = {.owner = "assets://" + name, .stamp = sources[index].stamp};
            if (!sources[index].problem.empty()) {
                scan.skipped(sources[index].problem);
                continue;
            }
            if (sources[index].used && !scan.document(name, sources[index])) {
                continue;
            }
            // A scene that was just saved is imported again a moment later.
            if (sources[index].namesNone) {
                continue;
            }
            for (const auto &id : database.dependencies_of(record.id)) {
                const auto found = scan.items.find(id.to_string());
                if (found != scan.items.end() && !scan.owners[&found->second].contains(scan.here.owner) &&
                    support::has_source(context, record.id)) {
                    scan.add(found->second, "", storage::UNCERTAIN, "The importer needs this file.");
                }
            }
        }
        // The base may come later in the scan. Only a direct editable site for this very asset can
        // stand in for an inherited use. In particular, an engine widget cannot be rewritten here.
        for (auto &[key, entry] : scan.items) {
            if (std::ranges::none_of(entry.sites, [](const site &use) { return use.kind == storage::INHERITED; })) {
                continue;
            }
            std::unordered_set<std::string> sourcesWithPath = {};
            for (const auto &use : entry.sites) {
                if (use.kind == storage::PATH || use.kind == storage::REQUIRED_PATH) {
                    sourcesWithPath.insert(use.owner);
                }
            }
            for (auto &use : entry.sites) {
                if (use.kind == storage::INHERITED && !sourcesWithPath.contains(use.pointer)) {
                    use.kind = storage::UNCERTAIN;
                    use.reason = NEEDED_BY_SOURCE;
                }
            }
        }
        if (context.has_scene()) {
            scan.live();
        }
        return std::move(scan.items);
    }

    core::json::document broken_users(const inventory &items, std::span<const std::string> otherOwners) {
        std::set<std::string> removed = {};
        std::set<std::string> users(otherOwners.begin(), otherOwners.end());
        for (const auto &[key, entry] : items) {
            removed.insert(entry.path);
        }
        for (const auto &[key, entry] : items) {
            for (const auto &use : entry.sites) {
                if (!removed.contains(use.owner)) {
                    users.insert(use.owner);
                }
            }
        }
        auto answer = core::json::document::array();
        for (const auto &user : users) {
            answer.push_back(user);
        }
        return answer;
    }

}   // namespace conjure::editor::resolving
