#pragma once

#include "scene/archive_tools.h"

#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component_registry.h"

#include <map>
#include <memory>
#include <string_view>
#include <vector>

// Matching works on parsed archives. Neither a script runtime nor the asset manager is needed here.
namespace conjure::scene::ties {

    struct part {
        core::uuid id = {};
        core::uuid link = {};
        assets::asset_id marker = {};
        core::string_id label = {};
        u32 sibling = 0;
        u32 first = 0;
        u32 end = 0;
        std::vector<u32> children = {};
    };

    struct hierarchy {
        detail::archive_shape shape = {};
        std::vector<part> parts = {};

        /// <summary>Preorder makes a subtree a contiguous range, even for out-of-order archive entries.</summary>
        [[nodiscard]] bool below(u32 child, u32 ancestor) const {
            return parts[child].first > parts[ancestor].first && parts[child].first < parts[ancestor].end;
        }
    };

    // One index per distinct prefab, shared by every copy in the file.
    struct source {
        std::shared_ptr<const joined_tree> tree = nullptr;
        hierarchy layout = {};
        std::map<prefab_path, u32> byPath = {};
        std::map<prefab_path, prefab_path> aliases = {};
    };

    /// <summary>
    /// A prefab file from before version 2 as its reader gives it, its own root without the marker of the copy
    /// the prefab was made from: that marker says nothing about a part of this file. 'in' stays as it is.
    /// 'fileName' is only used in messages.
    /// </summary>
    [[nodiscard]] core::result<prefab_document> parse_older_prefab(
      const core::json::value &in,
      std::string_view fileName,
      const ecs::component_registry &registry
    );

    /// <summary>
    /// True when a prefab file from before version 2 holds a copy of a prefab below its own root.
    /// </summary>
    [[nodiscard]] bool older_prefab_holds_copies(const core::json::value &in);
}
