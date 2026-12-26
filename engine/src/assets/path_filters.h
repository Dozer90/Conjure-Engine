#pragma once

#include "conjure/assets/asset_types.h"

#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"

#include <format>
#include <string>
#include <string_view>

// Paths the scan, the watcher and hot reload must never treat as sources (docs/design/05_assets.md
// section 6: "*.tmp ignored"). Atomic writes name their temporaries "<file>.tmp" (the cache, the
// pack) or "<file>.tmp-<uuid>" (core::vfs::write_file_atomic, used for every .meta), so a crash
// mid-write can leave either form next to a source. The folder .conjure at the root of a mount holds the
// editor's own files, where the assets folder is the project folder. And the order in which the scan and hot
// reload ask sources for the uuids their metas name, with the line both log when an asset takes its uuid back.

namespace conjure::assets::detail {

    // A permanent folder removal moves the entire tree under a reserved sibling.
    // Do not let a scan or a watcher import a child while the purge is pending.
    inline constexpr std::string_view FOLDER_STAGE = ".conjure-folder.tmp-delete-";

    [[nodiscard]] inline bool is_folder_stage(std::string_view name) noexcept {
        return name.starts_with(FOLDER_STAGE) && asset_id::parse(name.substr(FOLDER_STAGE.size())).has_value();
    }

    [[nodiscard]] inline bool in_folder_stage(std::string_view path) noexcept {
        while (path.find(FOLDER_STAGE) != std::string_view::npos) {
            const auto end = path.find('/');
            if (is_folder_stage(path.substr(0, end))) {
                return true;
            }
            if (end == std::string_view::npos) {
                break;
            }
            path.remove_prefix(end + 1);
        }
        return false;
    }

    /// <summary>
    /// True when the last segment of the path is an atomic-write temporary: it ends in ".tmp" or
    /// carries a ".tmp-" marker ("a.ta.meta.tmp-7f3c...").
    /// </summary>
    [[nodiscard]] inline bool is_temporary_path(std::string_view path) noexcept {
        const std::string_view name = core::vfs::path_utils::filename(path);
        return core::str::ends_with(name, ".tmp") || name.find(".tmp-") != std::string_view::npos ||
          in_folder_stage(path);
    }

    /// <summary>
    /// The folder at the root of a project that holds what the editor keeps there: the import cache, the files of the
    /// undo history, the files it rescued, its layout and its session files.
    /// </summary>
    inline constexpr std::string_view STATE_FOLDER = ".conjure";

    /// <summary>
    /// True when a path relative to the root of a mount or of a watched folder is STATE_FOLDER there or lies inside it,
    /// in any spelling of the letters' case. A folder of that name further down is an ordinary one.
    /// </summary>
    [[nodiscard]] inline bool is_in_state_folder(std::string_view relativePath) noexcept {
        return core::str::iequals(relativePath.substr(0, relativePath.find('/')), STATE_FOLDER);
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

    /// <summary>
    /// The WARN for an asset that is back at 'assetPath' and has its uuid back from the copy at 'copyPath', from a
    /// scan and from the hot reload controller. It names both files and says how to keep the copy instead.
    /// </summary>
    [[nodiscard]] inline std::string given_back_message(
      std::string_view assetPath,
      const asset_id &uuid,
      std::string_view copyPath
    ) {
        return std::format(
          "{} is back and is asset {} again, so the project uses it and leaves out {}, which had the uuid meanwhile. "
          "To keep that file instead, remove {} and its .meta, and restart the editor",
          assetPath,
          uuid,
          copyPath,
          assetPath
        );
    }
}
