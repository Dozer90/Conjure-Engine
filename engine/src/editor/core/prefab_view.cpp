#include "editor/core/prefab_view.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/prefab_draft.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/editor/log_category.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/screenshot_service.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/engine/application.h"
#include "conjure/engine/project.h"
#include "conjure/platform/window.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/transform_system.h"

#include <algorithm>
#include <array>
#include <format>
#include <span>
#include <utility>

namespace conjure::editor {

    prefab_view::prefab_view(editor_context &context) :
        world(context.components()),
        scene(world, context.assets()),
        transforms(scene),
        scheduler(world, nullptr),
        options(context.user_settings()),
        commands(context, context.registry(), history) {
        assets.attach(context.assets(), context.asset_database());
        bound = scene.on_assets_bound().subscribe([this](std::span<const assets::asset_id> ids) {
            assets.hold(ids);
        });
        history.set_limits(options.undoSteps, u64{options.undoSizeMib} * MIB);
    }

    prefab_view::~prefab_view() {}

    void prefab_view::mark_saved() {
        dirty = false;
        atStart = !history.can_undo();
        floor = history.mFloor;
        saved.reset();
        if (!atStart) {
            const auto &row = history.mEntries[history.cursor() - 1];
            row->coalesceKey = 0;   // never merge the next drag across the saved position
            saved = row;
        }
        text = std::make_shared<const scene::scene_text>(draft.kept);
    }

    void prefab_view::refresh() {
        selection.rebuild(scene);
        selected = scene.find_guid(selection.primary());
        scheduler.run_phase(ecs::system_phase::TRANSFORM, {});
    }

    prefab_target::prefab_target(editor_context &context, const prefab_address &address) {
        auto *view = context.viewed_prefab();
        if (!view || context.mEditingPrefab || view->address() != address ||
            !view->writable || view->fromModel || !context.play().is_editing()) {
            return;
        }
        mHistory = view->history.revision();
        mRevision = view->revision;
        mContext = &context;
        context.mEditingPrefab = view;
    }

    prefab_target::~prefab_target() {
        if (mContext == nullptr) {
            return;
        }
        auto &view = *mContext->mEditingPrefab;
        mContext->mEditingPrefab = nullptr;
        if (mHistory != view.history.revision() && !view.history.has_transaction(0)) {
            view.update_mark();
        }
        if (mRevision != view.revision) {
            view.refresh();
        }
    }

    void prefab_view::update_mark() {
        // A new branch can have the same cursor as Save. Compare the actual retained entry.
        dirty = history.can_undo() ? saved.lock() != history.mEntries[history.cursor() - 1] :
          !atStart || floor != history.mFloor;
    }

    bool support::draft_command(std::string_view name) {
        // No deferred commands, file operations, Play or level-wide settings. A batch's children
        // and the recorded requests of History pass the same check as individual commands.
        static constexpr std::string_view ALLOWED[] = {
          "editor.batch", "editor.begin_transaction", "editor.end_transaction", "history.undo", "history.redo",
          "selection.set", "selection.get", "selection.box", "selection.clear",
          "entity.create", "entity.create_many", "entity.destroy", "entity.destroy_many", "entity.restore",
          "entity.duplicate", "entity.rename", "entity.set_parent", "entity.set_enabled", "entity.set_transform",
          "entity.get", "entity.find", "component.add", "component.remove", "component.set", "component.set_many",
          "component.set_enabled", "component.get", "component.list", "component.expect",
        };
        return std::ranges::find(ALLOWED, name) != std::end(ALLOWED);
    }

    core::result<void> support::save_view(editor_context &context, const prefab_address &address) {
        auto *view = context.viewed_prefab();
        if (!view || context.editing_prefab() || view->address() != address || !view->writable || view->fromModel ||
            context.is_dragging() || !context.play().is_editing() || !context.undo().prepare_local_change()) {
            return not_available("Finish the current action before saving the prefab.");
        }
        const undo_move_scope moving(context.undo_payloads());
        const auto args = core::json::document::object();
        command_invocation invocation{context, args.root(), 0, {}, core::json::document::object()};
        CONJURE_TRY_ASSIGN(auto outcome, save_prefab_draft(invocation, view->scene, view->draft));
        if (outcome.inverse && outcome.replay) {
            outcome.replay->fileEdit = outcome.inverse->fileEdit;
            outcome.replay->links = outcome.inverse->links;
            context.undo().record(std::move(*outcome.replay), std::move(*outcome.inverse), outcome.label, 0, 0);
            context.bump_revision();
        }
        view->mark_saved();
        ++view->revision;
        return core::status::success();
    }

    void editor_context::follow_drafts() {
        if (is_dragging()) {
            return;
        }
        for (const auto &view : mPrefabViews) {
            view->assets.look_again();
            const auto followed = mPrefabFollow->tick_draft(
              view->watch, view->draft, view->scene, view->assets, view->selection
            );
            if (!followed.has_value()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "{}", followed.get_error().message());
            } else if (followed.value()) {
                view->text = std::make_shared<const scene::scene_text>(view->draft.kept);
                view->refresh();
                ++view->revision;
            }
        }
    }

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
        if (editing_prefab() || is_dragging() || scene_flying() || undo().has_transaction(0) ||
          mImports.has_waiting_action() || dispatcher().pending_count(0) != 0 ||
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
        CONJURE_TRY_ASSIGN(auto draft, support::open_prefab_draft(*this, id));
        auto view = std::make_shared<prefab_view>(*this);
        view->id = id;
        view->draft = std::move(draft);
        view->watch = prefab_following().watch_draft(view->draft);
        view->mark_saved();
        const std::string &file = record->relativePath;
        const usize slash = file.find_last_of('/');
        const usize start = slash == std::string::npos ? 0 : slash + 1;
        view->name = file.substr(start, file.size() - start - SUFFIX.size());
        const auto meta = database->read_meta(id);
        if (meta.has_value()) {
            view->fromModel = meta.value().unknown.root()["modelPrefab"]["prefab"].as_string() == id.to_string();
        }
        const auto path = database->asset_path_of(id);
        view->writable = path && !view->fromModel && support::require_writable(*this, *path).has_value();
        const std::string_view parent = viewed_prefab() ? std::string_view(viewed_prefab()->path) :
          has_scene() ? scene_title() : std::string_view{};
        view->path = parent.empty() ? view->name : std::format("{} / {}", parent, view->name);
        view->scene.set_name(view->name);
        CONJURE_TRY_ASSIGN(
          const auto made,
          view->scene.instantiate_archive(
            view->draft.tree->archive, 1, {.guids = scene::guid_policy::KEEP}, std::span(&view->root, 1)
          )
        );
        if (view->root.is_null() || view->scene.roots().size() != 1) {
            return support::invalid_args("The prefab needs a single root object.");
        }

        // Authoring poses only. Never install scripts, physics or the level's other systems in this world.
        view->transforms.set_interpolation_enabled(false);
        CONJURE_TRY(view->scheduler.add_system(view->transforms.describe()));
        CONJURE_TRY(view->scheduler.finalise());
        view->scheduler.run_phase(ecs::system_phase::TRANSFORM, {});
        view->assets.hold(made.assetIds);
        view->selected = view->root;
        view->selection.set(std::array{view->scene.guid_of(view->root).value()});
        view->selection.rebuild(view->scene);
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
        if (!mPrefabViews.empty() && !mEditingPrefab && !mPrefabViews.back()->dirty) {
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
