#include "scene/prefab_capture.h"

#include "scene/archive_tools.h"
#include "scene/prefab_join.h"

#include "conjure/scene/components.h"
#include "conjure/scene/log_category.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_error.h"

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/serialization.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::scene;

// Writing connected prefabs. docs/design/13_scene.md has the rules; the order of this file:
//
//   1. what a text says about one part, as units that are kept or made one by one
//   2. a joined tree as a writer reads it: parents, children, names, and where a part is at home
//   3. the numbers of entity fields: one number space for the three texts that are compared
//   4. the order of siblings
//   5. capture_file: the shown tree against the join of its bare file
//   6. plan_apply and plan_create, which are made of joins and captures

namespace {

    namespace json = core::json;
    using json::document;
    using json::value;
    using detail::path_text;

    constexpr u32 NO_PART = NO_ENTRY;

    // While texts are compared, an entity field of the shown tree and of the inner prefabs holds a number from
    // here up, one per path. Only the ones that end up in the written text become rows of "references".
    constexpr u32 FIRST_PROVISIONAL = REFERENCE_NUMBER_END;

    // A file gives a part another kind level by level, so the base is joined again once per level at most.
    constexpr u32 KIND_ROUNDS = MAX_PREFAB_PATH_LENGTH + 1;

    /*=======================================================================*/
    // 1. What a text says about one part

    /// <summary>
    /// The sibling a part follows, and its number among those that follow the same one.
    /// </summary>
    struct placed_after {
        prefab_path after = {};
        u32 order = 0;

        [[nodiscard]] bool operator==(const placed_after &) const = default;
    };

    /// <summary>
    /// What a text says about one part, in the units that old text first is asked for.
    /// </summary>
    struct unit {
        bool removed = false;
        std::optional<prefab_path> parent = {};            // moved: the parent it has here
        std::optional<placed_after> order = {};            // its place among its siblings
        std::optional<assets::asset_id> kind = {};         // an instance of that prefab from here on, or of none
        document components = document::object();

        [[nodiscard]] bool says_nothing() const {
            return !removed && !parent.has_value() && !order.has_value() && !kind.has_value() &&
              components.root().size() == 0;
        }
    };

    using text_map = std::map<prefab_path, unit>;

    [[nodiscard]] unit unit_of(const file_change &change) {
        unit said = {};
        said.removed = change.removed;
        if (change.place.has_value()) {
            said.parent = change.place->parent;
            said.order = placed_after{change.place->after, change.place->order};
        }
        said.kind = change.prefab;
        said.components = change.components;
        return said;
    }

    [[nodiscard]] prefab_path path_start(const prefab_path &name, usize count) {
        prefab_path start = {};
        start.ids.assign(name.ids.begin(), name.ids.begin() + static_cast<isize>(std::min(count, name.size())));
        return start;
    }

    [[nodiscard]] prefab_path tail(const prefab_path &name, usize from) {
        prefab_path rest = {};
        if (from < name.size()) {
            rest.ids.assign(name.ids.begin() + static_cast<isize>(from), name.ids.end());
        }
        return rest;
    }

    [[nodiscard]] prefab_path joined(const prefab_path &start, const prefab_path &rest) {
        prefab_path whole = start;
        whole.ids.insert(whole.ids.end(), rest.ids.begin(), rest.ids.end());
        return whole;
    }

    /*=======================================================================*/
    // 2. A joined tree as a writer reads it

    /// <summary>
    /// The names of the components a file says in fields of its own, never under "components".
    /// </summary>
    struct own_fields {
        std::string parent = {};
        std::string guid = {};
        std::string prefabInstance = {};
        std::string prefabLink = {};
        std::string name = {};
        std::string transform = {};

        own_fields(const ecs::component_registry &registry, const scene_component_ids &ids) :
            parent(registry.info(ids.parent).name.to_string()),
            guid(registry.info(ids.guid).name.to_string()),
            prefabInstance(registry.info(ids.prefabInstance).name.to_string()),
            prefabLink(registry.info(ids.prefabLink).name.to_string()),
            name(registry.info(ids.name).name.to_string()),
            transform(registry.info(ids.localTransform).name.to_string()) {}
    };

    /// <summary>
    /// A joined tree as a writer reads it. The names start as the table's paths. A plan gives a part that changes
    /// hands its new name here, and looks at one copy alone through a view that names only that copy's parts
    /// (the others have no name, and count as not there).
    /// </summary>
    class view {
        public:
            const joined_tree *tree = nullptr;
            std::vector<prefab_path> names = {};           // per entry; empty: not a part of this view
            std::vector<prefab_path> targets = {};         // what an entity field that names the entry is written
                                                           // as, when that is not its name; empty: nothing
            bool ownTargets = false;                       // 'targets' counts
            std::vector<bool> instance = {};               // the entry is the root of a copy
            u32 root = 0;                                  // a prefab's root
            std::map<u32, prefab_path> homes = {};         // a part that hangs outside this view: where it hangs
            std::shared_ptr<const std::set<prefab_path>> known = nullptr;  // the paths that name a part, when more
                                                                           // than this view's own do
            std::vector<u32> parents = {};
            std::vector<std::vector<u32>> children = {};   // in the order of the siblings
            std::vector<u32> roots = {};
            std::map<prefab_path, u32> byPath = {};
            std::vector<assets::asset_id> markers = {};    // the prefab an entry is the root of a copy of
            std::vector<core::uuid> guids = {};
            std::map<u32, waiting_part> wants = {};
            std::shared_ptr<const document> text = nullptr;
            // The components of every entry in 'text'. An index into a JSON array walks it from its start.
            std::shared_ptr<const std::vector<value>> entryComponents = nullptr;

            // A comparison of one handed-over instance stores just its entries. Archive rows and the
            // targets of entity fields still use the original scene's numbering.
            std::vector<u32> sourceRows = {};
            std::span<const prefab_path> sceneTargets = {};

            [[nodiscard]] u32 source_row(u32 entry) const {
                return sourceRows.empty() ? entry : sourceRows[entry];
            }

            [[nodiscard]] static core::result<view> make(
              const joined_tree &tree,
              const scene_component_ids &ids,
              std::string_view name
            ) {
                view made = {};
                made.tree = &tree;
                if (tree.archive == nullptr || tree.archive->entity_count() != tree.table.size()) {
                    return core::make_error(
                      scene_error::BAD_FORMAT,
                      "'{}': the tree has no row for each of its entries",
                      name
                    );
                }
                const ecs::entity_archive &archive = *tree.archive;
                const u32 count = archive.entity_count();
                made.parents = detail::archive_parents(archive, ids);
                made.names.resize(count);
                made.instance.resize(count, false);
                made.children.resize(count);
                made.markers.resize(count);
                made.guids.resize(count);
                std::vector<u32> places(count, 0);
                for (u32 entry = 0; entry < count; ++entry) {
                    made.names[entry] = tree.table[entry].path;
                    if (!made.byPath.emplace(made.names[entry], entry).second || made.names[entry].empty()) {
                        return core::make_error(
                          scene_error::BAD_FORMAT,
                          "'{}': the path {} names two parts of the tree, or none",
                          name,
                          path_text(tree.table[entry].path)
                        );
                    }
                    const std::optional<parent> above = detail::read_component<parent>(archive, entry, ids.parent);
                    places[entry] = above.has_value() ? above->siblingIndex : 0;
                    if (made.parents[entry] == NO_ENTRY) {
                        made.roots.push_back(entry);
                    } else {
                        made.children[made.parents[entry]].push_back(entry);
                    }
                    made.instance[entry] = tree.table[entry].owner == entry;
                    if (made.instance[entry]) {
                        const std::optional<prefab_instance> marker =
                          detail::read_component<prefab_instance>(archive, entry, ids.prefabInstance);
                        if (marker.has_value()) {
                            made.markers[entry] = marker->prefab.id();
                        }
                    }
                    const std::optional<guid> held = detail::read_component<guid>(archive, entry, ids.guid);
                    if (held.has_value()) {
                        made.guids[entry] = held->value;
                    }
                }
                for (std::vector<u32> &siblings : made.children) {
                    std::stable_sort(siblings.begin(), siblings.end(), [&](u32 left, u32 right) {
                        return places[left] < places[right];
                    });
                }
                for (const waiting_part &waits : tree.waiting) {
                    if (waits.entry < count) {
                        made.wants.emplace(waits.entry, waits);
                    }
                }
                json::writer out = {};
                CONJURE_TRY(ecs::write_archive_json(archive, out));
                CONJURE_TRY_ASSIGN(document written, document::parse(out.finish()));
                made.text = std::make_shared<const document>(std::move(written));
                std::vector<value> rows = {};
                rows.reserve(count);
                for (const value row : std::as_const(*made.text).root()["entities"]) {
                    rows.push_back(row["components"]);
                }
                made.entryComponents = std::make_shared<const std::vector<value>>(std::move(rows));
                return made;
            }

            [[nodiscard]] u32 count() const noexcept {
                return static_cast<u32>(parents.size());
            }

            [[nodiscard]] const prefab_path &path(u32 entry) const noexcept {
                return names[entry];
            }

            [[nodiscard]] bool has(u32 entry) const noexcept {
                return !names[entry].empty();
            }

            /// <summary>
            /// What an entity field that names 'entry' is written as, or an empty path for nothing.
            /// </summary>
            [[nodiscard]] const prefab_path &target(u32 entry) const noexcept {
                if (!sceneTargets.empty()) {
                    return sceneTargets[entry];
                }
                return ownTargets ? targets[entry] : names[entry];
            }

            /// <summary>
            /// Gives a part another name.
            /// </summary>
            void rename(u32 entry, prefab_path to) {
                byPath.erase(names[entry]);
                byPath[to] = entry;
                names[entry] = std::move(to);
            }

            /// <summary>
            /// True when 'name' names a part, here or in what this view is a piece of.
            /// </summary>
            [[nodiscard]] bool names_part(const prefab_path &name) const {
                return known != nullptr ? known->contains(name) : byPath.contains(name);
            }

            /// <summary>
            /// The parts 'name' gives a name alone, under those names. A part whose parent is not among them hangs
            /// on 'onto', or is a root when that is NO_PART. Nothing waits and nothing has a home yet: whoever asks
            /// says so afterwards.
            /// </summary>
            [[nodiscard]] view subset(const std::function<prefab_path(u32)> &name, u32 onto) const {
                view part = {};
                part.tree = tree;
                part.text = text;
                part.entryComponents = entryComponents;
                part.markers = markers;
                part.guids = guids;
                part.instance = instance;
                part.names.resize(count());
                part.parents.assign(count(), NO_PART);
                part.children.resize(count());
                for (u32 entry = 0; entry < count(); ++entry) {
                    part.names[entry] = name(entry);
                    if (part.has(entry)) {
                        part.byPath.emplace(part.names[entry], entry);
                    }
                }
                std::vector<u32> loose = {};
                for (u32 entry = 0; entry < count(); ++entry) {
                    if (!part.has(entry)) {
                        continue;
                    }
                    const u32 above = parents[entry];
                    if (above != NO_PART && part.has(above) && entry != onto) {
                        part.parents[entry] = above;
                    } else if (onto != NO_PART && entry != onto) {
                        part.parents[entry] = onto;
                        loose.push_back(entry);
                    } else {
                        part.roots.push_back(entry);
                    }
                    for (const u32 child : children[entry]) {
                        if (part.has(child) && child != onto) {
                            part.children[entry].push_back(child);
                        }
                    }
                }
                if (onto != NO_PART) {
                    part.children[onto].insert(part.children[onto].end(), loose.begin(), loose.end());
                }
                return part;
            }

            [[nodiscard]] u32 resolve(const prefab_path &name) const {
                const auto found = byPath.find(name);
                return found == byPath.end() ? NO_PART : found->second;
            }

            [[nodiscard]] bool shows(const prefab_path &name) const {
                return byPath.contains(name);
            }

            /// <summary>
            /// True when 'part' is 'above' or hangs somewhere below it.
            /// </summary>
            [[nodiscard]] bool is_below(u32 part, u32 above) const noexcept {
                for (u32 at = part; at != NO_PART; at = parents[at]) {
                    if (at == above) {
                        return true;
                    }
                }
                return false;
            }

            /// <summary>
            /// The root of the copy a part belongs to, or NO_PART for a part of the file itself.
            /// </summary>
            [[nodiscard]] u32 copy_of(u32 entry) const {
                const prefab_path &name = path(entry);
                return name.size() < 2 ? NO_PART : resolve(path_start(name, name.size() - 1));
            }

            /// <summary>
            /// What a file calls the part 'above' as a parent: its path, and nothing for the top of a scene. In a
            /// prefab only the root is without a parent, so a part on the root names it like any other parent.
            /// </summary>
            [[nodiscard]] prefab_path parent_name(u32 above) const {
                return above == NO_PART ? prefab_path{} : path(above);
            }

            /// <summary>
            /// The parent of a part as its file names it. That is the place it waits for while it hangs at the
            /// nearest one: when the place is not there and the part still hangs inside the copy whose file gave
            /// it, or when the place is there but outside the part's own copy, and the part is at home meanwhile.
            /// </summary>
            [[nodiscard]] prefab_path where(u32 entry) const {
                const auto home = homes.find(entry);
                if (home != homes.end()) {
                    return home->second;
                }
                const u32 above = parents[entry];
                const auto want = wants.find(entry);
                if (want != wants.end()) {
                    const waiting_part &waits = want->second;
                    const u32 to = resolve(waits.place);
                    if (to == NO_PART) {
                        const prefab_path frame = path_start(waits.place, waits.frame);
                        const bool inFrame = waits.frame == 0 || (above != NO_PART && path(above).starts_with(frame));
                        if (inFrame) {
                            return waits.place;
                        }
                    } else if (to != above) {
                        const u32 copy = copy_of(entry);
                        if (copy != NO_PART && above == copy && !is_below(to, copy)) {
                            return waits.place;
                        }
                    }
                }
                return parent_name(above);
            }

            [[nodiscard]] bool waiting(u32 entry) const {
                return where(entry) != parent_name(parents[entry]);
            }

            /// <summary>
            /// The children of the part with a path, or the roots for the empty one.
            /// </summary>
            [[nodiscard]] std::span<const u32> below(const prefab_path &name) const {
                if (name.empty()) {
                    return roots;
                }
                const u32 entry = resolve(name);
                return entry == NO_PART ? std::span<const u32>{} : std::span<const u32>(children[entry]);
            }

            [[nodiscard]] value components(u32 entry) const {
                const u32 row = source_row(entry);
                return row < entryComponents->size() ? (*entryComponents)[row] : value{};
            }
    };

    /*=======================================================================*/
    // 3. The numbers of entity fields

    /// <summary>
    /// The number a path gets when its hash is free: stable on every machine, as files are compared and merged.
    /// </summary>
    [[nodiscard]] u32 hashed_number(const prefab_path &name) {
        u64 hash = core::hash::FNV1A64_OFFSET_BASIS;
        for (const core::uuid &id : name.ids) {
            for (const u64 half : {id.high(), id.low()}) {
                for (u32 shift = 64; shift > 0; shift -= 8) {
                    hash = core::hash::fnv1a64_step(hash, static_cast<u8>(half >> (shift - 8)));
                }
            }
        }
        return FIRST_REFERENCE_NUMBER + static_cast<u32>(hash % (REFERENCE_NUMBER_END - FIRST_REFERENCE_NUMBER));
    }

    /// <summary>
    /// The "references" of a file while it is written. A row is never moved, used again or deleted; a path that
    /// the written text names and no row has gets a new one.
    /// </summary>
    class numbers {
        private:
            std::map<u32, prefab_path> mRows = {};
            std::map<prefab_path, u32> mLowest = {};
            std::vector<prefab_path> mProvisional = {};
            std::map<prefab_path, u32> mProvisionalOf = {};
            std::set<u32> mReserved = {};

            // Old changes can outlive both the part and the component type. Reserve even unrecognised
            // numeric fields, including packed list links, without interpreting or rewriting the old text.
            void reserve_saved(value item) {
                if (item.is_integer()) {
                    const u64 raw = item.as_u64();
                    const auto link = ecs::entity::from_u64(raw);
                    if ((raw <= NO_ENTRY || link.is_archive_local()) && link.index >= FIRST_PROVISIONAL) {
                        mReserved.insert(link.index);
                    }
                } else if (item.is_object()) {
                    for (const auto member : item.members()) {
                        reserve_saved(member.item);
                    }
                } else if (item.is_array()) {
                    for (const auto element : item) {
                        reserve_saved(element);
                    }
                }
            }

        public:
            numbers() = default;

            explicit numbers(const prefab_file &old) {
                for (const auto &entity : old.entities) {
                    reserve_saved(entity.components.root());
                }
                for (const auto &change : old.changes) {
                    reserve_saved(change.components.root());
                }
                for (const file_reference &row : old.references) {
                    mRows.emplace(row.number, row.part);
                }
                for (const auto &[number, part] : mRows) {
                    mLowest.emplace(part, number);
                }
            }

            /// <summary>
            /// The number that stands for a path while texts are compared.
            /// </summary>
            [[nodiscard]] u32 provisional(const prefab_path &name) {
                // Leave a hole for every number an unknown reference could already be using.
                while (mReserved.contains(FIRST_PROVISIONAL + static_cast<u32>(mProvisional.size()))) {
                    mProvisional.emplace_back();
                }
                const auto [found, added] =
                  mProvisionalOf.emplace(name, FIRST_PROVISIONAL + static_cast<u32>(mProvisional.size()));
                if (added) {
                    mProvisional.push_back(name);
                }
                return found->second;
            }

            /// <summary>
            /// The path a number of either kind stands for, or nullptr.
            /// </summary>
            [[nodiscard]] const prefab_path *path_of(u32 number) const {
                if (number >= FIRST_PROVISIONAL) {
                    const u32 index = number - FIRST_PROVISIONAL;
                    return index < mProvisional.size() && !mProvisional[index].empty() ? &mProvisional[index] : nullptr;
                }
                const auto row = mRows.find(number);
                return row == mRows.end() ? nullptr : &row->second;
            }

            /// <summary>
            /// Every number with what it names, sorted, for diff_part. A part that 'shown' does not show counts
            /// as empty there, and its text stays.
            /// </summary>
            [[nodiscard]] std::vector<numbered_reference> table(const view &shown) const {
                std::vector<numbered_reference> all = {};
                all.reserve(mRows.size() + mProvisional.size());
                const auto add = [&](u32 number, const prefab_path &part) {
                    numbered_reference row = {};
                    row.number = number;
                    row.target.kind = prefab_reference_kind::PART;
                    row.target.part = part;
                    row.present = shown.names_part(part);
                    all.push_back(std::move(row));
                };
                for (const auto &[number, part] : mRows) {
                    add(number, part);
                }
                for (u32 index = 0; index < mProvisional.size(); ++index) {
                    if (!mProvisional[index].empty()) {
                        add(FIRST_PROVISIONAL + index, mProvisional[index]);
                    }
                }
                return all;
            }

            /// <summary>
            /// The number the written text holds for 'number': itself, or for a provisional one the lowest row of
            /// its path, which is made when there is none.
            /// </summary>
            [[nodiscard]] u32 written(u32 number) {
                if (number < FIRST_PROVISIONAL) {
                    return number;
                }
                const prefab_path *target = path_of(number);
                if (target == nullptr) {
                    return number;
                }
                const prefab_path &part = *target;
                const auto known = mLowest.find(part);
                if (known != mLowest.end()) {
                    return known->second;
                }
                u32 free = hashed_number(part);
                while (mRows.contains(free)) {
                    free = free + 1 == REFERENCE_NUMBER_END ? FIRST_REFERENCE_NUMBER : free + 1;
                }
                mRows.emplace(free, part);
                mLowest.emplace(part, free);
                return free;
            }

            [[nodiscard]] std::vector<file_reference> rows() const {
                std::vector<file_reference> all = {};
                all.reserve(mRows.size());
                for (const auto &[number, part] : mRows) {
                    all.push_back({number, part});
                }
                return all;
            }
    };

    /// <summary>
    /// The components of an entry as a file writes them for a part: without the ones the file says in fields of
    /// its own, and with every entity field as the provisional number of the part it names.
    /// </summary>
    [[nodiscard]] document part_text(
      const view &from,
      u32 entry,
      const own_fields &fields,
      bool isInstance,
      numbers &table,
      const ecs::component_registry &registry
    ) {
        document components = document::from_value(from.components(entry));
        components.erase(fields.parent);
        components.erase(fields.guid);
        components.erase(fields.prefabInstance);
        components.erase(fields.prefabLink);
        if (isInstance) {
            components.erase(fields.name);
            components.erase(fields.transform);
        }
        const detail::number_map byPath = [&](u32 target, std::string_view) -> std::optional<u32> {
            const usize bound = from.sceneTargets.empty() ? from.count() : from.sceneTargets.size();
            if (target >= bound || from.target(target).empty()) {
                return std::nullopt;
            }
            return table.provisional(from.target(target));
        };
        return detail::map_part_numbers(components.root(), registry, byPath);
    }

    /*=======================================================================*/
    // 4. The order of siblings

    using order_key = std::pair<u32, core::uuid>;

    /// <summary>
    /// The places of a longest strictly rising run in 'keys'.
    /// </summary>
    template <typename Key>
    [[nodiscard]] std::vector<usize> rising_run(const std::vector<Key> &keys) {
        std::vector<usize> ends = {};                      // ends[n]: where the best run of n + 1 keys ends
        std::vector<usize> before(keys.size(), 0);
        for (usize index = 0; index < keys.size(); ++index) {
            const auto slot = std::lower_bound(ends.begin(), ends.end(), index, [&](usize end, usize at) {
                return keys[end] < keys[at];
            });
            before[index] = slot == ends.begin() ? keys.size() : *(slot - 1);
            if (slot == ends.end()) {
                ends.push_back(index);
            } else {
                *slot = index;
            }
        }
        std::vector<usize> run(ends.size(), 0);
        usize at = ends.empty() ? keys.size() : ends.back();
        for (usize left = run.size(); left > 0; --left) {
            run[left - 1] = at;
            at = before[at];
        }
        return run;
    }

    /// <summary>
    /// The order a join gives siblings: the natural ones as the inner prefab has them, each followed by the placed
    /// ones that name it, sorted by order and id. Placed ones without an anchor stand at the start, those whose
    /// anchor is not among the natural ones at the end.
    /// </summary>
    [[nodiscard]] std::vector<prefab_path> arrange(
      const std::vector<prefab_path> &natural,
      const std::map<prefab_path, placed_after> &placed
    ) {
        using group = std::vector<std::pair<order_key, prefab_path>>;
        const std::set<prefab_path> has(natural.begin(), natural.end());
        group start = {};
        group gone = {};
        std::map<prefab_path, group> behind = {};
        for (const auto &[name, place] : placed) {
            const order_key key(place.order, name.ids.back());
            if (place.after.empty()) {
                start.emplace_back(key, name);
            } else if (has.contains(place.after)) {
                behind[place.after].emplace_back(key, name);
            } else {
                gone.emplace_back(key, name);
            }
        }
        std::vector<prefab_path> out = {};
        const auto add = [&](group &members) {
            std::sort(members.begin(), members.end());
            for (const auto &[key, name] : members) {
                out.push_back(name);
            }
        };
        add(start);
        for (const prefab_path &name : natural) {
            out.push_back(name);
            const auto members = behind.find(name);
            if (members != behind.end()) {
                add(members->second);
            }
        }
        add(gone);
        return out;
    }

    /// <summary>
    /// Gives the siblings that follow one anchor their numbers, in the order they are shown. A number the old
    /// text has stays where it still sorts the part into its place; a new part takes a number between its
    /// neighbours, and all of them are numbered again only when no gap is left.
    /// </summary>
    void number_group(
      const prefab_path &after,
      std::span<const prefab_path> members,
      const text_map &old,
      text_map &said
    ) {
        std::vector<usize> candidates = {};
        std::vector<order_key> keys = {};
        for (usize index = 0; index < members.size(); ++index) {
            const auto before = old.find(members[index]);
            if (before != old.end() && before->second.order.has_value() && before->second.order->after == after) {
                candidates.push_back(index);
                keys.emplace_back(before->second.order->order, members[index].ids.back());
            }
        }
        std::vector<std::optional<u32>> order(members.size());
        for (const usize place : rising_run(keys)) {
            order[candidates[place]] = keys[place].first;
        }
        bool fits = true;
        i64 low = -1;
        for (usize index = 0; index < members.size() && fits;) {
            if (order[index].has_value()) {
                low = *order[index];
                ++index;
                continue;
            }
            usize end = index;
            while (end < members.size() && !order[end].has_value()) {
                ++end;
            }
            const i64 gaps = static_cast<i64>(end - index);
            if (end == members.size()) {
                const i64 from = std::max<i64>(low, 0);
                fits = from + gaps * ORDER_STEP <= std::numeric_limits<u32>::max();
                for (i64 step = 1; fits && step <= gaps; ++step) {
                    order[index + static_cast<usize>(step) - 1] = static_cast<u32>(from + step * ORDER_STEP);
                }
            } else {
                const i64 high = *order[end];
                const i64 step = (high - low) / (gaps + 1);
                fits = step >= 1;
                for (i64 nth = 1; fits && nth <= gaps; ++nth) {
                    order[index + static_cast<usize>(nth) - 1] = static_cast<u32>(low + step * nth);
                }
            }
            index = end;
        }
        if (!fits) {
            const bool wide = members.size() <= std::numeric_limits<u32>::max() / ORDER_STEP;
            for (usize index = 0; index < members.size(); ++index) {
                order[index] = static_cast<u32>(index + 1) * (wide ? ORDER_STEP : u32{1});
            }
        }
        for (usize index = 0; index < members.size(); ++index) {
            said[members[index]].order = placed_after{after, *order[index]};
        }
    }

    /*=======================================================================*/
    // 5. The shown tree against the join of its bare file

    /// <summary>
    /// A shown tree compared with what its bare file joins to: everything a writer or a plan asks about it.
    /// </summary>
    struct comparison {
        scene_component_ids ids = {};
        view shown = {};
        prefab_file names = {};                            // own parts, instances and kinds: what the tree is made of
        std::unique_ptr<join_result> baseJoin = nullptr;   // on the heap: 'base' points into it
        view base = {};                                    // 'names' joined
        prefab_file oldLed = {};                           // the old text with today's names
        text_map old = {};                                 // what of it counts as old text
        text_map said = {};                                // what the new text says, unit by unit
        numbers table = {};
        std::vector<u32> direct = {};                      // the entries the file itself holds, own parts and instances
        const view *innerBase = nullptr;                   // what the parts below 'innerPrefix' are compared with
        prefab_path innerPrefix = {};                      // for their guids, when that is not 'base'
    };

    [[nodiscard]] bool is_instance(const view &shown, u32 entry) {
        return shown.instance[entry];
    }

    /// <summary>
    /// The file a tree is made of, without what it says about the parts of the prefabs inside.
    /// </summary>
    [[nodiscard]] core::result<prefab_file> bare_file(
      const detail::shown_file &shown,
      const view &tree,
      const scene_component_ids &ids,
      const own_fields &fields,
      std::vector<u32> &direct
    ) {
        prefab_file bare = {};
        bare.kind = shown.kind;
        bare.name = std::string(shown.name);
        bare.oldIds.assign(shown.rows.begin(), shown.rows.end());
        std::sort(bare.oldIds.begin(), bare.oldIds.end(), [](const old_name &left, const old_name &right) {
            return left.was < right.was;
        });
        const bool prefab = shown.kind == prefab_file_kind::PREFAB;
        const u32 root = tree.root;
        const bool rooted = root < tree.count() && tree.path(root).size() == 1 && tree.parents[root] == NO_PART &&
          !is_instance(tree, root);
        if (prefab && !rooted) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': a prefab's tree starts at its root, an own part without a parent",
              shown.name
            );
        }
        for (u32 entry = 0; entry < tree.count(); ++entry) {
            if (tree.path(entry).size() == 1) {
                direct.push_back(entry);
            }
        }
        // Sorted by id, a prefab's root first: the order a file has.
        std::sort(direct.begin(), direct.end(), [&](u32 left, u32 right) {
            if (prefab && (left == root || right == root)) {
                return left == root && right != root;
            }
            return tree.path(left) < tree.path(right);
        });
        for (const u32 entry : direct) {
            part_place place = {};
            place.parent = tree.where(entry);
            if (is_instance(tree, entry)) {
                file_instance instance = {};
                instance.guid = tree.path(entry).ids[0];
                instance.prefab = tree.markers[entry];
                const auto given = detail::read_component<name>(*tree.tree->archive, tree.source_row(entry), ids.name);
                if (given.has_value()) {
                    instance.name = given->value.to_string();
                }
                const value transform = tree.components(entry)[fields.transform];
                if (transform.is_object()) {
                    instance.transform = document::from_value(transform);
                }
                instance.place = std::move(place);
                bare.instances.push_back(std::move(instance));
            } else {
                file_entity entity = {};
                entity.guid = tree.path(entry).ids[0];
                entity.place = std::move(place);
                bare.entities.push_back(std::move(entity));
            }
        }
        return bare;
    }

    /// <summary>
    /// Joins the bare file, and again for each level at which the tree shows a part as an instance of another
    /// prefab than its file's prefabs make it, with a "prefab" entry for each such part.
    /// </summary>
    [[nodiscard]] core::result<void> join_base(
      comparison &work,
      const detail::shown_file &shown,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        std::map<prefab_path, assets::asset_id> kinds = {};
        for (u32 round = 0; round < KIND_ROUNDS; ++round) {
            work.names.changes.clear();
            for (const auto &[part, prefab] : kinds) {
                file_change change = {};
                change.part = part;
                change.prefab = prefab;
                work.names.changes.push_back(std::move(change));
            }
            CONJURE_TRY_ASSIGN(join_result again, detail::join_names(work.names, inner, registry));
            work.baseJoin = std::make_unique<join_result>(std::move(again));
            CONJURE_TRY_ASSIGN(work.base, view::make(work.baseJoin->tree, work.ids, shown.name));
            usize shortest = std::numeric_limits<usize>::max();
            std::vector<u32> differ = {};
            for (u32 entry = 0; entry < work.shown.count(); ++entry) {
                const prefab_path &name = work.shown.path(entry);
                if (name.size() < 2 || name.size() > shortest || kinds.contains(name)) {
                    continue;
                }
                const u32 made = work.base.resolve(name);
                if (made == NO_PART || work.base.markers[made] == work.shown.markers[entry]) {
                    continue;
                }
                if (name.size() < shortest) {
                    shortest = name.size();
                    differ.clear();
                }
                differ.push_back(entry);
            }
            if (differ.empty()) {
                for (const auto &[part, prefab] : kinds) {
                    work.said[part].kind = prefab;
                }
                return core::result<void>::success();
            }
            for (const u32 entry : differ) {
                kinds.emplace(work.shown.path(entry), work.shown.markers[entry]);
            }
        }
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}': the kinds of the parts its tree shows do not settle",
          shown.name
        );
    }

    /// <summary>
    /// What of the old text counts: what it says about the parts of an instance that was an instance of the same
    /// prefab, and the places of the parts the file itself still holds.
    /// </summary>
    void keep_old(comparison &work) {
        std::map<core::uuid, assets::asset_id> before = {};
        for (const file_instance &instance : work.oldLed.instances) {
            before.emplace(instance.guid, instance.prefab);
        }
        std::map<core::uuid, u32> now = {};
        for (const u32 entry : work.direct) {
            now.emplace(work.shown.path(entry).ids[0], entry);
        }
        for (const file_change &change : work.oldLed.changes) {
            if (change.part.empty()) {
                continue;
            }
            const auto held = now.find(change.part.ids[0]);
            const auto was = before.find(change.part.ids[0]);
            if (held == now.end() || !is_instance(work.shown, held->second)) {
                continue;
            }
            // A copy that stands for a missing prefab came with what the text says about its parts when it was
            // taken out of the copy it was in: nothing shows those parts, so only the text can go on saying it.
            const u32 row = work.shown.source_row(held->second);
            const bool cameAlong = was == before.end() && work.shown.tree != nullptr &&
              row < work.shown.tree->table.size() && work.shown.tree->table[row].placeholder;
            if (!cameAlong && (was == before.end() || work.shown.markers[held->second] != was->second)) {
                continue;
            }
            work.old[change.part] = unit_of(change);
        }
        const auto keep_place = [&](const core::uuid &id, const part_place &place) {
            if (now.contains(id)) {
                prefab_path name = {};
                name.ids.push_back(id);
                work.old[name].order = placed_after{place.after, place.order};
            }
        };
        for (const file_entity &entity : work.oldLed.entities) {
            keep_place(entity.guid, entity.place);
        }
        for (const file_instance &instance : work.oldLed.instances) {
            keep_place(instance.guid, instance.place);
        }
    }

    /// <summary>
    /// The order of the children of one parent ('above' is empty for the roots of a scene).
    /// </summary>
    void order_children(comparison &work, const prefab_path &above, std::span<const u32> siblings) {
        const view &shown = work.shown;
        std::vector<prefab_path> seen = {};
        for (const u32 child : siblings) {
            const prefab_path &name = shown.path(child);
            if (!shown.waiting(child)) {
                seen.push_back(name);
                continue;
            }
            // A part that waits has no place among the children it is seen with: its entry keeps what it said.
            const auto before = work.old.find(name);
            const bool hadOrder = before != work.old.end() && before->second.order.has_value();
            const auto now = work.said.find(name);
            const bool moved = now != work.said.end() && now->second.parent.has_value();
            if (name.size() == 1 || moved || hadOrder) {
                work.said[name].order = hadOrder ? *before->second.order : placed_after{};
            }
        }
        const std::set<prefab_path> here(seen.begin(), seen.end());
        std::vector<prefab_path> natural = {};
        for (const u32 child : work.base.below(above)) {
            const prefab_path &name = work.base.path(child);
            const auto now = work.said.find(name);
            const bool moved = now != work.said.end() && now->second.parent.has_value();
            if (!work.base.waiting(child) && here.contains(name) && name.size() > 1 && !moved) {
                natural.push_back(name);
            }
        }
        std::map<prefab_path, placed_after> placed = {};
        for (const prefab_path &name : seen) {
            const auto before = work.old.find(name);
            if (before != work.old.end() && before->second.order.has_value()) {
                placed.emplace(name, *before->second.order);
            }
        }
        // Old text first: the old entries stay when they still give the order that is shown.
        std::vector<prefab_path> unplaced = {};
        for (const prefab_path &name : natural) {
            if (!placed.contains(name)) {
                unplaced.push_back(name);
            }
        }
        if (unplaced.size() + placed.size() == seen.size() && arrange(unplaced, placed) == seen) {
            for (const auto &[name, place] : placed) {
                work.said[name].order = place;
            }
            return;
        }
        // The longest run of natural children that is still in order keeps its place, and everything else
        // follows the last of them before it, or stands at the start.
        std::map<prefab_path, usize> rank = {};
        for (usize index = 0; index < natural.size(); ++index) {
            rank.emplace(natural[index], index);
        }
        std::vector<usize> ranked = {};
        std::vector<usize> ranks = {};
        for (usize index = 0; index < seen.size(); ++index) {
            const auto found = rank.find(seen[index]);
            if (found != rank.end()) {
                ranked.push_back(index);
                ranks.push_back(found->second);
            }
        }
        std::vector<bool> stays(seen.size(), false);
        for (const usize place : rising_run(ranks)) {
            stays[ranked[place]] = true;
        }
        prefab_path anchor = {};
        std::vector<prefab_path> members = {};
        for (usize index = 0; index <= seen.size(); ++index) {
            if (index < seen.size() && !stays[index]) {
                members.push_back(seen[index]);
                continue;
            }
            if (!members.empty()) {
                number_group(anchor, members, work.old, work.said);
                members.clear();
            }
            if (index < seen.size()) {
                anchor = seen[index];
            }
        }
    }

    /// <summary>
    /// The comparison of a shown tree with the join of its bare file: every unit the new text says.
    /// </summary>
    [[nodiscard]] core::result<comparison> compare_joined(
      comparison work,
      const detail::shown_file &shown,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      bool strict
    ) {
        const own_fields fields(registry, work.ids);
        const view &now = work.shown;
        const view &base = work.base;

        if (shown.old != nullptr) {
            CONJURE_TRY_ASSIGN(work.oldLed, detail::lead_file(*shown.old, work.names, inner, registry));
            keep_old(work);
        }
        work.table = numbers(work.oldLed);

        // A kind the old text gave and that still holds stays said.
        for (u32 entry = 0; entry < now.count(); ++entry) {
            const prefab_path &name = now.path(entry);
            const auto before = work.old.find(name);
            if (name.size() < 2 || before == work.old.end() || !before->second.kind.has_value()) {
                continue;
            }
            const auto said = work.said.find(name);
            const bool again = said != work.said.end() && said->second.kind.has_value();
            if (!again && base.shows(name) && *before->second.kind == now.markers[entry]) {
                work.said[name].kind = before->second.kind;
            }
        }

        // A part the prefabs give and the tree does not show was removed here, unless it went with one that was.
        const std::set<prefab_path> wentAlong(shown.wentWithRemoved.begin(), shown.wentWithRemoved.end());
        std::set<prefab_path> removed = {};
        for (u32 entry = 0; entry < base.count(); ++entry) {
            const prefab_path &name = base.path(entry);
            if (!now.shows(name) && !wentAlong.contains(name)) {
                work.said[name].removed = true;
                removed.insert(name);
            }
        }
        // What the old text says about a part that is not there stays: the part may come back.
        for (const auto &[name, before] : work.old) {
            if (!now.shows(name) && !removed.contains(name)) {
                work.said[name] = before;
            }
        }

        // Values. The three texts of a part are compared in one number space.
        struct pending {
            u32 entry = NO_PART;
            document now = {};
            document inner = {};
        };
        std::vector<pending> parts = {};
        parts.reserve(now.count());
        for (u32 entry = 0; entry < now.count(); ++entry) {
            const prefab_path &name = now.path(entry);
            if (name.empty()) {
                continue;
            }
            const u32 made = base.resolve(name);
            if (made == NO_PART && !strict) {
                continue;
            }
            if (made == NO_PART) {
                return core::make_error(
                  scene_error::BAD_FORMAT,
                  "'{}': the tree shows the part {}, which the prefabs it holds do not have",
                  shown.name,
                  path_text(name)
                );
            }
            const bool direct = name.size() == 1;
            const bool instance = direct && is_instance(now, entry);
            pending part = {};
            part.entry = entry;
            part.now = part_text(now, entry, fields, instance, work.table, registry);
            if (!direct || instance) {
                part.inner = part_text(base, made, fields, instance, work.table, registry);
            } else {
                part.inner = document::object();
            }
            parts.push_back(std::move(part));
        }
        std::map<core::uuid, const file_entity *> ownBefore = {};
        for (const file_entity &entity : work.oldLed.entities) {
            ownBefore.emplace(entity.guid, &entity);
        }
        // Keep equal parts' switches in the order the scene gave them. A part leaving a copy uses
        // the last change under its new name, even when that change no longer counts for comparison.
        std::multimap<prefab_path, const kept_switch *> switches = {};
        std::map<prefab_path, const file_change *> switched = {};
        for (const kept_switch &waits : shown.switches) {
            switches.emplace(waits.part, &waits);
        }
        if (!switches.empty()) {
            for (const file_change &change : work.oldLed.changes) {
                switched.insert_or_assign(change.part, &change);
            }
        }
        std::set<assets::asset_id> barePrefabs = {};
        for (const joined_version &version : shown.versions) {
            if (version.bare) {
                barePrefabs.insert(version.prefab);
            }
        }
        const std::vector<numbered_reference> rows = work.table.table(now);
        for (const pending &part : parts) {
            const prefab_path &name = now.path(part.entry);
            document before = document::object();
            const bool own = name.size() == 1 && !is_instance(now, part.entry);
            if (own) {
                // An own part is written whole, and each component is old text or new like an added one.
                const auto was = ownBefore.find(name.ids[0]);
                if (was != ownBefore.end()) {
                    for (const auto [component, text] : was->second->components.root().members()) {
                        document added = document::object();
                        added.set("add", text);
                        before.set(component, added);
                    }
                }
            } else {
                const auto was = work.old.find(name);
                if (was != work.old.end()) {
                    before = was->second.components;
                    if (name.size() == 1) {
                        before.erase(fields.name);
                        before.erase(fields.transform);
                    }
                }
            }
            // A copy whose prefab is missing shows nothing of what the old text says about it, and nobody can have
            // changed that: the old text stays, below what the tree says about the copy now.
            const u32 row = now.source_row(part.entry);
            const bool hidden = !own && row < now.tree->table.size() && now.tree->table[row].placeholder;
            const document nothing = document::object();
            CONJURE_TRY_ASSIGN(
              document entry,
              diff_part(part.now.root(), part.inner.root(), (hidden ? nothing : before).root(), rows, registry)
            );
            if (hidden) {
                document kept = std::move(before);
                for (const auto [component, edit] : entry.root().members()) {
                    kept.set(component, edit);
                }
                entry = std::move(kept);
            } else {
                // A switch that could not apply when the tree was made is not what the part shows, so the part
                // showing its component on says nothing against it: the key stays until the tree is made again.
                const auto [first, last] = switches.equal_range(name);
                for (auto at = first; at != last; ++at) {
                    const kept_switch &waits = *at->second;
                    if (!waits.key.ends_with(ecs::OFF_TAG_SUFFIX)) {
                        continue;
                    }
                    const std::string_view owner =
                      std::string_view(waits.key).substr(0, waits.key.size() - ecs::OFF_TAG_SUFFIX.size());
                    value said = before.root()[waits.key];
                    if (!said.is_valid()) {
                        const auto change = switched.find(name);
                        if (change != switched.end()) {
                            said = change->second->components.root()[waits.key];
                        }
                    }
                    const value holds = part.now.root();
                    if (said.is_valid() && said.contains("add") && !entry.root().contains(waits.key)
                        && holds.contains(owner) && !holds.contains(waits.key)) {
                        entry.set(waits.key, said);
                    }
                }
            }
            // The prefab's tree holds no value of these at the moment, so what the part holds of them cannot be
            // told from what its prefab gives it: the old text keeps its word, and nothing new is said.
            const auto bare = [&] {
                prefab_path top = {};
                top.ids.push_back(name.ids[0]);
                const u32 root = now.resolve(top);
                return root != NO_PART && barePrefabs.contains(now.markers[root]);
            };
            if (!own && !shown.released.empty() && bare()) {
                for (const std::string &component : shown.released) {
                    for (const std::string &key : {component, component + std::string(ecs::OFF_TAG_SUFFIX)}) {
                        entry.erase(key);
                        if (const value said = before.root()[key]; said.is_valid()) {
                            entry.set(key, said);
                        }
                    }
                }
            }
            if (entry.root().size() != 0) {
                work.said[name].components = std::move(entry);
            }
        }

        // Moves. A part of the file itself says its parent in its own entry.
        for (u32 entry = 0; entry < now.count(); ++entry) {
            const prefab_path &name = now.path(entry);
            if (name.size() < 2) {
                continue;
            }
            const u32 made = base.resolve(name);
            if (made == NO_PART) {
                continue;
            }
            const prefab_path here = now.where(entry);
            const prefab_path home = base.where(made);
            const auto before = work.old.find(name);
            if (here != home) {
                work.said[name].parent = here;
            } else if (before != work.old.end() && before->second.parent.has_value()) {
                // Its place is missing, or the entry says where it is anyway: the old entry stays. Never one
                // onto a part this text removes: joined again, the part would go with it. The top of the file
                // (an empty place) is never missing.
                const prefab_path &place = *before->second.parent;
                const u32 to = now.resolve(place);
                const bool missing = to == NO_PART && !place.empty();
                bool onRemoved = false;
                for (usize length = 1; length <= place.size() && !onRemoved; ++length) {
                    const auto above = work.said.find(path_start(place, length));
                    onRemoved = above != work.said.end() && above->second.removed;
                }
                if ((missing || here == place || (to != NO_PART && now.is_below(to, entry))) && !onRemoved) {
                    work.said[name].parent = place;
                }
            }
        }

        // The order below each part, and among the roots of a scene.
        if (shown.kind == prefab_file_kind::SCENE) {
            order_children(work, {}, now.roots);
        }
        for (u32 entry = 0; entry < now.count(); ++entry) {
            if (now.has(entry) && !now.children[entry].empty()) {
                order_children(work, now.path(entry), now.children[entry]);
            }
        }
        return work;
    }

    [[nodiscard]] core::result<comparison> compare_view(
      view tree,
      const detail::shown_file &shown,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      bool strict
    ) {
        comparison work = {};
        work.ids = scene_component_ids::resolve(registry);
        const own_fields fields(registry, work.ids);
        work.shown = std::move(tree);
        CONJURE_TRY_ASSIGN(work.names, bare_file(shown, work.shown, work.ids, fields, work.direct));
        CONJURE_TRY(join_base(work, shown, inner, registry));
        return compare_joined(std::move(work), shown, inner, registry, strict);
    }

    // Apply compares exactly the same scene twice. Reuse the bare join and its per-entry JSON index.
    // Only the kinds came from join_base. Keep the two sets of changes and reference numbers separate.
    [[nodiscard]] comparison take_join(comparison &pure) {
        comparison next = {};
        next.ids = pure.ids;
        next.shown = std::move(pure.shown);
        next.direct = std::move(pure.direct);
        next.names = std::move(pure.names);
        next.baseJoin = std::move(pure.baseJoin);
        next.base = std::move(pure.base);
        for (const file_change &change : next.names.changes) {
            next.said[change.part].kind = change.prefab;
        }
        return next;
    }

    /// <summary>
    /// The same for a tree as it is handed in.
    /// </summary>
    [[nodiscard]] core::result<comparison> compare_tree(
      const detail::shown_file &shown,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        if (shown.tree == nullptr) {
            return core::make_error(scene_error::BAD_FORMAT, "'{}': there is no tree to write", shown.name);
        }
        const scene_component_ids ids = scene_component_ids::resolve(registry);
        CONJURE_TRY_ASSIGN(view tree, view::make(*shown.tree, ids, shown.name));
        return compare_view(std::move(tree), shown, inner, registry, true);
    }

    /// <summary>
    /// A unit as an entry of "changes". A place is always written whole: a part that only has a number among its
    /// siblings names the parent it has.
    /// </summary>
    [[nodiscard]] file_change change_of(const prefab_path &part, const unit &said, const view &shown) {
        file_change change = {};
        change.part = part;
        change.removed = said.removed;
        change.prefab = said.kind;
        change.components = said.components;
        if (said.parent.has_value() || said.order.has_value()) {
            part_place place = {};
            const u32 entry = shown.resolve(part);
            if (said.parent.has_value()) {
                place.parent = *said.parent;
            } else if (entry != NO_PART) {
                place.parent = shown.where(entry);
            }
            if (said.order.has_value()) {
                place.after = said.order->after;
                place.order = said.order->order;
            }
            change.place = std::move(place);
        }
        return change;
    }

    /// <summary>
    /// The text of a compared tree: the bare file with the components of its own parts, the places, the entries
    /// for the parts of the prefabs inside, and the rows the text needs.
    /// </summary>
    [[nodiscard]] core::result<prefab_file> write_file(
      comparison &work,
      const detail::shown_file &shown,
      const ecs::component_registry &registry
    ) {
        const view &now = work.shown;
        prefab_file file = work.names;
        file.changes.clear();
        file.version = NESTED_FORMAT_VERSION;
        if (shown.old != nullptr) {
            file.settings = shown.old->settings;
        }
        const detail::number_map written = [&](u32 number, std::string_view) -> std::optional<u32> {
            return work.table.written(number);
        };
        // Old text first for the transform of an instance: a join gives every instance a whole transform, and the
        // text the file had stays while it still says the one that is shown.
        const std::string transformName = registry.info(work.ids.localTransform).name.to_string();
        const document nothing = document::object();
        std::map<core::uuid, const file_instance *> instancesBefore = {};
        for (const file_instance &instance : work.oldLed.instances) {
            instancesBefore.emplace(instance.guid, &instance);
        }
        for (file_instance &instance : file.instances) {
            const auto was = instancesBefore.find(instance.guid);
            if (was == instancesBefore.end()) {
                continue;
            }
            if (instance.transform.root() == was->second->transform.root()) {
                instance.transform = was->second->transform;
                continue;
            }
            document shownNow = document::object();
            shownNow.set(transformName, instance.transform);
            document before = document::object();
            before.set(transformName, was->second->transform);
            const core::result<document> differs =
              diff_part(shownNow.root(), before.root(), nothing.root(), {}, registry);
            if (differs.has_value() && differs.value().root().size() == 0) {
                instance.transform = was->second->transform;
            }
        }
        usize ownAt = 0;
        usize instanceAt = 0;
        for (const u32 entry : work.direct) {
            const prefab_path &name = now.path(entry);
            const auto said = work.said.find(name);
            part_place *place = nullptr;
            if (is_instance(now, entry)) {
                place = &file.instances[instanceAt++].place;
            } else {
                file_entity &entity = file.entities[ownAt++];
                place = &entity.place;
                document components = document::object();
                if (said != work.said.end()) {
                    const value entries = said->second.components.root();
                    for (const auto [component, edit] : entries.members()) {
                        // The switch of a component the part does not hold says nothing, and a reader refuses it.
                        const bool isSwitch = component.ends_with(ecs::OFF_TAG_SUFFIX);
                        const std::string_view owner =
                          isSwitch ? component.substr(0, component.size() - ecs::OFF_TAG_SUFFIX.size()) : component;
                        if (edit.contains("add") && (!isSwitch || entries.contains(owner))) {
                            components.set(component, edit["add"]);
                        }
                    }
                }
                entity.components = detail::map_part_numbers(components.root(), registry, written);
            }
            if (said != work.said.end() && said->second.order.has_value()) {
                place->after = said->second.order->after;
                place->order = said->second.order->order;
            }
        }
        for (const auto &[name, said] : work.said) {
            if (name.empty() || said.says_nothing()) {
                continue;
            }
            unit entry = said;
            if (name.size() == 1) {
                // An own part says everything in its entry, and an instance its place: only values are left.
                const u32 part = now.resolve(name);
                if (part == NO_PART || !is_instance(now, part)) {
                    continue;
                }
                entry.removed = false;
                entry.parent.reset();
                entry.order.reset();
                entry.kind.reset();
                if (entry.says_nothing()) {
                    continue;
                }
            }
            file_change change = change_of(name, entry, now);
            change.components = detail::map_change_numbers(change.components.root(), registry, written);
            file.changes.push_back(std::move(change));
        }
        file.references = work.table.rows();

        // A scene lists the guid of each part that does not have the one its path derives. The join of the bare
        // file derived one for every part, along its first name.
        file.guids.clear();
        if (shown.kind == prefab_file_kind::SCENE) {
            // What the old text listed for a part that is not shown stays, unless an entity under another name has
            // that guid by now: a copy that was taken apart leaves its parts their guids.
            const std::set<core::uuid> shownGuids(now.guids.begin(), now.guids.end());
            std::map<prefab_path, core::uuid> listed = {};
            for (const listed_guid &row : work.oldLed.guids) {
                const u32 part = now.resolve(row.part);
                if (part == NO_PART ? !shownGuids.contains(row.guid) : now.guids[part] == row.guid) {
                    listed[row.part] = row.guid;
                }
            }
            for (u32 entry = 0; entry < now.count(); ++entry) {
                const prefab_path &name = now.path(entry);
                if (name.size() < 2 || listed.contains(name)) {
                    continue;
                }
                const bool inner = work.innerBase != nullptr && name.starts_with(work.innerPrefix);
                const view &from = inner ? *work.innerBase : work.base;
                const u32 made = from.resolve(name);
                if (made != NO_PART && from.guids[made] != now.guids[entry]) {
                    listed[name] = now.guids[entry];
                }
            }
            for (const auto &[name, guid] : listed) {
                file.guids.push_back({name, guid});
            }
        }
        return file;
    }

    /*=======================================================================*/
    // 6. Plans: what Apply and Create will write

    // How often a name is led from row to row before the rows count as a circle.
    constexpr u32 LEAD_ROUNDS = 64;

    // Stands for a target outside a prefab while a text is made twice; see change_for_prefab.
    constexpr u32 OUTSIDE_MARK = 1;

    /// <summary>
    /// The trees of prefabs, joined from their files, each once. One file can stand in for the one that is
    /// published. A prefab that is missing, fails or lies inside itself has no tree.
    /// </summary>
    class composer {
        private:
            const detail::file_lookup *mFiles = nullptr;
            const ecs::component_registry *mRegistry = nullptr;
            assets::asset_id mReplaced = {};
            const prefab_file *mReplacement = nullptr;
            std::map<assets::asset_id, std::shared_ptr<const joined_tree>> mTrees = {};
            std::set<assets::asset_id> mOpen = {};

            [[nodiscard]] static std::shared_ptr<const joined_tree> find_tree(
              void *user,
              const assets::asset_id &prefab
            ) {
                return static_cast<composer *>(user)->tree(prefab);
            }

        public:
            composer(const detail::file_lookup &files, const ecs::component_registry &registry) :
                mFiles(&files),
                mRegistry(&registry) {}

            composer(const composer &) = delete;
            composer &operator=(const composer &) = delete;

            /// <summary>
            /// From now on 'file' is the text of 'prefab'. Asked before the first tree is.
            /// </summary>
            void replace(const assets::asset_id &prefab, const prefab_file &file) {
                mReplaced = prefab;
                mReplacement = &file;
            }

            [[nodiscard]] const prefab_file *file(const assets::asset_id &prefab) const {
                if (mReplacement != nullptr && prefab == mReplaced) {
                    return mReplacement;
                }
                return mFiles->find != nullptr ? mFiles->find(mFiles->user, prefab) : nullptr;
            }

            [[nodiscard]] std::shared_ptr<const joined_tree> tree(const assets::asset_id &prefab) {
                const auto known = mTrees.find(prefab);
                if (known != mTrees.end()) {
                    return known->second;
                }
                const prefab_file *text = file(prefab);
                if (text == nullptr || !mOpen.insert(prefab).second) {
                    return nullptr;
                }
                core::result<join_result> joined = join(*text, lookup(), *mRegistry);
                mOpen.erase(prefab);
                std::shared_ptr<const joined_tree> made = nullptr;
                if (joined.has_value()) {
                    made = std::make_shared<const joined_tree>(std::move(joined.value().tree));
                } else {
                    CONJURE_LOG_WARN(
                      LOG_SCENE,
                      "The prefab '{}' can't be put together: {}",
                      text->name,
                      joined.get_error().message()
                    );
                }
                mTrees.emplace(prefab, made);
                return made;
            }

            [[nodiscard]] prefab_lookup lookup() {
                return {&composer::find_tree, this};
            }
    };

    /// <summary>
    /// True when the file of 'from' holds 'target' somewhere inside it, or is it.
    /// </summary>
    [[nodiscard]] bool reaches(
      const composer &files,
      const assets::asset_id &from,
      const assets::asset_id &target,
      std::set<assets::asset_id> &seen
    ) {
        if (from == target) {
            return true;
        }
        const prefab_file *file = files.file(from);
        if (file == nullptr || !seen.insert(from).second) {
            return false;
        }
        for (const file_instance &instance : file->instances) {
            if (reaches(files, instance.prefab, target, seen)) {
                return true;
            }
        }
        for (const file_change &change : file->changes) {
            if (change.prefab.has_value() && *change.prefab != assets::asset_id{} &&
                reaches(files, *change.prefab, target, seen)) {
                return true;
            }
        }
        return false;
    }

    using path_map = std::function<prefab_path(const prefab_path &)>;
    using row_map = std::map<prefab_path, prefab_path>;

    /// <summary>
    /// 'name' with the longest start that is an old name in 'rows' replaced by what its row gives.
    /// </summary>
    [[nodiscard]] prefab_path through_rows(const row_map &rows, const prefab_path &name) {
        for (usize count = name.size(); count > 0; --count) {
            const auto row = rows.find(path_start(name, count));
            if (row != rows.end()) {
                return joined(row->second, tail(name, count));
            }
        }
        return name;
    }

    [[nodiscard]] std::vector<old_name> rows_of(const row_map &rows) {
        std::vector<old_name> out = {};
        out.reserve(rows.size());
        for (const auto &[was, now] : rows) {
            out.push_back({was, now});
        }
        return out;
    }

    /// <summary>
    /// Lays 'over' on an entry for the same part: it wins unit by unit.
    /// </summary>
    void merge_change(file_change &into, const file_change &over) {
        into.removed = into.removed || over.removed;
        if (over.place.has_value()) {
            into.place = over.place;
        }
        if (over.prefab.has_value()) {
            into.prefab = over.prefab;
        }
        for (const auto [component, edit] : over.components.root().members()) {
            into.components.set(component, edit);
        }
    }

    void sort_changes(std::vector<file_change> &changes) {
        std::sort(changes.begin(), changes.end(), [](const file_change &left, const file_change &right) {
            return left.part < right.part;
        });
    }

    /// <summary>
    /// A text with every path replaced through 'to': the parts of its entries, the places, and what its numbers
    /// and its rows of "guids" name. Where an entry that got another name meets one that already has it, the
    /// second wins, unit by unit. "oldIds" stay as they are.
    /// </summary>
    [[nodiscard]] prefab_file renamed_file(const prefab_file &text, const path_map &to) {
        prefab_file out = text;
        const auto place = [&](part_place &at) {
            at.parent = to(at.parent);
            at.after = to(at.after);
        };
        for (file_entity &entity : out.entities) {
            place(entity.place);
        }
        for (file_instance &instance : out.instances) {
            place(instance.place);
        }
        std::map<prefab_path, file_change> changes = {};
        std::map<prefab_path, core::uuid> guids = {};
        for (const bool led : {true, false}) {
            for (const file_change &change : text.changes) {
                const prefab_path part = to(change.part);
                if ((part != change.part) != led) {
                    continue;
                }
                file_change renamed = change;
                renamed.part = part;
                if (renamed.place.has_value()) {
                    place(*renamed.place);
                }
                const auto [at, added] = changes.try_emplace(part, renamed);
                if (!added) {
                    merge_change(at->second, renamed);
                }
            }
            for (const listed_guid &row : text.guids) {
                const prefab_path part = to(row.part);
                if ((part != row.part) == led) {
                    guids[part] = row.guid;
                }
            }
        }
        out.changes.clear();
        for (auto &[part, change] : changes) {
            out.changes.push_back(std::move(change));
        }
        out.guids.clear();
        for (const auto &[part, guid] : guids) {
            out.guids.push_back({part, guid});
        }
        for (file_reference &row : out.references) {
            row.part = to(row.part);
        }
        return out;
    }

    /// <summary>
    /// What a number in a text of the scene becomes in a text for a prefab.
    /// </summary>
    struct number_target {
        enum class kind : u8 {
            NUMBER,     // the part goes into the prefab: its number there
            NOTHING,    // the part is not there
            OUTSIDE     // the part stays outside the prefab
        };
        kind is = kind::NOTHING;
        u32 number = 0;
    };

    using target_map = std::function<number_target(u32)>;

    /// <summary>
    /// What the scene says about the components of a part, as it goes into the part's prefab. A reference to
    /// something outside the prefab can't be written there: a field of a "set" that holds one is left out, so
    /// the prefab keeps what it has and the scene goes on saying its own, and anywhere else the field is empty.
    /// The text is made twice, with nothing and with a mark for such a target: a field of a "set" that differs
    /// between the two holds one.
    /// </summary>
    [[nodiscard]] document change_for_prefab(
      const value &change,
      const ecs::component_registry &registry,
      const target_map &to
    ) {
        const auto made_with = [&](std::optional<u32> outside) {
            const detail::number_map map = [&](u32 number, std::string_view) -> std::optional<u32> {
                const number_target target = to(number);
                if (target.is == number_target::kind::NUMBER) {
                    return target.number;
                }
                return target.is == number_target::kind::OUTSIDE ? outside : std::nullopt;
            };
            return detail::map_change_numbers(change, registry, map);
        };
        const document empty = made_with(std::nullopt);
        const document marked = made_with(OUTSIDE_MARK);
        document out = document::object();
        for (const auto [component, edit] : empty.root().members()) {
            const value other = marked.root()[component];
            if (!edit.is_object() || !edit["set"].is_object() || edit == other) {
                out.set(component, edit);
                continue;
            }
            document fields = document::object();
            for (const auto [field, held] : edit["set"].members()) {
                if (held == other["set"][field]) {
                    fields.set(field, held);
                }
            }
            if (fields.root().size() == 0 && edit.size() == 1) {
                continue;
            }
            document kept = document::from_value(edit);
            kept.set("set", fields);
            out.set(component, kept);
        }
        return out;
    }

    /// <summary>
    /// The parts a plan hands to a prefab, and what each part of the scene is called where.
    /// </summary>
    struct handover {
        const view *scene = nullptr;                       // as it is shown, before a part changes its name
        u32 copy = NO_PART;                                   // the root the plan is about
        prefab_path prefix = {};                           // its path
        std::vector<bool> taken = {};                      // per entry: it goes into the file
        std::vector<u32> got = {};                         // the topmost parts that change hands, sorted
        std::vector<u32> gotOf = {};                       // per entry: the one of 'got' it belongs to, or NO_PART
        std::map<u32, core::uuid> ids = {};                // the id each of 'got' has in the file

        /// <summary>
        /// The name below the copy of a part that changes hands.
        /// </summary>
        [[nodiscard]] prefab_path below_got(u32 entry) const {
            const u32 top = gotOf[entry];
            prefab_path name = {};
            name.ids.push_back(ids.at(top));
            return joined(name, tail(scene->path(entry), scene->path(top).size()));
        }

        /// <summary>
        /// The name below the copy; empty for the copy itself and for a part that is not the copy's.
        /// </summary>
        [[nodiscard]] prefab_path inner_name(u32 entry) const {
            if (gotOf[entry] != NO_PART) {
                return below_got(entry);
            }
            const prefab_path &name = scene->path(entry);
            return name.size() > prefix.size() && name.starts_with(prefix) ? tail(name, prefix.size()) : prefab_path{};
        }

        /// <summary>
        /// The name in the scene once the parts have changed hands.
        /// </summary>
        [[nodiscard]] prefab_path scene_name(u32 entry) const {
            return gotOf[entry] == NO_PART ? scene->path(entry) : joined(prefix, below_got(entry));
        }

        /// <summary>
        /// Marks every part that belongs to one of 'got': the parts of an instance go where it goes.
        /// </summary>
        void mark() {
            gotOf.assign(scene->count(), NO_PART);
            // One of 'got' may lie below another (a copy inside changes hands, and so does a part of it): each
            // part goes with the nearest, so the longer names are marked last.
            std::vector<u32> tops = got;
            std::stable_sort(tops.begin(), tops.end(), [this](u32 left, u32 right) {
                return scene->path(left).size() < scene->path(right).size();
            });
            for (const u32 top : tops) {
                const prefab_path &start = scene->path(top);
                for (auto at = scene->byPath.lower_bound(start);
                     at != scene->byPath.end() && at->first.starts_with(start); ++at) {
                    gotOf[at->second] = top;
                }
            }
        }

        /// <summary>
        /// 'got' with the longest names first: where one lies below another, a name is led by the nearest.
        /// </summary>
        [[nodiscard]] std::vector<u32> nearest_first() const {
            std::vector<u32> tops = got;
            std::stable_sort(tops.begin(), tops.end(), [this](u32 left, u32 right) {
                return scene->path(left).size() > scene->path(right).size();
            });
            return tops;
        }

        /// <summary>
        /// The old names of 'got' with their new ones.
        /// </summary>
        [[nodiscard]] row_map handed() const {
            row_map out = {};
            for (const u32 top : got) {
                out.emplace(scene->path(top), scene_name(top));
            }
            return out;
        }
    };

    /// <summary>
    /// Gives each of 'got' its id in the file: the one it had there before its prefab lost it, when that is
    /// free, else a new one.
    /// </summary>
    [[nodiscard]] core::result<void> name_got(
      handover &hand,
      const detail::plan_request &request,
      std::set<core::uuid> &used
    ) {
        std::multimap<u32, core::uuid> lostIds = {};
        for (const detail::lost_part &lost : request.lost) {
            if (lost.copy == hand.copy) {
                lostIds.emplace(lost.entry, lost.id);
            }
        }
        for (const u32 top : hand.got) {
            core::uuid id = {};
            const auto [first, last] = lostIds.equal_range(top);
            for (auto at = first; at != last; ++at) {
                if (!used.contains(at->second)) {
                    id = at->second;
                }
            }
            for (u32 round = 0; id == core::uuid{} || used.contains(id); ++round) {
                if (!request.newId || round == LEAD_ROUNDS) {
                    return core::make_error(
                      scene_error::BAD_FORMAT,
                      "'{}': there is no new id for a part that goes into a prefab",
                      request.scene.name
                    );
                }
                id = request.newId();
            }
            used.insert(id);
            hand.ids.emplace(top, id);
        }
        hand.mark();
        return core::result<void>::success();
    }

    /// <summary>
    /// The rows the scene holds once 'got' have their new names: a row that led to one of them leads to its new
    /// name, and a part that was a part of a copy leaves a row of its own. In the order the rows arose.
    /// </summary>
    [[nodiscard]] std::vector<old_name> rows_after(std::span<const old_name> held, const handover &hand) {
        std::vector<old_name> rows(held.begin(), held.end());
        std::set<prefab_path> sources = {};
        std::multimap<prefab_path, usize> destinations = {};
        for (usize index = 0; index < rows.size(); ++index) {
            sources.insert(rows[index].was);
            destinations.emplace(rows[index].now, index);
        }
        for (const u32 top : hand.nearest_first()) {
            const prefab_path &was = hand.scene->path(top);
            const prefab_path now = hand.scene_name(top);
            // A later handover can move the same row again. Take the whole matching run out
            // before putting it back, even if the replacement still starts with 'was'.
            std::vector<usize> moved = {};
            auto at = destinations.lower_bound(was);
            while (at != destinations.end() && at->first.starts_with(was)) {
                moved.push_back(at->second);
                at = destinations.erase(at);
            }
            for (const usize index : moved) {
                old_name &row = rows[index];
                row.now = joined(now, tail(row.now, was.size()));
                destinations.emplace(row.now, index);
            }
            if (was.size() > 1 && sources.insert(was).second) {
                destinations.emplace(now, rows.size());
                rows.push_back({was, now});
            }
        }
        std::erase_if(rows, [](const old_name &row) {
            return row.was == row.now;
        });
        return rows;
    }

    /// <summary>
    /// The scene's view once 'got' have their new names. A place a part waits for follows a part that changed
    /// hands.
    /// </summary>
    [[nodiscard]] view view_after(const handover &hand) {
        view after = *hand.scene;
        for (u32 entry = 0; entry < after.count(); ++entry) {
            if (hand.gotOf[entry] != NO_PART) {
                after.rename(entry, hand.scene_name(entry));
            }
        }
        const row_map handed = hand.handed();
        for (auto &[entry, waits] : after.wants) {
            for (usize length = waits.place.size(); length > 0; --length) {
                const auto found = handed.find(path_start(waits.place, length));
                if (found == handed.end()) {
                    continue;
                }
                const prefab_path &now = found->second;
                waits.place = joined(now, tail(waits.place, length));
                if (waits.frame >= length) {
                    waits.frame += static_cast<u32>(now.size()) - static_cast<u32>(length);
                }
                break;
            }
        }
        return after;
    }

    void root_fields(
      file_instance &into,
      const view &from,
      u32 entry,
      const scene_component_ids &ids,
      const own_fields &fields
    ) {
        const std::optional<name> given = detail::read_component<name>(*from.tree->archive, entry, ids.name);
        if (given.has_value()) {
            into.name = given->value.to_string();
        }
        const value transform = from.components(entry)[fields.transform];
        if (transform.is_object()) {
            into.transform = document::from_value(transform);
        }
    }

    struct previous_names {
        std::set<prefab_path> given = {};
        row_map back = {};

        explicit previous_names(const joined_tree &tree) {
            for (usize entry = 1; entry < tree.table.size(); ++entry) {
                given.insert(tree.table[entry].path);
            }
            for (const old_name &row : tree.oldIds) {
                const auto [found, first] = back.emplace(row.now, row.was);
                if (!first && found->second < row.was) {
                    found->second = row.was;
                }
            }
        }
    };

    // Drop an old name if another old part already reaches its destination without this row.
    // A competing row must give a prefix of the destination. Test just those preimages, using
    // longest-prefix then first-row precedence. A removal can change the answer for earlier rows.
    void prune_covered(std::vector<old_name> &rows, const view &known) {
        if (rows.size() < 2) {
            return;
        }
        std::map<prefab_path, std::set<usize>> sources = {};
        std::map<prefab_path, std::set<usize>> destinations = {};
        std::set<usize> kept = {};
        for (usize index = 0; index < rows.size(); ++index) {
            sources[rows[index].was].insert(index);
            destinations[rows[index].now].insert(index);
            kept.insert(index);
        }
        const auto covered = [&](const old_name &row) {
            for (usize count = row.now.size(); count > 0; --count) {
                const auto matching = destinations.find(path_start(row.now, count));
                if (matching == destinations.end()) {
                    continue;
                }
                for (const usize other : matching->second) {
                    const prefab_path name = joined(rows[other].was, tail(row.now, count));
                    const u32 entry = known.resolve(name);
                    if (entry == NO_PART || entry == 0 || name == row.was) {
                        continue;
                    }
                    for (usize length = name.size(); length > 0; --length) {
                        const auto found = sources.find(path_start(name, length));
                        if (found != sources.end() && !found->second.empty()) {
                            const old_name &first = rows[*found->second.begin()];
                            if (joined(first.now, tail(name, length)) == row.now) {
                                return true;
                            }
                            break;
                        }
                    }
                }
            }
            return false;
        };
        for (auto at = kept.begin(); at != kept.end();) {
            const usize index = *at;
            const old_name &row = rows[index];
            sources.at(row.was).erase(index);
            destinations.at(row.now).erase(index);
            if (covered(row)) {
                kept.erase(at);
                at = kept.begin();
            } else {
                sources.at(row.was).insert(index);
                destinations.at(row.now).insert(index);
                ++at;
            }
        }
        usize out = 0;
        for (const usize index : kept) {
            if (out != index) {
                rows[out] = std::move(rows[index]);
            }
            ++out;
        }
        rows.resize(out);
    }

    /// <summary>
    /// The first name of what 'name' names in 'tree': led backwards through the rows of the prefabs whose copies
    /// lie on its way, one step at a time. A row whose new name reaches the end of the name goes first, then the
    /// one that reaches furthest, and among equal ones the innermost prefab's. Today's name is led back only by
    /// a row whose new name the prefab gives a part today.
    /// </summary>
    [[nodiscard]] prefab_path first_inside(
      const view &tree,
      const prefab_path &name,
      const prefab_lookup &inner,
      std::map<assets::asset_id, previous_names> &indexed
    ) {
        prefab_path at = name;
        for (u32 round = 0; round < LEAD_ROUNDS; ++round) {
            std::optional<prefab_path> best = {};
            bool bestEnds = false;
            usize bestReach = 0;
            for (usize count = 1; count < at.size(); ++count) {
                const u32 copy = tree.resolve(path_start(at, count));
                if (copy == NO_PART) {
                    break;
                }
                if (!tree.instance[copy] || tree.markers[copy] == assets::asset_id{} || inner.find == nullptr) {
                    continue;
                }
                const std::shared_ptr<const joined_tree> prefab = inner.find(inner.user, tree.markers[copy]);
                if (prefab == nullptr || prefab->oldIds.empty()) {
                    continue;
                }
                const auto &known = indexed.try_emplace(tree.markers[copy], *prefab).first->second;
                const prefab_path rest = tail(at, count);
                for (usize length = rest.size(); length > 0; --length) {
                    const prefab_path start = path_start(rest, length);
                    const auto row = known.back.find(start);
                    if (row == known.back.end() || (at == name && !known.given.contains(start))) {
                        continue;
                    }
                    const bool ends = length == rest.size();
                    const usize reach = count + length;
                    if (!best.has_value() || ends > bestEnds || (ends == bestEnds && reach >= bestReach)) {
                        best = joined(path_start(at, count), joined(row->second, tail(rest, length)));
                        bestEnds = ends;
                        bestReach = reach;
                    }
                    break;
                }
            }
            if (!best.has_value()) {
                break;
            }
            at = *best;
        }
        return at;
    }

    /// <summary>
    /// What a wrapper file for Apply is made with: the old tree of the applied prefab as one instance, what the
    /// scene says about its parts, and the parts it takes along.
    /// </summary>
    struct wrapper_names {
        const handover *hand = nullptr;
        prefab_path root = {};                             // the instance that stands for the prefab's old tree
        numbers table = {};                                // the wrapper's "references"

        /// <summary>
        /// The name of a part that goes into the file, in the wrapper.
        /// </summary>
        [[nodiscard]] prefab_path name(u32 entry) const {
            if (entry == hand->copy) {
                return root;
            }
            return hand->gotOf[entry] != NO_PART ? hand->below_got(entry) : joined(root, hand->inner_name(entry));
        }

        [[nodiscard]] u32 number(const prefab_path &part) {
            return table.written(table.provisional(part));
        }

        /// <summary>
        /// What a number of a text of the scene, which names 'part' there, becomes.
        /// </summary>
        [[nodiscard]] number_target target(const prefab_path *part) {
            const u32 entry = part == nullptr ? NO_PART : hand->scene->resolve(*part);
            if (entry == NO_PART) {
                return {};
            }
            if (!hand->taken[entry]) {
                return {number_target::kind::OUTSIDE, 0};
            }
            return {number_target::kind::NUMBER, number(name(entry))};
        }
    };

    // The wrapper may receive thousands of instances at once. Group the original entries and old changes
    // once, preserving encounter order and including changes under more than one handed-over prefix.
    struct incoming_instances {
        std::map<u32, std::vector<u32>> members = {};
        std::map<u32, std::vector<const file_change *>> edits = {};
        std::vector<prefab_path> targets = {};
        std::shared_ptr<const std::set<prefab_path>> known = {};
        std::map<u32, const file_reference *> references = {};

        incoming_instances(const wrapper_names &names, const prefab_file &kept) {
            const handover &hand = *names.hand;
            const view &scene = *hand.scene;
            for (const u32 top : hand.got) {
                if (scene.instance[top]) {
                    members.try_emplace(top);
                }
            }
            if (members.empty()) {
                return;
            }
            targets.resize(scene.count());
            std::set<prefab_path> all = {};
            for (u32 entry = 0; entry < scene.count(); ++entry) {
                if (hand.taken[entry]) {
                    targets[entry] = names.name(entry);
                    all.insert(targets[entry]);
                }
                const auto group = members.find(hand.gotOf[entry]);
                if (group != members.end()) {
                    group->second.push_back(entry);
                }
            }
            known = std::make_shared<const std::set<prefab_path>>(std::move(all));
            for (const file_change &change : kept.changes) {
                for (usize count = 1; count <= change.part.size(); ++count) {
                    const u32 top = scene.resolve(path_start(change.part, count));
                    if (members.contains(top)) {
                        edits[top].push_back(&change);
                    }
                }
            }
            for (const file_reference &row : kept.references) {
                references.emplace(row.number, &row);
            }
        }
    };

    // Only the old changes can mention old numbers here. The two trees use provisional numbers.
    // Collect every integer, including packed entity fields in scripts, even for unavailable types.
    void possible_numbers(value item, std::set<u32> &numbersSeen) {
        if (item.is_integer()) {
            numbersSeen.insert(static_cast<u32>(item.as_u64()));
        } else if (item.is_object()) {
            for (const auto member : item.members()) {
                possible_numbers(member.item, numbersSeen);
            }
        } else if (item.is_array()) {
            for (const auto element : item) {
                possible_numbers(element, numbersSeen);
            }
        }
    }

    /// <summary>
    /// What the wrapper says about the parts of an instance that goes into the file: the instance as it is
    /// shown against its own prefab, old text first with what the scene said about it.
    /// </summary>
    [[nodiscard]] core::result<void> instance_changes(
      u32 top,
      wrapper_names &names,
      const incoming_instances &incoming,
      std::string_view sceneName,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      std::vector<file_change> &changes
    ) {
        const handover &hand = *names.hand;
        const view &scene = *hand.scene;
        const prefab_path &start = scene.path(top);
        prefab_path self = {};
        self.ids.push_back(hand.ids.at(top));

        view piece = {};
        piece.tree = scene.tree;
        piece.text = scene.text;
        piece.entryComponents = scene.entryComponents;
        piece.sourceRows = incoming.members.at(top);
        piece.sceneTargets = incoming.targets;
        piece.known = incoming.known;
        piece.parents.assign(piece.sourceRows.size(), NO_PART);
        piece.children.resize(piece.sourceRows.size());
        std::map<u32, u32> index = {};
        for (u32 slot = 0; slot < piece.sourceRows.size(); ++slot) {
            const u32 entry = piece.sourceRows[slot];
            index.emplace(entry, slot);
            piece.instance.push_back(scene.instance[entry]);
            piece.markers.push_back(scene.markers[entry]);
            piece.guids.push_back(scene.guids[entry]);
            piece.names.push_back(hand.below_got(entry));
            piece.byPath.emplace(piece.names.back(), slot);
        }
        for (u32 slot = 0; slot < piece.sourceRows.size(); ++slot) {
            const u32 entry = piece.sourceRows[slot];
            const u32 above = scene.parents[entry];
            const auto parentSlot = index.find(above);
            if (parentSlot != index.end()) {
                piece.parents[slot] = parentSlot->second;
            } else {
                piece.roots.push_back(slot);
                if (entry != top && above != NO_PART && hand.taken[above]) {
                    piece.homes.emplace(slot, names.name(above));
                }
            }
            for (const u32 child : scene.children[entry]) {
                const auto below = index.find(child);
                if (below != index.end()) {
                    piece.children[slot].push_back(below->second);
                }
            }
            const auto wait = scene.wants.find(entry);
            if (wait != scene.wants.end() && wait->second.frame >= start.size() &&
                wait->second.place.starts_with(start)) {
                waiting_part inside = wait->second;
                inside.entry = slot;
                inside.place = joined(self, tail(inside.place, start.size()));
                inside.frame -= static_cast<u32>(start.size() - 1);
                piece.wants.emplace(slot, std::move(inside));
            }
        }

        // The old text: what the scene said below the instance, under the names the wrapper uses.
        const auto local = [&](const prefab_path &part) -> std::optional<prefab_path> {
            if (part.starts_with(start)) {
                return joined(self, tail(part, start.size()));
            }
            const u32 entry = scene.resolve(part);
            return entry != NO_PART && hand.taken[entry] ? std::optional<prefab_path>(names.name(entry)) : std::nullopt;
        };
        prefab_file before = {};
        before.kind = prefab_file_kind::SCENE;
        file_instance was = {};
        was.guid = self.ids[0];
        was.prefab = scene.markers[top];
        before.instances.push_back(std::move(was));
        std::set<u32> referenced = {};
        const auto edits = incoming.edits.find(top);
        if (edits != incoming.edits.end()) {
            for (const file_change *change : edits->second) {
                possible_numbers(change->components.root(), referenced);
                file_change said = *change;
                said.part = joined(self, tail(change->part, start.size()));
                if (said.place.has_value()) {
                    const std::optional<prefab_path> above = local(said.place->parent);
                    if (above.has_value() && !said.place->parent.empty()) {
                        said.place->parent = *above;
                        said.place->after = local(said.place->after).value_or(prefab_path{});
                    } else {
                        said.place.reset();
                    }
                }
                before.changes.push_back(std::move(said));
            }
        }
        for (const u32 number : referenced) {
            const auto found = incoming.references.find(number);
            if (found != incoming.references.end()) {
                const prefab_path &path = found->second->part;
                before.references.push_back({number, local(path).value_or(path)});
            }
        }

        detail::shown_file shown = {};
        shown.kind = prefab_file_kind::SCENE;
        shown.name = sceneName;
        shown.old = &before;
        CONJURE_TRY_ASSIGN(comparison work, compare_view(std::move(piece), shown, inner, registry, false));
        const detail::number_map map = [&](u32 number, std::string_view) -> std::optional<u32> {
            const prefab_path *part = work.table.path_of(number);
            return part == nullptr ? std::nullopt : std::optional<u32>(names.number(*part));
        };
        for (const auto &[part, said] : work.said) {
            if (part.empty() || part.ids[0] != self.ids[0]) {
                continue;
            }
            file_change change = {};
            change.part = part;
            if (part.size() > 1) {
                change.removed = said.removed;
                change.prefab = said.kind;
                if (said.parent.has_value() && !said.parent->empty()) {
                    part_place place = {};
                    place.parent = *said.parent;
                    change.place = std::move(place);
                }
            }
            change.components = detail::map_change_numbers(said.components.root(), registry, map);
            const bool says = change.removed || change.place.has_value() || change.prefab.has_value() ||
              change.components.root().size() != 0;
            if (says) {
                changes.push_back(std::move(change));
            }
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// True when 'now' shows the part 'there' as 'before' shows 'entry': prefab, guid, parent, and every
    /// component, with an entity field compared by the name of the part it names.
    /// </summary>
    [[nodiscard]] bool same_part(
      const view &before,
      u32 entry,
      const view &now,
      u32 there,
      bool withParent,
      const own_fields &fields,
      numbers &common,
      const ecs::component_registry &registry
    ) {
        if (before.markers[entry] != now.markers[there] || before.guids[entry] != now.guids[there]) {
            return false;
        }
        if (withParent) {
            const u32 above = before.parents[entry];
            const u32 aboveNow = now.parents[there];
            const bool hangs = above != NO_PART;
            if (hangs != (aboveNow != NO_PART) || (hangs && before.path(above) != now.path(aboveNow))) {
                return false;
            }
        }
        const document was = part_text(before, entry, fields, false, common, registry);
        const document is = part_text(now, there, fields, false, common, registry);
        return was.to_canonical_string() == is.to_canonical_string();
    }
}

core::result<prefab_file> detail::capture_file(
  const shown_file &shown,
  const prefab_lookup &inner,
  const ecs::component_registry &registry
) {
    CONJURE_TRY_ASSIGN(comparison work, compare_tree(shown, inner, registry));
    return write_file(work, shown, registry);
}

core::result<void> detail::check_same_look(
  const joined_tree &was,
  const joined_tree &now,
  prefab_file_kind kind,
  std::string_view name,
  const ecs::component_registry &registry
) {
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    const own_fields fields(registry, ids);
    CONJURE_TRY_ASSIGN(const view before, view::make(was, ids, name));
    CONJURE_TRY_ASSIGN(const view after, view::make(now, ids, name));
    if (before.count() != after.count()) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}': as a file of today the number of its parts would change, from {} to {}",
          name,
          before.count(),
          after.count()
        );
    }
    const auto names = [](const view &in, std::span<const u32> entries) {
        std::vector<prefab_path> all = {};
        for (const u32 entry : entries) {
            all.push_back(in.path(entry));
        }
        return all;
    };
    numbers common = {};
    for (u32 entry = 0; entry < before.count(); ++entry) {
        const prefab_path &part = before.path(entry);
        const u32 there = after.resolve(part);
        std::string_view differs = {};
        if (there == NO_PART) {
            differs = "the part itself";
        } else if (before.instance[entry] != after.instance[there] || before.markers[entry] != after.markers[there]) {
            differs = "the prefab it is a copy of";
        } else if (kind == prefab_file_kind::SCENE && before.guids[entry] != after.guids[there]) {
            differs = "its guid";
        } else if ((before.parents[entry] == NO_PART) != (after.parents[there] == NO_PART) ||
                   (before.parents[entry] != NO_PART &&
                    before.path(before.parents[entry]) != after.path(after.parents[there]))) {
            differs = "its parent";
        } else if (names(before, before.children[entry]) != names(after, after.children[there])) {
            differs = "the order of its children";
        } else {
            const document said = part_text(before, entry, fields, false, common, registry);
            document says = part_text(after, there, fields, false, common, registry);
            // The root of a copy always has a transform in a file of today. One that had none gets the default.
            if (before.instance[entry] && !said.root().contains(fields.transform)) {
                says.erase(fields.transform);
            }
            if (said.to_canonical_string() != says.to_canonical_string()) {
                differs = "a component or a value";
            }
        }
        if (!differs.empty()) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': as a file of today it would not look as it does, at the part {}: {}",
              name,
              path_text(part),
              differs
            );
        }
    }
    return core::result<void>::success();
}

namespace {
    using operation = copy_change::operation;

    // A nested set holds only the leaves the file actually overrides. Never manufacture
    // defaults for its siblings. Lists of ordinary values are leaves too.
    [[nodiscard]] document pick_fields(value fields, std::string_view path, bool take) {
        auto result = document::object();
        const auto dot = path.find('.');
        for (const auto [key, item] : fields.members()) {
            if (dot != std::string_view::npos && key == path.substr(0, dot)) {
                const auto sub = pick_fields(item, path.substr(dot + 1), take);
                if (sub.root().size() != 0) {
                    result.set(key, sub);
                }
            } else if ((key == path) == take) {
                result.set(key, item);
            }
        }
        return result;
    }

    [[nodiscard]] document pick_entry(
      value row, const copy_change &one, const ecs::keyed_list_hook &hook, bool take
    ) {
        if (one.action == operation::COMPONENT) {
            return take ? document::from_value(row) : document{};
        }
        const bool enabled = one.action == operation::ENABLED;
        auto result = document::object();
        if (enabled == take && row.contains(hook.enabledMember)) {
            result.set(hook.enabledMember, row[hook.enabledMember]);
        }
        auto fields = document::object();
        for (const auto [key, item] : row["set"].members()) {
            if ((!enabled && key == one.field) == take) {
                fields.set(key, item);
            }
        }
        if (fields.root().size() != 0) {
            result.set("set", fields);
        }
        for (const std::string_view key : {std::string_view("clear"), std::string_view(hook.entityFieldsMember)}) {
            auto names = document::array();
            for (const auto name : row[key]) {
                if ((!enabled && name.as_string() == one.field) == take) {
                    names.push_back(name);
                }
            }
            if (names.root().size() != 0) {
                result.set(key, names);
            }
        }
        if (result.root().size() != 0) {
            result.set(hook.keyMember, row[hook.keyMember]);
            result.set("nth", row["nth"]);
        }
        return result;
    }

    [[nodiscard]] document pick_component(
      value edit, const copy_change &one, const ecs::component_registry &registry, bool take
    ) {
        if (one.entry) {
            const auto id = registry.find(core::string_id::from_hash(core::hash::fnv1a64(one.component)));
            const auto *hook = id.is_valid() ? registry.info(id).serializer.keyedList : nullptr;
            if (!hook) {
                return {};
            }
            const bool added = edit.contains("add");
            const auto entries = added ? edit["add"][hook->listMember] : edit["list"];
            auto list = document::array();
            for (usize i = 0; i < entries.size(); ++i) {
                if (i == *one.entry) {
                    const auto picked = pick_entry(entries[i], one, *hook, take);
                    if (picked.root().size() != 0) {
                        list.push_back(picked);
                    }
                } else if (!take) {
                    list.push_back(entries[i]);
                }
            }
            if (list.root().size() == 0) {
                return {};
            }
            if (added) {
                auto component = document::from_value(edit["add"]);
                component.set(hook->listMember, list);
                return json::object({{"add", component}});
            }
            return json::object({{"list", list}});
        }
        if (one.action != operation::FIELD) {
            return take ? document::from_value(edit) : document{};
        }
        const auto fields = pick_fields(edit["set"], one.field, take);
        return fields.root().size() ? json::object({{"set", fields}}) : document{};
    }

    // Split one override from the retained text. Apply and Revert take exactly the same
    // unit, but only Apply remaps the extracted references into the source's number space.
    [[nodiscard]] unit split_change(
      prefab_file &text, const copy_change &one, const ecs::component_registry &registry
    ) {
        unit picked = {};
        auto it = std::ranges::find(text.changes, one.part, &file_change::part);
        if (it == text.changes.end()) {
            return picked;
        }
        if (one.action == operation::MOVE) {
            picked = unit_of(file_change{.place = it->place});
            it->place.reset();
        } else if (one.action == operation::SOURCE) {
            picked.kind = it->prefab;
            it->prefab.reset();
        } else if (one.action == operation::REMOVE_PART || one.action == operation::MOVE_OUT) {
            picked.removed = std::exchange(it->removed, false);
        } else {
            auto key = one.component;
            if (one.action == operation::ENABLED && !one.entry) {
                key += ecs::OFF_TAG_SUFFIX;
            }
            const auto edit = it->components.root()[key];
            if (edit.is_valid()) {
                const auto selected = pick_component(edit, one, registry, true);
                if (selected.root().size() != 0) {
                    const auto remaining = pick_component(edit, one, registry, false);
                    picked.components.set(key, selected);
                    if (remaining.root().size() != 0) {
                        it->components.set(key, remaining);
                    } else {
                        it->components.erase(key);
                    }
                }
            }
        }
        if (unit_of(*it).says_nothing()) {
            text.changes.erase(it);
        }
        return picked;
    }

    /// <summary>
    /// The off keys a text gives its parts while their component's type cannot be switched. No part shows one, so
    /// whoever writes the text again is told about them (shown_file::switches).
    /// </summary>
    [[nodiscard]] std::vector<kept_switch> waiting_switches(
      const prefab_file &text, const ecs::component_registry &registry
    ) {
        std::vector<kept_switch> waiting = {};
        const auto note = [&](const prefab_path &part, value components) {
            for (const auto [key, item] : components.members()) {
                if (!key.ends_with(ecs::OFF_TAG_SUFFIX)) {
                    continue;
                }
                const std::string_view owner = key.substr(0, key.size() - ecs::OFF_TAG_SUFFIX.size());
                const auto type = registry.find(core::string_id::from_hash(core::hash::fnv1a64(owner)));
                if (type.is_valid() && !registry.info(type).is_switchable()) {
                    waiting.push_back({part, std::string(key)});
                }
            }
        };
        for (const file_entity &entity : text.entities) {
            prefab_path part = {};
            part.ids.push_back(entity.guid);
            note(part, entity.components.root());
        }
        for (const file_change &change : text.changes) {
            note(change.part, change.components.root());
        }
        return waiting;
    }

    /// <summary>
    /// The off keys that wait below 'prefix' stay in the scene's text when a prefab takes over what the parts
    /// show: a file made from what is shown cannot say them. 'waiting' names the parts as 'shown' does.
    /// </summary>
    void keep_waiting(
      prefab_file &text, std::span<const kept_switch> waiting, const prefab_path &prefix, const view &shown
    ) {
        std::map<prefab_path, document> said = {};
        for (const kept_switch &waits : waiting) {
            if (waits.part.starts_with(prefix) && shown.shows(waits.part)) {
                auto off = document::object();
                off.set("add", document::object());
                said.try_emplace(waits.part, document::object()).first->second.set(waits.key, off);
            }
        }
        if (said.empty()) {
            return;
        }
        for (file_change &change : text.changes) {
            const auto found = said.find(change.part);
            if (found != said.end()) {
                for (const auto [key, off] : found->second.root().members()) {
                    change.components.set(key, off);
                }
                said.erase(found);
            }
        }
        for (auto &[part, components] : said) {
            file_change change = {};
            change.part = part;
            change.components = std::move(components);
            text.changes.push_back(std::move(change));
        }
        sort_changes(text.changes);
    }

    /// <summary>
    /// True for the part a change names and for the parts that came or went with it.
    /// </summary>
    [[nodiscard]] bool is_chosen(const copy_change &one, const prefab_path &part) {
        return part == one.part || std::ranges::find(one.below, part) != one.below.end();
    }

    /// <summary>
    /// True for what an added part brings into the prefab, or takes along when it goes: itself, the parts added
    /// below it, and every part of a copy among them.
    /// </summary>
    [[nodiscard]] bool comes_along(const copy_change &one, const prefab_path &part) {
        return part.starts_with(one.part) || std::ranges::any_of(one.below, [&](const prefab_path &more) {
            return part.starts_with(more);
        });
    }

    /// <summary>
    /// The removals that belong to the removal of one part, each as a change of its own.
    /// </summary>
    [[nodiscard]] std::vector<copy_change> changes_below(const copy_change &one) {
        std::vector<copy_change> all = {};
        if (one.action == operation::REMOVE_PART) {
            for (const prefab_path &part : one.below) {
                copy_change more = {};
                more.part = part;
                more.action = one.action;
                all.push_back(std::move(more));
            }
        }
        return all;
    }

    [[nodiscard]] core::error inseparable(const copy_change &one) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "This change at {} depends on another part or has changed. Check the list and apply or revert them together.",
          path_text(one.part)
        );
    }

    [[nodiscard]] bool root_value(
      const copy_change &one, const prefab_path &prefix, const own_fields &fields
    ) {
        return one.part == prefix && (one.component == fields.name || one.component == fields.transform);
    }

    [[nodiscard]] bool take_root_value(
      file_instance &into, const file_instance &from, const copy_change &one, const own_fields &fields
    ) {
        if (one.component == fields.name) {
            into.name = from.name;
        } else if (from.transform.root().contains(one.field)) {
            into.transform.set(one.field, from.transform.root()[one.field]);
        } else {
            return false;
        }
        return true;
    }
}

core::result<detail::prefab_plan> detail::plan_apply(
  const plan_request &request,
  const file_lookup &files,
  const ecs::component_registry &registry
) {
    const shown_file &scene = request.scene;
    if (scene.tree == nullptr || scene.kind != prefab_file_kind::SCENE) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': Apply needs the open scene", scene.name);
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    const own_fields fields(registry, ids);
    CONJURE_TRY_ASSIGN(view shown, view::make(*scene.tree, ids, scene.name));
    const u32 copy = request.part;
    if (copy >= shown.count() || !shown.instance[copy] || shown.markers[copy] == assets::asset_id{}) {
        return core::make_error(
          scene_error::NOT_A_PREFAB_INSTANCE,
          "'{}': Apply needs the root of a copy of a prefab",
          scene.name
        );
    }
    const assets::asset_id prefab = shown.markers[copy];
    const prefab_path prefix = shown.path(copy);

    composer before(files, registry);
    const prefab_lookup oldLookup = before.lookup();
    const prefab_file *oldFile = before.file(prefab);
    const std::shared_ptr<const joined_tree> oldTree = oldFile == nullptr ? nullptr : before.tree(prefab);
    if (oldTree == nullptr || oldTree->table.empty()) {
        return core::make_error(
          scene_error::PREFAB_NOT_LOADED,
          "'{}': the prefab of the copy is missing, so nothing can be applied to it",
          scene.name
        );
    }
    CONJURE_TRY_ASSIGN(view known, view::make(*oldTree, ids, oldFile->name));

    // What the scene says today: with nothing kept, which is what goes into the file, and old text first, which
    // is what the scene keeps saying.
    shown_file bare = scene;
    bare.old = nullptr;
    CONJURE_TRY_ASSIGN(comparison pure, compare_view(shown, bare, oldLookup, registry, true));
    CONJURE_TRY_ASSIGN(comparison keptWork, compare_joined(take_join(pure), scene, oldLookup, registry, true));
    CONJURE_TRY_ASSIGN(prefab_file kept, write_file(keptWork, scene, registry));

    const copy_change *one = request.only;
    const bool nested = prefix.size() > 1 || request.insidePrefab;
    if (one) {
        pure.said.clear();
        if (one->action == operation::ADD_PART) {
            const u32 top = shown.resolve(one->part);
            if (top == NO_PART || top == copy || !shown.is_below(top, copy) || one->part.size() != 1 ||
                !shown.path(shown.parents[top]).starts_with(prefix)) {
                return inseparable(*one);
            }
            for (u32 entry = 0; entry < shown.count(); ++entry) {
                if (shown.is_below(entry, top) && !comes_along(*one, shown.path(entry))) {
                    return inseparable(*one);
                }
            }
        } else if (root_value(*one, prefix, fields)) {
            if (nested) {
                return inseparable(*one);
            }
        } else {
            if (!one->part.starts_with(prefix)) {
                return inseparable(*one);
            }
            const kept_switch off = {one->part, one->component + std::string(ecs::OFF_TAG_SUFFIX)};
            if (one->action == operation::ENABLED && !one->entry &&
                std::ranges::find(scene.switches, off) != scene.switches.end()) {
                return core::make_error(
                  scene_error::BAD_FORMAT,
                  "'{}' cannot be switched on or off at the moment, so this change stays in the scene.",
                  one->component
                );
            }
            unit selected = split_change(kept, *one, registry);
            if (selected.says_nothing() || (selected.parent && !selected.parent->starts_with(prefix))) {
                return inseparable(*one);
            }
            pure.said.emplace(one->part, std::move(selected));
            for (const copy_change &more : changes_below(*one)) {
                unit also = split_change(kept, more, registry);
                if (also.says_nothing() || !more.part.starts_with(prefix)) {
                    return inseparable(*one);
                }
                pure.said.emplace(more.part, std::move(also));
            }
        }
    }

    // The parts that go into the file besides the copy's own: those the scene put below it, not those a prefab
    // around it did. What hangs below a part that goes, goes.
    handover hand = {};
    hand.scene = &shown;
    hand.copy = copy;
    hand.prefix = prefix;
    hand.taken.assign(shown.count(), false);
    hand.taken[copy] = true;
    const auto is_own = [&](u32 entry) {
        return shown.path(entry).size() > prefix.size() && shown.path(entry).starts_with(prefix);
    };
    std::vector<u32> open = {copy};
    while (!open.empty()) {
        const u32 at = open.back();
        open.pop_back();
        const bool atOwn = at == copy || is_own(at);
        for (const u32 child : shown.children[at]) {
            const prefab_path &name = shown.path(child);
            const u32 owner = shown.copy_of(child);
            const bool ownerTaken = owner != NO_PART && hand.taken[owner];
            const auto said = pure.said.find(name);
            const bool moved = said != pure.said.end() && said->second.parent.has_value();
            if (one && !is_own(child) && !ownerTaken &&
                !(one->action == operation::ADD_PART && is_chosen(*one, name))) {
                continue;
            }
            if (!(is_own(child) || name.size() == 1 || moved || ownerTaken || !atOwn)) {
                continue;
            }
            if (!is_own(child) && !ownerTaken) {
                hand.got.push_back(child);
            }
            hand.taken[child] = true;
            open.push_back(child);
        }
    }
    std::sort(hand.got.begin(), hand.got.end());
    // The same dependency reached from a different copy has already been checked against this target.
    std::set<assets::asset_id> checked = {};
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        if (entry != copy && hand.taken[entry] && shown.markers[entry] != assets::asset_id{} &&
            reaches(before, shown.markers[entry], prefab, checked)) {
            return core::make_error(
              scene_error::HIERARCHY_CYCLE,
              "'{}': a copy that would go into the prefab holds that prefab itself",
              scene.name
            );
        }
    }
    std::set<u32> ordered = {};                            // the parents where the scene says something about order
    for (const auto &[name, said] : pure.said) {
        const u32 entry = said.order.has_value() ? shown.resolve(name) : NO_PART;
        if (entry != NO_PART && shown.parents[entry] != NO_PART) {
            ordered.insert(shown.parents[entry]);
        }
    }
    for (const u32 top : hand.got) {
        ordered.insert(shown.parents[top]);
    }

    std::set<core::uuid> used = {prefix.ids.back()};
    for (const file_entity &entity : oldFile->entities) {
        used.insert(entity.guid);
    }
    for (const file_instance &instance : oldFile->instances) {
        used.insert(instance.guid);
    }
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        if (is_own(entry) && shown.path(entry).size() == prefix.size() + 1) {
            used.insert(shown.path(entry).ids.back());
        }
    }
    CONJURE_TRY(name_got(hand, request, used));

    // The wrapper: the prefab's old tree as one instance, what the scene says about its parts, and the parts
    // that go along. Joined, it is the tree the new file has to show.
    wrapper_names names = {};
    names.hand = &hand;
    names.root.ids.push_back(prefix.ids.back());
    const prefab_path &wrapperRoot = names.root;
    prefab_file wrapper = {};
    wrapper.kind = prefab_file_kind::SCENE;
    wrapper.name = oldFile->name;
    {
        // The root's name and transform go into the file when the scene holds the copy. A prefab around it says
        // its own about them, and that stays that prefab's.
        file_instance whole = {};
        whole.guid = wrapperRoot.ids[0];
        whole.prefab = prefab;
        const bool all = !one && !nested;
        root_fields(whole, all ? shown : known, all ? copy : 0, ids, fields);
        if (one && root_value(*one, prefix, fields)) {
            file_instance placed = {};
            root_fields(placed, shown, copy, ids, fields);
            if (!take_root_value(whole, placed, *one, fields)) {
                return inseparable(*one);
            }
        }
        wrapper.instances.push_back(std::move(whole));
    }
    const target_map fromPure = [&](u32 number) {
        return names.target((one ? keptWork.table : pure.table).path_of(number));
    };
    for (const auto &[name, said] : pure.said) {
        if (!name.starts_with(prefix)) {
            continue;
        }
        const prefab_path rest = tail(name, prefix.size());
        file_change change = {};
        change.part = joined(wrapperRoot, rest);
        document components = said.components;
        if (rest.empty()) {
            if (nested) {
                components.erase(fields.name);
                components.erase(fields.transform);
            }
        } else {
            change.removed = said.removed;
            change.prefab = said.kind;
            if (said.parent.has_value()) {
                // It may wait for a place that has gone: what is shown counts. A place outside the copy is not
                // the prefab's to say.
                const u32 part = shown.resolve(name);
                u32 to = shown.resolve(*said.parent);
                if (to == NO_PART && part != NO_PART) {
                    to = shown.parents[part];
                }
                if (to != NO_PART && hand.taken[to]) {
                    part_place place = {};
                    place.parent = names.name(to);
                    change.place = std::move(place);
                }
            }
        }
        bool needsPart = false;
        change.components = change_for_prefab(components.root(), registry, [&](u32 number) {
            const auto target = fromPure(number);
            needsPart = needsPart || target.is != number_target::kind::NUMBER;
            return target;
        });
        if (one && needsPart) {
            return inseparable(*one);
        }
        const bool says = change.removed || change.place.has_value() || change.prefab.has_value() ||
          change.components.root().size() != 0;
        if (says) {
            wrapper.changes.push_back(std::move(change));
        }
    }
    const incoming_instances incoming(names, kept);
    for (const u32 top : hand.got) {
        part_place place = {};
        place.parent = names.name(shown.parents[top]);
        if (shown.instance[top]) {
            file_instance inner = {};
            inner.guid = hand.ids.at(top);
            inner.prefab = shown.markers[top];
            root_fields(inner, shown, top, ids, fields);
            inner.place = std::move(place);
            wrapper.instances.push_back(std::move(inner));
            CONJURE_TRY(instance_changes(top, names, incoming, scene.name, oldLookup, registry, wrapper.changes));
        } else {
            numbers local = {};
            const document text = part_text(shown, top, fields, false, local, registry);
            const number_map map = [&](u32 number, std::string_view) -> std::optional<u32> {
                const number_target target = names.target(local.path_of(number));
                return target.is == number_target::kind::NUMBER ? std::optional<u32>(target.number) : std::nullopt;
            };
            file_entity entity = {};
            entity.guid = hand.ids.at(top);
            entity.place = std::move(place);
            entity.components = map_part_numbers(text.root(), registry, map);
            wrapper.entities.push_back(std::move(entity));
        }
    }
    std::sort(wrapper.entities.begin(), wrapper.entities.end(), [](const file_entity &left, const file_entity &right) {
        return left.guid < right.guid;
    });
    std::sort(
      wrapper.instances.begin(),
      wrapper.instances.end(),
      [](const file_instance &left, const file_instance &right) {
          return left.guid < right.guid;
      }
    );
    sort_changes(wrapper.changes);
    wrapper.references = names.table.rows();
    CONJURE_TRY_ASSIGN(join_result made, join(wrapper, oldLookup, registry));
    CONJURE_TRY_ASSIGN(view next, view::make(made.tree, ids, oldFile->name));

    // The same tree under the names the prefab's file uses.
    const prefab_path rootName = known.path(0);
    const auto file_name = [&](const prefab_path &name) {
        if (name == wrapperRoot) {
            return rootName;
        }
        return !name.empty() && name.ids[0] == wrapperRoot.ids[0] ? tail(name, 1) : name;
    };
    const u32 rootEntry = next.resolve(wrapperRoot);
    next.byPath.clear();
    bool clear = rootEntry != NO_PART && next.roots.size() == 1;
    for (u32 entry = 0; entry < next.count() && clear; ++entry) {
        next.names[entry] = file_name(next.names[entry]);
        clear = next.byPath.emplace(next.names[entry], entry).second;
    }
    if (!clear) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}': the parts that would go into the prefab '{}' do not make one tree with it",
          scene.name,
          oldFile->name
        );
    }
    next.root = rootEntry;
    next.instance[rootEntry] = false;
    next.markers[rootEntry] = assets::asset_id{};
    for (auto &[entry, waits] : next.wants) {
        const bool below = !waits.place.empty() && waits.place.ids[0] == wrapperRoot.ids[0];
        waits.place = file_name(waits.place);
        if (below && waits.frame > 0) {
            waits.frame -= 1;
        }
    }
    // The order on the screen, where the scene says something about it.
    for (const u32 above : ordered) {
        const u32 mine = hand.taken[above] ? next.resolve(file_name(names.name(above))) : NO_PART;
        if (mine == NO_PART) {
            continue;
        }
        const u32 at = one ? shown.resolve(one->part) : NO_PART;
        if (one && (at == NO_PART || !hand.taken[at])) {
            return inseparable(*one);
        }
        if (one && shown.parents[at] == above) {
            // Insert just the chosen child at the requested gap. The other siblings keep
            // the file's order, including when the scene has moved several of them.
            auto &siblings = next.children[mine];
            const auto child = next.resolve(file_name(names.name(at)));
            if (std::erase(siblings, child) != 1) {
                return inseparable(*one);
            }
            auto insert = siblings.begin();
            for (const auto sibling : shown.children[above]) {
                if (sibling == at) {
                    break;
                }
                if (hand.taken[sibling]) {
                    const auto earlier = next.resolve(file_name(names.name(sibling)));
                    const auto it = std::ranges::find(siblings, earlier);
                    if (it != siblings.end()) {
                        insert = it + 1;
                    }
                }
            }
            siblings.insert(insert, child);
            continue;
        }
        std::map<prefab_path, usize> places = {};
        usize place = 0;
        for (const u32 child : shown.children[above]) {
            if (hand.taken[child]) {
                places.emplace(file_name(names.name(child)), place);
            }
            ++place;
        }
        std::vector<std::pair<std::pair<i64, usize>, u32>> keyed = {};
        i64 last = -1;
        for (const u32 child : next.children[mine]) {
            const auto found = places.find(next.path(child));
            if (found != places.end()) {
                last = static_cast<i64>(found->second);
            }
            keyed.push_back({{last, keyed.size()}, child});
        }
        std::sort(keyed.begin(), keyed.end());
        for (usize index = 0; index < keyed.size(); ++index) {
            next.children[mine][index] = keyed[index].second;
        }
    }

    // The rows. A part that got a new name inside the copy leaves a row in the file, so that every other text
    // that names it through a copy of this prefab is led to it.
    std::vector<old_name> held = rows_after(scene.rows, hand);
    const view after = view_after(hand);
    std::vector<old_name> fileRows = {};
    for (const old_name &row : held) {
        const bool inside = row.was.size() > prefix.size() && row.was.starts_with(prefix) &&
          row.now.size() > prefix.size() && row.now.starts_with(prefix);
        if (!inside) {
            continue;
        }
        const prefab_path was = tail(row.was, prefix.size());
        const prefab_path now = tail(row.now, prefix.size());
        // An old name the file had, which names no part any more, to a new name the file did not have.
        if (after.shows(row.now) && next.shows(now) && known.shows(was) && !next.shows(was) && !known.shows(now)) {
            fileRows.push_back({was, now});
        }
    }
    prune_covered(fileRows, known);
    prefab_file led = *oldFile;
    if (!fileRows.empty()) {
        row_map rows = {};
        for (const old_name &row : fileRows) {
            rows.emplace(row.was, row.now);
        }
        led = renamed_file(*oldFile, [&](const prefab_path &name) {
            return through_rows(rows, name);
        });
        // An old name that has a row keeps it. The new name is written as the prefabs inside knew the part
        // before their own rows, so the way back always goes through the innermost file first.
        row_map written = {};
        for (const old_name &row : oldFile->oldIds) {
            written.emplace(row.was, row.now);
        }
        std::map<assets::asset_id, previous_names> indexed = {};
        for (const old_name &row : fileRows) {
            const prefab_path first = first_inside(next, row.now, oldLookup, indexed);
            if (first != row.was) {
                written.emplace(row.was, first);
            }
        }
        led.oldIds = rows_of(written);
    }
    // A row whose old name the file had is the file's from now on, written or not.
    std::erase_if(held, [&](const old_name &row) {
        const bool below = row.was.size() > prefix.size() && row.was.starts_with(prefix);
        return below && (!one || is_chosen(*one, row.was)) && known.shows(tail(row.was, prefix.size()));
    });

    // The new file: the tree against its inner prefabs, old text first.
    std::vector<prefab_path> wentInFile = {};
    for (const prefab_path &name : made.wentWithRemoved) {
        wentInFile.push_back(file_name(name));
    }
    shown_file target = {};
    target.kind = prefab_file_kind::PREFAB;
    target.name = oldFile->name;
    target.wentWithRemoved = wentInFile;
    target.old = &led;
    target.rows = led.oldIds;
    const std::vector<kept_switch> waitingInFile = waiting_switches(led, registry);
    target.switches = waitingInFile;
    CONJURE_TRY_ASSIGN(comparison fileWork, compare_view(next, target, oldLookup, registry, true));
    CONJURE_TRY_ASSIGN(prefab_file file, write_file(fileWork, target, registry));
    if (nested && !file.entities.empty() && !oldFile->entities.empty()) {
        // A prefab around the copy says the name and the transform the copy shows. The root of the file keeps
        // its own, exactly as they were written.
        document &root = file.entities[0].components;
        const value was = oldFile->entities[0].components.root();
        for (const std::string &own : {fields.name, fields.transform}) {
            root.erase(own);
            if (was.contains(own)) {
                root.set(own, was[own]);
            }
        }
    }
    join_result fresh = {};
    for (u32 round = 0;; ++round) {
        // What went along with a removed part is written as removed too.
        CONJURE_TRY_ASSIGN(join_result again, join(file, oldLookup, registry));
        std::set<prefab_path> back = {};
        for (const joined_entry &entry : again.tree.table) {
            if (!next.shows(entry.path)) {
                back.insert(entry.path);
            }
        }
        if (back.empty()) {
            fresh = std::move(again);
            break;
        }
        if (round == LEAD_ROUNDS) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': the new text of the prefab '{}' does not settle",
              scene.name,
              oldFile->name
            );
        }
        std::erase_if(file.changes, [&](const file_change &change) {
            return back.contains(change.part);
        });
        for (const prefab_path &name : back) {
            file_change gone = {};
            gone.part = name;
            gone.removed = true;
            file.changes.push_back(std::move(gone));
        }
        sort_changes(file.changes);
    }
    {
        // A copy that ends in this file (unpacked, another prefab, removed) leaves its prefab's old names here,
        // under its path: nobody would find them again.
        CONJURE_TRY_ASSIGN(view shownNew, view::make(fresh.tree, ids, file.name));
        row_map rows = {};
        for (const old_name &row : file.oldIds) {
            rows.emplace(row.was, row.now);
        }
        for (u32 entry = 1; entry < known.count(); ++entry) {
            const prefab_file *inner = known.instance[entry] ? before.file(known.markers[entry]) : nullptr;
            if (inner == nullptr || inner->oldIds.empty()) {
                continue;
            }
            prefab_path at = known.path(entry);
            for (u32 round = 0; round < LEAD_ROUNDS && !shownNew.shows(at); ++round) {
                const prefab_path to = through_rows(rows, at);
                if (to == at) {
                    break;
                }
                at = to;
            }
            const u32 now = shownNew.resolve(at);
            if (now != NO_PART && shownNew.markers[now] == known.markers[entry]) {
                continue;
            }
            for (const old_name &row : inner->oldIds) {
                rows.emplace(joined(known.path(entry), row.was), joined(known.path(entry), row.now));
            }
        }
        file.oldIds = rows_of(rows);
    }

    // The scene's text once the file is published: outside the copy what it says over the old files, inside
    // what it still says over the new one, with what it said about parts that are not there.
    composer afterwards(files, registry);
    afterwards.replace(prefab, file);
    const prefab_lookup newLookup = afterwards.lookup();
    const row_map handed = hand.handed();
    const path_map rename = [&](const prefab_path &name) {
        return through_rows(handed, name);
    };
    const prefab_file keptAfter = renamed_file(kept, rename);
    std::vector<prefab_path> went = {};
    for (const prefab_path &name : scene.wentWithRemoved) {
        went.push_back(rename(name));
    }
    view settled = after;
    std::vector<u32> stopped = {};
    for (auto at = settled.wants.begin(); at != settled.wants.end();) {
        // What waits by the scene's word is written where it is seen.
        const bool move = !one || (one->action == operation::MOVE && settled.path(at->first) == one->part);
        if (move && at->first != copy && hand.taken[at->first] && at->second.frame == 0) {
            stopped.push_back(at->first);
            at = settled.wants.erase(at);
        } else {
            ++at;
        }
    }
    shown_file outer = scene;
    outer.old = &keptAfter;
    outer.rows = held;
    outer.wentWithRemoved = went;
    std::vector<kept_switch> waiting(scene.switches.begin(), scene.switches.end());
    for (kept_switch &waits : waiting) {
        waits.part = rename(waits.part);
    }
    outer.switches = waiting;
    CONJURE_TRY_ASSIGN(comparison out, compare_view(settled, outer, oldLookup, registry, false));
    // A removal that went into the file is the prefab's from now on, as a value or a place that went there is. The
    // scene says it today over the old files, so it is no text about a part that is merely missing: this copy
    // follows the prefab there like every other copy, and gets the part back when the prefab does.
    std::set<prefab_path> taken = {};
    for (const auto &[name, said] : pure.said) {
        if (said.removed) {
            taken.insert(rename(name));
        }
    }
    prefab_file keep = keptAfter;
    std::erase_if(keep.changes, [&](const file_change &change) {
        return !change.part.starts_with(prefix) || (!one && settled.shows(change.part)) ||
          (change.removed && taken.contains(change.part));
    });
    keep_waiting(keep, waiting, prefix, settled);
    shown_file inner = outer;
    inner.old = &keep;
    CONJURE_TRY_ASSIGN(comparison in, compare_view(settled, inner, newLookup, registry, false));

    const auto is_inside = [&](const prefab_path &name) {
        return name.starts_with(prefix);
    };
    const auto order_inside = [&](const prefab_path &name) {
        const u32 entry = settled.resolve(name);
        if (entry == NO_PART) {
            return is_inside(name);
        }
        return settled.parents[entry] != NO_PART && is_inside(settled.path(settled.parents[entry]));
    };
    const number_map carried = [&](u32 number, std::string_view) -> std::optional<u32> {
        const prefab_path *part = in.table.path_of(number);
        if (part == nullptr) {
            return std::nullopt;
        }
        const prefab_path *same = number < FIRST_PROVISIONAL ? out.table.path_of(number) : nullptr;
        return same != nullptr && *same == *part ? number : out.table.provisional(*part);
    };
    text_map merged = {};
    for (const auto &[name, said] : out.said) {
        unit &entry = merged[name];
        if (!is_inside(name)) {
            entry.removed = said.removed;
            entry.parent = said.parent;
            entry.kind = said.kind;
            entry.components = said.components;
        }
        if (!order_inside(name)) {
            entry.order = said.order;
        }
    }
    for (const auto &[name, said] : in.said) {
        unit &entry = merged[name];
        if (is_inside(name)) {
            entry.removed = said.removed;
            entry.parent = said.parent;
            entry.kind = said.kind;
            entry.components = map_change_numbers(said.components.root(), registry, carried);
        }
        if (order_inside(name)) {
            entry.order = said.order;
        }
    }
    std::vector<prefab_path> stillGone = {};
    for (const prefab_path &name : went) {
        // What went with a removed part of the copy, and belongs to a prefab around it: removed by itself from
        // now on.
        const u32 home = out.base.resolve(name);
        const bool here = !is_inside(name) && home != NO_PART && out.base.parents[home] != NO_PART &&
          out.base.where(home).starts_with(prefix);
        if (here) {
            merged[name].removed = true;
        } else {
            stillGone.push_back(name);
        }
    }
    out.said = std::move(merged);
    out.innerBase = &in.base;
    out.innerPrefix = prefix;
    CONJURE_TRY_ASSIGN(prefab_file text, write_file(out, outer, registry));

    // Apply never changes what the copy shows. Joined with the new file, every part that went into it has to be
    // there as it was: a prefab around the copy can say something that the new file now answers differently.
    CONJURE_TRY_ASSIGN(join_result joinedAgain, join(text, newLookup, registry));
    CONJURE_TRY_ASSIGN(view seen, view::make(joinedAgain.tree, ids, scene.name));
    view compared = settled;
    compared.ownTargets = true;
    compared.targets.resize(compared.count());
    for (u32 entry = 0; entry < compared.count(); ++entry) {
        if (seen.shows(compared.path(entry))) {
            compared.targets[entry] = compared.path(entry);
        }
    }
    numbers common = {};
    for (u32 entry = 0; entry < compared.count(); ++entry) {
        if (!hand.taken[entry]) {
            continue;
        }
        const u32 there = seen.resolve(compared.path(entry));
        bool same = there != NO_PART &&
          same_part(compared, entry, seen, there, entry != copy, fields, common, registry);
        if (same) {
            std::vector<prefab_path> shownBelow = {};
            for (const u32 child : compared.children[entry]) {
                if (hand.taken[child] && !compared.waiting(child)) {
                    shownBelow.push_back(compared.path(child));
                }
            }
            const std::set<prefab_path> wanted(shownBelow.begin(), shownBelow.end());
            std::vector<prefab_path> now = {};
            for (const u32 child : seen.children[there]) {
                if (wanted.contains(seen.path(child))) {
                    now.push_back(seen.path(child));
                }
            }
            same = shownBelow == now;
        }
        if (!same) {
            return core::make_error(
              scene_error::BAD_FORMAT,
              "'{}': Apply would change what the copy shows at the part {}, so nothing is applied",
              scene.name,
              path_text(compared.path(entry))
            );
        }
    }

    prefab_plan plan = {};
    plan.prefab = prefab;
    plan.file = std::move(file);
    plan.scene = std::move(text);
    for (u32 entry = 0; entry < settled.count(); ++entry) {
        if (hand.gotOf[entry] != NO_PART) {
            const u32 owner = settled.instance[entry] ? entry : settled.copy_of(entry);
            plan.renamed.push_back({entry, settled.path(entry), owner});
        }
    }
    plan.rows = std::move(held);
    plan.wentWithRemoved = std::move(stillGone);
    plan.stoppedWaiting = std::move(stopped);
    return plan;
}

core::result<detail::prefab_plan> detail::plan_create(
  const plan_request &request,
  const file_lookup &files,
  const ecs::component_registry &registry
) {
    const shown_file &scene = request.scene;
    if (scene.tree == nullptr || scene.kind != prefab_file_kind::SCENE || request.created == assets::asset_id{}) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}': Create needs the open scene and an id for the new prefab",
          scene.name
        );
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    CONJURE_TRY_ASSIGN(view shown, view::make(*scene.tree, ids, scene.name));
    const u32 top = request.part;
    if (top >= shown.count()) {
        return core::make_error(scene_error::INVALID_ENTITY, "'{}': Create needs a part of the scene", scene.name);
    }
    const prefab_path prefix = shown.path(top);
    composer before(files, registry);
    const prefab_lookup oldLookup = before.lookup();

    // Everything that hangs below the part becomes the new prefab's, under a name below the part: the parts
    // of a copy inside keep their names there, and whatever else is there gets a new id. A part that already
    // is a part of the copy at 'top' keeps its name.
    std::vector<bool> inside(shown.count(), false);
    std::vector<u32> below = {};
    std::vector<u32> open = {top};
    while (!open.empty()) {
        const u32 at = open.back();
        open.pop_back();
        inside[at] = true;
        below.push_back(at);
        open.insert(open.end(), shown.children[at].begin(), shown.children[at].end());
    }
    std::sort(below.begin(), below.end());
    handover hand = {};
    hand.scene = &shown;
    hand.copy = top;
    hand.prefix = prefix;
    for (const u32 entry : below) {
        if (shown.markers[entry] != assets::asset_id{} && before.file(shown.markers[entry]) == nullptr) {
            return core::make_error(
              scene_error::PREFAB_NOT_LOADED,
              "'{}': a prefab below the part is missing, so no prefab can be made of it",
              scene.name
            );
        }
        const prefab_path &name = shown.path(entry);
        const u32 owner = shown.copy_of(entry);
        const bool ofCopy = name.size() > prefix.size() && name.starts_with(prefix);
        const bool ofInner = owner != NO_PART && owner != top && inside[owner];
        if (entry != top && !ofCopy && !ofInner) {
            hand.got.push_back(entry);
        }
    }
    std::set<core::uuid> used = {};
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        const prefab_path &name = shown.path(entry);
        if (name.size() == prefix.size() + 1 && name.starts_with(prefix)) {
            used.insert(name.ids.back());
        }
    }
    plan_request fresh = request;
    fresh.lost = {};
    CONJURE_TRY(name_got(hand, fresh, used));
    core::uuid rootId = {};
    for (u32 round = 0; request.newId && round < LEAD_ROUNDS; ++round) {
        rootId = request.newId();
        if (rootId != core::uuid{} && !used.contains(rootId)) {
            break;
        }
    }
    if (rootId == core::uuid{} || used.contains(rootId)) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': there is no id for the new prefab's root", scene.name);
    }

    std::vector<old_name> held = rows_after(scene.rows, hand);
    view after = view_after(hand);
    after.instance[top] = true;
    after.markers[top] = request.created;
    const auto in_copy = [&](const prefab_path &name) {
        return name.size() > prefix.size() && name.starts_with(prefix);
    };
    // Waiting ends here for what the new prefab holds: what is shown counts. Only a place that a prefab
    // inside gives still counts, or the old prefab of the part itself.
    std::vector<u32> stopped = {};
    for (auto at = after.wants.begin(); at != after.wants.end();) {
        const waiting_part &waits = at->second;
        const bool byInner = waits.frame >= prefix.size() && in_copy(waits.place);
        if ((inside[at->first] && !byInner) || after.shows(waits.place)) {
            stopped.push_back(at->first);
            at = after.wants.erase(at);
        } else {
            ++at;
        }
    }

    // The new file: the part and what is below it, as a tree of its own.
    prefab_path rootName = {};
    rootName.ids.push_back(rootId);
    view piece = after.subset(
      [&](u32 entry) {
          if (entry == top) {
              return rootName;
          }
          return in_copy(after.path(entry)) ? tail(after.path(entry), prefix.size()) : prefab_path{};
      },
      top
    );
    piece.root = top;
    piece.instance[top] = false;
    piece.markers[top] = assets::asset_id{};
    for (const auto &[entry, waits] : after.wants) {
        if (piece.has(entry) && waits.frame >= prefix.size() && in_copy(waits.place)) {
            waiting_part own = waits;
            own.place = tail(waits.place, prefix.size());
            own.frame = waits.frame - static_cast<u32>(prefix.size());
            piece.wants.emplace(entry, std::move(own));
        }
    }
    shown_file made = {};
    made.kind = prefab_file_kind::PREFAB;
    made.name = request.createdName;
    CONJURE_TRY_ASSIGN(comparison fileWork, compare_view(std::move(piece), made, oldLookup, registry, true));
    CONJURE_TRY_ASSIGN(prefab_file file, write_file(fileWork, made, registry));

    // The scene's text with the part as the first instance of the new prefab. What it said below the part is
    // said by the new file now.
    composer afterwards(files, registry);
    afterwards.replace(request.created, file);
    const row_map handed = hand.handed();
    const path_map rename = [&](const prefab_path &name) {
        return through_rows(handed, name);
    };
    std::vector<prefab_path> went = {};
    for (const prefab_path &name : scene.wentWithRemoved) {
        if (!name.starts_with(prefix) && !rename(name).starts_with(prefix)) {
            went.push_back(rename(name));
        }
    }
    if (!went.empty()) {
        // What went with a removed part that had its home below the part: nobody can name that part now, so it
        // is removed by itself from here on.
        shown_file bare = scene;
        bare.old = nullptr;
        CONJURE_TRY_ASSIGN(comparison pure, compare_view(shown, bare, oldLookup, registry, false));
        std::erase_if(went, [&](const prefab_path &name) {
            const u32 home = pure.base.resolve(name);
            return home != NO_PART && pure.base.parents[home] != NO_PART && pure.base.where(home).starts_with(prefix);
        });
    }
    prefab_file kept = {};
    if (scene.old != nullptr) {
        kept = renamed_file(*scene.old, rename);
        for (file_change &change : kept.changes) {
            if (change.part == prefix) {
                change.prefab.reset();
            }
        }
        std::erase_if(kept.changes, [&](const file_change &change) {
            return in_copy(change.part);
        });
    }
    std::vector<kept_switch> waiting(scene.switches.begin(), scene.switches.end());
    for (kept_switch &waits : waiting) {
        waits.part = rename(waits.part);
    }
    keep_waiting(kept, waiting, prefix, after);
    shown_file outer = scene;
    outer.old = scene.old != nullptr ? &kept : nullptr;
    outer.rows = held;
    outer.wentWithRemoved = went;
    outer.switches = waiting;
    CONJURE_TRY_ASSIGN(comparison work, compare_view(after, outer, afterwards.lookup(), registry, true));
    CONJURE_TRY_ASSIGN(prefab_file text, write_file(work, outer, registry));

    prefab_plan plan = {};
    plan.prefab = request.created;
    plan.file = std::move(file);
    plan.scene = std::move(text);
    for (u32 entry = 0; entry < after.count(); ++entry) {
        if (hand.gotOf[entry] != NO_PART) {
            plan.renamed.push_back({entry, after.path(entry), after.instance[entry] ? entry : after.copy_of(entry)});
        }
    }
    plan.rows = std::move(held);
    plan.wentWithRemoved = std::move(went);
    plan.stoppedWaiting = std::move(stopped);
    return plan;
}

namespace {

    /// <summary>
    /// The topmost parts in 'got' become the scene's own, and what belongs to them follows. The id of an own part
    /// is its guid, and an entity never changes its guid while it lives: so each is named by the guid it has, and
    /// the guids below a prefab that goes along stay the derived ones. Only a part without a guid, or with one
    /// that an own part of the scene already has, gets a new id.
    /// </summary>
    [[nodiscard]] core::result<void> hand_to_scene(
      handover &hand,
      const view &shown,
      const detail::plan_request &request
    ) {
        hand.scene = &shown;
        hand.copy = NO_PART;
        hand.prefix = {};
        std::set<core::uuid> used = {};
        for (u32 entry = 0; entry < shown.count(); ++entry) {
            if (shown.path(entry).size() == 1) {
                used.insert(shown.path(entry).ids[0]);
            }
        }
        for (const u32 top : hand.got) {
            core::uuid id = shown.guids[top];
            for (u32 round = 0; used.contains(id) || id == core::uuid{}; ++round) {
                if (!request.newId || round == LEAD_ROUNDS) {
                    return core::make_error(
                      scene_error::BAD_FORMAT,
                      "'{}': a part that becomes the scene's own has no guid of its own, and there is no new id for it",
                      request.scene.name
                    );
                }
                id = request.newId();
            }
            used.insert(id);
            hand.ids.emplace(top, id);
        }
        hand.mark();
        return core::result<void>::success();
    }

    /// <summary>
    /// A part does not wait for a place that the scene itself removes: it is where one sees it. True when a wait
    /// ended, and the text has to be compared again.
    /// </summary>
    [[nodiscard]] bool settle_waits(view &tree, const view &base, std::vector<u32> &stopped) {
        bool any = false;
        for (auto at = tree.wants.begin(); at != tree.wants.end();) {
            const waiting_part &waits = at->second;
            if (waits.frame == 0 && !tree.shows(waits.place) && base.shows(waits.place)) {
                stopped.push_back(at->first);
                at = tree.wants.erase(at);
                any = true;
            } else {
                ++at;
            }
        }
        return any;
    }

    /// <summary>
    /// The scene's text for 'tree', with the waits settled that the text itself ends.
    /// </summary>
    [[nodiscard]] core::result<prefab_file> settled_text(
      view &tree,
      const detail::shown_file &outer,
      const prefab_lookup &inner,
      const ecs::component_registry &registry,
      std::vector<u32> &stopped
    ) {
        CONJURE_TRY_ASSIGN(comparison work, compare_view(tree, outer, inner, registry, true));
        if (settle_waits(tree, work.base, stopped)) {
            CONJURE_TRY_ASSIGN(work, compare_view(tree, outer, inner, registry, true));
        }
        return write_file(work, outer, registry);
    }

    /// <summary>
    /// The scene's old text under the names its parts have now. A part that became the scene's own is named by
    /// its guid, so a row of "guids" for it has nothing left to say.
    /// </summary>
    [[nodiscard]] prefab_file text_for_scene(const prefab_file &old, const path_map &rename) {
        prefab_file kept = renamed_file(old, rename);
        std::erase_if(kept.guids, [](const listed_guid &row) {
            return row.part.size() < 2;
        });
        return kept;
    }

    [[nodiscard]] core::result<detail::prefab_plan> revert_one(
      const copy_change &one,
      prefab_file text,
      const view &shown,
      u32 copy,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        const auto &prefix = shown.path(copy);
        const auto ids = scene_component_ids::resolve(registry);
        const own_fields fields(registry, ids);
        prefab_path detached = {};
        const bool added = one.action == operation::ADD_PART;
        if (added) {
            const u32 part = shown.resolve(one.part);
            if (part == NO_PART || part == copy || !shown.is_below(part, copy) || one.part.size() != 1) {
                return inseparable(one);
            }
            detached = one.part;
        } else if (!one.part.starts_with(prefix)) {
            return inseparable(one);
        } else if (prefix.size() == 1 && root_value(one, prefix, fields)) {
            const auto original = inner.find ? inner.find(inner.user, shown.markers[copy]) : nullptr;
            if (!original || original->table.empty()) {
                return inseparable(one);
            }
            CONJURE_TRY_ASSIGN(const view defaults, view::make(*original, ids, text.name));
            file_instance source = {};
            root_fields(source, defaults, 0, ids, fields);
            const auto placed = std::ranges::find(text.instances, prefix.ids.front(), &file_instance::guid);
            if (placed == text.instances.end() || !take_root_value(*placed, source, one, fields)) {
                return inseparable(one);
            }
        } else {
            if (split_change(text, one, registry).says_nothing()) {
                return inseparable(one);
            }
            for (const copy_change &more : changes_below(one)) {
                if (!more.part.starts_with(prefix) || split_change(text, more, registry).says_nothing()) {
                    return inseparable(one);
                }
            }
            if (one.action == operation::MOVE_OUT) {
                const auto link = std::ranges::find(text.oldIds, one.part, &old_name::was);
                if (link == text.oldIds.end() || link->now.size() != 1 || !shown.shows(link->now)) {
                    return inseparable(one);
                }
                detached = link->now;
                text.oldIds.erase(link);
                text = renamed_file(text, [&](const prefab_path &path) {
                    return path.starts_with(detached) ? joined(one.part, tail(path, 1)) : path;
                });
            }
        }
        // What leaves the scene's own text: the part, and below an added one what came with it.
        const auto leaves = [&](const prefab_path &path) {
            return !detached.empty() && (added ? comes_along(one, path) : path.starts_with(detached));
        };
        if (!detached.empty()) {
            const auto entry = shown.resolve(detached);
            for (u32 below = 0; below < shown.count(); ++below) {
                const bool hangs = added ? shown.is_below(below, entry) : shown.parents[below] == entry;
                if (hangs && !leaves(shown.path(below))) {
                    return inseparable(one);
                }
            }
            const auto own = [&](const core::uuid &guid) {
                prefab_path path = {};
                path.ids.push_back(guid);
                return leaves(path);
            };
            std::erase_if(text.entities, [&](const file_entity &row) { return own(row.guid); });
            std::erase_if(text.instances, [&](const file_instance &row) { return own(row.guid); });
            std::erase_if(text.guids, [&](const listed_guid &row) { return leaves(row.part); });
            if (added) {
                std::erase_if(text.changes, [&](const file_change &row) { return leaves(row.part); });
                std::erase_if(text.oldIds, [&](const old_name &row) { return leaves(row.now); });
            }
        }
        // Refuse a dependent deletion, a fallback parent or a lost link before changing the document.
        std::vector<core::uuid> hidden = {};
        for (const joined_entry &row : shown.tree->table) {
            if (row.placeholder && row.path.size() == 1) {
                hidden.push_back(row.path.ids[0]);
            }
        }
        CONJURE_TRY(detail::check_copy_depth(text, inner, registry, hidden));
        CONJURE_TRY_ASSIGN(join_result again, join(text, inner, registry));
        CONJURE_TRY_ASSIGN(const view next, view::make(again.tree, ids, text.name));
        numbers common = {};
        for (u32 i = 0; i < shown.count(); ++i) {
            const auto &path = shown.path(i);
            if (added && leaves(path)) {
                continue;
            }
            const bool back = !detached.empty() && path.starts_with(detached);
            const auto led = back ? joined(one.part, tail(path, 1)) : path;
            const auto there = next.resolve(led);
            if (there == NO_PART || ((path != one.part || one.action == operation::MOVE) &&
                !same_part(shown, i, next, there, !back && path != one.part, fields, common, registry))) {
                return inseparable(one);
            }
        }
        if (!added && !next.shows(one.part)) {
            return inseparable(one);
        }
        detail::prefab_plan plan = {};
        plan.scene = std::move(text);
        plan.rows = plan.scene.oldIds;
        plan.wentWithRemoved = std::move(again.wentWithRemoved);
        return plan;
    }

    [[nodiscard]] bool says_nothing(const file_change &change) {
        return !change.removed && !change.place.has_value() && !change.prefab.has_value() &&
          change.components.root().size() == 0;
    }

    void finish_stopped(std::vector<u32> &stopped) {
        std::sort(stopped.begin(), stopped.end());
        stopped.erase(std::unique(stopped.begin(), stopped.end()), stopped.end());
    }
}

core::result<detail::prefab_plan> detail::plan_revert(
  const plan_request &request,
  const file_lookup &files,
  const ecs::component_registry &registry
) {
    const shown_file &scene = request.scene;
    if (scene.tree == nullptr || scene.kind != prefab_file_kind::SCENE) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': Revert needs the open scene", scene.name);
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    const own_fields fields(registry, ids);
    CONJURE_TRY_ASSIGN(view shown, view::make(*scene.tree, ids, scene.name));
    const u32 copy = request.part;
    if (copy >= shown.count() || !shown.instance[copy] || shown.markers[copy] == assets::asset_id{}) {
        return core::make_error(
          scene_error::NOT_A_PREFAB_INSTANCE,
          "'{}': Revert needs the root of a copy of a prefab",
          scene.name
        );
    }
    composer before(files, registry);
    const prefab_lookup oldLookup = request.shown.find != nullptr ? request.shown : before.lookup();
    if (oldLookup.find(oldLookup.user, shown.markers[copy]) == nullptr) {
        if (request.stoppedBy != nullptr) {
            *request.stoppedBy = shown.markers[copy];
        }
        return core::make_error(
          scene_error::PREFAB_NOT_LOADED,
          "'{}': the prefab of the copy is missing, so there is nothing to go back to",
          scene.name
        );
    }
    const prefab_path prefix = shown.path(copy);

    // The scene's text as it is today, old text first, and the prefabs' own tree below it.
    CONJURE_TRY_ASSIGN(comparison work, compare_view(shown, scene, oldLookup, registry, true));
    CONJURE_TRY_ASSIGN(prefab_file text, write_file(work, scene, registry));
    const view &base = work.base;
    const u32 baseCopy = base.resolve(prefix);
    if (baseCopy == NO_PART) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': the copy is no part of its scene's files", scene.name);
    }

    if (request.only) {
        return revert_one(*request.only, std::move(text), shown, copy, oldLookup, registry);
    }

    // What the scene added below the copy goes. What the prefabs hang below it comes home.
    std::set<core::uuid> gone = {};
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        if (entry != copy && shown.path(entry).size() == 1 && shown.is_below(entry, copy)) {
            gone.insert(shown.path(entry).ids[0]);
        }
    }
    std::set<prefab_path> home = {};
    for (u32 entry = 0; entry < base.count(); ++entry) {
        if (base.path(entry).size() > 1 && base.is_below(entry, baseCopy)) {
            home.insert(base.path(entry));
        }
    }
    // The second key: a copy the scene added below the copy stands in for one of the same prefab that is not
    // there and comes back, when each is the only one. What names a part of the added one from outside names
    // that part of the prefab's own from now on, and bring_scene_to_text keeps the entities by the same rule.
    struct stand_in {
        assets::asset_id prefab = {};
        u32 added = NO_PART;                                // in 'shown'
        u32 addedCount = 0;
        u32 back = NO_PART;                                 // in 'base'
        u32 backCount = 0;
    };
    std::vector<stand_in> standIns = {};
    const auto stand_in_of = [&](const assets::asset_id &prefab) -> stand_in & {
        for (stand_in &row : standIns) {
            if (row.prefab == prefab) {
                return row;
            }
        }
        standIns.push_back({.prefab = prefab});
        return standIns.back();
    };
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        if (entry != copy && shown.path(entry).size() == 1 && shown.is_below(entry, copy) && shown.instance[entry]
            && shown.markers[entry] != assets::asset_id{}) {
            stand_in &row = stand_in_of(shown.markers[entry]);
            row.added = entry;
            ++row.addedCount;
        }
    }
    for (u32 entry = 0; entry < base.count(); ++entry) {
        // The outermost ones that are not there: a copy inside one that comes back comes with it.
        const u32 above = entry < base.parents.size() ? base.parents[entry] : NO_PART;
        if (base.has(entry) && base.path(entry).size() > 1 && base.is_below(entry, baseCopy) && base.instance[entry]
            && base.markers[entry] != assets::asset_id{} && shown.resolve(base.path(entry)) == NO_PART
            && above != NO_PART && shown.resolve(base.path(above)) != NO_PART) {
            stand_in &row = stand_in_of(base.markers[entry]);
            row.back = entry;
            ++row.backCount;
        }
    }
    for (const stand_in &row : standIns) {
        if (row.addedCount != 1 || row.backCount != 1) {
            continue;
        }
        const prefab_path &from = shown.path(row.added);
        const prefab_path &to = base.path(row.back);
        for (file_reference &reference : text.references) {
            if (reference.part.starts_with(from)) {
                prefab_path led = to;
                led.ids.insert(led.ids.end(), reference.part.ids.begin() + 1, reference.part.ids.end());
                reference.part = std::move(led);
            }
        }
    }

    // A place in the copy, also one that is only waited for: a part that the scene added there and that is
    // not shown, or a part of the copy that is not there.
    const auto into = [&](const prefab_path &place) {
        if (place.empty()) {
            return false;
        }
        const u32 at = shown.resolve(place);
        if (at != NO_PART) {
            return shown.is_below(at, copy);
        }
        return gone.contains(place.ids[0]) || place.starts_with(prefix);
    };

    std::erase_if(text.entities, [&](const file_entity &entity) {
        return gone.contains(entity.guid);
    });
    std::erase_if(text.instances, [&](const file_instance &instance) {
        return gone.contains(instance.guid);
    });
    for (file_change &change : text.changes) {
        const prefab_path part = change.part;
        if (part == prefix) {
            // Name and transform stay, as does where the copy hangs and what it is a copy of.
            document kept = document::object();
            for (const auto [component, edit] : change.components.root().members()) {
                if (component == fields.name || component == fields.transform) {
                    kept.set(component, edit);
                }
            }
            change.components = std::move(kept);
        } else if (gone.contains(part.ids[0]) || home.contains(part) || part.starts_with(prefix)) {
            change = file_change{};
            change.part = part;
        } else if (change.place.has_value() && into(change.place->parent)) {
            change.place.reset();
        }
    }
    std::erase_if(text.changes, says_nothing);
    std::erase_if(text.guids, [&](const listed_guid &row) {
        return gone.contains(row.part.ids[0]);
    });
    // The copy's old names are its names again.
    const auto of_copy = [&](const old_name &row) {
        return row.was.starts_with(prefix);
    };
    std::erase_if(text.oldIds, of_copy);
    std::vector<old_name> held(scene.rows.begin(), scene.rows.end());
    std::erase_if(held, of_copy);

    // The parts that come back need room below the copy. A text that has none would show the copy as a missing
    // prefab once it is joined, so the step is refused here, where nothing has changed. A copy the scene shows as a
    // placeholder already is no news.
    std::vector<core::uuid> hidden = {};
    for (const joined_entry &row : scene.tree->table) {
        if (row.placeholder && row.path.size() == 1) {
            hidden.push_back(row.path.ids[0]);
        }
    }
    CONJURE_TRY(check_copy_depth(text, oldLookup, registry, hidden));

    // What went with a removed part is whatever the new text leaves gone.
    CONJURE_TRY_ASSIGN(join_result again, join(text, oldLookup, registry));
    prefab_plan plan = {};
    plan.scene = std::move(text);
    plan.rows = std::move(held);
    plan.wentWithRemoved = std::move(again.wentWithRemoved);
    return plan;
}

namespace {
    // Inspect the very join the writer compared. A source parent and a live parent may have
    // different entry numbers (or the same name). Only their paths establish identity.
    struct comparison_side {
        const view &tree;
        const own_fields &fields;
        std::vector<u32> positions = {};

        comparison_side(const view &from, const own_fields &keys) :
            tree(from), fields(keys), positions(from.count()) {
            const auto number = [&](const std::vector<u32> &siblings) {
                u32 place = 0;
                for (const u32 child : siblings) {
                    positions[child] = ++place;
                }
            };
            number(tree.roots);
            for (const auto &children : tree.children) {
                number(children);
            }
        }

        [[nodiscard]] std::string label(u32 entry) const {
            if (entry == NO_PART) {
                return "Scene";
            }
            const auto text = tree.components(entry)[fields.name]["value"].as_string();
            return text.empty() ? "Unnamed" : std::string(text);
        }

        [[nodiscard]] std::string hierarchy(u32 entry) const {
            std::string path = label(entry);
            if (entry != NO_PART) {
                for (u32 at = tree.parents[entry]; at != NO_PART; at = tree.parents[at]) {
                    path = label(at) + " / " + path;
                }
            }
            return path;
        }

        [[nodiscard]] std::optional<compared_part> side(
          u32 entry, numbers &table, const ecs::component_registry &registry
        ) const {
            if (entry == NO_PART) {
                return {};
            }
            const u32 parentEntry = tree.parents[entry];
            return compared_part{
              .name = label(entry),
              .hierarchy = hierarchy(entry),
              .parent = tree.parent_name(parentEntry),
              .parentName = label(parentEntry),
              .parentHierarchy = hierarchy(parentEntry),
              .prefab = tree.markers[entry],
              .position = positions[entry],
              .components = part_text(tree, entry, fields, false, table, registry)
            };
        }
    };

    /// <summary>
    /// The parts of the prefab that the text takes out of the copy, as entries of 'base'. One that was moved out is
    /// still somewhere, so it is none of them.
    /// </summary>
    [[nodiscard]] std::set<u32> removed_entries(const prefab_file &file, const view &base, const prefab_path &prefix) {
        std::set<prefab_path> moved = {};
        for (const old_name &row : file.oldIds) {
            if (!row.now.starts_with(prefix)) {
                moved.insert(row.was);
            }
        }
        std::set<u32> gone = {};
        for (const file_change &change : file.changes) {
            const u32 entry = change.removed && change.part.starts_with(prefix) && !moved.contains(change.part)
              ? base.resolve(change.part) : NO_PART;
            if (entry != NO_PART) {
                gone.insert(entry);
            }
        }
        return gone;
    }

    /// <summary>
    /// The topmost part above 'entry' that came or went together with it, 'entry' itself when none did.
    /// </summary>
    template <typename Together>
    [[nodiscard]] u32 top_of(const view &tree, u32 entry, const Together &together) {
        for (u32 above = tree.parents[entry]; above != NO_PART && together(above); above = tree.parents[above]) {
            entry = above;
        }
        return entry;
    }

    [[nodiscard]] core::status describe_comparison(
      copy_comparison &out,
      const comparison &work,
      u32 copy,
      const prefab_file &file,
      const prefab_lookup &inner,
      const ecs::component_registry &registry
    ) {
        const view &now = work.shown;
        const view &base = work.base;
        const own_fields fields(registry, work.ids);
        const comparison_side before(base, fields);
        const comparison_side after(now, fields);
        const prefab_path &prefix = now.path(copy);
        out.root = prefix;
        numbers common = {};
        const auto source = inner.find ? inner.find(inner.user, now.markers[copy]) : nullptr;
        if (!source || !source->archive || source->table.empty() ||
            std::any_of(source->table.begin(), source->table.end(), [](const joined_entry &part) {
                return part.placeholder;
            })) {
            return core::make_error(scene_error::PREFAB_NOT_LOADED, "The prefab or a prefab inside it is missing.");
        }
        const auto sourceName = detail::read_component<name>(*source->archive, 0, work.ids.name);
        out.sourceName = sourceName ? sourceName->value.to_string() : "Prefab";
        std::map<prefab_path, u32> moved = {};
        for (const old_name &row : file.oldIds) {
            if (row.was.starts_with(prefix) && !row.now.starts_with(prefix)) {
                moved.emplace(row.was, now.resolve(row.now));
            }
        }
        const auto is_added = [&](u32 entry) {
            return !now.path(entry).starts_with(prefix) && now.is_below(entry, copy);
        };
        std::map<u32, std::vector<prefab_path>> came = {};
        for (u32 entry = 0; entry < now.count(); ++entry) {
            const u32 top = is_added(entry) ? top_of(now, entry, is_added) : entry;
            if (top != entry && now.path(entry).size() == 1) {
                came[top].push_back(now.path(entry));
            }
        }
        for (u32 entry = 0; entry < now.count(); ++entry) {
            if (is_added(entry) && top_of(now, entry, is_added) == entry) {
                part_difference added = {};
                added.edit.part = now.path(entry);
                added.below = std::move(came[entry]);
                added.current = after.side(entry, common, registry);
                out.parts.push_back(std::move(added));
            }
        }
        const std::set<u32> gone = removed_entries(file, base, prefix);
        const auto is_gone = [&](u32 entry) {
            return gone.contains(entry);
        };
        std::map<u32, std::vector<prefab_path>> went = {};
        for (const u32 entry : gone) {
            if (const u32 top = top_of(base, entry, is_gone); top != entry) {
                went[top].push_back(base.path(entry));
            }
        }
        for (const file_change &change : file.changes) {
            if (!change.part.starts_with(prefix)) {
                continue;
            }
            const u32 was = change.removed ? base.resolve(change.part) : NO_PART;
            const bool removed = was != NO_PART && is_gone(was);
            if (removed && top_of(base, was, is_gone) != was) {
                continue;
            }
            part_difference item = {};
            item.edit = change;
            if (removed) {
                item.below = std::move(went[was]);
            }
            item.inherited = before.side(base.resolve(change.part), common, registry);
            item.current = after.side(now.resolve(change.part), common, registry);
            if (const auto found = moved.find(change.part); change.removed && found != moved.end()) {
                item.current = after.side(found->second, common, registry);
                item.movedOut = item.current.has_value();
            }
            out.parts.push_back(std::move(item));
        }

        // The bare scene already places its direct copies. Compare just those root fields
        // against the source itself. For an inner copy, use the enclosing prefab's values above.
        if (prefix.size() == 1) {
            CONJURE_TRY_ASSIGN(const view original, view::make(*source, work.ids, file.name));
            part_difference root = {};
            root.edit.part = prefix;
            numbers placementNumbers = {};
            root.inherited = comparison_side(original, fields).side(0, placementNumbers, registry);
            root.current = after.side(copy, placementNumbers, registry);
            const auto placement = [&](const compared_part &part) {
                document result = document::object();
                for (const auto *key : {&fields.name, &fields.transform}) {
                    if (const value item = part.components.root()[*key]; item.is_valid()) {
                        result.set(*key, item);
                    }
                }
                return result;
            };
            const document current = placement(*root.current);
            const document defaults = placement(*root.inherited);
            root.inherited->components = defaults;
            root.current->components = current;
            CONJURE_TRY_ASSIGN(
              root.edit.components, diff_part(current.root(), defaults.root(), document::object().root(), {}, registry)
            );
            if (root.edit.components.root().size() != 0) {
                out.parts.push_back(std::move(root));
            }
        }
        for (const auto &link : common.table(now)) {
            const auto &path = link.target.part;
            const u32 entry = now.resolve(path);
            const bool local = !path.starts_with(prefix) && (entry == NO_PART || !now.is_below(entry, copy));
            const auto title = entry == NO_PART ? path_text(path) : after.hierarchy(entry);
            out.links.push_back({link.number, path, title, local});
        }
        return core::status::success();
    }
}

core::result<u32> detail::count_changes(
  const shown_file &scene,
  u32 part,
  const prefab_lookup &inner,
  const ecs::component_registry &registry,
  copy_comparison *details
) {
    if (scene.tree == nullptr || scene.kind != prefab_file_kind::SCENE) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': changes are counted in the open scene", scene.name);
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    const own_fields fields(registry, ids);
    // One reading of the scene serves the comparison and the count.
    CONJURE_TRY_ASSIGN(comparison work, compare_tree(scene, inner, registry));
    const view &shown = work.shown;
    const view &base = work.base;
    const u32 copy = part;
    if (copy >= shown.count() || !shown.instance[copy] || shown.markers[copy] == assets::asset_id{}) {
        return core::make_error(
          scene_error::NOT_A_PREFAB_INSTANCE,
          "'{}': changes are counted for the root of a copy of a prefab",
          scene.name
        );
    }
    if (scene.tree->table[copy].placeholder) {
        if (details != nullptr) {
            return core::make_error(scene_error::PREFAB_NOT_LOADED, "The prefab is missing or could not be loaded.");
        }
        // Nothing of the prefab is shown, so nothing the text keeps for it can be seen.
        return 0U;
    }
    const prefab_path prefix = shown.path(copy);
    CONJURE_TRY_ASSIGN(const prefab_file text, write_file(work, scene, registry));

    if (details != nullptr) {
        CONJURE_TRY(describe_comparison(*details, work, copy, text, inner, registry));
    }

    // Every part the scene added below the copy: its own, a copy of a prefab, or a part of another copy that hangs
    // here. What came along below it is the same change.
    const auto is_added = [&](u32 entry) {
        return !shown.path(entry).starts_with(prefix) && shown.is_below(entry, copy);
    };
    u32 count = 0;
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        count += is_added(entry) && top_of(shown, entry, is_added) == entry ? 1U : 0U;
    }
    const std::set<u32> gone = removed_entries(text, base, prefix);
    const auto is_gone = [&](u32 entry) {
        return gone.contains(entry);
    };
    for (const file_change &change : text.changes) {
        if (!change.part.starts_with(prefix)) {
            continue;
        }
        // What the text keeps but cannot apply is not counted: nobody sees it.
        const u32 made = base.resolve(change.part);
        if (change.removed) {
            // A part the prefab no longer has is not missing from the copy, and what went with a part is the same
            // change as that part.
            count += made != NO_PART && top_of(base, made, is_gone) == made ? 1U : 0U;
            continue;
        }
        const u32 at = shown.resolve(change.part);
        if (at == NO_PART) {
            continue;
        }
        const value has = shown.components(at);
        const bool root = change.part == prefix;
        std::set<std::string_view> components = {};
        for (const auto [component, edit] : change.components.root().members()) {
            // A switch counts with its component: off and a changed value are one change.
            const bool flips = component.ends_with(":off");
            const std::string_view type = flips ? component.substr(0, component.size() - 4) : component;
            if (root && (type == fields.name || type == fields.transform)) {
                continue;
            }
            // A component that was taken away is seen where the prefab has it. Everything else is seen on the
            // part: a value or a switch of a component the part does not have waits there unseen.
            const bool applies = !flips && edit.contains("removed")
              ? made != NO_PART && base.components(made).contains(type)
              : has.contains(type);
            if (applies) {
                components.insert(type);
            }
        }
        count += static_cast<u32>(components.size());
        if (!root && change.place.has_value()) {
            ++count;
        }
        if (!root && change.prefab.has_value()) {
            ++count;
        }
    }
    return count;
}

core::result<detail::prefab_plan> detail::plan_unpack(
  const plan_request &request,
  const file_lookup &files,
  const ecs::component_registry &registry
) {
    const shown_file &scene = request.scene;
    if (scene.tree == nullptr) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': Unpack needs what the file shows", scene.name);
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    CONJURE_TRY_ASSIGN(view shown, view::make(*scene.tree, ids, scene.name));
    // The copies that were asked for. What a copy means for the text is said once for each of them.
    std::vector<u32> tops = {request.part};
    for (const u32 part : request.parts) {
        if (std::find(tops.begin(), tops.end(), part) == tops.end()) {
            tops.push_back(part);
        }
    }
    for (const u32 top : tops) {
        if (top >= shown.count() || !shown.instance[top] || shown.markers[top] == assets::asset_id{}) {
            return core::make_error(
              scene_error::NOT_A_PREFAB_INSTANCE,
              "'{}': Unpack needs the root of a copy of a prefab",
              scene.name
            );
        }
    }
    composer before(files, registry);
    const prefab_lookup oldLookup = request.shown.find != nullptr ? request.shown : before.lookup();
    const auto stopped_by = [&](const assets::asset_id &prefab) {
        if (request.stoppedBy != nullptr) {
            *request.stoppedBy = prefab;
        }
    };
    std::set<prefab_path> topsBefore = {};
    for (const u32 top : tops) {
        if (oldLookup.find(oldLookup.user, shown.markers[top]) == nullptr) {
            // What one sees is a placeholder: unpacking it would throw the copy's changes away.
            stopped_by(shown.markers[top]);
            return core::make_error(
              scene_error::PREFAB_NOT_LOADED,
              "'{}': the prefab of the copy is missing, so the copy cannot be unpacked",
              scene.name
            );
        }
        topsBefore.insert(shown.path(top));
    }
    // True when a name lies inside one of 'roots', which are names of copies.
    const auto inside_of = [](const std::set<prefab_path> &roots, const prefab_path &name) {
        for (usize length = 1; length < name.size(); ++length) {
            if (roots.contains(path_start(name, length))) {
                return true;
            }
        }
        return false;
    };
    // The nearest of the copies asked for that a name lies inside; null when it lies in none.
    const auto copy_around = [&](const prefab_path &name) -> const prefab_path * {
        for (usize length = name.size(); length > 1; --length) {
            const auto found = topsBefore.find(path_start(name, length - 1));
            if (found != topsBefore.end()) {
                return &*found;
            }
        }
        return nullptr;
    };
    const auto in_copies = [&](const prefab_path &name) {
        return copy_around(name) != nullptr;
    };
    const auto at_or_in_copies = [&](const prefab_path &name) {
        return topsBefore.contains(name) || in_copies(name);
    };
    const auto missing = [&](u32 entry) {
        return shown.instance[entry] && shown.markers[entry] != assets::asset_id{} &&
          oldLookup.find(oldLookup.user, shown.markers[entry]) == nullptr;
    };
    // The copies that are taken apart: those asked for, and for a recursive Unpack every copy inside them and
    // every copy that hangs below them. Each is unpacked as the copy itself is, so each needs its prefab.
    std::vector<u32> apart = tops;
    if (request.recursive) {
        for (u32 entry = 0; entry < shown.count(); ++entry) {
            const bool below = std::any_of(tops.begin(), tops.end(), [&](u32 top) {
                return entry != top && shown.is_below(entry, top);
            });
            if (!shown.instance[entry] || !below || std::find(tops.begin(), tops.end(), entry) != tops.end()) {
                continue;
            }
            if (missing(entry)) {
                stopped_by(shown.markers[entry]);
                return core::make_error(
                  scene_error::PREFAB_NOT_LOADED,
                  "'{}': the prefab of a copy inside the copy is missing, so the copy cannot be unpacked with all "
                  "that is in it",
                  scene.name
                );
            }
            apart.push_back(entry);
        }
    }
    std::set<prefab_path> apartBefore = {};
    for (const u32 root : apart) {
        apartBefore.insert(shown.path(root));
    }

    // While a prefab inside the copy is missing, nobody can read what a text says about its parts, so nobody
    // can make it the scene's: the copy's own file first, then every file around it, and the scene.
    for (const u32 top : tops) {
        const prefab_path &prefix = shown.path(top);
        const auto in_copy = [&](const prefab_path &name) {
            return name.size() > prefix.size() && name.starts_with(prefix);
        };
        struct source {
            prefab_path start = {};                        // the copy, as that text names it
            const std::vector<file_change> *changes = nullptr;
        };
        std::vector<source> sources = {};
        prefab_file today = {};
        bool anyMissing = false;
        bool holdsPrefabs = false;
        for (u32 entry = 0; entry < shown.count(); ++entry) {
            anyMissing = anyMissing || (entry != top && shown.is_below(entry, top) && missing(entry));
            holdsPrefabs = holdsPrefabs || (shown.instance[entry] && in_copy(shown.path(entry)));
        }
        if (anyMissing) {
            // Only now a file is read: a file says what it changes, and the tree does not show that for a prefab
            // that is missing. A file that holds no prefab changes none.
            const prefab_file *own = before.file(shown.markers[top]);
            if (own != nullptr) {
                sources.push_back({{}, &own->changes});
            } else if (holdsPrefabs) {
                stopped_by(shown.markers[top]);
                return core::make_error(
                  scene_error::PREFAB_NOT_LOADED,
                  "'{}': a prefab inside the copy is missing, and the copy's own file cannot be read, so nobody "
                  "knows what it changes there, and the copy cannot be unpacked",
                  scene.name
                );
            }
            for (usize length = prefix.size() - 1; length > 0; --length) {
                const u32 around = shown.resolve(path_start(prefix, length));
                const prefab_file *file = around != NO_PART && shown.instance[around] && shown.is_below(top, around) ?
                  before.file(shown.markers[around]) :
                  nullptr;
                if (file != nullptr) {
                    sources.push_back({tail(prefix, length), &file->changes});
                }
            }
            CONJURE_TRY_ASSIGN(comparison work, compare_view(shown, scene, oldLookup, registry, true));
            CONJURE_TRY_ASSIGN(today, write_file(work, scene, registry));
            sources.push_back({prefix, &today.changes});
        }
        for (const source &from : sources) {
            for (const file_change &change : *from.changes) {
                if (change.part.size() <= from.start.size() || !change.part.starts_with(from.start)) {
                    continue;
                }
                const prefab_path below = tail(change.part, from.start.size());
                for (usize length = 1; length <= below.size(); ++length) {
                    const u32 at = shown.resolve(joined(prefix, path_start(below, length)));
                    if (at == NO_PART) {
                        break;
                    }
                    if (missing(at) && (length < below.size() || change.components.root().size() != 0)) {
                        stopped_by(shown.markers[at]);
                        return core::make_error(
                          scene_error::PREFAB_NOT_LOADED,
                          "'{}': a prefab inside the copy is missing, and a file holds changes for its parts that "
                          "nobody can read without it, so the copy cannot be unpacked",
                          scene.name
                        );
                    }
                }
            }
        }
    }

    // Every part of the copy becomes the scene's own under a new id. A prefab inside stays connected, and its
    // parts keep their names below it, unless it is taken apart too: then its parts are handed over in the same
    // go, so that the scene is compared once however many copies there are.
    handover hand = {};
    for (u32 entry = 0; entry < shown.count(); ++entry) {
        const prefab_path &name = shown.path(entry);
        if (name.size() > 1 && apartBefore.contains(path_start(name, name.size() - 1))) {
            hand.got.push_back(entry);
        }
    }
    CONJURE_TRY(hand_to_scene(hand, shown, request));
    std::vector<old_name> held = rows_after(scene.rows, hand);
    view after = view_after(hand);
    for (const u32 root : apart) {
        after.instance[root] = false;
        after.markers[root] = assets::asset_id{};
    }

    // Waiting for a place in the copy ends, from whichever prefab around it the place is named: what one sees
    // counts. It goes on for a place inside a prefab that stays connected, when that prefab's own file gives
    // the place or the scene does.
    std::vector<u32> stopped = {};
    for (const auto &[entry, waits] : shown.wants) {
        bool ends = hand.gotOf[entry] == entry;
        if (!ends && request.recursive) {
            ends = inside_of(apartBefore, waits.place);    // no prefab in there stays connected
        } else if (const prefab_path *around = ends ? nullptr : copy_around(waits.place);
                   around != nullptr && waits.frame <= around->size()) {
            bool connected = false;
            for (const u32 part : hand.got) {
                connected = connected || (shown.instance[part] && waits.place.starts_with(shown.path(part)));
            }
            ends = waits.frame != 0 || !connected;
        }
        if (ends) {
            stopped.push_back(entry);
            after.wants.erase(entry);
        }
    }

    const row_map handed = hand.handed();
    const path_map rename = [&](const prefab_path &name) {
        return through_rows(handed, name);
    };
    // What went with a removed part: below the copy nobody can name it any more, and what a prefab around the
    // copy hung on a part of it is removed by itself from here on.
    std::vector<prefab_path> went = {};
    std::vector<prefab_path> asked = {};
    for (const prefab_path &name : scene.wentWithRemoved) {
        const prefab_path now = rename(name);
        if (at_or_in_copies(now) || inside_of(apartBefore, name)) {
            continue;
        }
        if (now != name) {
            went.push_back(now);
        } else {
            asked.push_back(name);
        }
    }
    if (!asked.empty()) {
        shown_file bare = scene;
        bare.old = nullptr;
        CONJURE_TRY_ASSIGN(comparison pure, compare_view(shown, bare, oldLookup, registry, false));
        for (const prefab_path &name : asked) {
            const u32 home = pure.base.resolve(name);
            const bool inCopy = home != NO_PART && pure.base.parents[home] != NO_PART &&
              at_or_in_copies(pure.base.where(home));
            if (!inCopy) {
                went.push_back(name);
            }
        }
    }
    prefab_file kept = {};
    if (scene.old != nullptr) {
        kept = text_for_scene(*scene.old, rename);
        for (file_change &change : kept.changes) {
            if (topsBefore.contains(change.part)) {
                change.prefab.reset();
            }
            if (change.place.has_value() && in_copies(change.place->parent)) {
                change.place.reset();
            }
        }
        std::erase_if(kept.changes, [&](const file_change &change) {
            return in_copies(change.part) || says_nothing(change);
        });
    }
    shown_file outer = scene;
    outer.old = scene.old != nullptr ? &kept : nullptr;
    outer.rows = held;
    outer.wentWithRemoved = went;
    CONJURE_TRY_ASSIGN(prefab_file text, settled_text(after, outer, oldLookup, registry, stopped));

    prefab_plan plan = {};
    plan.scene = std::move(text);
    for (u32 entry = 0; entry < after.count(); ++entry) {
        if (hand.gotOf[entry] == NO_PART && apartBefore.contains(shown.path(entry))) {
            plan.renamed.push_back({entry, after.path(entry), after.copy_of(entry)});
        } else if (hand.gotOf[entry] != NO_PART) {
            plan.renamed.push_back({entry, after.path(entry), after.instance[entry] ? entry : after.copy_of(entry)});
        }
    }
    plan.rows = std::move(held);
    plan.wentWithRemoved = std::move(went);
    finish_stopped(stopped);
    plan.stoppedWaiting = std::move(stopped);
    return plan;
}

core::result<detail::prefab_plan> detail::plan_take_out(
  const plan_request &request,
  const file_lookup &files,
  const ecs::component_registry &registry
) {
    const shown_file &scene = request.scene;
    if (scene.tree == nullptr || scene.kind != prefab_file_kind::SCENE) {
        return core::make_error(scene_error::BAD_FORMAT, "'{}': a part is taken out in the open scene", scene.name);
    }
    const scene_component_ids ids = scene_component_ids::resolve(registry);
    CONJURE_TRY_ASSIGN(view shown, view::make(*scene.tree, ids, scene.name));
    // Every part that was moved is looked at in the same go, so that the scene is compared once however many
    // parts left their copies.
    std::vector<u32> movedParts = {request.part};
    movedParts.insert(movedParts.end(), request.parts.begin(), request.parts.end());
    std::set<u32> leaving = {};
    std::vector<bool> inside(shown.count(), false);
    std::vector<u32> below = {};
    std::vector<u32> open = {};
    for (const u32 moved : movedParts) {
        if (moved >= shown.count()) {
            return core::make_error(
              scene_error::INVALID_ENTITY, "'{}': the part that was moved is not there", scene.name
            );
        }
        const u32 onto = request.lifting ? NO_PART : shown.parents[moved];
        below.clear();
        open.assign(1, moved);
        while (!open.empty()) {
            const u32 at = open.back();
            open.pop_back();
            inside[at] = true;
            below.push_back(at);
            open.insert(open.end(), shown.children[at].begin(), shown.children[at].end());
        }
        // A part leaves its copy when it hangs outside it now and the copy did not come along.
        for (const u32 entry : below) {
            const u32 copy = shown.copy_of(entry);
            if (copy != NO_PART && !inside[copy] && (onto == NO_PART || !shown.is_below(onto, copy))) {
                leaving.insert(entry);
            }
        }
        for (const u32 entry : below) {
            inside[entry] = false;
        }
    }
    handover hand = {};
    hand.got.assign(leaving.begin(), leaving.end());
    if (hand.got.empty()) {
        return prefab_plan{};
    }
    CONJURE_TRY(hand_to_scene(hand, shown, request));
    std::vector<old_name> held = rows_after(scene.rows, hand);
    view after = view_after(hand);

    // A part that left is where it is. What waits inside a prefab that left with it goes on waiting under the
    // new name: by that prefab's own word, and by the scene's from now on where a file around it gave the
    // place. A part elsewhere that such a file sends into it waits for the old name, which names nothing now.
    std::vector<u32> stopped = {};
    const std::vector<u32> nearest = hand.nearest_first();
    for (const auto &[entry, waits] : shown.wants) {
        if (hand.gotOf[entry] == entry) {
            stopped.push_back(entry);
            after.wants.erase(entry);
            continue;
        }
        for (const u32 part : nearest) {
            const prefab_path &was = shown.path(part);
            if (!waits.place.starts_with(was) || waits.frame >= was.size() || waits.frame == 0) {
                continue;
            }
            if (hand.gotOf[entry] != NO_PART) {
                after.wants.at(entry).frame = 0;
            } else {
                after.wants.at(entry) = waits;
            }
            break;
        }
    }

    composer before(files, registry);
    const prefab_lookup oldLookup = request.shown.find != nullptr ? request.shown : before.lookup();
    const row_map handed = hand.handed();
    const path_map rename = [&](const prefab_path &name) {
        return through_rows(handed, name);
    };
    std::vector<prefab_path> went = {};
    for (const prefab_path &name : scene.wentWithRemoved) {
        went.push_back(rename(name));
    }
    prefab_file kept = {};
    if (scene.old != nullptr) {
        kept = text_for_scene(*scene.old, rename);
    }
    shown_file outer = scene;
    outer.old = scene.old != nullptr ? &kept : nullptr;
    outer.rows = held;
    outer.wentWithRemoved = went;
    // A switch that waits on a part that leaves is said under the part's new name, as the old text is.
    std::vector<kept_switch> waiting(scene.switches.begin(), scene.switches.end());
    for (kept_switch &waits : waiting) {
        waits.part = rename(waits.part);
    }
    outer.switches = waiting;
    CONJURE_TRY_ASSIGN(prefab_file text, settled_text(after, outer, oldLookup, registry, stopped));

    prefab_plan plan = {};
    plan.scene = std::move(text);
    for (u32 entry = 0; entry < after.count(); ++entry) {
        if (hand.gotOf[entry] != NO_PART) {
            plan.renamed.push_back({entry, after.path(entry), after.instance[entry] ? entry : after.copy_of(entry)});
        }
    }
    plan.rows = std::move(held);
    plan.wentWithRemoved = std::move(went);
    finish_stopped(stopped);
    plan.stoppedWaiting = std::move(stopped);
    return plan;
}

core::result<prefab_file> conjure::scene::unpack_in_file(
  const prefab_file &file,
  std::span<const prefab_path> copies,
  const prefab_texts &texts,
  const prefab_lookup &prefabs,
  const ecs::component_registry &registry
) {
    if (file.version != NESTED_FORMAT_VERSION) {
        return core::make_error(
          scene_error::BAD_FORMAT,
          "'{}': the file is from before version {}, so it names no copy",
          file.name,
          NESTED_FORMAT_VERSION
        );
    }
    if (copies.empty()) {
        return prefab_file(file);
    }
    CONJURE_TRY_ASSIGN(const join_result joined, join(file, prefabs, registry));
    std::map<prefab_path, u32> entries = {};
    for (u32 entry = 0; entry < joined.tree.table.size(); ++entry) {
        entries.emplace(joined.tree.table[entry].path, entry);
    }
    std::vector<u32> parts = {};
    for (const prefab_path &copy : copies) {
        const auto found = entries.find(copy);
        if (found == entries.end()) {
            return core::make_error(
              scene_error::NOT_A_PREFAB_INSTANCE,
              "'{}': the file shows no copy at {}",
              file.name,
              path_text(copy)
            );
        }
        parts.push_back(found->second);
    }
    detail::plan_request request = {};
    request.scene.kind = file.kind;
    request.scene.name = file.name;
    request.scene.tree = &joined.tree;
    request.scene.wentWithRemoved = joined.wentWithRemoved;
    request.scene.old = &file;
    request.scene.rows = file.oldIds;
    request.scene.switches = joined.switches;
    request.part = parts.front();
    request.parts = std::span<const u32>(parts).subspan(1);
    request.shown = prefabs;
    request.newId = [] {
        return core::uuid::generate();
    };
    CONJURE_TRY_ASSIGN(detail::prefab_plan plan, detail::plan_unpack(request, texts, registry));
    plan.scene.name = file.name;
    return std::move(plan.scene);
}
