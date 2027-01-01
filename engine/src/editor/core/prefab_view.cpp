#include "editor/core/prefab_view.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/prefab_draft.h"
#include "editor/core/scene_autosave.h"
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

    core::json::document prefab_view::describe() const {
        return core::json::object({
          {"name", name}, {"uuid", id.to_string()}, {"path", sourcePath}, {"document", token},
          {"revision", revision}, {"readOnly", !writable}, {"dirty", dirty}, {"humanEdits", humanEdits},
        });
    }

    bool prefab_view::agent_can_replay(bool undo, u64 count) const {
        // Never cross a local step, including Locate and first model placement. Preflight the
        // requested range before moving the cursor. History rechecks after skipped steps too.
        usize cursor = history.cursor();
        while (count != 0 && (undo ? cursor > 0 : cursor < history.mEntries.size())) {
            const auto &row = history.mEntries[undo ? --cursor : cursor++];
            if (row->clientId == 0) {
                return false;
            }
            --count;
        }
        return true;
    }

    void prefab_view::mark_saved() {
        dirty = false;
        humanEdits = false;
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

    prefab_target::prefab_target(editor_context &context, const prefab_address &address, bool agent) {
        auto *view = context.viewed_prefab();
        if (!view || context.mEditingPrefab || view->address() != address ||
            !view->writable || view->fromModel || !context.play().is_editing()) {
            return;
        }
        mWasDirty = view->dirty;
        mHistory = view->history.revision();
        mRevision = view->revision;
        mContext = &context;
        view->agent = agent;
        context.mEditingPrefab = view;
    }

    prefab_target::~prefab_target() {
        if (mContext == nullptr) {
            return;
        }
        auto &view = *mContext->mEditingPrefab;
        const bool local = !std::exchange(view.agent, false);
        mContext->mEditingPrefab = nullptr;
        if (mHistory != view.history.revision() && !view.history.has_transaction(0)) {
            view.update_mark();
            view.humanEdits = view.dirty && (local || view.humanEdits);
        }
        // A drag can mark the draft dirty several frames before its transaction enters the history.
        if (view.dirty != mWasDirty) {
            mContext->refresh_prefab_titles();
        }
        if (mRevision != view.revision) {
            view.refresh();
        } else {
            view.selected = view.scene.find_guid(view.selection.primary());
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
          "prefab.instantiate", "entity.copy", "entity.paste", "scene.restore_text",
          "script.attach", "script.list", "script.open", "script.relink",
          "view.focus", "view.pick",
          "selection.set", "selection.get", "selection.box", "selection.clear",
          "entity.create", "entity.create_many", "entity.destroy", "entity.destroy_many", "entity.restore",
          "entity.duplicate", "entity.rename", "entity.set_parent", "entity.set_enabled", "entity.set_transform",
          "entity.get", "entity.find", "component.add", "component.remove", "component.set", "component.set_many",
          "component.set_enabled", "component.get", "component.list", "component.expect",
        };
        return std::ranges::find(ALLOWED, name) != std::end(ALLOWED);
    }

    void editor_context::refresh_prefab_titles() {
        if (!viewed_prefab()) {
            return;
        }
        std::string path = has_scene() ? std::string(scene_title()) : "";
        for (auto &view : mPrefabViews) {
            if (!path.empty()) {
                path += " / ";
            }
            path += view->name;
            if (view->dirty) {
                path += '*';
            }
            view->path = path;
        }
        if (auto *window = engine_context().window) {
            const auto &top = *viewed_prefab();
            const auto *owner = project();
            window->set_title(std::format(
              "{}{} — Prefab — {}", top.name, top.dirty ? "*" : "", owner ? owner->description().name : "Conjure"
            ));
        }
    }

    void prefab_view::locate(editor_context &context, const std::string &file) {
        const auto *database = context.asset_database();
        if (!database) {
            return;
        }
        databaseRevision = database->revision();
        sourcePath = database->asset_path_of(id).value_or(file);
        const usize start = file.find_last_of('/') + 1;
        name = file.substr(start, file.size() - start - std::string_view(".prefab.json").size());
        const auto meta = database->read_meta(id);
        fromModel = meta.has_value() && meta.value().unknown.root()["modelPrefab"]["prefab"].as_string() ==
          id.to_string();
        writable = !fromModel && support::require_writable(context, sourcePath).has_value();
    }

    bool prefab_view::can_edit(editor_context &context) const {
        if (!writable || fromModel || !context.asset_database()) {
            return false;
        }
        if (separate) {
            return true;
        }
        const auto &database = *context.asset_database();
        const auto pathNow = database.asset_path_of(id);
        const auto meta = database.read_meta(id);
        if (!pathNow || !meta.has_value() || meta.value().id != id) {
            return dirty;   // still allow rescue of edits to a disappeared file
        }
        return meta.value().unknown.root()["modelPrefab"]["prefab"].as_string() != id.to_string() &&
          support::require_writable(context, *pathNow).has_value();
    }

    core::result<void> support::save_view(
      editor_context &context,
      const prefab_address &address,
      std::string_view saveAs,
      u32 clientId
    ) {
        auto *view = context.viewed_prefab();
        if (!view || context.editing_prefab() || view->address() != address || view->fromModel ||
            (!view->writable && !view->dirty) || view->history.has_transaction(0) ||
            context.is_dragging() || !context.play().is_editing() || !context.undo().prepare_local_change()) {
            return not_available("Finish the current action before saving the prefab.");
        }
        const undo_move_scope moving(context.undo_payloads());
        const auto args = core::json::document::object();
        command_invocation invocation{context, args.root(), clientId, {}, core::json::document::object()};
        if (saveAs.empty()) {
            const auto *database = context.asset_database();
            if (!database) {
                return not_available("Open a project first.");
            }
            const auto file = read_source(*database, view->id);
            view->conflict = view->separate || !file.has_value() || file.value().bytes != view->draft.bytes ||
              file.value().fromModel || !require_writable(context, file.value().path).has_value();
            if (view->conflict) {
                return core::make_error(protocol_error_code::STALE_STATE, "Save your edits as a separate prefab.");
            }
        }
        CONJURE_TRY_ASSIGN(auto outcome, saveAs.empty() ?
          save_prefab_draft(invocation, view->scene, view->draft) :
          save_as_prefab_draft(invocation, view->scene, view->draft, saveAs));
        if (outcome.inverse && outcome.replay) {
            outcome.replay->fileEdit = outcome.inverse->fileEdit;
            outcome.replay->links = outcome.inverse->links;
            context.undo().record(
              std::move(*outcome.replay), std::move(*outcome.inverse), outcome.label, clientId, 0
            );
            context.bump_revision();
        }
        if (auto *autosave = scene_autosave::get(context)) {
            autosave->retire_draft(context, view->token);
        }
        view->id = view->draft.id;
        view->conflict = false;
        view->separate = false;
        view->locate(context, context.asset_database()->asset_path_of(view->id).value_or(view->sourcePath));
        view->watch = context.prefab_following().watch_draft(view->draft);
        view->mark_saved();
        ++view->revision;
        context.refresh_prefab_titles();
        return core::status::success();
    }

    namespace {
        // Build the replacement before letting go of the last good document. Outstanding requests
        // addressed to its predecessor must not start editing the replacement.
        std::shared_ptr<prefab_view> reload(editor_context &context, prefab_view &old) {
            auto draft = support::open_prefab_draft(context, old.id);
            if (!draft.has_value()) {
                return {};
            }
            auto loaded = support::prepare_view(context, std::move(draft).value(), old.sourcePath);
            if (!loaded.has_value()) {
                return {};
            }
            auto next = std::move(loaded).value();
            next->previousTitle = old.previousTitle;
            next->camera = old.camera;
            next->options = old.options;
            next->mode = old.mode;
            next->shading = old.shading;
            next->flags = old.flags;
            next->selection.set(old.selection.guids());
            next->refresh();
            return next;
        }
    }

    void editor_context::follow_drafts() {
        if (is_dragging()) {
            return;
        }
        auto *database = asset_database();
        for (auto &view : mPrefabViews) {
            // Ignore our own publication and unrelated imports. Read only on a database change.
            if (database && database->revision() != view->databaseRevision && !view->history.has_transaction(0)) {
                view->databaseRevision = database->revision();
                const auto file = support::read_source(*database, view->id);
                view->conflict = view->separate || !file.has_value();
                if (file.has_value()) {
                    const auto &now = file.value();
                    bool changed = now.path != view->sourcePath;
                    if (!view->separate && (!view->dirty || !now.fromModel)) {
                        view->locate(*this, now.path);
                    }
                    if (now.bytes != view->draft.bytes || (now.fromModel && view->dirty)) {
                        view->conflict = true;
                        if (!view->dirty) {
                            if (auto next = reload(*this, *view)) {
                                next->token = ++mNextPrefabView;
                                view = std::move(next);
                                changed = true;
                            }
                        }
                    }
                    if (changed) {
                        refresh_prefab_titles();
                    }
                }
            }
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
        CONJURE_TRY_ASSIGN(auto view, support::prepare_view(*this, std::move(draft), record->relativePath));
        return enter_prefab(std::move(view));
    }

    core::result<std::shared_ptr<prefab_view>> support::prepare_view(
      editor_context &context,
      scene::prefab_draft draft,
      const std::string &path
    ) {
        auto view = std::make_shared<prefab_view>(context);
        view->id = draft.id;
        view->draft = std::move(draft);
        view->watch = context.prefab_following().watch_draft(view->draft);
        view->mark_saved();
        view->locate(context, path);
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
        return view;
    }

    core::result<void> editor_context::enter_prefab(std::shared_ptr<prefab_view> view) {
        if (is_dragging() || editing_prefab() || !play().is_editing() ||
          std::ranges::any_of(mPrefabViews, [&](const auto &open) { return open->id == view->id; })) {
            return support::not_available("Finish editing the other copy first.");
        }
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
        }
        view->token = ++mNextPrefabView;
        mPrefabViews.push_back(std::move(view));
        refresh_prefab_titles();
        return core::status::success();
    }

    void editor_context::leave_prefab() {
        if (!mPrefabViews.empty() && !mEditingPrefab && !mPrefabViews.back()->dirty) {
            if (auto *window = engine_context().window) {
                window->set_title(mPrefabViews.back()->previousTitle);
            }
            if (mAutosave) {
                mAutosave->retire_draft(*this, mPrefabViews.back()->token);
            }
            mPrefabViews.pop_back();
            refresh_prefab_titles();
        }
    }

    void editor_context::submit_prefab_view() {
        if (!mPrefabViews.empty()) {
            const auto &view = mPrefabViews.back();
            engine().preview_world(std::shared_ptr<ecs::world>(view, &view->world));
        }
    }
}
