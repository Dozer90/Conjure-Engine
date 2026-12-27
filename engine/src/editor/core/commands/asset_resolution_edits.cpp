#include "editor/core/commands/asset_resolution.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "conjure/editor/editor_context.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_id.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

namespace conjure::editor::resolving {

    namespace {

        [[nodiscard]] core::error conflict(std::string_view owner) {
            return core::make_error(protocol_error_code::STALE_STATE,
              std::format("The reference in '{}' changed. Check it again.", owner));
        }

        // Each address was read from a specific supported field, never a search through arbitrary strings.
        [[nodiscard]] core::result<void> patch(
          std::string &source, const site &use, const choice &answer, bool file
        ) {
            std::string_view json = source;
            if (json.starts_with("\xEF\xBB\xBF")) {
                json.remove_prefix(3);
            }
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(json));
            const auto old = next.root().at_pointer(use.pointer);
            if (!old.is_string() || !use.reason.empty()) {
                return conflict(use.owner);
            }
            const bool clear = answer.action == "clear";
            if (use.kind == storage::PATH) {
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
            if (file) {
                CONJURE_TRY_ASSIGN(auto result, moving::splice_document(source, next, use.owner));
                source = std::move(result);
            } else {
                source = next.to_string();
            }
            return core::status::success();
        }

        // Leave indexes stable until all edits (including replacement or Move) have used their pointers.
        [[nodiscard]] core::result<void> compact_roots(moving::replacement &project) {
            std::string_view text = project.after;
            if (text.starts_with("\xEF\xBB\xBF")) {
                text.remove_prefix(3);
            }
            CONJURE_TRY_ASSIGN(auto next, core::json::document::parse(text));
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

        [[nodiscard]] core::result<std::string> current(editor_context &context, const component_change &change) {
            const auto &scene = context.scene();
            const auto entity = scene.find_guid(change.entity);
            const auto id = context.components().find(core::string_id(change.type));
            if (!id.is_valid() || !scene.world().is_alive(entity) || !scene.world().has_raw(entity, id)) {
                return conflict(change.type);
            }
            CONJURE_TRY_ASSIGN(const auto value, access::read_component(scene, entity, id));
            return value.to_string();
        }

        [[nodiscard]] core::result<void> write(
          editor_context &context, const component_change &change, bool undo, bool check
        ) {
            auto &scene = context.scene();
            const auto entity = scene.find_guid(change.entity);
            const auto id = context.components().find(core::string_id(change.type));
            CONJURE_TRY_ASSIGN(const auto value, core::json::document::parse(undo ? change.before : change.after));
            if (check) {
                CONJURE_TRY_ASSIGN(const auto now, current(context, change));
                if (now != (undo ? change.after : change.before)) {
                    return conflict(change.type);
                }
                return access::check_component(scene, entity, id, value.root());
            }
            return access::write_component(scene, entity, id, value.root());
        }

    }   // namespace

    core::result<void> collect_edits(editor_context &context, plan &work, history &saved) {
        saved.dirty = context.scene_dirty();
        saved.scene = context.scene_path();
        bool clearsRoot = false;
        saved.documents = std::move(work.moves.documents);
        std::erase_if(saved.documents, [&](const auto &entry) {
            return work.removed.contains("assets://" + entry.name);
        });
        for (const auto &[key, entry] : work.items) {
            if (!work.removed.contains(entry.path)) {
                continue;
            }
            for (const auto &use : entry.sites) {
                if (work.removed.contains(use.owner)) {
                    continue;
                }
                const auto &answer = work.choices.at(key);
                if (!use.entity.empty()) {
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
                    CONJURE_TRY(patch(part->after, use, answer, false));
                } else {
                    const auto name = use.owner == saved.root.projectFile ? std::string{} : use.owner.substr(9);
                    auto file = std::ranges::find(saved.documents, name, &moving::replacement::name);
                    if (file == saved.documents.end()) {
                        CONJURE_TRY_ASSIGN(auto source, moving::read_document(saved.root, name));
                        saved.documents.push_back({name, source, source});
                        file = std::prev(saved.documents.end());
                    }
                    if (core::hash::fnv1a64(file->before) != use.stamp) {
                        return conflict(use.owner);
                    }
                    CONJURE_TRY(patch(file->after, use, answer, true));
                    if (name.empty() && use.pointer.starts_with("/assets/always_include/") &&
                        answer.action == "clear") {
                        clearsRoot = true;
                    }
                }
            }
        }
        if (clearsRoot) {
            for (auto &file : saved.documents) {
                if (file.name.empty()) {
                    CONJURE_TRY(compact_roots(file));
                }
            }
        }
        return core::status::success();
    }

    core::result<void> apply_live(editor_context &context, const history &saved, bool undo) {
        if (saved.live.empty()) {
            return core::status::success();
        }
        if (!context.has_scene() || context.scene_path() != saved.scene) {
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
