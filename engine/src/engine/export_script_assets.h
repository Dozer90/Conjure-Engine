#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"

#include <cstddef>
#include <map>
#include <span>
#include <string>
#include <vector>

// Which assets the script fields of the cooked scenes and prefabs name (docs/design/05_assets.md 3.8, #267). A script's
// fields are JSON inside its component, so the importer lists none of them as a dependency of the scene: loading a
// scene does not load what its scripts point at. The export asks here instead, so that the game holds those assets.

namespace conjure::assets {
    class asset_cache;
    class asset_database;
}

namespace conjure::engine::detail {

    /// <summary>
    /// A script field value that has the form of an asset's id or of an asset path, and where it is.
    /// </summary>
    struct script_asset_value {
        std::string entity = {};    // the entity's name; empty when it has none
        std::string script = {};    // the script's class; empty when it was not loaded as the scene was imported
        std::string field = {};     // the script's own field, also for a value inside a list
        assets::asset_id id = {};   // null for a path
        std::string path = {};      // "scheme://path" as it was typed; empty for an id

        [[nodiscard]] bool operator==(const script_asset_value &) const = default;
    };

    /// <summary>
    /// Every value of a script field in a cooked scene or prefab that reads as an asset id or has the form
    /// "scheme://path", in file order: single values, list elements and anything nested in either. The declared types
    /// of the fields are not asked, since the scripts may not be compiled or loaded when a project is exported, so a
    /// text that is spelled like an id is one, and a web address is among the paths. Fields marked as entity references
    /// and the null id are left out. Fails when the payload is not JSON.
    /// </summary>
    [[nodiscard]] core::result<std::vector<script_asset_value>> read_script_asset_values(
      std::span<const std::byte> payload
    );

    /// <summary>
    /// The part of the cook's extendRoots that follows script fields: called with each stable closure, it returns the
    /// assets that the scripts of its scenes and prefabs name. The cooker asks again until nothing new comes, so a
    /// prefab that only a script names has its own scripts followed too.
    /// </summary>
    class script_asset_use {
        private:
            const assets::asset_database *mDatabase = nullptr;
            const assets::asset_cache *mCache = nullptr;
            // What each document read so far holds. A cook imports a source at most once, and before it asks, so a
            // document's blob does not change between two calls.
            std::map<assets::asset_id, std::vector<script_asset_value>> mRead = {};
            std::vector<std::string> mWarnings = {};
            std::map<assets::asset_id, std::vector<std::string>> mUsers = {};

        public:
            script_asset_use(const assets::asset_database &database, const assets::asset_cache &cache) noexcept;

        public:
            /// <summary>
            /// The assets the scripts of 'closure' name, sorted and unique. An id or a path that no asset of the
            /// project has, or whose file is gone, is left out with a warning; a path whose scheme is no mount of the
            /// database is no asset path. Fails when a cooked document cannot be read.
            /// </summary>
            [[nodiscard]] core::result<std::vector<assets::asset_id>> extend(std::span<const assets::asset_id> closure);

            /// <summary>
            /// One warning for each document and each id or path in it that names no asset, from the last extend().
            /// </summary>
            [[nodiscard]] const std::vector<std::string> &warnings() const noexcept {
                return mWarnings;
            }

            /// <summary>
            /// The script fields that name each asset of the last extend(), in the order of the closure and of each
            /// document: "field 'Font' of script 'Game.Hud' on 'Menu' in 'assets://scenes/start.scene.json'". Two
            /// entities of one name with the same script give the same text twice.
            /// </summary>
            [[nodiscard]] const std::map<assets::asset_id, std::vector<std::string>> &users() const noexcept {
                return mUsers;
            }
    };
}
