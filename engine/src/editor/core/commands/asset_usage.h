#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"

#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {

    class editor_context;

    namespace resolving {

        enum class storage : u8 {
            ASSET,
            SCRIPT,
            PATH,
            REQUIRED_PATH,   // a widget that must be named even in a form not yet playable
            INHERITED,  // the pointer holds the source file, not a field to patch in the derived widget
            INSTANCE,   // of a prefab: it can be unpacked, but never take another prefab
            UNCHECKED,  // a document that must be skipped, even if its last good import named an asset
            UNCERTAIN
        };

        // owner is the containing file. A nonempty entity identifies a live slot in the edit scene.
        struct site {
            std::string owner = "";
            std::string entity = "";
            std::string component = "";
            std::string pointer = "";
            storage kind = storage::UNCERTAIN;
            std::string reason = "";
            u64 stamp = 0;
        };

        struct item {
            std::string key = "";       // uuid for a record, canonical path for a loose file
            std::string path = "";      // primary path, shared by the parts
            std::string type = "";
            std::string part = "";
            bool missing = false;
            std::vector<site> sites = {};
        };

        using inventory = std::map<std::string, item, std::less<>>;

        // A model may name its side files in another letter case, which a case-insensitive volume finds as well.
        // Finds the one listed file such a spelling stands for, unless a file of its own has that spelling.
        struct other_spellings {
            std::filesystem::path assets = {};
            std::map<std::string, std::string> files = {};

            void add(const std::string &path);
            [[nodiscard]] std::string find(std::string_view path) const;
        };

        [[nodiscard]] inventory inspect(
          editor_context &context, std::span<const assets::asset_id> ids, const std::set<std::string> &files = {}
        );
        [[nodiscard]] core::json::document broken_users(
          const inventory &items, std::span<const std::string> otherOwners = {}
        );

    }   // namespace resolving
}   // namespace conjure::editor
