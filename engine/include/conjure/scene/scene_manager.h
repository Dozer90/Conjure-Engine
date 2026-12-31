#pragma once

#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scene/transform_system.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/event.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Scene residency (docs/design/13_scene.md 3.11, 4.7, S11): the one scene over the world, the loaded
// scene records with their asset_load_batch, synchronous and deferred loads (replace or additive),
// unloads that cascade through the scene and release the assets, the layer names and the transform
// system the engine registers. capture_records / restore_records put the records back beside a
// scene_snapshot when an editor play session ends (3.14). Main thread only.

namespace conjure::scene {

    struct scene_text;

    /// <summary>
    /// Whether a load replaces the current content or adds to it. Every load (load, load_file, request_load and
    /// C# Scene.Load) replaces unless ADDITIVE is asked for.
    /// </summary>
    enum class load_mode : u8 {
        REPLACE,
        ADDITIVE
    };

    /// <summary>
    /// What a load from a file does with a scene from before prefabs stayed connected (version 1). A game takes it
    /// AS_WRITTEN: its copies keep the look they were saved with, and nobody names their parts. An editor asks for
    /// TIED: the scene is matched with the prefabs of its copies, which are loaded first, so that its parts have
    /// the names a scene of today gives them and it is saved as one. A scene of today is read the same either way.
    /// </summary>
    enum class older_scenes : u8 {
        AS_WRITTEN,
        TIED
    };

    /// <summary>
    /// Handle of a deferred load request (0 is invalid).
    /// </summary>
    struct load_request_id {
        u32 value = 0;

        [[nodiscard]] constexpr bool is_valid() const noexcept {
            return value != 0;
        }

        [[nodiscard]] constexpr bool operator==(const load_request_id &) const noexcept = default;
    };

    /// <summary>
    /// One loaded scene asset.
    /// </summary>
    struct loaded_scene_info {
        scene_id id = {};
        assets::asset_id asset = {};
        std::string name = {};
        std::string path = {};                             // file path for load_file, empty for assets
        std::vector<ecs::entity> roots = {};               // the scene's current roots, in root order
    };

    /// <summary>
    /// One loaded scene as scene_manager::capture_records copied it: its record, with roots left empty (the scene
    /// holds them), and a copy of its asset batch, which keeps the scene's assets resident while the copy lives.
    /// </summary>
    struct captured_scene_record {
        loaded_scene_info info = {};
        assets::asset_load_batch batch = {};
        std::shared_ptr<const scene_text> text = nullptr;  // scene_manager::text_of
    };

    /// <summary>
    /// The load records of a scene_manager at one moment, in load order (scene_manager::capture_records). Empty
    /// stands for no loaded scene.
    /// </summary>
    struct scene_records {
        std::vector<captured_scene_record> scenes = {};
    };

    /// <summary>
    /// Names of the 32 layers, filled by the engine from project.json.
    /// </summary>
    class CONJURE_API layer_table {
        public:
            static constexpr u32 LAYER_COUNT = 32;

        private:
            std::array<core::string_id, LAYER_COUNT> mNames = {};

        public:
            layer_table();
            ~layer_table();

        public:
            /// <summary>
            /// Names a layer; indices above 31 are ignored (asserted).
            /// </summary>
            void set_name(u8 index, core::string_id value) noexcept;

            /// <summary>
            /// The name of a layer (the null id when unnamed or out of range).
            /// </summary>
            [[nodiscard]] core::string_id name(u8 index) const noexcept;

            /// <summary>
            /// The index of the layer with this name, or nullopt.
            /// </summary>
            [[nodiscard]] std::optional<u8> find(core::string_id value) const noexcept;

            [[nodiscard]] std::span<const core::string_id> names() const noexcept {
                return mNames;
            }
    };

    class CONJURE_API scene_manager {
        private:
            struct loaded_record {
                loaded_scene_info info = {};
                assets::asset_load_batch batch = {};
                std::shared_ptr<const scene_text> text = nullptr;
                bool alive = false;
            };

            struct pending_load {
                load_request_id id = {};
                assets::asset_id asset = {};
                load_mode mode = load_mode::REPLACE;
                assets::asset_handle handle = {};
            };

            struct tracked_load {
                std::optional<core::result<scene_id>> answer = {};
                std::string label = {};
            };

            // Ends with the manager: the asset manager's release listener asks it whether the manager still lives.
            std::shared_ptr<scene_manager *> mSelf = nullptr;
            ecs::world *mWorld = nullptr;
            assets::asset_manager *mAssets = nullptr;
            scene mScene;                                  // no default: bound to the world in the constructor
            transform_system mTransforms;                  // no default: bound to mScene in the constructor
            layer_table mLayers = {};
            std::vector<loaded_record> mRecords = {};      // slots reused with a fresh generation
            std::vector<u32> mLoadOrder = {};              // record slots in load order
            bool mUnloadingAll = false;
            std::vector<pending_load> mPending = {};
            std::vector<scene_id> mPendingUnloads = {};
            std::unordered_map<u32, tracked_load> mLoadResults = {};
            std::unordered_set<u64> mKept = {};
            std::unordered_set<u64> mUnmarkAfterChange = {};
            std::unordered_map<u64, assets::asset_load_batch> mSurvivorAssets = {};
            bool mClearing = false;
            ecs::observer_id mOnParented = {};
            ecs::observer_id mOnDestroyed = {};
            u32 mNextGeneration = 2;                       // 1 is SCENE_ID_AUTHORED
            u32 mNextRequest = 1;
            core::event<scene_id, std::span<const ecs::entity>> mOnBeforeUnload = {};
            core::event<scene_id> mOnLoaded = {};
            core::event<load_request_id, const core::error &> mOnLoadFailed = {};

        public:
            scene_manager(ecs::world &world, assets::asset_manager &assets);

            /// <summary>
            /// Drops the load records (and their asset handles); the scene's entities stay in the world.
            /// </summary>
            ~scene_manager();

            scene_manager(const scene_manager &) = delete;
            scene_manager &operator=(const scene_manager &) = delete;

        public:
            /// <summary>
            /// The one scene over the world.
            /// </summary>
            [[nodiscard]] scene &active() noexcept {
                return mScene;
            }

            [[nodiscard]] const scene &active() const noexcept {
                return mScene;
            }

            /// <summary>
            /// The propagation system register_systems adds to the scheduler (the engine sets its interpolation
            /// once from time.interpolatePhysics and the editor updates it when play changes state).
            /// </summary>
            [[nodiscard]] transform_system &transforms() noexcept {
                return mTransforms;
            }

            /// <summary>
            /// The layer names, filled by the engine from project.json.
            /// </summary>
            [[nodiscard]] layer_table &layers() noexcept {
                return mLayers;
            }

            [[nodiscard]] const layer_table &layers() const noexcept {
                return mLayers;
            }

            /// <summary>
            /// The asset manager the scene binds through and loads scene assets from.
            /// </summary>
            [[nodiscard]] assets::asset_manager &assets() noexcept {
                return *mAssets;
            }

            /*---------------------------------------------------------------*/
            // Loading

            /// <summary>
            /// Loads a scene asset synchronously (load_blocking, dependencies included) and applies it.
            /// Returns LOAD_FAILED when the asset is not a scene, failed to load or still lacks component
            /// values after a code module changed. The open scene stays intact. Retry after a successful reread.
            /// Returns SCENE_NOT_LOADED when an on_structure_changed handler unloads the scene during loading.
            /// </summary>
            [[nodiscard]] core::result<scene_id> load(const assets::asset_id &id, load_mode mode = load_mode::REPLACE);

            /// <summary>
            /// Parses a scene file from the file system, applies it and loads the referenced assets as a
            /// batch (the record keeps the handles). 'older' says what becomes of a scene from before version 2
            /// (older_scenes). SCENE_NOT_LOADED as for load.
            /// </summary>
            [[nodiscard]] core::result<scene_id> load_file(
              core::vfs::file_system &fs,
              std::string_view path,
              load_mode mode = load_mode::REPLACE,
              older_scenes older = older_scenes::AS_WRITTEN
            );

            /// <summary>
            /// What load_file kept of a scene's text beside its entities (prefab_nested.h), so that whoever writes
            /// the scene again can say what the text said and no entity shows. nullptr for a scene that is not
            /// loaded, and for one loaded from its asset: a running game does not write its scenes. It is the text as
            /// the file had it: whoever saves the scene keeps what write_scene_text returns for the save after that.
            /// </summary>
            [[nodiscard]] std::shared_ptr<const scene_text> text_of(scene_id id) const noexcept;

            /// <summary>
            /// A module whose code made the values of 'components' is about to close: the texts kept for the
            /// loaded scenes swap the prefab versions they hold for ones without those values
            /// (without_component_values). The asset manager calls this through its release listener.
            /// </summary>
            void release_component_values(std::span<const ecs::component_id> components);

            /// <summary>
            /// Reads a scene file as load_file does, without loading it: what its text keeps beside the entities.
            /// For a scene that was loaded from its asset and is to be written by an editor. Such a scene's entities
            /// are as its file wrote them, so a scene from before version 2 is read AS_WRITTEN here.
            /// </summary>
            [[nodiscard]] core::result<scene_text> read_text(core::vfs::file_system &fs, std::string_view path);

            /// <summary>
            /// Queues an asynchronous load applied by apply_pending_loads once the asset is resident. Like load
            /// and load_file it replaces the loaded scenes and the authored entities unless mode is ADDITIVE.
            /// </summary>
            [[nodiscard]] load_request_id request_load(
              const assets::asset_id &id,
              load_mode mode = load_mode::REPLACE
            );

            /// <summary>
            /// Queues the same load as request_load, retaining its individual answer until forget_load_result
            /// or restore_records. A retry has a new request even if the scene is already resident.
            /// Supply the path if known. Otherwise the level's name is used once the file can be read.
            /// </summary>
            [[nodiscard]] load_request_id request_tracked_load(
              const assets::asset_id &id,
              load_mode mode = load_mode::REPLACE,
              std::string_view path = {}
            );

            /// <summary>
            /// Empty while waiting. Otherwise returns the exact live instance or the load failure.
            /// A forgotten request or a scene already replaced or unloaded gives SCENE_NOT_LOADED.
            /// </summary>
            [[nodiscard]] std::optional<core::result<scene_id>> load_result(load_request_id request) const;

            /// <summary>
            /// A short explanation and next step for a player, empty while waiting or on success.
            /// The full diagnostic remains in load_result and the log.
            /// </summary>
            [[nodiscard]] std::string load_error_text(load_request_id request) const;

            /// <summary>
            /// Releases the answer without cancelling the load or unloading the scene.
            /// </summary>
            void forget_load_result(load_request_id request);

            /// <summary>
            /// Queues an unload applied at the next apply_pending_loads; unknown ids are ignored.
            /// </summary>
            void request_unload(scene_id id);

            /// <summary>
            /// Keeps a live root and its subtree through scene replacement and individual unloads. False for
            /// a dead entity, or when marking a non-root or marking during a scene change. Removing
            /// a mark works on any live entity. Parenting clears the mark. Reloading may produce a second copy.
            /// </summary>
            [[nodiscard]] bool keep(ecs::entity root, bool enabled = true);

            /// <summary>
            /// Emits on_before_unload, destroys unkept roots in reverse order, drops the scene's asset
            /// handles and runs asset_manager::collect. SCENE_NOT_LOADED for an unknown id.
            /// </summary>
            [[nodiscard]] core::result<void> unload(scene_id id);

            /// <summary>
            /// Forgets kept roots, unloads every scene in reverse order, then clears authored entities.
            /// unload_all fires on_before_unload once more with SCENE_ID_AUTHORED and the remaining roots when
            /// any entity is left. A scene an on_before_unload handler loads meanwhile is cleared and retired
            /// with the rest, so no scene is loaded afterwards.
            /// </summary>
            void unload_all();

            /// <summary>
            /// True during unload_all, including the unloads before a replacement. A listener can keep
            /// shared assets across the change even when spawned entities outlive the outgoing scene roots.
            /// </summary>
            [[nodiscard]] bool unloading_all() const noexcept {
                return mUnloadingAll;
        }

            /// <summary>
            /// Applies pending unloads, then pending loads in request order. A load still in flight stops
            /// the pass. A failed asset or a scene left incomplete by a module change drops its request,
            /// logs an error and fires on_load_failed without applying the scene.
            /// </summary>
            void apply_pending_loads();

            /*---------------------------------------------------------------*/
            // Play sessions

            /// <summary>
            /// Copies the records of the loaded scenes in load order, each with a copy of its asset batch
            /// (docs/design/13_scene.md 3.14). An editor play session keeps it beside its scene_snapshot: a script
            /// that loads or unloads scenes during play changes the records, which scene::restore does not touch
            /// (code sweep F043). While the copy lives the captured scenes' assets stay resident, also when a scene
            /// unloads during play, so restore_records needs no load.
            /// </summary>
            [[nodiscard]] scene_records capture_records() const;

            /// <summary>
            /// Puts the records back as capture_records copied them, once scene::restore has put the entities back
            /// with their root owners. Every scene loaded now is retired without touching an entity (on_before_unload
            /// does not fire: the restore already replaced the entities); each copied scene is loaded again under its
            /// own id (slot and generation, which the restored roots' owners name) with the copied batch, in the
            /// copied order. Every pending load and unload is dropped, one asked for before the capture as well, so
            /// none lands on the restored scene later; a dropped load fires no on_load_failed. Ids handed out since
            /// the capture stay retired: generations are not reused. An empty set retires every record (a restore
            /// that failed and left the scene empty). Unlike unload, it does not run asset_manager::collect, which
            /// would also release assets the restored scene names through weak references but no record holds (a
            /// prefab an editor command loaded): what only the retired records' batches held goes at the next
            /// collect. A copy whose id is invalid or names a slot already restored is skipped (asserted).
            /// </summary>
            void restore_records(const scene_records &records);

            /*---------------------------------------------------------------*/
            // Queries

            /// <summary>
            /// True while the id names a loaded scene (unload and REPLACE loads retire ids for good).
            /// </summary>
            [[nodiscard]] bool is_loaded(scene_id id) const noexcept;

            /// <summary>
            /// The oldest loaded scene with this asset id or a file path registered to it, or nullopt.
            /// </summary>
            [[nodiscard]] std::optional<scene_id> find_loaded(const assets::asset_id &asset) const noexcept;

            /// <summary>
            /// Every loaded scene in load order, with its current roots.
            /// </summary>
            [[nodiscard]] std::vector<loaded_scene_info> loaded_scenes() const;

            /// <summary>
            /// The record of a loaded scene with its current roots (gathered on each call), or nullopt.
            /// </summary>
            [[nodiscard]] std::optional<loaded_scene_info> info(scene_id id) const;

            /// <summary>
            /// Requests not yet applied.
            /// </summary>
            [[nodiscard]] u32 pending_count() const noexcept {
                return static_cast<u32>(mPending.size());
            }

            /// <summary>
            /// True while a request for the asset waits (R55).
            /// </summary>
            [[nodiscard]] bool is_load_pending(const assets::asset_id &id) const noexcept;

            /// <summary>
            /// For an on_before_unload handler: whether the unload it is told about leaves no entity alive. True for
            /// SCENE_ID_AUTHORED with no kept roots and otherwise when the subtrees of 'roots'
            /// are every entity of the world. The whole world is counted, not the loaded scene records, so entities
            /// that belong to no record keep it false: an unsaved editor scene's authored entities, the roots
            /// scripts spawn at run time. 'unloading' is cleared, then receives the subtrees of 'roots' depth first
            /// (empty for a full clear, including raw entities in a selective final pass). This decides which script
            /// instances an unload destroys and when the script asset holds end, so both follow one rule.
            /// </summary>
            [[nodiscard]] bool unload_leaves_nothing_alive(
              scene_id id,
              std::span<const ecs::entity> roots,
              std::vector<ecs::entity> &unloading
            ) const;

            /*---------------------------------------------------------------*/
            // Events (main thread)

            /// <summary>
            /// Fires before a scene's entities die with the roots about to be destroyed (scripting destroys the
            /// script instances of the unloading entities here, all of them when nothing else survives, R29);
            /// unload_all fires it once more with SCENE_ID_AUTHORED and the remaining roots when any entity is left.
            /// unload_leaves_nothing_alive tells a handler whether any entity survives. Handlers may load scenes;
            /// one loaded during unload_all is cleared and retired with the rest.
            /// </summary>
            [[nodiscard]] core::event<scene_id, std::span<const ecs::entity>> &on_before_unload() noexcept {
                return mOnBeforeUnload;
            }

            /// <summary>
            /// Fires once a load (synchronous or deferred) has instantiated and ordered its roots.
            /// </summary>
            [[nodiscard]] core::event<scene_id> &on_loaded() noexcept {
                return mOnLoaded;
            }

            /// <summary>
            /// Fires when a deferred request is dropped: the asset FAILED, is not a scene, or could not
            /// be applied.
            /// </summary>
            [[nodiscard]] core::event<load_request_id, const core::error &> &on_load_failed() noexcept {
                return mOnLoadFailed;
            }

        private:
            [[nodiscard]] core::result<scene_id> apply_document(
              const scene_document &document,
              load_mode mode,
              assets::asset_load_batch batch,
              const assets::asset_id &asset,
              std::string path,
              std::shared_ptr<const scene_text> text = nullptr
            );
            void hold_kept_assets();
            void finish_load(load_request_id request, const core::result<scene_id> &result);
            void finish_change(bool nested);
            void retire_record(scene_id id);
            void retire_scenes();
            void collect_remaining_roots(std::vector<ecs::entity> &roots) const;
            [[nodiscard]] loaded_record *find_record(scene_id id) noexcept;
            [[nodiscard]] const loaded_record *find_record(scene_id id) const noexcept;
            [[nodiscard]] u32 allocate_record();
            void collect_owned_roots(scene_id id, std::vector<ecs::entity> &out) const;
    };
}
