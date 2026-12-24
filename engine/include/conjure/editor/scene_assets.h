#pragma once

#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The assets the scene being edited refers to (#390). A reference in a component is weak, and binding it never loads
// (05_assets.md 2.3): what a scene file names is loaded and held by the scene's load batch, but what an edit adds
// afterwards nobody asks for. The scene says which assets it bound (scene::on_assets_bound), and this object requests
// the load of each and holds a handle on it. Nothing waits for a load: the asset shows once it has landed.
//
// A handle is let go when another scene takes the place of this one or none does, when the scene is found to name the
// asset no longer (looked at when it is saved, before play and by asset.unload_unused), while the module that defines
// the asset's type is reloaded or unloaded with its instances, and when the engine stops. Removing a component lets go
// of nothing by itself, so an undo before the next save finds the asset loaded; a later one loads it again. Main thread
// only.

namespace conjure::assets {
    class asset_database;
    class asset_manager;
}

namespace conjure::editor {

    class CONJURE_API scene_assets {
        private:
            struct held_asset {
                assets::asset_handle handle = {};       // unbound for one that no load was requested for yet
                bool waitsForModule = false;            // let_go_of() took it: not asked for until ask_again()
            };

            assets::asset_manager *mManager = nullptr;
            assets::asset_database *mDatabase = nullptr;
            std::unordered_map<assets::asset_id, held_asset> mHeld = {};
            u64 mRevision = 0;      // of the asset database, at the last look_again()

        public:
            scene_assets();
            ~scene_assets();

            scene_assets(const scene_assets &) = delete;
            scene_assets &operator=(const scene_assets &) = delete;

            scene_assets(scene_assets &&) = delete;
            scene_assets &operator=(scene_assets &&) = delete;

        public:
            /// <summary>
            /// Lets go of everything and takes the assets of 'manager' from now on, 'database' telling which exist;
            /// null for none. Called with null while the previous ones still exist.
            /// </summary>
            void attach(assets::asset_manager *manager, assets::asset_database *database);

            /// <summary>
            /// Requests the load of each asset that is not held yet and holds it. One the database does not know, has
            /// not imported yet or finds without its source file, and one whose type no module defines now, is only
            /// remembered, so that look_again() or ask_again() can ask for it once it is there. One whose import the
            /// start put off goes to the head of that list (asset_database::advance_deferred), and is not loaded before
            /// its import, also when there is an older version of it: the edit waits for nothing.
            /// </summary>
            void hold(std::span<const assets::asset_id> ids);

            /// <summary>
            /// Requests the assets that were not there before, once the records of the asset database changed: an
            /// import, an undone deletion or a file that came back may have brought them. The editor calls it every
            /// frame.
            /// </summary>
            void look_again();

            /// <summary>
            /// The asset is about to go: lets go of it if it is still on its way, so that the caller can cancel its
            /// load. A loaded one stays, since the scene still shows it.
            /// </summary>
            void give_up(const assets::asset_id &id);

            /// <summary>
            /// Lets go of the assets of these types, which the module that defines them must see gone before it can be
            /// unloaded, and asks for none of them until ask_again(). Returns those that were held: the caller has the
            /// asset manager unload them.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> let_go_of(std::span<const assets::asset_type_id> types);

            /// <summary>
            /// The module operation is over: asks for what let_go_of() took and for everything else that was not there
            /// before, as far as its type is defined now. One whose load had failed is tried once more.
            /// </summary>
            void ask_again();

            /// <summary>
            /// Lets go of every asset that is not among 'referenced'.
            /// </summary>
            void keep_only(const std::unordered_set<assets::asset_id> &referenced);

            /// <summary>
            /// Lets go of everything; true when something was held.
            /// </summary>
            bool clear();

            [[nodiscard]] usize size() const noexcept {
                return mHeld.size();
            }

        private:
            void request(const assets::asset_id &id, held_asset &asset);
    };
}
