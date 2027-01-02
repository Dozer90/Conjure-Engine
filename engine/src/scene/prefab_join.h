#pragma once

#include "conjure/scene/prefab_nested.h"

#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity_archive.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What the join of connected prefabs shares with the code that writes a tree back (docs/design/13_scene.md):
// the text of a path, and the walk over every entity field of a part's JSON. A file's text holds numbers of its
// "references", an archive holds entry indices, and both sides have to turn one into the other without knowing
// more about a component than its type tells.

namespace conjure::scene::detail {

    struct path_hash {
        [[nodiscard]] usize operator()(const prefab_path &name) const noexcept {
            u64 hash = name.ids.size();
            for (const core::uuid &id : name.ids) {
                hash = core::hash::combine(core::hash::combine(hash, id.high()), id.low());
            }
            return static_cast<usize>(hash);
        }
    };

    /// <summary>
    /// The entry of each name, without an order.
    /// </summary>
    using path_entries = core::flat_hash_map<prefab_path, u32, path_hash>;

    /// <summary>
    /// While joining, a part keeps its slot until it moves. Leave a hole there to preserve the siblings' order
    /// without shifting every following sibling. The final ordering pass closes all holes together.
    /// </summary>
    template <typename Nodes>
    void rehang(Nodes &nodes, u32 part, u32 to) {
        auto &child = nodes[part];
        if (child.parent != conjure::scene::NO_ENTRY) {
            nodes[child.parent].children[child.sibling] = conjure::scene::NO_ENTRY;
        }
        child.parent = to;
        if (to != conjure::scene::NO_ENTRY) {
            auto &children = nodes[to].children;
            child.sibling = static_cast<u32>(children.size());
            children.emplace_back(part);
        }
    }

    /// <summary>
    /// Names sharing a prefix form one run in path order. Return the entries in their original tree order.
    /// </summary>
    template <typename Path>
    [[nodiscard]] std::vector<u32> parts_under(const std::map<Path, u32> &names, const Path &prefix) {
        std::vector<u32> parts = {};
        for (auto it = names.lower_bound(prefix); it != names.end() && it->first.starts_with(prefix); ++it) {
            parts.push_back(it->second);
        }
        std::sort(parts.begin(), parts.end());
        return parts;
    }

    /// <summary>
    /// Match copies by outer instance and prefab, in encounter order. Either side can make a match ambiguous.
    /// </summary>
    template <typename Key>
    class stand_ins {
        public:
            struct pair {
                u32 goes = conjure::scene::NO_ENTRY;
                u32 comes = conjure::scene::NO_ENTRY;
                bool ambiguous = false;

                [[nodiscard]] bool unique() const {
                    return !ambiguous && goes != conjure::scene::NO_ENTRY && comes != conjure::scene::NO_ENTRY;
                }
            };

            void leaving(const Key &key, u32 entry) {
                pair &row = row_for(key);
                row.ambiguous = row.ambiguous || row.goes != conjure::scene::NO_ENTRY;
                row.goes = entry;
            }

            void arriving(const Key &key, u32 entry) {
                pair &row = row_for(key);
                row.ambiguous = row.ambiguous || row.comes != conjure::scene::NO_ENTRY;
                row.comes = entry;
            }

            [[nodiscard]] std::span<const pair> pairs() const {
                return mRows;
            }

        private:
            std::map<Key, usize> mSlots = {};
            std::vector<pair> mRows = {};

            [[nodiscard]] pair &row_for(const Key &key) {
                const auto [slot, added] = mSlots.try_emplace(key, mRows.size());
                if (added) {
                    mRows.emplace_back();
                }
                return mRows[slot->second];
            }
    };

    /// <summary>
    /// The ids of a path joined by OLD_NAME_SEPARATOR, for messages and for the keys of "oldIds"; "" for none.
    /// </summary>
    [[nodiscard]] std::string path_text(const prefab_path &path);

    /// <summary>
    /// What the number in one entity field becomes: another number, or nothing, which leaves the field empty.
    /// 'field' names the component and field for a message.
    /// </summary>
    using number_map = std::function<std::optional<u32>(u32 number, std::string_view field)>;

    /// <summary>
    /// The components of a part (the object of file_entity::components) with the number of every entity field
    /// replaced through 'map'. A reflected component is walked by its type: an entity field holds the number
    /// itself, null stays null and a reference to the outside stays as it is. A component with a keyed list
    /// (ecs::keyed_list_hook) is walked entry by entry: a field counts as an entity field when the entry's class
    /// says so, or the entry itself for a class nobody knows, and holds the number as an archive-local entity packed
    /// in 64 bits, with 0 for none. A component of an unknown or unavailable type is text and stays untouched.
    /// </summary>
    [[nodiscard]] core::json::document map_part_numbers(
      const core::json::value &components,
      const ecs::component_registry &registry,
      const number_map &map
    );

    /// <summary>
    /// True when one of the components is of a type that can hold such a number. Without one, map_part_numbers gives
    /// back a copy of what it was given.
    /// </summary>
    [[nodiscard]] bool holds_part_numbers(
      const core::json::value &components,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// The same for what a file says about a part (the object of file_change::components): the fields of a "set",
    /// the component of an "add", and the rows of a "list".
    /// </summary>
    [[nodiscard]] core::json::document map_change_numbers(
      const core::json::value &change,
      const ecs::component_registry &registry,
      const number_map &map
    );

    /// <summary>
    /// Reads once every value a version 2 file holds itself, as the join will: the components of its own parts,
    /// the transform of each instance, and what its changes add to a part or set on a reflected component. The
    /// error of the first that does not read, with the part it stands on. A component whose type cannot be read
    /// at the moment is text and is not looked at, and neither is the key that switches a component off.
    /// </summary>
    [[nodiscard]] core::result<void> check_file_values(
      const prefab_file &file,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// 'text' as a writer makes it at the next save: every path led through the old names of the prefabs on its
    /// way. 'names' says which parts there are: a file with the own parts, the instances and the "prefab" entries
    /// and nothing else, so that a part the text removes still has its name. Where an entry that was led meets
    /// one that already has the new name, the second wins, unit by unit.
    /// </summary>
    [[nodiscard]] core::result<prefab_file> lead_file(
      const prefab_file &text,
      const prefab_file &names,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Joins a file that is asked for its names only: the file with nothing removed or moved, which a comparison
    /// reads beside the tree that is shown. No part is too deep for it. A copy can hang where only what is left
    /// of it has room, and the names of the parts it lost are still its names.
    /// </summary>
    [[nodiscard]] core::result<join_result> join_names(
      const prefab_file &names,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// HIERARCHY_TOO_DEEP when the join of a scene's text would hide a copy because it would lie too deep, with
    /// nothing in the log. The copies among 'hidden' (the guids of their roots) are hidden from the start, as a
    /// scene that shows them as placeholders has them. Every other failure is left to the join itself.
    /// </summary>
    [[nodiscard]] core::result<void> check_copy_depth(
      const prefab_file &file,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      std::span<const core::uuid> hidden
    );

    /// <summary>
    /// The rows an open scene holds (the "oldIds" of its text), led on both sides as lead_file leads a path, for
    /// the moment a prefab arrives with rows of its own: a row that still uses a name the prefab has given up
    /// names nothing at the next Apply. A row whose two sides meet says nothing any more and is dropped, and an
    /// old name keeps the first row it has. Sorted by the old name.
    /// </summary>
    [[nodiscard]] core::result<std::vector<old_name>> lead_rows(
      std::span<const old_name> rows,
      const prefab_file &names,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// The tree of a file from before version 2, for a file that holds it as a prefab: every entry is that file's
    /// own part, named by its guid. nullptr when an entry has no guid or two entries share one: nothing can name
    /// such a part.
    /// </summary>
    [[nodiscard]] std::shared_ptr<const joined_tree> plain_tree(
      std::shared_ptr<const ecs::entity_archive> flat,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// A copy of a joined tree's archive with every part tied in memory as the table says (prefab_link,
    /// docs/design/13_scene.md): the root of a copy the file holds itself links to itself with the id of its
    /// prefab's root, and every other part of a prefab links to the instance it is a part of with its id there, a
    /// root deeper inside included. An own part and a placeholder have no link. What hangs at or below an instance
    /// that a file from before version 2 holds flat keeps the link that file gave it, without an owner: nobody has
    /// matched it yet. An empty archive for a tree without one.
    /// </summary>
    [[nodiscard]] ecs::entity_archive tied_archive(const joined_tree &tree, const ecs::component_registry &registry);
}
