#include "editor/core/prefab_follow.h"

#include "editor/core/prefab_view.h"

#include "editor/core/commands/command_support.h"
#include "editor/core/commands/prefab_files.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/scene_assets.h"
#include "conjure/editor/selection_set.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <memory>
#include <set>
#include <utility>

namespace conjure::editor {

    namespace {

        [[nodiscard]] bool is_on_its_way(assets::asset_state state) noexcept {
            return state == assets::asset_state::QUEUED || state == assets::asset_state::LOADING ||
                   state == assets::asset_state::FINALISING || state == assets::asset_state::RELOADING;
        }

        [[nodiscard]] usize bytes_of(const scene::prefab_path &path) noexcept {
            return path.ids.capacity() * sizeof(core::uuid);
        }

        [[nodiscard]] usize bytes_of(const scene::part_place &place) noexcept {
            return bytes_of(place.parent) + bytes_of(place.after);
        }

        /// <summary>
        /// About the memory a scene's text takes, without the versions of the prefabs it names.
        /// </summary>
        [[nodiscard]] usize text_bytes(const scene::scene_text &said) {
            const scene::prefab_file &file = said.file;
            usize bytes = sizeof(scene::scene_text) + file.name.capacity() + support::json_bytes(file.settings.root());
            for (const scene::file_entity &entity : file.entities) {
                bytes += sizeof(scene::file_entity) + bytes_of(entity.place);
                bytes += support::json_bytes(entity.components.root());
            }
            for (const scene::file_instance &instance : file.instances) {
                bytes += sizeof(scene::file_instance) + instance.name.capacity() + bytes_of(instance.place);
                bytes += support::json_bytes(instance.transform.root());
            }
            for (const scene::file_change &change : file.changes) {
                bytes += sizeof(scene::file_change) + bytes_of(change.part);
                bytes += change.place.has_value() ? bytes_of(*change.place) : 0;
                bytes += support::json_bytes(change.components.root());
            }
            for (const scene::file_reference &reference : file.references) {
                bytes += sizeof(scene::file_reference) + bytes_of(reference.part);
            }
            for (const scene::old_name &name : file.oldIds) {
                bytes += sizeof(scene::old_name) + bytes_of(name.was) + bytes_of(name.now);
            }
            for (const scene::listed_guid &listed : file.guids) {
                bytes += sizeof(scene::listed_guid) + bytes_of(listed.part);
            }
            for (const scene::prefab_path &path : said.unapplied) {
                bytes += sizeof(scene::prefab_path) + bytes_of(path);
            }
            for (const scene::kept_switch &kept : said.switches) {
                bytes += sizeof(scene::kept_switch) + bytes_of(kept.part) + kept.key.capacity();
            }
            for (const scene::prefab_path &path : said.wentWithRemoved) {
                bytes += sizeof(scene::prefab_path) + bytes_of(path);
            }
            for (const scene::old_name &name : said.pendingNames) {
                bytes += sizeof(scene::old_name) + bytes_of(name.was) + bytes_of(name.now);
            }
            for (const scene::kept_wait &waits : said.waiting) {
                bytes += sizeof(scene::kept_wait) + bytes_of(waits.place);
            }
            for (const std::string &name : said.released) {
                bytes += sizeof(std::string) + name.capacity();
            }
            return bytes + said.joinedWith.capacity() * sizeof(scene::joined_version);
        }

        /// <summary>
        /// About the memory one version of a prefab takes: its entities with their components, and its table.
        /// </summary>
        [[nodiscard]] usize tree_bytes(const scene::joined_tree &tree) noexcept {
            usize bytes = sizeof(scene::joined_tree);
            if (tree.archive != nullptr) {
                for (const ecs::archive_entry &entry : tree.archive->entries()) {
                    bytes += sizeof(ecs::archive_entry);
                    for (const ecs::archive_component &component : entry.components) {
                        bytes += sizeof(ecs::archive_component) + component.bytes.outside_size();
                    }
                }
            }
            for (const scene::joined_entry &entry : tree.table) {
                bytes += sizeof(scene::joined_entry) + bytes_of(entry.path) + bytes_of(entry.originPath);
            }
            for (const scene::old_name &name : tree.oldIds) {
                bytes += sizeof(scene::old_name) + bytes_of(name.was) + bytes_of(name.now);
            }
            for (const scene::waiting_part &waits : tree.waiting) {
                bytes += sizeof(scene::waiting_part) + bytes_of(waits.place);
            }
            return bytes;
        }

        /// <summary>
        /// A prefab as scene::published_prefabs finds it, but none that lost values when a module went: until it
        /// is read again it is not what its file says, and a copy that followed it would lose those values too.
        /// </summary>
        [[nodiscard]] std::shared_ptr<const scene::joined_tree> find_complete(
          void *user,
          const assets::asset_id &prefab
        ) {
            assets::asset_manager *manager = static_cast<assets::asset_manager *>(user);
            if (manager == nullptr || prefab.is_null()) {
                return nullptr;
            }
            const assets::asset_handle handle = manager->make_handle(prefab);
            if (!handle.is_bound() || handle.type() != assets::asset_type_traits<scene::prefab_asset>::id()) {
                return nullptr;
            }
            const scene::prefab_asset *asset = handle.get<scene::prefab_asset>();
            return asset != nullptr && !asset->componentValuesStripped ? asset->tree : nullptr;
        }

        [[nodiscard]] bool waiting_for_batch(const assets::asset_manager &assets, const scene::scene_text &kept) {
            return std::ranges::any_of(kept.joinedWith, [&](const scene::joined_version &version) {
                return is_on_its_way(assets.state_of(version.prefab));
            });
        }

        enum class update : u8 { NONE, REBIND, FOLLOW };

        // All copies in one document advance together. A reload of identical text replaces the handles
        // without walking the entities. A failed reload still shows the last good version.
        [[nodiscard]] update change_in(
          const scene::scene_text &kept,
          const scene::prefab_lookup &lookup,
          bool typesChanged
        ) {
            if (typesChanged) {
                return update::FOLLOW;
            }
            update result = update::NONE;
            for (const scene::joined_version &version : kept.joinedWith) {
                const auto now = lookup.find(lookup.user, version.prefab);
                if (now == nullptr || now == version.tree) {
                    continue;
                }
                if (version.bare || !version.tree || now->madeFrom == 0 || now->madeFrom != version.tree->madeFrom) {
                    return update::FOLLOW;
                }
                result = update::REBIND;
            }
            return result;
        }

        void rebind(scene::scene_text &kept, const scene::prefab_lookup &lookup) {
            for (scene::joined_version &version : kept.joinedWith) {
                if (auto now = lookup.find(lookup.user, version.prefab)) {
                    version.tree = std::move(now);
                }
            }
        }

        struct draft_versions {
            const prefab_follow &owner;
            const draft_watch &watch;

            [[nodiscard]] static std::shared_ptr<const scene::joined_tree> find(
              void *user,
              const assets::asset_id &id
            ) {
                const auto &self = *static_cast<const draft_versions *>(user);
                auto now = self.owner.published(id);
                const auto found = self.watch.initial.find(id);
                if (now && found != self.watch.initial.end()) {
                    const auto &before = found->second;
                    if (before.tree.lock() == now || (now->madeFrom != 0 && before.madeFrom == now->madeFrom)) {
                        return before.disk.lock();    // also when a different copy changes
                    }
                }
                return now;
            }
        };

    }

    void prefab_follow::attach(assets::asset_manager *assets) {
        if (mAssets != nullptr && mSubscription.is_valid()) {
            mAssets->unsubscribe(mSubscription);
        }
        mSubscription = {};
        mAssets = assets;
        forget();
        note_play(false);
        if (mAssets == nullptr) {
            // The versions the undo history keeps are the engine's to destroy, like the ones the scene shows.
            for (const std::weak_ptr<carried_scene_text> &kept : mCarried) {
                if (const std::shared_ptr<carried_scene_text> carried = kept.lock()) {
                    carried->said = nullptr;
                }
            }
            mCarried.clear();
            return;
        }
        // LOADED too: a file that was missing or did not read sends that, and not RELOADED, when it is repaired.
        const std::weak_ptr<arrivals> arrived = mArrived;
        const std::weak_ptr<played_prefabs> played = mPlayed;
        mSubscription = mAssets->subscribe([arrived, played](const assets::asset_event &event) {
            const auto cell = arrived.lock();
            const bool here = event.kind == assets::asset_event_kind::LOADED ||
              event.kind == assets::asset_event_kind::RELOADED;
            if (cell != nullptr && here) {
                cell->level = true;
                if (event.type == assets::asset_type_traits<scene::prefab_asset>::id()) {
                    ++cell->publication;
                }
            }
            const std::shared_ptr<played_prefabs> game = played.lock();
            if (game != nullptr && game->running && event.kind == assets::asset_event_kind::RELOADED &&
                event.type == assets::asset_type_traits<scene::prefab_asset>::id() &&
                std::ranges::find(game->readAgain, event.id) == game->readAgain.end()) {
                game->readAgain.push_back(event.id);
            }
        });
    }

    void prefab_follow::note_play(bool running) {
        mPlayed->running = running;
        mPlayed->readAgain.clear();
        mPlayed->written.clear();
        mPlayVersions.clear();
    }

    void prefab_follow::note_written(const assets::asset_id &prefab) {
        if (mPlayed->running && std::ranges::find(mPlayed->written, prefab) == mPlayed->written.end()) {
            mPlayed->written.push_back(prefab);
        }
    }

    bool prefab_follow::shown_in_play(const assets::asset_id &prefab) {
        const std::shared_ptr<const scene::joined_tree> now = published(prefab);
        if (std::ranges::find(mPlayed->written, prefab) != mPlayed->written.end()) {
            // Its file was written in this Play, and the copies in the game are the ones of before. What is
            // published may still be the version of before as well: the new one arrives with a later frame.
            return false;
        }
        if (now == nullptr) {
            return true;    // it publishes nothing to compare with
        }
        const auto noted = std::ranges::find_if(mPlayVersions, [&prefab](const auto &version) {
            return version.first == prefab;
        });
        if (noted == mPlayVersions.end()) {
            if (std::ranges::find(mPlayed->readAgain, prefab) != mPlayed->readAgain.end()) {
                return false;
            }
            mPlayVersions.emplace_back(prefab, now);
            return true;
        }
        // A prefab that was only loaded again says what the copies show already.
        return now == noted->second || (now->madeFrom != 0 && now->madeFrom == noted->second->madeFrom);
    }

    void prefab_follow::tick(editor_context &context) {
        if (!mArrived->level && !mTypesChanged) {
            return;
        }
        const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
        if (mAssets == nullptr || !context.has_scene() || kept == nullptr ||
            kept->file.version != scene::NESTED_FORMAT_VERSION) {
            forget();
            return;
        }
        if (!context.play().is_editing()) {
            return;     // the scene that plays is the game's; stop() asks again for the edited one
        }
        // Keep the publication pending. A held handle still uses the original pose and may yet cancel.
        if (context.is_dragging()) {
            return;
        }
        if (waiting_for_batch(*mAssets, *kept)) {
            return;
        }
        const core::result<void> followed = follow(context);
        if (!followed.has_value()) {
            CONJURE_LOG_ERROR(LOG_EDITOR, "{}", followed.get_error().message());
        }
    }

    draft_watch prefab_follow::watch_draft(const scene::prefab_draft &draft) const {
        draft_watch watch = {};
        watch.publication = mArrived->publication;
        watch.types = mArrived->types;
        for (const auto &version : draft.kept.joinedWith) {
            if (const auto before = published(version.prefab)) {
                watch.initial[version.prefab] = {version.tree, before, before->madeFrom};
            }
        }
        return watch;
    }

    core::result<bool> prefab_follow::tick_draft(
      draft_watch &watch,
      scene::prefab_draft &draft,
      scene::scene &target,
      scene_assets &held,
      selection_set &selection
    ) {
        const bool typesChanged = watch.types != mArrived->types;
        if (mAssets == nullptr || (!typesChanged && watch.publication == mArrived->publication) ||
          waiting_for_batch(*mAssets, draft.kept)) {
            return false;
        }
        watch.publication = mArrived->publication;
        watch.types = mArrived->types;
        draft_versions versions = {*this, watch};
        const scene::prefab_lookup lookup = {.find = &draft_versions::find, .user = &versions};
        const update action = change_in(draft.kept, lookup, typesChanged);
        if (action != update::FOLLOW) {
            if (action == update::REBIND) {
                rebind(draft.kept, lookup);
            }
            return false;
        }
        CONJURE_TRY_ASSIGN(scene::brought_scene brought, scene::follow_scene(target, draft.kept, lookup, mAssets));
        selection.remove(brought.destroyed);
        selection.rebuild(target);
        held.hold(brought.bound);
        // Once a dependency has advanced, Undo can genuinely take it back to the version seen on open.
        for (const auto &version : brought.kept.joinedWith) {
            const auto found = watch.initial.find(version.prefab);
            if (found != watch.initial.end() && found->second.disk.lock() != version.tree) {
                watch.initial.erase(found);
            }
        }
        // A private scene's title and settings belong to the editor, not to the prefab on disk.
        brought.kept.file.name = std::move(draft.kept.file.name);
        brought.kept.file.settings = core::json::document::object();
        draft.kept = std::move(brought.kept);
        ++mFollowed;
        return true;
    }

    void prefab_follow::catch_up(editor_context &context) {
        const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
        if (mAssets == nullptr || !context.has_scene() || kept == nullptr ||
            kept->file.version != scene::NESTED_FORMAT_VERSION || !context.play().is_editing()) {
            return;
        }
        // One that does not read, or is not there in time, stays as it was, and its copies show what they show.
        filing::wait_for_prefabs(context);
        const core::result<void> followed = follow(context);
        if (!followed.has_value()) {
            CONJURE_LOG_ERROR(LOG_EDITOR, "{}", followed.get_error().message());
        }
    }

    std::shared_ptr<carried_scene_text> prefab_follow::carry(scene::scene_text said) {
        std::erase_if(mCarried, [](const std::weak_ptr<carried_scene_text> &kept) {
            return kept.expired();
        });
        std::shared_ptr<carried_scene_text> carried = std::make_shared<carried_scene_text>();
        carried->bytes = text_bytes(said);
        std::set<const scene::joined_tree *> charged = {};
        bool indexed = false;
        for (const scene::joined_version &version : said.joinedWith) {
            // The version the prefab is published with lives without this step. An older one lives for the steps
            // that hold it, and counts for the first of them.
            if (version.tree == nullptr || version.tree == published(version.prefab)) {
                continue;
            }
            if (!indexed) {
                for (const auto &kept : mCarried) {
                    const auto other = kept.lock();
                    if (other != nullptr && other->said != nullptr) {
                        for (const scene::joined_version &theirs : other->said->joinedWith) {
                            charged.insert(theirs.tree.get());
                        }
                    }
                }
                indexed = true;
            }
            if (!charged.contains(version.tree.get())) {
                carried->bytes += tree_bytes(*version.tree);
            }
        }
        carried->said = std::make_shared<const scene::scene_text>(std::move(said));
        mCarried.push_back(carried);
        return carried;
    }

    std::shared_ptr<const scene::joined_tree> prefab_follow::published(const assets::asset_id &prefab) const {
        return mAssets != nullptr ? find_complete(mAssets, prefab) : nullptr;
    }

    core::result<void> prefab_follow::follow(editor_context &context) {
        const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
        if (mAssets == nullptr || !context.has_scene() || kept == nullptr ||
            kept->file.version != scene::NESTED_FORMAT_VERSION) {
            forget();
            return core::result<void>::success();
        }
        if (!context.play().is_editing()) {
            return core::result<void>::success();
        }
        const scene::prefab_lookup published = {.find = &find_complete, .user = mAssets};
        const update action = change_in(*kept, published, mTypesChanged);
        if (!context.editing_prefab()) {
            forget();
        }
        if (action != update::FOLLOW) {
            if (action == update::REBIND) {
                scene::scene_text shows = *kept;
                rebind(shows, published);
                context.keep_scene_text(std::make_shared<const scene::scene_text>(std::move(shows)));
            }
            return core::result<void>::success();
        }
        core::result<scene::brought_scene> followed =
          scene::follow_scene(context.scene(), *kept, published, mAssets);
        if (!followed.has_value()) {
            return core::make_error(
              protocol_error_code::INTERNAL,
              "The copies in '{}' can't follow their prefabs. {}",
              context.scene().name(),
              followed.get_error().message()
            );
        }
        ++mFollowed;
        took(context, followed.value());
        return core::result<void>::success();
    }

    core::result<void> prefab_follow::show(editor_context &context, const scene::scene_text &said) {
        const std::shared_ptr<const scene::scene_text> kept = context.kept_scene_text();
        if (mAssets == nullptr || !context.has_scene() || kept == nullptr ||
            kept->file.version != scene::NESTED_FORMAT_VERSION) {
            return core::result<void>::success();
        }
        const scene::prefab_lookup published = {.find = &find_complete, .user = mAssets};
        core::result<scene::brought_scene> led =
          scene::show_versions_of(context.scene(), *kept, said, published, mAssets);
        if (!led.has_value()) {
            return core::make_error(
              protocol_error_code::INTERNAL,
              "The copies in '{}' can't be led to the prefabs of entities that come back. {}",
              context.scene().name(),
              led.get_error().message()
            );
        }
        took(context, led.value());
        // The returning copies can show an older version. Wake only their own document.
        if (auto *draft = context.editing_prefab()) {
            draft->watch.publication = mArrived->publication ^ 1;
        } else {
            mArrived->level = true;
        }
        return core::result<void>::success();
    }

    void prefab_follow::took(editor_context &context, scene::brought_scene &brought) {
        context.selection().remove(brought.destroyed);
        context.assets_of_scene().hold(brought.bound);
        context.keep_scene_text(std::make_shared<const scene::scene_text>(std::move(brought.kept)));
        // The scene says what it said, but its entities are not the ones of before: whoever shows it looks again.
        const u64 revision = context.bump_revision();
        context.events().emit(
          editor_event::SCENE_CHANGED,
          core::json::object({
            {"revision", revision},
            {"label", "Follow Prefabs"},
            {"cmd", ""},
          })
        );
    }

}
