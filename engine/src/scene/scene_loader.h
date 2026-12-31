#pragma once

#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The asset loaders of conjure.scene.scene and conjure.scene.prefab (docs/design/13_scene.md 4.7): the
// cooked payload is canonical JSON, parsed on the load job against the component registry (lookups are
// thread-safe). A file from before version 2 is complete then, and finalise hands it through unchanged. A
// version 2 file holds prefabs: the load job reads its text, and finalise joins it on the main thread with the
// prefabs it names, which are its dependencies and are loaded by then. A prefab that is missing or failed leaves
// a placeholder. Before a module's binary closes, both swap their archive for a copy without that module's
// component values, so the old archive (and the values the binary made) is destroyed by the binary's own code
// (07_modules.md 3.6, before-U0 review W1 S3).

namespace conjure::scene::detail {

    /// <summary>
    /// What the load job of a scene hands to finalise: the document of a file from before version 2, or the text of
    /// a version 2 file, which holds no component values yet.
    /// </summary>
    struct staged_scene {
        scene_document document = {};
        std::optional<prefab_file> file = {};
    };

    /// <summary>
    /// The same for a prefab.
    /// </summary>
    struct staged_prefab {
        prefab_asset asset = {};
        std::optional<prefab_file> file = {};
        // A file from before version 2 that holds copies of prefabs: its entries, the root without the marker
        // of the copy the prefab was made from. They are tied to those prefabs once they are loaded.
        std::shared_ptr<const ecs::entity_archive> older = nullptr;
        u64 text = 0;                                      // the file's text as one number, for joined_tree::madeFrom
    };

    /// <summary>
    /// A version 2 file joined with prefabs that are loaded, as it is published: the archive with every part tied in
    /// memory (tied_archive), and the table that says whose each entry is.
    /// </summary>
    struct joined_file {
        std::shared_ptr<const joined_tree> tree = nullptr;
        bool incomplete = false;                           // a prefab inside lost values when a module unloaded
        std::vector<assets::asset_id> missing = {};        // prefabs it holds that are not there, named in a WARN
        std::vector<prefab_path> unapplied = {};           // join_result::unapplied
        std::vector<kept_switch> switches = {};            // join_result::switches
        std::vector<prefab_path> wentWithRemoved = {};     // join_result::wentWithRemoved
    };

    /// <summary>
    /// Joins a version 2 file with the prefabs 'prefabs' finds, as it is published: every part tied in memory,
    /// rotations that cannot be stored repaired, one WARN for the prefabs that are missing and one for unknown
    /// components. 'incomplete' stays false: only whoever knows the slots can say it. The errors are the join's.
    /// </summary>
    [[nodiscard]] core::result<joined_file> join_with(
      const prefab_file &file,
      const prefab_lookup &prefabs,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// Joins a version 2 file with the prefabs among 'prefabs', each loaded or failed, and the prefabs those were
    /// joined with. One that is not among them, or failed, leaves a placeholder, with one WARN for the file. The
    /// errors are the join's.
    /// </summary>
    [[nodiscard]] core::result<joined_file> join_with_loaded(
      const prefab_file &file,
      std::span<const assets::asset_handle> prefabs,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// The document of a joined scene file: its name and settings, the joined archive, and the roots in the order
    /// the file gives them.
    /// </summary>
    [[nodiscard]] scene_document joined_scene(
      prefab_file &&file,
      const joined_file &joined,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// A scene's text, read and joined: the document that goes into a scene, and what has to stay beside that scene
    /// (scene_text). open_scene_text is this and the instantiation. The scene manager takes the two apart, since it
    /// replaces the scene that is open between them.
    /// </summary>
    struct opened_scene {
        scene_document document = {};
        scene_text kept = {};
        std::vector<assets::asset_id> missing = {};        // prefabs the text holds that were not found
        std::shared_ptr<const joined_tree> tree = nullptr; // a version 2 text joined: a row per entry of the
                                                           // document's archive
        bool older = false;                                // the file is from before version 2
        bool untied = false;                               // an older file that stays one, because a prefab one of
                                                           // its copies names was not found
        u32 keptLooks = 0;                                 // an older file that goes on as a text of today: the
                                                           // copies the text says something about, which keep
                                                           // the look they were saved with
    };

    /// <summary>
    /// Ties a scene from before version 2, as its reader gave it, to the prefabs 'prefabs' finds: it goes on as
    /// the text of today that shows the same (older_file_text), joined as join_scene_file does. One line of the
    /// log says how many copies keep the look they were saved with. It comes back as it was given, with 'older'
    /// set and a WARN, when a copy's prefab is not found ('untied'), and when the text of today would not look
    /// as the file does.
    /// </summary>
    [[nodiscard]] opened_scene tie_older_scene(
      opened_scene &&plain,
      std::string_view fileName,
      const prefab_lookup &prefabs,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// A version 2 scene text that was read, joined with the prefabs 'prefabs' finds. A copy whose prefab it does
    /// not find is a placeholder, named in one WARN. A prefab among 'joinedWith' is taken in that version and
    /// 'prefabs' is not asked for it: for a text that says what a scene shows, whose copies have not followed
    /// yet. The errors are the join's.
    /// </summary>
    [[nodiscard]] core::result<opened_scene> join_scene_file(
      prefab_file &&file,
      const prefab_lookup &prefabs,
      const ecs::component_registry &registry,
      std::span<const joined_version> joinedWith = {}
    );

    /// <summary>
    /// Reads a scene's text of either version and joins a version 2 text (join_scene_file). A text from before
    /// version 2 keeps only its name and its version beside the scene when 'prefabs' has no 'find', and is tied
    /// to the prefabs it finds otherwise (tie_older_scene). 'fileName' is only used in messages. The errors are
    /// the reader's and the join's.
    /// </summary>
    [[nodiscard]] core::result<opened_scene> open_scene_document(
      const core::json::value &in,
      std::string_view fileName,
      const prefab_lookup &prefabs,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// A scene's text of either version as a document with what stays beside the scene (opened_scene), for a reader
    /// that has the text and not the asset (a scene opened from its file). A version 2 text is joined with the
    /// prefabs it names: 'assets' loads them first, each with the prefabs inside it, and the call returns when they
    /// have loaded or failed. Without 'assets' every copy is a placeholder. A text from before version 2 is taken as
    /// it was written, and with 'tieOlder' it is tied to the prefabs its copies name, which are loaded the same way
    /// (tie_older_scene). A prefab whose new version failed is joined in its last good one. LOAD_FAILED when one of
    /// them is incomplete after a module unloaded: the scene would be too. TIMEOUT when one is still loading at the
    /// deadline. 'fileName' is only used in messages.
    /// 'outPrefabs' gets the prefabs the text was joined with: a caller that goes on to spawn the document keeps
    /// them until its own batch holds them, or they are unloaded with the scene it replaces and loaded a second
    /// time.
    /// </summary>
    [[nodiscard]] core::result<opened_scene> read_scene_text(
      std::string_view text,
      std::string_view fileName,
      const ecs::component_registry &registry,
      assets::asset_manager *assets,
      std::vector<assets::asset_handle> *outPrefabs = nullptr,
      bool tieOlder = false
    );

    class scene_asset_loader final : public assets::typed_asset_loader<scene_asset, staged_scene> {
        private:
            const ecs::component_registry *mRegistry = nullptr;

        public:
            explicit scene_asset_loader(const ecs::component_registry &registry);
            ~scene_asset_loader() override;

        protected:
            [[nodiscard]] core::result<staged_scene> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<scene_asset> finalise_typed(
              const assets::finalise_context &context,
              staged_scene &&intermediate
            ) const override;

        public:
            /// <summary>
            /// The published payload is the document, the intermediate holds one. The text of a version 2 file has
            /// no values to destroy: it is joined against the components that are there when finalise runs.
            /// </summary>
            [[nodiscard]] bool release_component_values(
              assets::asset_payload &object,
              assets::asset_payload_stage stage,
              std::span<const u16> componentIds
            ) const override;
    };

    class prefab_asset_loader final : public assets::typed_asset_loader<prefab_asset, staged_prefab> {
        private:
            const ecs::component_registry *mRegistry = nullptr;

        public:
            explicit prefab_asset_loader(const ecs::component_registry &registry);
            ~prefab_asset_loader() override;

        protected:
            [[nodiscard]] core::result<staged_prefab> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<prefab_asset> finalise_typed(
              const assets::finalise_context &context,
              staged_prefab &&intermediate
            ) const override;

        public:
            /// <summary>
            /// The published payload is the prefab, the intermediate holds one. The tree a prefab is published
            /// with shares its archive, and is swapped with it.
            /// </summary>
            [[nodiscard]] bool release_component_values(
              assets::asset_payload &object,
              assets::asset_payload_stage stage,
              std::span<const u16> componentIds
            ) const override;
    };
}
