#include "editor/core/commands/model_base.h"

#include "editor/core/commands/command_support.h"

#include "conjure/core/json/writer.h"
#include "conjure/core/math/transform.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/serialization.h"
#include "conjure/scene/components.h"

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <type_traits>
#include <utility>

namespace conjure::editor::model_base {

    namespace json = core::json;
    using json::document;
    using json::value;
    using scene::file_entity;

    namespace {

        constexpr std::string_view TRANSFORM = "conjure.scene.local_transform";
        constexpr std::string_view NAME = "conjure.scene.name";
        constexpr std::array<std::string_view, 2> SHAPES = {
            "conjure.physics.mesh_collider", "conjure.physics.convex_collider"
        };

        [[nodiscard]] bool shape(std::string_view name) {
            return std::ranges::find(SHAPES, name) != SHAPES.end();
        }

        [[nodiscard]] bool has_shape(value components) {
            return std::ranges::any_of(SHAPES, [&](const auto name) { return components.contains(name); });
        }

        // Old values and applied values speak the same language as a copy's changes. The one special
        // case is a generated shape: a different collision setting can change its component type.
        [[nodiscard]] core::result<document> edits_of(
          const file_entity *part, const file_entity &base, const history &data, const ecs::component_registry &registry
        ) {
            if (part == nullptr) {
                return json::object({{"deleted", true}});
            }
            CONJURE_TRY_ASSIGN(auto edit, changes(*part, base, registry));
            const auto changed = edit.root()["components"];
            if (has_shape(changed) || data.noCollider.contains(part->guid) ||
              changed.contains("conjure.physics.mesh_collider:off") ||
              changed.contains("conjure.physics.convex_collider:off")) {
                auto shapes = document::object();
                for (const auto name : SHAPES) {
                    const auto item = part->components.root()[name];
                    if (item.is_valid()) {
                        shapes.set(name, item);
                    }
                }
                edit.set("shapes", shapes);
            }
            return edit;
        }

        // Count intersecting leaves, treating a list as one field. A change on both sides to the
        // same value is not a conflict. Removing or replacing a component counts once.
        [[nodiscard]] usize conflicts(value edits, value incoming) {
            usize count = 0;
            for (const auto [key, mine] : edits.members()) {
                const auto theirs = incoming[key];
                if (!theirs.is_valid() || mine == theirs) {
                    continue;
                }
                if (mine.is_object() && theirs.is_object()) {
                    count += conflicts(mine, theirs);
                } else {
                    ++count;
                }
            }
            return count;
        }

        [[nodiscard]] core::status apply(
          file_entity &next, const file_entity *base, const file_entity *part, value edit,
          const ecs::component_registry &registry, usize &count, std::set<core::uuid> &noCollider
        ) {
            document incoming = document::object();
            if (base != nullptr) {
                CONJURE_TRY_ASSIGN(incoming, changes(next, *base, registry));
            }
            const auto exported = incoming.root()["components"];
            const auto components = edit["components"];
            const auto shapes = edit["shapes"];
            const bool replace = shapes.is_object() && (!has_shape(next.components.root()) ||
              !has_shape(shapes) || std::ranges::any_of(SHAPES, [&](const auto name) {
                  return shapes.contains(name) != next.components.root().contains(name);
              }));
            document delta = document::from_value(edit);
            auto edits = document::object();
            for (const auto [name, change] : components.members()) {
                const auto model = exported[name];
                if (shape(name) && replace) {
                    continue;
                }
                if (model.is_valid() && change != model) {
                    if (change.contains("set") && model.contains("set")) {
                        count += conflicts(change["set"], model["set"]);
                    } else {
                        ++count;
                    }
                }
                // If the exporter dropped a changed component, keep the person's version as an addition.
                if (change.contains("set") && !next.components.root().contains(name)) {
                    const auto kept = part ? part->components.root()[name] : edit["fallback"][name];
                    if (!kept.is_valid()) {
                        return support::invalid_args("An edited component has no saved value");
                    }
                    edits.set(name, json::object({{"add", kept}}));
                } else {
                    edits.set(name, change);
                }
            }
            if (replace) {
                const auto fresh = next.components.root();
                if ((has_shape(exported) || base == nullptr) && (has_shape(shapes) || has_shape(fresh))) {
                    ++count;
                }
                for (const auto name : SHAPES) {
                    if (shapes.contains(name)) {
                        edits.set(name, json::object({{"add", shapes[name]}}));
                    } else if (fresh.contains(name)) {
                        edits.set(name, json::object({{"removed", true}}));
                    }
                }
                if (!has_shape(shapes) && !has_shape(fresh)) {
                    noCollider.insert(next.guid);
                }
            }
            delta.set("components", edits);
            if (edit.contains("place") && incoming.root().contains("place") &&
              edit["place"] != incoming.root()["place"]) {
                ++count;
            }
            return restore(next, delta.root(), registry);
        }

        // Read the new generator output in hierarchy order. Its only links are the self link and the
        // archive-local parent, so there are no nested copies or reference numbers to resolve.
        [[nodiscard]] core::result<std::vector<file_entity>> exported_parts(value file) {
            std::vector<file_entity> result = {};
            const auto entries = file["archive"]["entities"];
            result.reserve(entries.size());
            for (const auto entry : entries) {
                const auto components = entry["components"];
                const auto id = core::uuid::parse(components["conjure.scene.guid"]["value"].as_string());
                if (!id || id->is_null()) {
                    return support::invalid_args("A generated model part has no identity");
                }
                file_entity part = {};
                part.guid = *id;
                const auto parent = components["conjure.scene.parent"];
                if (!result.empty()) {
                    const auto above = parent["value"].as_u64(std::numeric_limits<u64>::max());
                    if (above >= result.size()) {
                        return support::invalid_args("A generated model part has no parent");
                    }
                    part.place.parent.ids.push_back(result[static_cast<usize>(above)].guid);
                    const auto sibling = static_cast<u32>(parent["siblingIndex"].as_u64());
                    part.place.order = (sibling + 1) * scene::ORDER_STEP;
                }
                for (const auto [name, item] : components.members()) {
                    if (name != "conjure.scene.guid" && name != "conjure.scene.parent" &&
                      name != "conjure.scene.prefab_link" && name != "conjure.scene.prefab_instance") {
                        part.components.set(name, item);
                    }
                }
                result.push_back(std::move(part));
            }
            return result;
        }

        struct location {
            core::uuid parent = {};
            value pose = {};
            bool added = false;
            bool moving = false;
            bool visiting = false;
            bool rooted = false;
        };

        using hierarchy = std::map<core::uuid, location>;

        [[nodiscard]] core::uuid parent_of(const scene::part_place &place) {
            return place.parent.empty() ? core::uuid{} : place.parent.ids.front();
        }

        [[nodiscard]] hierarchy locations(
          const scene::prefab_file &file, usize generated = std::numeric_limits<usize>::max()
        ) {
            hierarchy rows = {};
            for (usize index = 0; index < file.entities.size(); ++index) {
                const auto &part = file.entities[index];
                rows.emplace(part.guid, location{parent_of(part.place), part.components.root()[TRANSFORM],
                  index >= generated});
            }
            for (const auto &copy : file.instances) {
                rows.emplace(copy.guid, location{parent_of(copy.place), copy.transform.root(), true});
            }
            return rows;
        }

        struct model_parent_edit {
            usize index = 0;
            const scene::part_place *exported = nullptr;
            bool counted = false;
        };

        using parent_edits = std::map<core::uuid, model_parent_edit>;

        // If additions alone form a loop, skip ancestors that would take the object back into it.
        [[nodiscard]] core::uuid surviving_parent(
          const hierarchy &was, const hierarchy &current, core::uuid id, const core::uuid &root
        ) {
            for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
                const auto old = was.find(id);
                if (old == was.end()) {
                    break;
                }
                id = old->second.parent;
                auto at = current.find(id);
                for (u32 hop = 0; hop < scene::MAX_HIERARCHY_DEPTH && at != current.end(); ++hop) {
                    if (at->first == root) {
                        return id;
                    }
                    at = current.find(at->second.parent);
                }
            }
            return root;
        }

        // Walk parent links without recursion. Only change an edge in the loop itself, never a
        // perfectly good placement leading into it. A resolved chain is final for this merge.
        [[nodiscard]] core::status resolve_parent_loops(
          hierarchy &current, const hierarchy &was, scene::prefab_file &next,
          const parent_edits &edits, usize &conflictsFound
        ) {
            using step = hierarchy::iterator;
            const auto root = next.entities.front().guid;
            current.find(root)->second.rooted = true;
            std::vector<step> path = {};
            for (auto start = current.begin(); start != current.end(); ++start) {
                auto at = start;
                while (!at->second.rooted) {
                    if (!at->second.visiting) {
                        at->second.visiting = true;
                        path.push_back(at);
                        at = current.find(at->second.parent);
                        if (at == current.end()) {
                            return support::invalid_args("A model part has no surviving parent");
                        }
                        continue;
                    }
                    const auto first = std::ranges::find(path, at);
                    auto cut = path.end();
                    auto added = path.end();
                    const model_parent_edit *choice = nullptr;
                    for (auto edge = first; edge != path.end(); ++edge) {
                        auto &link = (*edge)->second;
                        const auto edit = edits.find((*edge)->first);
                        if (edit == edits.end()) {
                            if (link.added && (added == path.end() || link.moving)) {
                                added = edge;
                            }
                            continue;
                        }
                        const auto &saved = edit->second;
                        const auto parent = parent_of(*saved.exported);
                        if (link.parent == parent || !current.contains(parent)) {
                            continue;
                        }
                        // The export is in parent-first order. Break ties by that order, never by random ID.
                        if (!choice || saved.index < choice->index) {
                            choice = &saved;
                            cut = edge;
                        }
                    }
                    if (choice) {
                        next.entities[choice->index].place = *choice->exported;
                        (*cut)->second.parent = parent_of(*choice->exported);
                        (*cut)->second.moving = false;
                        if (!choice->counted) {
                            ++conflictsFound;
                        }
                    } else {
                        if (added == path.end()) {
                            return support::invalid_args("The model has no usable parent outside a loop");
                        }
                        cut = added;
                        auto &link = (*cut)->second;
                        link.parent = surviving_parent(was, current, (*cut)->first, root);
                        link.moving = true;
                        ++conflictsFound;
                    }
                    // The export's parent can itself lead to an edited edge. Check that chain too.
                    at = *cut;
                    for (auto edge = cut; edge != path.end(); ++edge) {
                        (*edge)->second.visiting = false;
                    }
                    path.erase(cut, path.end());
                }
                for (const auto &node : path) {
                    node->second.rooted = true;
                    node->second.visiting = false;
                }
                path.clear();
            }
            return {};
        }

        // As scene::set_parent(KEEP_WORLD), with the prefab root as the coordinate system. The old
        // and the new chain can differ even above the first surviving parent.
        [[nodiscard]] core::result<math::transform> relative_pose(
          const hierarchy &tree, core::uuid id, const ecs::component_info &info, const hierarchy *was = nullptr
        ) {
            math::transform result = {};
            for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH; ++depth) {
                const auto at = tree.find(id);
                if (at == tree.end()) {
                    return support::invalid_args("Cannot preserve a part's position without its parent");
                }
                if (at->second.parent.is_null()) {
                    return result;
                }
                if (was && at->second.moving) {
                    // This ancestor will keep its old pose relative to the root too.
                    CONJURE_TRY_ASSIGN(const auto pose, relative_pose(*was, id, info));
                    return pose * result;
                }
                if (at->second.pose.is_valid()) {
                    scene::local_transform local = {};
                    CONJURE_TRY(ecs::read_component_json(info, &local, at->second.pose));
                    result = local.to_transform() * result;
                }
                id = at->second.parent;
            }
            return support::invalid_args("The model's edited hierarchy is too deep");
        }

        [[nodiscard]] core::status move_children(
          const scene::prefab_file &before, scene::prefab_file &next, const ecs::component_registry &registry,
          const parent_edits &edits, usize generated, support::model_prefab_write &write
        ) {
            const auto was = locations(before);
            auto current = locations(next, generated);
            // Plan all parents before evaluating a single pose, including moves caused by a loss.
            for (auto &[id, where] : current) {
                auto &above = where.parent;
                if (above.is_null() || current.contains(above)) {
                    continue;
                }
                for (u32 depth = 0; depth < scene::MAX_HIERARCHY_DEPTH && !current.contains(above); ++depth) {
                    const auto row = was.find(above);
                    above = row == was.end() ? next.entities.front().guid : row->second.parent;
                }
                where.moving = true;
            }
            CONJURE_TRY(resolve_parent_loops(current, was, next, edits, write.conflicts));
            const auto &info = registry.info(scene::scene_component_ids::resolve(registry).localTransform);
            std::map<core::uuid, std::pair<core::uuid, document>> moves = {};
            for (const auto &[id, where] : current) {
                if (!where.moving) {
                    continue;
                }
                const auto above = where.parent;
                CONJURE_TRY_ASSIGN(const auto child, relative_pose(was, id, info));
                CONJURE_TRY_ASSIGN(const auto parent, relative_pose(current, above, info, &was));
                const auto local = scene::local_transform::from_transform(parent.inverse() * child);
                json::writer out = {};
                CONJURE_TRY(ecs::write_component_json(info, &local, out));
                CONJURE_TRY_ASSIGN(auto position, document::parse(out.finish()));
                moves.emplace(id, std::make_pair(above, std::move(position)));
            }
            const auto adjust = [&](auto &part, std::string_view name) {
                if (!part.place.after.empty() && !current.contains(part.place.after.ids.front())) {
                    part.place.after.ids.clear();
                }
                const auto at = moves.find(part.guid);
                if (at == moves.end()) {
                    return;
                }
                part.place.parent.ids = {at->second.first};
                part.place.after.ids.clear();
                write.moved.add(name, part.guid);
                if constexpr (std::is_same_v<std::remove_cvref_t<decltype(part)>, scene::file_instance>) {
                    part.transform = at->second.second;
                } else {
                    part.components.set(TRANSFORM, at->second.second);
                }
            };
            for (auto &part : next.entities) {
                adjust(part, part.components.root()[NAME]["value"].as_string());
            }
            for (auto &copy : next.instances) {
                adjust(copy, copy.name);
            }
            return {};
        }
    }

    core::result<document> lost_edit(
      const file_entity *part, const file_entity &base, const history &data, const ecs::component_registry &registry
    ) {
        CONJURE_TRY_ASSIGN(auto edit, edits_of(part, base, data, registry));
        if (part != nullptr) {
            // The component itself might not come back with the part. Keep enough to honour the edit then.
            auto fallback = document::object();
            for (const auto [name, change] : edit.root()["components"].members()) {
                if (change.contains("set")) {
                    fallback.set(name, part->components.root()[name]);
                }
            }
            if (fallback.root().size() != 0) {
                edit.set("fallback", fallback);
            }
        }
        return edit;
    }

    core::status merge(
      document &file, history &data, const ecs::component_registry &registry,
      support::model_prefab_write &write
    ) {
        CONJURE_TRY_ASSIGN(auto fresh, exported_parts(file.root()));
        std::map<core::uuid, const file_entity *> base = {};
        std::map<core::uuid, const file_entity *> applied = {};
        for (const auto &part : data.original) {
            base.emplace(part.guid, &part);
        }
        for (const auto &part : data.applied.entities) {
            applied.emplace(part.guid, &part);
        }
        scene::prefab_file next = {};
        next.name = data.applied.name;
        next.entities.reserve(fresh.size());
        std::vector<std::pair<usize, const scene::part_place *>> returning = {};
        parent_edits edits = {};
        std::set<core::uuid> hidden = {};
        std::set<core::uuid> noCollider = {};
        for (const auto &part : fresh) {
            const auto old = base.find(part.guid);
            const auto now = applied.find(part.guid);
            const auto back = data.returned.find(part.guid);
            if ((old != base.end() && now == applied.end()) ||
              (back != data.returned.end() && back->second.root()["deleted"].as_bool()) ||
              (hidden.contains(parent_of(part.place)) && now == applied.end())) {
                hidden.insert(part.guid);
                continue;
            }
            auto &entity = next.entities.emplace_back(part);
            if (old != base.end()) {
                const auto &original = *old->second;
                if (original.place == now->second->place && original.components.root() == now->second->components.root()
                  && !data.noCollider.contains(original.guid)) {
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto edit, edits_of(now->second, original, data, registry));
                CONJURE_TRY(apply(entity, &original, now->second, edit.root(), registry, write.conflicts, noCollider));
            } else if (back != data.returned.end()) {
                const auto edit = back->second.root();
                if (edit.contains("place")) {
                    returning.emplace_back(next.entities.size() - 1, &part.place);
                }
                CONJURE_TRY(apply(entity, nullptr, nullptr, edit, registry, write.conflicts, noCollider));
            }
            if (parent_of(entity.place) != parent_of(part.place)) {
                // apply already counted a placement changed differently on both sides.
                const bool counted = old != base.end() && old->second->place != part.place;
                edits.emplace(part.guid, model_parent_edit{next.entities.size() - 1, &part.place, counted});
            }
        }
        if (next.entities.empty() || next.entities.front().guid != fresh.front().guid) {
            return support::invalid_args("Cannot remove the model's root");
        }
        const auto generated = next.entities.size();
        for (const auto &part : data.applied.entities) {
            if (!base.contains(part.guid)) {
                next.entities.push_back(part);
            }
        }
        next.instances = data.applied.instances;
        next.changes = std::move(data.applied.changes);
        next.references = std::move(data.applied.references);
        next.oldIds = std::move(data.applied.oldIds);
        // A returning part has no previous pose in this file. Its old parent can have gone away
        // in an earlier Apply, even when this export loses nothing. Keep the other edits either way.
        if (!returning.empty()) {
            const auto present = locations(next);
            for (const auto &[index, exported] : returning) {
                auto &place = next.entities[index].place;
                if (!present.contains(parent_of(place))) {
                    place = *exported;
                }
            }
        }
        if (!edits.empty() || (write.lost.count != 0 && (next.entities.size() > 1 || !next.instances.empty()))) {
            CONJURE_TRY(move_children(data.applied, next, registry, edits, generated, write));
        }
        data.applied = std::move(next);
        data.original = std::move(fresh);
        data.noCollider = std::move(noCollider);
        CONJURE_TRY_ASSIGN(write.text, scene::write_prefab_file(data.applied));
        CONJURE_TRY_ASSIGN(file, document::parse(write.text));
        return {};
    }

}
