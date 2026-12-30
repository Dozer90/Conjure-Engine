#include "editor/core/commands/asset_usage.h"

#include "editor/core/commands/asset_move.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/core/script_source.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/hash.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/scene_snapshot.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <stop_token>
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

        // Only keep the paths that store asset IDs. No pointers into a module or a script assembly may
        // survive a reload on the editor thread. As in reflected(), expand fixed arrays and nested structs.
        void asset_paths(
          const core::reflect::type_info &type, const std::string &prefix, std::vector<std::string> &paths
        ) {
            using kind = core::reflect::field_kind;
            for (const auto &field : type.fields) {
                const auto path = prefix + "/" + token(field.name);
                const auto add = [&](const std::string &key) {
                    if (field.value_kind() == kind::ASSET_REF) {
                        paths.push_back(key);
                    } else if (field.value_kind() == kind::STRUCT && field.structType != nullptr) {
                        asset_paths(*field.structType, key, paths);
                    }
                };
                if (field.kind == kind::ARRAY) {
                    for (u32 index = 0; index < field.arrayCount; ++index) {
                        add(std::format("{}/{}", path, index));
                    }
                } else {
                    add(path);
                }
            }
        }

        struct reader {
            const assets::asset_database &database;
            core::vfs::file_system &files;
            usize assetsMount = 0;
            moving::location location = {};
            editor_context *editor = nullptr;   // synchronous delete only
            std::map<std::string, std::vector<std::string>, std::less<>> components = {};
            std::map<u64, std::map<std::string, bool, std::less<>>> fields = {};
            std::unordered_set<assets::asset_id> targets = {};
            inventory items = {};
            std::map<std::string, std::string, std::less<>> keys = {};
            std::multimap<u64, std::string> classes = {};
            other_spellings spellings = {};
            std::vector<search_path> paths = {};
            std::unordered_map<const item *, std::unordered_set<std::string>> owners = {};    // the files in its sites
            site here = {};
            bool liveMatch = false;

            explicit reader(editor_context &context, bool background = false) :
                database(*context.asset_database()),
                files(context.filesystem()),
                location{context.project()->root_directory(), context.project()->assets_directory(),
                  context.project()->file_name()},
                editor(background ? nullptr : &context) {
                // mounts() returns an unlocked span. Resolve it here on the editor thread, before
                // starting the reader. The end index matches no current mount.
                const auto mounts = database.mounts();
                const auto found = std::ranges::find(mounts, "assets", &assets::asset_mount::name);
                assetsMount = static_cast<usize>(found - mounts.begin());
                if (!background) {
                    return;
                }
                for (const auto &info : context.components().types()) {
                    if (!info.assetRefFieldOffsets.empty() && info.reflection != nullptr) {
                        asset_paths(*info.reflection, "", components[info.name.to_string()]);
                    }
                }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                if (const auto *runtime = context.scripting()) {
                    using type = scripting::script_field_kind;
                    for (const auto &schema : runtime->classes().classes()) {
                        for (const auto &field : schema.fields) {
                            fields[schema.hash][field.name] = field.kind == type::ASSET ||
                              (field.kind == type::LIST && field.elementKind == type::ASSET);
                        }
                    }
                }
#endif
            }

            [[nodiscard]] bool present(assets::asset_id id) const {
                if (editor) {
                    return support::has_source(*editor, id);
                }
                const auto record = database.find(id);
                if (record && record->is_sub_asset()) {
                    id = record->parentId;
                }
                const auto path = database.asset_path_of(id);
                // asset_path_of returns a URI. The database's own file system takes disk-relative names.
                return path && !database.is_shadowed(id) && files.exists(*path);
            }

            void add(item &asset, const std::string &pointer, storage kind, std::string_view reason = {}) {
                if (!editor && !here.entity.empty()) {
                    liveMatch = true;
                    return;
                }
                if (!owners[&asset].insert(here.owner).second && !editor) {
                    return;  // Properties lists users, not individual fields.
                }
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
                    if (const auto schema = fields.find(hash); schema != fields.end()) {
                        const auto field = schema->second.find(member.key);
                        if (field != schema->second.end() && !field->second) {
                            continue;
                        }
                    }
                    const auto *runtime = editor ? editor->scripting() : nullptr;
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
                if (!editor) {
                    if (const auto found = components.find(name); found != components.end()) {
                        for (const auto &path : found->second) {
                            scalar(value.at_pointer(path), prefix + path, storage::ASSET);
                        }
                    }
                    return;
                }
                const auto &registry = editor->components();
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
                    probe.root.projectFile = location.projectFile;
                    std::unordered_set<std::string> required = {};
                    probe.required = [&](std::string_view pointer) { required.emplace(pointer); };
                    probe.observe = [&](std::string_view path, std::string_view pointer) {
                        if (path.starts_with("assets://")) {
                            path.remove_prefix(9);
                        }
                        const auto full = "assets://" + core::vfs::path_utils::normalize(path);
                        auto found = keys.find(full);
                        // Startup Scene also permits another spelling of the same file on this volume.
                        if (editor && found == keys.end() && pointer == "/startup_scene") {
                            found = std::find_if(keys.begin(), keys.end(), [&](const auto &pair) {
                                const auto id = core::uuid::parse(pair.second);
                                return id && editor->names_asset(full, *id);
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
                    const auto result = moving::visit_paths(probe, name, source.text, &database);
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

            [[nodiscard]] bool matches(const ecs::component_info &info, const std::byte *data) const {
                for (const auto offset : info.assetRefFieldOffsets) {
                    assets::asset_id asset = {};
                    if (data && offset + sizeof(asset) <= info.size) {
                        std::memcpy(&asset, data + offset, sizeof(asset));
                        if (targets.contains(asset)) {
                            return true;
                        }
                    }
                }
                return false;
            }

            void unresolved_scripts(const ecs::unresolved_components &unknown) {
                for (const auto &entry : unknown.entries) {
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

            // Properties needs only a yes or no. Walk the mask without allocating a component list or
            // serialising values. Script fields go through live() separately, under a smaller budget.
            [[nodiscard]] bool references(const ecs::world &world, ecs::entity entity) const {
                bool match = false;
                const auto &registry = world.registry();
                world.mask_of(entity).for_each_set([&](ecs::component_id id) {
                    if (match || !registry.is_registered(id)) {
                        return;
                    }
                    const auto &info = registry.info(id);
                    if (info.assetRefFieldOffsets.empty() || !access::is_editable(info)) {
                        return;
                    }
                    match = matches(info, static_cast<const std::byte *>(world.get_raw(entity, id)));
                });
                return match;
            }

            void live(editor_context &context, std::span<const ecs::entity> entities) {
                const auto &scene = context.scene();
                const auto unresolved = context.components().find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
                here = {.owner = context.scene_path().empty() ? std::string(scene.name()) :
                  std::string(context.scene_path())};
                for (const auto entity : entities) {
                    if (liveMatch) {
                        return;
                    }
                    here.entity = scene.guid_of(entity).value_or(core::uuid::null()).to_string();
                    if (unresolved.is_valid() && scene.world().has_raw(entity, unresolved)) {
                        const auto *unknown = static_cast<const ecs::unresolved_components *>(
                          scene.world().get_raw(entity, unresolved)
                        );
                        if (unknown != nullptr) {
                            unresolved_scripts(*unknown);
                        }
                    }
                    for (const auto id : access::components_of(scene.world(), entity)) {
                        const auto &info = context.components().info(id);
                        const auto name = access::component_name(context.components(), id);
                        if (name != SCRIPT_TYPE && (!editor || info.assetRefFieldOffsets.empty())) {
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

    namespace {
        void inspect_files(
          reader &scan,
          std::span<const assets::asset_id> ids,
          const std::set<std::string> &files,
          std::span<const assets::asset_record> records,
          std::stop_token stop = {}
        ) {
            const auto &database = scan.database;
            const auto &root = scan.location;
            for (const auto &id : ids) {
                if (stop.stop_requested()) {
                    return;
                }
                const auto record = database.find(id);
                if (!record || record->mountIndex != scan.assetsMount) {
                    continue;
                }
                const auto key = id.to_string();
                const auto path = "assets://" + record->relativePath;
                const auto *type = scan.editor ? database.types().find(record->type) : nullptr;
                auto &entry = scan.items[key];
                if (!scan.editor) {
                    scan.targets.insert(id);
                }
                entry.key = key;
                entry.path = path;
                entry.type = type ? type->name : "";
                entry.part = record->subPath;
                entry.missing = scan.editor && !scan.present(id);
                scan.keys[database.asset_path_of(id).value_or(path)] = key;
            }
            for (const auto &path : files) {
                if (!scan.keys.contains(path) && !core::str::iends_with(path, ".meta")) {
                    scan.keys[path] = path;
                    scan.items[path] = {.key = path, .path = path};
                }
            }
            if (scan.items.empty()) {
                return;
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
                    if (path && scan.present(owner)) {
                        scan.here = {.owner = *path};
                        scan.add(entry, "", storage::UNCERTAIN, NEEDED_BY_SOURCE);
                    }
                }
            }
            for (const auto &record : records) {
                if (stop.stop_requested()) {
                    return;
                }
                if (record.is_sub_asset()) {
                    continue;
                }
                for (const auto &side : database.side_files_of(record.id)) {
                    const auto file = scan.keys.contains(side) ? std::string{} : scan.spellings.find(side);
                    const auto found = scan.keys.find(file);
                    const auto path = found == scan.keys.end() ? std::nullopt : database.asset_path_of(record.id);
                    if (path && scan.present(record.id)) {
                        scan.here = {.owner = *path};
                        scan.add(scan.items.at(found->second), "", storage::UNCERTAIN, NEEDED_BY_SOURCE);
                    }
                }
            }
            if (scan.editor) {
                auto projectText = moving::read_document(root, "");
                if (projectText.has_value()) {
                    scan.here = {.owner = root.projectFile, .stamp = core::hash::fnv1a64(projectText.value())};
                    source_text projectSource = {.text = std::move(projectText).value()};
                    (void) scan.document("", projectSource);
                } else if (projectText.get_error().generic_code() != core::error_code::NOT_FOUND) {
                    scan.here = {.owner = root.projectFile};
                    scan.skipped(projectText.get_error().message());
                }
            }
            // Delete reads ahead in parallel. Properties streams the same scan one file at a time so the
            // working set does not grow with all the source text, and can stop between files.
            std::vector<source_text> sources(scan.editor ? records.size() : 1);
            const auto read = [&](usize begin, usize end) {
                for (usize index = begin; index < end; ++index) {
                    const auto &record = records[index];
                    const auto &name = record.relativePath;
                    const bool holdsIds = holds_ids(name);
                    if (record.is_sub_asset() || record.mountIndex != scan.assetsMount ||
                        (!holdsIds && !core::str::iends_with(name, ".cs") && !moving::editable(name))) {
                        continue;
                    }
                    auto &source = sources[scan.editor ? index : 0];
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
            if (scan.editor) {
                // Opening the files takes longest, a few thousand of them in a large project.
                if (auto *jobs = scan.editor->engine_context().jobs; jobs != nullptr) {
                    constexpr usize FILES_AT_ONCE = 16;
                    jobs->parallel_for(records.size(), FILES_AT_ONCE, read);
                } else {
                    read(0, records.size());
                }
            }
            for (usize index = 0; index < records.size(); ++index) {
                if (stop.stop_requested()) {
                    return;
                }
                if (!scan.editor) {
                    sources[0] = {};
                    read(index, index + 1);
                }
                auto &source = sources[scan.editor ? index : 0];
                const auto &record = records[index];
                const auto &name = record.relativePath;
                if (record.mountIndex != scan.assetsMount) {
                    continue;
                }
                scan.here = {.owner = "assets://" + name, .stamp = source.stamp};
                if (!source.problem.empty()) {
                    scan.skipped(source.problem);
                    continue;
                }
                if (source.used && !scan.document(name, source)) {
                    continue;
                }
                // A scene that was just saved is imported again a moment later.
                if (source.namesNone) {
                    continue;
                }
                for (const auto &id : database.dependencies_of(record.id)) {
                    const auto found = scan.items.find(id.to_string());
                    if (found != scan.items.end() && !scan.owners[&found->second].contains(scan.here.owner) &&
                        scan.present(record.id)) {
                        scan.add(found->second, "", storage::UNCERTAIN, "The importer needs this file.");
                    }
                }
            }
        }
    }

    inventory inspect(
      editor_context &context, std::span<const assets::asset_id> ids, const std::set<std::string> &files
    ) {
        reader scan{context};
        inspect_files(scan, ids, files, scan.database.records());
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
            std::vector<ecs::entity> entities = {};
            scene::scene_serializer::collect_hierarchy_order(context.scene(), entities);
            scan.live(context, entities);
        }
        return std::move(scan.items);
    }

    struct usage_search::work {
        struct cursor {
            ecs::entity parent = {};
            usize next = 0;
        };

        reader scan;
        const assets::asset_id selected;
        const u64 revision;
        const u32 registry;
        const u64 scripts;
        usage_refresh refresh = {};
        std::vector<user_file> saved = {};
        std::string ownPath = {};
        std::atomic<bool> ready = false;

        // The scene stays on the editor thread. Keep only handles and indices between frames.
        std::vector<cursor> stack = {};
        std::vector<user_file> answer = {};
        std::string scenePath = {};
        u64 generation = 0;
        u64 edits = 0;
        u64 play = 0;
        bool started = false;
        bool finished = false;
        bool listed = false;
        bool listedLive = false;
        std::string listedPath = {};

        // Last so that it joins before any of the above can go away, including at project close.
        core::jobs::dedicated_thread thread;

        work(editor_context &context, assets::asset_id id, u64 version, u64 scriptVersion) :
            scan(context, true),
            selected(id),
            revision(version),
            registry(context.components().serial()),
            scripts(scriptVersion),
            thread("asset-users", [this](std::stop_token stop) {
                find_files(stop);
                ready.store(true, std::memory_order_release);
            }) {}

        void find_files(std::stop_token stop) {
            const auto records = scan.database.records();
            std::vector<assets::asset_id> family = {selected};
            for (const auto &record : records) {
                if (record.parentId == selected) {
                    family.push_back(record.id);
                }
            }
            inspect_files(scan, family, {}, records, stop);
            std::set<std::string> paths = {};
            for (auto &[key, entry] : scan.items) {
                ownPath = entry.path;
                for (const auto &use : entry.sites) {
                    if (use.kind != storage::UNCHECKED && use.owner != ownPath && use.owner.starts_with("assets://")) {
                        paths.insert(use.owner);
                    }
                }
                entry.sites.clear();
            }
            scan.owners.clear();
            for (const auto &path : paths) {
                if (stop.stop_requested()) {
                    return;
                }
                const auto id = scan.database.find_by_path(path);
                const auto record = id ? scan.database.find(*id) : std::nullopt;
                if (record) {
                    saved.push_back({path, record->importerId});
                }
            }
        }

        static constexpr usize OBJECTS_PER_POLL = 2048;
        static constexpr usize SCRIPTS_PER_POLL = 64;

        // The edit path belongs to this archive for the whole Play session. The game may already
        // have replaced every root. Walk the flat entries in slices and keep only the index between polls.
        void visit_snapshot(const scene::scene_snapshot &snapshot) {
            const auto &registry = snapshot.archive.registry();
            const auto script = registry.find(core::string_id(SCRIPT_TYPE));
            const auto unresolved = registry.find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
            const auto entries = snapshot.archive.entries();
            auto &next = stack.front().next;
            const usize end = std::min(entries.size(), next + OBJECTS_PER_POLL);
            usize scriptsFound = 0;
            std::vector<std::byte> converted = {};
            for (; next < end; ++next) {
                const auto &entry = entries[next];
                if ((script.is_valid() && entry.mask.test(script)) ||
                  (unresolved.is_valid() && entry.mask.test(unresolved))) {
                    if (scriptsFound == SCRIPTS_PER_POLL) {
                        return;
                    }
                    ++scriptsFound;
                    const auto guid = snapshot.entry_guid(static_cast<u32>(next));
                    scan.here.entity = guid.value_or(core::uuid::null()).to_string();
                }
                for (const auto &column : entry.components) {
                    if (!registry.is_registered(column.id)) {
                        continue;
                    }
                    const auto &info = registry.info(column.id);
                    if (column.id == script) {
                        // Read the copied set directly. Asset references need no entity remap into the game.
                        core::json::writer out = {};
                        if (ecs::write_component_json(info, column.bytes.data(), out).has_value()) {
                            const auto parsed = core::json::document::parse(out.finish());
                            if (parsed.has_value()) {
                                scan.component(SCRIPT_TYPE, parsed.value().root(), "");
                            }
                        }
                    } else if (column.id == unresolved && column.bytes.size() == sizeof(ecs::unresolved_components)) {
                        const void *data = column.bytes.data();
                        scan.unresolved_scripts(*static_cast<const ecs::unresolved_components *>(data));
                    } else if (!info.assetRefFieldOffsets.empty() && access::is_editable(info)) {
                        const auto bytes = ecs::current_bytes(info, column, converted);
                        scan.liveMatch = bytes.has_value() && scan.matches(info, bytes.value().data());
                    }
                    if (scan.liveMatch) {
                        return;
                    }
                }
            }
            if (next == entries.size()) {
                stack.clear();
            }
        }

        void visit_scene(editor_context &context) {
            const auto &scene = context.scene();
            const auto &world = scene.world();
            const auto roots = scene.roots();
            const auto script = context.components().find(core::string_id(SCRIPT_TYPE));
            const auto unresolved = context.components().find(core::string_id(ecs::UNRESOLVED_COMPONENTS_NAME));
            const auto hasScripts = [&](ecs::entity entity) {
                if (script.is_valid() && world.has_raw(entity, script)) {
                    return true;
                }
                if (!unresolved.is_valid() || !world.has_raw(entity, unresolved)) {
                    return false;
                }
                const auto *unknown = static_cast<const ecs::unresolved_components *>(
                  world.get_raw(entity, unresolved)
                );
                return unknown && std::ranges::any_of(unknown->entries, [](const auto &entry) {
                    return entry.name == SCRIPT_TYPE;
                });
            };
            std::array<ecs::entity, SCRIPTS_PER_POLL> scripted = {};
            usize scriptsFound = 0;
            usize visited = 0;
            while (!stack.empty()) {
                auto &position = stack.back();
                ecs::entity next = {};
                if (stack.size() == 1) {
                    if (position.next >= roots.size()) {
                        stack.clear();
                        break;
                    }
                    next = roots[position.next].entity;
                } else {
                    const auto children = scene.tree().children_of(position.parent);
                    if (position.next >= children.size()) {
                        stack.pop_back();
                        continue;
                    }
                    next = children[position.next];
                }
                if (visited == OBJECTS_PER_POLL) {
                    break;
                }
                if (hasScripts(next)) {
                    if (scriptsFound == scripted.size()) {
                        break;  // Leave the cursor on this object for the next poll.
                    }
                    scripted[scriptsFound++] = next;
                }
                if (scan.references(world, next)) {
                    scan.liveMatch = true;
                    return;
                }
                ++visited;
                ++position.next;
                stack.push_back({next});
            }
            if (scriptsFound != 0) {
                scan.live(context, std::span(scripted).first(scriptsFound));
            }
        }

        // True only when there is a new, complete answer to publish.
        [[nodiscard]] bool advance(editor_context &context) {
            const auto *snapshot = context.play().snapshot();
            const u64 editRevision = snapshot ? 0 : context.scene_edits();
            if (!started || generation != context.scene_generation() || edits != editRevision ||
              play != context.play().state_changes() || scenePath != context.scene_path()) {
                generation = context.scene_generation();
                edits = editRevision;
                play = context.play().state_changes();
                scenePath = context.scene_path();
                started = true;
                finished = false;
                scan.liveMatch = false;
                stack.clear();
                if (context.has_scene() && scenePath != ownPath) {
                    stack.emplace_back();
                }
            }
            if (finished) {
                return false;
            }
            if (!stack.empty()) {
                if (snapshot) {
                    visit_snapshot(*snapshot);
                } else {
                    visit_scene(context);
                }
                if (!scan.liveMatch && !stack.empty()) {
                    return false;
                }
            }
            // A saved scene on disk can both omit a new user and still name a reference just cleared.
            finished = true;
            if (listed && listedLive == scan.liveMatch && listedPath == scenePath && !scenePath.empty()) {
                return false;
            }
            listed = true;
            listedLive = scan.liveMatch;
            listedPath = scenePath;
            answer.clear();
            if (scan.liveMatch) {
                const bool untitled = scenePath.empty();
                const std::string_view name = snapshot ? std::string_view(snapshot->name) : context.scene().name();
                answer.push_back({untitled ? std::string(name) : scenePath,
                  "conjure.scene.scene", untitled});
            }
            for (const auto &file : saved) {
                if (file.path != scenePath) {
                    answer.push_back(file);
                }
            }
            return true;
        }
    };

    usage_search::usage_search() = default;
    usage_search::~usage_search() = default;

    void usage_search::cancel() {
        mLast.reset();
        if (mWork) {
            mWork->thread.request_stop();
            if (mWork->ready.load(std::memory_order_acquire)) {
                mWork.reset();
            }
        }
    }

    const std::vector<user_file> *usage_search::poll(editor_context &context, assets::asset_id id) {
        const auto *database = context.asset_database();
        if (!database || !context.project() || id.is_null()) {
            cancel();
            return nullptr;
        }
        const auto version = database->revision();
        u64 scripts = 0;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (const auto *runtime = context.scripting()) {
            scripts = runtime->classes().revision();
        }
#endif
        if (mWork && (mWork->selected != id || &mWork->scan.database != database)) {
            cancel();
            if (mWork) {
                return nullptr;
            }
        }
        if (mWork && (mWork->revision != version || mWork->registry != context.components().serial() ||
          mWork->scripts != scripts || mWork->thread.stop_requested())) {
            mWork->thread.request_stop();
            if ((mWork->revision != version && !mWork->refresh.due(version)) ||
              !mWork->ready.load(std::memory_order_acquire)) {
                return mLast ? &*mLast : nullptr;
            }
            mWork.reset();
        }
        if (!mWork) {
            mWork = std::make_unique<work>(context, id, version, scripts);
        } else if (mWork->ready.load(std::memory_order_acquire) && mWork->advance(context) &&
          version == database->revision()) {
            mLast = std::move(mWork->answer);
        }
        return mLast ? &*mLast : nullptr;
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
