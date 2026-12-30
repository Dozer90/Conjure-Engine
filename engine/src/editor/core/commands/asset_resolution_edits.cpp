#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "conjure/editor/editor_context.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/scene/scene.h"
#include "conjure/ui/ui_registry.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace conjure::editor::resolving {

    namespace {

        [[nodiscard]] core::error conflict(std::string_view owner) {
            return core::make_error(protocol_error_code::STALE_STATE,
              std::format("The reference in '{}' changed. Check it again.", owner));
        }

        [[nodiscard]] std::string_view without_mark(std::string_view text) {
            return text.starts_with("\xEF\xBB\xBF") ? text.substr(3) : text;
        }

        // Each address was read from a specific supported field, never a search through arbitrary strings.
        [[nodiscard]] core::result<void> patch(core::json::document &next, const site &use, const choice &answer) {
            const auto old = next.root().at_pointer(use.pointer);
            if (!old.is_string() || !use.reason.empty()) {
                return conflict(use.owner);
            }
            const bool clear = answer.action == "clear";
            if (clear && use.kind == storage::REQUIRED_PATH) {
                return conflict(use.owner);
            }
            if (use.kind == storage::PATH || use.kind == storage::REQUIRED_PATH) {
                std::string_view path = answer.destination;
                if (!clear && !old.as_string().starts_with("assets://")) {
                    path.remove_prefix(9);
                }
                if (!next.set_pointer(use.pointer, path)) {
                    return conflict(use.owner);
                }
            } else if (clear && use.kind == storage::ASSET) {
                if (!next.set_pointer(use.pointer, nullptr)) {
                    return conflict(use.owner);
                }
            } else if (!next.set_pointer(use.pointer, clear ? "" : answer.to)) {
                return conflict(use.owner);
            }
            return core::status::success();
        }

        // Leave indexes stable until all edits (including replacement or Move) have used their pointers.
        [[nodiscard]] core::result<void> compact_roots(moving::replacement &project) {
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(without_mark(project.after)));
            const auto paths = next.root()["assets"]["always_include"];
            auto kept = core::json::document::array();
            for (const auto path : paths) {
                if (!path.is_string() || !path.as_string().empty()) {
                    kept.push_back(path);
                }
            }
            if (kept.root().size() != paths.size()) {
                if (!next.set_pointer("/assets/always_include", kept)) {
                    return conflict("assets.always_include");
                }
                CONJURE_TRY_ASSIGN(auto result, moving::splice_document(project.after, next, "assets.always_include"));
                project.after = std::move(result);
            }
            return core::status::success();
        }

        // A registration needs its document, and one without a path makes the whole registry unreadable. So a
        // cleared registration leaves the file. Only the space between its values can change with it.
        [[nodiscard]] core::result<void> compact_registry(moving::replacement &registry) {
            const auto text = without_mark(registry.after);
            CONJURE_TRY_ASSIGN(const auto patched, core::json::document::parse(text));
            std::vector<ui::ui_diagnostic> problems = {};
            auto listed = ui::parse_registry_document(without_mark(registry.before), problems, registry.name);
            const auto entries = patched.root()["instances"];
            if (!listed.has_value() || listed.value().instances.size() != entries.size()) {
                return support::invalid_args(std::format("Repair {} before clearing its references.", registry.name));
            }
            ui::registry_document kept = {};
            kept.startScreen = listed->startScreen;
            usize index = 0;
            for (const auto entry : entries) {
                auto &item = listed.value().instances[index++];
                item.asset = entry["asset"].as_string();
                if (!item.asset.empty()) {
                    kept.instances.push_back(std::move(item));
                } else if (item.name == kept.startScreen) {
                    kept.startScreen.clear();
                }
            }
            registry.after.replace(registry.after.size() - text.size(), text.size(), ui::write_registry_document(kept));
            return core::status::success();
        }

        // Without their prefab, its instances become ordinary entities, as prefab.unpack makes them. An instance of
        // another prefab inside keeps its links.
        [[nodiscard]] core::result<void> unpack(moving::replacement &file, const std::set<usize> &instances) {
            constexpr std::string_view INSTANCE = "conjure.scene.prefab_instance";
            const auto text = without_mark(file.after);
            const auto body = core::str::trim_right(text);
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(text));
            std::vector<core::json::value> entities = {};
            std::multimap<u64, usize> children = {};
            for (const auto entity : next.root()["archive"]["entities"]) {
                const auto components = entity["components"];
                const auto parent = components["conjure.scene.parent"]["value"];
                if (parent.is_integer()) {
                    children.emplace(parent.as_u64(), entities.size());
                }
                entities.push_back(components);
            }
            std::vector<usize> pending(instances.begin(), instances.end());
            std::set<usize> done = {};
            while (!pending.empty()) {
                const auto index = pending.back();
                pending.pop_back();
                if (!done.insert(index).second) {
                    continue;
                }
                if (index >= entities.size()) {
                    return conflict(file.name);
                }
                auto components = core::json::document::from_value(entities[index]);
                (void) components.erase(INSTANCE);
                (void) components.erase("conjure.scene.prefab_link");
                if (!next.replace(entities[index], components)) {
                    return conflict(file.name);
                }
                const auto [first, last] = children.equal_range(index);
                for (auto child = first; child != last; ++child) {
                    if (!entities[child->second].contains(INSTANCE)) {
                        pending.push_back(child->second);
                    }
                }
            }
            // The engine writes these files on one line. Someone may have laid them out by hand.
            const bool pretty = body.find('\n') != std::string_view::npos;
            file.after.replace(file.after.size() - text.size(), body.size(), next.to_string(pretty));
            return core::status::success();
        }

        [[nodiscard]] core::result<usize> entity_index(const site &use) {
            constexpr std::string_view ENTITIES = "/archive/entities/";
            usize index = 0;
            const auto pointer = std::string_view(use.pointer);
            if (!pointer.starts_with(ENTITIES)) {
                return conflict(use.owner);
            }
            const auto digits = pointer.substr(ENTITIES.size());
            const auto read = std::from_chars(digits.data(), digits.data() + digits.size(), index);
            if (read.ec != std::errc{}) {
                return conflict(use.owner);
            }
            return index;
        }

        // The places in one file, each with what to do there.
        using file_uses = std::vector<std::pair<const site *, const choice *>>;

        // A scene can name the same file at thousands of places. It is parsed and written once for all of them.
        [[nodiscard]] core::result<void> patch_file(moving::replacement &file, const file_uses &uses) {
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(without_mark(file.after)));
            const auto stamp = core::hash::fnv1a64(file.before);
            std::set<usize> instances = {};
            bool changes = false;
            bool clears = false;
            bool clearsRoot = false;
            for (const auto &[use, answer] : uses) {
                if (stamp != use->stamp) {
                    return conflict(use->owner);
                }
                if (use->kind == storage::INSTANCE) {
                    CONJURE_TRY_ASSIGN(const auto index, entity_index(*use));
                    instances.insert(index);
                    continue;
                }
                CONJURE_TRY(patch(next, *use, *answer));
                changes = true;
                if (answer->action == "clear") {
                    clears = true;
                    clearsRoot = clearsRoot || use->pointer.starts_with("/assets/always_include/");
                }
            }
            if (changes) {
                const auto &owner = uses.front().first->owner;
                CONJURE_TRY_ASSIGN(auto result, moving::splice_document(file.after, next, owner));
                file.after = std::move(result);
            }
            if (clearsRoot && file.name.empty()) {
                CONJURE_TRY(compact_roots(file));
            }
            if (clears && core::str::iends_with(file.name, ".uiregistry.json")) {
                CONJURE_TRY(compact_registry(file));
            }
            return instances.empty() ? core::status::success() : unpack(file, instances);
        }

        // The component's saved form, or empty when the entity has none.
        [[nodiscard]] core::result<std::string> current(editor_context &context, const component_change &change) {
            const auto &scene = context.scene();
            const auto entity = scene.find_guid(change.entity);
            const auto id = context.components().find(core::string_id(change.type));
            if (!id.is_valid() || !scene.world().is_alive(entity)) {
                return conflict(change.type);
            }
            if (!scene.world().has_raw(entity, id)) {
                return std::string{};
            }
            CONJURE_TRY_ASSIGN(const auto value, access::read_component(scene, entity, id));
            return value.to_string();
        }

        // The same as unpack() above, for an instance in the open scene.
        [[nodiscard]] core::result<void> unpack_live(editor_context &context, const site &use, history &saved) {
            const auto &scene = context.scene();
            const auto &ids = scene.ids();
            const auto guid = core::uuid::parse(use.entity);
            const auto root = guid ? scene.find_guid(*guid) : ecs::NULL_ENTITY;
            if (!scene.world().is_alive(root)) {
                return conflict(use.owner);
            }
            std::vector<ecs::entity> members = {};
            scene.tree().collect_subtree(root, members);
            for (usize index = 0; index < members.size();) {
                const auto member = members[index];
                if (member != root && scene.world().has_raw(member, ids.prefabInstance)) {
                    index += scene.tree().subtree_size(member);
                    continue;
                }
                ++index;
                for (const auto id : {ids.prefabLink, ids.prefabInstance}) {
                    if (!scene.world().has_raw(member, id)) {
                        continue;
                    }
                    const auto owner = scene.guid_of(member);
                    if (!owner) {
                        return conflict(use.owner);
                    }
                    component_change change = {.entity = *owner};
                    change.type = access::component_name(context.components(), id);
                    CONJURE_TRY_ASSIGN(change.before, current(context, change));
                    saved.live.push_back(std::move(change));
                }
            }
            return core::status::success();
        }

        [[nodiscard]] core::result<void> write(
          editor_context &context, const component_change &change, bool undo, bool check
        ) {
            auto &scene = context.scene();
            const auto entity = scene.find_guid(change.entity);
            const auto id = context.components().find(core::string_id(change.type));
            const auto &from = undo ? change.after : change.before;
            const auto &to = undo ? change.before : change.after;
            if (check) {
                CONJURE_TRY_ASSIGN(const auto now, current(context, change));
                if (now != from) {
                    return conflict(change.type);
                }
            }
            if (to.empty()) {
                return check ? core::status::success() : access::remove_component(scene, entity, id);
            }
            CONJURE_TRY_ASSIGN(const auto value, core::json::document::parse(to));
            if (from.empty()) {
                return check ? core::status::success() : access::add_component(scene, entity, id, value.root());
            }
            return check ? access::check_component(scene, entity, id, value.root()) :
              access::write_component(scene, entity, id, value.root());
        }

    }   // namespace

    core::result<void> collect_edits(editor_context &context, plan &work, history &saved) {
        saved.dirty = context.scene_dirty();
        saved.scene = context.scene_path();
        std::map<std::string, file_uses> files = {};
        saved.documents = std::move(work.moves.documents);
        std::erase_if(saved.documents, [&](const auto &entry) {
            return work.removed.contains("assets://" + entry.name);
        });
        for (const auto &[key, entry] : work.items) {
            if (!work.removed.contains(entry.path)) {
                continue;
            }
            for (const auto &use : entry.sites) {
                // A place that can't be cleared got past preview() only with force. It stays as a dead link.
                if (work.removed.contains(use.owner) || !use.reason.empty()) {
                    continue;
                }
                if (use.kind == storage::INHERITED) {
                    saved.inherited.insert(use.owner.substr(9));
                    continue;
                }
                const auto &answer = work.choices.at(key);
                // Remove Anyway forgets the missing asset. An empty widget path would break the document.
                if (entry.missing && use.kind == storage::REQUIRED_PATH && answer.action == "clear") {
                    continue;
                }
                if (!use.entity.empty() && use.kind == storage::INSTANCE) {
                    CONJURE_TRY(unpack_live(context, use, saved));
                } else if (!use.entity.empty()) {
                    const auto guid = core::uuid::parse(use.entity);
                    if (!guid || guid->is_null()) {
                        return conflict(use.owner);
                    }
                    auto part = std::ranges::find_if(saved.live, [&](const component_change &change) {
                        return change.entity == *guid && change.type == use.component;
                    });
                    if (part == saved.live.end()) {
                        auto &change = saved.live.emplace_back();
                        change.entity = *guid;
                        change.type = use.component;
                        CONJURE_TRY_ASSIGN(change.before, current(context, change));
                        change.after = change.before;
                        part = std::prev(saved.live.end());
                    }
                    CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(part->after));
                    CONJURE_TRY(patch(next, use, answer));
                    part->after = next.to_string();
                } else {
                    const auto name = use.owner == saved.root.projectFile ? std::string{} : use.owner.substr(9);
                    files[name].emplace_back(&use, &answer);
                }
            }
        }
        for (const auto &[name, uses] : files) {
            auto file = std::ranges::find(saved.documents, name, &moving::replacement::name);
            if (file == saved.documents.end()) {
                CONJURE_TRY_ASSIGN(auto source, moving::read_document(saved.root, name));
                saved.documents.push_back({name, source, source});
                file = std::prev(saved.documents.end());
            }
            CONJURE_TRY(patch_file(*file, uses));
        }
        return core::status::success();
    }

    core::result<void> apply_live(editor_context &context, const history &saved, bool undo) {
        if (saved.live.empty()) {
            return core::status::success();
        }
        // A save under another name keeps the history. The entities below tell whether it is still that scene.
        if (!context.has_scene()) {
            return conflict(saved.scene);
        }
        for (const auto &change : saved.live) {
            CONJURE_TRY(write(context, change, undo, true));
        }
        for (usize index = 0; index < saved.live.size(); ++index) {
            const auto result = write(context, saved.live[index], undo, false);
            if (!result.has_value()) {
                while (index > 0) {
                    CONJURE_TRY(write(context, saved.live[--index], !undo, false));
                }
                return result.get_error();
            }
        }
        return core::status::success();
    }

}   // namespace conjure::editor::resolving
