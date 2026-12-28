#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"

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
#include "conjure/core/json/writer.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/ecs/command_buffer.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene_error.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <span>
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
            if (!value.has_value()) {
                if (link != nullptr) {
                    commands.remove<scene::prefab_link>(member);
                }
            } else if (link != nullptr) {
                link->assetGuid = *value;
            } else {
                commands.add<scene::prefab_link>(member, scene::prefab_link{*value});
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

        using prefab_finish = std::function<
          core::result<command_outcome>(editor_context &context, const scene::prefab_asset &asset)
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
          editor_context &context,
          prefab_completion &completion,
          const scene::prefab_asset &asset
        ) {
            const scene_note before = context.dispatcher().note_scene();
            CONJURE_TRY_ASSIGN(command_outcome outcome, completion.finish(context, asset));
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
                bool mDone = false;

            public:
                prefab_load_task(
                  prefab_completion completion,
                  async_reply reply,
                  assets::asset_handle handle,
                  dispatch_state dispatched
                ) :
                    mCompletion(std::move(completion)),
                    mReply(reply),
                    mHandle(std::move(handle)),
                    mDispatched(dispatched) {}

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
                    core::result<command_outcome> finished = complete(context, state);
                    if (!finished.has_value()) {
                        const core::error failure = finished.get_error();
                        abandon(context);
                        mReply.fail(classify_error(failure), failure.message());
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
                core::result<command_outcome> complete(editor_context &context, assets::asset_state state) {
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
                    return finish_noted(context, mCompletion, *asset);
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
            core::result<command_outcome> finished = finish_noted(invocation.context, completion, *asset.value());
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
            if (context.dispatcher().requires_synchronous_completion()) {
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
              capture_state(context)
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
                scene::prefab_link next{guid};
                if (applied != nullptr) {
                    const auto bytes = applied->component_bytes(static_cast<u32>(index), scene.ids().prefabLink);
                    if (bytes.size() != sizeof(next)) {
                        return stale("prefab.apply", "the prefab entry has no link");
                    }
                    std::memcpy(&next, bytes.data(), sizeof(next));
                }
                const auto *link = scene.world().get<scene::prefab_link>(member);
                if (link == nullptr || *link != next) {
                    const auto before = link != nullptr ? std::optional(link->assetGuid) : std::nullopt;
                    edit->links.push_back({guid, before, next.assetGuid});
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
        };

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
            // link entities the prefab does not have.
            const core::result<scene::prefab_document> now = scene::prefab::build_document(
              scene,
              target.root,
              target.name
            );
            if (!now.has_value()) {
                return wrap(now.get_error());
            }
            CONJURE_TRY_ASSIGN(const std::string nowText, prefab_text(now.value()));
            if (nowText != target.text || root_prefab(scene, target.root) != target.previous) {
                return stale("prefab.create", "the entity's subtree changed");
            }
            const auto metaPath = assets::meta_path_of(target.path);
            const auto meta = context.filesystem().read_file(metaPath);
            if (!meta.has_value()) {
                return read_failure(metaPath, meta.get_error());
            }
            CONJURE_TRY_ASSIGN(auto markers, prefab_changes(context, target.root, target.id, nullptr));
            const std::string guid = markers->root.to_string();
            const std::string uuid = target.id.to_string();
            markers->restore(context, false);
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
        /// The guid of the member of an instance whose root carries 'root': a name-based identifier (version 8,
        /// RFC 9562 variant) hashed from the root guid, the guid the member's prefab_link names and 'ordinal', the
        /// member's place among the members linking the same guid (a prefab that nests the same prefab twice holds
        /// two members per nested entry), depth first in sibling order. The same pinned root guid therefore gives
        /// the same member guids on every run.
        /// </summary>
        [[nodiscard]] core::uuid instance_member_guid(const core::uuid &root, const core::uuid &link, u32 ordinal) {
            constexpr std::string_view MEMBER_GUID_DOMAIN = "conjure.prefab.instance_member";
            const std::array<u64, 5> words = {root.high(), root.low(), link.high(), link.low(), u64{ordinal}};
            std::array<std::byte, 40> bytes = {};
            for (usize word = 0; word < words.size(); ++word) {
                for (usize shift = 0; shift < 8; ++shift) {
                    bytes[word * 8 + shift] = static_cast<std::byte>((words[word] >> (shift * 8)) & 0xFFu);
                }
            }
            const u64 seed = core::hash::fnv1a64(MEMBER_GUID_DOMAIN);
            const u64 high = core::hash::fnv1a64(bytes, seed);
            const u64 low = core::hash::fnv1a64(bytes, core::hash::combine(seed, high));
            constexpr u64 VERSION_MASK = 0xF000ull;
            constexpr u64 VERSION_8 = 0x8000ull;
            constexpr u64 VARIANT_MASK = 0xC000000000000000ull;
            constexpr u64 VARIANT_RFC = 0x8000000000000000ull;
            return core::uuid((high & ~VERSION_MASK) | VERSION_8, (low & ~VARIANT_MASK) | VARIANT_RFC);
        }

        /// <summary>
        /// The first guid no entity of 'scene' carries in the chain instance_member_guid(root, link, ordinal), then
        /// instance_member_guid(previous, link, ordinal) and so on. The first one is taken when an entity left an
        /// earlier instance with the same root guid and kept its guid (moved out of the instance, then the instance
        /// destroyed and instantiated again with that root guid): the chain moves on instead of refusing a request
        /// that succeeds without pinned guids, and the same scene still gives the same guid on every run. Of the
        /// world's entity_count() + 1 candidates one is free unless two of them collide as hashes; then the last one
        /// is returned and set_guid refuses it with DUPLICATE_GUID.
        /// </summary>
        [[nodiscard]] core::uuid free_member_guid(
          const scene::scene &scene,
          const core::uuid &root,
          const core::uuid &link,
          u32 ordinal
        ) {
            const u64 candidates = u64{scene.world().entity_count()} + 1;
            core::uuid candidate = instance_member_guid(root, link, ordinal);
            for (u64 attempt = 1; attempt < candidates && !scene.find_guid(candidate).is_null(); ++attempt) {
                candidate = instance_member_guid(candidate, link, ordinal);
            }
            return candidate;
        }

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
                const scene::prefab_link *link = scene.world().get<scene::prefab_link>(member);
                if (link == nullptr || link->assetGuid.is_null()) {
                    continue;
                }
                u32 &ordinal = ordinals[link->assetGuid];
                CONJURE_TRY(scene.set_guid(member, free_member_guid(scene, rootGuid, link->assetGuid, ordinal)));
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
            std::vector<ecs::entity> roots(target.count, ecs::NULL_ENTITY);
            const core::result<void> instantiated = scene::prefab::instantiate_many(
              scene,
              asset,
              target.count,
              target.options,
              roots
            );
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
                if (index < target.wantedGuids.size()) {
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
                if (inner == id) {
                    if (entry == 0) {
                        continue;   // the instance a missing prefab is made from again
                    }
                    return invalid_args(std::format(
                      "'{0}' cannot contain itself. Take the '{0}' inside it out first.", prefab_name(database, id)
                    ));
                }
                if (inner.is_null() || !seen.insert(inner).second) {
                    continue;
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
                instance = scene.world().get<scene::prefab_instance>(root);
            }
            if (instance == nullptr || instance->prefab.id() != id) {
                return stale("prefab.apply", "the entity stopped being part of an instance of the prefab");
            }
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            // Until nested prefabs can keep both identities (#395), an enclosing prefab can own
            // this link. Applying through it would replace the entry ids of the inner prefab.
            const auto *link = scene.world().get<scene::prefab_link>(root);
            if (link == nullptr || link->assetGuid != asset.rootGuid) {
                const auto name = prefab_name(*database, id);
                const auto outer = scene::prefab::instance_root_of(scene, scene.tree().parent_of(root));
                if (!outer.is_null()) {
                    const auto *parent = scene.world().get<scene::prefab_instance>(outer);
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
            CONJURE_TRY_ASSIGN(const std::string text, prefab_text(document.value()));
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
            const std::string_view before(
              reinterpret_cast<const char *>(previous.value().data()), previous.value().size()
            );
            guard_asset_write(context, *outcome.inverse, id, *assetPath, text, before, std::move(markers));
            // Recapturing on redo would allocate different guids and invalidate this very step's file stamp.
            outcome.replay = command_request{"asset.restore", core::json::object({
              {"path", *assetPath}, {"contentBase64", base64_encode(bytes)},
            })};
            return outcome;
        }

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
                instance = scene.world().get<scene::prefab_instance>(root);
            }
            if (instance == nullptr || instance->prefab.id() != id) {
                return stale("prefab.revert", "the entity stopped being part of an instance of the prefab");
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
                    if (link != nullptr && !link->assetGuid.is_null()) {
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
        // Commands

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
            CONJURE_TRY_ASSIGN(const std::string text, prefab_text(document.value()));
            const std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(text.data()), text.size());

            // Save both files before marking the subtree. History keeps the original bytes and chosen uuid.
            CONJURE_TRY_ASSIGN(const std::string filePath, file_path_for(*database, path));
            const core::result<void> written = database->vfs().write_file(filePath, bytes);
            if (!written.has_value()) {
                return io_error(std::format("cannot write '{}': {}", filePath, written.get_error().message()));
            }
            note_asset_write(context, path, bytes);
            assets::asset_meta meta = {};
            meta.id = wanted.has_value() ? *wanted : assets::asset_id::generate();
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
            const prefab_cleanup cleanup = [path, filePath](editor_context &owner) {
                assets::asset_database *current = owner.asset_database();
                if (current == nullptr) {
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
            const auto failed = [&cleanup, &context](const core::error &error) -> core::result<command_outcome> {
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
            const core::result<void> imported = import_now(context, *database, id);
            if (!imported.has_value()) {
                return failed(imported.get_error());
            }

            prefab_completion completion = {};
            completion.command = "prefab.create";
            completion.id = id;
            completion.cleanup = cleanup;
            prefab_create_target target = {};
            target.root = root;
            target.previous = previous;
            target.name = name;
            target.text = text;
            target.path = path;
            target.id = id;
            completion.finish = [target](editor_context &owner, const scene::prefab_asset &asset) {
                return finish_create(target, owner, asset);
            };
            return run_completion(invocation, std::move(completion));
        }

        core::result<command_outcome> prefab_instantiate(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(assets::asset_database *database, commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const std::string_view reference, require_string(invocation.args, "prefab"));
            CONJURE_TRY_ASSIGN(const assets::asset_id id, resolve_prefab(*database, reference));
            CONJURE_TRY_ASSIGN(const u32 count, u32_or(invocation.args, "count", 1));
            if (count == 0 || count > 100000) {
                return invalid_args("args.count: expected 1..100000");
            }
            scene::instantiate_options options = {};
            const bool hasParent = invocation.args.contains("parent") && !invocation.args["parent"].is_null();
            if (hasParent) {
                CONJURE_TRY_ASSIGN(options.parent, resolve_entity(invocation, invocation.args["parent"]));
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
                for (const core::json::value entry : wanted) {
                    const std::optional<core::uuid> parsed = core::uuid::parse(entry.as_string(""));
                    if (!parsed.has_value() || parsed->is_null()) {
                        return invalid_args("args.guids: expected uuid strings");
                    }
                    if (!scene.find_guid(*parsed).is_null()) {
                        return invalid_args(std::format("args.guids: {} is already in use", parsed->to_string()));
                    }
                    if (std::find(wantedGuids.begin(), wantedGuids.end(), *parsed) != wantedGuids.end()) {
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
            target.hasParent = hasParent;
            target.wantedGuids = std::move(wantedGuids);
            completion.finish = [target](editor_context &owner, const scene::prefab_asset &asset) {
                return finish_instantiate(target, owner, asset);
            };
            return run_completion(invocation, std::move(completion));
        }

        core::result<command_outcome> prefab_apply(command_invocation &invocation) {
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            CONJURE_TRY_ASSIGN(const assets::asset_database *database, commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            if (root.is_null()) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const scene::prefab_instance *instance = scene.world().get<scene::prefab_instance>(root);
            if (instance == nullptr) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const assets::asset_id id = instance->prefab.id();
            // Refused at dispatch, before the prefab loads: applying would rewrite a prefab file in a read-only
            // mount.
            if (const std::optional<std::string> assetPath = database->asset_path_of(id); assetPath.has_value()) {
                CONJURE_TRY(require_writable(context, *assetPath));
            }

            prefab_completion completion = {};
            completion.command = "prefab.apply";
            completion.id = id;
            // The instance is applied as it is at completion (owner answer Q2): edits made while the prefab
            // loaded are part of what is written.
            completion.finish = [entity, id](editor_context &owner, const scene::prefab_asset &asset) {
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
            scene::scene &scene = context.scene();
            CONJURE_TRY(commands_prefab_require_database(context));
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            const ecs::entity root = scene::prefab::instance_root_of(scene, entity);
            const scene::prefab_instance *instance =
              root.is_null() ? nullptr : scene.world().get<scene::prefab_instance>(root);
            if (instance == nullptr) {
                return invalid_args("the entity is not part of a prefab instance");
            }
            const assets::asset_id id = instance->prefab.id();

            prefab_completion completion = {};
            completion.command = "prefab.revert";
            completion.id = id;
            completion.finish = [entity, id](editor_context &owner, const scene::prefab_asset &asset) {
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
                if (scene.world().has_raw(member, linkId)) {
                    CONJURE_TRY_ASSIGN(const core::json::document link, access::read_component(scene, member, linkId));
                    restores.push_back(command_inverse{
                      "component.add",
                      core::json::object({{"entity", guid}, {"type", "conjure.scene.prefab_link"}, {"value", link}}),
                    });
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
            "prefab.apply",
            "Apply Prefab Changes",
            "Writes an instance's current state back into its prefab asset. While playing the file change is kept: "
            "play.stop records it for undo with the session's other file changes. Asynchronous: it answers once the "
            "prefab is loaded (at once when it is resident or inside editor.batch) and applies the instance as it is "
            "then, with STALE_STATE when the scene or the play state changed or the entity left the instance. An "
            "instance of a prefab in the engine's or a module's read-only content is READ_ONLY_MOUNT.",
            std::format(R"({{"type":"object","properties":{{"entity":{}}},"required":["entity"]}})", entityRef),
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
            "instance.",
            std::format(R"({{"type":"object","properties":{{"entity":{}}},"required":["entity"]}})", entityRef),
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
    }
}
