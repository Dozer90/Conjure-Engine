#include "editor/core/commands/command_support.h"

#include "editor/core/commands/model_base.h"
#include "editor/core/commands/prefab_draft.h"
#include "editor/core/commands/prefab_files.h"
#include "editor/core/component_access.h"
#include "editor/core/object_commands.h"
#include "editor/core/prefab_changes.h"
#include "editor/core/prefab_follow.h"
#include "editor/core/prefab_view.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstring>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// prefab.* (docs/design/04_editor.md 4.4, 13_scene.md 3.12): create a prefab asset from a subtree (and mark
// it as the first instance), instantiate, apply an instance back to the asset, revert an instance to its asset and
// unpack an instance.
//
// prefab.create, prefab.instantiate, prefab.apply and prefab.revert need the prefab's payload, and are asynchronous
// (code sweep F736): the handler checks its arguments, starts asset_manager::load() and parks its reply in a frame
// task that keeps the asset handle alive; once the asset is loaded the task re-checks what the command depends on
// and makes the change, and the dispatcher records it then. Inside editor.batch, an undo or redo step and a batch
// rollback (command_dispatcher::requires_synchronous_completion) they finish inside the handler with a blocking load
// that is expected there and logs no hitch WARN. A prefab that is already loaded finishes inside the handler too.
// Only a command that waits counts toward the client's cap of pending requests (command_dispatcher, BUSY beyond it).

namespace conjure::editor::support {

    bool prefab_history::restore(editor_context &context, bool undo) const {
        // A Play rollback still has the running scene. History after play.stop has the saved scene instead.
        if ((!create && links.empty()) || (duringPlay && context.play().is_editing())) {
            return false;
        }
        auto &scene = context.scene();
        const auto entity = scene.find_guid(root);
        if (entity.is_null()) {
            return false;
        }
        auto &world = scene.world();
        auto *instance = world.get<scene::prefab_instance>(entity);
        const auto current = instance != nullptr ? std::optional(instance->prefab.id()) : std::nullopt;
        if (current != (create && !undo ? previous : asset)) {
            return false;
        }
        if (rows != nullptr) {
            const core::json::document back = undo ? turned_rows(rows->root()) : core::json::document();
            const core::result<void> brought = bring_scene_rows(
              context,
              undo ? back.root() : rows->root(),
              "prefab.create",
              nullptr,
              undo ? text_versions::SHOWN : text_versions::TODAY
            );
            if (!brought.has_value()) {
                return false;
            }
            context.set_scene_dirty(true);
            return true;
        }
        ecs::command_buffer commands(world);
        if (create) {
            const auto wanted = undo ? previous : asset;
            if (!wanted.has_value()) {
                commands.remove<scene::prefab_instance>(entity);
            } else {
                const auto ref = context.assets()->bind<scene::prefab_asset>(*wanted);
                if (instance != nullptr) {
                    instance->prefab = ref;
                } else {
                    commands.add<scene::prefab_instance>(entity, scene::prefab_instance{ref});
                }
            }
        }
        for (const auto &change : links) {
            const auto member = scene.find_guid(change.entity);
            if (member.is_null()) {
                continue;
            }
            auto *link = world.get<scene::prefab_link>(member);
            const auto value = undo ? change.before : change.after;
            const auto owner = restored_prefab_owner(scene, member, undo ? change.beforeOwner : change.afterOwner);
            if (!value || !owner) {
                if (link != nullptr) {
                    commands.remove<scene::prefab_link>(member);
                }
            } else {
                const scene::prefab_link restored{*value, *owner};
                if (link != nullptr) {
                    *link = restored;
                } else {
                    commands.add<scene::prefab_link>(member, restored);
                }
            }
        }
        (void) world.flush(commands);
        if (const auto wanted = undo ? previous : std::optional(asset); create && wanted.has_value()) {
            // Written by hand like mark_instance's marker, so no bind pass reports the prefab.
            scene.on_assets_bound().emit(std::span<const assets::asset_id>(&*wanted, 1));
        }
        if (!duringPlay) {
            context.set_scene_dirty(true);
        }
        return true;
    }

    namespace {
        std::string normalise_prefab_path(std::string_view text) {
            std::string path = std::string(core::str::trim(text));
            if (path.find("://") == std::string::npos) {
                while (!path.empty() && (path.front() == '/' || path.front() == '\\')) {
                    path.erase(path.begin());
                }
                path = "assets://" + core::str::replace_all(path, "\\", "/");
            }
            if (!core::str::iends_with(path, ".prefab.json")) {
                if (core::str::iends_with(path, ".json")) {
                    path.erase(path.size() - 5);
                }
                path += ".prefab.json";
            }
            return path;
        }

        core::result<assets::asset_database *> commands_prefab_require_database(editor_context &context) {
            assets::asset_database *database = context.asset_database();
            if (database == nullptr || context.assets() == nullptr) {
                return not_available("prefabs need the asset database (no project or a cooked project)");
            }
            return database;
        }

        core::result<assets::asset_id> resolve_prefab(assets::asset_database &database, std::string_view text) {
            const std::optional<core::uuid> parsed = core::uuid::parse(text);
            if (parsed.has_value()) {
                if (!database.contains(*parsed)) {
                    return core::make_error(
                      protocol_error_code::ASSET_NOT_FOUND,
                      std::format("no prefab asset {}", parsed->to_string())
                    );
                }
                return *parsed;
            }
            const std::string path = normalise_prefab_path(text);
            const std::optional<assets::asset_id> found = database.find_by_path(path);
            if (!found.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, std::format("no prefab at '{}'", path));
            }
            return *found;
        }

        core::result<std::string> prefab_text(const scene::prefab_document &document) {
            core::json::writer out = {};
            const core::result<void> written = scene::scene_serializer::write_prefab(document, out);
            if (!written.has_value()) {
                return wrap(written.get_error());
            }
            return out.finish();
        }

        /// <summary>
        /// INVALID_ARGS unless the relative part of a prefab asset path stays inside its mount: no "." or ".."
        /// segment, no backslash (the path utilities treat it as a separator) and not absolute. Checked before
        /// anything is written.
        /// </summary>
        core::result<void> check_prefab_path(std::string_view pathText, std::string_view path) {
            const std::optional<assets::asset_path_parts> parts = assets::split_asset_path(path);
            bool contained = parts.has_value() && !parts->relativePath.empty() &&
              parts->relativePath.find('\\') == std::string_view::npos &&
              !core::vfs::path_utils::is_absolute(parts->relativePath);
            if (contained) {
                for (const std::string_view segment : core::str::split(parts->relativePath, '/', false)) {
                    if (segment == ".." || segment == ".") {
                        contained = false;
                        break;
                    }
                }
            }
            if (!contained) {
                return invalid_args(std::format(
                  "args.path: '{}' must stay inside its mount (no '..' or '.' segments, no backslash, no absolute "
                  "path)",
                  pathText
                ));
            }
            return core::result<void>::success();
        }

        /*-------------------------------------------------------------------*/
        // Completion

        /// <summary>
        /// STALE_STATE: what an asynchronous prefab command depended on changed between dispatch and completion
        /// (owner answer Q2 of code sweep F736). 'what' says what changed; nothing was changed by the command.
        /// </summary>
        core::error stale(std::string_view command, std::string_view what) {
            return core::make_error(
              protocol_error_code::STALE_STATE,
              std::format("'{}' did not complete: {} while its prefab loaded; nothing was changed", command, what)
            );
        }

        /// <summary>
        /// The editor state an asynchronous prefab command starts from: the scene it runs on and the play state.
        /// </summary>
        struct dispatch_state {
            u64 sceneGeneration = 0;
            u64 playStateChanges = 0;
        };

        dispatch_state capture_state(editor_context &context) {
            dispatch_state state = {};
            state.sceneGeneration = context.scene_generation();
            state.playStateChanges = context.play().state_changes();
            return state;
        }

        /// <summary>
        /// STALE_STATE when the scene was replaced or closed or the play state changed (also a stop and a start
        /// that came back to the same state) since 'dispatched' was captured.
        /// </summary>
        core::result<void> check_unchanged(
          editor_context &context,
          const dispatch_state &dispatched,
          std::string_view command
        ) {
            if (!context.has_scene() || context.scene_generation() != dispatched.sceneGeneration) {
                return stale(command, "the scene was replaced or closed");
            }
            if (context.play().state_changes() != dispatched.playStateChanges) {
                return stale(
                  command,
                  std::format("the play state changed (it is {} now)", to_string(context.play().state()))
                );
            }
            return core::result<void>::success();
        }

        // 'invocation' is the request's own when the command finishes inside its handler, and one made for the
        // finish when it waited: it says whether the request may run without an undo record, and takes the details
        // of a refusal, so a finish can ask for undo room before it writes.
        using prefab_finish = std::function<
          core::result<command_outcome>(command_invocation &invocation, const scene::prefab_asset &asset)
        >;
        using prefab_cleanup = std::function<void(editor_context &context)>;

        /// <summary>
        /// The second half of a prefab command: the asset it waits for, the change it makes once the payload is
        /// there (finish re-checks its own target and leaves the scene as it found it when it fails), and what
        /// undoes the work the dispatch already did on disk (prefab.create's file), run whenever the command
        /// fails or is abandoned without its change. prefab.create's cleanup also gives up the pending load of the
        /// prefab it removes (asset_manager::cancel_load, code sweep FT10), which the manager refuses while any
        /// handle on it exists: a caller drops every handle it holds before it runs the cleanup on a load that has
        /// not finished (the abandon and BUSY paths). finish_now runs it on a LOADED asset, where nothing is
        /// pending; the synchronous path after a failed load_blocking and the shut-down path hold no handle.
        /// </summary>
        struct prefab_completion {
            std::string command = "";
            assets::asset_id id = {};
            prefab_finish finish = {};
            prefab_cleanup cleanup = {};
        };

        /// <summary>
        /// Runs the finish of a prefab command, whose change goes on to succeed_mutation() with the selection and the
        /// unsaved mark of before it.
        /// </summary>
        [[nodiscard]] core::result<command_outcome> finish_noted(
          command_invocation &invocation,
          prefab_completion &completion,
          const scene::prefab_asset &asset
        ) {
            const scene_note before = invocation.context.dispatcher().note_scene();
            CONJURE_TRY_ASSIGN(command_outcome outcome, completion.finish(invocation, asset));
            outcome.before = before;
            return outcome;
        }

        // The old payload stays LOADED after a failed reread. Check before the completion can replace
        // an instance or write it back to disk, including when load_blocking encountered the failure itself.
        [[nodiscard]] bool stripped_prefab(const assets::asset_slot *slot) noexcept {
            return slot != nullptr && slot->componentValuesStripped.load(std::memory_order_acquire) &&
              slot->type.load(std::memory_order_acquire) == assets::asset_type_traits<scene::prefab_asset>::id();
        }

        [[nodiscard]] core::error incomplete_prefab(const assets::asset_id &id) {
            return core::make_error(
              scene::scene_error::PREFAB_NOT_LOADED,
              "Prefab {} is incomplete after a code module changed. Repair or rebuild the module, "
              "then retry once the prefab has loaded again.",
              id
            );
        }

        /// <summary>
        /// Only a complete prefab can be used to finish the command.
        /// </summary>
        core::result<const scene::prefab_asset *> prefab_payload(const assets::asset_handle &handle) {
            const scene::prefab_asset *asset = handle.get<scene::prefab_asset>();
            if (asset == nullptr) {
                return core::make_error(
                  protocol_error_code::ASSET_NOT_FOUND,
                  std::format("asset {} did not load as a prefab", handle.id().to_string())
                );
            }
            if (stripped_prefab(handle.slot())) {
                return incomplete_prefab(handle.id());
            }
            return asset;
        }

        /// <summary>
        /// Waits for a prefab command's asset over frames, holding its handle so asset_manager::collect() cannot
        /// unload it meanwhile, then completes the command. A reply that timed out or was cancelled first makes
        /// the task undo the dispatch's work and change nothing; so does the engine shutting down
        /// (release_engine), which also lets go of the handle while the asset manager still exists.
        /// </summary>
        class prefab_load_task final : public frame_task {
            private:
                prefab_completion mCompletion = {};
                async_reply mReply = {};
                assets::asset_handle mHandle = {};
                dispatch_state mDispatched = {};
                u32 mClientId = 0;
                bool mDone = false;

            public:
                prefab_load_task(
                  prefab_completion completion,
                  async_reply reply,
                  assets::asset_handle handle,
                  dispatch_state dispatched,
                  u32 clientId
                ) :
                    mCompletion(std::move(completion)),
                    mReply(reply),
                    mHandle(std::move(handle)),
                    mDispatched(dispatched),
                    mClientId(clientId) {}

                ~prefab_load_task() override {
                    if (mReply.is_valid()) {
                        mReply.fail(
                          protocol_error_code::CANCELLED,
                          std::format("'{}' was dropped before its prefab loaded", mCompletion.command)
                        );
                    }
                }

            public:
                bool tick(editor_context &context) override {
                    if (mDone) {
                        return true;
                    }
                    if (!mReply.is_valid()) {
                        // Timed out or cancelled: the client has its answer, so the command must not change anything.
                        abandon(context);
                        return true;
                    }
                    const assets::asset_state state = mHandle.state();
                    if (state == assets::asset_state::UNLOADED && context.assets() != nullptr) {
                        // Nothing holds the queue entry any more (the slot was returned to UNLOADED): ask again.
                        mHandle = context.assets()->load(mCompletion.id);
                        return false;
                    }
                    if (!assets::is_terminal(state)) {
                        return false;
                    }
                    if (context.is_dragging()) {
                        mReply.exempt_from_timeout();
                        return false;
                    }
                    // The finish gets what a handler gets: whether the request may run without an undo record, and
                    // a place for the details of a refusal, which go out with the failure.
                    const core::json::document none = core::json::document::object();
                    command_invocation later{context, none.root(), mClientId, mReply, {}};
                    later.allowUnrecorded = mReply.allows_unrecorded();
                    core::result<command_outcome> finished = complete(later, state);
                    if (!finished.has_value()) {
                        const core::error failure = finished.get_error();
                        abandon(context);
                        mReply.fail(classify_error(failure), failure.message(), std::move(later.errorDetails));
                        return true;
                    }
                    mReply.succeed_mutation(std::move(finished).value());
                    mHandle.reset();
                    mDone = true;
                    return true;
                }

                void release_engine(editor_context &context) override {
                    if (mDone) {
                        return;
                    }
                    abandon(context);
                    if (mReply.is_valid()) {
                        mReply.fail(
                          protocol_error_code::CANCELLED,
                          std::format(
                            "'{}' was cancelled: the engine shut down before its prefab loaded",
                            mCompletion.command
                          )
                        );
                    }
                }

            private:
                core::result<command_outcome> complete(command_invocation &invocation, assets::asset_state state) {
                    editor_context &context = invocation.context;
                    CONJURE_TRY(check_unchanged(context, mDispatched, mCompletion.command));
                    if (state == assets::asset_state::FAILED) {
                        const core::error *failure = context.assets()->last_error(mCompletion.id);
                        if (failure != nullptr) {
                            return wrap(*failure);
                        }
                        return core::make_error(
                          protocol_error_code::ASSET_NOT_FOUND,
                          std::format("prefab {} failed to load", mCompletion.id.to_string())
                        );
                    }
                    CONJURE_TRY_ASSIGN(const scene::prefab_asset *asset, prefab_payload(mHandle));
                    return finish_noted(invocation, mCompletion, *asset);
                }

                /// <summary>
                /// Drops the handle, then undoes the dispatch's work once and marks the task finished. The handle
                /// goes first: prefab.create's cleanup gives up the load of the prefab it removes, which the asset
                /// manager refuses while a handle on it exists (code sweep FT10).
                /// </summary>
                void abandon(editor_context &context) {
                    mHandle.reset();
                    if (mCompletion.cleanup) {
                        mCompletion.cleanup(context);
                        mCompletion.cleanup = {};
                    }
                    mDone = true;
                }
        };

        /// <summary>
        /// Finishes a prefab command inside its handler with a loaded handle: completes the reply with the
        /// change, or runs the cleanup and returns the error (the dispatcher answers it).
        /// </summary>
        core::result<command_outcome> finish_now(
          command_invocation &invocation,
          prefab_completion &completion,
          const assets::asset_handle &handle
        ) {
            const auto failed = [&invocation, &completion](const core::error &error) -> core::result<command_outcome> {
                if (completion.cleanup) {
                    completion.cleanup(invocation.context);
                }
                return error;
            };
            const core::result<const scene::prefab_asset *> asset = prefab_payload(handle);
            if (!asset.has_value()) {
                return failed(asset.get_error());
            }
            core::result<command_outcome> finished = finish_noted(invocation, completion, *asset.value());
            if (!finished.has_value()) {
                return failed(finished.get_error());
            }
            invocation.reply.succeed_mutation(std::move(finished).value());
            return command_outcome{};
        }

        /// <summary>
        /// Runs the second half of a prefab command. Where the dispatcher needs the answer inside the handler (a
        /// batch, an undo or redo step, a rollback) the prefab is loaded with a blocking load that is expected
        /// there (no hitch WARN) and the command finishes at once; elsewhere asset_manager::load() is started, a
        /// prefab that is already LOADED finishes at once and any other one is waited for by a prefab_load_task,
        /// unless the client already has as many parked requests as it may (BUSY, the cleanup run).
        /// </summary>
        core::result<command_outcome> run_completion(command_invocation &invocation, prefab_completion completion) {
            editor_context &context = invocation.context;
            assets::asset_manager &manager = *context.assets();
            if (context.editing_prefab() || context.dispatcher().requires_synchronous_completion()) {
                const core::result<assets::asset_handle> loaded = manager.load_blocking(
                  completion.id,
                  assets::blocking_load_warning::EXPECTED
                );
                if (!loaded.has_value()) {
                    const core::error failure = stripped_prefab(manager.find_slot(completion.id)) ?
                      incomplete_prefab(completion.id) : wrap(loaded.get_error());
                    if (completion.cleanup) {
                        completion.cleanup(context);
                    }
                    return failure;
                }
                return finish_now(invocation, completion, loaded.value());
            }
            if (manager.is_shut_down()) {
                if (completion.cleanup) {
                    completion.cleanup(context);
                }
                return wrap(
                  core::make_error(assets::assets_error::SHUTTING_DOWN, "the asset manager is shut down")
                );
            }
            assets::asset_handle handle = manager.load(completion.id);
            if (handle.state() == assets::asset_state::LOADED) {
                return finish_now(invocation, completion, handle);
            }
            const command_dispatcher &dispatcher = context.dispatcher();
            if (dispatcher.exceeds_pending_limit(invocation.clientId)) {
                // Only a command that waits counts toward the client's cap of pending requests: this one is refused
                // before it parks, with the dispatch's work undone. The handle goes first so the cleanup can give
                // up the load just queued (code sweep FT10).
                handle.reset();
                if (completion.cleanup) {
                    completion.cleanup(context);
                }
                return core::make_error(
                  protocol_error_code::BUSY,
                  std::format(
                    "client {} already has {} pending asynchronous requests; '{}' would wait for its prefab and was "
                    "not run",
                    invocation.clientId,
                    dispatcher.max_pending_per_client(),
                    completion.command
                  )
                );
            }
            context.add_frame_task(std::make_unique<prefab_load_task>(
              std::move(completion),
              invocation.reply,
              std::move(handle),
              capture_state(context),
              invocation.clientId
            ));
            return command_outcome{};
        }

        [[nodiscard]] std::optional<assets::asset_id> root_prefab(const scene::scene &scene, ecs::entity root) {
            const auto *marker = scene.world().get<scene::prefab_instance>(root);
            return marker != nullptr ? std::optional(marker->prefab.id()) : std::nullopt;
        }

        /// <summary>
        /// Create links each member to its own guid. Apply assigns a fresh entry guid to a new child or
        /// repeated link. Skip nested instances in the scene while retaining their indices in the archive.
        /// </summary>
        [[nodiscard]] core::result<std::unique_ptr<prefab_history>> prefab_changes(
          editor_context &context,
          ecs::entity root,
          const assets::asset_id &id,
          const ecs::entity_archive *applied
        ) {
            auto &scene = context.scene();
            auto edit = std::make_unique<prefab_history>();
            edit->asset = id;
            edit->create = applied == nullptr;
            edit->duringPlay = !context.play().is_editing();
            edit->previous = root_prefab(scene, root);
            std::vector<ecs::entity> members = {};
            scene.tree().collect_subtree(root, members);
            for (usize index = 0; index < members.size();) {
                const auto member = members[index];
                if (applied != nullptr && member != root && scene.world().has_raw(member, scene.ids().prefabInstance)) {
                    // A repeated wheel gets distinct entries in the car but retains its own links in the scene.
                    index += scene.tree().subtree_size(member);
                    continue;
                }
                CONJURE_TRY_ASSIGN(const auto guid, scene.ensure_guid(member));
                if (member == root) {
                    edit->root = guid;
                }
                const auto *link = scene.world().get<const scene::prefab_link>(member);
                scene::prefab_link next{guid};
                if (applied != nullptr) {
                    const auto bytes = applied->component_bytes(static_cast<u32>(index), scene.ids().prefabLink);
                    if (bytes.size() != sizeof(next)) {
                        return stale("prefab.apply", "the prefab entry has no link");
                    }
                    std::memcpy(&next, bytes.data(), sizeof(next));
                    // Applying a file to an inner root does not transfer its existing outer tie.
                    next.owner = link && link->assetGuid == next.assetGuid ? link->owner : root;
                } else {
                    next = scene::prefab::link_for_create(scene, root, member, guid);
                }
                if (link == nullptr || *link != next) {
                    const auto before = link != nullptr ? std::optional(link->assetGuid) : std::nullopt;
                    const auto owner = link != nullptr ? link->owner : ecs::NULL_ENTITY;
                    edit->links.push_back({
                      guid, before, next.assetGuid,
                      saved_prefab_owner(scene, owner), saved_prefab_owner(scene, next.owner)
                    });
                }
                ++index;
            }
            return edit;
        }

        /// <summary>
        /// What prefab.create's completion needs: the root it marks, the name and the prefab text the dispatch
        /// wrote (the subtree must still serialise to it), the asset path and the new asset's uuid.
        /// </summary>
        struct prefab_create_target {
            ecs::entity root = ecs::NULL_ENTITY;
            std::optional<assets::asset_id> previous = {};  // The file no longer records the root's old marker.
            std::string name = "";
            std::string text = "";
            std::string path = "";
            assets::asset_id id = {};
            bool byText = false;        // the scene's text names its parts, and so does the file
        };

        [[nodiscard]] core::result<scene::planned_prefab> plan_created(
          editor_context &context,
          ecs::entity root,
          const assets::asset_id &id,
          std::string_view name
        );

        /// <summary>
        /// Marks the subtree as the first instance of the prefab prefab.create wrote, unless the entity was
        /// destroyed or its subtree changed since (STALE_STATE).
        /// </summary>
        core::result<command_outcome> finish_create(
          const prefab_create_target &target,
          editor_context &context,
          const scene::prefab_asset &asset
        ) {
            (void) asset;
            scene::scene &scene = context.scene();
            if (!scene.contains(target.root)) {
                return stale("prefab.create", "the entity was destroyed");
            }
            // The file holds the subtree as it was at dispatch: an instance marked over a changed subtree would
            // link entities the prefab does not have. A file that names its parts is compared with its plan below.
            if (!target.byText) {
                const core::result<scene::prefab_document> now = scene::prefab::build_document(
                  scene,
                  target.root,
                  target.name
                );
                if (!now.has_value()) {
                    return wrap(now.get_error());
                }
                CONJURE_TRY_ASSIGN(const std::string nowText, prefab_text(now.value()));
                if (nowText != target.text) {
                    return stale("prefab.create", "the entity's subtree changed");
                }
            }
            if (root_prefab(scene, target.root) != target.previous) {
                return stale("prefab.create", "the entity's subtree changed");
            }
            const auto metaPath = assets::meta_path_of(target.path);
            const auto meta = context.filesystem().read_file(metaPath);
            if (!meta.has_value()) {
                return read_failure(metaPath, meta.get_error());
            }
            std::unique_ptr<prefab_history> markers = nullptr;
            if (target.byText) {
                // The file names its parts, so the scene is brought to the text that holds the subtree as its
                // copy: what one sees stays the same entities. The plan is made again with the file published,
                // and has to be the one the file was written from.
                if (!steps_go_by_text(context)) {
                    return stale("prefab.create", "the scene changed");
                }
                CONJURE_TRY_ASSIGN(const std::string before, context.write_scene());
                CONJURE_TRY_ASSIGN(
                  const scene::planned_prefab planned, plan_created(context, target.root, target.id, target.name)
                );
                const core::result<std::string> file = scene::write_prefab_file(planned.file);
                if (!file.has_value()) {
                    return wrap(file.get_error());
                }
                if (file.value() != target.text) {
                    return stale("prefab.create", "the entity's subtree changed");
                }
                const core::result<std::string> after = scene::write_prefab_file(planned.scene);
                if (!after.has_value()) {
                    return wrap(after.get_error());
                }
                CONJURE_TRY_ASSIGN(core::json::document rows, scene_text_rows(before, after.value()));
                CONJURE_TRY_ASSIGN(const std::string rootGuid, guid_string(scene, target.root));
                CONJURE_TRY(
                  bring_scene_rows(context, rows.root(), "prefab.create", nullptr, text_versions::TODAY)
                );
                context.set_scene_dirty(true);
                markers = std::make_unique<prefab_history>();
                markers->root = core::uuid::parse(rootGuid).value_or(core::uuid());
                markers->asset = target.id;
                markers->previous = target.previous;
                markers->create = true;
                markers->rowsBytes = rows.to_string().size();
                markers->rows = std::make_shared<const core::json::document>(std::move(rows));
            } else {
                CONJURE_TRY_ASSIGN(markers, prefab_changes(context, target.root, target.id, nullptr));
                markers->restore(context, false);
            }
            const std::string guid = markers->root.to_string();
            const std::string uuid = target.id.to_string();
            command_outcome outcome = {};
            outcome.label = std::format("Create prefab '{}'", target.path);
            outcome.result = core::json::object({{"uuid", uuid}, {"path", target.path}, {"guid", guid}});
            outcome.inverse = command_inverse{"asset.delete", core::json::object({{"asset", uuid}})};
            guard_asset_write(
              context, *outcome.inverse, target.id, target.path, target.text, std::nullopt, std::move(markers)
            );
            outcome.replay = command_request{"asset.restore", core::json::object({
              {"path", target.path},
              {"contentBase64", base64_encode(std::as_bytes(std::span(target.text)))},
              {"metaBase64", base64_encode(meta.value())},
            })};
            context.events().emit(
              editor_event::ASSET_IMPORTED,
              core::json::object({{"uuid", uuid}, {"path", target.path}})
            );
            return outcome;
        }

        /// <summary>
        /// What prefab.instantiate's completion needs: the asset, the count, the options checked at dispatch
        /// (whether a parent was named) and the requested root guids.
        /// </summary>
        struct prefab_instantiate_target {
            assets::asset_id id = {};
            u32 count = 1;
            scene::instantiate_options options = {};
            bool hasParent = false;
            std::vector<core::uuid> wantedGuids = {};
        };

        /// <summary>
        /// Gives every member of the instance below 'root' except the root itself the guid free_member_guid derives
        /// from 'rootGuid' and the member's prefab_link (a member without one keeps its guid). Called for a root whose
        /// guid the request pinned, so a command file replays into the same guids throughout the instance, nested
        /// instances included. Revert separately retains the guids of uniquely matched members.
        /// DUPLICATE_GUID only when two derived candidates collide as hashes (free_member_guid).
        /// </summary>
        [[nodiscard]] core::result<void> pin_member_guids(
          scene::scene &scene,
          ecs::entity root,
          const core::uuid &rootGuid
        ) {
            std::vector<ecs::entity> members = {};
            scene.tree().collect_subtree(root, members);
            std::unordered_map<core::uuid, u32> ordinals = {};
            for (const ecs::entity member : members) {
                if (member == root) {
                    continue;
                }
                const scene::prefab_link *link = scene.world().get<const scene::prefab_link>(member);
                if (link == nullptr || link->assetGuid.is_null()) {
                    continue;
                }
                u32 &ordinal = ordinals[link->assetGuid];
                const auto guid = scene::free_member_guid(scene, rootGuid, link->assetGuid, ordinal);
                CONJURE_TRY(scene.set_guid(member, guid));
                ++ordinal;
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Instantiates the loaded prefab, unless the parent was destroyed or a requested guid came into use
        /// since dispatch (STALE_STATE). All or nothing: a failure takes the new roots out again. A root whose guid
        /// was requested has its members' guids derived from it (pin_member_guids).
        /// </summary>
        core::result<command_outcome> finish_instantiate(
          const prefab_instantiate_target &target,
          editor_context &context,
          const scene::prefab_asset &asset
        ) {
            scene::scene &scene = context.scene();
            if (target.hasParent && !scene.contains(target.options.parent)) {
                return stale("prefab.instantiate", "the parent entity was destroyed");
            }
            for (const core::uuid &guid : target.wantedGuids) {
                if (!scene.find_guid(guid).is_null()) {
                    return stale("prefab.instantiate", std::format("guid {} came into use", guid.to_string()));
                }
            }
            // A scene shows one version of a prefab: copies of an older one follow before a new one is made.
            if (!shows_version(context, target.id, asset.tree)) {
                CONJURE_TRY(context.prefab_following().follow(context));
            }
            std::vector<ecs::entity> roots(target.count, ecs::NULL_ENTITY);
            // A scene whose text names its parts gets the copies as that text holds them: every part with the
            // guid the root's guid gives it, a prefab inside tied to the copy around it.
            const bool byText = steps_go_by_text(context);
            std::vector<core::uuid> rootGuids = {};
            for (u32 index = 0; byText && index < target.count; ++index) {
                rootGuids.push_back(
                  index < target.wantedGuids.size() ? target.wantedGuids[index] : core::uuid::generate()
                );
            }
            const core::result<void> instantiated =
              byText ? scene::prefab::place_copies(scene, asset, rootGuids, target.options, roots) :
                       scene::prefab::instantiate_many(scene, asset, target.count, target.options, roots);
            if (!instantiated.has_value()) {
                const auto &error = instantiated.get_error();
                if (target.hasParent && error.is(scene::scene_error::HIERARCHY_TOO_DEEP)) {
                    return invalid_args(std::format(
                      "Could not place '{}' under '{}'. Its hierarchy would exceed {} levels.",
                      asset.name,
                      scene.name_of(target.options.parent).view(),
                      scene::MAX_HIERARCHY_DEPTH
                    ));
                }
                return wrap(error);
            }
            // Anything that fails after the instantiation takes the new roots out again (D4: all or nothing).
            const auto failed = [&roots, &scene](core::error error) -> core::result<command_outcome> {
                for (const ecs::entity root : roots) {
                    if (!root.is_null() && scene.contains(root)) {
                        (void) scene.destroy_now(root);
                    }
                }
                return error;
            };
            std::vector<core::uuid> guids = {};
            std::vector<command_inverse> restores = {};
            for (usize index = 0; index < roots.size(); ++index) {
                const ecs::entity root = roots[index];
                if (!byText && index < target.wantedGuids.size()) {
                    const core::result<void> renamed = scene.set_guid(root, target.wantedGuids[index]);
                    if (!renamed.has_value()) {
                        return failed(wrap(renamed.get_error()));
                    }
                    const core::result<void> members = pin_member_guids(scene, root, target.wantedGuids[index]);
                    if (!members.has_value()) {
                        return failed(wrap(members.get_error()));
                    }
                }
                const core::result<core::uuid> guid = entity_ref::guid_of(scene, root);
                if (!guid.has_value()) {
                    return failed(guid.get_error());
                }
                guids.push_back(guid.value());
                core::result<command_inverse> restore = restore_inverse(scene, root);
                if (!restore.has_value()) {
                    return failed(restore.get_error());
                }
                restores.push_back(std::move(restore).value());
            }
            command_outcome outcome = {};
            outcome.label = std::format("Instantiate '{}'", asset.name);
            outcome.result = core::json::object({{"guids", guid_array(guids)}, {"prefab", target.id.to_string()}});
            outcome.inverse = command_inverse{"entity.destroy_many", core::json::object(
              {{"entities", guid_array(guids)}}
            )};
            // The scene's text knows the version the copies show from now on, and a Redo brings it with them.
            for (const ecs::entity root : roots) {
                (void) admit_copies(context, root);
            }
            remember_creation(context, *outcome.inverse);
            carry_scene_text(context, outcome.inverse->links, roots);
            command_request replay = {};
            replay.name = "editor.batch";
            replay.args = batch_args(restores, "Instantiate prefab");
            outcome.replay = std::move(replay);
            return outcome;
        }

        [[nodiscard]] std::string prefab_name(const assets::asset_database &database, const assets::asset_id &id) {
            const auto path = database.asset_path_of(id);
            if (!path.has_value()) {
                return id.to_string();
            }
            auto name = core::vfs::path_utils::filename(*path);
            constexpr std::string_view SUFFIX = ".prefab.json";
            if (core::str::iends_with(name, SUFFIX)) {
                name.remove_suffix(SUFFIX.size());
            }
            return std::string(name);
        }

        /// <summary>
        /// INVALID_ARGS when a copy of 'inner' in the file of prefab 'id' would put that prefab inside itself:
        /// 'inner' is 'id', or a prefab that already contains 'id', directly or through others. 'seen' holds the
        /// prefabs that were looked at for one file.
        /// </summary>
        [[nodiscard]] core::result<void> check_prefab_inside(
          const assets::asset_database &database,
          const assets::asset_id &id,
          const assets::asset_id &inner,
          std::unordered_set<assets::asset_id> &seen
        ) {
            if (inner == id) {
                return invalid_args(std::format(
                  "'{0}' cannot contain itself. Take the '{0}' inside it out first.", prefab_name(database, id)
                ));
            }
            if (inner.is_null() || !seen.insert(inner).second) {
                return core::result<void>::success();
            }
            std::vector<assets::asset_id> pending = {inner};
            while (!pending.empty()) {
                const assets::asset_id current = pending.back();
                pending.pop_back();
                for (const assets::asset_id &used : database.dependencies_of(current)) {
                    if (used == id) {
                        return invalid_args(std::format(
                          "'{0}' already contains '{1}', so '{1}' cannot contain '{0}'. Take '{0}' out of '{1}' "
                          "first.",
                          prefab_name(database, inner), prefab_name(database, id)
                        ));
                    }
                    if (seen.insert(used).second) {
                        pending.push_back(used);
                    }
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// INVALID_ARGS when 'document', written as the file of prefab 'id', would put that prefab inside itself: it
        /// holds an instance of 'id', or of a prefab that already contains 'id', directly or through others. The
        /// second kind makes the prefabs depend on each other, and none of them would load again.
        /// </summary>
        [[nodiscard]] core::result<void> check_prefab_cycle(
          const assets::asset_database &database,
          const assets::asset_id &id,
          const ecs::entity_archive &document
        ) {
            const ecs::component_id marker = scene::scene_component_ids::resolve(document.registry()).prefabInstance;
            std::unordered_set<assets::asset_id> seen = {};
            for (u32 entry = 0; entry < document.entity_count(); ++entry) {
                scene::prefab_instance instance = {};
                const std::span<const std::byte> bytes = document.component_bytes(entry, marker);
                if (bytes.size() != sizeof(instance)) {
                    continue;
                }
                std::memcpy(&instance, bytes.data(), sizeof(instance));
                const assets::asset_id inner = instance.prefab.id();
                if (inner == id && entry == 0) {
                    continue;   // the instance a missing prefab is made from again
                }
                CONJURE_TRY(check_prefab_inside(database, id, inner, seen));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Writes the instance holding 'entity' back into prefab 'id' as the instance is now, unless the entity
        /// was destroyed or no longer belongs to an instance of that prefab (STALE_STATE).
        /// </summary>
        core::result<command_outcome> finish_apply(
          ecs::entity entity,
          const assets::asset_id &id,
          editor_context &context,
          const scene::prefab_asset &asset
        ) {
            scene::scene &scene = context.scene();
            if (!scene.contains(entity)) {
                return stale("prefab.apply", "the entity was destroyed");
            }
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            const scene::prefab_instance *instance = nullptr;
            if (!root.is_null()) {
                instance = scene.world().get<const scene::prefab_instance>(root);
            }
            if (instance == nullptr || instance->prefab.id() != id) {
                return stale("prefab.apply", "the entity stopped being part of an instance of the prefab");
            }
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            // Until nested prefabs can keep both identities (#395), an enclosing prefab can own
            // this link. Applying through it would replace the entry ids of the inner prefab.
            const auto *link = scene.world().get<const scene::prefab_link>(root);
            if (link == nullptr || link->assetGuid != asset.rootGuid) {
                const auto name = prefab_name(*database, id);
                const auto outer = scene::prefab::instance_root_of(scene, scene.tree().parent_of(root));
                if (!outer.is_null()) {
                    const auto *parent = scene.world().get<const scene::prefab_instance>(outer);
                    const auto enclosing = prefab_name(*database, parent->prefab.id());
                    return invalid_args(std::format(
                      "'{0}' is part of the prefab '{1}' here, so applying it would give '{0}' new ids. "
                      "Apply '{1}', or change '{0}' on an instance of its own.", name, enclosing
                    ));
                }
                return invalid_args(std::format(
                  "This instance no longer matches the root of '{0}'. Applying it would give '{0}' new ids. "
                  "Change '{0}' on an instance of its own.", name
                ));
            }
            const core::result<scene::prefab_document> document = scene::prefab::apply(scene, root);
            if (!document.has_value()) {
                return wrap(document.get_error());
            }
            CONJURE_TRY(check_prefab_cycle(*database, id, *document.value().archive));
            const std::optional<std::string> filePath = database->file_path_of(id);
            const std::optional<std::string> assetPath = database->asset_path_of(id);
            if (!filePath.has_value() || !assetPath.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the prefab asset has no source file");
            }
            core::result<std::vector<std::byte>> previous = database->vfs().read_file(*filePath);
            if (!previous.has_value()) {
                return read_failure(*filePath, previous.get_error());
            }
            // This route writes a prefab as one was written before prefabs stayed connected. Over a file that names
            // the prefabs inside it, that would lose those names, the ids its parts had before, and the changes that
            // wait in it, so nothing is written.
            const std::string_view before(
              reinterpret_cast<const char *>(previous.value().data()), previous.value().size()
            );
            if (names_its_prefabs(before)) {
                const std::shared_ptr<const scene::scene_text> &kept = context.kept_scene_text();
                if (kept != nullptr && kept->file.version == scene::NESTED_FORMAT_VERSION) {
                    return core::make_error(
                      protocol_error_code::WRONG_PLAY_STATE,
                      "'{}' can't be applied while the game runs. Stop the game, then apply.",
                      prefab_name(*database, id)
                    );
                }
                return invalid_args(std::format(
                  "This scene still has its older format because one of its prefabs is missing. Bring that prefab "
                  "back and open the scene again, then apply '{}'.",
                  prefab_name(*database, id)
                ));
            }
            CONJURE_TRY_ASSIGN(std::string text, prefab_text(document.value()));
            CONJURE_TRY(model_base::record_edit(context, id, before, text));
            const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(text.data()), text.size());
            CONJURE_TRY_ASSIGN(auto markers, prefab_changes(context, root, id, document.value().archive.get()));
            const core::result<void> written = database->vfs().write_file_atomic(*filePath, bytes);
            if (!written.has_value()) {
                return io_error(std::format("cannot write '{}': {}", *filePath, written.get_error().message()));
            }
            note_asset_write(context, *assetPath, bytes);
            CONJURE_TRY(import_now(context, *database, id));
            refresh_imported_asset(context, id);
            const std::string guid = markers->root.to_string();
            markers->restore(context, false);
            // The previous file content, base64 encoded through asset.restore's contract.
            const std::string encoded = base64_encode(previous.value());
            command_outcome outcome = {};
            outcome.label = std::format("Apply prefab '{}'", scene.name_of(root).to_string());
            outcome.result = core::json::object({{"uuid", id.to_string()}, {"path", *assetPath}, {"guid", guid}});
            outcome.inverse = command_inverse{"asset.restore", core::json::object({
              {"path", *assetPath},
              {"contentBase64", encoded},
            })};
            guard_asset_write(context, *outcome.inverse, id, *assetPath, text, before, std::move(markers));
            // Recapturing on redo would allocate different guids and invalidate this very step's file stamp.
            outcome.replay = command_request{"asset.restore", core::json::object({
              {"path", *assetPath}, {"contentBase64", base64_encode(bytes)},
            })};
            return outcome;
        }

        core::result<command_outcome> step_by_text(
          editor_context &context,
          ecs::entity root,
          scene::scene_step step,
          const scene::copy_change *only = nullptr
        );

        /// <summary>
        /// Replaces the instance holding 'entity' with a fresh one from prefab 'id', unless the entity was destroyed
        /// or no longer belongs to an instance of that prefab (STALE_STATE). The instance is reverted as it is at
        /// completion: the overrides counted and dropped are the ones it has then.
        /// </summary>
        core::result<command_outcome> finish_revert(
          ecs::entity entity,
          const assets::asset_id &id,
          editor_context &context,
          const scene::prefab_asset &asset
        ) {
            (void) asset;
            scene::scene &scene = context.scene();
            if (!scene.contains(entity)) {
                return stale("prefab.revert", "the entity was destroyed");
            }
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            const scene::prefab_instance *instance = nullptr;
            if (!root.is_null()) {
                instance = scene.world().get<const scene::prefab_instance>(root);
            }
            if (instance == nullptr || instance->prefab.id() != id) {
                return stale("prefab.revert", "the entity stopped being part of an instance of the prefab");
            }
            if (steps_go_by_text(context)) {
                return step_by_text(context, root, scene::scene_step::REVERT);
            }
            CONJURE_TRY_ASSIGN(const u32 overrides, prefab_override_count(scene, root));
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, root));
            const std::string name = scene.name_of(root).to_string();
            // Keep the pre-Revert archive and the identities of members about to be removed.
            const u32 position = tree_position(scene, root);
            CONJURE_TRY_ASSIGN(command_inverse before, restore_inverse(scene, root, position));
            auto links = capture_links(context, std::span(&root, 1), std::span(&before, 1), true);
            // A nested prefab placed twice can repeat the same link. A match by first occurrence
            // could give one wheel the other wheel's links after a deletion or a reorder.
            const auto members = [&](ecs::entity instanceRoot) {
                std::unordered_map<core::uuid, ecs::entity> unique = {};
                const ecs::world &world = scene.world();
                scene.tree().for_each_in_subtree(instanceRoot, [&](ecs::entity member) {
                    const auto *link = world.get<scene::prefab_link>(member);
                    // A script may have brought a part from another instance. Its old key no longer identifies it.
                    if (link != nullptr && !link->assetGuid.is_null() &&
                      !scene::prefab::link_owner(scene, member).is_null()) {
                        auto [row, first] = unique.emplace(link->assetGuid, member);
                        if (!first) {
                            row->second = ecs::NULL_ENTITY;
                        }
                    }
                });
                return unique;
            };
            std::unordered_map<core::uuid, core::uuid> prior = {};
            for (const auto &[key, member] : members(root)) {
                if (!member.is_null() && member != root) {
                    if (const auto identity = scene.guid_of(member)) {
                        prior.emplace(key, *identity);
                    }
                }
            }
            const core::result<void> reverted = scene::prefab::revert(scene, root);
            if (!reverted.has_value()) {
                // scene::prefab::revert checks what it could refuse while the instance still exists: nothing changed.
                if (reverted.get_error().is(scene::scene_error::HIERARCHY_TOO_DEEP)) {
                    return invalid_args(std::format(
                      "'{}' can't be reverted. Its hierarchy would exceed {} levels.", name, scene::MAX_HIERARCHY_DEPTH
                    ));
                }
                return wrap(reverted.get_error());
            }
            const ecs::entity created = scene.find_guid(core::uuid::parse(guid).value_or(core::uuid()));
            const auto archive = [&]() -> core::result<command_inverse> {
                if (created.is_null()) {
                    return internal("the reverted instance lost its root's guid");
                }
                for (const auto &[key, member] : members(created)) {
                    const auto original = prior.find(key);
                    if (!member.is_null() && member != created && original != prior.end()) {
                        CONJURE_TRY(scene.set_guid(member, original->second));
                    }
                }
                return restore_inverse(scene, created, position);
            };
            auto after = archive();
            if (!after.has_value()) {
                // D4: a failed command leaves nothing behind, so the instance as it was comes back.
                if (!created.is_null()) {
                    (void) scene.destroy_now(created);
                }
                const core::result<ecs::entity> restored = apply_restore_inverse(scene, before);
                if (!restored.has_value()) {
                    CONJURE_LOG_ERROR(
                      LOG_EDITOR,
                      "prefab.revert: putting back '{}' failed: {}",
                      name,
                      restored.get_error().message()
                    );
                } else {
                    restore_links(context, links, true);
                    repair_links(context);
                }
                return after.get_error();
            }
            remember_revert(context, links, created);
            // The undo destroys the reverted instance and restores the old one with every guid it had; the redo does
            // the same with the reverted one, so it lands on the guids this run gave it.
            const command_inverse destroy = {"entity.destroy", core::json::object({{"entity", guid}})};
            const std::array<command_inverse, 2> undo = {destroy, before};
            const std::array<command_inverse, 2> redo = {destroy, std::move(after).value()};
            command_outcome outcome = {};
            outcome.label = std::format("Revert prefab '{}'", name);
            outcome.result = core::json::object({
              {"guid", guid},
              {"entities", scene.tree().subtree_size(created)},
              {"overrides", overrides},
            });
            outcome.inverse = command_inverse{"editor.batch", batch_args(undo, "Undo revert")};
            outcome.inverse->links = std::move(links);
            command_request replay = {};
            replay.name = "editor.batch";
            replay.args = batch_args(redo, "Revert prefab");
            outcome.replay = std::move(replay);
            return outcome;
        }

        /*-------------------------------------------------------------------*/
        // Steps on a Scene Whose Text Names Its Parts

        /// <summary>
        /// The texts of the project's prefab files, read when a plan asks for one: an Unpack asks while a prefab
        /// inside the copy is missing, for what the files around it change there. A file from before version 2 is
        /// read as the text it has in version 2 (scene::read_prefab_text, scene::read_scene_file_text), tied to
        /// the prefabs it holds as they are published now: the same text it was tied by when it loaded. It has no
        /// text when a prefab it holds is missing, or when that text would not look as the file does.
        /// </summary>
        class project_texts {
            public:
                project_texts(editor_context &context, const assets::asset_database &database) :
                    mDatabase(&database),
                    mPublished(scene::published_prefabs(context.assets())),
                    mRegistry(&context.components()) {}

                // Start a fresh dependency walk at the proposed root. A back edge to the source must fail
                // even if its last saved version or a published copy of it could still be read.
                [[nodiscard]] core::result<scene::prefab_draft> draft(
                  const assets::asset_id &id,
                  std::string bytes,
                  std::string_view path
                ) {
                    mPublished = {};
                    mJoining.push_back(id);
                    auto result = scene::read_prefab_draft(id, std::move(bytes), path, trees(), *mRegistry);
                    mJoining.pop_back();
                    if (!mHoldThemselves.empty()) {
                        return invalid_args("This prefab contains itself. Remove the circular reference first.");
                    }
                    if (!mProblem.empty()) {
                        return invalid_args(mProblem);
                    }
                    return result;
                }

                [[nodiscard]] scene::prefab_texts lookup() noexcept {
                    return {.find = &project_texts::find, .user = this};
                }

                /// <summary>
                /// Finds a prefab's tree as it is published, and for a prefab that is not loaded the tree its file
                /// joins to with the prefabs inside it, found the same way. So a prefab that nothing in the open
                /// scene uses is found as well, and only one whose file is missing or can't be read is not.
                /// </summary>
                [[nodiscard]] scene::prefab_lookup trees() noexcept {
                    return {.find = &project_texts::tree, .user = this};
                }

                [[nodiscard]] std::shared_ptr<const scene::joined_tree> tree_of(const assets::asset_id &prefab) {
                    if (mPublished.find != nullptr) {
                        std::shared_ptr<const scene::joined_tree> published = mPublished.find(mPublished.user, prefab);
                        if (published != nullptr) {
                            return published;
                        }
                    }
                    const auto joined = mJoined.find(prefab);
                    if (joined != mJoined.end()) {
                        return joined->second;
                    }
                    // A prefab whose file holds it again, directly or through others, has no tree: the join of one
                    // asks for the next, and would never end. So has every prefab on the way round.
                    const auto onTheWay = std::ranges::find(mJoining, prefab);
                    if (onTheWay != mJoining.end()) {
                        mHoldThemselves.insert(onTheWay, mJoining.end());
                        return nullptr;
                    }
                    if (mPublished.find == nullptr && mReading.size() + mJoining.size() >=
                      scene::MAX_PREFAB_PATH_LENGTH) {
                        mProblem = "The prefabs are nested too deeply.";
                        return nullptr;
                    }
                    const entry &read = of(prefab);
                    if (read.text == nullptr) {
                        if (mPublished.find == nullptr && mProblem.empty()) {
                            mProblem = std::format("Cannot open prefab {}. {}", prefab.to_string(), read.why);
                        }
                        return nullptr;
                    }
                    mJoining.push_back(prefab);
                    core::result<scene::join_result> made = scene::join(*read.text, trees(), *mRegistry);
                    mJoining.pop_back();
                    if (mHoldThemselves.contains(prefab)) {
                        return mJoined.insert_or_assign(prefab, nullptr).first->second;
                    }
                    if (!made.has_value()) {
                        if (mPublished.find == nullptr && mProblem.empty()) {
                            mProblem = std::string(made.get_error().message());
                        }
                        return nullptr;
                    }
                    return mJoined
                      .insert_or_assign(
                        prefab,
                        std::make_shared<const scene::joined_tree>(std::move(made).value().tree)
                      )
                      .first->second;
                }

                /// <summary>
                /// A prefab's or a scene's file as it was read, with its text of today. An older file's text is
                /// the one that shows the same with the prefabs as they are published now.
                /// </summary>
                struct entry {
                    std::string bytes = "";                             // the file as it stands
                    std::unique_ptr<scene::prefab_file> text = nullptr; // null: not there, or it can't be read
                    std::string why = "";                               // why there is no text
                    bool older = false;                                 // the file is from before version 2
                };

                [[nodiscard]] const entry &of(const assets::asset_id &file, bool isScene = false) {
                    const auto known = mRead.find(file);
                    if (known != mRead.end()) {
                        return known->second;
                    }
                    // A file that holds itself through others has no text: nobody could join it.
                    if (!mReading.insert(file).second) {
                        return mHoldsItself;
                    }
                    entry made = read(file, isScene);
                    mReading.erase(file);
                    return mRead.emplace(file, std::move(made)).first->second;
                }

            private:
                const assets::asset_database *mDatabase = nullptr;
                scene::prefab_lookup mPublished = {};
                const ecs::component_registry *mRegistry = nullptr;
                std::unordered_map<assets::asset_id, entry> mRead = {};
                std::unordered_set<assets::asset_id> mReading = {};
                std::unordered_map<assets::asset_id, std::shared_ptr<const scene::joined_tree>> mJoined = {};
                std::vector<assets::asset_id> mJoining = {};                    // the joins that are under way
                std::unordered_set<assets::asset_id> mHoldThemselves = {};      // prefabs found inside themselves
                const entry mHoldsItself = {.why = "it holds itself"};
                std::string mProblem = {};

                [[nodiscard]] static const scene::prefab_file *find(void *user, const assets::asset_id &prefab) {
                    return static_cast<project_texts *>(user)->of(prefab).text.get();
                }

                [[nodiscard]] static std::shared_ptr<const scene::joined_tree> tree(
                  void *user,
                  const assets::asset_id &prefab
                ) {
                    return static_cast<project_texts *>(user)->tree_of(prefab);
                }

                [[nodiscard]] entry read(const assets::asset_id &file, bool isScene) {
                    entry made = {};
                    const std::optional<std::string> path = mDatabase->file_path_of(file);
                    if (!path.has_value()) {
                        made.why = "it has no file";
                        return made;
                    }
                    core::result<std::vector<std::byte>> bytes = source_files(*mDatabase, file).read_file(*path);
                    if (!bytes.has_value()) {
                        made.why = std::string(bytes.get_error().message());
                        return made;
                    }
                    made.bytes.assign(reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size());
                    std::string_view text = made.bytes;
                    if (text.starts_with("\xEF\xBB\xBF")) {
                        text.remove_prefix(3);
                    }
                    const core::result<core::json::document> parsed = core::json::document::parse(text);
                    if (!parsed.has_value()) {
                        made.why = std::string(parsed.get_error().message());
                        return made;
                    }
                    made.older =
                      scene::read_file_version(parsed.value().root()).value_or(0) < scene::NESTED_FORMAT_VERSION;
                    core::result<scene::prefab_file> read = isScene ?
                      scene::read_scene_file_text(parsed.value().root(), *path, trees(), *mRegistry) :
                      scene::read_prefab_text(parsed.value().root(), *path, trees(), *mRegistry);
                    if (read.has_value()) {
                        made.text = std::make_unique<scene::prefab_file>(std::move(read).value());
                    } else {
                        made.why = std::string(read.get_error().message());
                    }
                    return made;
                }
        };

        using filing::older_files;

        class older_file_search {
            public:
                older_file_search(
                  editor_context &context,
                  const assets::asset_database &database,
                  project_texts &texts
                ) :
                    mContext(&context), mDatabase(&database), mTexts(&texts) {}

                [[nodiscard]] older_files around(const assets::asset_id &applied) {
                    // The applied prefab is written as a file of today whatever is inside it.
                    mAnswers[applied] = answer::YES;
                    // Every file that holds the applied prefab, directly or through others.
                    std::vector<assets::asset_id> pending = {applied};
                    std::unordered_set<assets::asset_id> seen = {applied};
                    std::vector<assets::asset_id> holders = {};
                    for (usize index = 0; index < pending.size(); ++index) {
                        for (const assets::asset_id &user : mDatabase->dependents_of(pending[index])) {
                            if (seen.insert(user).second && (is_prefab(user) || is_scene(user))) {
                                pending.push_back(user);
                                holders.push_back(user);
                            }
                        }
                    }
                    older_files found = {};
                    found.name = prefab_name(*mDatabase, applied);
                    std::vector<assets::asset_id> order = {};
                    std::unordered_set<assets::asset_id> placed = {applied};
                    for (const assets::asset_id &holder : holders) {
                        // A file that was a file of today when it was read last, and hasn't changed since, isn't
                        // read again: a level can be large, and every Apply asks about every file around the prefab.
                        const std::optional<core::vfs::file_stat> stamp = stamp_of(holder);
                        if (stamp.has_value() &&
                            mContext->is_file_of_today(holder, stamp->size, stamp->writeTimeNanoseconds)) {
                            continue;
                        }
                        const project_texts::entry &entry = entry_of(holder);
                        if (!entry.older) {
                            if (entry.text == nullptr) {
                                // Nobody could read it, so nobody knows which kind of file it is: it is named.
                                found.unread.emplace_back(
                                  mDatabase->asset_path_of(holder).value_or(holder.to_string()),
                                  entry.why
                                );
                            } else if (stamp.has_value()) {
                                mContext->note_file_of_today(holder, stamp->size, stamp->writeTimeNanoseconds);
                            }
                            continue;
                        }
                        if (can_convert(holder)) {
                            place(holder, placed, order);
                        } else {
                            found.stayed.emplace_back(
                              mDatabase->asset_path_of(holder).value_or(holder.to_string()),
                              why_it_stays(holder)
                            );
                        }
                    }
                    // The applied prefab is written as a file of today: so are the older files with copies in it.
                    for (const assets::asset_id &inner : mDatabase->dependencies_of(applied)) {
                        if (holds_copies(inner) && can_convert(inner)) {
                            place(inner, placed, order);
                        }
                    }
                    // 'order' has every file after the files inside it. They are written the other way round.
                    for (auto id = order.rbegin(); id != order.rend(); ++id) {
                        const std::optional<std::string> path = mDatabase->asset_path_of(*id);
                        const project_texts::entry &entry = entry_of(*id);
                        const core::result<std::string> text = scene::write_prefab_file(*entry.text);
                        if (!path.has_value() || !text.has_value()) {
                            found.stayed.emplace_back(
                              path.value_or(id->to_string()),
                              text.has_value() ? "it has no file" : std::string(text.get_error().message())
                            );
                            continue;
                        }
                        filing::file file = {};
                        file.path = *path;
                        file.id = *id;
                        file.before = filing::contents_of(entry.bytes);
                        file.after = filing::contents_of(text.value());
                        file.is = is_scene(*id) ? filing::role::CONVERTED_SCENE : filing::role::CONVERTED;
                        (is_scene(*id) ? found.scenes : found.prefabs).push_back(*path);
                        found.files.push_back(std::move(file));
                    }
                    return found;
                }

                /// <summary>
                /// True for a prefab's or a scene's file from before version 2 that can't be written as one of
                /// today: nobody can read it, it may not be written, or it would not look as it does.
                /// </summary>
                [[nodiscard]] bool stays_older(const assets::asset_id &file) {
                    return (is_prefab(file) || is_scene(file)) && entry_of(file).older && !can_convert(file);
                }

            private:
                enum class answer : u8 { ASKING, YES, NO };

                editor_context *mContext = nullptr;
                const assets::asset_database *mDatabase = nullptr;
                project_texts *mTexts = nullptr;
                std::unordered_map<assets::asset_id, answer> mAnswers = {};

                [[nodiscard]] bool is_type(const assets::asset_id &file, assets::asset_type_id type) const {
                    const std::optional<assets::asset_record> record = mDatabase->find(file);
                    return record.has_value() && !record->is_sub_asset() && record->type == type;
                }

                [[nodiscard]] bool is_prefab(const assets::asset_id &file) const {
                    return is_type(file, assets::asset_type_traits<scene::prefab_asset>::id());
                }

                [[nodiscard]] bool is_scene(const assets::asset_id &file) const {
                    return is_type(file, assets::asset_type_traits<scene::scene_asset>::id());
                }

                [[nodiscard]] const project_texts::entry &entry_of(const assets::asset_id &file) {
                    return mTexts->of(file, is_scene(file));
                }

                [[nodiscard]] std::optional<core::vfs::file_stat> stamp_of(const assets::asset_id &file) const {
                    const std::optional<std::string> onDisk = mDatabase->file_path_of(file);
                    if (!onDisk.has_value()) {
                        return std::nullopt;
                    }
                    core::result<core::vfs::file_stat> stat = mDatabase->vfs().stat(*onDisk);
                    return stat.has_value() ? std::optional(stat.value()) : std::nullopt;
                }

                /// <summary>
                /// Why an older file can't be written as one of today, in words for the Console: the first of
                /// can_convert's conditions that doesn't hold.
                /// </summary>
                [[nodiscard]] std::string why_it_stays(const assets::asset_id &file) {
                    const project_texts::entry &entry = entry_of(file);
                    if (entry.text == nullptr) {
                        // A prefab it holds that nobody can read says more than the reader's own words.
                        for (const assets::asset_id &inner : mDatabase->dependencies_of(file)) {
                            const bool known = mDatabase->find(inner).has_value();
                            if ((known && !is_prefab(inner)) || mTexts->tree_of(inner) != nullptr) {
                                continue;
                            }
                            return std::format(
                              "'{}' {}",
                              prefab_name(*mDatabase, inner),
                              !known || entry_of(inner).bytes.empty() ? "is missing" : "can't be read"
                            );
                        }
                        return entry.why;
                    }
                    const std::optional<std::string> path = mDatabase->asset_path_of(file);
                    const std::optional<std::string> onDisk = mDatabase->file_path_of(file);
                    if (!path.has_value() || !onDisk.has_value()) {
                        return "it has no file";
                    }
                    if (!require_writable(*mContext, *path).has_value()) {
                        return "its folder can't be written";
                    }
                    if (is_read_only_file(mDatabase->vfs(), *onDisk)) {
                        return "it is read-only";
                    }
                    for (const assets::asset_id &inner : mDatabase->dependencies_of(file)) {
                        if (holds_copies(inner) && !can_convert(inner)) {
                            return std::format("'{}' inside it stays an older file", prefab_name(*mDatabase, inner));
                        }
                    }
                    return "it can't be written as a file of today";
                }

                /// <summary>
                /// True for an older prefab with a copy inside it, and for one nobody can say that about.
                /// </summary>
                [[nodiscard]] bool holds_copies(const assets::asset_id &file) {
                    if (!is_prefab(file)) {
                        return false;
                    }
                    const project_texts::entry &entry = entry_of(file);
                    return entry.older && (entry.text == nullptr || !entry.text->instances.empty());
                }

                /// <summary>
                /// An older file can be written as one of today when its text of today is there, the file may be
                /// written, and the same holds for every older prefab with copies inside it.
                /// </summary>
                [[nodiscard]] bool can_convert(const assets::asset_id &file) {
                    const auto [known, asked] = mAnswers.try_emplace(file, answer::ASKING);
                    if (!asked) {
                        return known->second == answer::YES;
                    }
                    const project_texts::entry &entry = entry_of(file);
                    const std::optional<std::string> path = mDatabase->asset_path_of(file);
                    const std::optional<std::string> onDisk = mDatabase->file_path_of(file);
                    bool can = entry.text != nullptr && path.has_value() && onDisk.has_value() &&
                      require_writable(*mContext, *path).has_value() &&
                      !is_read_only_file(mDatabase->vfs(), *onDisk);
                    if (can) {
                        for (const assets::asset_id &inner : mDatabase->dependencies_of(file)) {
                            if (holds_copies(inner) && !can_convert(inner)) {
                                can = false;
                                break;
                            }
                        }
                    }
                    mAnswers[file] = can ? answer::YES : answer::NO;
                    return can;
                }

                void place(
                  const assets::asset_id &file,
                  std::unordered_set<assets::asset_id> &placed,
                  std::vector<assets::asset_id> &order
                ) {
                    if (!placed.insert(file).second) {
                        return;
                    }
                    // The files inside it first: older holders of the applied prefab, and other older prefabs
                    // with copies in them.
                    for (const assets::asset_id &inner : mDatabase->dependencies_of(file)) {
                        if (holds_copies(inner) && can_convert(inner)) {
                            place(inner, placed, order);
                        }
                    }
                    order.push_back(file);
                }
        };

        core::result<scene::planned_prefab> plan_created(
          editor_context &context,
          ecs::entity root,
          const assets::asset_id &id,
          std::string_view name
        ) {
            CONJURE_TRY_ASSIGN(const assets::asset_database *database, commands_prefab_require_database(context));
            project_texts texts(context, *database);
            core::result<scene::planned_prefab> planned = scene::plan_scene_create(
              context.scene(),
              *context.kept_scene_text(),
              root,
              id,
              name,
              texts.lookup(),
              scene::published_prefabs(context.assets())
            );
            if (!planned.has_value()) {
                return wrap(planned.get_error());
            }
            return planned;
        }

        [[nodiscard]] core::result<scene::prefab_file> parse_scene_text(std::string_view text, std::string_view name) {
            core::result<core::json::document> parsed = core::json::document::parse(text);
            if (!parsed.has_value()) {
                return wrap(parsed.get_error());
            }
            core::result<scene::prefab_file> file = scene::read_prefab_file(parsed.value().root(), name);
            if (!file.has_value()) {
                return wrap(file.get_error());
            }
            return file;
        }

        /// <summary>
        /// Brings the open scene to 'text' (scene::bring_scene_to_text), and keeps what the text says from then on.
        /// An entity whose part the text still names stays the same entity, so the selection, a reference, and
        /// every other undo step go on naming it.
        /// </summary>
        // The entities that go are remembered for the links that lead to them (note_brought): 'links' is the
        // record of a step, and null for History's own half, whose record the dispatcher publishes.
        // A step that changed a prefab's file too hands in TODAY: its text is written for the prefabs as they are
        // published now, and a prefab that publishes nothing at the moment keeps the version its copies show.
        [[nodiscard]] core::result<void> bring_open_scene(
          editor_context &context,
          const scene::prefab_file &text,
          std::shared_ptr<entity_links> *links = nullptr,
          text_versions versions = text_versions::SHOWN
        ) {
            const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            const scene::prefab_lookup published = scene::published_prefabs(context.assets());
            scene::scene_text today = {};
            if (versions == text_versions::TODAY) {
                today = *kept;
                today.file = text;
                for (scene::joined_version &version : today.joinedWith) {
                    std::shared_ptr<const scene::joined_tree> tree =
                      published.find != nullptr ? published.find(published.user, version.prefab) : nullptr;
                    if (tree != nullptr) {
                        version.tree = std::move(tree);
                        version.bare = false;
                    }
                }
            }
            core::result<scene::brought_scene> brought = scene::bring_scene_to_text(
              context.scene(),
              versions == text_versions::TODAY ? today : *kept,
              text,
              published,
              context.assets()
            );
            if (!brought.has_value()) {
                return wrap(brought.get_error());
            }
            context.selection().remove(brought.value().destroyed);
            context.assets_of_scene().hold(brought.value().bound);
            note_brought(context, brought.value().destroyed, brought.value().gone, brought.value().created, links);
            context.keep_scene_text(std::make_shared<const scene::scene_text>(std::move(brought.value().kept)));
            return core::result<void>::success();
        }

        [[nodiscard]] std::string canonical(const core::json::value &item) {
            return item.is_valid() ? core::json::document::from_value(item).to_canonical_string() : std::string();
        }

        /// <summary>
        /// The entries of one section of a scene's text, each under what tells it from the others: an entry of a
        /// list under the part or the guid it names, a member of an object under its name. Empty for a section
        /// that is missing.
        /// </summary>
        [[nodiscard]] std::map<std::string, core::json::value> entries_of(const core::json::value &section) {
            std::map<std::string, core::json::value> entries = {};
            if (section.is_array()) {
                for (const core::json::value entry : section) {
                    const core::json::value part = entry["part"];
                    const core::json::value guid = entry["guid"];
                    entries.emplace(canonical(part.is_valid() ? part : guid.is_valid() ? guid : entry), entry);
                }
            } else if (section.is_object()) {
                for (const auto &[name, entry] : section.members()) {
                    entries.emplace(std::string(name), entry);
                }
            }
            return entries;
        }

        [[nodiscard]] bool holds_entries(const core::json::value &section) {
            return section.is_array() || section.is_object();
        }

        /// <summary>
        /// What a step changed in the scene's text: one row for each entry that differs between 'before' and
        /// 'after', with the section it is in, its key there, and what it "was" and is "now" (either is left out
        /// for an entry that one text does not have). A member that holds no entries is one row as a whole. A step
        /// on a copy changes that copy's entries, so the record is as large as the copy and not as the scene.
        /// </summary>
        [[nodiscard]] core::result<core::json::document> text_changes(std::string_view before, std::string_view after) {
            const core::result<core::json::document> was = core::json::document::parse(before);
            const core::result<core::json::document> now = core::json::document::parse(after);
            if (!was.has_value() || !now.has_value() || !was->root().is_object() || !now->root().is_object()) {
                return internal("the scene's text could not be read again");
            }
            std::vector<std::string> sections = {};
            for (const core::json::value text : {was->root(), now->root()}) {
                for (const auto &[name, member] : text.members()) {
                    if (std::find(sections.begin(), sections.end(), name) == sections.end()) {
                        sections.emplace_back(name);
                    }
                }
            }
            core::json::document rows = core::json::document::array();
            const auto add_row = [&](
              std::string_view section,
              const std::string *key,
              const core::json::value &left,
              const core::json::value &right
            ) {
                if (canonical(left) == canonical(right)) {
                    return;
                }
                core::json::document row = core::json::document::object();
                row.set("in", section);
                if (key != nullptr) {
                    row.set("key", std::string_view(*key));
                }
                if (left.is_valid()) {
                    row.set("was", left);
                }
                if (right.is_valid()) {
                    row.set("now", right);
                }
                rows.push_back(row);
            };
            for (const std::string &section : sections) {
                const core::json::value left = was->root()[section];
                const core::json::value right = now->root()[section];
                const bool byEntry = (holds_entries(left) || holds_entries(right)) &&
                  (!left.is_valid() || !right.is_valid() || left.type() == right.type());
                if (!byEntry) {
                    add_row(section, nullptr, left, right);
                    continue;
                }
                const std::map<std::string, core::json::value> lefts = entries_of(left);
                const std::map<std::string, core::json::value> rights = entries_of(right);
                for (const auto &[key, entry] : lefts) {
                    const auto other = rights.find(key);
                    add_row(section, &key, entry, other != rights.end() ? other->second : core::json::value{});
                }
                for (const auto &[key, entry] : rights) {
                    if (!lefts.contains(key)) {
                        add_row(section, &key, core::json::value{}, entry);
                    }
                }
            }
            return rows;
        }

        /// <summary>
        /// The same rows the other way round: what a step's Undo puts back.
        /// </summary>
        [[nodiscard]] core::json::document turned(const core::json::value &rows) {
            core::json::document out = core::json::document::array();
            for (const core::json::value row : rows) {
                core::json::document other = core::json::document::object();
                other.set("in", row["in"]);
                if (row["key"].is_valid()) {
                    other.set("key", row["key"]);
                }
                if (row["now"].is_valid()) {
                    other.set("was", row["now"]);
                }
                if (row["was"].is_valid()) {
                    other.set("now", row["was"]);
                }
                out.push_back(other);
            }
            return out;
        }

        // Entries have distinct keys in map order. Repeated document::set would search the growing
        // reference or migration object from its start for every insertion.
        template <typename Entry>
        [[nodiscard]] core::result<core::json::document> prefab_section(
          bool list,
          const std::map<std::string, Entry> &entries
        ) {
            if (list) {
                core::json::document made = core::json::document::array();
                for (const auto &[key, entry] : entries) {
                    made.push_back(entry);
                }
                return made;
            }
            core::json::writer writer = {};
            writer.begin_object();
            for (const auto &[key, entry] : entries) {
                writer.key(key);
                if constexpr (std::is_same_v<Entry, core::json::value>) {
                    writer.write_raw_json(core::json::document::from_value(entry).to_string());
                } else {
                    writer.write_raw_json(entry.to_string());
                }
            }
            writer.end_object();
            auto made = core::json::document::parse(writer.finish());
            if (!made.has_value()) {
                return internal("the scene's text could not be read again");
            }
            return made;
        }

        /// <summary>
        /// The scene's text of now with the rows of a step put into it: each entry that is as the step left it
        /// ("was") becomes what the row says ("now"). Everything the rows do not name stays as it is, so what was
        /// done elsewhere in the scene since the step is not taken back with it. STALE_STATE when an entry is no
        /// longer as the step left it: somebody changed the same part since.
        /// </summary>
        [[nodiscard]] core::result<scene::prefab_file> text_with_rows(
          std::string_view current,
          const core::json::value &rows,
          std::string_view name
        ) {
            const core::result<core::json::document> text = core::json::document::parse(current);
            if (!text.has_value() || !text->root().is_object()) {
                return internal("the scene's text could not be read again");
            }
            const auto stale = [&](const core::json::value &row) {
                return core::make_error(
                  protocol_error_code::STALE_STATE,
                  "scene.restore_text: the scene changed in the same place since ('{}'{}{}), so the step is not "
                  "taken over it",
                  row["in"].as_string(),
                  row["key"].is_valid() ? " " : "",
                  row["key"].as_string()
                );
            };
            // An entry without the number of its place among its siblings. Two entries that are the same without it
            // stand at the same place, after the same sibling: the number only sorts them there, and whoever
            // writes the text may have given that place another one since.
            const auto unnumbered = [](const core::json::value &entry) {
                if (!entry.is_object() || !entry.contains("order")) {
                    return canonical(entry);
                }
                core::json::document plain = core::json::document::from_value(entry);
                plain.erase("order");
                return plain.to_canonical_string();
            };
            const auto same_place = [](const core::json::value &left, const core::json::value &right) {
                return left.is_object() && right.is_object() && left.contains("order") && right.contains("order") &&
                  canonical(left["parent"]) == canonical(right["parent"]) &&
                  canonical(left["after"]) == canonical(right["after"]);
            };
            // The lists of a scene's text. A section the text of now leaves out is known by its name.
            const auto is_list = [](std::string_view section) {
                return section == "entities" || section == "instances" || section == "changes" || section == "guids";
            };
            std::vector<std::string> order = {};
            std::map<std::string, std::vector<core::json::value>> bySection = {};
            for (const core::json::value row : rows) {
                if (!row.is_object() || !row["in"].is_string()) {
                    return invalid_args("entries: each row names the section it is in");
                }
                const std::string section(row["in"].as_string());
                if (!bySection.contains(section)) {
                    order.push_back(section);
                }
                bySection[section].push_back(row);
            }
            // The entries of now that differ from what their row says they were in that number alone, under their
            // keys. What the step puts at the same place keeps the number of now, in whatever list it stands.
            std::map<std::string, core::json::value> renumbered = {};
            for (const std::string &section : order) {
                const core::json::value have = text->root()[section];
                if (!holds_entries(have)) {
                    continue;
                }
                const std::map<std::string, core::json::value> entries = entries_of(have);
                for (const core::json::value &row : bySection.at(section)) {
                    const auto found =
                      row["key"].is_string() ? entries.find(std::string(row["key"].as_string())) : entries.end();
                    if (found != entries.end() && row["was"].is_valid() &&
                        canonical(found->second) != canonical(row["was"]) &&
                        unnumbered(found->second) == unnumbered(row["was"])) {
                        renumbered.emplace(found->first, found->second);
                    }
                }
            }
            std::deque<core::json::document> numbered = {};
            std::map<std::string, core::json::document> rebuilt = {};
            std::set<std::string> removed = {};
            for (const std::string &section : order) {
                const core::json::value have = text->root()[section];
                const std::vector<core::json::value> &changes = bySection.at(section);
                if (!changes.front()["key"].is_valid()) {
                    const core::json::value &row = changes.front();
                    if (changes.size() != 1 || canonical(have) != canonical(row["was"])) {
                        return stale(row);
                    }
                    if (row["now"].is_valid()) {
                        rebuilt.emplace(section, core::json::document::from_value(row["now"]));
                    } else {
                        removed.insert(section);
                    }
                    continue;
                }
                const bool list = have.is_valid() ? have.is_array() : is_list(section);
                if (have.is_valid() && !holds_entries(have)) {
                    return stale(changes.front());
                }
                std::map<std::string, core::json::value> entries = entries_of(have);
                std::map<std::string, core::json::value> added = {};
                for (const core::json::value &row : changes) {
                    if (!row["key"].is_string()) {
                        return invalid_args("entries: a row of a section with entries has a key");
                    }
                    const std::string key(row["key"].as_string());
                    const auto found = entries.find(key);
                    const core::json::value now = found != entries.end() ? found->second : core::json::value{};
                    const bool same = canonical(now) == canonical(row["was"]) ||
                      (now.is_valid() && row["was"].is_valid() && unnumbered(now) == unnumbered(row["was"]));
                    if (!same || added.contains(key)) {
                        return stale(row);
                    }
                    if (found != entries.end()) {
                        entries.erase(found);
                    }
                    const auto kept = renumbered.find(key);
                    if (kept != renumbered.end() && same_place(row["now"], kept->second)) {
                        numbered.push_back(core::json::document::from_value(row["now"]));
                        numbered.back().set("order", kept->second["order"]);
                        added.emplace(key, numbered.back().root());
                    } else if (row["now"].is_valid()) {
                        added.emplace(key, row["now"]);
                    }
                }
                entries.merge(added);
                CONJURE_TRY_ASSIGN(auto made, prefab_section(list, entries));
                rebuilt.emplace(section, std::move(made));
            }
            core::json::document out = core::json::document::object();
            for (const auto &[section, member] : text->root().members()) {
                const auto changed = rebuilt.find(std::string(section));
                if (changed != rebuilt.end()) {
                    out.set(section, changed->second);
                    rebuilt.erase(changed);
                } else if (!removed.contains(std::string(section))) {
                    out.set(section, member);
                }
            }
            for (const auto &[section, member] : rebuilt) {
                out.set(section, member);
            }
            core::result<scene::prefab_file> file = scene::read_prefab_file(out.root(), name);
            if (!file.has_value()) {
                return wrap(file.get_error());
            }
            return file;
        }

        // An Apply While the Game Plays
        //
        // Such an Apply is planned against the game's scene, and its rows say what it did to that scene's text.
        // Stop brings back the scene of before Play, which says other things where the game changed a copy. So the
        // rows are fitted to it, three ways: where the scene of before says what the game's scene said when it was
        // applied, the prefab's file has that value now, and the entry becomes what the Apply left of it. Where it
        // says something else, that is the copy's own change and stays. One thing goes with the Apply whatever the
        // scene says: a part of its own that the prefab took. The prefab's file has that part now, so it would stand
        // twice in the copy; what it had before Play, and the file does not have, stays as the copy's change on it.

        [[nodiscard]] core::json::value member_of(const core::json::value &entry, std::string_view name) {
            return entry.is_object() ? entry[name] : core::json::value{};
        }

        /// <summary>
        /// An entry without the number of its place among its siblings: whoever writes the text may have given
        /// the same place another number.
        /// </summary>
        [[nodiscard]] std::string unnumbered_text(const core::json::value &entry) {
            if (!entry.is_object() || !entry.contains("order")) {
                return canonical(entry);
            }
            core::json::document plain = core::json::document::from_value(entry);
            plain.erase("order");
            return plain.to_canonical_string();
        }

        /// <summary>
        /// One value fitted: what the scene of before Play says ('ours') stays where it differs from what the game's
        /// scene said ('was'), and becomes what the Apply left ('now') where it is the same. A value that is not
        /// valid is one that is not there.
        /// </summary>
        [[nodiscard]] core::json::value fitted(
          const core::json::value &ours,
          const core::json::value &was,
          const core::json::value &now
        ) {
            return canonical(ours) == canonical(was) ? now : ours;
        }

        /// <summary>
        /// The components of a change entry fitted. A component for which every text gives fields ("set") is
        /// fitted field by field: a game moves a part whose colour was set before Play, and the colour still went
        /// into the file. Any other component is fitted as a whole.
        /// </summary>
        [[nodiscard]] core::json::document fitted_components(
          const core::json::value &ours,
          const core::json::value &was,
          const core::json::value &now
        ) {
            const auto names_of = [](std::initializer_list<core::json::value> objects) {
                std::set<std::string> names = {};
                for (const core::json::value &object : objects) {
                    if (object.is_object()) {
                        for (const auto &[name, member] : object.members()) {
                            names.emplace(name);
                        }
                    }
                }
                return names;
            };
            const auto gives_fields = [](const core::json::value &component) {
                return !component.is_valid() ||
                  (component.is_object() && component.size() == 1 && component["set"].is_object());
            };
            core::json::document out = core::json::document::object();
            for (const std::string &name : names_of({ours, was, now})) {
                const core::json::value mine = member_of(ours, name);
                const core::json::value theirs = member_of(was, name);
                const core::json::value left = member_of(now, name);
                if (!gives_fields(mine) || !gives_fields(theirs) || !gives_fields(left)) {
                    const core::json::value whole = fitted(mine, theirs, left);
                    if (whole.is_valid()) {
                        out.set(name, whole);
                    }
                    continue;
                }
                const core::json::value mineSet = member_of(mine, "set");
                const core::json::value theirsSet = member_of(theirs, "set");
                const core::json::value leftSet = member_of(left, "set");
                core::json::document fields = core::json::document::object();
                for (const std::string &field : names_of({mineSet, theirsSet, leftSet})) {
                    const core::json::value value =
                      fitted(member_of(mineSet, field), member_of(theirsSet, field), member_of(leftSet, field));
                    if (value.is_valid()) {
                        fields.set(field, value);
                    }
                }
                if (fields.root().size() != 0) {
                    core::json::document set = core::json::document::object();
                    set.set("set", fields);
                    out.set(name, set);
                }
            }
            return out;
        }

        /// <summary>
        /// Where an entry places its part, without the number that sorts it there. Empty for an entry that does
        /// not place it.
        /// </summary>
        [[nodiscard]] std::string place_text(const core::json::value &entry) {
            if (!entry.is_object() || !entry.contains("order")) {
                return std::string();
            }
            return canonical(entry["parent"]) + "|" + canonical(entry["after"]);
        }

        /// <summary>
        /// A change entry of the scene of before Play fitted, or nothing when it says nothing any more.
        /// </summary>
        [[nodiscard]] std::optional<core::json::document> fitted_change(
          const core::json::value &ours,
          const core::json::value &was,
          const core::json::value &now
        ) {
            if (canonical(ours) == canonical(was)) {
                return now.is_valid() ? std::optional(core::json::document::from_value(now)) : std::nullopt;
            }
            // A part that one of the two scenes did not have: nothing else counts beside that, so the entry of
            // before Play stays as it is.
            if (member_of(ours, "removed").is_valid() || member_of(was, "removed").is_valid() ||
                member_of(now, "removed").is_valid()) {
                return core::json::document::from_value(ours);
            }
            core::json::document out = core::json::document::object();
            out.set("part", ours["part"]);
            const core::json::value &placed = place_text(ours) == place_text(was) ? now : ours;
            if (!place_text(placed).empty()) {
                out.set("parent", placed["parent"]);
                out.set("after", placed["after"]);
                out.set("order", placed["order"]);
            }
            const core::json::value prefab =
              fitted(member_of(ours, "prefab"), member_of(was, "prefab"), member_of(now, "prefab"));
            if (prefab.is_valid()) {
                out.set("prefab", prefab);
            }
            const core::json::document components = fitted_components(
              member_of(ours, "components"), member_of(was, "components"), member_of(now, "components")
            );
            if (components.root().size() != 0) {
                out.set("components", components);
            }
            return out.root().size() > 1 ? std::optional(std::move(out)) : std::nullopt;
        }

        /// <summary>
        /// The parts of the scene of before Play that the prefab took, each under its guid as the text writes it,
        /// with the name the part has in the copy from then on. What the scene still says about such a part, or
        /// about what hangs below it, is said under that name.
        /// </summary>
        struct handed_parts {
            std::map<std::string, core::json::value> names = {};

            [[nodiscard]] core::json::document led(const core::json::value &path) const {
                if (!path.is_array() || path.size() == 0) {
                    return core::json::document::from_value(path);
                }
                core::json::value first = {};
                for (const core::json::value id : path) {
                    first = id;
                    break;
                }
                const auto found = names.find(canonical(first));
                if (found == names.end()) {
                    return core::json::document::from_value(path);
                }
                core::json::document out = core::json::document::from_value(found->second);
                bool rest = false;
                for (const core::json::value id : path) {
                    if (rest) {
                        out.push_back(id);
                    }
                    rest = true;
                }
                return out;
            }

            /// <summary>
            /// An entry with every path in it led: the part it names, and where it places that part.
            /// </summary>
            [[nodiscard]] core::json::document led_entry(const core::json::value &entry) const {
                core::json::document out = core::json::document::from_value(entry);
                if (names.empty() || !entry.is_object()) {
                    return out;
                }
                for (const std::string_view member : {"part", "parent", "after"}) {
                    if (entry[member].is_array()) {
                        out.set(member, led(entry[member]));
                    }
                }
                return out;
            }
        };

        /// <summary>
        /// Puts a change entry among those gathered so far. Where one stands under the same part already, the new
        /// one is laid over it: its components and its place count, and the rest of the other stays.
        /// </summary>
        void lay_change(std::map<std::string, core::json::document> &changes, core::json::document entry) {
            const std::string key = canonical(entry.root()["part"]);
            const auto found = changes.find(key);
            if (found == changes.end() || entry.root()["removed"].is_valid()) {
                changes.insert_or_assign(key, std::move(entry));
                return;
            }
            core::json::document components =
              core::json::document::from_value(member_of(found->second.root(), "components"));
            if (!components.root().is_object()) {
                components = core::json::document::object();
            }
            for (const auto &[name, member] : entry.root().members()) {
                if (name == "components") {
                    for (const auto &[component, edit] : member.members()) {
                        components.set(component, edit);
                    }
                } else {
                    found->second.set(name, member);
                }
            }
            if (components.root().size() != 0) {
                found->second.set("components", components);
            }
        }

        [[nodiscard]] std::optional<scene::prefab_path> path_of(const core::json::value &path) {
            if (!path.is_array() || path.size() == 0) {
                return std::nullopt;
            }
            scene::prefab_path out = {};
            for (const core::json::value id : path) {
                const std::optional<core::uuid> parsed = core::uuid::parse(id.as_string(""));
                if (!parsed.has_value()) {
                    return std::nullopt;
                }
                out.ids.push_back(*parsed);
            }
            return out;
        }

        /// <summary>
        /// The scene's text of now, which is the one of before Play with its pins, fitted to the rows of an Apply
        /// that was made while the game played (see above). STALE_STATE when the two texts gave one number to
        /// different references since Play began: their values cannot be compared then.
        /// </summary>
        [[nodiscard]] core::result<std::string> fitted_text(
          editor_context &context,
          std::string_view current,
          const core::json::value &rows,
          play_fit &found
        ) {
            const core::result<core::json::document> text = core::json::document::parse(current);
            if (!text.has_value() || !text->root().is_object()) {
                return internal("the scene's text could not be read again");
            }
            std::map<std::string, std::map<std::string, core::json::value>> keyed = {};
            std::vector<core::json::value> whole = {};
            for (const core::json::value row : rows) {
                if (!row.is_object() || !row["in"].is_string()) {
                    return internal("a step made while playing holds a row without its section");
                }
                if (row["key"].is_string()) {
                    keyed[std::string(row["in"].as_string())].emplace(std::string(row["key"].as_string()), row);
                } else {
                    whole.push_back(row);
                }
            }
            const auto row_of = [&keyed](const std::string &section, const std::string &key) {
                const auto rowsOf = keyed.find(section);
                if (rowsOf == keyed.end()) {
                    return core::json::value{};
                }
                const auto row = rowsOf->second.find(key);
                return row != rowsOf->second.end() ? row->second : core::json::value{};
            };
            const std::map<std::string, core::json::value> entities = entries_of(text->root()["entities"]);
            const std::map<std::string, core::json::value> instances = entries_of(text->root()["instances"]);
            const std::map<std::string, core::json::value> guids = entries_of(text->root()["guids"]);
            const std::map<std::string, core::json::value> changes = entries_of(text->root()["changes"]);
            const std::map<std::string, core::json::value> references = entries_of(text->root()["references"]);

            // The parts the prefab took, and the names the Apply listed their guids under.
            std::map<std::string, core::json::value> listed = {};
            for (const auto &[key, row] : keyed["guids"]) {
                if (row["now"].is_object() && !row["was"].is_valid()) {
                    listed.emplace(canonical(row["now"]["guid"]), row["now"]["part"]);
                }
            }
            const auto ids_of = [](const core::json::value &path) {
                std::vector<std::string> ids = {};
                if (path.is_array()) {
                    for (const core::json::value id : path) {
                        ids.push_back(canonical(id));
                    }
                }
                return ids;
            };
            const auto starts_with = [](const std::vector<std::string> &path, const std::vector<std::string> &start) {
                return path.size() >= start.size() && std::equal(start.begin(), start.end(), path.begin());
            };
            // Whether an own part of the scene of before Play hung inside the copy 'copy' names: below one of the
            // copy's parts, or below another own part that did.
            const auto hung_inside = [&](const std::vector<std::string> &copy, std::string key) {
                for (u32 step = 0; step <= scene::MAX_HIERARCHY_DEPTH; ++step) {
                    const auto entity = entities.find(key);
                    const auto instance = instances.find(key);
                    if (entity == entities.end() && instance == instances.end()) {
                        return false;
                    }
                    const core::json::value &entry = entity != entities.end() ? entity->second : instance->second;
                    const std::vector<std::string> parent = ids_of(entry["parent"]);
                    if (parent.empty()) {
                        return false;
                    }
                    if (starts_with(parent, copy)) {
                        return true;
                    }
                    key = parent.front();
                }
                return false;
            };
            // Whether the prefab that is published now has a part under 'name', which is the name the Apply gave it
            // in the copy. Another program may have written the prefab's file since the Apply.
            std::map<std::shared_ptr<const scene::joined_tree>, std::set<scene::prefab_path>> publishedNames = {};
            const auto published_has = [&](const core::json::value &name) {
                const std::optional<scene::prefab_path> path = path_of(name);
                if (!path.has_value() || path->ids.size() < 2) {
                    return false;
                }
                const scene::scene &open = context.scene();
                const ecs::entity copy = open.find_guid(path->ids.front());
                const scene::prefab_instance *instance =
                  copy.is_null() ? nullptr : open.world().get<const scene::prefab_instance>(copy);
                if (instance == nullptr) {
                    return false;
                }
                const std::shared_ptr<const scene::joined_tree> tree =
                  context.prefab_following().published(instance->prefab.id());
                if (tree == nullptr) {
                    return false;
                }
                const auto [parts, first] = publishedNames.try_emplace(tree);
                if (first) {
                    for (const scene::joined_entry &entry : tree->table) {
                        parts->second.insert(entry.path);
                    }
                }
                scene::prefab_path inside = {};
                inside.ids.assign(path->ids.begin() + 1, path->ids.end());
                return parts->second.contains(inside);
            };

            // An own part goes to the prefab when it hung inside that copy before Play, and when the prefab still
            // has it. One that the game hung into the copy from elsewhere keeps its place: the copy gets its own
            // from the file, and the scene's entity is not taken from where it stood. One the prefab no longer has
            // would be in no file at all: it stays the scene's.
            handed_parts handed = {};
            std::set<std::string> stays = {};
            std::set<std::vector<std::string>> stayNames = {};
            for (const std::string section : {"entities", "instances"}) {
                for (const auto &[key, row] : keyed[section]) {
                    const bool took = row["was"].is_valid() && !row["now"].is_valid();
                    if (!took || !(entities.contains(key) || instances.contains(key))) {
                        continue;
                    }
                    const auto name = listed.find(key);
                    if (name == listed.end()) {
                        return internal("a step made while playing took a part without naming it in the copy");
                    }
                    std::vector<std::string> copy = ids_of(name->second);
                    if (!copy.empty()) {
                        copy.pop_back();
                    }
                    const bool inside = copy.empty() || hung_inside(copy, key);
                    if (!inside || !published_has(name->second)) {
                        stays.insert(key);
                        stayNames.insert(ids_of(name->second));
                        if (inside) {
                            ++found.lost;
                        }
                        continue;
                    }
                    handed.names.emplace(key, name->second);
                    const std::optional<core::uuid> guid = core::uuid::parse(row["was"]["guid"].as_string(""));
                    if (guid.has_value()) {
                        found.handed.push_back(*guid);
                    }
                }
            }
            // An entry of the scene of before Play about a part that stays, or about what is in it: no row counts
            // for it, and it stays as it is.
            const auto about_staying = [&](const core::json::value &path) {
                const std::vector<std::string> ids = ids_of(path);
                return !ids.empty() && stays.contains(ids.front());
            };
            // What the Apply said under the name such a part would have had in the copy.
            const auto named_as_staying = [&](const core::json::value &path) {
                auto ids = ids_of(path);
                while (!stayNames.contains(ids)) {
                    if (ids.empty()) {
                        return false;
                    }
                    ids.pop_back();
                }
                return true;
            };
            // Whether the first entity a path names is in this scene. A copy the game made is not.
            const auto in_scene = [&](const core::json::value &path) {
                const std::optional<scene::prefab_path> parsed = path_of(path);
                return parsed.has_value() && !context.scene().find_guid(parsed->ids.front()).is_null();
            };

            // The numbers both texts use for references. One number for two parts: nothing can be compared.
            std::map<u32, core::json::value> numbers = {};
            const auto number_of = [](const std::string &key) {
                u32 number = 0;
                const auto parsed = std::from_chars(key.data(), key.data() + key.size(), number);
                return parsed.ec == std::errc{} && parsed.ptr == key.data() + key.size() ? std::optional(number)
                                                                                           : std::nullopt;
            };
            for (const auto &[key, path] : references) {
                if (const std::optional<u32> number = number_of(key); number.has_value()) {
                    numbers.emplace(*number, path);
                }
            }
            for (const auto &[key, row] : keyed["references"]) {
                const auto mine = references.find(key);
                const core::json::value &theirs = row["was"].is_valid() ? row["was"] : row["now"];
                if (mine != references.end() && canonical(mine->second) != canonical(theirs)) {
                    return core::make_error(
                      protocol_error_code::STALE_STATE,
                      "the game and the scene of before Play both referred to new parts, under the same number"
                    );
                }
                if (const std::optional<u32> number = number_of(key); number.has_value() && row["was"].is_valid()) {
                    numbers.emplace(*number, row["was"]);
                }
            }
            std::vector<scene::numbered_reference> table = {};
            table.reserve(numbers.size());
            for (const auto &[number, path] : numbers) {
                const std::optional<scene::prefab_path> part = path_of(path);
                if (!part.has_value()) {
                    continue;
                }
                scene::numbered_reference row = {};
                row.number = number;
                row.target.kind = scene::prefab_reference_kind::PART;
                row.target.part = *part;
                table.push_back(std::move(row));
            }

            // The scene's own parts: one the prefab took goes, and is looked at again below when it is not as the
            // game's scene had it.
            struct kept_values {
                std::string key = "";
                core::json::value ours = {};
                core::json::value was = {};
                bool instance = false;
            };
            std::vector<kept_values> differing = {};
            const auto fit_parts = [&](
              const std::string &section,
              const std::map<std::string, core::json::value> &parts,
              std::map<std::string, core::json::document> &out
            ) {
                for (const auto &[key, entry] : parts) {
                    const core::json::value row = stays.contains(key) ? core::json::value{} : row_of(section, key);
                    const bool same = row.is_valid() && unnumbered_text(entry) == unnumbered_text(row["was"]);
                    if (handed.names.contains(key)) {
                        if (!same) {
                            differing.push_back({key, entry, row["was"], section == "instances"});
                        }
                    } else if (!same) {
                        out.emplace(key, handed.led_entry(entry));
                    } else if (row["now"].is_valid()) {
                        out.emplace(key, core::json::document::from_value(row["now"]));
                    }
                }
            };
            std::map<std::string, core::json::document> entitiesOut = {};
            std::map<std::string, core::json::document> instancesOut = {};
            fit_parts("entities", entities, entitiesOut);
            fit_parts("instances", instances, instancesOut);

            // The guids the scene lists. A part the game made gets its entity from the file, with the guid its
            // name gives it: only a guid an entity of this scene carries is listed for the name it has now.
            std::map<std::string, core::json::document> guidsOut = {};
            for (const auto &[key, entry] : guids) {
                const core::json::value row =
                  about_staying(entry["part"]) ? core::json::value{} : row_of("guids", key);
                if (!row.is_valid() || canonical(entry) != canonical(row["was"])) {
                    core::json::document led = handed.led_entry(entry);
                    const std::string name = canonical(led.root()["part"]);
                    guidsOut.insert_or_assign(name, std::move(led));
                } else if (row["now"].is_valid()) {
                    guidsOut.insert_or_assign(key, core::json::document::from_value(row["now"]));
                }
            }
            for (const auto &[key, row] : keyed["guids"]) {
                if (row["was"].is_valid() || !row["now"].is_object() || guids.contains(key)) {
                    continue;
                }
                // The entity of a part that stays the scene's is not the one of the prefab's part in the copy.
                if (named_as_staying(row["now"]["part"])) {
                    continue;
                }
                const std::optional<core::uuid> guid = core::uuid::parse(row["now"]["guid"].as_string(""));
                if (guid.has_value() && !context.scene().find_guid(*guid).is_null()) {
                    guidsOut.insert_or_assign(key, core::json::document::from_value(row["now"]));
                }
            }

            // What the scene says about the parts of its copies. First what the Apply left that neither scene said
            // before, as the reference to something outside the copy that a file cannot hold; over that what the
            // scene of before Play keeps.
            std::map<std::string, core::json::document> changesOut = {};
            for (const auto &[key, row] : keyed["changes"]) {
                if (row["was"].is_valid() || !row["now"].is_object() || changes.contains(key)) {
                    continue;
                }
                // Nothing is said about a copy that only the game had, and nothing under the name of a part that
                // stays the scene's own.
                if (!in_scene(row["now"]["part"]) || named_as_staying(row["now"]["part"])) {
                    continue;
                }
                lay_change(changesOut, core::json::document::from_value(row["now"]));
            }
            for (const auto &[key, entry] : changes) {
                const core::json::value row =
                  about_staying(entry["part"]) ? core::json::value{} : row_of("changes", key);
                if (!row.is_valid()) {
                    lay_change(changesOut, handed.led_entry(entry));
                    continue;
                }
                const std::optional<core::json::document> kept = fitted_change(entry, row["was"], row["now"]);
                if (kept.has_value()) {
                    // What the Apply left is named as the copy names it now already.
                    const bool left = canonical(entry) == canonical(row["was"]);
                    lay_change(changesOut, left ? core::json::document::from_value(kept->root())
                                                : handed.led_entry(kept->root()));
                }
            }
            // A part the prefab took that was not as the game's scene had it: what it had before Play stays, as the
            // copy's change on the part the file has now.
            const ecs::component_registry &registry = context.scene().world().registry();
            const core::json::document nothing = core::json::document::object();
            const auto root_values = [](const core::json::value &instance) {
                core::json::document name = core::json::document::object();
                name.set("value", instance["name"]);
                core::json::document values = core::json::document::object();
                values.set("conjure.scene.name", name);
                values.set("conjure.scene.local_transform", instance["transform"]);
                return values;
            };
            for (const kept_values &part : differing) {
                core::json::document entry = core::json::document::object();
                entry.set("part", handed.names.at(part.key));
                if (canonical(member_of(part.ours, "parent")) != canonical(member_of(part.was, "parent"))) {
                    entry.set("parent", handed.led(part.ours["parent"]));
                    entry.set("after", handed.led(part.ours["after"]));
                    entry.set("order", part.ours["order"]);
                }
                const core::json::document mine =
                  part.instance ? root_values(part.ours) : core::json::document::from_value(part.ours["components"]);
                const core::json::document theirs =
                  part.instance ? root_values(part.was) : core::json::document::from_value(part.was["components"]);
                core::result<core::json::document> own =
                  scene::diff_part(mine.root(), theirs.root(), nothing.root(), table, registry);
                if (!own.has_value()) {
                    return wrap(own.get_error());
                }
                if (own->root().size() != 0) {
                    entry.set("components", own.value());
                }
                if (entry.root().size() > 1) {
                    lay_change(changesOut, std::move(entry));
                }
            }

            // The references. A number the scene of before Play has stays: what it keeps may still use it.
            std::map<std::string, core::json::document> referencesOut = {};
            for (const auto &[key, path] : references) {
                const core::json::value row = about_staying(path) ? core::json::value{} : row_of("references", key);
                const bool led = row.is_valid() && row["now"].is_valid() && canonical(path) == canonical(row["was"]);
                referencesOut.emplace(key, led ? core::json::document::from_value(row["now"]) : handed.led(path));
            }
            // A number the Apply began to use counts only when something of the Apply reached this scene: else
            // nothing here uses it. An Apply on a copy that only the game had leaves the scene's text as it is.
            const auto as_before = [](
              const std::map<std::string, core::json::document> &made,
              const std::map<std::string, core::json::value> &had
            ) {
                return made.size() == had.size() && std::ranges::all_of(made, [&had](const auto &entry) {
                    const auto other = had.find(entry.first);
                    return other != had.end() && canonical(entry.second.root()) == canonical(other->second);
                });
            };
            const bool reached = !as_before(entitiesOut, entities) || !as_before(instancesOut, instances) ||
              !as_before(guidsOut, guids) || !as_before(changesOut, changes) ||
              !as_before(referencesOut, references);
            for (const auto &[key, row] : keyed["references"]) {
                if (reached && !row["was"].is_valid() && row["now"].is_valid() && !references.contains(key)) {
                    referencesOut.emplace(key, core::json::document::from_value(row["now"]));
                }
            }

            std::map<std::string, const std::map<std::string, core::json::document> *> rebuilt = {
              {"entities", &entitiesOut},
              {"instances", &instancesOut},
              {"guids", &guidsOut},
              {"changes", &changesOut},
              {"references", &referencesOut},
            };
            core::json::document out = core::json::document::object();
            for (const auto &[section, member] : text->root().members()) {
                const std::string name(section);
                const auto made = rebuilt.find(name);
                if (made != rebuilt.end()) {
                    CONJURE_TRY_ASSIGN(auto contents, prefab_section(name != "references", *made->second));
                    out.set(section, contents);
                    rebuilt.erase(made);
                    continue;
                }
                // A member the Apply changed as a whole, and that is as the game's scene had it.
                const auto changed = std::find_if(whole.begin(), whole.end(), [&](const core::json::value &row) {
                    return row["in"].as_string() == section && canonical(member) == canonical(row["was"]);
                });
                if (changed == whole.end()) {
                    out.set(section, member);
                } else if ((*changed)["now"].is_valid()) {
                    out.set(section, (*changed)["now"]);
                }
            }
            for (const auto &[name, rowsOf] : rebuilt) {
                if (!rowsOf->empty()) {
                    CONJURE_TRY_ASSIGN(auto contents, prefab_section(name != "references", *rowsOf));
                    out.set(name, contents);
                }
            }
            core::result<scene::prefab_file> file = scene::read_prefab_file(out.root(), context.scene().name());
            if (!file.has_value()) {
                return wrap(file.get_error());
            }
            core::result<std::string> written = scene::write_prefab_file(file.value());
            if (!written.has_value()) {
                return wrap(written.get_error());
            }
            return written;
        }

        /// <summary>
        /// The undo record of a step by text: the rows of text_changes, which scene.restore_text puts into the
        /// text the scene has by then.
        /// </summary>
        [[nodiscard]] core::json::document restore_text_args(const core::json::document &rows, std::string_view label) {
            core::json::document args = core::json::document::object();
            args.set("entries", rows);
            args.set("label", label);
            return args;
        }

        /// <summary>
        /// A step that failed halfway leaves nothing behind (D4): the scene goes back to the text it had.
        /// </summary>
        void bring_back(editor_context &context, std::string_view command, std::string_view before) {
            core::result<scene::prefab_file> text = parse_scene_text(before, context.scene().name());
            core::result<void> back = text.has_value() ? bring_open_scene(context, text.value())
                                                       : core::result<void>(text.get_error());
            if (!back.has_value()) {
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "{}: putting the scene back failed: {}",
                  command,
                  back.get_error().message()
                );
            }
        }

        /// <summary>
        /// Revert or Unpack on the copy rooted at 'root', by the scene's text: the text is planned
        /// (scene::plan_scene_step), and the live entities are brought to it. Undo and Redo bring them to the text
        /// of before and after, so no entity that stays is destroyed and made again.
        /// </summary>
        core::result<command_outcome> step_by_text(
          editor_context &context,
          ecs::entity root,
          scene::scene_step step,
          const scene::copy_change *only
        ) {
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            const bool revert = step == scene::scene_step::REVERT;
            const std::string_view command = revert ? "prefab.revert" : "prefab.unpack";
            const scene::prefab_lookup prefabs = scene::published_prefabs(context.assets());
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, root));
            const std::string name = scene.name_of(root).to_string();
            const usize entities = scene.tree().subtree_size(root);
            u32 overrides = 0;
            if (revert) {
                const core::result<u32> counted = prefab_override_count(context, root);
                if (!counted.has_value()) {
                    return wrap(counted.get_error());
                }
                overrides = counted.value();
            }
            // The scene's text as it stands, with what changed since the last Save: Undo brings the scene back to it.
            CONJURE_TRY_ASSIGN(const std::string before, context.write_scene());

            project_texts texts(context, *database);
            std::string after = {};
            // What leads to an entity the step takes away leads to it again when an Undo brings it back. The
            // record is there from the start, also for a step that takes nothing away: two steps under one key
            // stay two pairs in History. Merged, Redo would repeat the last one alone.
            std::shared_ptr<entity_links> links = no_links();
            const auto give_up = [&] {
                bring_back(context, command, before);
                restore_links(context, links, true);
                repair_links(context);
            };
            // One plan, also for an Unpack with all that is in the copy: the scene is compared, and brought, once.
            assets::asset_id stoppedBy = {};
            const core::result<scene::prefab_file> planned = scene::plan_scene_step(
              scene,
              *context.kept_scene_text(),
              root,
              step,
              texts.lookup(),
              prefabs,
              &stoppedBy,
              only
            );
            if (!planned.has_value()) {
                // The sentence names the prefab that stopped the step, which need not be the first one whose
                // file could not be read.
                const core::error &failure = planned.get_error();
                if (failure.is(scene::scene_error::PREFAB_NOT_LOADED) && !stoppedBy.is_null()) {
                    return invalid_args(std::format(
                      "'{}' can't be read. Put its file back first.", prefab_name(*database, stoppedBy)
                    ));
                }
                // The parts a Revert brings back have no room where the copy hangs. Nothing has changed yet.
                if (revert && failure.is(scene::scene_error::HIERARCHY_TOO_DEEP)) {
                    return invalid_args(std::format(
                      "'{}' can't be reverted. Its hierarchy would exceed {} levels.", name, scene::MAX_HIERARCHY_DEPTH
                    ));
                }
                return wrap(failure);
            }
            if (const core::result<void> done = bring_open_scene(context, planned.value(), &links);
                !done.has_value()) {
                give_up();
                return done.get_error();
            }
            core::result<std::string> written = scene::write_prefab_file(planned.value());
            if (!written.has_value()) {
                give_up();
                return wrap(written.get_error());
            }
            after = std::move(written).value();
            if (only && revert) {
                // The command reports dropped overrides, not rows. Several fields can still
                // share a component override, and reverting placement drops none.
                const auto remaining = prefab_override_count(context, root);
                if (!remaining.has_value()) {
                    give_up();
                    return wrap(remaining.get_error());
                }
                overrides -= std::min(overrides, remaining.value());
            }

            // History holds what the step changed in the scene's text, and nothing of the rest of the scene: an
            // Undo takes this step back, and leaves alone what a command without a step of its own did since.
            const core::result<core::json::document> changed = text_changes(before, after);
            if (!changed.has_value()) {
                give_up();
                return changed.get_error();
            }
            restore_links(context, links, false);
            repair_links(context);
            command_outcome outcome = {};
            outcome.label = revert ? std::format("Revert prefab '{}'", name) : std::format("Unpack '{}'", name);
            // A Revert answers with the copy as it is afterwards: what it took away is not counted.
            usize counted = entities;
            if (const std::optional<core::uuid> id = core::uuid::parse(guid); revert && id.has_value()) {
                const ecs::entity now = scene.find_guid(*id);
                counted = scene.contains(now) ? scene.tree().subtree_size(now) : entities;
            }
            outcome.result = core::json::object({{"guid", guid}, {"entities", counted}});
            if (revert) {
                outcome.result.set("overrides", overrides);
            }
            outcome.inverse = command_inverse{
              "scene.restore_text",
              restore_text_args(turned(changed->root()), revert ? "Undo revert" : "Repack prefab"),
            };
            outcome.inverse->links = std::move(links);
            command_request replay = {};
            replay.name = "scene.restore_text";
            replay.args = restore_text_args(changed.value(), revert ? "Revert prefab" : "Unpack prefab");
            outcome.replay = std::move(replay);
            return outcome;
        }

        /// <summary>
        /// Says once what an Apply did to the older files around the prefab: which follow it from now on, and
        /// which stay as they are, each with the reason.
        /// </summary>
        void say_older_files(std::string_view done, const older_files &converted) {
            const auto counted = [](usize count, std::string_view one, std::string_view many) {
                return count == 0 ? std::string() : std::format("{} {}", count, count == 1 ? one : many);
            };
            const std::string prefabs = counted(converted.prefabs.size(), "older prefab", "older prefabs");
            const std::string scenes = counted(converted.scenes.size(), "older scene", "older scenes");
            const usize count = converted.prefabs.size() + converted.scenes.size();
            if (count == 1) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "{} {}{} that contains it was converted, so that it follows it from now on.",
                  done,
                  prefabs,
                  scenes
                );
            } else if (count > 1) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "{} {}{}{} that contain it were converted, so that they follow it from now on.",
                  done,
                  prefabs,
                  !prefabs.empty() && !scenes.empty() ? " and " : "",
                  scenes
                );
            }
            if (!converted.stayed.empty()) {
                std::string names = "";
                for (const auto &[name, why] : converted.stayed) {
                    names += names.empty() ? "" : ", ";
                    names += std::format("{} ({})", name, why);
                }
                if (converted.stayed.size() == 1) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "{} 1 older file that contains it can't be written as a file of today, so it keeps "
                      "the look it has and doesn't follow it: {}",
                      done,
                      names
                    );
                } else {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "{} {} older files that contain it can't be written as files of today, so they "
                      "keep the look they have and don't follow it: {}",
                      done,
                      converted.stayed.size(),
                      names
                    );
                }
            }
            if (!converted.unread.empty()) {
                std::string names = "";
                for (const auto &[name, why] : converted.unread) {
                    names += names.empty() ? "" : ", ";
                    names += std::format("{} ({})", name, why);
                }
                if (converted.unread.size() == 1) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "{} 1 file that contains it can't be read, so it was left as it is: {}",
                      done,
                      names
                    );
                } else {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "{} {} files that contain it can't be read, so they were left as they are: {}",
                      done,
                      converted.unread.size(),
                      names
                    );
                }
            }
        }

        /// <summary>
        /// Whether the copy rooted at 'root' shows every prefab as it is published now: its own, the ones of the
        /// copies in it, and the ones of the copies around it. While editing the copies follow, so it does. In a
        /// running game they do not: WRONG_PLAY_STATE then, naming the innermost prefab that changed, which is the
        /// one somebody changed (the prefabs that hold it changed with it). A copy the game placed, of a prefab
        /// the scene of before Play holds no copy of, is refused as well once that prefab changed in this Play:
        /// nobody notes which version such a copy was made from (prefab_follow::shown_in_play). Its sentence does
        /// not advise to pin: a placed copy comes back whole.
        /// </summary>
        [[nodiscard]] core::result<void> shows_prefabs_of_today(
          editor_context &context,
          const assets::asset_database &database,
          ecs::entity root
        ) {
            const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            if (context.play().is_editing() || kept == nullptr) {
                return core::result<void>::success();
            }
            scene::scene &scene = context.scene();
            // From the outside in: a copy stands after the copies it is in. With each prefab, whether the game
            // placed the copy that shows it: the scene of before Play does not hold that copy then.
            struct shown_prefab {
                assets::asset_id id = {};
                bool placed = false;
            };
            const scene::scene_snapshot *before = context.play().snapshot();
            const auto placed_by_game = [&scene, before](ecs::entity copy) {
                const std::optional<core::uuid> guid = scene.guid_of(copy);
                return before != nullptr && guid.has_value() && !before->contains(*guid);
            };
            std::vector<shown_prefab> shown = {};
            for (ecs::entity above = scene.tree().parent_of(root); !above.is_null();) {
                const ecs::entity outer = scene::prefab::instance_root_of(scene, above);
                const scene::prefab_instance *around =
                  outer.is_null() ? nullptr : scene.world().get<const scene::prefab_instance>(outer);
                if (around == nullptr) {
                    break;
                }
                shown.insert(shown.begin(), {.id = around->prefab.id(), .placed = placed_by_game(outer)});
                above = scene.tree().parent_of(outer);
            }
            scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
                const scene::prefab_instance *copy = scene.world().get<const scene::prefab_instance>(member);
                if (copy != nullptr) {
                    shown.push_back({.id = copy->prefab.id(), .placed = placed_by_game(member)});
                }
            });
            std::map<assets::asset_id, const scene::joined_version *> versions = {};
            for (const auto &row : kept->joinedWith) {
                versions.try_emplace(row.prefab, &row);
            }
            for (auto entry = shown.rbegin(); entry != shown.rend(); ++entry) {
                const assets::asset_id *prefab = &entry->id;
                const auto found = versions.find(*prefab);
                const scene::joined_version *version = found == versions.end() ? nullptr : found->second;
                std::shared_ptr<const scene::joined_tree> now = context.prefab_following().published(*prefab);
                if (now == nullptr && context.assets() != nullptr) {
                    // A file that was written a moment ago and is not in memory publishes nothing: it is read.
                    (void) context.assets()->load_blocking(*prefab, assets::blocking_load_warning::EXPECTED);
                    now = context.prefab_following().published(*prefab);
                }
                bool same = true;
                const bool unknown = version == nullptr;
                if (unknown) {
                    // The scene's text names no version of this prefab: it held no copy of it when the game
                    // began, and the game placed this one. Whether it is older than the file is asked where that
                    // is noted.
                    same = context.prefab_following().shown_in_play(*prefab);
                } else if (now != nullptr && now != version->tree) {
                    // A prefab that was only loaded again says what the copy shows already.
                    same = !version->bare && version->tree != nullptr && now->madeFrom != 0 &&
                      now->madeFrom == version->tree->madeFrom;
                }
                if (!same && (unknown || entry->placed)) {
                    // Pinning is no way out here: such a copy comes back whole, joined with today's prefab, so
                    // what the prefab got since would look like this copy's own change back to the old value.
                    return core::make_error(
                      protocol_error_code::WRONG_PLAY_STATE,
                      "'{}' was changed while playing, and this copy may be older. Stop the game, and then change "
                      "the prefab itself.",
                      prefab_name(database, *prefab)
                    );
                }
                if (!same) {
                    return core::make_error(
                      protocol_error_code::WRONG_PLAY_STATE,
                      "'{}' was changed while playing. Pin what you changed on this copy, stop the game, and then "
                      "apply it.",
                      prefab_name(database, *prefab)
                    );
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// The rows of a step made while the game runs, without the ones about copies that show an older prefab
        /// than the one published now. Nothing follows in a running game, and the plan reads the prefabs' files of
        /// today: about such a copy it says that the copy took out the parts its prefab got since. The step is not
        /// about those copies (an Apply on one of them, in one, or around one is refused), and laid into the scene
        /// of before Play at Stop, the rows would take those parts out of copies that never had them. While
        /// editing the copies follow, and every row stays.
        /// </summary>
        [[nodiscard]] core::json::document without_older_copies(editor_context &context, core::json::document rows) {
            const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
            if (context.play().is_editing() || kept == nullptr) {
                return rows;
            }
            std::set<assets::asset_id> older = {};
            for (const scene::joined_version &version : kept->joinedWith) {
                const std::shared_ptr<const scene::joined_tree> now =
                  context.prefab_following().published(version.prefab);
                if (now == nullptr || now == version.tree) {
                    continue;
                }
                // A prefab that was only loaded again says what the copies show already.
                const bool same = !version.bare && version.tree != nullptr && now->madeFrom != 0 &&
                  now->madeFrom == version.tree->madeFrom;
                if (!same) {
                    older.insert(version.prefab);
                }
            }
            if (older.empty()) {
                return rows;
            }
            const scene::scene &scene = context.scene();
            // Whether the entity 'id' names is such a copy, a part of one, or stands in one.
            const auto in_older_copy = [&](const core::json::value &id) {
                const std::optional<core::uuid> guid =
                  id.is_string() ? core::uuid::parse(id.as_string()) : std::optional<core::uuid>{};
                ecs::entity entity = guid.has_value() ? scene.find_guid(*guid) : ecs::entity{};
                while (!entity.is_null()) {
                    const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
                    const scene::prefab_instance *copy =
                      root.is_null() ? nullptr : scene.world().get<const scene::prefab_instance>(root);
                    if (copy == nullptr) {
                        return false;
                    }
                    if (older.contains(copy->prefab.id())) {
                        return true;
                    }
                    entity = scene.tree().parent_of(root);
                }
                return false;
            };
            const auto first_of = [](const core::json::value &path) {
                return path.is_array() && path.size() != 0 ? path[0] : core::json::value{};
            };
            core::json::document said = core::json::document::array();
            for (const core::json::value row : rows.root()) {
                bool about = false;
                for (const std::string_view side : {"was", "now"}) {
                    const core::json::value entry = row[side];
                    if (entry.is_object()) {
                        about = about || in_older_copy(entry["guid"]) || in_older_copy(first_of(entry["part"])) ||
                          in_older_copy(first_of(entry["parent"]));
                    }
                }
                if (!about) {
                    said.push_back(row);
                }
            }
            return said;
        }

        struct source_change {
            assets::asset_id id = {};
            std::string path = {};
            std::string before = {};
            std::string after = {};
            std::string done = {};
            std::string guid = {};     // Apply only
        };

        // One transaction for Apply and Save. Convert holders against the old source first. History owns
        // both sides of the source, including any model bookkeeping that filing adds to the new text.
        core::result<command_outcome> write_source(
          command_invocation &invocation,
          std::shared_ptr<filing::history> saved,
          older_files converted,
          source_change change,
          const filing::draft_rejoin &rejoin = {}
        ) {
            saved->files = std::move(converted.files);
            filing::file applied = {};
            applied.path = change.path;
            applied.id = change.id;
            applied.before = filing::contents_of(std::move(change.before));
            applied.after = filing::contents_of(std::move(change.after));
            applied.is = filing::role::APPLIED;
            saved->files.push_back(std::move(applied));
            command_outcome outcome = {};
            outcome.label = saved->label;
            outcome.result = core::json::object({{"uuid", change.id.to_string()}, {"path", change.path}});
            if (!change.guid.empty()) {
                outcome.result.set("guid", change.guid);
            }
            core::json::document list = core::json::document::array();
            for (const std::vector<std::string> *paths : {&converted.prefabs, &converted.scenes}) {
                for (const std::string &path : *paths) {
                    list.push_back(path);
                }
            }
            outcome.result.set("converted", list);
            CONJURE_TRY_ASSIGN(
              command_outcome done, filing::execute(invocation, std::move(outcome), std::move(saved), rejoin)
            );
            say_older_files(change.done, converted);
            return done;
        }

        using chosen_change = std::optional<scene::copy_change>;

        // A command key names a path, component and field. Resolve its list occurrence in
        // today's comparison, never in an older display or in an array supplied by a client.
        [[nodiscard]] core::result<chosen_change> chosen_row(
          command_invocation &invocation, ecs::entity root, const assets::asset_id &id, bool apply
        ) {
            auto &context = invocation.context;
            const auto *draft = context.editing_prefab();
            const bool single = invocation.args.contains("change");
            if (!single && !draft) {
                return chosen_change{};
            }
            if (!steps_go_by_text(context)) {
                return not_available("Stop Play and open a connected copy first.");
            }
            CONJURE_TRY_ASSIGN(const auto *database, commands_prefab_require_database(context));
            if (draft) {
                CONJURE_TRY_ASSIGN(const auto parent, read_source(*database, draft->id));
                if (parent.path != draft->sourcePath || draft->conflict || draft->separate ||
                    draft->draft.bytes != parent.bytes || draft->history.has_transaction(0) || context.is_dragging()) {
                    return stale("prefab", "the open prefab changed or an edit is still in progress");
                }
            }
            CONJURE_TRY(changes::check_source(context, id));
            CONJURE_TRY_ASSIGN(const auto list, changes::inspect(context, root));
            invocation.allowUnrecorded = false;
            if (!single) {
                if (apply ? !list.may_apply_all() : list.count == 0) {
                    return invalid_args("There are no changes for this action on this copy.");
                }
                return chosen_change{};
            }
            CONJURE_TRY_ASSIGN(const auto key, require_string(invocation.args, "change"));
            const auto found = std::ranges::find(list.rows, key, &changes::line::key);
            if (found == list.rows.end() || found->unavailable) {
                return stale("prefab", "the requested change is no longer available on this copy");
            }
            if (apply && !list.may_apply(*found)) {
                return invalid_args(std::format("{}: {}", found->part, found->hint));
            }
            return chosen_change{found->target};
        }

        // The source transaction belongs to the project even while a private document is
        // foreground. Rejoin is part of the first publication only. History keeps file sides,
        // never rows for a document that may be closed by the time Undo is pressed.
        [[nodiscard]] core::result<command_outcome> apply_child(
          command_invocation &invocation,
          std::shared_ptr<filing::history> saved,
          older_files converted,
          source_change change,
          const scene::prefab_file &after
        ) {
            auto &context = invocation.context;
            auto &view = *context.editing_prefab();
            const auto address = view.address();
            const bool agent = view.agent;
            const auto id = change.id;
            const filing::draft_rejoin rejoin = [&]() -> core::status {
                const prefab_target target(context, address, agent);
                if (!target) {
                    return stale("prefab.apply", "the open prefab changed");
                }
                auto *manager = context.assets();
                if (!manager) {
                    return not_available("The prefab could not be loaded.");
                }
                const auto loaded = manager->load_blocking(id, assets::blocking_load_warning::EXPECTED);
                if (!loaded.has_value()) {
                    return wrap(loaded.get_error());
                }
                filing::wait_for_prefabs(context);
                CONJURE_TRY(bring_open_scene(context, after, nullptr, text_versions::TODAY));
                view.watch = context.prefab_following().watch_draft(view.draft);
                view.history.forget_save_point();
                view.dirty = true;
                view.humanEdits = view.humanEdits || !agent;
                return core::status::success();
            };
            const prefab_target::project_scope project(context);
            if (!context.undo().prepare_local_change()) {
                return not_available("Finish the current edit before applying this change.");
            }
            CONJURE_TRY_ASSIGN(command_outcome outcome, write_source(
              invocation, std::move(saved), std::move(converted), std::move(change), rejoin
            ));
            if (outcome.replay && outcome.inverse) {
                outcome.replay->fileEdit = outcome.inverse->fileEdit;
                outcome.replay->links = outcome.inverse->links;
                context.undo().record(
                  std::move(*outcome.replay), std::move(*outcome.inverse), outcome.label, invocation.clientId, 0
                );
                context.bump_revision();
                outcome.replay.reset();
                outcome.inverse.reset();
            }
            outcome.skipRecording = true;
            return outcome;
        }

        /// <summary>
        /// Apply on the copy 'entity' belongs to, in a scene whose text names its parts: the prefab's new file and
        /// the scene's new text are planned (scene::plan_scene_apply), and both are one step of History over the
        /// file and the text (filing). The scene is brought to its text once the file is published, so what one
        /// sees stays the same entities, and every other copy of the prefab follows.
        /// </summary>
        core::result<command_outcome> apply_by_text(
          command_invocation &invocation,
          ecs::entity entity,
          const assets::asset_id &id
        ) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            if (!scene.contains(entity)) {
                return stale("prefab.apply", "the entity was destroyed");
            }
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            const scene::prefab_instance *instance =
              root.is_null() ? nullptr : scene.world().get<const scene::prefab_instance>(root);
            if (instance == nullptr || instance->prefab.id() != id) {
                return stale("prefab.apply", "the entity stopped being part of an instance of the prefab");
            }
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            const std::optional<std::string> filePath = database->file_path_of(id);
            const std::optional<std::string> assetPath = database->asset_path_of(id);
            if (!filePath.has_value() || !assetPath.has_value()) {
                return core::make_error(protocol_error_code::ASSET_NOT_FOUND, "the prefab asset has no source file");
            }
            // The copy is compared with the files of today, so the scene shows them first.
            const bool draft = context.editing_prefab() != nullptr;
            filing::wait_for_prefabs(context);
            if (!draft) {
                CONJURE_TRY(context.prefab_following().follow(context));
            }
            if (!scene.contains(root)) {
                return stale("prefab.apply", "the entity was destroyed");
            }
            // Nothing follows in a running game. A copy that shows an older prefab there would be written over the
            // newer file, and take back what that one got.
            CONJURE_TRY(shows_prefabs_of_today(context, *database, root));
            CONJURE_TRY_ASSIGN(const auto selected, chosen_row(invocation, root, id, true));
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, root));
            const std::string name = scene.name_of(root).to_string();
            const std::string prefab = prefab_name(*database, id);
            std::string before = {};
            if (!draft) {
                CONJURE_TRY_ASSIGN(before, context.write_scene());
            }
            project_texts texts(context, *database);
            older_file_search older(context, *database, texts);
            // The copy shows what the prefabs around it say. One of them that stays an older file would say after
            // the Apply what it shows now, and the copy would change.
            for (ecs::entity above = scene.tree().parent_of(root); !above.is_null();) {
                const ecs::entity outer = scene::prefab::instance_root_of(scene, above);
                const scene::prefab_instance *around =
                  outer.is_null() ? nullptr : scene.world().get<const scene::prefab_instance>(outer);
                if (around == nullptr) {
                    break;
                }
                if (older.stays_older(around->prefab.id())) {
                    return invalid_args(std::format(
                      "'{}' is an older file that can't be written, so this '{}' can't be applied from inside it. "
                      "Make the file writable, or apply a '{}' that stands by itself.",
                      prefab_name(*database, around->prefab.id()),
                      prefab,
                      prefab
                    ));
                }
                above = scene.tree().parent_of(outer);
            }
            // A prefab can't hold itself, directly or through the prefabs of the copies below this one.
            std::unordered_set<assets::asset_id> seen = {};
            core::result<void> inside = core::result<void>::success();
            scene.tree().for_each_in_subtree(root, [&](ecs::entity member) {
                const scene::prefab_instance *copy =
                  member == root ? nullptr : scene.world().get<const scene::prefab_instance>(member);
                if (copy != nullptr && inside.has_value()) {
                    inside = check_prefab_inside(*database, id, copy->prefab.id(), seen);
                }
            });
            CONJURE_TRY(inside);
            // The file is kept for Undo, so it has to be there. One that is gone is said by its path, before the
            // plan fails on a prefab that nobody can read.
            core::result<std::vector<std::byte>> previous = database->vfs().read_file(*filePath);
            if (!previous.has_value()) {
                return read_failure(*filePath, previous.get_error());
            }
            if (selected || draft) {
                const auto record = database->find(id);
                const auto hash = core::hash::fnv1a64(std::span<const std::byte>(previous.value()));
                if (!record || record->sourceHash != (hash == 0 ? 1 : hash) ||
                    assetPath != database->asset_path_of(id)) {
                    return stale("prefab.apply", "the source changed during Apply");
                }
            }
            core::result<scene::planned_prefab> planned = scene::plan_scene_apply(
              scene,
              *context.kept_scene_text(),
              root,
              texts.lookup(),
              scene::published_prefabs(context.assets()),
              selected ? &*selected : nullptr,
              draft
            );
            if (!planned.has_value()) {
                if (planned.get_error().is(scene::scene_error::PREFAB_NOT_LOADED)) {
                    return invalid_args(std::format("'{}' can't be read. Put its file back first.", prefab));
                }
                return wrap(planned.get_error());
            }
            const core::result<std::string> file = scene::write_prefab_file(planned.value().file);
            if (!file.has_value()) {
                return wrap(file.get_error());
            }
            auto saved = std::make_shared<filing::history>();
            saved->label = std::format("Apply prefab '{}'", name);
            if (!draft) {
                const auto after = scene::write_prefab_file(planned.value().scene);
                if (!after.has_value()) {
                    return wrap(after.get_error());
                }
                CONJURE_TRY_ASSIGN(core::json::document rows, text_changes(before, after.value()));
                saved->rows = without_older_copies(context, std::move(rows));
                // A part the game made was never in the saved scene. It comes from the prefab alone.
                const auto *played = context.play().snapshot();
                for (const auto part : planned.value().handed) {
                    const auto partGuid = scene.guid_of(part).value_or(core::uuid{});
                    if (!played || played->contains(partGuid)) {
                        saved->handed.push_back({scene.name_of(part).to_string(), prefab, partGuid});
                    }
                }
            }
            source_change change = {};
            change.id = id;
            change.path = *assetPath;
            change.before.assign(reinterpret_cast<const char *>(previous.value().data()), previous.value().size());
            change.after = file.value();
            change.done = std::format("Applied '{}'.", prefab);
            change.guid = guid;
            if (draft) {
                return apply_child(invocation, std::move(saved), older.around(id), std::move(change), planned->scene);
            }
            return write_source(invocation, std::move(saved), older.around(id), std::move(change));
        }

        /// <summary>
        /// History's half of a step by text: puts the entries a step changed back into the scene's text, brings
        /// the open scene to that, and answers with the rows that undo it.
        /// </summary>
        core::result<command_outcome> scene_restore_text(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (!steps_go_by_text(context)) {
                tell_history(invocation, true);
                return core::make_error(
                  protocol_error_code::STALE_STATE,
                  "scene.restore_text: the open scene has no text that names its parts, or it is being played"
                );
            }
            // Only History has rows that fit the text: the ones a step answered with. Rows from anywhere else could
            // put an entry under a key that is not its own, and no Undo would find that entry again.
            if (!invocation.takingBack) {
                return invalid_args("scene.restore_text: only History runs it, with the rows of a step");
            }
            const core::json::value rows = invocation.args["entries"];
            if (!rows.is_array()) {
                return invalid_args("entries: expected the rows of a step");
            }
            const core::json::value label = invocation.args["label"];
            bool atOnce = false;
            const core::result<void> brought =
              bring_scene_rows(context, rows, "scene.restore_text", nullptr, text_versions::SHOWN, &atOnce);
            if (!brought.has_value()) {
                // Refused before anything was brought: History keeps the step, and the scene is as it was.
                if (atOnce) {
                    tell_history(invocation, true);
                }
                return brought.get_error();
            }
            command_outcome outcome = {};
            outcome.label = label.is_string() ? std::string(label.as_string()) : std::string("Restore scene");
            outcome.inverse = command_inverse{"scene.restore_text", restore_text_args(turned(rows), outcome.label)};
            return outcome;
        }

        /*-------------------------------------------------------------------*/
        // Commands

        // Create and Save As publish the same pair. The caller rolls it back on any subsequent failure.
        core::result<prefab_cleanup> put_prefab(
          editor_context &context,
          assets::asset_database *database,
          const std::string &path,
          const std::string &filePath,
          const std::string &text,
          const assets::asset_id &newId
        ) {
            const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(text.data()), text.size());

            // The path was free when the command began, and the scene was read since. A file that stands there by
            // now is not written over. The text goes to a file beside it that then takes the name: a write that
            // fails halfway would leave a file under the name that the next Create finds in its way.
            if (database->vfs().stat(filePath).has_value() ||
                database->vfs().stat(assets::meta_path_of(filePath)).has_value()) {
                return invalid_args(std::format("'{}' already exists", path));
            }
            const std::string staged = std::format("{}.tmp-{}", filePath, newId.to_string());
            core::result<void> written = database->vfs().write_file(staged, bytes);
            if (written.has_value()) {
                written = database->vfs().rename(staged, filePath);
            }
            if (!written.has_value()) {
                (void) database->vfs().remove(staged);
                return io_error(std::format("cannot write '{}': {}", filePath, written.get_error().message()));
            }
            note_asset_write(context, path, bytes);
            assets::asset_meta meta = {};
            meta.id = newId;
            meta.importerId = std::string(scene::PREFAB_IMPORTER_ID);
            const core::result<void> metaWritten = assets::write_asset_meta(
              database->vfs(),
              assets::meta_path_of(filePath),
              meta
            );
            // From here on every failure, and a completion that finds its world changed, removes what was written
            // (D4: a failed command leaves nothing behind). The database is looked up again when the cleanup runs:
            // the frame task runs it on the same engine (release_engine before an engine shuts down). The load of
            // the new prefab is given up before its file goes, once the caller has dropped its handle: nothing
            // waits for it any more, and a job that read the removed file would log an ERROR for an asset the
            // editor discarded on purpose (code sweep FT10).
            const prefab_cleanup cleanup = [path, filePath, text, newId](editor_context &owner) {
                assets::asset_database *current = owner.asset_database();
                if (current == nullptr) {
                    return;
                }
                // Only the pair this command wrote is taken away again. A file that holds other bytes by now, or
                // whose .meta names another asset, is somebody else's work.
                const core::result<std::vector<std::byte>> now = current->vfs().read_file(filePath);
                const core::result<assets::asset_meta> sidecar =
                  assets::read_asset_meta(current->vfs(), assets::meta_path_of(filePath));
                const bool otherBytes = now.has_value() &&
                  std::string_view(reinterpret_cast<const char *>(now.value().data()), now.value().size()) != text;
                if (otherBytes || (sidecar.has_value() && sidecar.value().id != newId)) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "'{}' was changed by another program while it was created, so it stays where it is.",
                      path
                    );
                    return;
                }
                const std::optional<assets::asset_id> registered = current->find_by_path(path);
                if (registered.has_value()) {
                    if (owner.assets() != nullptr) {
                        owner.assets()->cancel_load(*registered);
                    }
                    (void) current->delete_asset(*registered);
                    return;
                }
                (void) current->vfs().remove(filePath);
                (void) current->vfs().remove(assets::meta_path_of(filePath));
            };
            const auto failed = [&cleanup, &context](const core::error &error) -> core::result<prefab_cleanup> {
                cleanup(context);
                return error;
            };
            if (!metaWritten.has_value()) {
                return failed(io_error(std::format("cannot write the .meta of '{}'", filePath)));
            }
            const core::result<assets::asset_id> added = database->add_file(path);
            if (!added.has_value()) {
                return failed(wrap(added.get_error()));
            }
            const assets::asset_id id = added.value();
            if (id != newId) {
                return failed(io_error("The prefab was replaced while it was being created."));
            }
            const core::result<void> imported = import_now(context, *database, id);
            if (!imported.has_value()) {
                return failed(imported.get_error());
            }

            return cleanup;
        }

        core::result<command_outcome> prefab_create(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if (invocation.args.contains("asset")) {
                if (invocation.args.contains("entity") || invocation.args.contains("uuid")) {
                    return invalid_args("args.asset cannot be combined with entity or uuid");
                }
                std::string path = "";
                if (invocation.args.contains("path")) {
                    CONJURE_TRY_ASSIGN(const auto requested, require_string(invocation.args, "path"));
                    if (core::str::trim(requested).empty()) {
                        return invalid_args("args.path must not be empty");
                    }
                    if (requested.find('#') != std::string_view::npos) {
                        return invalid_args("args.path must name a prefab file without a sub-asset suffix");
                    }
                    path = normalise_prefab_path(requested);
                    CONJURE_TRY(check_prefab_path(requested, path));
                }
                CONJURE_TRY_ASSIGN(auto created, create_model_prefab(invocation, std::move(path)));
                invocation.reply.succeed_mutation(std::move(created));
                return command_outcome{};
            }
            if (!invocation.args.contains("entity")) {
                return invalid_args("prefab.create needs args.asset or args.entity and args.path");
            }
            if (!invocation.args.contains("path")) {
                return invalid_args("args.path is required with args.entity");
            }
            if (!context.has_scene()) {
                return core::make_error(protocol_error_code::SCENE_NOT_OPEN, "an entity needs an open scene");
            }
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const ecs::entity root, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            std::string path = normalise_prefab_path(pathText);
            CONJURE_TRY(check_prefab_path(pathText, path));
            CONJURE_TRY(prepare_asset_write(context, path, asset_write_target::NEW_SOURCE));
            std::optional<core::uuid> wanted = std::nullopt;
            if (invocation.args.contains("uuid")) {
                wanted = core::uuid::parse(string_or(invocation.args, "uuid", ""));
                if (!wanted.has_value() || wanted->is_null()) {
                    return invalid_args("args.uuid: expected a uuid");
                }
            }
            const bool byText = steps_go_by_text(context);
            if (byText) {
                // The plan compares the scene with the prefabs as their files are now.
                filing::wait_for_prefabs(context);
                CONJURE_TRY(context.prefab_following().follow(context));
                if (!scene.contains(root)) {
                    return stale("prefab.create", "the entity was destroyed");
                }
            }
            const auto previous = root_prefab(scene, root);
            const std::string name = scene.name_of(root).to_string();
            const core::result<scene::prefab_document> document = scene::prefab::build_document(scene, root, name);
            if (!document.has_value()) {
                return wrap(document.get_error());
            }
            if (wanted.has_value()) {
                // A new uuid is inside nothing yet. A chosen one can be that of a missing prefab the subtree holds.
                CONJURE_TRY(check_prefab_cycle(*database, *wanted, *document.value().archive));
            }
            CONJURE_TRY_ASSIGN(const std::string shape, prefab_text(document.value()));
            const assets::asset_id newId = wanted.has_value() ? *wanted : assets::asset_id::generate();
            std::string text = shape;
            if (byText) {
                // A scene whose text names its parts gets a prefab that names its parts: a copy inside the
                // subtree stays a copy of its prefab there.
                CONJURE_TRY_ASSIGN(const scene::planned_prefab planned, plan_created(context, root, newId, name));
                core::result<std::string> named = scene::write_prefab_file(planned.file);
                if (!named.has_value()) {
                    return wrap(named.get_error());
                }
                text = std::move(named).value();
            }
            // Save both files before marking the subtree. History keeps the original bytes and chosen uuid.
            CONJURE_TRY_ASSIGN(const std::string filePath, file_path_for(*database, path));
            const assets::asset_id id = newId;
            CONJURE_TRY_ASSIGN(auto cleanup, put_prefab(context, database, path, filePath, text, id));
            prefab_completion completion = {};
            completion.command = "prefab.create";
            completion.id = id;
            completion.cleanup = cleanup;
            prefab_create_target target = {};
            target.root = root;
            target.previous = previous;
            target.name = name;
            target.text = text;
            target.byText = byText;
            target.path = path;
            target.id = id;
            completion.finish = [target, filePath](
                                  command_invocation &finishing, const scene::prefab_asset &asset
                                ) -> core::result<command_outcome> {
                editor_context &owner = finishing.context;
                // The subtree becomes a copy of the prefab that was written. A file another program wrote while
                // the prefab loaded is another prefab than the one this subtree was written as.
                assets::asset_database *current = owner.asset_database();
                if (current != nullptr) {
                    const core::result<std::vector<std::byte>> now = current->vfs().read_file(filePath);
                    if (!now.has_value() ||
                        std::string_view(reinterpret_cast<const char *>(now.value().data()), now.value().size()) !=
                          target.text) {
                        return stale("prefab.create", "another program changed the new file");
                    }
                }
                return finish_create(target, owner, asset);
            };
            return run_completion(invocation, std::move(completion));
        }

        // These commands act on the stack from outside prefab_target. Saving uses the same
        // conflict checks, file history and publication as the Save button.
        command_outcome prefab_state(const editor_context &context) {
            command_outcome outcome = {};
            if (const auto *front = context.viewed_prefab()) {
                outcome.result = core::json::object({{"document", front->token}, {"prefab", front->describe()}});
            }
            return outcome;
        }

        core::result<command_outcome> prefab_open(command_invocation &invocation) {
            auto &context = invocation.context;
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view reference, require_string(invocation.args, "prefab"));
            CONJURE_TRY_ASSIGN(const assets::asset_id id, resolve_prefab(*database, reference));
            CONJURE_TRY(context.open_prefab(id));
            return prefab_state(context);
        }

        core::result<command_outcome> prefab_save(command_invocation &invocation) {
            auto &context = invocation.context;
            const auto *front = context.viewed_prefab();
            if (front == nullptr) {
                return core::make_error(protocol_error_code::STALE_STATE, "Open a prefab first.");
            }
            if (front->humanEdits) {
                return core::make_error(protocol_error_code::BUSY, "The person editing this prefab must save it.");
            }
            CONJURE_TRY(save_view(context, front->address(), {}, invocation.clientId));
            return prefab_state(context);
        }

        core::result<command_outcome> prefab_close(command_invocation &invocation) {
            auto &context = invocation.context;
            auto *front = context.viewed_prefab();
            if (front == nullptr) {
                return core::make_error(protocol_error_code::STALE_STATE, "Open a prefab first.");
            }
            if (context.is_dragging() || context.scene_flying()) {
                return core::make_error(protocol_error_code::BUSY, "Finish editing before closing the prefab.");
            }
            if (front->dirty && !bool_or(invocation.args, "discard", false)) {
                return core::make_error(protocol_error_code::BUSY, "Save first or pass discard to lose the edits.");
            }
            front->dirty = false;
            context.leave_prefab();
            return prefab_state(context);
        }

        core::result<command_outcome> prefab_instantiate(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view reference, require_string(invocation.args, "prefab"));
            CONJURE_TRY_ASSIGN(const assets::asset_id id, resolve_prefab(*database, reference));
            CONJURE_TRY(check_draft_child(context, id));
            CONJURE_TRY_ASSIGN(const u32 count, u32_or(invocation.args, "count", 1));
            if (count == 0 || count > 100000) {
                return invalid_args("args.count: expected 1..100000");
            }
            scene::instantiate_options options = {};
            const bool hasParent = invocation.args.contains("parent") && !invocation.args["parent"].is_null();
            if (hasParent) {
                CONJURE_TRY_ASSIGN(options.parent, resolve_entity(invocation, invocation.args["parent"]));
            } else if (const auto *draft = context.editing_prefab()) {
                options.parent = draft->root;
            }
            if (invocation.args.contains("name")) {
                const std::string_view rootName = string_or(invocation.args, "name", "");
                CONJURE_TRY(check_entity_name(rootName, "args.name"));
                options.rootName = core::string_id(rootName);
            }
            if (invocation.args.contains("transform")) {
                CONJURE_TRY_ASSIGN(
                  const math::transform transform,
                  read_transform(invocation.args["transform"], "args.transform", math::transform())
                );
                options.rootTransform = scene::local_transform::from_transform(transform);
            }
            // Optional root guids (one per instance): a command file replays deterministically with them, as the
            // members' guids are derived from them (pin_member_guids).
            std::vector<core::uuid> wantedGuids = {};
            const core::json::value wanted = invocation.args["guids"];
            if (wanted.is_valid()) {
                if (!wanted.is_array() || wanted.size() != count) {
                    return invalid_args("args.guids: expected one guid per instance");
                }
                std::unordered_set<core::uuid> seen = {};
                seen.reserve(count);
                wantedGuids.reserve(count);
                for (const core::json::value entry : wanted) {
                    const std::optional<core::uuid> parsed = core::uuid::parse(entry.as_string(""));
                    if (!parsed.has_value() || parsed->is_null()) {
                        return invalid_args("args.guids: expected uuid strings");
                    }
                    if (!scene.find_guid(*parsed).is_null()) {
                        return invalid_args(std::format("args.guids: {} is already in use", parsed->to_string()));
                    }
                    if (!seen.insert(*parsed).second) {
                        return invalid_args(std::format("args.guids: {} is listed twice", parsed->to_string()));
                    }
                    wantedGuids.push_back(*parsed);
                }
            }

            prefab_completion completion = {};
            completion.command = "prefab.instantiate";
            completion.id = id;
            prefab_instantiate_target target = {};
            target.id = id;
            target.count = count;
            target.options = options;
            target.hasParent = !options.parent.is_null();
            target.wantedGuids = std::move(wantedGuids);
            completion.finish = [target](command_invocation &finishing, const scene::prefab_asset &asset) {
                editor_context &owner = finishing.context;
                return finish_instantiate(target, owner, asset);
            };
            return run_completion(invocation, std::move(completion));
        }

        core::result<command_outcome> inspect_prefab_copy(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const ecs::entity root, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const auto list, changes::inspect(invocation.context, root));
            command_outcome outcome = {};
            outcome.result = list.describe();
            return outcome;
        }

        core::result<command_outcome> prefab_apply(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if ((invocation.args.contains("change") || context.editing_prefab()) && !steps_go_by_text(context)) {
                return not_available("Stop Play and open a connected copy first.");
            }
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const assets::asset_database *database, commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            if (root.is_null()) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const scene::prefab_instance *instance = scene.world().get<const scene::prefab_instance>(root);
            if (instance == nullptr) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const assets::asset_id id = instance->prefab.id();
            // Refused at dispatch, before the prefab loads: applying would rewrite a prefab file in a read-only
            // mount.
            if (const std::optional<std::string> assetPath = database->asset_path_of(id); assetPath.has_value()) {
                CONJURE_TRY(require_writable(context, *assetPath));
            }

            // A scene whose text names its parts is applied by that text, which is planned with the prefab's file:
            // nothing is loaded first, and a prefab nobody can read is refused under its name.
            // While the game plays the same: the file is written, and Stop gives the scene of before what the
            // Apply did to the text.
            if (steps_go_by_text(context) || plays_by_text(context)) {
                const scene_note before = context.dispatcher().note_scene();
                CONJURE_TRY_ASSIGN(command_outcome outcome, apply_by_text(invocation, entity, id));
                outcome.before = before;
                invocation.reply.succeed_mutation(std::move(outcome));
                return command_outcome{};
            }

            prefab_completion completion = {};
            completion.command = "prefab.apply";
            completion.id = id;
            // The instance is applied as it is at completion (owner answer Q2): edits made while the prefab
            // loaded are part of what is written.
            completion.finish = [entity, id](command_invocation &finishing, const scene::prefab_asset &asset) {
                editor_context &owner = finishing.context;
                return finish_apply(entity, id, owner, asset);
            };
            auto applied = run_completion(invocation, std::move(completion));
            // Redo runs synchronously. Only the incomplete-payload check returns this scene error before
            // finish_apply runs. Failures after a write must keep their normal partial-failure handling.
            if (!applied.has_value() && applied.get_error().is(scene::scene_error::PREFAB_NOT_LOADED)) {
                invocation.errorDetails.set("unchanged", true);
            }
            return applied;
        }

        core::result<command_outcome> prefab_revert(command_invocation &invocation) {
            editor_context &context = invocation.context;
            if ((invocation.args.contains("change") || context.editing_prefab()) && !steps_go_by_text(context)) {
                return not_available("Stop Play and open a connected copy first.");
            }
            scene::scene &scene = context.scene();
            CONJURE_TRY(commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            const scene::prefab_instance *instance =
              root.is_null() ? nullptr : scene.world().get<const scene::prefab_instance>(root);
            if (instance == nullptr) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const assets::asset_id id = instance->prefab.id();
            if (steps_go_by_text(context)) {
                // By the scene's text a Revert goes back to the prefab the copy shows, so no file has to be loaded
                // first. A copy that shows nothing of its prefab is refused there, with the prefab's name.
                CONJURE_TRY_ASSIGN(const auto selected, chosen_row(invocation, root, id, false));
                const scene_note before = context.dispatcher().note_scene();
                CONJURE_TRY_ASSIGN(
                  command_outcome outcome,
                  step_by_text(context, root, scene::scene_step::REVERT, selected ? &*selected : nullptr)
                );
                outcome.before = before;
                invocation.reply.succeed_mutation(std::move(outcome));
                return command_outcome{};
            }

            prefab_completion completion = {};
            completion.command = "prefab.revert";
            completion.id = id;
            completion.finish = [entity, id](command_invocation &finishing, const scene::prefab_asset &asset) {
                editor_context &owner = finishing.context;
                return finish_revert(entity, id, owner, asset);
            };
            return run_completion(invocation, std::move(completion));
        }

        core::result<command_outcome> prefab_unpack(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            if (root.is_null()) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const bool recursive = bool_or(invocation.args, "recursive", false);
            if (steps_go_by_text(context)) {
                // With all that is in the copy, the step is still one plan.
                return step_by_text(
                  context, root, recursive ? scene::scene_step::UNPACK_ALL : scene::scene_step::UNPACK
                );
            }
            // Capture the markers so undo can put them back through component.add.
            std::vector<command_inverse> restores = {};
            const ecs::component_id instanceId = scene.ids().prefabInstance;
            const ecs::component_id linkId = scene.ids().prefabLink;
            std::vector<ecs::entity> members = {};
            scene.tree().collect_subtree(root, members);
            for (usize index = 0; index < members.size();) {
                const ecs::entity member = members[index];
                if (!recursive && member != root && scene.world().has_raw(member, instanceId)) {
                    // Unpack leaves the whole nested instance intact. Its members are contiguous in pre-order.
                    index += scene.tree().subtree_size(member);
                    continue;
                }
                ++index;
                const std::string guid = guid_or_empty(scene, member);
                if (const auto *tie = scene.world().get<const scene::prefab_link>(member)) {
                    CONJURE_TRY_ASSIGN(const core::json::document link, access::read_component(scene, member, linkId));
                    auto args = core::json::object({
                      {"entity", guid}, {"type", "conjure.scene.prefab_link"}, {"value", link},
                    });
                    if (!tie->owner.is_null()) {
                        args.set("prefabOwner", guid_or_empty(scene, tie->owner));
                    }
                    restores.push_back(command_inverse{"component.add", std::move(args)});
                }
                if (scene.world().has_raw(member, instanceId)) {
                    CONJURE_TRY_ASSIGN(
                      const core::json::document instance,
                      access::read_component(scene, member, instanceId)
                    );
                    restores.push_back(command_inverse{
                      "component.add",
                      core::json::object({
                        {"entity", guid},
                        {"type", "conjure.scene.prefab_instance"},
                        {"value", instance},
                      }),
                    });
                }
            }
            const core::result<void> unpacked = scene::prefab::unpack(scene, root, recursive);
            if (!unpacked.has_value()) {
                return wrap(unpacked.get_error());
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, root));
            command_outcome outcome = {};
            outcome.label = std::format("Unpack '{}'", scene.name_of(root).to_string());
            outcome.result = core::json::object({{"guid", guid}, {"entities", members.size()}});
            outcome.inverse = command_inverse{"editor.batch", batch_args(restores, "Repack prefab")};
            return outcome;
        }

        /// <summary>
        /// History's half of a step over several files (filing): the record history keeps says what to write.
        /// </summary>
        core::result<command_outcome> prefab_restore_files(command_invocation &invocation) {
            filing::history *saved = filing::kept_files(invocation.files.edit);
            if (saved == nullptr) {
                return invalid_args("prefab.restore_files: only history runs it, with the record of the step");
            }
            return filing::replay(invocation, *saved, invocation.files.undo);
        }
    }

    namespace {

        /// <summary>
        /// The prefabs as the open scene shows them, which are the versions its text was joined with, and the
        /// published one for a prefab it shows no copy of.
        /// </summary>
        struct shown_prefabs {
            std::shared_ptr<const scene::scene_text> kept = nullptr;
            scene::prefab_lookup published = {};

            [[nodiscard]] static std::shared_ptr<const scene::joined_tree> find(
              void *user,
              const assets::asset_id &prefab
            ) {
                const shown_prefabs &self = *static_cast<const shown_prefabs *>(user);
                if (self.kept != nullptr) {
                    for (const scene::joined_version &version : self.kept->joinedWith) {
                        if (version.prefab == prefab && version.tree != nullptr) {
                            return version.tree;
                        }
                    }
                }
                return self.published.find != nullptr ? self.published.find(self.published.user, prefab) : nullptr;
            }

            [[nodiscard]] scene::prefab_lookup lookup() noexcept {
                return {.find = &shown_prefabs::find, .user = this};
            }
        };
    }

    // Resolve the id again on every Save. A move within the project is fine, a file that took its
    // place is not, even if its contents happen to be identical. Keep the BOM with the original bytes.
    [[nodiscard]] core::result<draft_source> read_source(
      const assets::asset_database &database,
      const assets::asset_id &id
    ) {
        const auto path = database.asset_path_of(id);
        const auto file = database.file_path_of(id);
        const auto meta = database.read_meta(id);
        if (!path || !file || !core::str::iends_with(*path, ".prefab.json") ||
          !meta.has_value() || meta.value().id != id) {
            return core::make_error(
              protocol_error_code::STALE_STATE, "The prefab is missing or has been replaced."
            );
        }
        const auto bytes = source_files(database, id).read_file(*file);
        if (!bytes.has_value()) {
            return read_failure(*file, bytes.get_error());
        }
        draft_source source = {};
        source.path = *path;
        source.bytes.assign(reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size());
        source.fromModel = meta.value().unknown.root()["modelPrefab"]["prefab"].as_string() == id.to_string();
        return source;
    }

    core::result<scene::prefab_draft> open_prefab_draft(editor_context &context, const assets::asset_id &id) {
        CONJURE_TRY_ASSIGN(const auto *database, commands_prefab_require_database(context));
        CONJURE_TRY_ASSIGN(draft_source file, read_source(*database, id));
        project_texts texts(context, *database);
        return texts.draft(id, std::move(file.bytes), file.path);
    }

    core::result<scene::prefab_draft> recover_prefab_draft(
      editor_context &context,
      const assets::asset_id &id,
      std::string bytes,
      const std::string &path
    ) {
        CONJURE_TRY_ASSIGN(const auto *database, commands_prefab_require_database(context));
        project_texts texts(context, *database);
        return texts.draft(id, std::move(bytes), path);
    }

    core::result<command_outcome> save_as_prefab_draft(
      command_invocation &invocation,
      const scene::scene &source,
      scene::prefab_draft &draft,
      std::string_view wanted
    ) {
        auto &context = invocation.context;
        CONJURE_TRY_ASSIGN(auto *database, commands_prefab_require_database(context));
        std::string path = normalise_prefab_path(wanted);
        CONJURE_TRY(check_prefab_path(wanted, path));
        const auto *front = context.viewed_prefab();
        if (!front || &front->draft != &draft || &front->scene != &source || front->fromModel ||
            !context.play().is_editing() || invocation.takingBack || core::str::trim(wanted).empty() ||
            wanted.find('#') != std::string_view::npos || core::str::iequals(path, front->sourcePath)) {
            return invalid_args("Choose a different name under Assets for this prefab.");
        }
        CONJURE_TRY(prepare_asset_write(context, path, asset_write_target::NEW_SOURCE));
        CONJURE_TRY_ASSIGN(const std::string filePath, file_path_for(*database, path));
        scene::prefab_draft copy = draft;
        const auto id = assets::asset_id::generate();
        copy.id = id;
        const usize start = path.find_last_of('/') + 1;
        copy.kept.file.name = path.substr(start, path.size() - start - std::string_view(".prefab.json").size());
        copy.normalised.clear();
        project_texts texts(context, *database);
        CONJURE_TRY_ASSIGN(auto next, scene::write_prefab_draft(source, copy, texts.trees()));
        CONJURE_TRY(texts.draft(id, next.bytes, path));
        CONJURE_TRY(check_prefab_cycle(*database, id, *next.tree->archive));
        CONJURE_TRY_ASSIGN(auto cleanup, put_prefab(context, database, path, filePath, next.bytes, id));
        const std::string metaPath = assets::meta_path_of(path);
        const auto meta = context.filesystem().read_file(metaPath);
        if (!meta.has_value()) {
            cleanup(context);
            return read_failure(metaPath, meta.get_error());
        }

        // No scene markers or remapping. Even the copy that opened this draft keeps its original link.
        const auto uuid = id.to_string();
        command_outcome outcome = {};
        outcome.label = std::format("Save prefab as '{}'", path);
        outcome.inverse = command_inverse{"asset.delete", core::json::object({{"asset", uuid}})};
        guard_asset_write(context, *outcome.inverse, id, path, next.bytes);
        outcome.replay = command_request{"asset.restore", core::json::object({
          {"path", path},
          {"contentBase64", base64_encode(std::as_bytes(std::span(next.bytes)))},
          {"metaBase64", base64_encode(meta.value())},
        })};
        const auto size = undo_stack::size_of(outcome.label, *outcome.replay, *outcome.inverse);
        const auto room = context.dispatcher().reserve_undo(invocation, outcome.label, size);
        if (!room.has_value() || room.value() != undo_keeping::RECORDED) {
            cleanup(context);
            if (!room.has_value()) {
                return room.get_error();
            }
            return not_available("There is not enough room to undo Save As.");
        }
        draft = std::move(next);
        context.events().emit(editor_event::ASSET_IMPORTED, core::json::object({{"uuid", uuid}, {"path", path}}));
        return outcome;
    }

    core::result<command_outcome> save_prefab_draft(
      command_invocation &invocation,
      const scene::scene &source,
      scene::prefab_draft &draft
    ) {
        editor_context &context = invocation.context;
        if (!context.play().is_editing() || invocation.takingBack || &context.world() == &source.world()) {
            return not_available("Open the prefab outside Play to save it.");
        }
        CONJURE_TRY_ASSIGN(const auto *database, commands_prefab_require_database(context));
        CONJURE_TRY_ASSIGN(draft_source file, read_source(*database, draft.id));
        CONJURE_TRY(require_writable(context, file.path));
        if (file.fromModel) {
            return not_available("This prefab comes from a model and is read-only.");
        }
        if (file.bytes != draft.bytes) {
            return core::make_error(protocol_error_code::STALE_STATE, "'{}' changed on disk.", file.path);
        }
        project_texts texts(context, *database);
        CONJURE_TRY_ASSIGN(scene::prefab_draft next, scene::write_prefab_draft(source, draft, texts.trees()));
        if (next.bytes == file.bytes) {
            command_outcome unchanged = {};
            unchanged.skipRecording = true;
            return unchanged;
        }
        // Capture compares with the copies on screen. Separately check the proposed dependency graph
        // against the actual files, including unpublished changes below an instance.
        project_texts fresh(context, *database);
        CONJURE_TRY(fresh.draft(draft.id, next.bytes, file.path));
        CONJURE_TRY(check_prefab_cycle(*database, draft.id, *next.tree->archive));
        older_file_search older(context, *database, texts);
        const std::string name = prefab_name(*database, draft.id);
        auto saved = std::make_shared<filing::history>();
        saved->label = std::format("Save prefab '{}'", name);
        source_change change = {};
        change.id = draft.id;
        change.path = std::move(file.path);
        change.before = std::move(file.bytes);
        change.after = next.bytes;
        change.done = std::format("Saved '{}'.", name);
        // A source Save always has a project inverse. Undo and Redo use its stored sides, never this draft.
        invocation.allowUnrecorded = false;
        CONJURE_TRY_ASSIGN(
          command_outcome outcome, write_source(invocation, std::move(saved), older.around(draft.id), std::move(change))
        );
        draft = std::move(next);
        return outcome;
    }

    bool prefab_can_be_unpacked(editor_context &context, const assets::asset_id &prefab, bool openScene) {
        shown_prefabs shown = {
            .kept = openScene ? context.kept_scene_text() : nullptr,
            .published = scene::published_prefabs(context.assets())
        };
        if (shown_prefabs::find(&shown, prefab) != nullptr) {
            return true;
        }
        // A file that did not import is known as such: nobody has to try it again, and log it again.
        const assets::asset_database *database = context.asset_database();
        const std::optional<assets::asset_record> record =
          database != nullptr ? database->find(prefab) : std::nullopt;
        if (context.assets() == nullptr || !record.has_value() ||
            record->status != assets::asset_record_status::OK) {
            return false;
        }
        const core::result<assets::asset_handle> loaded =
          context.assets()->load_blocking(prefab, assets::blocking_load_warning::EXPECTED);
        return loaded.has_value() && shown_prefabs::find(&shown, prefab) != nullptr;
    }

    core::result<std::string> nested_text_after(
      editor_context &context,
      const core::json::value &text,
      std::string_view name,
      std::span<const text_copy> copies,
      bool openScene
    ) {
        core::result<scene::prefab_file> read = scene::read_prefab_file(text, name);
        if (!read.has_value()) {
            return wrap(read.get_error());
        }
        scene::prefab_file file = std::move(read).value();
        if (!copies.empty()) {
            std::vector<scene::prefab_path> paths = {};
            for (const text_copy &copy : copies) {
                if (copy.index >= (copy.change ? file.changes.size() : file.instances.size())) {
                    return core::make_error(
                      protocol_error_code::STALE_STATE, "The reference in '{}' changed. Check it again.", name
                    );
                }
                if (copy.change) {
                    paths.push_back(file.changes[copy.index].part);
                } else {
                    paths.push_back(scene::prefab_path{{file.instances[copy.index].guid}});
                }
            }
            const assets::asset_database *database = context.asset_database();
            if (database == nullptr) {
                return not_available("the asset database is not available (cooked project or no project)");
            }
            // A file is joined with the prefabs as they are published, so each it names is loaded for the join.
            std::vector<assets::asset_handle> held = {};
            const auto hold = [&](const assets::asset_id &prefab) {
                if (context.assets() != nullptr && !prefab.is_null()) {
                    core::result<assets::asset_handle> loaded =
                      context.assets()->load_blocking(prefab, assets::blocking_load_warning::EXPECTED);
                    if (loaded.has_value()) {
                        held.push_back(std::move(loaded).value());
                    }
                }
            };
            for (const scene::file_instance &instance : openScene ? std::span<const scene::file_instance>{} :
                   std::span<const scene::file_instance>(file.instances)) {
                hold(instance.prefab);
            }
            for (const scene::file_change &change : openScene ? std::span<const scene::file_change>{} :
                   std::span<const scene::file_change>(file.changes)) {
                if (change.prefab.has_value()) {
                    hold(*change.prefab);
                }
            }
            shown_prefabs shown = {
                .kept = openScene ? context.kept_scene_text() : nullptr,
                .published = scene::published_prefabs(context.assets())
            };
            project_texts texts(context, *database);
            core::result<scene::prefab_file> apart =
              scene::unpack_in_file(file, paths, texts.lookup(), shown.lookup(), context.components());
            if (!apart.has_value()) {
                return wrap(apart.get_error());
            }
            file = std::move(apart).value();
        }
        core::result<std::string> written = scene::write_prefab_file(file);
        if (!written.has_value()) {
            return wrap(written.get_error());
        }
        return written;
    }

    core::status check_draft_child(editor_context &context, const assets::asset_id &inner) {
        const auto *draft = context.editing_prefab();
        if (!draft || inner.is_null()) {
            return {};
        }
        CONJURE_TRY_ASSIGN(const auto *database, commands_prefab_require_database(context));
        std::unordered_set<assets::asset_id> seen = {};
        return check_prefab_inside(*database, draft->id, inner, seen);
    }

    core::status prepare_pasted_prefabs(
      editor_context &context,
      const scene::prefab_file &addition,
      scene::scene_text &kept
    ) {
        const auto *database = context.asset_database();
        std::optional<project_texts> texts = {};
        if (database != nullptr) {
            texts.emplace(context, *database);
        }
        std::set<assets::asset_id> checked = {};
        const auto need = [&](const assets::asset_id &id, std::string_view label) -> core::status {
            if (id.is_null() || !checked.insert(id).second) {
                return {};
            }
            CONJURE_TRY(check_draft_child(context, id));
            const auto missing = [&](const assets::asset_id &which) {
                const auto name = database ? prefab_name(*database, which) : which.to_string();
                return invalid_args(std::format("Cannot paste '{}'. The prefab '{}' is missing.", label, name));
            };
            if (database != nullptr && (!database->contains(id) || !has_source(context, id))) {
                return missing(id);
            }
            auto known = std::ranges::find(kept.joinedWith, id, &scene::joined_version::prefab);
            auto tree = known != kept.joinedWith.end() ? known->tree : nullptr;
            if (!tree && texts) {
                tree = texts->tree_of(id);
            }
            if (!tree || !tree->archive) {
                return missing(id);
            }
            for (const auto &part : tree->table) {
                if (part.placeholder) {
                    return missing(part.originPrefab);
                }
            }
            if (known == kept.joinedWith.end()) {
                kept.joinedWith.push_back({id, tree});
            } else if (!known->tree) {
                known->tree = tree;
            }
            return {};
        };
        for (const auto &instance : addition.instances) {
            CONJURE_TRY(need(instance.prefab, instance.name));
        }
        for (const auto &change : addition.changes) {
            if (change.prefab) {
                CONJURE_TRY(need(*change.prefab, "nested copy"));
            }
        }
        return {};
    }

    core::result<core::json::document> scene_text_rows(std::string_view before, std::string_view after) {
        return text_changes(before, after);
    }

    core::json::document turned_rows(const core::json::value &rows) {
        return turned(rows);
    }

    core::result<core::json::document> rows_after_play(
      editor_context &context,
      const core::json::value &rows,
      play_fit &found
    ) {
        found = {};
        CONJURE_TRY_ASSIGN(const std::string before, context.write_scene());
        CONJURE_TRY_ASSIGN(const std::string after, fitted_text(context, before, rows, found));
        return text_changes(before, after);
    }

    core::result<void> bring_scene_rows(
      editor_context &context,
      const core::json::value &rows,
      std::string_view command,
      std::shared_ptr<entity_links> *links,
      text_versions versions,
      bool *refusedAtOnce
    ) {
        if (refusedAtOnce != nullptr) {
            *refusedAtOnce = true;
        }
        CONJURE_TRY_ASSIGN(const std::string before, context.write_scene());
        CONJURE_TRY_ASSIGN(const scene::prefab_file wanted, text_with_rows(before, rows, context.scene().name()));
        if (context.editing_prefab() && command == "scene.restore_text") {
            // Redo can arrive after a dependency has been edited outside this document.
            for (const auto &copy : wanted.instances) {
                CONJURE_TRY(check_draft_child(context, copy.prefab));
            }
            for (const auto &part : wanted.changes) {
                if (part.prefab) {
                    CONJURE_TRY(check_draft_child(context, *part.prefab));
                }
            }
        }
        if (refusedAtOnce != nullptr) {
            *refusedAtOnce = false;
        }
        const core::result<void> brought = bring_open_scene(context, wanted, links, versions);
        if (!brought.has_value()) {
            bring_back(context, command, before);
            return brought.get_error();
        }
        return core::result<void>::success();
    }

    core::result<void> prefab_history::check_apply(editor_context &context) const {
        // #376. A code reload can leave the old payload resident with component values stripped.
        // Preserve Apply's synchronous check even though redo writes the recorded bytes.
        auto &manager = *context.assets();
        const auto loaded = manager.load_blocking(asset, assets::blocking_load_warning::EXPECTED);
        if (!loaded.has_value()) {
            return stripped_prefab(manager.find_slot(asset)) ?
              wrap(incomplete_prefab(asset)) : wrap(loaded.get_error());
        }
        const auto payload = prefab_payload(loaded.value());
        if (!payload.has_value()) {
            return wrap(payload.get_error());
        }
        return core::result<void>::success();
    }

    void register_prefab_commands(command_registry &registry) {
        constexpr auto NAVIGATION = command_flags::REQUIRES_PROJECT | command_flags::EDITING_ONLY |
          command_flags::NOT_IN_BATCH;
        add_command(
          registry,
          make_command(
            "prefab.open",
            "Open Prefab",
            "Open a prefab by path or UUID. If one is already open, put its document number beside cmd. "
            "Returns the new document number to use for edits, Save, and Close. Model prefabs are read-only.",
            R"({"type":"object","properties":{"prefab":{"type":"string"}},"required":["prefab"]})",
            ANY_OBJECT_SCHEMA.data(),
            NAVIGATION,
            &prefab_open
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.save",
            "Save Prefab",
            "Save the current prefab with one project Undo step. Put document beside cmd. "
            "Only the person editing the prefab can save their changes.",
            R"({"type":"object"})",
            ANY_OBJECT_SCHEMA.data(),
            NAVIGATION,
            &prefab_save
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.close",
            "Close Prefab",
            "Return to the previous document. Put document beside cmd. Unsaved edits require discard set to true.",
            R"({"type":"object","properties":{"discard":{"type":"boolean"}}})",
            ANY_OBJECT_SCHEMA.data(),
            NAVIGATION,
            &prefab_close
          )
        );
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        add_command(
          registry,
          make_command(
            "prefab.create",
            "Create Prefab",
            "Editing state only. Pass asset (a glTF model path or uuid) to create a prefab without changing the "
            "scene. Its path defaults to <model>.prefab.json beside the model. An existing name is refused. "
            "Pass entity and path to save an open scene's subtree and mark it as the prefab's first instance. "
            "The entity form answers "
            "once the new prefab has loaded (inside editor.batch at once), with STALE_STATE and the file removed "
            "when the scene, the play state, the entity or its subtree changed meanwhile. A path in the engine's or "
            "a module's read-only content is READ_ONLY_MOUNT.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"asset":{{"type":"string"}},"path":{{"type":"string"}},)"
              R"("uuid":{{"type":"string"}}}}}})",
              entityRef
            ),
            R"({"type":"object","properties":{"uuid":{"type":"string"},"path":{"type":"string"},)"
            R"("guid":{"type":"string"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::EDITING_ONLY |
              command_flags::ASYNC | command_flags::SYNC_IN_BATCH,
            &prefab_create
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.instantiate",
            "Place Prefab",
            "Instantiates a prefab (uuid or path) count times under a parent, with an optional root name, transform "
            "and root guids (one per instance). With guids, every other entity of an instance, nested instances "
            "included, gets a guid derived from its root's guid (a v8 uuid), so replaying the same commands gives "
            "the same member guids; without them the members get fresh random guids. Asynchronous: it answers once "
            "the prefab is loaded (at once when it is resident or inside editor.batch), with STALE_STATE when the "
            "scene, the play state, the parent or a requested guid changed meanwhile.",
            std::format(
              R"({{"type":"object","properties":{{"prefab":{{"type":"string"}},"parent":{{"type":["string","null"]}},)"
              R"("name":{{"type":"string"}},)"
              R"("transform":{{"type":"object","additionalProperties":true}},"count":{{"type":"integer","minimum":1}},)"
              R"("guids":{{"type":"array","items":{{"type":"string"}}}}}},"required":["prefab"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"guids":{"type":"array"},"prefab":{"type":"string"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE | command_flags::ASYNC |
              command_flags::SYNC_IN_BATCH,
            &prefab_instantiate
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.changes",
            "List Prefab Changes",
            "Compares one connected copy root with the prefab values it inherits, including enclosing overrides. "
            "Returns the source file, banner count and Changes rows. Placement and unavailable rows are separate "
            "from the count. Each row includes display text and raw prefabValue and copyValue. Local links point "
            "outside the copy. Supply document when looking inside a prefab.",
            std::format(R"({{"type":"object","properties":{{"entity":{}}},"required":["entity"]}})", entityRef),
            R"({"type":"object","properties":{"guid":{"type":"string"},"source":{"type":"string"},)"
            R"("path":{"type":"string"},"nested":{"type":"boolean"},"overrides":{"type":"integer"},)"
            R"("changes":{"type":"array","items":{"type":"object"}}}})",
            command_flags::READ_ONLY | command_flags::REQUIRES_SCENE,
            &inspect_prefab_copy
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.apply",
            "Apply Prefab Changes",
            "Writes an instance's current state back into its prefab asset. While playing the file change is kept: "
            "play.stop records it for undo with the session's other file changes, and gives the scene of before "
            "play what the apply took from its instance. WRONG_PLAY_STATE while playing for an instance that shows "
            "a prefab that changed since play.start. Asynchronous: it answers once the "
            "prefab is loaded (at once when it is resident or inside editor.batch) and applies the instance as it is "
            "then, with STALE_STATE when the scene or the play state changed or the entity left the instance. An "
            "instance of a prefab in the engine's or a module's read-only content is READ_ONLY_MOUNT. "
            "Pass change from prefab.changes for a single row in Edit. "
            "Writes the inner source in project history from a writable draft.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"change":{{"type":"string"}}}},"required":["entity"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"uuid":{"type":"string"},"path":{"type":"string"},)"
            R"("guid":{"type":"string"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::REQUIRES_SCENE |
              command_flags::ON_DISK | command_flags::ASYNC | command_flags::SYNC_IN_BATCH,
            &prefab_apply
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.revert",
            "Revert Prefab Changes",
            "Replaces a prefab instance (any entity of it names it) with a fresh one from its asset at the same place, "
            "keeping the root's guid, name and local transform: the instance's overrides (overrides counts them: each "
            "entity added or removed and each component changed, the root's name, transform and parent left out) are "
            "dropped and every other entity gets a fresh guid. Undo puts the instance back as it was. Asynchronous: it "
            "answers once the prefab is loaded (at once when it is resident or inside editor.batch) and reverts the "
            "instance as it is then, with STALE_STATE when the scene or the play state changed or the entity left the "
            "instance. "
            "Pass change from prefab.changes for a single row in Edit. "
            "Reverts inside a writable draft in its own history.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"change":{{"type":"string"}}}},"required":["entity"]}})",
              entityRef
            ),
            R"({"type":"object","properties":{"guid":{"type":"string","description":"the instance root"},)"
            R"("entities":{"type":"integer","description":"the reverted instance's entities"},)"
            R"("overrides":{"type":"integer","description":"the overrides the revert dropped"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::REQUIRES_SCENE |
              command_flags::ASYNC | command_flags::SYNC_IN_BATCH,
            &prefab_revert
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.unpack",
            "Unpack Prefab",
            "Removes the prefab markers of an instance so it becomes plain entities.",
            std::format(R"({{"type":"object","properties":{{"entity":{},"recursive":{{"type":"boolean"}}}},)"
            R"("required":["entity"]}})", entityRef),
            R"({"type":"object","properties":{"guid":{"type":"string"},"entities":{"type":"integer"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &prefab_unpack
          )
        );
        add_command(
          registry,
          make_command(
            "scene.restore_text",
            "Restore Scene Text",
            "History alone puts back what a step changed in the scene's text: the undo and the redo of a step that "
            "changes what the scene says about a prefab instance (prefab.revert, prefab.unpack). Each row names an "
            "entry of the text, what it was when the step left it, and what it becomes. What the rows do not name "
            "stays as it is, and every entity whose part the text still names stays the same entity. STALE_STATE "
            "while the scene is played, when its file is from before prefabs stayed connected, or when an entry "
            "changed since the step. INVALID_ARGS for a request that is not History's.",
            R"({"type":"object","properties":{"entries":{"type":"array","items":{"type":"object"}},)"
            R"("label":{"type":"string"}},"required":["entries"]})",
            R"({"type":"object","properties":{"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &scene_restore_text
          )
        );
        add_command(
          registry,
          make_command(
            "prefab.restore_files",
            "Restore Prefab Files",
            "History alone takes back, or makes again, a step that wrote several prefab and scene files: a change "
            "of a prefab together with the older files that hold it. Undo writes the changed prefab first and the "
            "files that hold it after it, Redo the other way, and the open scene's text gets back the entries the "
            "step changed. STALE_STATE, with nothing written, when another program changed the prefab since. A "
            "converted file that was changed is left as it is and the rest goes on; Redo does so only while that "
            "file names the prefabs in it. IO_ERROR naming the file when a write or the import fails: what was "
            "written is written back, and the step can be tried again.",
            R"({"type":"object","properties":{}})",
            R"({"type":"object","properties":{"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &prefab_restore_files
          )
        );
    }
}

namespace conjure::editor::filing {

    older_files older_files_around(
      editor_context &context,
      const assets::asset_database &database,
      const assets::asset_id &prefab
    ) {
        support::project_texts texts(context, database);
        support::older_file_search older(context, database, texts);
        return older.around(prefab);
    }

    void say_converted(std::string_view done, const older_files &converted) {
        support::say_older_files(done, converted);
    }

}   // namespace conjure::editor::filing
