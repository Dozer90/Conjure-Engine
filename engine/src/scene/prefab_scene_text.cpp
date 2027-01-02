#include "conjure/scene/prefab_nested.h"

#include "scene/archive_tools.h"
#include "scene/prefab_capture.h"
#include "scene/prefab_join.h"
#include "scene/prefab_ties.h"
#include "scene/scene_json.h"
#include "scene/scene_loader.h"

#include "conjure/scene/components.h"
#include "conjure/scene/log_category.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/world.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The two functions every reader and writer of a scene's text goes through (docs/design/13_scene.md). A scene
// that holds prefabs is a file like a prefab's: opened, it is joined with them, and written, it says only what
// differs from them. What its text says that cannot be shown at the moment (a change for a part of a prefab that
// is missing, a part that went with a removed one) is in no entity, so it stays beside the scene as scene_text
// and goes back into the next text.

using namespace conjure;

namespace conjure::scene {

namespace {

    using version_index = std::map<assets::asset_id, const joined_version *>;

    // Some callers hand us unsorted versions. Keep the first match, including a missing tree.
    [[nodiscard]] version_index by_prefab(std::span<const joined_version> rows) {
        version_index found = {};
        for (const joined_version &row : rows) {
            found.try_emplace(row.prefab, &row);
        }
        return found;
    }

    /// <summary>
    /// Finds a prefab among the versions a scene was joined with, and asks 'now' for one it was not joined with.
    /// The copies in the scene show those versions until they follow, so their text is taken against them: a
    /// wheel that changed outside is not the scene's own change.
    /// </summary>
    struct kept_versions {
        std::span<const joined_version> joinedWith = {};
        const prefab_lookup *now = nullptr;
        // Every prefab that was asked for, each once. One that was not found has no tree, and stays not found for
        // this scene until its copies follow: found by a later look, its parts would count as taken out of copies
        // that never had them.
        std::vector<joined_version> asked = {};
        version_index known = by_prefab(joinedWith);
        std::map<assets::asset_id, usize> answers = {};

        [[nodiscard]] static std::shared_ptr<const joined_tree> find(void *user, const assets::asset_id &prefab) {
            kept_versions &self = *static_cast<kept_versions *>(user);
            const auto [slot, fresh] = self.answers.try_emplace(prefab, self.asked.size());
            if (!fresh) {
                return self.asked[slot->second].tree;
            }
            const auto kept = self.known.find(prefab);
            if (kept != self.known.end()) {
                self.asked.push_back(*kept->second);
                return kept->second->tree;
            }
            std::shared_ptr<const joined_tree> tree = nullptr;
            if (self.now != nullptr && self.now->find != nullptr) {
                tree = self.now->find(self.now->user, prefab);
            }
            self.asked.push_back({prefab, tree});
            return tree;
        }

        [[nodiscard]] prefab_lookup lookup() noexcept {
            return {.find = &kept_versions::find, .user = this};
        }
    };

    /// <summary>
    /// The components a text's bare versions let go of are 'released' while one of them is still joined with.
    /// </summary>
    void keep_released(scene_text &text, const std::vector<std::string> &released) {
        const bool bare = std::ranges::any_of(text.joinedWith, [](const joined_version &version) {
            return version.bare;
        });
        text.released = bare ? released : std::vector<std::string>{};
    }

    void sort_versions(std::vector<joined_version> &versions) {
        std::sort(versions.begin(), versions.end(), [](const joined_version &left, const joined_version &right) {
            return left.prefab < right.prefab;
        });
    }

    [[nodiscard]] prefab_path with_id(const prefab_path &above, const core::uuid &id) {
        prefab_path path = above;
        path.ids.push_back(id);
        return path;
    }

    [[nodiscard]] prefab_path rebased(const prefab_path &path, usize from, const prefab_path &onto) {
        prefab_path out = onto;
        out.ids.insert(out.ids.end(), path.ids.begin() + static_cast<isize>(from), path.ids.end());
        return out;
    }

    /// <summary>
    /// A scene as a tree a writer can read, with what the naming found on the way.
    /// </summary>
    struct shown_scene {
        joined_tree tree = {};
        std::vector<ecs::entity> entities = {};            // per entry
        std::vector<core::uuid> guids = {};                // per entry
        std::vector<u32> parents = {};                     // per entry, NO_ENTRY for a root
        std::vector<u32> linkOwners = {};                  // per entry: the root of the copy its link names
        core::flat_hash_map<core::uuid, u32> byGuid = {};
    };

    /// <summary>
    /// What a caller that only asks who stands where can spare show_scene.
    /// </summary>
    struct show_options {
        bool tiesOnly = false;                             // the archive holds guids, parents, links and markers alone
        const joined_tree *joined = nullptr;               // the kept text joined with the same prefabs, when at hand
    };

    /// <summary>
    /// The scene as a tree a writer can read: one entry per entity in the order of the hierarchy, and for each the
    /// name its text has for it. What ties an entity now decides what it is: the root of a copy by its marker, a
    /// part of a copy by its link. An entity the scene's text already names, found by its guid (which an entity
    /// never changes while it lives), keeps that name while its ties still say what the text says. Where they say
    /// something else, somebody changed it since the text was kept, and the ties count: an entity that was made a
    /// prefab is the root of a copy, a part that was put back into its copy is that copy's part again, and a copy
    /// that was taken apart is plain entities. Everything else is named by its own guid.
    ///
    /// A part the text names whose tie to its copy is gone has left the copy. With 'left' it keeps its old name
    /// here and is listed there, for the caller to take it out of the copy; without, it is named by its guid as
    /// an entity of the scene.
    /// </summary>
    [[nodiscard]] core::result<shown_scene> show_scene(
      const scene &source,
      const scene_text &kept,
      const prefab_lookup &inner,
      std::vector<u32> *left = nullptr,
      const show_options &options = {}
    ) {
        const ecs::component_registry &registry = source.world().registry();
        const scene_component_ids &ids = source.ids();
        std::vector<ecs::entity> entities = {};
        scene_serializer::collect_hierarchy_order(source, entities);
        ecs::component_mask ties = {};
        for (const ecs::component_id id : {ids.guid, ids.parent, ids.prefabLink, ids.prefabInstance}) {
            ties.set(id);
        }
        ecs::archive_options what = {};
        what.only = options.tiesOnly ? &ties : nullptr;
        CONJURE_TRY_ASSIGN(
          ecs::entity_archive captured,
          ecs::entity_archive::capture(source.world(), entities, what)
        );
        const u32 count = captured.entity_count();

        shown_scene shown = {};
        core::flat_hash_map<core::uuid, u32> &live = shown.byGuid;
        live.reserve(count);
        std::vector<core::uuid> &guids = shown.guids;
        guids.resize(count);
        for (u32 entry = 0; entry < count; ++entry) {
            const std::optional<core::uuid> id = detail::entry_guid(captured, entry, ids);
            if (!id.has_value() || !live.try_emplace(*id, entry).second) {
                return core::make_error(
                  scene_error::BAD_FORMAT,
                  "'{}': an entity has no guid, or two share one, so the scene's text cannot name it",
                  source.name()
                );
            }
            guids[entry] = *id;
        }

        // What the text said when it was opened or last written, joined with what the copies show.
        joined_tree joinedHere = {};
        const joined_tree &before = options.joined != nullptr ? *options.joined : joinedHere;
        std::vector<u32> beforeParents = {};
        core::flat_hash_map<core::uuid, u32> named = {};
        if (kept.file.version == NESTED_FORMAT_VERSION) {
            if (options.joined == nullptr) {
                CONJURE_TRY_ASSIGN(join_result joined, join(kept.file, inner, registry));
                joinedHere = std::move(joined.tree);
            }
            beforeParents = detail::archive_parents(*before.archive, ids);
            named.reserve(before.table.size());
            for (u32 entry = 0; entry < before.table.size(); ++entry) {
                const std::optional<core::uuid> id = detail::entry_guid(*before.archive, entry, ids);
                if (id.has_value()) {
                    named.try_emplace(*id, entry);
                }
            }
        }
        const auto before_guid = [&](u32 entry) {
            return detail::entry_guid(*before.archive, entry, ids).value_or(core::uuid{});
        };

        joined_tree &tree = shown.tree;
        tree.table.resize(count);
        shown.linkOwners.assign(count, NO_ENTRY);
        std::vector<std::optional<prefab_link>> links(count);
        std::vector<u8> holdsParts(count, 0);
        for (u32 entry = 0; entry < count; ++entry) {
            links[entry] = detail::read_component<prefab_link>(captured, entry, ids.prefabLink);
            const std::optional<prefab_link> &link = links[entry];
            if (link.has_value() && link->owner.is_archive_local() && link->owner.index < count) {
                shown.linkOwners[entry] = link->owner.index;
                holdsParts[link->owner.index] = 1;
            }
        }
        std::vector<std::optional<prefab_instance>> markers(count);
        for (u32 entry = 0; entry < count; ++entry) {
            markers[entry] = detail::read_component<prefab_instance>(captured, entry, ids.prefabInstance);
        }
        shown.parents = detail::archive_parents(captured, ids);
        const auto found_prefab = [&](const assets::asset_id &prefab) {
            return inner.find != nullptr ? inner.find(inner.user, prefab) : nullptr;
        };
        // The names the text's entities have, for the ones that still live.
        detail::path_entries beforeLive = {};
        beforeLive.reserve(named.size());
        for (const auto &[id, entry] : named) {
            if (live.contains(id)) {
                beforeLive.try_emplace(before.table[entry].path, entry);
            }
        }
        // The trees of the prefabs that hold a missing one, with the parent of each of their parts.
        // Index missing siblings in file order. Each copy consumes its own run from the first free name.
        using missing_key = std::pair<prefab_path, assets::asset_id>;
        using missing_parts = std::map<missing_key, std::vector<prefab_path>>;
        std::map<assets::asset_id, missing_parts> holders = {};
        std::map<missing_key, usize> cursors = {};
        std::set<prefab_path> claimed = {};
        // The names each prefab gives its parts, in the version 'inner' finds: empty for one that is not found.
        std::map<assets::asset_id, std::set<prefab_path>> versions = {};
        // A newly placed root has no scene rows yet. Keep its inherited waits by path, since even a
        // derived member GUID can have been taken already. The fallback parent guards against later moves.
        struct inherited_wait {
            prefab_path parent = {};
            prefab_path place = {};
            u32 frame = 0;
        };
        std::map<assets::asset_id, std::map<prefab_path, inherited_wait>> inherited = {};
        // True when a tie may name an entity 'name': the name starts in a copy the scene holds, and that copy has
        // such a part in the version it shows. An entity can be tied to a part its prefab lost meanwhile (an Undo
        // brought the entity back), or to something that is no copy: it is the scene's own then, and keeps its tie
        // in memory.
        const auto has_part = [&](const prefab_path &name) {
            const auto top = live.find(name.ids.front());
            if (top == live.end() || !markers[top->second].has_value() ||
                tree.table[top->second].owner != top->second) {
                return false;
            }
            const assets::asset_id prefab = markers[top->second]->prefab.id();
            auto parts = versions.find(prefab);
            if (parts == versions.end()) {
                std::set<prefab_path> names = {};
                if (const std::shared_ptr<const joined_tree> version = found_prefab(prefab)) {
                    for (const joined_entry &part : version->table) {
                        names.insert(part.path);
                    }
                    if (!version->waiting.empty() && version->archive != nullptr) {
                        const auto parents = detail::archive_parents(*version->archive, ids);
                        for (const waiting_part &wait : version->waiting) {
                            if (wait.entry >= parents.size() || wait.entry >= version->table.size() ||
                                parents[wait.entry] >= version->table.size()) {
                                continue;
                            }
                            const u32 parent = parents[wait.entry];
                            const prefab_path above = parent == 0 ? prefab_path{} : version->table[parent].path;
                            inherited[prefab].emplace(
                              version->table[wait.entry].path, inherited_wait{above, wait.place, wait.frame}
                            );
                        }
                    }
                }
                parts = versions.emplace(prefab, std::move(names)).first;
            }
            prefab_path inside = {};
            inside.ids.assign(name.ids.begin() + 1, name.ids.end());
            return parts->second.contains(inside);
        };

        std::vector<u8> state(count, 0);                   // 1: being named, 2: named
        // The duplicate of a copy that holds a missing prefab holds it too, under the same id: nothing ties the
        // entity that stands for it, so it is found by where it hangs.
        const auto name_missing = [&](const auto &self, u32 entry) -> void {
            joined_entry &row = tree.table[entry];
            const u32 above = shown.parents[entry];
            if (above == NO_ENTRY || state[above] == 1) {
                return;
            }
            self(self, above);
            const prefab_path hangs = tree.table[above].path;
            const auto top = live.find(hangs.ids.front());
            const bool inCopy = top != live.end() && markers[top->second].has_value() &&
              tree.table[top->second].owner == top->second && tree.table[above].owner != NO_ENTRY;
            if (!inCopy) {
                return;
            }
            const assets::asset_id holds = markers[top->second]->prefab.id();
            const auto [holder, first] = holders.try_emplace(holds);
            if (first) {
                const auto read = found_prefab(holds);
                if (read != nullptr && read->archive != nullptr) {
                    const auto parents = detail::archive_parents(*read->archive, ids);
                    const auto &parts = read->table;
                    for (u32 part = 0; part < parts.size() && part < parents.size(); ++part) {
                        const u32 parent = parents[part];
                        if (!parts[part].placeholder || parent >= parts.size() || parent >= parents.size()) {
                            continue;
                        }
                        const prefab_path where = parents[parent] == NO_ENTRY ? prefab_path{} : parts[parent].path;
                        holder->second[{where, parts[part].originPrefab}].push_back(parts[part].path);
                    }
                }
            }
            prefab_path where = {};
            where.ids.assign(hangs.ids.begin() + 1, hangs.ids.end());
            const auto run = holder->second.find({where, row.originPrefab});
            if (run == holder->second.end()) {
                return;
            }
            usize &cursor = cursors[{hangs, row.originPrefab}];
            prefab_path start = {};
            start.ids = {hangs.ids.front()};
            while (cursor < run->second.size()) {
                prefab_path name = rebased(run->second[cursor++], 0, start);
                if (!beforeLive.contains(name) && claimed.insert(name).second) {
                    row.path = std::move(name);
                    return;
                }
            }
        };
        const auto name_entry = [&](const auto &self, u32 entry) -> void {
            if (state[entry] != 0) {
                return;
            }
            state[entry] = 1;
            joined_entry &row = tree.table[entry];
            const std::optional<prefab_link> &link = links[entry];
            const std::optional<prefab_instance> &marker = markers[entry];
            const u32 owner = shown.linkOwners[entry];
            const auto known = named.find(guids[entry]);
            const joined_entry *was = known != named.end() ? &before.table[known->second] : nullptr;
            const bool wasRoot = was != nullptr && was->owner == known->second;
            const bool wasInside = was != nullptr && was->path.size() > 1;
            // The row the text has, led to the entities of now.
            const auto keep = [&]() {
                row = *was;
                row.owner = NO_ENTRY;
                if (wasRoot) {
                    row.owner = entry;
                } else if (was->owner < before.table.size()) {
                    const auto there = live.find(before_guid(was->owner));
                    row.owner = there != live.end() ? there->second : NO_ENTRY;
                }
            };
            // True when the copy the text names this part in still stands, so that it can be taken out of it.
            const auto copy_stands = [&]() {
                prefab_path above = was->path;
                above.ids.pop_back();
                const auto holder = beforeLive.find(above);
                if (holder == beforeLive.end()) {
                    return false;
                }
                const auto there = live.find(before_guid(holder->second));
                return there != live.end() && markers[there->second].has_value();
            };
            // True when the entity still hangs in the copy the text names it in.
            const auto hangs_inside = [&]() {
                prefab_path above = was->path;
                above.ids.pop_back();
                const u32 root = live.find(before_guid(beforeLive.find(above)->second))->second;
                for (u32 at = shown.parents[entry], steps = 0; at != NO_ENTRY && steps <= count; ++steps) {
                    if (at == root) {
                        return true;
                    }
                    at = shown.parents[at];
                }
                return false;
            };
            // The name its ties give it: the part of a copy, or the root of a copy inside it. False, and nothing
            // is named, when the copy has no part of that name.
            const auto by_tie = [&]() {
                prefab_path name = with_id(tree.table[owner].path, link->assetGuid);
                if (!has_part(name)) {
                    return false;
                }
                row.path = std::move(name);
                row.owner = marker.has_value() ? entry : owner;
                return true;
            };
            const bool tied = owner != NO_ENTRY && owner != entry && state[owner] != 1;
            if (tied) {
                self(self, owner);
            }
            const bool tiedToCopy = tied && tree.table[owner].owner != NO_ENTRY;
            row.path.ids = {guids[entry]};
            if (was == nullptr) {
                if (owner == entry) {
                    // The root of a copy the scene holds itself.
                    row.owner = entry;
                } else if (tied && by_tie()) {
                    // Named by its tie.
                } else if (marker.has_value() && (tied || !link.has_value())) {
                    // The scene holds it from now on: the duplicate of a copy that was inside another, whose parts
                    // are tied to it, or of an entity that stands for a missing prefab.
                    row.owner = entry;
                    if (holdsParts[entry] == 0 && found_prefab(marker->prefab.id()) == nullptr) {
                        row.placeholder = true;
                        row.originPrefab = marker->prefab.id();
                        name_missing(self, entry);
                    }
                }
            } else if (!wasInside && !wasRoot) {
                // The text has it as an entity of the scene.
                if (marker.has_value() && owner == entry) {
                    row.owner = entry;                     // somebody made it a prefab since
                } else if (!tiedToCopy || !by_tie()) {    // tied: a part of what was made a prefab, or back in its copy
                    keep();
                }
            } else if (!wasInside) {
                // The text has it as the root of a copy the scene holds.
                if (tiedToCopy && marker.has_value() && by_tie()) {
                    // Back inside the copy it was taken out of.
                } else if (marker.has_value()) {
                    keep();
                }                                          // and without its marker somebody took the copy apart
            } else if (link.has_value() || (was->placeholder && copy_stands() && hangs_inside())) {
                // The text has it inside a copy, and it is tied as before, or stands for a missing prefab where it
                // stood. It follows a new name of that copy.
                keep();
                prefab_path above = was->path;
                above.ids.pop_back();
                const auto holder = beforeLive.find(above);
                const auto there = holder != beforeLive.end() ? live.find(before_guid(holder->second)) : live.end();
                if (there != live.end() && state[there->second] != 1) {
                    self(self, there->second);
                    if (tree.table[there->second].path != above) {
                        row.path = with_id(tree.table[there->second].path, was->path.ids.back());
                    }
                }
            } else if (copy_stands() && hangs_inside()) {
                keep();
            } else if (copy_stands() && left != nullptr) {
                // It was hung outside its copy.
                keep();
                left->push_back(entry);
            } else if (marker.has_value()) {
                row.owner = entry;                         // a copy that left the one it was in
            }
            // And else an entity of the scene, by its own guid: a new one, a part that left its copy, or what was
            // a copy before somebody took it apart.
            state[entry] = 2;
        };
        for (u32 entry = 0; entry < count; ++entry) {
            name_entry(name_entry, entry);
        }

        // A part that waited for its place still waits when it hangs where it was put meanwhile. Somebody who moved
        // it gave it a place for good.
        const auto hangs_on = [&](u32 entry, const core::uuid &above) {
            const u32 parent = shown.parents[entry];
            return above.is_null() ? parent == NO_ENTRY : parent != NO_ENTRY && guids[parent] == above;
        };
        for (const waiting_part &waits : before.waiting) {
            if (waits.entry >= before.table.size()) {
                continue;
            }
            const auto found = live.find(before_guid(waits.entry));
            const u32 wasAbove = beforeParents[waits.entry];
            if (found != live.end() &&
                hangs_on(found->second, wasAbove == NO_ENTRY ? core::uuid{} : before_guid(wasAbove))) {
                tree.waiting.push_back({found->second, waits.place, waits.frame});
            }
        }
        // And one the text does not know yet.
        for (const kept_wait &waits : kept.waiting) {
            const auto found = live.find(waits.part);
            if (found != live.end() && !named.contains(waits.part) && hangs_on(found->second, waits.above)) {
                tree.waiting.push_back({found->second, waits.place, waits.frame});
            }
        }
        if (!inherited.empty()) {
            std::set<core::uuid> explicitWaits = {};
            for (const auto &wait : kept.waiting) {
                explicitWaits.insert(wait.part);
            }
            for (u32 entry = 0; entry < count; ++entry) {
                const auto &name = tree.table[entry].path;
                const u32 above = shown.parents[entry];
                if (name.size() < 2 || above == NO_ENTRY || named.contains(name.ids.front()) ||
                    named.contains(guids[entry]) || explicitWaits.contains(guids[entry])) {
                    continue;
                }
                const auto top = live.find(name.ids.front());
                if (top == live.end() || !markers[top->second].has_value()) {
                    continue;
                }
                const auto waits = inherited.find(markers[top->second]->prefab.id());
                if (waits == inherited.end()) {
                    continue;
                }
                const prefab_path &start = tree.table[top->second].path;
                const auto wait = waits->second.find(rebased(name, 1, {}));
                if (wait != waits->second.end() && tree.table[above].path == rebased(wait->second.parent, 0, start)) {
                    tree.waiting.push_back({entry, rebased(wait->second.place, 0, start), wait->second.frame + 1});
                }
            }
        }
        std::sort(tree.waiting.begin(), tree.waiting.end(), [](const waiting_part &one, const waiting_part &other) {
            return one.entry < other.entry;
        });
        tree.oldIds = kept.file.oldIds;
        tree.archive = std::make_shared<const ecs::entity_archive>(std::move(captured));
        shown.entities = std::move(entities);
        return shown;
    }

    void collect_subtree(const scene &source, ecs::entity from, std::vector<ecs::entity> &out) {
        out.push_back(from);
        for (const ecs::entity child : source.tree().children_of(from)) {
            collect_subtree(source, child, out);
        }
    }

    /// <summary>
    /// A shown scene as the capture reads it. 'shown' and 'kept' have to outlive what this returns.
    /// </summary>
    [[nodiscard]] detail::shown_file file_of(const scene &source, const shown_scene &shown, const scene_text &kept) {
        detail::shown_file text = {};
        text.kind = prefab_file_kind::SCENE;
        text.name = source.name();
        text.tree = &shown.tree;
        text.wentWithRemoved = kept.wentWithRemoved;
        text.old = &kept.file;
        text.rows = kept.pendingNames;
        // A switch that waits for its struct waits through a step on another copy as it does through a write.
        text.switches = kept.switches;
        text.released = kept.released;
        text.versions = kept.joinedWith;
        return text;
    }

    /// <summary>
    /// A scene as its text names it once every part that left its copy has been taken out of it.
    /// </summary>
    struct settled_scene {
        shown_scene shown = {};
        std::optional<scene_text> taken = {};              // the text after the take-outs; none when no part left

        // 'kept' has to outlive what this returns, as 'this' has.
        [[nodiscard]] const scene_text &text(const scene_text &kept) const noexcept {
            return taken.has_value() ? *taken : kept;
        }
    };

    /// <summary>
    /// Shows the scene, and takes every part out of its copy that somebody hung outside it since the text was
    /// kept: such a part is the scene's own from then on, under the guid it has, and its copy shows it as removed.
    /// The scene's text is not written for every move, so this is done when the scene is read: for a write, for a
    /// step, and for a count. A name that is shown again (a part that was put back into its copy) ends the row
    /// that led it elsewhere. A take-out compares every value, so 'options' count only while nothing left a copy.
    /// </summary>
    [[nodiscard]] core::result<settled_scene> settle_scene(
      const scene &source,
      const scene_text &kept,
      const prefab_lookup &inner,
      const show_options &options = {}
    ) {
        const ecs::component_registry &registry = source.world().registry();
        settled_scene settled = {};
        std::vector<u32> left = {};
        CONJURE_TRY_ASSIGN(settled.shown, show_scene(source, kept, inner, &left, options));
        if (options.tiesOnly && !left.empty()) {
            left.clear();
            CONJURE_TRY_ASSIGN(settled.shown, show_scene(source, kept, inner, &left));
        }
        // All parts that were moved go into one plan, since each plan compares the whole scene. A second round
        // finds nothing as a rule: it is there for a part that only counts as moved once another has left.
        for (usize round = 0; round <= settled.shown.entities.size() && !left.empty(); ++round) {
            const scene_text &now = settled.text(kept);
            detail::plan_request request = {};
            request.scene = file_of(source, settled.shown, now);
            request.part = left.front();
            request.parts = std::span<const u32>(left).subspan(1);
            request.shown = inner;
            CONJURE_TRY_ASSIGN(detail::prefab_plan plan, detail::plan_take_out(request, {}, registry));
            if (plan.renamed.empty()) {
                break;                                     // no move takes anything out of a copy
            }
            scene_text after = now;
            std::set<core::uuid> stopped = {};
            for (const u32 entry : plan.stoppedWaiting) {
                if (entry < settled.shown.guids.size()) {
                    stopped.insert(settled.shown.guids[entry]);
                }
            }
            std::erase_if(after.waiting, [&](const kept_wait &waits) {
                return stopped.contains(waits.part);
            });
            // A switch that waits on a part that left waits under the part's new name. Where one part that left
            // lies below another, the nearest leads.
            if (!after.switches.empty()) {
                std::map<prefab_path, const detail::renamed_part *> renamed = {};
                for (const detail::renamed_part &part : plan.renamed) {
                    renamed.try_emplace(settled.shown.tree.table[part.entry].path, &part);
                }
                for (kept_switch &waits : after.switches) {
                    prefab_path prefix = waits.part;
                    while (!prefix.empty()) {
                        const auto nearest = renamed.find(prefix);
                        if (nearest != renamed.end()) {
                            waits.part = rebased(waits.part, prefix.size(), nearest->second->path);
                            break;
                        }
                        prefix.ids.pop_back();
                    }
                }
            }
            plan.scene.name = std::string(source.name());
            after.file = std::move(plan.scene);
            after.pendingNames = std::move(plan.rows);
            after.wentWithRemoved = std::move(plan.wentWithRemoved);
            settled.taken = std::move(after);
            left.clear();
            CONJURE_TRY_ASSIGN(settled.shown, show_scene(source, *settled.taken, inner, &left));
        }
        if (!left.empty()) {
            CONJURE_TRY_ASSIGN(settled.shown, show_scene(source, settled.text(kept), inner));
        }

        const scene_text &now = settled.text(kept);
        if (!now.pendingNames.empty()) {
            std::set<prefab_path> names = {};
            for (const joined_entry &row : settled.shown.tree.table) {
                names.insert(row.path);
            }
            const auto ended = [&](const old_name &row) {
                return names.contains(row.was);
            };
            if (std::any_of(now.pendingNames.begin(), now.pendingNames.end(), ended)) {
                scene_text after = now;
                std::erase_if(after.pendingNames, ended);
                std::erase_if(after.file.oldIds, ended);
                settled.taken = std::move(after);
                settled.shown.tree.oldIds = settled.taken->file.oldIds;
            }
        }
        return settled;
    }

    /// <summary>
    /// The text of a version 2 scene as it stands, old text first against 'kept'. 'inner' finds the prefabs in the
    /// versions the copies show.
    /// </summary>
    [[nodiscard]] core::result<prefab_file> capture_scene(
      const scene &source,
      const scene_text &given,
      const prefab_lookup &inner
    ) {
        CONJURE_TRY_ASSIGN(const settled_scene settled, settle_scene(source, given, inner));
        const shown_scene &shown = settled.shown;
        const scene_text &kept = settled.text(given);
        const detail::shown_file text = file_of(source, shown, kept);
        CONJURE_TRY_ASSIGN(prefab_file file, detail::capture_file(text, inner, source.world().registry()));
        file.name = std::string(source.name());
        // Old text first for the settings too: the same settings keep the text they had.
        if (detail::canonical_settings(source.settings()) != detail::canonical_settings(kept.file.settings)) {
            file.settings = source.settings();
        }
        return file;
    }

    // Writing brings nothing to the scene. Keep the first own part ahead of the first surviving change.
    void keep_switches(scene_text &next, const prefab_file &file, const scene_text &kept) {
        if (!kept.switches.empty()) {
            std::map<core::uuid, const file_entity *> own = {};
            std::map<prefab_path, const file_change *> changes = {};
            for (const file_entity &entity : file.entities) {
                own.try_emplace(entity.guid, &entity);
            }
            for (const file_change &change : file.changes) {
                if (!change.removed) {
                    changes.try_emplace(change.part, &change);
                }
            }
            for (const kept_switch &waits : kept.switches) {
                const auto part = waits.part.size() == 1 ? own.find(waits.part.ids.front()) : own.end();
                if (part != own.end()) {
                    if (part->second->components.root().contains(waits.key)) {
                        next.switches.push_back(waits);
                    }
                    continue;
                }
                const auto change = changes.find(waits.part);
                if (change != changes.end()) {
                    const core::json::value said = change->second->components.root()[waits.key];
                    if (said.is_valid() && said.contains("add")) {
                        next.switches.push_back(waits);
                    }
                }
            }
        }
        std::sort(next.switches.begin(), next.switches.end());
        next.switches.erase(std::unique(next.switches.begin(), next.switches.end()), next.switches.end());
    }

    /// <summary>
    /// What a text can name: its own parts, its instances, and the prefabs it gives parts, with nothing removed or
    /// moved, so that a part the text removes still has its name.
    /// </summary>
    [[nodiscard]] prefab_file names_of(const prefab_file &text) {
        prefab_file names = {};
        names.kind = text.kind;
        names.version = text.version;
        names.name = text.name;
        for (const file_entity &entity : text.entities) {
            file_entity bare = {};
            bare.guid = entity.guid;
            bare.place = entity.place;
            names.entities.push_back(std::move(bare));
        }
        names.instances = text.instances;
        for (const file_change &change : text.changes) {
            if (change.prefab.has_value()) {
                file_change kind = {};
                kind.part = change.part;
                kind.prefab = change.prefab;
                names.changes.push_back(std::move(kind));
            }
        }
        return names;
    }
}

core::result<detail::opened_scene> detail::join_scene_file(
  prefab_file &&file,
  const prefab_lookup &prefabs,
  const ecs::component_registry &registry,
  std::span<const joined_version> joinedWith
) {
    kept_versions versions = {.joinedWith = joinedWith, .now = &prefabs};
    CONJURE_TRY_ASSIGN(joined_file joined, join_with(file, versions.lookup(), registry));
    opened_scene opened = {};
    opened.tree = joined.tree;
    opened.missing = std::move(joined.missing);
    opened.kept.unapplied = std::move(joined.unapplied);
    opened.kept.switches = std::move(joined.switches);
    opened.kept.wentWithRemoved = std::move(joined.wentWithRemoved);
    // The rows a scene was saved with are the ones it still holds: no Apply has written them into a prefab.
    opened.kept.pendingNames = file.oldIds;
    sort_versions(versions.asked);
    opened.kept.joinedWith = std::move(versions.asked);
    prefab_file head = {};
    head.name = file.name;
    head.settings = file.settings;
    opened.document = joined_scene(std::move(head), joined, registry);
    opened.kept.file = std::move(file);
    return opened;
}

core::result<detail::opened_scene> detail::open_scene_document(
  const core::json::value &in,
  std::string_view fileName,
  const prefab_lookup &prefabs,
  const ecs::component_registry &registry
) {
    CONJURE_TRY_ASSIGN(std::optional<prefab_file> nested, read_nested_text(in, prefab_file_kind::SCENE, fileName));
    if (nested.has_value()) {
        return join_scene_file(std::move(*nested), prefabs, registry);
    }
    opened_scene opened = {};
    CONJURE_TRY_ASSIGN(opened.document, scene_serializer::parse_document(in, registry));
    opened.kept.file.kind = prefab_file_kind::SCENE;
    opened.kept.file.version = SCENE_FORMAT_VERSION;
    opened.kept.file.name = opened.document.name;
    if (prefabs.find == nullptr) {
        return opened;
    }
    return tie_older_scene(std::move(opened), fileName, prefabs, registry);
}

namespace {

    /// <summary>
    /// The roots of a document in the order a load gives them: the listed ones, then the others as they stand.
    /// </summary>
    [[nodiscard]] std::vector<core::uuid> root_order(
      const scene_document &document,
      const ecs::component_registry &registry
    ) {
        std::vector<core::uuid> order = document.roots;
        const std::set<core::uuid> listed(order.begin(), order.end());
        const scene_component_ids ids = scene_component_ids::resolve(registry);
        for (const u32 root : detail::archive_roots(*document.archive, ids)) {
            const std::optional<core::uuid> id = detail::entry_guid(*document.archive, root, ids);
            if (id.has_value() && !listed.contains(*id)) {
                order.push_back(*id);
            }
        }
        return order;
    }

    [[nodiscard]] core::result<detail::opened_scene> tied_scene(
      const detail::opened_scene &plain,
      const prefab_lookup &prefabs,
      const ecs::component_registry &registry
    ) {
        CONJURE_TRY_ASSIGN(
          prefab_file text,
          older_file_text(plain.document.archive, prefab_file_kind::SCENE, plain.document.name, prefabs, registry)
        );
        text.settings = core::json::document::from_value(plain.document.settings.root());
        std::set<core::uuid> said = {};
        for (const file_change &change : text.changes) {
            if (!change.part.empty()) {
                said.insert(change.part.ids[0]);
            }
        }
        CONJURE_TRY_ASSIGN(detail::opened_scene tied, detail::join_scene_file(std::move(text), prefabs, registry));
        if (root_order(tied.document, registry) != root_order(plain.document, registry)) {
            return core::make_error(scene_error::BAD_FORMAT, "the order of its roots would change");
        }
        tied.older = true;
        tied.keptLooks = static_cast<u32>(said.size());
        return tied;
    }
}

detail::opened_scene detail::tie_older_scene(
  opened_scene &&plain,
  std::string_view fileName,
  const prefab_lookup &prefabs,
  const ecs::component_registry &registry
) {
    core::result<opened_scene> tied = tied_scene(plain, prefabs, registry);
    if (!tied.has_value()) {
        plain.older = true;
        plain.untied = tied.get_error().is(scene_error::PREFAB_NOT_LOADED);
        if (plain.untied) {
            CONJURE_LOG_WARN(
              LOG_SCENE,
              "'{}' is an older scene, and a prefab that one of its copies names is missing. It stays an older "
              "scene when it is saved, until the prefab is back.",
              plain.document.name
            );
        } else {
            CONJURE_LOG_WARN(
              LOG_SCENE,
              "'{}' ({}) is an older scene and stays one, because its copies could not be tied to their prefabs: {}",
              plain.document.name,
              fileName,
              tied.get_error().message()
            );
        }
        return std::move(plain);
    }
    if (tied.value().keptLooks == 1) {
        CONJURE_LOG_INFO(
          LOG_SCENE,
          "'{}' is an older scene. 1 copy keeps the look it was saved with, because its prefab has changed since. "
          "Revert the copy to make it follow.",
          tied.value().document.name
        );
    } else if (tied.value().keptLooks > 1) {
        CONJURE_LOG_INFO(
          LOG_SCENE,
          "'{}' is an older scene. {} copies keep the look they were saved with, because their prefabs have "
          "changed since. Revert a copy to make it follow.",
          tied.value().document.name,
          tied.value().keptLooks
        );
    }
    return std::move(tied).value();
}

namespace {
    // Join as a prefab first, with its single root and size/depth limits. Only the in-memory copy is a scene:
    // this lets the ordinary move and follow code work on it, without giving the source a wrapping instance.
    [[nodiscard]] core::result<prefab_draft> joined_draft(
      const assets::asset_id &id,
      prefab_file file,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        if (id.is_null() || file.kind != prefab_file_kind::PREFAB) {
            return core::make_error(scene_error::BAD_FORMAT, "'{}': expected a prefab with an asset id", file.name);
        }
        CONJURE_TRY_ASSIGN(detail::opened_scene opened, detail::join_scene_file(std::move(file), inner, registry));
        const scene_component_ids ids = scene_component_ids::resolve(registry);
        const joined_tree &tree = *opened.tree;
        for (u32 entry = 0; entry < tree.table.size(); ++entry) {
            if (tree.table[entry].owner == entry) {
                const auto marker = detail::read_component<prefab_instance>(*tree.archive, entry, ids.prefabInstance);
                if (marker.has_value() && marker->prefab.id() == id) {
                    return core::make_error(
                      scene_error::HIERARCHY_CYCLE, "'{}': the prefab contains itself", opened.kept.file.name
                    );
                }
            }
            if (tree.table[entry].placeholder) {
                return core::make_error(
                  scene_error::PREFAB_NOT_LOADED,
                  "'{}': the nested prefab {} is missing",
                  opened.kept.file.name,
                  tree.table[entry].originPrefab
                );
            }
        }
        if (!opened.missing.empty()) {
            return core::make_error(
              scene_error::PREFAB_NOT_LOADED,
              "'{}': cannot read the nested prefab {}",
              opened.kept.file.name,
              opened.missing.front()
            );
        }
        prefab_draft draft = {};
        draft.id = id;
        draft.tree = std::move(opened.tree);
        draft.kept = std::move(opened.kept);
        draft.kept.file.kind = prefab_file_kind::SCENE;
        return draft;
    }

    // A prefab derives member guids from the current path. A scene can derive them from a former path, and
    // a newly placed copy can have its own guids. Keep the live ones in the private scene only, by path.
    void keep_draft_guids(prefab_draft &draft, const joined_tree &live, const scene_component_ids &ids) {
        for (u32 entry = 0; entry < live.table.size(); ++entry) {
            const prefab_path &part = live.table[entry].path;
            if (part.size() > 1) {
                const auto guid = detail::entry_guid(*live.archive, entry, ids);
                if (guid.has_value()) {
                    draft.kept.file.guids.push_back({part, *guid});
                }
            }
        }
        std::ranges::sort(draft.kept.file.guids, {}, &listed_guid::part);
    }
}

core::result<prefab_draft> read_prefab_draft(
  const assets::asset_id &id,
  std::string bytes,
  std::string_view fileName,
  const prefab_lookup &inner,
  const ecs::component_registry &registry
) {
    std::string_view text = bytes;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    CONJURE_TRY_ASSIGN(const auto parsed, core::json::document::parse(text));
    CONJURE_TRY_ASSIGN(prefab_file file, read_prefab_text(parsed.root(), fileName, inner, registry));
    CONJURE_TRY_ASSIGN(std::string normalised, write_prefab_file(file));
    CONJURE_TRY_ASSIGN(prefab_draft draft, joined_draft(id, std::move(file), inner, registry));
    keep_draft_guids(draft, *draft.tree, scene_component_ids::resolve(registry));
    if (normalised != bytes) {
        draft.normalised = std::move(normalised);
    }
    draft.bytes = std::move(bytes);
    return draft;
}

core::result<prefab_draft> write_prefab_draft(
  const scene &source,
  const prefab_draft &draft,
  const prefab_lookup &inner
) {
    const auto &registry = source.world().registry();
    const std::string &name = draft.kept.file.name;
    if (!draft.kept.released.empty()) {
        return core::make_error(scene_error::PREFAB_NOT_LOADED, "'{}': wait for its components to reload", name);
    }
    if (!draft.tree || draft.tree->table.empty() || draft.tree->table.front().path.size() != 1 ||
        source.roots().size() != 1 ||
        source.guid_of(source.roots().front().entity) != draft.tree->table.front().path.ids.front()) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': keep the original prefab root", name);
    }
    kept_versions versions = {.joinedWith = draft.kept.joinedWith, .now = &inner};
    const prefab_lookup shown = versions.lookup();
    CONJURE_TRY_ASSIGN(const settled_scene settled, settle_scene(source, draft.kept, shown));
    const scene_text &kept = settled.text(draft.kept);
    detail::shown_file text = file_of(source, settled.shown, kept);
    text.kind = prefab_file_kind::PREFAB;
    text.name = name;
    CONJURE_TRY_ASSIGN(prefab_file file, detail::capture_file(text, shown, registry));
    CONJURE_TRY_ASSIGN(std::string bytes, write_prefab_file(file));
    CONJURE_TRY_ASSIGN(prefab_draft next, joined_draft(draft.id, std::move(file), shown, registry));
    CONJURE_TRY(detail::check_same_look(settled.shown.tree, *next.tree, text.kind, name, registry));
    keep_switches(next.kept, next.kept.file, kept);
    keep_draft_guids(next, settled.shown.tree, source.ids());
    if (bytes == draft.normalised) {
        next.normalised = std::move(bytes);
        next.bytes = draft.bytes;
    } else {
        next.bytes = std::move(bytes);
    }
    return next;
}

core::result<scene_text> open_scene_text(
  scene &target,
  const core::json::value &in,
  std::string_view fileName,
  const prefab_lookup &prefabs,
  scene_id owner,
  guid_policy guids
) {
    CONJURE_TRY_ASSIGN(
      detail::opened_scene opened,
      detail::open_scene_document(in, fileName, prefabs, target.world().registry())
    );
    CONJURE_TRY(scene_serializer::load_scene(target, opened.document, owner, guids));
    return std::move(opened.kept);
}

core::result<void> name_entities(scene &target) {
    // Collected first: a guid that is added moves its entity to another table.
    std::vector<ecs::entity> nameless = {};
    for (const root_entry &entry : target.roots()) {
        target.tree().for_each_in_subtree(entry.entity, [&](ecs::entity member) {
            if (!target.guid_of(member).has_value()) {
                nameless.push_back(member);
            }
        });
    }
    for (const ecs::entity member : nameless) {
        CONJURE_TRY(target.set_guid(member, core::uuid::generate()));
    }
    return core::result<void>::success();
}

core::result<prefab_file_snapshot> snapshot_scene(
  const scene &source,
  const scene_text &kept,
  const prefab_lookup &prefabs,
  std::span<const ecs::entity> lift
) {
    const auto &registry = source.world().registry();
    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    const auto inner = versions.lookup();
    CONJURE_TRY_ASSIGN(const auto settled, settle_scene(source, kept, inner));
    const auto &shown = settled.shown;
    const auto &previous = settled.text(kept);
    const auto text = file_of(source, shown, previous);
    prefab_file_snapshot out = {};
    out.names.reserve(shown.guids.size());
    for (usize index = 0; index < shown.guids.size(); ++index) {
        out.names.push_back({shown.tree.table[index].path, shown.guids[index]});
    }
    std::vector<u32> parts = {};
    for (const auto root : lift) {
        const auto found = shown.byGuid.find(source.guid_of(root).value_or(core::uuid{}));
        if (found == shown.byGuid.end()) {
            return core::make_error(scene_error::INVALID_ENTITY, "The object is no longer in this scene.");
        }
        if (shown.tree.table[found->second].path.size() > 1) {
            parts.push_back(found->second);
        }
    }
    if (!parts.empty()) {
        detail::plan_request request = {};
        request.scene = text;
        request.shown = inner;
        request.lifting = true;
        request.part = parts.front();
        request.parts = std::span<const u32>(parts).subspan(1);
        CONJURE_TRY_ASSIGN(auto plan, detail::plan_take_out(request, {}, registry));
        for (const auto &part : plan.renamed) {
            out.names[part.entry].part = part.path;
        }
        out.detached = !plan.renamed.empty();
        out.file = std::move(plan.scene);
    }
    if (!out.detached) {
        CONJURE_TRY_ASSIGN(out.file, detail::capture_file(text, inner, registry));
    }
    out.file.name = std::string(source.name());
    if (detail::canonical_settings(source.settings()) != detail::canonical_settings(previous.file.settings)) {
        out.file.settings = source.settings();
    }
    return out;
}

core::result<written_scene> write_scene_text(
  const scene &source,
  const scene_text &kept,
  const prefab_lookup &prefabs
) {
    const ecs::component_registry &registry = source.world().registry();
    written_scene written = {};
    if (kept.file.version != NESTED_FORMAT_VERSION) {
        // A file from before version 2 stays one, also when the scene holds copies: those are tied to their
        // prefabs when the project's files are converted, and until then the scene is written as it always was.
        core::json::writer out = {};
        CONJURE_TRY(scene_serializer::save_scene(source, out));
        written.text = out.finish();
        written.kept = kept;
        written.kept.file.name = std::string(source.name());
        return written;
    }

    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    const prefab_lookup inner = versions.lookup();
    CONJURE_TRY_ASSIGN(prefab_file file, capture_scene(source, kept, inner));
    CONJURE_TRY_ASSIGN(written.text, write_prefab_file(file));

    // What the new text says that is not shown at the moment, for the text after this one. Every part is named in
    // it now, so no wait has to be remembered beside it.
    CONJURE_TRY_ASSIGN(join_result again, join(file, inner, registry));
    written.kept.unapplied = std::move(again.unapplied);
    written.kept.switches = std::move(again.switches);
    keep_switches(written.kept, file, kept);
    written.kept.wentWithRemoved = std::move(again.wentWithRemoved);
    written.kept.pendingNames = file.oldIds;
    sort_versions(versions.asked);
    written.kept.joinedWith = std::move(versions.asked);
    keep_released(written.kept, kept.released);
    written.kept.file = std::move(file);
    return written;
}

std::optional<scene_text> without_component_values(
  const scene_text &kept,
  std::span<const ecs::component_id> components,
  const ecs::component_registry &registry
) {
    std::optional<scene_text> out = {};
    for (usize index = 0; index < kept.joinedWith.size(); ++index) {
        const std::shared_ptr<const joined_tree> &tree = kept.joinedWith[index].tree;
        if (tree == nullptr || tree->archive == nullptr) {
            continue;
        }
        std::optional<ecs::entity_archive> bare = tree->archive->without_components(components);
        if (!bare.has_value()) {
            continue;
        }
        if (!out.has_value()) {
            out = kept;
        }
        joined_tree copy = *tree;
        copy.archive = std::make_shared<const ecs::entity_archive>(std::move(*bare));
        out->joinedWith[index].tree = std::make_shared<const joined_tree>(std::move(copy));
        out->joinedWith[index].bare = true;
    }
    if (out.has_value()) {
        for (const ecs::component_id component : components) {
            if (registry.is_registered(component)) {
                out->released.emplace_back(registry.info(component).name.to_string());
            }
        }
        std::sort(out->released.begin(), out->released.end());
        out->released.erase(std::unique(out->released.begin(), out->released.end()), out->released.end());
    }
    return out;
}

core::result<void> note_duplicate(
  scene_text &kept,
  const scene &source,
  ecs::entity original,
  ecs::entity twin,
  const prefab_lookup &prefabs
) {
    return note_duplicate(kept, source, original, std::span(&twin, 1), prefabs);
}

core::result<void> note_duplicate(
  scene_text &kept,
  const scene &source,
  ecs::entity original,
  std::span<const ecs::entity> copies,
  const prefab_lookup &prefabs
) {
    if (kept.file.version != NESTED_FORMAT_VERSION || copies.empty()) {
        return {};
    }
    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    CONJURE_TRY_ASSIGN(const shown_scene shown, show_scene(source, kept, versions.lookup()));
    const std::vector<joined_entry> &table = shown.tree.table;
    std::map<prefab_path, u32> byPath = {};
    std::map<u32, const waiting_part *> waiting = {};
    for (const waiting_part &wait : shown.tree.waiting) {
        waiting.emplace(wait.entry, &wait);
    }
    if (!waiting.empty()) {
        for (u32 entry = 0; entry < table.size(); ++entry) {
            byPath.emplace(table[entry].path, entry);
        }
    }
    std::vector<ecs::entity> first = {};
    collect_subtree(source, original, first);
    std::vector<prefab_path> hidden = {};
    std::vector<kept_wait> notedWaits = {};
    std::set<core::uuid> notedParts = {};
    for (const ecs::entity twin : copies) {
        std::vector<ecs::entity> second = {};
        collect_subtree(source, twin, second);
        if (first.size() != second.size()) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': a duplicate with {} parts of an original with {}",
              source.name(),
              second.size(),
              first.size()
            );
        }
        std::map<u32, u32> twins = {};                         // entry of an original -> entry of its duplicate
        for (usize index = 0; index < first.size(); ++index) {
            const auto from = shown.byGuid.find(source.guid_of(first[index]).value_or(core::uuid{}));
            const auto to = shown.byGuid.find(source.guid_of(second[index]).value_or(core::uuid{}));
            if (from == shown.byGuid.end() || to == shown.byGuid.end()) {
                return core::make_error(
                  scene_error::BAD_FORMAT, "'{}': a part of a duplicate has no guid", source.name()
                );
            }
            twins.emplace(from->second, to->second);
        }
        // True for a part of a copy that was duplicated with it: its tie went to the duplicate.
        const auto went_along = [&](u32 entry) {
            return shown.linkOwners[entry] != entry && twins.contains(shown.linkOwners[entry]);
        };
        // Every other part is the scene's by its own name in the duplicate, though the original may be named through a
        // copy around it: the longest name first, so a path is led by the nearest one.
        std::vector<std::pair<prefab_path, prefab_path>> names = {};
        for (const auto &[from, to] : twins) {
            if (!went_along(from)) {
                names.emplace_back(table[from].path, table[to].path);
            }
        }
        std::sort(names.begin(), names.end(), [](const auto &left, const auto &right) {
            return left.first.size() != right.first.size() ? left.first.size() > right.first.size() : left < right;
        });
        const auto twin_name = [&](const prefab_path &path) -> std::optional<prefab_path> {
            for (const auto &[was, now] : names) {
                if (path.starts_with(was)) {
                    return rebased(path, was.size(), now);
                }
            }
            return std::nullopt;
        };

        // A part that went along and waits. When the copy whose file gives the place was duplicated too, the
        // duplicate's part waits by the same file's word, under the duplicate's name. Otherwise the scene said it, or a
        // copy that is not around the duplicate: there the scene says it.
        for (const auto &[from, to] : twins) {
            const auto row = waiting.find(from);
            if (row == waiting.end() || !went_along(from)) {
                continue;
            }
            const waiting_part &waits = *row->second;
            const std::optional<prefab_path> place = twin_name(waits.place);
            if (!place.has_value()) {
                continue;
            }
            u32 frame = 0;
            if (waits.frame != 0) {
                prefab_path copy = {};
                const usize length = std::min<usize>(waits.frame, waits.place.size());
                copy.ids.assign(waits.place.ids.begin(), waits.place.ids.begin() + static_cast<isize>(length));
                const auto giver = byPath.find(copy);
                if (giver != byPath.end() && twins.contains(giver->second)) {
                    frame = static_cast<u32>(twin_name(copy).value_or(prefab_path{}).size());
                }
            }
            kept_wait noted = {};
            noted.part = shown.guids[to];
            const u32 above = shown.parents[to];
            noted.above = above == NO_ENTRY ? core::uuid{} : shown.guids[above];
            noted.place = *place;
            noted.frame = frame;
            notedParts.insert(noted.part);
            notedWaits.push_back(std::move(noted));
        }
        for (const prefab_path &path : kept.wentWithRemoved) {
            if (std::optional<prefab_path> there = twin_name(path); there.has_value()) {
                hidden.push_back(std::move(*there));
            }
        }
    }
    std::erase_if(kept.waiting, [&](const kept_wait &other) {
        return notedParts.contains(other.part);
    });
    kept.waiting.insert(kept.waiting.end(), notedWaits.begin(), notedWaits.end());
    kept.wentWithRemoved.insert(kept.wentWithRemoved.end(), hidden.begin(), hidden.end());
    std::sort(kept.wentWithRemoved.begin(), kept.wentWithRemoved.end());
    kept.wentWithRemoved.erase(
      std::unique(kept.wentWithRemoved.begin(), kept.wentWithRemoved.end()),
      kept.wentWithRemoved.end()
    );
    return {};
}

namespace {
    /// <summary>
    /// The open scene as a step is asked on it: what is shown, and the entry of the entity the step names.
    /// </summary>
    struct asked_scene {
        settled_scene settled = {};
        u32 part = 0;

        // 'kept' has to outlive what this returns, as 'this' has.
        [[nodiscard]] detail::shown_file file(const scene &source, const scene_text &kept) const {
            return file_of(source, settled.shown, settled.text(kept));
        }
    };

    [[nodiscard]] core::result<asked_scene> ask_scene(
      const scene &source,
      const scene_text &kept,
      ecs::entity root,
      const prefab_lookup &inner
    ) {
        if (kept.file.version != NESTED_FORMAT_VERSION) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': the scene's text is from before version {}, so it names no part of a copy",
              source.name(),
              NESTED_FORMAT_VERSION
            );
        }
        asked_scene asked = {};
        CONJURE_TRY_ASSIGN(asked.settled, settle_scene(source, kept, inner));
        const std::vector<ecs::entity> &entities = asked.settled.shown.entities;
        const auto found = std::find(entities.begin(), entities.end(), root);
        if (found == entities.end()) {
            return core::make_error(
              scene_error::INVALID_ENTITY,
              "'{}': {} is no entity of the scene",
              source.name(),
              root
            );
        }
        asked.part = static_cast<u32>(found - entities.begin());
        return asked;
    }
}

core::result<u32> count_scene_changes(
  const scene &source,
  const scene_text &kept,
  ecs::entity root,
  const prefab_lookup &prefabs
) {
    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    const prefab_lookup inner = versions.lookup();
    CONJURE_TRY_ASSIGN(const asked_scene asked, ask_scene(source, kept, root, inner));
    return detail::count_changes(asked.file(source, kept), asked.part, inner, source.world().registry());
}

core::result<copy_comparison> compare_scene_copy(
  const scene &source,
  const scene_text &kept,
  ecs::entity root,
  const prefab_lookup &prefabs
) {
    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    const prefab_lookup inner = versions.lookup();
    CONJURE_TRY_ASSIGN(const asked_scene asked, ask_scene(source, kept, root, inner));
    copy_comparison result = {};
    const auto file = asked.file(source, kept);
    const auto &registry = source.world().registry();
    CONJURE_TRY_ASSIGN(result.count, detail::count_changes(file, asked.part, inner, registry, &result));
    return result;
}

core::result<prefab_file> plan_scene_step(
  const scene &source,
  const scene_text &kept,
  ecs::entity root,
  scene_step step,
  const prefab_texts &texts,
  const prefab_lookup &prefabs,
  assets::asset_id *stoppedBy,
  const copy_change *only
) {
    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    CONJURE_TRY_ASSIGN(const asked_scene asked, ask_scene(source, kept, root, versions.lookup()));
    detail::plan_request request = {};
    request.scene = asked.file(source, kept);
    request.part = asked.part;
    // The scene is compared with what it shows. Compared with the files of today, every copy of a prefab that
    // changed since would get entries for what it does not show yet.
    request.shown = versions.lookup();
    request.stoppedBy = stoppedBy;
    request.only = only;
    request.recursive = step == scene_step::UNPACK_ALL;
    request.newId = [] {
        return core::uuid::generate();
    };
    const ecs::component_registry &registry = source.world().registry();
    CONJURE_TRY_ASSIGN(
      detail::prefab_plan plan,
      step == scene_step::REVERT
        ? detail::plan_revert(request, texts, registry)
        : detail::plan_unpack(request, texts, registry)
    );
    plan.scene.name = std::string(source.name());
    return std::move(plan.scene);
}

namespace {
    /// <summary>
    /// Apply ('created' is null) or Create on a part of the open scene, as detail::plan_apply and plan_create
    /// plan them.
    /// </summary>
    [[nodiscard]] core::result<planned_prefab> plan_file_step(
      const scene &source,
      const scene_text &kept,
      ecs::entity part,
      const assets::asset_id *created,
      std::string_view createdName,
      const prefab_texts &texts,
      const prefab_lookup &prefabs,
      const copy_change *only = nullptr,
      bool insidePrefab = false
    ) {
        kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
        CONJURE_TRY_ASSIGN(const asked_scene asked, ask_scene(source, kept, part, versions.lookup()));
        const shown_scene &shown = asked.settled.shown;
        detail::plan_request request = {};
        request.scene = asked.file(source, kept);
        request.part = asked.part;
        request.only = only;
        request.insidePrefab = insidePrefab;
        request.newId = [] {
            return core::uuid::generate();
        };
        // An entity that is tied to a copy and named as the scene's own was a part of that copy until its prefab
        // lost it.
        std::vector<detail::lost_part> lost = {};
        const ecs::world &world = source.world();
        for (u32 entry = 0; entry < shown.entities.size(); ++entry) {
            const ecs::entity entity = shown.entities[entry];
            const prefab_link *tie = world.get<const prefab_link>(entity);
            if (tie == nullptr || tie->owner.is_null() || tie->owner == entity || tie->assetGuid.is_null() ||
                shown.tree.table[entry].path.size() != 1) {
                continue;
            }
            const u32 root = shown.linkOwners[entry];
            if (root != NO_ENTRY && root != entry && shown.tree.table[root].owner == root) {
                lost.push_back({.entry = entry, .copy = root, .id = tie->assetGuid});
            }
        }
        request.lost = lost;
        u32 made = 0;
        if (created != nullptr) {
            request.created = *created;
            request.createdName = createdName;
            // The ids of a new prefab's parts come from its own id, so the same scene gives the same file each
            // time: whoever wrote the file plans again when the prefab has loaded, and compares.
            request.newId = [&made, created] {
                return instance_member_guid(*created, *created, made++);
            };
        }
        const ecs::component_registry &registry = world.registry();
        CONJURE_TRY_ASSIGN(
          detail::prefab_plan plan,
          created != nullptr ? detail::plan_create(request, texts, registry)
                             : detail::plan_apply(request, texts, registry)
        );
        planned_prefab planned = {};
        planned.prefab = plan.prefab;
        planned.file = std::move(plan.file);
        planned.scene = std::move(plan.scene);
        planned.scene.name = std::string(source.name());
        for (const detail::renamed_part &renamed : plan.renamed) {
            if (shown.tree.table[renamed.entry].path.size() == 1 && renamed.owner != renamed.entry) {
                planned.handed.push_back(shown.entities[renamed.entry]);
            }
        }
        return planned;
    }
}

core::result<planned_prefab> plan_scene_apply(
  const scene &source,
  const scene_text &kept,
  ecs::entity root,
  const prefab_texts &texts,
  const prefab_lookup &prefabs,
  const copy_change *only,
  bool insidePrefab
) {
    return plan_file_step(source, kept, root, nullptr, {}, texts, prefabs, only, insidePrefab);
}

core::result<planned_prefab> plan_scene_create(
  const scene &source,
  const scene_text &kept,
  ecs::entity part,
  const assets::asset_id &created,
  std::string_view name,
  const prefab_texts &texts,
  const prefab_lookup &prefabs
) {
    return plan_file_step(source, kept, part, &created, name, texts, prefabs);
}

core::result<brought_scene> bring_scene_to_text(
  scene &target,
  const scene_text &kept,
  const prefab_file &text,
  const prefab_lookup &prefabs,
  assets::asset_manager *assets
) {
    if (text.kind != prefab_file_kind::SCENE || text.version != NESTED_FORMAT_VERSION) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}': a scene is brought only to a version {} scene text",
          text.name,
          NESTED_FORMAT_VERSION
        );
    }
    ecs::world &world = target.world();
    const ecs::component_registry &registry = world.registry();
    const scene_component_ids &ids = target.ids();

    // Both sides are read before anything changes: the scene as its text names it, and the text joined. An entity
    // the game created since the text was written has no name in it yet.
    CONJURE_TRY(name_entities(target));
    CONJURE_TRY_ASSIGN(
      detail::opened_scene opened,
      detail::join_scene_file(prefab_file(text), prefabs, registry, kept.joinedWith)
    );
    const joined_tree &wanted = *opened.tree;
    // Only who stands where is asked of the scene: its values are compared one by one below. Where it is brought to
    // the very text it keeps, that text is joined already.
    show_options asked = {};
    asked.tiesOnly = true;
    asked.joined = &text == &kept.file ? &wanted : nullptr;
    kept_versions versions = {.joinedWith = kept.joinedWith, .now = &prefabs};
    CONJURE_TRY_ASSIGN(const settled_scene settled, settle_scene(target, kept, versions.lookup(), asked));
    const shown_scene &shown = settled.shown;
    const ecs::entity_archive &archive = *opened.document.archive;
    const std::span<const ecs::archive_entry> entries = archive.entries();
    const u32 count = archive.entity_count();
    const u32 liveCount = static_cast<u32>(shown.entities.size());
    CONJURE_TRY_ASSIGN(const detail::archive_shape shape, detail::compute_archive_shape(archive, ids));

    detail::path_entries byPath = {};
    byPath.reserve(liveCount);
    for (u32 entry = 0; entry < liveCount; ++entry) {
        byPath.try_emplace(shown.tree.table[entry].path, entry);
    }
    brought_scene brought = {};
    std::vector<ecs::entity> &made = brought.entities;
    made.assign(count, ecs::NULL_ENTITY);
    std::vector<u8> stays(liveCount, 0);
    for (u32 entry = 0; entry < count; ++entry) {
        const auto found = byPath.find(wanted.table[entry].path);
        if (found != byPath.end() && stays[found->second] == 0) {
            made[entry] = shown.entities[found->second];
            stays[found->second] = 1;
        }
    }
    // A part that got a new name (an Unpack makes a copy's part the scene's own, and its Undo a copy's again) is
    // found by its guid, which no step changes.
    std::vector<std::optional<core::uuid>> wantedGuids(count);
    for (u32 entry = 0; entry < count; ++entry) {
        wantedGuids[entry] = detail::entry_guid(archive, entry, ids);
        if (!made[entry].is_null() || !wantedGuids[entry].has_value()) {
            continue;
        }
        const auto found = shown.byGuid.find(*wantedGuids[entry]);
        if (found != shown.byGuid.end() && stays[found->second] == 0) {
            made[entry] = shown.entities[found->second];
            stays[found->second] = 1;
        }
    }

    // The second key: below one copy, a copy that goes and a copy of the same prefab that comes are the same
    // entities when each is the only one (a Revert takes a copy the scene added for the prefab's own that was
    // taken away, and its Undo the other way round). Their parts are found by their names inside the prefab.
    detail::stand_ins<std::pair<core::uuid, assets::asset_id>> standIns = {};
    // The outermost copy an entry hangs in: the guid of its root, null when it hangs in none.
    const auto outermost = [](std::span<const joined_entry> table, std::span<const u32> parents, u32 entry) {
        core::uuid found = {};
        for (u32 above = parents[entry]; above != NO_ENTRY; above = parents[above]) {
            if (table[above].owner == above && table[above].path.size() == 1) {
                found = table[above].path.ids[0];
            }
        }
        return found;
    };
    for (u32 entry = 0; entry < liveCount; ++entry) {
        const u32 above = shown.parents[entry];
        if (stays[entry] != 0 || shown.tree.table[entry].owner != entry || above == NO_ENTRY || stays[above] == 0) {
            continue;
        }
        const prefab_instance *marker = std::as_const(world).get<const prefab_instance>(shown.entities[entry]);
        const core::uuid below = outermost(shown.tree.table, shown.parents, entry);
        if (marker != nullptr && !marker->prefab.id().is_null() && !below.is_null()) {
            standIns.leaving({below, marker->prefab.id()}, entry);
        }
    }
    for (u32 entry = 0; entry < count; ++entry) {
        const u32 above = shape.parents[entry];
        const bool root = wanted.table[entry].owner == entry;
        if (!made[entry].is_null() || !root || above == NO_ENTRY || made[above].is_null()) {
            continue;
        }
        const std::optional<prefab_instance> marker =
          detail::read_component<prefab_instance>(archive, entry, ids.prefabInstance);
        const core::uuid below = outermost(wanted.table, shape.parents, entry);
        if (marker.has_value() && !marker->prefab.id().is_null() && !below.is_null()) {
            standIns.arriving({below, marker->prefab.id()}, entry);
        }
    }
    std::map<prefab_path, u32> unmatched = {};
    if (!standIns.pairs().empty()) {
        for (u32 entry = 0; entry < count; ++entry) {
            if (made[entry].is_null()) {
                unmatched.emplace(wanted.table[entry].path, entry);
            }
        }
    }
    for (const auto &row : standIns.pairs()) {
        if (!row.unique()) {
            continue;
        }
        const prefab_path &from = wanted.table[row.comes].path;
        const prefab_path &to = shown.tree.table[row.goes].path;
        for (const u32 entry : detail::parts_under(unmatched, from)) {
            const prefab_path &name = wanted.table[entry].path;
            if (!made[entry].is_null()) {
                continue;
            }
            prefab_path live = to;
            const auto rest = name.ids.begin() + static_cast<std::ptrdiff_t>(from.size());
            live.ids.insert(live.ids.end(), rest, name.ids.end());
            const auto found = byPath.find(live);
            if (found != byPath.end() && stays[found->second] == 0) {
                made[entry] = shown.entities[found->second];
                stays[found->second] = 1;
            }
        }
    }

    // An entity that stays leaves a parent that goes, and then what the text no longer names is destroyed.
    for (u32 entry = 0; entry < liveCount; ++entry) {
        const u32 above = shown.parents[entry];
        if (stays[entry] != 0 && above != NO_ENTRY && stays[above] == 0) {
            CONJURE_TRY(target.set_parent(shown.entities[entry], ecs::NULL_ENTITY, reparent_mode::KEEP_LOCAL));
        }
    }
    for (u32 entry = 0; entry < liveCount; ++entry) {
        if (stays[entry] != 0) {
            continue;
        }
        brought.destroyed.push_back(shown.guids[entry]);
        brought.gone.push_back(shown.entities[entry]);
        const u32 above = shown.parents[entry];
        if (above == NO_ENTRY || stays[above] != 0) {
            CONJURE_TRY(target.destroy_now(shown.entities[entry]));
        }
    }

    // Every part has an entity with the guid the text gives it. A new one starts as a root. An entity whose guid
    // changes lets go of the old one first: another may be about to take it.
    std::vector<u32> renamed = {};
    for (u32 entry = 0; entry < count; ++entry) {
        if (made[entry].is_null()) {
            CONJURE_TRY_ASSIGN(made[entry], target.create_entity(core::string_id{}));
            brought.created.push_back(made[entry]);
        }
        if (wantedGuids[entry].has_value() && target.guid_of(made[entry]) != wantedGuids[entry]) {
            CONJURE_TRY(target.set_guid(made[entry], core::uuid::generate()));
            renamed.push_back(entry);
        }
    }
    for (const u32 entry : renamed) {
        CONJURE_TRY(target.set_guid(made[entry], *wantedGuids[entry]));
    }

    // The components. The parent and the guid go through the scene, which keeps the tree and the index of guids.
    // An entity field holds the number of an entry in the archive and is led to that entry's entity, as an
    // instantiation does it.
    const ecs::entity_remap::policy policy = archive.source() == ecs::archive_source::PERSISTED
      ? ecs::entity_remap::policy::LOAD_LOCAL : ecs::entity_remap::policy::PRESERVE;
    ecs::entity_remap remap(std::vector<ecs::entity>(count), policy);
    for (u32 entry = 0; entry < count; ++entry) {
        remap.set(entry, made[entry]);
    }
    struct late_link {
        ecs::entity entity = {};
        ecs::component_id id = {};
    };
    // What a prefab's version holds no value of at the moment stays on the parts of its copies: the text cannot
    // say whether such a part has it.
    ecs::component_mask released = {};
    for (const std::string &name : kept.released) {
        if (const ecs::component_id id = registry.find(core::string_id(name)); id.is_valid()) {
            released.set(id);
        }
    }
    std::set<assets::asset_id> bare = {};
    if (!released.none()) {
        for (const joined_version &version : kept.joinedWith) {
            if (version.bare) {
                bare.insert(version.prefab);
            }
        }
    }
    std::vector<late_link> lateLinks = {};
    std::vector<std::byte> converted = {};
    std::vector<std::byte> led = {};
    ecs::command_buffer commands(world);
    ecs::command_buffer again(world);
    for (u32 entry = 0; entry < count; ++entry) {
        const ecs::entity entity = made[entry];
        const ecs::archive_entry &want = entries[entry];
        const ecs::component_mask has = world.mask_of(entity);
        for (const ecs::archive_component &component : want.components) {
            if (component.id == ids.parent || component.id == ids.guid) {
                continue;
            }
            const ecs::component_info &info = registry.info(component.id);
            if (info.is_tag()) {
                continue;
            }
            CONJURE_TRY_ASSIGN(std::span<const std::byte> bytes, ecs::current_bytes(info, component, converted));
            if (!info.entityFieldOffsets.empty()) {
                led.assign(bytes.begin(), bytes.end());
                for (const u32 offset : info.entityFieldOffsets) {
                    ecs::entity reference = {};
                    std::memcpy(&reference, led.data() + offset, sizeof(ecs::entity));
                    reference = remap.resolve(reference);
                    std::memcpy(led.data() + offset, &reference, sizeof(ecs::entity));
                }
                bytes = led;
            }
            // A serializer of its own leads its entities in the component itself, once it is on the entity.
            const bool ownLinks = info.reflection == nullptr && info.serializer.remapEntities != nullptr;
            if (ownLinks) {
                // A script set owns its attachment identities. Replacing even an identical set would
                // invalidate a pending Inspector edit. Compare the full ordered lists with live links,
                // never the handles or the file-local numbers. Only remap a copy until a change is certain.
                if (has.test(component.id) && info.serializer.keyedList != nullptr &&
                    info.serializer.writeJson != nullptr) {
                    const auto *current = std::as_const(world).get_raw(entity, component.id);
                    detail::component_image candidate(info, bytes.data());
                    info.serializer.remapEntities(candidate.data(), remap);
                    core::json::writer before = {};
                    core::json::writer after = {};
                    if (current != nullptr && info.serializer.writeJson(current, before).has_value() &&
                        info.serializer.writeJson(candidate.data(), after).has_value() &&
                        before.finish() == after.finish()) {
                        continue;
                    }
                }
                lateLinks.push_back({entity, component.id});
            }
            if (!has.test(component.id)) {
                commands.add_raw(entity, component.id, bytes);
                continue;
            }
            if (ownLinks) {
                // Whoever keeps something beside such a component hears of a new value only when the component is
                // added (a script's set gets its owner then, and the assets its fields name are asked for). So the
                // one that is there goes, and the text's comes as a new one.
                commands.remove_raw(entity, component.id);
                again.add_raw(entity, component.id, bytes);
                // Its switch goes with the one that goes, and a switch alone is dropped. So one that the text holds
                // off is switched off again when it is back, whether it was off before or not.
                if (info.offTag.is_valid() && want.mask.test(info.offTag)) {
                    again.add_raw(entity, info.offTag);
                }
                continue;
            }
            // A plain value that is there already is left alone, so that nothing looks changed that is not.
            const bool plain = info.ops.copy == nullptr && info.entityFieldOffsets.empty() && !ownLinks;
            const void *now = std::as_const(world).get_raw(entity, component.id);
            if (plain && now != nullptr && std::memcmp(now, bytes.data(), info.size) == 0) {
                continue;
            }
            commands.set_raw(entity, component.id, bytes);
        }
        // The tags, those that switch a component off among them, and what the text does not give the part.
        want.mask.for_each_set([&](ecs::component_id id) {
            if (registry.info(id).is_tag() && !has.test(id)) {
                commands.add_raw(entity, id);
            }
        });
        const bool keeps = wanted.table[entry].owner != NO_ENTRY && bare.contains(wanted.table[entry].originPrefab);
        has.for_each_set([&](ecs::component_id id) {
            if (id == ids.parent || id == ids.guid || want.mask.test(id) || registry.info(id).is_transient()) {
                return;
            }
            if (keeps && released.test(id)) {
                return;
            }
            commands.remove_raw(entity, id);
        });
    }
    // One after the other: what goes has to be gone before it comes again.
    u32 skipped = world.flush(commands).skipped;
    skipped += world.flush(again).skipped;
    if (skipped != 0) {
        return core::make_error(
          scene_error::INVALID_ENTITY,
          "'{}': {} change(s) found their entity gone while the scene was brought to its text",
          text.name,
          skipped
        );
    }
    for (const late_link &link : lateLinks) {
        if (void *cell = world.get_raw(link.entity, link.id, true)) {
            registry.info(link.id).serializer.remapEntities(cell, remap);
        }
    }

    // The tree. An entity that gets another parent lets go of the one it has first, with what hangs on it. So every
    // entity is hung with nothing below it but what belongs there, and no tree in between is deeper than the one
    // the text asks for, which the shape has checked.
    for (const u32 entry : shape.order) {
        const ecs::entity entity = made[entry];
        const u32 above = shape.parents[entry];
        const ecs::entity has = target.tree().parent_of(entity);
        if (!has.is_null() && (above == NO_ENTRY || has != made[above])) {
            CONJURE_TRY(target.set_parent(entity, ecs::NULL_ENTITY, reparent_mode::KEEP_LOCAL));
        }
    }
    // Parents before children, each child at its place among its siblings, and then the roots.
    std::vector<u32> next(count, 0);
    std::vector<ecs::entity> roots = {};
    for (const u32 entry : shape.order) {
        const ecs::entity entity = made[entry];
        const u32 above = shape.parents[entry];
        if (above == NO_ENTRY) {
            if (!target.tree().parent_of(entity).is_null()) {
                CONJURE_TRY(target.set_parent(entity, ecs::NULL_ENTITY, reparent_mode::KEEP_LOCAL));
            }
            roots.push_back(entity);
            continue;
        }
        const u32 index = next[above]++;
        if (target.tree().parent_of(entity) != made[above]) {
            CONJURE_TRY(target.set_parent(entity, made[above], reparent_mode::KEEP_LOCAL, index));
        } else if (target.tree().sibling_index(entity) != index) {
            CONJURE_TRY(target.set_sibling_index(entity, index));
        }
    }
    CONJURE_TRY(target.set_root_order(roots));

    if (assets != nullptr) {
        scene_serializer::bind_asset_refs(world, made, *assets, &brought.bound);
    }
    brought.kept = std::move(opened.kept);
    keep_released(brought.kept, kept.released);
    brought.missing = std::move(opened.missing);
    return brought;
}

namespace {

    [[nodiscard]] bool starts_in(const prefab_path &name, const std::set<core::uuid> &members) {
        return !name.empty() && members.contains(name.ids.front());
    }

    [[nodiscard]] const joined_version *version_of(std::span<const joined_version> rows, const assets::asset_id &id) {
        for (const joined_version &row : rows) {
            if (row.prefab == id) {
                return &row;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// follow_scene's work. With 'fixed' the scene is led to those versions of their prefabs and stays on the
    /// versions it shows for every other one; without, every prefab is taken as 'prefabs' publishes it.
    /// </summary>
    [[nodiscard]] core::result<brought_scene> lead_scene(
      scene &target,
      const scene_text &kept,
      const prefab_lookup &prefabs,
      const scene_text *fixed,
      assets::asset_manager *assets
    ) {
        if (kept.file.version != NESTED_FORMAT_VERSION) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': the scene's text is from before version {}, so its copies are not tied to their prefabs",
              target.name(),
              NESTED_FORMAT_VERSION
            );
        }
        const ecs::component_registry &registry = target.world().registry();

        // What the scene says itself, taken against the versions its copies show: read against today's wheel, what
        // the wheel had yesterday would be the scene's own change, and the copy would never follow.
        kept_versions shows = {.joinedWith = kept.joinedWith, .now = &prefabs};
        CONJURE_TRY_ASSIGN(prefab_file text, capture_scene(target, kept, shows.lookup()));

        // Every prefab in today's version. One that publishes nothing at the moment (its file is missing or does not
        // read) keeps the version the copies show: they stay as they are until it is back.
        // Such a version may be one that let go of a module's values: then those stay as they are on the copies too.
        scene_text today = {};
        std::vector<std::string> released = kept.released;
        const version_index given = fixed == nullptr ? version_index{} : by_prefab(fixed->joinedWith);
        for (const joined_version &version : shows.asked) {
            if (fixed != nullptr) {
                const auto found = given.find(version.prefab);
                today.joinedWith.push_back(found != given.end() ? *found->second : version);
                continue;
            }
            std::shared_ptr<const joined_tree> tree =
              prefabs.find != nullptr ? prefabs.find(prefabs.user, version.prefab) : nullptr;
            const bool stays = tree == nullptr;
            today.joinedWith.push_back({version.prefab, stays ? version.tree : std::move(tree), stays && version.bare});
        }
        if (fixed != nullptr) {
            for (const std::string &component : fixed->released) {
                if (std::find(released.begin(), released.end(), component) == released.end()) {
                    released.push_back(component);
                }
            }
        }
        keep_released(today, released);
        sort_versions(today.joinedWith);

        // Names are led at once: the text, and the rows the scene holds until an Apply writes them, on both sides.
        // The file is written with the new names at its next save, and until then old text first compares with this.
        kept_versions now = {.joinedWith = today.joinedWith, .now = &prefabs};
        const prefab_file names = names_of(text);
        CONJURE_TRY_ASSIGN(prefab_file led, detail::lead_file(text, names, now.lookup(), registry));
        // lead_file already checked this same shape. An empty migration list needs no second expansion.
        if (!text.oldIds.empty()) {
            CONJURE_TRY_ASSIGN(led.oldIds, detail::lead_rows(text.oldIds, names, now.lookup(), registry));
        }
        today.pendingNames = led.oldIds;
        today.file = std::move(led);
        return bring_scene_to_text(target, today, today.file, prefabs, assets);
    }

}

core::result<brought_scene> follow_scene(
  scene &target,
  const scene_text &kept,
  const prefab_lookup &prefabs,
  assets::asset_manager *assets
) {
    return lead_scene(target, kept, prefabs, nullptr, assets);
}

scene_text said_about(const scene &source, const scene_text &kept, std::span<const ecs::entity> roots) {
    std::set<core::uuid> members = {};
    std::set<assets::asset_id> prefabs = {};
    for (const ecs::entity root : roots) {
        if (!source.contains(root)) {
            continue;
        }
        source.tree().for_each_in_subtree(root, [&](ecs::entity member) {
            if (const std::optional<core::uuid> guid = source.guid_of(member)) {
                members.insert(*guid);
            }
            if (const prefab_instance *marker = source.world().get<prefab_instance>(member)) {
                prefabs.insert(marker->prefab.id());
            }
        });
    }

    scene_text said = {};
    said.file.kind = kept.file.kind;
    said.file.version = kept.file.version;
    said.file.name = kept.file.name;
    for (const file_entity &entity : kept.file.entities) {
        if (members.contains(entity.guid)) {
            said.file.entities.push_back(entity);
        }
    }
    for (const file_instance &instance : kept.file.instances) {
        if (members.contains(instance.guid)) {
            said.file.instances.push_back(instance);
            prefabs.insert(instance.prefab);
        }
    }
    for (const file_change &change : kept.file.changes) {
        if (starts_in(change.part, members)) {
            said.file.changes.push_back(change);
            if (change.prefab.has_value() && !change.prefab->is_null()) {
                prefabs.insert(*change.prefab);
            }
        }
    }
    for (const file_reference &row : kept.file.references) {
        if (starts_in(row.part, members)) {
            said.file.references.push_back(row);
        }
    }
    for (const old_name &row : kept.file.oldIds) {
        if (starts_in(row.was, members)) {
            said.file.oldIds.push_back(row);
        }
    }
    for (const listed_guid &row : kept.file.guids) {
        if (starts_in(row.part, members)) {
            said.file.guids.push_back(row);
        }
    }
    for (const prefab_path &part : kept.unapplied) {
        if (starts_in(part, members)) {
            said.unapplied.push_back(part);
        }
    }
    for (const kept_switch &waits : kept.switches) {
        if (starts_in(waits.part, members)) {
            said.switches.push_back(waits);
        }
    }
    for (const prefab_path &part : kept.wentWithRemoved) {
        if (starts_in(part, members)) {
            said.wentWithRemoved.push_back(part);
        }
    }
    for (const old_name &row : kept.pendingNames) {
        if (starts_in(row.was, members)) {
            said.pendingNames.push_back(row);
        }
    }
    for (const kept_wait &waits : kept.waiting) {
        if (members.contains(waits.part)) {
            said.waiting.push_back(waits);
        }
    }
    for (const joined_version &version : kept.joinedWith) {
        if (prefabs.contains(version.prefab)) {
            said.joinedWith.push_back(version);
        }
    }
    keep_released(said, kept.released);
    return said;
}

bool shows_other_versions(const scene_text &kept, const scene_text &said) {
    const version_index versions = by_prefab(kept.joinedWith);
    for (const joined_version &version : said.joinedWith) {
        const auto now = versions.find(version.prefab);
        if (now != versions.end() && now->second->tree != version.tree) {
            return true;
        }
    }
    return false;
}

core::result<brought_scene> show_versions_of(
  scene &target,
  const scene_text &kept,
  const scene_text &said,
  const prefab_lookup &prefabs,
  assets::asset_manager *assets
) {
    return lead_scene(target, kept, prefabs, &said, assets);
}

bool note_version(scene_text &kept, const assets::asset_id &prefab, std::shared_ptr<const joined_tree> tree) {
    if (const joined_version *now = version_of(kept.joinedWith, prefab)) {
        return now->tree == tree;
    }
    kept.joinedWith.push_back({prefab, std::move(tree), false});
    sort_versions(kept.joinedWith);
    return true;
}

void say_again(scene_text &kept, const scene_text &said) {
    prefab_file &file = kept.file;
    std::set<core::uuid> own = {};
    for (const file_entity &entity : file.entities) {
        own.insert(entity.guid);
    }
    for (const file_instance &instance : file.instances) {
        own.insert(instance.guid);
    }
    bool entities = false;
    for (const file_entity &entity : said.file.entities) {
        if (own.insert(entity.guid).second) {
            file.entities.push_back(entity);
            entities = true;
        }
    }
    if (entities) {
        std::sort(file.entities.begin(), file.entities.end(), [](const file_entity &left, const file_entity &right) {
            return left.guid < right.guid;
        });
    }
    bool instances = false;
    for (const file_instance &instance : said.file.instances) {
        if (own.insert(instance.guid).second) {
            file.instances.push_back(instance);
            instances = true;
        }
    }
    if (instances) {
        std::sort(
          file.instances.begin(),
          file.instances.end(),
          [](const file_instance &left, const file_instance &right) {
              return left.guid < right.guid;
          }
        );
    }

    // What 'kept' says under a name stays: it is the newer word.
    std::set<prefab_path> changed = {};
    for (const file_change &change : file.changes) {
        changed.insert(change.part);
    }
    bool changes = false;
    for (const file_change &change : said.file.changes) {
        if (changed.insert(change.part).second) {
            file.changes.push_back(change);
            changes = true;
        }
    }
    if (changes) {
        std::sort(file.changes.begin(), file.changes.end(), [](const file_change &left, const file_change &right) {
            return left.part < right.part;
        });
    }
    // A number that names another part by now stays that part's.
    std::set<u32> numbers = {};
    for (const file_reference &row : file.references) {
        numbers.insert(row.number);
    }
    bool references = false;
    for (const file_reference &row : said.file.references) {
        if (numbers.insert(row.number).second) {
            file.references.push_back(row);
            references = true;
        }
    }
    if (references) {
        std::sort(
          file.references.begin(),
          file.references.end(),
          [](const file_reference &left, const file_reference &right) {
              return left.number < right.number;
          }
        );
    }
    const auto add_names = [](std::vector<old_name> &rows, const std::vector<old_name> &more) {
        std::set<prefab_path> names = {};
        for (const old_name &row : rows) {
            names.insert(row.was);
        }
        bool added = false;
        for (const old_name &row : more) {
            if (names.insert(row.was).second) {
                rows.push_back(row);
                added = true;
            }
        }
        if (added) {
            std::sort(rows.begin(), rows.end(), [](const old_name &left, const old_name &right) {
                return left.was < right.was;
            });
        }
    };
    add_names(file.oldIds, said.file.oldIds);
    add_names(kept.pendingNames, said.pendingNames);
    std::set<prefab_path> listed = {};
    for (const listed_guid &row : file.guids) {
        listed.insert(row.part);
    }
    bool guids = false;
    for (const listed_guid &row : said.file.guids) {
        if (listed.insert(row.part).second) {
            file.guids.push_back(row);
            guids = true;
        }
    }
    if (guids) {
        std::sort(file.guids.begin(), file.guids.end(), [](const listed_guid &left, const listed_guid &right) {
            return left.part < right.part;
        });
    }

    const auto add_paths = [](std::vector<prefab_path> &paths, const std::vector<prefab_path> &more) {
        std::set<prefab_path> seen(paths.begin(), paths.end());
        for (const prefab_path &path : more) {
            if (seen.insert(path).second) {
                paths.push_back(path);
            }
        }
    };
    add_paths(kept.unapplied, said.unapplied);
    add_paths(kept.wentWithRemoved, said.wentWithRemoved);
    std::set<kept_switch> switches(kept.switches.begin(), kept.switches.end());
    for (const kept_switch &waits : said.switches) {
        if (switches.insert(waits).second) {
            kept.switches.push_back(waits);
        }
    }
    std::set<core::uuid> waiting = {};
    for (const kept_wait &row : kept.waiting) {
        waiting.insert(row.part);
    }
    for (const kept_wait &waits : said.waiting) {
        if (waiting.insert(waits.part).second) {
            kept.waiting.push_back(waits);
        }
    }

    bool bare = false;
    std::set<assets::asset_id> versions = {};
    for (const joined_version &version : kept.joinedWith) {
        versions.insert(version.prefab);
    }
    for (const joined_version &version : said.joinedWith) {
        if (versions.insert(version.prefab).second) {
            kept.joinedWith.push_back(version);
            bare = bare || version.bare;
        }
    }
    sort_versions(kept.joinedWith);
    if (bare) {
        for (const std::string &component : said.released) {
            if (std::find(kept.released.begin(), kept.released.end(), component) == kept.released.end()) {
                kept.released.push_back(component);
            }
        }
    }
}

}   // namespace conjure::scene
