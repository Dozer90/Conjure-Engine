#include "editor/core/object_commands.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/prefab_view.h"
#include "editor/core/view_placement.h"

#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/math/transform.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <unordered_set>
#include <utility>

namespace conjure::editor::objects {
    namespace {
        using scene::prefab_path;
        using core::uuid;
        using support::invalid_args;

        // Keep every override of an included instance, even those waiting for a part missing from today's prefab.
        void trim(
          scene::prefab_file_snapshot &snapshot,
          const std::set<uuid> &members,
          const std::set<uuid> &roots,
          const ecs::component_registry &registry
        ) {
            auto &file = snapshot.file;
            file.settings = core::json::document::object();
            file.guids.clear();
            const auto travels = [&](const prefab_path &path) {
                return !path.empty() && members.contains(path.ids.front());
            };
            const auto outside = [&](auto &entry) {
                return !members.contains(entry.guid);
            };
            std::erase_if(file.entities, outside);
            std::erase_if(file.instances, outside);
            std::erase_if(file.changes, [&](const auto &change) { return !travels(change.part); });
            std::erase_if(file.oldIds, [&](const auto &row) { return !travels(row.was) || !travels(row.now); });
            const auto keep_place = [&](scene::part_place &place, bool root) {
                if (root) {
                    place = {};
                } else if (!travels(place.after)) {
                    place.after = {};
                }
            };
            for (auto &entry : file.entities) {
                keep_place(entry.place, roots.contains(entry.guid));
            }
            for (auto &entry : file.instances) {
                keep_place(entry.place, roots.contains(entry.guid));
            }
            for (auto &entry : file.changes) {
                if (entry.place && !travels(entry.place->parent)) {
                    entry.place.reset();
                } else if (entry.place) {
                    keep_place(*entry.place, false);
                }
            }
            // An external reference crosses the clipboard by live guid alone. Keeping its old prefab path could
            // silently bind it to a newly inherited part when the prefab changes.
            std::map<prefab_path, uuid> names = {};
            for (const auto &name : snapshot.names) {
                names.emplace(name.part, name.guid);
            }
            std::set<u32> used = {};
            scene::map_file_links(file, registry, [&](const auto &, u32 number, std::string_view) {
                used.insert(number);
                return number;
            });
            std::erase_if(file.references, [&](const auto &ref) { return !used.contains(ref.number); });
            for (auto &ref : file.references) {
                if (!travels(ref.part)) {
                    const auto found = names.find(ref.part);
                    if (found != names.end()) {
                        ref.part.ids.assign(1, found->second);
                    }
                }
            }
        }

        using renamed = std::map<uuid, uuid>;
        using locations = std::map<uuid, prefab_path>;

        bool translate(prefab_path &part, const renamed &names) {
            if (part.empty()) {
                return false;
            }
            const auto found = names.find(part.ids.front());
            if (found == names.end()) {
                return false;
            }
            part.ids.front() = found->second;
            return true;
        }

        // Reference numbers are local to the scene text. Only the component remappers and saved field markers
        // say which numbers to translate. Two roots may point at each other, so name the entire forest first.
        void reconnect(
          editor_context &context,
          group &objects,
          const renamed &names,
          const locations &there,
          scene::prefab_file &target,
          insertion &added
        ) {
            std::set<u32> taken = {};
            for (const auto &row : target.references) {
                taken.insert(row.number);
            }
            std::map<u32, u32> numbers = {};
            u32 next = scene::FIRST_REFERENCE_NUMBER;
            for (auto &ref : objects.file.references) {
                if (!translate(ref.part, names)) {
                    if (objects.source != context.scene_token() || ref.part.size() != 1) {
                        continue;
                    }
                    const auto found = there.find(ref.part.ids.front());
                    if (found == there.end()) {
                        continue;
                    }
                    ref.part = found->second;
                }
                while (taken.contains(next)) {
                    ++next;
                }
                numbers.emplace(ref.number, next);
                target.references.push_back({next++, std::move(ref.part)});
            }
            scene::map_file_links(objects.file, context.components(), [&](
              const prefab_path &part, u32 number, std::string_view field
            ) -> std::optional<u32> {
                const auto found = numbers.find(number);
                if (found != numbers.end()) {
                    return found->second;
                }
                added.warnings.push_back(std::format(
                  "Object {}. {} was cleared because the linked object is outside this paste.",
                  part.ids.back().to_string(), field
                ));
                return std::nullopt;
            });
        }

        struct destination {
            scene::part_place tail = {};
            math::mat4 above{1.0f};
        };

        using places = std::map<prefab_path, scene::part_place *>;

        // A placed part follows a natural child or sorts with its fellow additions. Continue that same run.
        [[nodiscard]] destination end_of(
          const scene::scene &source, uuid parent, const locations &there, const places &placed
        ) {
            destination out = {};
            const auto under = source.find_guid(parent);
            ecs::entity lastChild = {};
            if (!under.is_null()) {
                out.tail.parent = there.find(parent)->second;
                out.above = view_placement::world_matrix(source, under).value_or(math::mat4(1.0f));
                const auto siblings = source.tree().children_of(under);
                if (!siblings.empty()) {
                    lastChild = siblings.back();
                }
            } else if (!source.roots().empty()) {
                lastChild = source.roots().back().entity;
            }
            if (!lastChild.is_null()) {
                const auto id = source.guid_of(lastChild);
                if (id && there.contains(*id)) {
                    const auto &last = there.find(*id)->second;
                    const auto known = placed.find(last);
                    if (known != placed.end()) {
                        out.tail.after = known->second->after;
                        out.tail.order = known->second->order;
                    } else {
                        out.tail.after = last;
                    }
                }
            }
            return out;
        }

        [[nodiscard]] bool same(const math::mat4 &a, const math::mat4 &b) {
            for (int column = 0; column < 4; ++column) {
                for (int row = 0; row < 4; ++row) {
                    const auto scale = std::max(1.0f, std::abs(b[column][row]));
                    if (!(std::abs(a[column][row] - b[column][row]) <= 1.0e-4f * scale)) {
                        return false;
                    }
                }
            }
            return true;
        }

        struct editable {
            scene::part_place *place = nullptr;
            scene::file_entity *entity = nullptr;
            scene::file_instance *instance = nullptr;
        };

        void fit_root(
          const root_pose &pose, const math::vec3 &offset, destination &under, editable entry, bool &approximate
        ) {
            ++under.tail.order;
            *entry.place = under.tail;
            const auto local = local_at(pose, offset, under.above, approximate);
            if (!local) {
                return;
            }
            const auto value = support::transform_json(*local);
            if (entry.entity) {
                entry.entity->components.set("conjure.scene.local_transform", value);
            } else {
                entry.instance->transform = value;
            }
        }

        template <class T>
        void append(std::vector<T> &to, std::vector<T> &from) {
            to.insert(to.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end()));
        }
    }

    std::optional<math::transform> local_at(
      const root_pose &pose, const math::vec3 &offset, const math::mat4 &above, bool &approximate
    ) {
        if (offset == math::vec3(0.0f) && pose.above == above) {
            return std::nullopt;
        }
        auto world = pose.world;
        world[3] += math::vec4(offset, 0.0f);
        const auto determinant = glm::determinant(above);
        const auto local = std::abs(determinant) > 1.0e-12f ? glm::inverse(above) * world : world;
        const auto transform = math::transform::from_matrix(local);
        approximate |= !same(above * transform.to_matrix(), world);
        return transform;
    }

    bool available(editor_context &context) {
        return context.has_scene() && !context.safe_mode() && (!context.viewed_prefab() || context.editing_prefab()) &&
          (!context.host() || !context.host()->has_pending_project_open()) && support::steps_go_by_text(context);
    }

    core::result<group> capture(editor_context &context, std::span<const ecs::entity> entities) {
        if (!available(context)) {
            return invalid_args("Copy objects in an open, editable scene.");
        }
        auto &source = context.scene();
        const auto top = support::outermost(source, entities);
        const std::unordered_set<ecs::entity> requested(top.begin(), top.end());
        std::vector<ecs::entity> ordered = {};
        scene::scene_serializer::collect_hierarchy_order(source, ordered);
        std::erase_if(ordered, [&](ecs::entity entity) { return !requested.contains(entity); });
        if (ordered.empty() || ordered.size() != requested.size()) {
            return invalid_args("Select objects in this scene first.");
        }

        group out = {};
        out.source = context.scene_token();
        out.copy = uuid::generate();
        std::set<uuid> roots = {};
        std::set<uuid> members = {};
        for (const auto root : ordered) {
            auto &pose = out.roots.emplace_back();
            const auto above = source.tree().parent_of(root);
            pose.id = source.guid_of(root).value_or(uuid{});
            pose.parent = source.guid_of(above).value_or(uuid{});
            pose.world = view_placement::world_matrix(source, root).value_or(math::mat4(1.0f));
            pose.above = view_placement::world_matrix(source, above).value_or(math::mat4(1.0f));
            roots.insert(pose.id);
            source.tree().for_each_in_subtree(root, [&](ecs::entity member) {
                members.insert(source.guid_of(member).value_or(uuid{}));
            });
        }
        CONJURE_TRY_ASSIGN(auto snapshot, scene::snapshot_scene(
          source, *context.kept_scene_text(), scene::published_prefabs(context.assets()), ordered
        ));
        trim(snapshot, members, roots, context.components());
        if (snapshot.detached) {
            CONJURE_LOG_INFO(LOG_EDITOR, "A copied part without its prefab will paste as an ordinary object.");
        }
        out.file = std::move(snapshot.file);
        return out;
    }

    core::result<insertion> insert(
      editor_context &context,
      group &objects,
      const placement &where,
      scene::prefab_file_snapshot &destinationScene
    ) {
        insertion added = {};
        auto &target = destinationScene.file;
        auto &file = objects.file;
        locations there = {};
        for (const auto &name : destinationScene.names) {
            there.emplace(name.guid, name.part);
        }
        places placed = {};
        for (auto &entry : target.entities) {
            placed.emplace(prefab_path{{entry.guid}}, &entry.place);
        }
        for (auto &entry : target.instances) {
            placed.emplace(prefab_path{{entry.guid}}, &entry.place);
        }
        for (auto &entry : target.changes) {
            if (entry.place) {
                placed.emplace(entry.part, &*entry.place);
            }
        }

        renamed names = {};
        std::map<uuid, editable> entries = {};
        std::set<uuid> issued = {};
        const auto fresh = [&](uuid old) {
            auto id = uuid::generate();
            while (there.contains(id) || !issued.insert(id).second) {
                id = uuid::generate();
            }
            names.emplace(old, id);
            return id;
        };
        for (auto &entry : file.entities) {
            entries.emplace(entry.guid, editable{&entry.place, &entry, nullptr});
            entry.guid = fresh(entry.guid);
        }
        for (auto &entry : file.instances) {
            entries.emplace(entry.guid, editable{&entry.place, nullptr, &entry});
            entry.guid = fresh(entry.guid);
        }
        const auto locate = [&](scene::part_place &place) {
            if (!translate(place.after, names)) {
                place.after = {};
            }
            return place.parent.empty() || translate(place.parent, names);
        };
        for (auto &[id, entry] : entries) {
            if (!locate(*entry.place)) {
                return invalid_args("A copied child is missing its parent.");
            }
        }
        for (auto &entry : file.changes) {
            if (!translate(entry.part, names) || (entry.place && !locate(*entry.place))) {
                return invalid_args("A prefab change does not belong to the copied objects.");
            }
        }
        for (auto &row : file.oldIds) {
            if (!translate(row.was, names) || !translate(row.now, names)) {
                return invalid_args("An old part name does not belong to the copied objects.");
            }
        }

        const auto offset = where.position ? *where.position - math::vec3(objects.roots.front().world[3]) :
          math::vec3(0.0f);
        std::map<uuid, destination> destinations = {};
        bool approximate = false;
        for (const auto &pose : objects.roots) {
            auto parent = uuid{};
            if (where.parent) {
                parent = *where.parent;
                if (!parent.is_null() && !there.contains(parent)) {
                    return invalid_args("The object to paste under is no longer in this scene.");
                }
            } else if (!where.position && objects.source == context.scene_token() && there.contains(pose.parent)) {
                parent = pose.parent;
            }
            if (const auto *draft = context.editing_prefab(); draft && parent.is_null()) {
                parent = context.scene().guid_of(draft->root).value();
            }
            auto [at, start] = destinations.try_emplace(parent);
            if (start) {
                at->second = end_of(context.scene(), parent, there, placed);
            }
            const auto entry = entries.find(pose.id);
            if (entry == entries.end() || at->second.tail.order == std::numeric_limits<u32>::max()) {
                return invalid_args("The scene cannot place the pasted objects in order.");
            }
            fit_root(pose, offset, at->second, entry->second, approximate);
            added.roots.push_back(names.find(pose.id)->second);
        }
        if (approximate) {
            added.warnings.emplace_back("The parent scale changed the pose. The nearest transform was used.");
        }

        added.assets = scene::file_asset_ids(file, context.components());
        reconnect(context, objects, names, there, target, added);
        append(target.entities, file.entities);
        append(target.instances, file.instances);
        append(target.changes, file.changes);
        append(target.oldIds, file.oldIds);
        return added;
    }
}
