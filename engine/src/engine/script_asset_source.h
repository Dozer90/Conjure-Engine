#pragma once

#include "conjure/engine/script_source.h"

#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::engine::csharp {
    enum class source_use : u8 {
        LITERAL,
        PATH_LITERAL,
        UNREADABLE_PATH,
        FIELD_DEFAULT,
        SCENE_LOAD,
        PREFAB_FIND,
        ASSET_FIND
    };

    struct asset_site {
        usize line = 0;
        std::string name = {};
        std::string path = {};     // for a computed call, only the known prefix
        core::uuid id = {};
        source_use use = source_use::LITERAL;
        std::string owner = {};    // class declaring the field or containing the call
        std::string symbol = {};   // name of a constant, argument or leading path fragment
        std::string alternative = {};   // second name in a choice of typed scenes
        std::string suffix = {};        // the fixed part after a folder constant
        bool prefixOnly = false;
        std::string_view fileType = {};      // registered name from the SDK, for a warning's picker only
    };

    using asset_names = std::set<std::string, std::less<>>;
    using asset_members = std::map<std::string, asset_names, std::less<>>;

    struct source_assets {
        asset_members components = {};
        asset_members references = {};
        asset_members strings = {};
        asset_members constants = {};   // class members only, local constants are resolved within their block
        std::vector<asset_site> sites = {};
    };

    // Views into the source last only until the declaration reader returns. The map keys are
    // opening braces, whose fully qualified names the same reader already knows.
    struct asset_token {
        std::string_view text = {};
        usize line = 0;
        bool name = false;
    };

    void collect_source_assets(
      std::span<const asset_token> tokens,
      const std::map<usize, std::string> &types,
      source_assets &assets
    );

    [[nodiscard]] source_file read_project_source(const project_script &script, source_assets *assets);
}
