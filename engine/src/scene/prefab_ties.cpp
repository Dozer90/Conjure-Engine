#include "scene/prefab_ties.h"

#include "scene/prefab_capture.h"

#include "conjure/scene/components.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/ecs/entity_archive.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace conjure::scene::ties {

    namespace {

        using sources = std::map<assets::asset_id, source>;
        using pairs = std::map<u32, u32>;

        core::result<hierarchy> describe(const ecs::entity_archive &archive) {
            const auto ids = scene_component_ids::resolve(archive.registry());
            hierarchy result = {};
            CONJURE_TRY_ASSIGN(result.shape, detail::compute_archive_shape(archive, ids));
            auto &parts = result.parts;
            parts.resize(archive.entity_count());
            for (u32 i = 0; i < parts.size(); ++i) {
                auto &row = parts[i];
                row.id = detail::entry_guid(archive, i, ids).value_or(core::uuid{});
                const auto link = detail::read_component<prefab_link>(archive, i, ids.prefabLink);
                row.link = link.value_or(prefab_link{}).assetGuid;
                const auto instance = detail::read_component<prefab_instance>(archive, i, ids.prefabInstance);
                if (instance) {
                    row.marker = instance->prefab.id();
                }
                row.label = detail::read_component<name>(archive, i, ids.name).value_or(name{}).value;
                const u32 above = result.shape.parents[i];
                if (above != NO_ENTRY) {
                    const auto placement = detail::read_component<parent>(archive, i, ids.parent);
                    row.sibling = placement.value_or(parent{}).siblingIndex;
                    parts[above].children.push_back(i);
                }
                const auto index = result.shape.order[i];
                parts[index].first = i;
                parts[index].end = i + 1;
            }
            for (auto it = result.shape.order.rbegin(); it != result.shape.order.rend(); ++it) {
                auto &row = parts[*it];
                const u32 above = result.shape.parents[*it];
                if (above != NO_ENTRY) {
                    parts[above].end = std::max(parts[above].end, row.end);
                }
                // Equal names are paired in authored sibling order. Break a tie by archive order.
                std::stable_sort(row.children.begin(), row.children.end(), [&](u32 a, u32 b) {
                    return parts[a].sibling < parts[b].sibling;
                });
            }
            return result;
        }

        core::result<sources> index_sources(const hierarchy &flat, const prefab_lookup &inner) {
            sources indexed = {};
            for (const auto &row : flat.parts) {
                if (row.marker.is_null() || indexed.contains(row.marker)) {
                    continue;
                }
                auto &base = indexed[row.marker];
                if (inner.find) {
                    base.tree = inner.find(inner.user, row.marker);
                }
                if (!base.tree || !base.tree->archive) {
                    return core::make_error(scene_error::PREFAB_NOT_LOADED, "missing prefab {}", row.marker);
                }
                const auto &table = base.tree->table;
                CONJURE_TRY_ASSIGN(base.layout, describe(*base.tree->archive));
                const auto &roots = base.layout.shape.roots;
                if (roots.size() != 1 || roots.front() != 0 || table.size() != base.layout.parts.size()) {
                    return core::make_error(scene_error::BAD_FORMAT, "incomplete prefab table for {}", row.marker);
                }
                for (u32 i = 0; i < table.size(); ++i) {
                    if (table[i].path.empty() || !base.byPath.emplace(table[i].path, i).second) {
                        return core::make_error(scene_error::BAD_FORMAT, "invalid part path in {}", row.marker);
                    }
                }
                for (const auto &alias : base.tree->oldIds) {
                    base.aliases.emplace(alias.was, alias.now);
                }
            }
            return indexed;
        }

        // A version 1 link is a single id. It can be a previous name of a part now several copies
        // inside the prefab. A live name always wins, including a live prefix of a longer name.
        u32 linked_entry(const source &base, const core::uuid &id) {
            prefab_path path = {{id}};
            std::set<const prefab_path *> visited = {};
            for (;;) {
                if (const auto found = base.byPath.find(path); found != base.byPath.end()) {
                    return found->second;
                }
                prefab_path prefix = path;
                while (!prefix.empty() && !base.byPath.contains(prefix) && !base.aliases.contains(prefix)) {
                    prefix.ids.pop_back();
                }
                const auto next = base.aliases.find(prefix);
                if (next == base.aliases.end() || base.byPath.contains(prefix) ||
                    !visited.insert(&next->second).second) {
                    return NO_ENTRY;
                }
                auto led = next->second;
                led.ids.insert(led.ids.end(), path.ids.begin() + static_cast<isize>(prefix.size()), path.ids.end());
                if (led.size() > MAX_PREFAB_PATH_LENGTH) {
                    return NO_ENTRY;
                }
                path = std::move(led);
            }
        }

        // Both maps are local to this placed copy. Several copies can use identical inner ids, but
        // no two entries of one copy can claim the same part. Index zero is the root of the source.
        struct copy {
            const hierarchy &flat;
            const sources &indexed;
            const source &base;
            u32 root;
            std::vector<older_match> &result;
            pairs target = {};
            pairs taken = {};

            void tie(u32 entry, u32 original, older_tie how) {
                target.emplace(entry, original);
                taken.emplace(original, entry);
                auto &match = result[entry];
                match.tie = how;
                match.path.ids = {flat.parts[root].id};
                if (original != 0) {
                    const auto &suffix = base.tree->table[original].path.ids;
                    match.path.ids.insert(match.path.ids.end(), suffix.begin(), suffix.end());
                }
            }

            // Hierarchy and ownership need not agree after a move. An owner's path must be tied
            // before its parts and its copy must still enclose this entry.
            bool has_owner(u32 entry, u32 original) const {
                const auto &path = base.tree->table[original].path;
                if (path.size() == 1) {
                    return true;
                }
                auto owner = path;
                owner.ids.pop_back();
                const auto slot = base.byPath.find(owner);
                if (slot == base.byPath.end()) {
                    return false;
                }
                const auto found = taken.find(slot->second);
                return found != taken.end() && flat.below(entry, found->second);
            }

            u32 by_link(u32 entry) const {
                const auto &row = flat.parts[entry];
                for (u32 up = flat.shape.parents[entry]; up != NO_ENTRY; up = flat.shape.parents[up]) {
                    const auto found = target.find(up);
                    if (found == target.end() || flat.parts[up].marker.is_null()) {
                        continue;
                    }
                    const auto &inner = indexed.find(flat.parts[up].marker)->second;
                    const auto named = linked_entry(inner, row.link);
                    if (named != NO_ENTRY && named != 0) {
                        auto relative = up == root ? prefab_path{} : base.tree->table[found->second].path;
                        const auto &suffix = inner.tree->table[named].path.ids;
                        relative.ids.insert(relative.ids.end(), suffix.begin(), suffix.end());
                        const auto slot = base.byPath.find(relative);
                        if (slot != base.byPath.end() && !taken.contains(slot->second) &&
                            base.layout.parts[slot->second].marker == row.marker && has_owner(entry, slot->second)) {
                            return slot->second;
                        }
                    }
                    if (up == root) {
                        break;
                    }
                }
                return NO_ENTRY;
            }

            u32 in_place(u32 original, const std::vector<u32> &candidates) const {
                if (candidates.size() == 1) {
                    return candidates.front();
                }
                const auto home = base.layout.shape.parents[original];
                u32 winner = NO_ENTRY;
                for (const auto entry : candidates) {
                    const auto above = target.find(flat.shape.parents[entry]);
                    if (above != target.end() && above->second == home) {
                        if (winner != NO_ENTRY) {
                            return NO_ENTRY;
                        }
                        winner = entry;
                    }
                }
                return winner;
            }

            void match_links() {
                const auto &range = flat.parts[root];
                usize before = 0;
                do {
                    before = taken.size();
                    std::map<u32, std::vector<u32>> candidates = {};
                    std::vector<u32> order = {};
                    for (u32 i = range.first + 1; i < range.end; ++i) {
                        const auto entry = flat.shape.order[i];
                        if (result[entry].tie != older_tie::OWN || flat.parts[entry].link.is_null()) {
                            continue;
                        }
                        const auto original = by_link(entry);
                        if (original != NO_ENTRY) {
                            auto &group = candidates[original];
                            if (group.empty()) {
                                order.push_back(original);
                            }
                            group.push_back(entry);
                        }
                    }
                    // Settle shallower claims first. A parent tied in this pass may settle a duplicate
                    // below it, and a new instance may expose another set of links in the next pass.
                    const auto &table = base.tree->table;
                    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) {
                        return table[a].path.size() < table[b].path.size();
                    });
                    for (const u32 original : order) {
                        const auto entry = in_place(original, candidates[original]);
                        if (entry != NO_ENTRY) {
                            tie(entry, original, older_tie::BY_LINK);
                        }
                    }
                } while (taken.size() != before);
            }

            void match_names() {
                using kind = std::pair<core::string_id, assets::asset_id>;
                struct siblings {
                    std::vector<u32> left = {};
                    std::vector<u32> right = {};
                };

                const auto &range = flat.parts[root];
                for (u32 i = range.first; i < range.end; ++i) {
                    const auto entry = flat.shape.order[i];
                    const auto found = target.find(entry);
                    if (found == target.end()) {
                        continue;
                    }
                    std::map<kind, siblings> groups = {};
                    for (const auto child : flat.parts[entry].children) {
                        if (result[child].tie == older_tie::OWN) {
                            const auto &row = flat.parts[child];
                            groups[{row.label, row.marker}].left.push_back(child);
                        }
                    }
                    for (const auto child : base.layout.parts[found->second].children) {
                        if (!taken.contains(child)) {
                            const auto &row = base.layout.parts[child];
                            groups[{row.label, row.marker}].right.push_back(child);
                        }
                    }
                    for (const auto &bucket : groups) {
                        const auto &group = bucket.second;
                        if (group.left.size() != group.right.size()) {
                            continue;
                        }
                        for (usize j = 0; j < group.left.size(); ++j) {
                            if (has_owner(group.left[j], group.right[j])) {
                                tie(group.left[j], group.right[j], older_tie::BY_NAME);
                            }
                        }
                    }
                }
            }
        };

        constexpr std::string_view ROOT_COMPONENTS = "/archive/entities/0/components";
        constexpr std::string_view MARKER = "conjure.scene.prefab_instance";
    }

    core::result<prefab_document> parse_older_prefab(
      const core::json::value &in,
      std::string_view fileName,
      const ecs::component_registry &registry
    ) {
        if (!in.at_pointer(ROOT_COMPONENTS).contains(MARKER)) {
            return scene_serializer::parse_prefab(in, registry);
        }
        core::json::document older = core::json::document::from_value(in);
        core::json::document root = core::json::document::from_value(older.at_pointer(ROOT_COMPONENTS));
        (void) root.erase(MARKER);
        if (!older.set_pointer(ROOT_COMPONENTS, root)) {
            return core::make_error(scene_error::BAD_FORMAT, "'{}': the prefab's root can't be read", fileName);
        }
        return scene_serializer::parse_prefab(older.root(), registry);
    }

    bool older_prefab_holds_copies(const core::json::value &in) {
        const core::json::value entities = in["archive"]["entities"];
        if (!entities.is_array()) {
            return false;
        }
        for (usize index = 1; index < entities.size(); ++index) {
            if (entities[index]["components"].contains(MARKER)) {
                return true;
            }
        }
        return false;
    }
}

namespace conjure::scene {

    core::result<std::vector<older_match>> match_older_file(
      const ecs::entity_archive &flat,
      const prefab_lookup &inner
    ) {
        // The version 1 parsers have already migrated fields and tidied switch keys on both sides.
        // No comparison of component values belongs here, including scripts we cannot read today.
        CONJURE_TRY_ASSIGN(const auto layout, ties::describe(flat));
        CONJURE_TRY_ASSIGN(const auto indexed, ties::index_sources(layout, inner));
        std::vector<older_match> result(layout.parts.size());
        for (const auto index : layout.shape.order) {
            if (result[index].tie != older_tie::OWN) {
                continue;
            }
            const auto &entry = layout.parts[index];
            if (entry.id.is_null()) {
                return core::make_error(scene_error::BAD_FORMAT, "older entry {} has no guid for its path", index);
            }
            if (entry.marker.is_null()) {
                result[index].path.ids.push_back(entry.id);
                continue;
            }
            ties::copy instance = {layout, indexed, indexed.find(entry.marker)->second, index, result};
            instance.tie(index, 0, older_tie::BY_LINK);
            instance.match_links();
            instance.match_names();
        }
        return result;
    }

    core::result<prefab_file> older_file_text(
      std::shared_ptr<const ecs::entity_archive> flat,
      prefab_file_kind kind,
      std::string_view name,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        if (flat == nullptr) {
            return core::error(core::error_code::INVALID_ARGUMENT, "older_file_text needs the file's entries");
        }
        CONJURE_TRY_ASSIGN(const std::vector<older_match> matches, match_older_file(*flat, inner));
        // The tree version 2 describes: every entry under the name the match gave it, and the entries that start
        // a copy marked as such. The text is made from the names, so no other column of the table is filled.
        const scene_component_ids ids = scene_component_ids::resolve(registry);
        joined_tree tree = {};
        tree.table.resize(matches.size());
        // Whoever named a part by the guid it had in this file is led to its new name: a scene's copy from before
        // version 2 links to that guid.
        std::vector<old_name> rows = {};
        const std::span<const ecs::archive_entry> entries = flat->entries();
        for (u32 entry = 0; entry < matches.size(); ++entry) {
            tree.table[entry].path = matches[entry].path;
            if (matches[entry].tie == older_tie::OWN) {
                continue;
            }
            const core::uuid guid = detail::entry_guid(*flat, entry, ids).value_or(core::uuid());
            // A scene keeps the guid of every entity in its list of guids, and nobody names a scene's parts.
            if (kind == prefab_file_kind::PREFAB && matches[entry].path.ids.size() > 1 && !guid.is_null()) {
                rows.push_back({.was = {.ids = {guid}}, .now = matches[entry].path});
            }
            if (entries[entry].mask.test(ids.prefabInstance)) {
                tree.table[entry].owner = entry;
            }
        }
        tree.archive = std::move(flat);
        // What a part lacks is written as removed and what differs as set, so the text shows what the file showed.
        const detail::shown_file shown = {.kind = kind, .name = name, .tree = &tree, .rows = rows};
        CONJURE_TRY_ASSIGN(prefab_file text, detail::capture_file(shown, inner, registry));
        // The text is only good when it shows what the file shows: joined, it is compared with the file part by
        // part, so whoever goes on with the text never changes what a person sees.
        CONJURE_TRY_ASSIGN(const join_result joined, join(text, inner, registry));
        if (!joined.unapplied.empty() || !joined.missing.empty()) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': as a file of today it can't be shown as it is: {} of the changes it would hold can't be applied",
              name,
              joined.unapplied.size() + joined.missing.size()
            );
        }
        CONJURE_TRY(detail::check_same_look(tree, joined.tree, kind, name, registry));
        return text;
    }

    core::result<prefab_file> read_prefab_text(
      const core::json::value &in,
      std::string_view fileName,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        CONJURE_TRY_ASSIGN(const u32 version, read_file_version(in));
        if (version >= NESTED_FORMAT_VERSION) {
            return read_prefab_file(in, fileName);
        }
        CONJURE_TRY_ASSIGN(prefab_document parsed, ties::parse_older_prefab(in, fileName, registry));
        return older_file_text(std::move(parsed.archive), prefab_file_kind::PREFAB, parsed.name, inner, registry);
    }

    core::result<prefab_file> read_scene_file_text(
      const core::json::value &in,
      std::string_view fileName,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        CONJURE_TRY_ASSIGN(const u32 version, read_file_version(in));
        if (version >= NESTED_FORMAT_VERSION) {
            return read_prefab_file(in, fileName);
        }
        CONJURE_TRY_ASSIGN(scene_document parsed, scene_serializer::parse_document(in, registry));
        CONJURE_TRY_ASSIGN(
          prefab_file text,
          older_file_text(parsed.archive, prefab_file_kind::SCENE, parsed.name, inner, registry)
        );
        text.settings = std::move(parsed.settings);
        return text;
    }
}
