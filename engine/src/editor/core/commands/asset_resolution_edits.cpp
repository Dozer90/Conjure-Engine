#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/model_base.h"
#include "editor/core/commands/prefab_files.h"
#include "editor/core/component_access.h"
#include "conjure/editor/editor_context.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/ui/ui_registry.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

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
            std::vector<conjure::ui::ui_diagnostic> problems = {};
            auto listed = conjure::ui::parse_registry_document(without_mark(registry.before), problems, registry.name);
            const auto entries = patched.root()["instances"];
            if (!listed.has_value() || listed.value().instances.size() != entries.size()) {
                return support::invalid_args(std::format("Repair {} before clearing its references.", registry.name));
            }
            conjure::ui::registry_document kept = {};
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
            const auto written = conjure::ui::write_registry_document(kept);
            registry.after.replace(registry.after.size() - text.size(), text.size(), written);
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

        // A text that names the prefabs in it (scene::prefab_file) is changed at its places and written by the one
        // writer of such texts. A copy of a prefab that goes is taken apart as prefab.unpack takes it apart, for
        // which the text is joined: with the prefabs as they are published, and the open scene's own text with the
        // prefabs its copies show.
        [[nodiscard]] core::result<std::string> patch_nested(
          editor_context &context, core::json::document &next, const file_uses &uses, u64 stamp,
          std::string_view name, bool openScene
        ) {
            std::map<std::string_view, assets::asset_id> wanted = {};
            for (const auto &[use, answer] : uses) {
                if (stamp != use->stamp) {
                    return conflict(use->owner);
                }
                if (use->kind != storage::INSTANCE) {
                    CONJURE_TRY(patch(next, *use, *answer));
                    continue;
                }
                const auto [entry, added] = wanted.emplace(use->pointer, use->expectedPrefab);
                if (!added && entry->second != use->expectedPrefab) {
                    return conflict(use->owner);
                }
            }
            // The reader orders instances and combines changes on a part. Only its final rows have the
            // indices unpack expects. Check the prefab as well as the path before passing those indices on.
            std::vector<support::text_copy> copies = {};
            if (!wanted.empty()) {
                const auto read = scene::read_prefab_file(next.root(), name);
                if (!read.has_value()) {
                    return support::wrap(read.get_error());
                }
                const auto &file = read.value();
                for (usize index = 0; index < file.instances.size(); ++index) {
                    const auto &row = file.instances[index];
                    const auto found = wanted.find("/instances/" + row.guid.to_string());
                    if (found != wanted.end() && found->second == row.prefab) {
                        copies.push_back({false, index});
                    }
                }
                for (usize index = 0; index < file.changes.size(); ++index) {
                    const auto &row = file.changes[index];
                    if (!row.prefab.has_value()) {
                        continue;
                    }
                    std::string address = "/changes";
                    for (const auto &part : row.part.ids) {
                        address += "/" + part.to_string();
                    }
                    const auto found = wanted.find(address);
                    if (found != wanted.end() && found->second == *row.prefab) {
                        copies.push_back({true, index});
                    }
                }
                if (copies.size() != wanted.size()) {
                    return conflict(name);
                }
            }
            return support::nested_text_after(context, next.root(), name, copies, openScene);
        }

        // A scene can name the same file at thousands of places. It is parsed and written once for all of them.
        [[nodiscard]] core::result<void> patch_file(
          editor_context &context, moving::replacement &file, const file_uses &uses
        ) {
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(without_mark(file.after)));
            const auto stamp = core::hash::fnv1a64(file.before);
            if (scene::read_file_version(next.root()).value_or(0) == scene::NESTED_FORMAT_VERSION) {
                const auto text = without_mark(file.after);
                CONJURE_TRY_ASSIGN(const auto written, patch_nested(context, next, uses, stamp, file.name, false));
                file.after.replace(file.after.size() - text.size(), text.size(), written);
                return core::status::success();
            }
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
                    if (id == ids.prefabLink) {
                        const auto *link = scene.world().get<scene::prefab_link>(member);
                        change.prefabOwner = support::saved_prefab_owner(scene, link->owner);
                    }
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
            const auto owner = change.prefabOwner ? support::restored_prefab_owner(scene, entity, change.prefabOwner) :
              std::optional(ecs::NULL_ENTITY);
            // Undo leaves a broken tie absent. Its Redo has nothing to remove, but the original
            // deletion still removes the invalid link and any intervening edit still conflicts.
            if (!owner && !undo && id.is_valid() && scene.contains(entity) && !scene.world().has_raw(entity, id)) {
                return core::status::success();
            }
            if (check) {
                CONJURE_TRY_ASSIGN(const auto now, current(context, change));
                if (now != from) {
                    return conflict(change.type);
                }
            }
            if (undo && !owner) {
                return core::status::success();
            }
            if (to.empty()) {
                return check ? core::status::success() : access::remove_component(scene, entity, id);
            }
            CONJURE_TRY_ASSIGN(const auto value, core::json::document::parse(to));
            if (from.empty()) {
                if (!check) {
                    CONJURE_TRY(access::add_component(scene, entity, id, value.root()));
                    if (id == scene.ids().prefabLink) {
                        scene.world().get<scene::prefab_link>(entity)->owner = *owner;
                    }
                }
                return core::status::success();
            }
            return check ? access::check_component(scene, entity, id, value.root()) :
              access::write_component(scene, entity, id, value.root());
        }

    }   // namespace

    core::result<void> collect_edits(editor_context &context, plan &work, history &saved) {
        saved.dirty = context.scene_dirty();
        saved.scene = context.scene_path();
        std::map<std::string, file_uses> files = {};
        file_uses inText = {};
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
                if (use.text) {
                    inText.emplace_back(&use, &answer);
                } else if (!use.entity.empty() && use.kind == storage::INSTANCE) {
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
            CONJURE_TRY(patch_file(context, *file, uses));
            if (core::str::iends_with(name, ".prefab.json")) {
                const auto id = context.asset_database()->find_by_path("assets://" + name);
                if (id) {
                    CONJURE_TRY(model_base::record_edit(context, *id, file->before, file->after));
                }
            }
        }
        // A copy in the open scene follows its prefab's file. The step takes the scene along at once, so its Undo
        // puts back what following changed in the scene's text, too.
        const bool prefabs = std::ranges::any_of(saved.documents, [](const auto &document) {
            return core::str::iends_with(document.name, ".prefab.json");
        });
        saved.inText = !inText.empty();
        saved.byText = support::steps_go_by_text(context) && (saved.inText || prefabs);
        if (saved.byText) {
            CONJURE_TRY_ASSIGN(saved.textBefore, context.write_scene());
            saved.textAfter = saved.textBefore;
        }
        if (saved.byText && saved.inText) {
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(saved.textBefore));
            const auto stamp = core::hash::fnv1a64(saved.textBefore);
            CONJURE_TRY_ASSIGN(
              saved.textAfter, patch_nested(context, next, inText, stamp, context.scene().name(), true)
            );
        }
        return core::status::success();
    }

    namespace {

        constexpr std::string_view STEP = "asset.delete";

        // The prefabs a run wrote, or brought back, are read again before the scene's text is joined with them.
        [[nodiscard]] core::result<void> read_prefabs_again(editor_context &context, const history &saved) {
            const auto &database = *context.asset_database();
            std::vector<assets::asset_id> ids = {};
            const auto take = [&](const std::string &path) {
                const auto id = core::str::iends_with(path, ".prefab.json") ? database.find_by_path(path) :
                  std::nullopt;
                if (id && std::ranges::find(ids, *id) == ids.end()) {
                    ids.push_back(*id);
                }
            };
            for (const auto &document : saved.documents) {
                take("assets://" + document.name);
            }
            for (const auto &name : saved.names) {
                take(name);     // one that the step removed is there again after an Undo
            }
            CONJURE_TRY(filing::import_files(context, ids));
            filing::wait_for_prefabs(context);
            return core::status::success();
        }
    }

    core::result<void> bring_text(editor_context &context, history &saved, std::shared_ptr<entity_links> *links) {
        const auto before = std::move(saved.textBefore);
        const auto wanted = std::move(saved.textAfter);
        saved.textBefore.clear();
        saved.textAfter.clear();
        // A scene the step closes has nowhere to go along to.
        saved.byText = saved.byText && !saved.closeScene;
        if (!saved.byText) {
            return core::status::success();
        }
        // Whether the scene has something to save was settled with the files, and stays so.
        CONJURE_TRY(read_prefabs_again(context, saved));
        CONJURE_TRY_ASSIGN(const auto asked, support::scene_text_rows(before, wanted));
        CONJURE_TRY(
          support::bring_scene_rows(context, asked.root(), STEP, links, support::text_versions::TODAY)
        );
        CONJURE_TRY_ASSIGN(const auto now, context.write_scene());
        CONJURE_TRY_ASSIGN(saved.rows, support::scene_text_rows(before, now));
        saved.rowsBytes = saved.rows.to_string().size();
        return core::status::success();
    }

    core::result<void> check_rows(editor_context &context, const history &saved) {
        // A save under another name keeps the history. The rows tell whether it is still that scene.
        if (saved.byText && !support::steps_go_by_text(context)) {
            return conflict(saved.scene);
        }
        return core::status::success();
    }

    core::result<void> bring_rows(editor_context &context, const history &saved, bool undo) {
        if (!saved.byText) {
            return core::status::success();
        }
        CONJURE_TRY(read_prefabs_again(context, saved));
        const auto rows = undo ? support::turned_rows(saved.rows.root()) :
          core::json::document::from_value(saved.rows.root());
        CONJURE_TRY(
          support::bring_scene_rows(context, rows.root(), STEP, nullptr, support::text_versions::TODAY)
        );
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
