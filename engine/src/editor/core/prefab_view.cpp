#include "editor/core/prefab_view.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/screenshot_service.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/engine/application.h"
#include "conjure/engine/project.h"
#include "conjure/platform/window.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/transform_system.h"

#include <algorithm>
#include <format>
#include <span>
#include <utility>

namespace conjure::editor {

    prefab_view::prefab_view(editor_context &context) :
        world(context.components()),
        scene(world, context.assets()),
      options(context.user_settings()) {
        assets.attach(context.assets(), context.asset_database());
    }

    prefab_view::~prefab_view() {}

    void prefab_view::focus(ecs::entity entity) {
        math::aabb bounds = support::subtree_bounds_or_boxes(scene, entity).bounds;
        if (bounds.is_valid()) {
            camera.focus(bounds);
        }
    }

    bool support::blocked_in_prefab(
      const command_registry &registry,
      std::string_view name,
      const core::json::value &args
    ) {
        const auto *command = registry.find(name);
        if (!command || has_flag(command->flags, command_flags::READ_ONLY)) {
            return false;
        }
        if (name == "editor.batch") {
            // Check every child before the first runs, even in a non-atomic batch.
            for (const auto child : args["commands"]) {
                const auto *part = registry.find(child["cmd"].as_string());
                if (!part || !has_flag(part->flags, command_flags::READ_ONLY)) {
                    return true;
                }
            }
            return false;
        }
        // File edits can also close the level, repair references, or replace Undo entries. Camera,
        // selection, project switches, and history actions need protection even without MUTATES.
        return has_flag(command->flags, command_flags::MUTATES) ||
          has_flag(command->flags, command_flags::REQUIRES_SCENE) ||
          name.starts_with("scene.") || name.starts_with("history.") || name.starts_with("view.") ||
          name == "editor.begin_transaction" || name == "editor.end_transaction" || name == "editor.exec_file" ||
          name == "editor.preferences.set" || name == "editor.layout.reset" || name == "editor.quit" ||
          name == "project.open" || name == "project.close" || name == "script.compile" || name == "script.reload" ||
          name == "module.build";
    }

    core::result<void> editor_context::open_prefab(const assets::asset_id &id) {
        if (!play().is_editing()) {
            return support::not_available("Stop Play before opening a prefab.");
        }
        if (is_dragging() || scene_flying() || undo().has_transaction(0) || mImports.has_waiting_action() ||
          dispatcher().pending_count(0) != 0 ||
          (mHost && mHost->has_pending_project_open())) {
            return support::not_available("Finish the current action before opening a prefab.");
        }
        for (const auto &view : mPrefabViews) {
            if (view->id == id) {
                return support::invalid_args(std::format("{} is already open. Use Back to return to it.", view->name));
            }
        }
        const auto *database = asset_database();
        if (database == nullptr) {
            return support::not_available("Open a project first.");
        }
        const auto record = database->find(id);
        constexpr std::string_view SUFFIX = ".prefab.json";
        if (!record || !core::str::iends_with(record->relativePath, SUFFIX) ||
          support::presence_of(*this, id) != support::source_presence::THERE) {
            return support::invalid_args("The prefab is missing. Restore its file and try again.");
        }

        // Finish the entire read before changing the foreground document. Instantiate the joined archive
        // directly so the source has no enclosing instance and the copies inside keep their own links.
        CONJURE_TRY_ASSIGN(const auto archive, support::prefab_source(*this, id));
        auto view = std::make_shared<prefab_view>(*this);
        view->id = id;
        const std::string &file = record->relativePath;
        const usize slash = file.find_last_of('/');
        const usize start = slash == std::string::npos ? 0 : slash + 1;
        view->name = file.substr(start, file.size() - start - SUFFIX.size());
        const auto meta = database->read_meta(id);
        if (meta.has_value()) {
            view->fromModel = meta.value().unknown.root()["modelPrefab"]["prefab"].as_string() == id.to_string();
        }
        const std::string_view parent = viewed_prefab() ? std::string_view(viewed_prefab()->path) :
          has_scene() ? scene_title() : std::string_view{};
        view->path = parent.empty() ? view->name : std::format("{} / {}", parent, view->name);
        view->scene.set_name(view->name);
        CONJURE_TRY_ASSIGN(
          const auto made, view->scene.instantiate_archive(archive, 1, {}, std::span(&view->root, 1))
        );
        if (view->root.is_null() || view->scene.roots().size() != 1) {
            return support::invalid_args("The prefab needs a single root object.");
        }

        // Authoring poses only. Never install scripts, physics or the level's other systems in this world.
        scene::transform_system transforms(view->scene);
        transforms.set_interpolation_enabled(false);
        ecs::scheduler scheduler(view->world, nullptr);
        CONJURE_TRY(scheduler.add_system(transforms.describe()));
        CONJURE_TRY(scheduler.finalise());
        scheduler.run_phase(ecs::system_phase::TRANSFORM, {});
        view->assets.hold(made.assetIds);
        view->selected = view->root;
        view->focus(view->root);
        // Only a successful open interrupts a client's edits. As for local scene changes, retain the
        // group's label for edits made after Back, but give those edits a fresh history step.
        if (!undo().prepare_local_change()) {
            return support::not_available("Finish the current action before opening a prefab.");
        }
        dispatcher().cancel_for_prefab();
        mScreenshots->cancel_waiting("The screenshot was cancelled because a prefab was opened.");

        // Requests waiting for imports or another command have no dispatcher ticket yet. Do not let a
        // quick Back turn those into new edits of the level, or answer a query about the wrong document.
        const auto cancel = [this](const protocol_request &request) {
            const auto *command = mRegistry.find(request.command);
            if (request.clientId == 0 || !command ||
              (!has_flag(command->flags, command_flags::REQUIRES_SCENE) &&
                !support::blocked_in_prefab(mRegistry, request.command, request.args.root()))) {
                return false;
            }
            dispatcher().refuse(request, protocol_error_code::CANCELLED, "A prefab was opened.");
            return true;
        };
        std::erase_if(mHeldRequests, [&cancel](const held_request &held) { return cancel(held.request); });
        std::erase_if(mDeferredInbound, cancel);
        if (auto *window = engine_context().window) {
            view->previousTitle = window->title();
            const auto *owner = project();
            const std::string title = std::format(
              "{} — Prefab — {}", view->name, owner ? owner->description().name : "Conjure"
            );
            window->set_title(title);
        }
        view->token = ++mNextPrefabView;
        mPrefabViews.push_back(std::move(view));
        return core::status::success();
    }

    void editor_context::leave_prefab() {
        if (!mPrefabViews.empty()) {
            if (auto *window = engine_context().window) {
                window->set_title(mPrefabViews.back()->previousTitle);
            }
            mPrefabViews.pop_back();
        }
    }

    void editor_context::submit_prefab_view() {
        if (!mPrefabViews.empty()) {
            const auto &view = mPrefabViews.back();
            engine().preview_world(std::shared_ptr<ecs::world>(view, &view->world));
        }
    }
}
