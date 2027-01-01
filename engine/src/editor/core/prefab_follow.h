#pragma once

#include "conjure/assets/asset_manager.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/scene/prefab_nested.h"

#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace conjure::editor {

    class editor_context;
    class scene_assets;
    class selection_set;

    /// <summary>
    /// One per open draft. A parked document can miss several frames, and another document processing
    /// the same batch must not consume its notification. Only the two counters are checked on idle frames.
    /// </summary>
    struct draft_watch {
        u64 publication = 0;
        u64 types = 0;
        // A draft opens from disk, possibly ahead of the published version. Ignore those older trees.
        struct previous {
            std::weak_ptr<const scene::joined_tree> disk = {};
            std::weak_ptr<const scene::joined_tree> tree = {};
            u64 madeFrom = 0;
        };
        std::map<assets::asset_id, previous> initial = {};
    };

    /// <summary>
    /// What an undo step keeps of the scene's text for entities it took out of the scene (prefab_follow::carry). It
    /// holds versions of prefabs, which are the engine's to destroy: 'said' is nullptr once the engine has gone.
    /// 'bytes' is about the memory the step alone keeps alive with it, for the room History has: the text's own
    /// entries, and every version of a prefab that was not the published one any more when the step was made and
    /// that no step before it holds.
    /// </summary>
    struct carried_scene_text {
        std::shared_ptr<const scene::scene_text> said = nullptr;
        usize bytes = 0;
    };

    /// <summary>
    /// Lets the copies in the open scene follow their prefabs. A prefab that loads or reloads is noted, and once per
    /// frame, when every prefab of the scene has arrived, all copies follow in one go (scene::follow_scene): the
    /// scene is one file, so no copy follows before another. An entity whose part is still there stays the same
    /// entity. Following is no undo step and does not mark the scene as changed, since its text says what it said.
    /// While the game plays nothing follows; play_controller::stop() asks once the edited scene is back. Only a
    /// scene whose text names its copies' parts follows (#395).
    /// </summary>
    class prefab_follow {
        private:
            assets::asset_manager *mAssets = nullptr;
            assets::asset_subscription mSubscription = {};
            // A prefab loaded or reloaded since the last look. The manager's callback holds it weakly: the
            // manager may outlive this, and this may outlive the manager.
            struct arrivals {
                bool level = false;
                u64 publication = 0;
                u64 types = 0;
            };
            std::shared_ptr<arrivals> mArrived = std::make_shared<arrivals>();
            bool mTypesChanged = false;                    // see note_types_changed()
            // What is noted while the game plays: the prefabs that were read again (by the manager's callback),
            // and the ones whose file a step of the editor wrote (note_written).
            struct played_prefabs {
                bool running = false;
                std::vector<assets::asset_id> readAgain = {};
                std::vector<assets::asset_id> written = {};
            };
            std::shared_ptr<played_prefabs> mPlayed = std::make_shared<played_prefabs>();
            // The version of a prefab that the first look in this Play found published (see shown_in_play()).
            std::vector<std::pair<assets::asset_id, std::shared_ptr<const scene::joined_tree>>> mPlayVersions = {};
            u64 mFollowed = 0;                             // see followed_count()
            std::vector<std::weak_ptr<carried_scene_text>> mCarried = {};   // see carry()

            void took(editor_context &context, scene::brought_scene &brought);

        public:
            prefab_follow() = default;
            prefab_follow(const prefab_follow &) = delete;
            prefab_follow &operator=(const prefab_follow &) = delete;
            // Lets go of nothing: an editor context can outlive its engine, whose asset manager is gone by then.
            // Whoever ends the engine first calls attach(nullptr) (editor_context::release_engine_work).
            ~prefab_follow() = default;

            /// <summary>
            /// Listens to 'assets' from now on, and no longer to the manager it listened to. nullptr: to none.
            /// </summary>
            void attach(assets::asset_manager *assets);

            /// <summary>
            /// Another scene is open: it was joined with the prefabs as they are, so nothing waits.
            /// </summary>
            void forget() noexcept {
                mArrived->level = false;
                mTypesChanged = false;
            }

            /// <summary>
            /// The component types are not what they were (a script build): whether a struct can be switched may
            /// have changed, which counts like a change of every prefab that holds it. The copies follow at the
            /// next look, whatever the prefabs say.
            /// </summary>
            void note_types_changed() noexcept {
                mTypesChanged = true;
                ++mArrived->types;
            }

            /// <summary>
            /// Looks whether the open scene has to follow, and lets it. Nothing happens while the game plays, while
            /// a prefab of the scene is still on its way (the rest of a batch of reloads), or when every copy
            /// shows the version that is published. A prefab that publishes nothing, or one that lost values
            /// when a module went and is not read again yet, leaves its copies as they are. A failure is one
            /// ERROR, and the copies stay as they are.
            /// </summary>
            void tick(editor_context &context);

            /// <summary>
            /// Start observing a draft immediately after opening it and before requesting its assets.
            /// </summary>
            [[nodiscard]] draft_watch watch_draft(const scene::prefab_draft &draft) const;

            /// <summary>
            /// Poll once per safe editing frame, also for parked parents. True when a complete batch changed
            /// the private world. Keeps its surviving selections and the source's saved bytes. The caller owns
            /// the document revision and dirty mark. No dependency on a level being open.
            /// </summary>
            [[nodiscard]] core::result<bool> tick_draft(
              draft_watch &watch,
              scene::prefab_draft &draft,
              scene::scene &target,
              scene_assets &held,
              selection_set &selection
            );

            /// <summary>
            /// tick() without its waiting: the open scene follows now when a copy shows another version than the
            /// one that is published, whether or not a prefab arrived. Whoever is about to put a copy into the
            /// scene asks this first, so that it and the copies that are there show one version. An error when the
            /// scene could not follow, and nothing has changed then.
            /// </summary>
            [[nodiscard]] core::result<void> follow(editor_context &context);

            /// <summary>
            /// follow() for a moment that can't wait for the next frame: right before the game starts, and right
            /// after it stopped. A prefab of the open scene that is being read is waited for
            /// (filing::wait_for_prefabs, which gives up after 30 seconds), and then the copies follow. One that
            /// is not in memory stays out of it: its copies show what they show. Nothing follows in a running
            /// game, so a copy that started it on an older version would keep it until Stop, and an Apply made
            /// meanwhile would be refused for it. A failure is one ERROR, and the copies stay as they are.
            /// </summary>
            void catch_up(editor_context &context);

            /// <summary>
            /// The game starts (true) or has stopped (false). What was noted about the prefabs of a running game
            /// is forgotten either way.
            /// </summary>
            void note_play(bool running);

            /// <summary>
            /// A step of the editor wrote the file of 'prefab' while the game runs. Its copies in the game are the
            /// ones of before from here on, whatever is published at the moment (shown_in_play). Nothing is noted
            /// while editing.
            /// </summary>
            void note_written(const assets::asset_id &prefab);

            /// <summary>
            /// Whether a copy of 'prefab' in the running game shows the version that is published now, for a
            /// prefab the scene of before Play holds no copy of: its text names no version then, and nobody notes
            /// which version a copy the game placed was made from. The first look in a Play takes the published
            /// version for the one such copies show. False from then on once another version is published or a
            /// step wrote the prefab's file, and false from the start when the prefab was read again before that
            /// first look: a copy may be older than the file then, and nobody can tell.
            /// </summary>
            [[nodiscard]] bool shown_in_play(const assets::asset_id &prefab);

            /// <summary>
            /// Leads the open scene's copies to the versions 'said' holds of their prefabs
            /// (scene::show_versions_of), and looks again at the next tick. Entities that show those versions are
            /// about to be put back into the scene.
            /// </summary>
            [[nodiscard]] core::result<void> show(editor_context &context, const scene::scene_text &said);

            /// <summary>
            /// Wraps what the scene's text said about entities for the record of an undo step. Whoever ends the
            /// engine first (attach(nullptr)) empties every one that is still held.
            /// </summary>
            [[nodiscard]] std::shared_ptr<carried_scene_text> carry(scene::scene_text said);

            /// <summary>
            /// The version of 'prefab' a copy made now shows: what the asset manager publishes, and nullptr for a
            /// prefab that publishes nothing or lost values when a module went.
            /// </summary>
            [[nodiscard]] std::shared_ptr<const scene::joined_tree> published(const assets::asset_id &prefab) const;

            /// <summary>
            /// How often the open scenes and isolated documents of this editor have followed.
            /// </summary>
            [[nodiscard]] u64 followed_count() const noexcept {
                return mFollowed;
            }
    };

}
