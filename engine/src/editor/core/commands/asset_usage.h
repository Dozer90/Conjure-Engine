#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"

#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace conjure::editor {

    class editor_context;

    namespace resolving {

        enum class storage : u8 {
            ASSET,
            SCRIPT,
            PATH,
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

        [[nodiscard]] inventory inspect(
          editor_context &context, std::span<const assets::asset_id> ids, const std::set<std::string> &files = {}
        );
        [[nodiscard]] core::json::document broken_users(
          const inventory &items, std::span<const std::string> otherOwners = {}
        );

    }   // namespace resolving
}   // namespace conjure::editor
