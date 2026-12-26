#pragma once

#include "conjure/engine/project_scripts.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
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
        std::string script = {};    // the stored class name, empty for an old entry with only a hash
        std::string field = {};     // the script's own field, also for a value inside a list
        assets::asset_id id = {};   // null for a path
        std::string path = {};      // "scheme://path" as it was typed; empty for an id

        [[nodiscard]] bool operator==(const script_asset_value &) const = default;
    };

    struct script_reference {
        std::string entity = {};
        std::string name = {};
        u64 hash = 0;
    };

    struct script_document {
        std::vector<script_asset_value> values = {};
        std::vector<script_reference> entries = {};    // even those that have no fields
    };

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
            std::map<assets::asset_id, script_document> mRead = {};
            std::vector<assets::asset_id> mScriptDocuments = {};    // only the last closure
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
            /// Adds one warning per missing script entry of the last closure, naming the file, object and class.
            /// Warnings that depend on a changed source go to afterBuild until the project's build succeeds.
            /// </summary>
            void warn_missing_scripts(
              const std::filesystem::path &projectRoot,
              std::span<const project_script> scripts,
              std::span<const u64> loadedClasses,
              std::vector<std::string> &warnings,
              std::vector<std::string> &afterBuild
            ) const;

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
