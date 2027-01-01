#include "editor/core/sprite_choices.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/user_settings.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/log.h"
#include "conjure/engine/project.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"

#include <algorithm>
#include <format>
#include <set>

namespace conjure::editor {

    std::string sprite_choices::key(editor_context &context, core::uuid object, core::uuid picture) {
        const auto folder = context.project() ?
          context.project()->root_directory().generic_u8string() : std::u8string();
        std::string level = context.scene_path();
        const auto &scene = context.scene();
        const auto entity = scene.find_guid(object);
        const auto owner = scene.root_owner(scene.tree().root_of(entity));
        if (owner && owner->is_valid() && *owner != scene::SCENE_ID_AUTHORED) {
            if (const auto info = context.scene_manager().info(*owner)) {
                level = info->asset.is_null() ? info->path : info->asset.to_string();
            }
        }
        if (!level.empty() && context.asset_database() != nullptr) {
            if (const auto id = context.asset_database()->find_by_path(editor_context::normalise_scene_path(level))) {
                level = id->to_string();
            }
        }
        // Lengths distinguish names containing the separator. An unsaved object still has its own guid.
        return std::format("{}:{}{}:{}:{}:{}", folder.size(), std::string(folder.begin(), folder.end()),
          level.size(), level, object.to_string(), picture.to_string());
    }

    std::string_view sprite_choices::last(editor_context &context, core::uuid object, const std::string &key) {
        const auto &pending = context.play().mSpriteClips;
        if (const auto it = pending.find({object, key}); it != pending.end()) {
            return it->second;
        }
        const auto &clips = context.user_settings().spriteClips;
        const auto it = clips.find(key);
        return it == clips.end() ? std::string_view() : std::string_view(it->second);
    }

    void sprite_choices::remember(editor_context &context, const changes &edits) {
        if (edits.empty()) {
            return;
        }
        if (!context.play().is_editing()) {
            for (const auto &[address, name] : edits) {
                context.play().mSpriteClips[address] = name;
            }
            return;
        }
        const auto merge = [&edits](editor_user_settings &settings) {
            for (const auto &[address, name] : edits) {
                if (name.empty()) {
                    settings.spriteClips.erase(address.second);
                } else {
                    settings.spriteClips[address.second] = name;
                }
            }
        };
        merge(context.user_settings());
        if (context.keeps_column_widths() && !context.user_config_directory().empty()) {
            const auto saved = update_user_settings(context.user_config_directory(), merge);
            if (!saved.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Couldn't save Sprite clip choices. Kept for this session. {}",
                  saved.get_error().message());
            }
        }
    }

    void sprite_choices::finish(editor_context &context, const persist_capture &capture, const persist_report &report) {
        auto &pending = context.play().mSpriteClips;
        if (pending.empty()) {
            return;
        }
        // A speed, frame, or picture pin alone does not bring the choice back from Play.
        std::set<core::uuid> kept = {};
        for (const auto &one : capture.entries) {
            const auto &pin = one.entry;
            if (std::ranges::any_of(report.skipped, [&pin](const persist_skip &skip) {
                return skip.entity == pin.entity && skip.component == pin.component && skip.path == pin.path;
            })) {
                continue;
            }
            if (pin.scope == persist_scope::ENTITY) {
                for (const auto &member : one.members) {
                    kept.insert(member.guid);
                }
            } else if (pin.component == "conjure.renderer.sprite_animation" &&
              (pin.scope == persist_scope::COMPONENT || pin.pointer == "/clip")) {
                kept.insert(pin.entity);
            }
        }
        std::erase_if(pending, [&kept](const auto &item) { return !kept.contains(item.first.first); });
        remember(context, pending);
    }
}
