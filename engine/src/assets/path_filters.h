#pragma once

#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <string_view>

// Paths the scan, the watcher and hot reload must never treat as sources (docs/design/05_assets.md
// section 6: "*.tmp ignored"). Atomic writes name their temporaries "<file>.tmp" (the cache, the
// pack) or "<file>.tmp-<uuid>" (core::vfs::write_file_atomic, used for every .meta), so a crash
// mid-write can leave either form next to a source. And the order in which the scan and hot reload ask
// sources for the uuids their metas name.

namespace conjure::assets::detail {

    /// <summary>
    /// True when the last segment of the path is an atomic-write temporary: it ends in ".tmp" or
    /// carries a ".tmp-" marker ("a.ta.meta.tmp-7f3c...").
    /// </summary>
    [[nodiscard]] inline bool is_temporary_path(std::string_view path) noexcept {
        const std::string_view name = core::vfs::path_utils::filename(path);
        return core::str::ends_with(name, ".tmp") || name.find(".tmp-") != std::string_view::npos;
    }

    /// <summary>
    /// The order in which the sources of one mount are asked for the uuids their metas name. Where no asset is
    /// known to have had a uuid (a fresh clone, a lost snapshot, an asset and its copy that arrive together),
    /// the first source in this order keeps it: the shorter path, then the path that sorts first. A copy nearly
    /// always has the longer name ("robot - Copy.ta", "robot (1).ta"), so the original is the one that keeps
    /// its uuids.
    /// </summary>
    [[nodiscard]] inline bool claims_before(std::string_view left, std::string_view right) noexcept {
        return left.size() != right.size() ? left.size() < right.size() : left < right;
    }
}
