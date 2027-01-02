#include "editor/core/commands/command_support.h"
#include "editor/core/commands/model_base.h"

#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/model_prefab.h"
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/collision_mesh_asset.h"
#endif
#include "conjure/renderer/components.h"
#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/scene/components.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace conjure::editor::support {

    namespace {

        struct model_prefab_node {
            core::uuid id = {};
            core::string_id name = {};
            bool generatedPart = false;
            std::vector<u32> children = {};
        };

        [[nodiscard]] core::result<std::vector<model_prefab_node>> model_prefab_tree(
          const scene::prefab_document &document,
          const std::set<assets::asset_id> &generatedParts
        ) {
            if (document.archive == nullptr || document.archive->entity_count() == 0) {
                return invalid_args("The model prefab has no root");
            }
            const auto &archive = *document.archive;
            const auto ids = scene::scene_component_ids::resolve(archive.registry());
            const auto meshType = archive.registry().find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME));
            std::vector<model_prefab_node> nodes(archive.entity_count());
            for (u32 index = 0; index < archive.entity_count(); ++index) {
                const auto read = [&](ecs::component_id id, auto &value) {
                    static_assert(std::is_trivially_copyable_v<std::remove_reference_t<decltype(value)>>);
                    const auto bytes = archive.component_bytes(index, id);
                    if (bytes.size() != sizeof(value)) {
                        return false;
                    }
                    std::memcpy(&value, bytes.data(), sizeof(value));
                    return true;
                };
                scene::guid guid = {};
                scene::prefab_link link = {};
                scene::name name = {};
                if (!read(ids.guid, guid) || !read(ids.prefabLink, link) || !read(ids.name, name) ||
                  guid.value.is_null() || guid.value != link.assetGuid) {
                    return invalid_args("The model prefab has an invalid node identity");
                }
                nodes[index].id = guid.value;
                nodes[index].name = name.value.view().empty() ? core::string_id::null() : name.value;
                renderer::mesh_renderer_component mesh = {};
                nodes[index].generatedPart = read(meshType, mesh) && generatedParts.contains(mesh.mesh.id());
                scene::parent parent = {};
                const bool hasParent = read(ids.parent, parent);
                if (index == 0 && !hasParent) {
                    continue;
                }
                // Both the saved prefab and the conversion are in prefab_builder's hierarchy order.
                if (!hasParent || !parent.value.is_archive_local() || parent.value.index >= index) {
                    return invalid_args("The model prefab has an invalid parent");
                }
                nodes[parent.value.index].children.push_back(index);
            }
            return nodes;
        }

        // A mesh id follows a slot in the glTF, even if the exporter fills it with a different part.
        // An authored child may have the same name as a generated part, even across revisions.
        // Only a name unique within its kind under the same parent in both revisions identifies a child.
        using child_key = std::pair<core::string_id, bool>;

        [[nodiscard]] std::map<child_key, std::optional<u32>> unique_model_children(
          const std::vector<model_prefab_node> &nodes,
          u32 parent
        ) {
            std::map<child_key, std::optional<u32>> indexed = {};
            for (const u32 child : nodes[parent].children) {
                const auto name = nodes[child].name;
                if (name.is_null()) {
                    continue;
                }
                const auto [found, inserted] = indexed.try_emplace(child_key{name, nodes[child].generatedPart}, child);
                if (!inserted) {
                    found->second.reset();
                }
            }
            return indexed;
        }

        // A connected prefab stores parts by GUID. Recover the generator's sibling order before using
        // the very same name/kind matching as for a flat export, including same-model collision changes.
        [[nodiscard]] core::result<std::vector<model_prefab_node>> original_tree(
          const std::vector<scene::file_entity> &parts, const std::set<assets::asset_id> &generatedParts
        ) {
            std::map<core::uuid, u32> ids = {};
            std::vector<model_prefab_node> nodes(parts.size());
            for (u32 index = 0; index < parts.size(); ++index) {
                const auto &row = parts[index];
                const auto components = row.components.root();
                const auto mesh = components[renderer::MESH_RENDERER_COMPONENT_TYPE_NAME]["mesh"].as_string();
                const auto name = components["conjure.scene.name"]["value"].as_string();
                nodes[index].id = row.guid;
                nodes[index].name = name.empty() ? core::string_id::null() : core::string_id(name);
                nodes[index].generatedPart = generatedParts.contains(core::uuid::parse(mesh).value_or(core::uuid{}));
                ids.emplace(row.guid, index);
            }
            for (u32 index = 1; index < parts.size(); ++index) {
                const auto &parent = parts[index].place.parent;
                const auto found = parent.size() == 1 ? ids.find(parent.ids.front()) : ids.end();
                if (found == ids.end()) {
                    return invalid_args("A generated part has lost its parent in the model base");
                }
                nodes[found->second].children.push_back(index);
            }
            for (auto &node : nodes) {
                std::ranges::sort(node.children, [&](u32 left, u32 right) {
                    const auto &a = parts[left];
                    const auto &b = parts[right];
                    return a.place.order != b.place.order ? a.place.order < b.place.order : a.guid < b.guid;
                });
            }
            std::vector<model_prefab_node> ordered = {};
            ordered.reserve(parts.size());
            std::vector<std::pair<u32, u32>> stack = {{0, 0}};
            while (!stack.empty()) {
                const auto [index, parent] = stack.back();
                stack.pop_back();
                const auto at = static_cast<u32>(ordered.size());
                if (at != 0) {
                    ordered[parent].children.push_back(at);
                }
                const auto &node = nodes[index];
                ordered.push_back({node.id, node.name, node.generatedPart, {}});
                for (auto child = node.children.rbegin(); child != node.children.rend(); ++child) {
                    stack.emplace_back(*child, at);
                }
            }
            if (ordered.size() != nodes.size()) {
                return invalid_args("The model base is not a single tree");
            }
            return ordered;
        }

        using path_key = std::vector<std::pair<std::string_view, bool>>;

        // Relative to the stable root. A generated mesh child can share a name with an authored child.
        // Ambiguous ancestors disqualify their entire branch, even if a leaf name looks unique.
        struct node_paths {
            explicit node_paths(const std::vector<model_prefab_node> &nodes) :
              parent(nodes.size()), safe(nodes.size()) {
                safe[0] = true;
                std::vector<u32> visit = {0};
                for (usize at = 0; at < visit.size(); ++at) {
                    const u32 index = visit[at];
                    const auto unique = unique_model_children(nodes, index);
                    for (const auto child : nodes[index].children) {
                        parent[child] = index;
                        const auto key = child_key{nodes[child].name, nodes[child].generatedPart};
                        const auto match = unique.find(key);
                        safe[child] = safe[index] && match != unique.end() && match->second.has_value();
                        visit.push_back(child);
                    }
                }
            }

            [[nodiscard]] path_key path(const std::vector<model_prefab_node> &nodes, u32 at) const {
                path_key result = {};
                while (at != 0) {
                    result.emplace_back(nodes[at].name.view(), nodes[at].generatedPart);
                    at = parent[at];
                }
                std::ranges::reverse(result);
                return result;
            }

            std::vector<u32> parent;
            std::vector<bool> safe;
        };

        [[nodiscard]] core::status remember_parts(
          const std::vector<model_prefab_node> &before,
          const std::vector<model_prefab_node> &after,
          std::vector<core::uuid> &retained,
          model_base::history &data,
          const ecs::component_registry &registry,
          bool lostParts,
          model_prefab_write &write
        ) {
            using core::json::document;
            const auto lost = data.lost.root();
            std::map<path_key, std::optional<core::uuid>> waiting = {};
            std::set<core::uuid> found = {};
            for (const auto row : lost) {
                const auto id = core::uuid::parse(row["id"].as_string());
                if (!id || id->is_null() || !row["path"].is_array()) {
                    return invalid_args("A lost model part has no identity or path");
                }
                path_key key = {};
                for (const auto item : row["path"]) {
                    key.emplace_back(item[0].as_string(), item[1].as_bool());
                }
                const auto [place, first] = waiting.try_emplace(std::move(key), *id);
                if (!first || row["ambiguous"].as_bool()) {
                    place->second.reset();
                }
            }
            if (!waiting.empty()) {
                const node_paths paths(after);
                for (u32 index = 1; index < after.size(); ++index) {
                    if (!retained[index].is_null() || !paths.safe[index]) {
                        continue;
                    }
                    const auto at = waiting.find(paths.path(after, index));
                    if (at != waiting.end() && at->second) {
                        retained[index] = *at->second;
                        found.insert(*at->second);
                    }
                }
            }
            auto remaining = document::array();
            for (const auto row : lost) {
                const auto id = *core::uuid::parse(row["id"].as_string());
                if (found.contains(id)) {
                    if (row.contains("edit")) {
                        data.returned.emplace(id, document::from_value(row["edit"]));
                    }
                } else {
                    remaining.push_back(row);
                }
            }
            if (lostParts) {
                const node_paths paths(before);
                std::set<core::uuid> live(retained.begin(), retained.end());
                std::map<core::uuid, const scene::file_entity *> originals = {};
                std::map<core::uuid, const scene::file_entity *> applied = {};
                for (const auto &part : data.original) {
                    originals.emplace(part.guid, &part);
                }
                for (const auto &part : data.applied.entities) {
                    applied.emplace(part.guid, &part);
                }
                for (u32 index = 1; index < before.size(); ++index) {
                    const auto &id = before[index].id;
                    if (live.contains(id)) {
                        continue;
                    }
                    auto path = document::array();
                    for (const auto &[name, kind] : paths.path(before, index)) {
                        path.push_back(core::json::array({name, kind}));
                    }
                    auto row = core::json::object({{"id", id.to_string()}, {"path", path}});
                    if (!paths.safe[index]) {
                        row.set("ambiguous", true);
                    }
                    if (const auto base = originals.find(id); base != originals.end()) {
                        const auto now = applied.find(id);
                        CONJURE_TRY_ASSIGN(const auto edit, model_base::lost_edit(
                          now == applied.end() ? nullptr : now->second, *base->second, data, registry
                        ));
                        if (edit.root().size() != 0) {
                            row.set("edit", edit);
                        }
                    }
                    remaining.push_back(row);
                    write.lost.add(before[index].name.view(), id);
                }
            }
            data.lost = std::move(remaining);
            return {};
        }

        /// <summary>
        /// Retains the identities that placed instances reference. Reports the number of old nodes
        /// without a safe match. New parts alone do not orphan any overrides.
        /// </summary>
        [[nodiscard]] core::status retain_model_nodes(
          const core::json::document &previous,
          scene::prefab_document &next,
          const std::set<assets::asset_id> &generatedParts,
          bool sameModel,
          model_base::history &data,
          model_prefab_write &write
        ) {
            const auto &registry = next.archive->registry();
            std::vector<model_prefab_node> before = {};
            if (previous.root()["version"].as_u64() == scene::NESTED_FORMAT_VERSION ||
              previous.root()["modelBase"]["rows"].size() != 0) {
                CONJURE_TRY_ASSIGN(data, model_base::read(previous.root(), registry));
                CONJURE_TRY_ASSIGN(before, original_tree(data.original, generatedParts));
            } else {
                CONJURE_TRY_ASSIGN(const auto old, scene::scene_serializer::parse_prefab(previous.root(), registry));
                CONJURE_TRY_ASSIGN(before, model_prefab_tree(old, generatedParts));
                if (previous.root().contains("modelBase")) {
                    data.lost = core::json::document::from_value(previous.root()["modelBase"]["lost"]);
                }
            }
            CONJURE_TRY_ASSIGN(const auto after, model_prefab_tree(next, generatedParts));
            std::set<core::uuid> reserved = {};
            for (const auto &node : before) {
                if (!reserved.insert(node.id).second) {
                    return invalid_args("The model prefab repeats a node identity");
                }
            }
            for (const auto &part : data.applied.entities) {
                reserved.insert(part.guid);
            }
            for (const auto &instance : data.applied.instances) {
                reserved.insert(instance.guid);
            }
            for (const auto row : data.lost.root()) {
                const auto id = core::uuid::parse(row["id"].as_string());
                if (!id || !reserved.insert(*id).second) {
                    return invalid_args("A lost model part repeats a live identity");
                }
            }
            std::vector<core::uuid> retained(after.size());
            // The caller has checked that both roots are real or both are generated. A rename keeps the root.
            retained[0] = before[0].id;
            std::vector<std::pair<u32, u32>> parents = {{0, 0}};
            // A collision-only change reads the very same ordered nodes. Even identical siblings
            // have an unambiguous match. After a re-export only unique names are safe as before.
            const bool sameOrder = sameModel && std::ranges::equal(before, after, [](const auto &a, const auto &b) {
                return a.name == b.name && a.generatedPart == b.generatedPart && a.children == b.children;
            });
            for (usize index = 0; index < parents.size(); ++index) {
                const auto [oldParent, newParent] = parents[index];
                if (sameOrder) {
                    for (const auto child : after[newParent].children) {
                        retained[child] = before[child].id;
                        parents.emplace_back(child, child);
                    }
                    continue;
                }
                if (before[oldParent].children.empty() || after[newParent].children.empty()) {
                    continue;
                }
                const auto oldNames = unique_model_children(before, oldParent);
                const auto newNames = unique_model_children(after, newParent);
                for (const auto &[key, child] : newNames) {
                    const auto found = oldNames.find(key);
                    if (!child.has_value() || found == oldNames.end() || !found->second.has_value()) {
                        continue;
                    }
                    const u32 prior = *found->second;
                    retained[*child] = before[prior].id;
                    parents.emplace_back(prior, *child);
                }
            }

            const bool lostParts = before.size() != parents.size();
            if (lostParts || data.lost.root().size() != 0) {
                CONJURE_TRY(remember_parts(before, after, retained, data, registry, lostParts, write));
            }

            // A generated archive is immutable and carries only plain components. Check that contract
            // before copying their object images, then change the two identity fields together.
            const auto &archive = *next.archive;
            const auto ids = scene::scene_component_ids::resolve(archive.registry());
            auto result = std::make_shared<ecs::entity_archive>(archive.registry());
            result->reserve(archive.entity_count());
            for (u32 index = 0; index < archive.entity_count(); ++index) {
                const auto &entry = archive.entries()[index];
                ecs::archive_entry copy = {};
                copy.mask = entry.mask;
                copy.components.reserve(entry.components.size());
                for (const auto &component : entry.components) {
                    if (!archive.registry().info(component.id).is_trivial()) {
                        return invalid_args("The generated model has a component that cannot be copied by value");
                    }
                    ecs::archive_component &same = copy.components.emplace_back();
                    same.id = component.id;
                    same.bytes = component.bytes.plain_copy();
                    same.layout = component.layout;
                }
                core::uuid id = retained[index];
                if (id.is_null()) {
                    // Do not recycle even an unmatched id. An instance may still refer to it.
                    id = after[index].id;
                    while (!reserved.insert(id).second) {
                        id = core::uuid::generate();
                    }
                }
                result->push_entry(std::move(copy));
                const scene::guid guid{id};
                const scene::prefab_link link{id};
                std::memcpy(result->mutable_component_bytes(index, ids.guid).data(), &guid, sizeof(guid));
                std::memcpy(result->mutable_component_bytes(index, ids.prefabLink).data(), &link, sizeof(link));
            }
            next.archive = std::move(result);
            return {};
        }

        constexpr std::string_view GENERATOR = "modelPrefab";

        [[nodiscard]] std::string_view text_of(std::span<const std::byte> bytes) {
            return bytes.empty() ? std::string_view{} :
              std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        }

        /// <summary>
        /// Hash the entire JSON value, including members that the scene reader might not understand.
        /// A checkout that changed line endings or the order of object members remains the same asset.
        /// </summary>
        [[nodiscard]] core::result<core::json::document> parse_source(std::string_view text) {
            // Like the prefab importer, parse the source bytes without discarding an invalid prefix.
            auto result = core::json::document::parse(text);
            if (!result.has_value()) {
                return invalid_args("the prefab is not a valid JSON document");
            }
            return result;
        }

        [[nodiscard]] std::string signature(std::string_view canonical) {
            return std::format("{}-{:016x}", canonical.size(), core::hash::fnv1a64(canonical));
        }

        [[nodiscard]] bool generated_for(
          const assets::asset_meta &meta,
          const assets::asset_id &model,
          const assets::asset_id &prefab
        ) {
            const auto stamp = meta.unknown.root()[GENERATOR];
            return meta.id == prefab && meta.importerId == scene::PREFAB_IMPORTER_ID &&
              stamp["version"].as_u64() == 1 && stamp["model"].as_string() == model.to_string() &&
              stamp["prefab"].as_string() == prefab.to_string();
        }

        [[nodiscard]] core::result<assets::asset_meta> read_owned_prefab(
          editor_context &context,
          const assets::asset_id &model,
          const assets::asset_id &prefab,
          model_prefab_write &write,
          core::json::document &previous
        ) {
            auto &files = context.filesystem();
            const auto path = assets::meta_path_of(write.path);
            const auto sidecar = files.read_file(path);
            if (!sidecar.has_value()) {
                return read_failure(path, sidecar.get_error());
            }
            auto metaText = text_of(sidecar.value());
            if (metaText.starts_with("\xEF\xBB\xBF")) {
                metaText.remove_prefix(3);
            }
            auto parsed = assets::parse_asset_meta(metaText);
            if (!parsed.has_value() || parsed.value().id != prefab ||
              parsed.value().importerId != scene::PREFAB_IMPORTER_ID) {
                return invalid_args("the sidecar no longer identifies this prefab");
            }
            const auto stamp = parsed.value().unknown.root()[GENERATOR];
            // Renaming a folder can move both files together. Only their identities and the prefab's
            // content determine whether this sibling still belongs to the generator.
            if (!generated_for(parsed.value(), model, prefab)) {
                return invalid_args("the existing prefab is not the sibling generated for this model");
            }
            auto source = files.read_file(write.path);
            if (!source.has_value()) {
                return read_failure(write.path, source.get_error());
            }
            CONJURE_TRY_ASSIGN(previous, parse_source(text_of(source.value())));
            if (!model_base::matches(previous, stamp)) {
                return invalid_args("the prefab was edited since it was generated. Create a separate model prefab");
            }
            write.previous = std::move(source).value();
            write.previousMeta = sidecar.value();
            return std::move(parsed).value();
        }

        struct mesh_part_path {
            u32 mesh = 0;
            u32 number = 0;
        };

        // Only canonical mesh/<index>/part/<number> entries describe split meshes.
        [[nodiscard]] std::optional<mesh_part_path> mesh_part_of(std::string_view path) {
            constexpr std::string_view PREFIX = "mesh/";
            constexpr std::string_view SEPARATOR = "/part/";
            if (!path.starts_with(PREFIX)) {
                return std::nullopt;
            }
            path.remove_prefix(PREFIX.size());
            const auto at = path.find(SEPARATOR);
            if (at == std::string_view::npos) {
                return std::nullopt;
            }
            const auto decimal = [](std::string_view text) -> std::optional<u32> {
                if (text.empty() || (text.size() > 1 && text.front() == '0') ||
                  text.find_first_not_of("0123456789") != std::string_view::npos) {
                    return std::nullopt;
                }
                return core::str::parse_integer<u32>(text);
            };
            const auto mesh = decimal(path.substr(0, at));
            const auto number = decimal(path.substr(at + SEPARATOR.size()));
            if (!mesh.has_value() || !number.has_value() || *number == 0) {
                return std::nullopt;
            }
            return mesh_part_path{*mesh, *number};
        }

        /// <summary>
        /// The manager can still be displaying the previous version while a reload is in flight.
        /// Use the just-committed blob, checking that it still belongs to this successful import.
        /// </summary>
        [[nodiscard]] core::result<scene::prefab_document> convert_current_model(
          editor_context &context,
          assets::asset_database &database,
          const assets::asset_record &record,
          std::string_view path,
          bool &syntheticRoot,
          std::set<assets::asset_id> &generatedParts,
          std::string &collisionStamp
        ) {
            const auto *cache = database.cache();
            // The watcher may not yet have seen an export over the model. Never present the previous
            // cook as the result of that edit. Use the same size and time as the database's scan.
            CONJURE_TRY_ASSIGN(const auto file, file_path_for(database, path));
            const auto info = source_files(database, record.id).stat(file);
            if (!info.has_value()) {
                return read_failure(path, info.get_error());
            }
            if (!info.value().isRegular || info.value().size != record.sourceSize ||
              static_cast<i64>(info.value().writeTimeNanoseconds) != record.sourceWriteTime ||
              database.is_stale(record.id)) {
                return invalid_args("the model or a sub-asset needs a fresh cook. Reimport the model first");
            }
            if (cache == nullptr || record.status != assets::asset_record_status::OK ||
              record.is_sub_asset() || record.importerId != renderer::GLTF_IMPORTER_ID) {
                return invalid_args("expected an imported glTF model");
            }
            const auto blob = cache->read(record.id);
            if (!blob.has_value()) {
                return wrap(blob.get_error());
            }
            const auto &header = blob.value().header;
            if (header.payloadHash != record.payloadHash || header.type != record.type ||
              header.sourceHash != record.sourceHash || header.settingsHash != record.settingsHash) {
                return invalid_args("the cached model is out of date. Reimport the model first");
            }
            const auto settings = database.read_meta(record.id);
            if (!settings.has_value() || settings.value().id != record.id ||
              settings.value().importerId != record.importerId ||
              assets::canonical_settings_hash(settings.value().settings.root()) != record.settingsHash) {
                return invalid_args("the model sidecar does not match the asset");
            }
            const auto options = renderer::gltf_import_options_from_json(settings.value().settings.root());
            if (!options.has_value()) {
                return wrap(options.get_error());
            }
            const auto model = renderer::model_asset::parse_blob(blob.value().payload);
            if (!model.has_value()) {
                return wrap(model.get_error());
            }
            // A checkout can replace the sub-asset table without touching the source or settings.
            // An index avoids a linear search through the whole sidecar for every mesh and material.
            std::map<std::string_view, assets::asset_id> ids = {};
            for (const auto &entry : settings.value().subAssets) {
                ids.emplace(entry.subPath, entry.id);
                // The sidecar remembers a part dropped by this export too. Part 1 stays on the authored node.
                if (const auto part = mesh_part_of(entry.subPath); part.has_value() && part->number >= 2) {
                    generatedParts.insert(entry.id);
                }
            }
            const auto current = [&](std::string_view subPath, const assets::asset_id &id) {
                const auto found = ids.find(subPath);
                return found != ids.end() && found->second == id;
            };
            collisionStamp.clear();
            std::vector<assets::asset_id> shapes = {};
            const auto matches = [&]() {
                // Count only parts present in the cook. Rebuild their order from the live records,
                // independently of the sidecar on disk, which may have swapped two ids.
                const auto meshes = model.value().meshes();
                std::vector<u8> counts = {};
                for (const auto &id : meshes) {
                    const auto live = database.find(id);
                    if (!live.has_value() || live->parentId != record.id) {
                        return false;
                    }
                    if (const auto part = mesh_part_of(live->subPath)) {
                        if (part->mesh >= counts.size() || counts[part->mesh] == std::numeric_limits<u8>::max()) {
                            return false;
                        }
                        ++counts[part->mesh];
                    } else {
                        counts.push_back(0);
                    }
                }
                const auto meshPaths = renderer::gltf_mesh_sub_paths(counts);
                if (!std::ranges::equal(meshPaths, meshes, current)) {
                    return false;
                }
                if (options->collision != renderer::model_collision::NONE) {
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
                    shapes.resize(meshes.size());
                    std::string stamp(settings->settings.root()["collision"].as_string());
                    for (usize index = 0; index < counts.size(); ++index) {
                        const std::string subPath = std::format("collision/{}", index);
                        const auto shape = ids.find(subPath);
                        const auto bound = database.find_by_path(std::format("{}#{}", path, subPath));
                        if (!bound) {
                            // A collapsed mesh leaves no live shape. Its old reservation can still be in the
                            // sidecar, but a live id belonging to a different part is never such a hole.
                            if (shape != ids.end() && database.find(shape->second).has_value()) {
                                return false;
                            }
                            stamp += shapes[index].to_string();
                            continue;
                        }
                        if (shape == ids.end() || shape->second != *bound) {
                            return false;
                        }
                        const auto live = database.find(shape->second);
                        if (!live || live->parentId != record.id || live->subPath != subPath ||
                          live->status != assets::asset_record_status::OK ||
                          live->type != assets::asset_type_traits<physics::collision_mesh_asset>::id()) {
                            return false;
                        }
                        shapes[index] = live->id;
                        stamp += live->id.to_string();
                    }
                    for (usize index = counts.size(); index < meshPaths.size(); ++index) {
                        const auto part = mesh_part_of(meshPaths[index]);
                        if (part && part->number == 1) {
                            shapes[index] = shapes[part->mesh];
                        }
                    }
                    collisionStamp = signature(stamp);
#else
                    return false;
#endif
                }
                const auto materials = model.value().materials();
                for (usize index = 0; index < materials.size(); ++index) {
                    if (!current(std::format("material/{}", index), materials[index])) {
                        return false;
                    }
                }
                return true;
            };
            if (!matches()) {
                return invalid_args("the model's sub-asset ids changed. Reimport the model first");
            }
            const auto nodes = model.value().nodes();
            syntheticRoot = nodes.empty() ||
              std::ranges::count(nodes, renderer::INVALID_INDEX, &renderer::model_node::parent) > 1;
            return engine::convert_model_to_prefab(
              context.components(), model.value(), core::vfs::path_utils::stem(path),
              {.importCameras = options->importCameras, .collision = options->collision, .collisionMeshes = shapes}
            );
        }

    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    core::result<void> fit_model_collider(
      editor_context &context,
      ecs::entity entity,
      std::string_view type,
      core::json::document &value
    ) {
        const bool box = type == "conjure.physics.box_collider";
        const bool sphere = type == "conjure.physics.sphere_collider";
        const bool capsule = type == "conjure.physics.capsule_collider";
        const bool shape = type == "conjure.physics.mesh_collider" || type == "conjure.physics.convex_collider";
        if (!box && !sphere && !capsule && !shape) {
            return core::status::success();
        }
        const auto given = value.root();
        if (shape ? given.contains("mesh") :
          given.contains("offset") && given.contains(box ? "halfExtents" : "radius") &&
          (!capsule || given.contains("halfHeight"))) {
            return core::status::success();
        }
        const auto &world = context.scene().world();
        const auto meshType = world.registry().find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME));
        const auto *model = meshType.is_valid() ?
          static_cast<const renderer::mesh_renderer_component *>(world.get_raw(entity, meshType)) : nullptr;
        if (model == nullptr || model->mesh.id().is_null()) {
            return core::status::success();
        }
        const auto id = model->mesh.id();
        auto *database = context.asset_database();
        const auto part = database == nullptr ? std::nullopt : database->find(id);
        if (!part || part->status != assets::asset_record_status::OK ||
          part->type != assets::asset_type_traits<renderer::mesh_asset>::id()) {
            return not_available("The mesh is not ready. Try adding the collider after it loads.");
        }
        const auto owner = part->is_sub_asset() ? database->find(part->parentId) : part;
        if (!owner || owner->status != assets::asset_record_status::OK || database->is_stale(owner->id) ||
          database->is_import_deferred(owner->id)) {
            return not_available("The mesh needs a fresh import. Reimport it and try again.");
        }
        const auto file = database->file_path_of(owner->id);
        const auto meta = database->read_meta(owner->id);
        if (!file || !meta.has_value() || meta->id != owner->id || meta->importerId != owner->importerId ||
          assets::canonical_settings_hash(meta->settings.root()) != owner->settingsHash) {
            return not_available("The mesh settings changed. Reimport it and try again.");
        }
        const auto stat = source_files(*database, owner->id).stat(*file);
        const auto *entry = meta->find_sub_asset(part->subPath);
        if (!stat.has_value() || !stat->isRegular || stat->size != owner->sourceSize ||
          static_cast<i64>(stat->writeTimeNanoseconds) != owner->sourceWriteTime ||
          (part->is_sub_asset() && (entry == nullptr || entry->id != id))) {
            return not_available("The mesh changed. Reimport it and try again.");
        }
        if (shape) {
            // Only the first material part stands for the whole mesh in the generated hierarchy.
            std::string path = {};
            if (owner->importerId == renderer::GLTF_IMPORTER_ID && part->subPath.starts_with("mesh/")) {
                if (const auto split = mesh_part_of(part->subPath)) {
                    if (split->number == 1) {
                        path = std::format("collision/{}", split->mesh);
                    }
                } else {
                    path = "collision/" + part->subPath.substr(5);
                }
            }
            const auto *reserved = path.empty() ? nullptr : meta->find_sub_asset(path);
            const auto asset = reserved == nullptr ? std::nullopt : database->find(reserved->id);
            if (!asset || asset->parentId != owner->id || asset->subPath != path ||
              asset->type != assets::asset_type_traits<physics::collision_mesh_asset>::id() ||
              asset->status != assets::asset_record_status::OK) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR, "No matching collision mesh. Choose a separate collision asset in the Mesh field."
                );
                return core::status::success();
            }
            value.set("mesh", asset->id.to_string());
            return core::status::success();
        }

        // Never fit a stale local_bounds component, a world-space box, or a previous version
        // still displayed during a reload. The scene holds the mesh while it is in use.
        auto *manager = context.assets();
        if (manager == nullptr || manager->state_of(id) != assets::asset_state::LOADED ||
          manager->last_error(id) != nullptr) {
            return not_available("The mesh is not ready. Try adding the collider after it loads.");
        }
        const auto hold = manager->make_handle(id);
        const auto *mesh = hold.get<renderer::mesh_asset>();
        if (mesh == nullptr || !mesh->bounds().is_valid()) {
            return not_available("The mesh has no usable bounds. Check the mesh and try again.");
        }
        const auto &bounds = mesh->bounds();
        constexpr f32 MIN_SIZE = 0.0001f;
        const auto half = glm::max(bounds.extents(), math::vec3(MIN_SIZE));
        if (!value.root().contains("offset")) {
            value.set("offset", vec3_json(bounds.center()));
        }
        if (box) {
            if (!value.root().contains("halfExtents")) {
                value.set("halfExtents", vec3_json(half));
            }
        } else {
            const f32 radius = sphere ? std::max({half.x, half.y, half.z}) : std::max(half.x, half.z);
            if (!value.root().contains("radius")) {
                value.set("radius", radius);
            }
            if (capsule && !value.root().contains("halfHeight")) {
                const f32 chosen = value.root()["radius"].as_f32(radius);
                value.set("halfHeight", std::max(half.y - std::abs(chosen), MIN_SIZE));
            }
        }
        return core::status::success();
    }
#endif

    std::string model_prefab_path(std::string_view modelPath) {
        const auto leaf = core::vfs::path_utils::filename(modelPath);
        const auto parent = modelPath.substr(0, modelPath.size() - leaf.size());
        return std::format("{}{}.prefab.json", parent, core::vfs::path_utils::stem(leaf));
    }

    core::result<std::optional<assets::asset_id>> find_model_prefab(
      editor_context &context,
      const assets::asset_database &database,
      const assets::asset_id &model
    ) {
        const auto source = database.asset_path_of(model);
        if (!source.has_value()) {
            return invalid_args("the model no longer has a path");
        }
        const auto matches = [&](const assets::asset_id &id) {
            const auto path = database.asset_path_of(id);
            if (!path.has_value() || database.is_shadowed(id)) {
                return false;
            }
            const auto blocked = model_path_blocked(context, *path);
            if (!blocked.has_value() || blocked.value() || !context.filesystem().exists(*path)) {
                return false;
            }
            const auto meta = database.read_meta(id);
            return meta.has_value() && generated_for(meta.value(), model, id);
        };
        // The usual case needs one sidecar. Only a drop without that sibling consults the other
        // registered prefabs. A lights-only model has no mesh dependency to look up in reverse.
        const auto sibling = database.find_by_path(model_prefab_path(*source));
        if (sibling.has_value() && matches(*sibling)) {
            return sibling;
        }
        std::optional<assets::asset_id> found = std::nullopt;
        for (const auto &record : database.records()) {
            if (record.is_sub_asset() || record.importerId != scene::PREFAB_IMPORTER_ID ||
              record.id == sibling || !matches(record.id)) {
                continue;
            }
            if (found.has_value()) {
                return invalid_args("several prefabs were created from this model. Drag the intended prefab instead");
            }
            found = record.id;
        }
        return found;
    }

    core::result<std::optional<model_prefab_write>> prepare_model_prefab(
      editor_context &context,
      assets::asset_database &database,
      const assets::asset_record &model,
      std::string_view modelPath,
      std::string path,
      model_prefab_action action
    ) {
        // Reimport can cook a read-only mount. With no sibling there is nothing to write or warn about.
        if (action == model_prefab_action::RENEW && !context.filesystem().exists(path) &&
          !context.filesystem().exists(assets::meta_path_of(path))) {
            return std::optional<model_prefab_write>{};
        }
        // A registered but missing source may come back under its old id. Check actual occupants below
        // after resolving the disk spelling, including an orphaned sidecar or a dangling link.
        CONJURE_TRY(prepare_asset_write(context, path));
        CONJURE_TRY_ASSIGN(const bool blocked, model_path_blocked(context, path));
        if (blocked) {
            return invalid_args("a link, directory or special file occupies the prefab or its sidecar");
        }
        model_prefab_write write = {};
        write.path = path;
        assets::asset_meta meta = {};
        core::json::document previous = {};
        const auto owner = database.find_by_path(path);
        const bool present = context.filesystem().exists(path);
        const bool hasMeta = context.filesystem().exists(assets::meta_path_of(path));
        if (!present && !hasMeta && action == model_prefab_action::RENEW) {
            return std::optional<model_prefab_write>{};
        }
        if (present || hasMeta) {
            if (action == model_prefab_action::CREATE || !present || !owner.has_value()) {
                return invalid_args(std::format("a source or sidecar already occupies '{}'", path));
            }
            CONJURE_TRY_ASSIGN(meta, read_owned_prefab(context, model.id, *owner, write, previous));
        } else {
            if (owner.has_value() && database.status_of(*owner) != assets::asset_record_status::MISSING_SOURCE) {
                return invalid_args("another asset is registered at this path");
            }
            meta.id = owner.has_value() ? *owner : assets::asset_id::generate();
            const auto *importer = database.importers().find(scene::PREFAB_IMPORTER_ID);
            if (importer == nullptr) {
                return not_available("the prefab importer is unavailable");
            }
            meta.importerId = std::string(importer->id());
            meta.importerVersion = importer->version();
            meta.settings = importer->default_settings();
        }
        bool syntheticRoot = false;
        std::set<assets::asset_id> generatedParts = {};
        std::string collisionStamp = {};
        auto converted = convert_current_model(
          context, database, model, modelPath, syntheticRoot, generatedParts, collisionStamp
        );
        if (!converted.has_value()) {
            return wrap(converted.get_error());
        }
        model_base::history data = {};
        if (write.previous.has_value()) {
            const auto stamp = meta.unknown.root()[GENERATOR];
            const bool sameModel = stamp["payload"].as_string() == std::format("{:016x}", model.payloadHash);
            if (sameModel && stamp["collision"].as_string() == collisionStamp) {
                return std::optional<model_prefab_write>{};
            }
            if (meta.unknown.root()[GENERATOR]["syntheticRoot"].as_bool() != syntheticRoot) {
                return invalid_args("the model root changed between a real node and a generated parent");
            }
            CONJURE_TRY(retain_model_nodes(previous, converted.value(), generatedParts, sameModel, data, write));
        }
        core::json::writer out = {};
        const auto serialized = scene::scene_serializer::write_prefab(converted.value(), out);
        if (!serialized.has_value()) {
            return wrap(serialized.get_error());
        }
        write.text = out.finish();
        CONJURE_TRY_ASSIGN(auto document, parse_source(write.text));
        const std::string canonical = document.to_canonical_string();
        const bool applied = !data.original.empty();
        const bool tracking = applied || data.lost.root().size() != 0;
        if (!tracking && write.previous.has_value() && canonical == previous.to_canonical_string()) {
            return std::optional<model_prefab_write>{};
        }
        auto stamp = core::json::object({
          {"version", 1}, {"model", model.id.to_string()}, {"prefab", meta.id.to_string()},
          {"content", signature(canonical)},
          {"payload", std::format("{:016x}", model.payloadHash)}, {"syntheticRoot", syntheticRoot},
        });
        if (!collisionStamp.empty()) {
            stamp.set("collision", collisionStamp);
        }
        if (applied) {
            CONJURE_TRY(model_base::merge(document, data, context.components(), write));
        }
        if (tracking) {
            CONJURE_TRY(model_base::seal(document, stamp.root(), data, context.components(), write.text));
        }
        meta.unknown.set(GENERATOR, stamp);
        write.meta = assets::serialize_asset_meta(meta);
        return std::optional<model_prefab_write>(std::move(write));
    }

}
