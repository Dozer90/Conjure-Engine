#pragma once

#include "conjure/core/result.h"

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::starter {

    using sources = std::map<std::string, std::string, std::less<>>;
    using choices = std::set<std::string, std::less<>>;

    // Files are an owned snapshot, including the sidecars. No importer ever sees the installed folder.
    struct item {
        std::string id = {};
        std::string name = {};
        std::string pack = {};                  // empty for a complete project
        std::vector<std::string> needs = {};
        std::string problem = {};
        sources files = {};
    };

    struct catalogue {
        std::vector<item> entries = {};          // the order printed on the page

        /// <summary>
        /// The entry with this stable ID, or null for an unrecognised command argument.
        /// </summary>
        [[nodiscard]] const item *find(std::string_view id) const;

        /// <summary>
        /// Each required item and which selection keeps its tick locked.
        /// </summary>
        [[nodiscard]] sources required_by(std::string_view project, const choices &picked) const;
    };

    /// <summary>
    /// Read the installed catalogue. A damaged item stays visible with the reason it cannot be copied.
    /// </summary>
    [[nodiscard]] core::result<catalogue> read(const std::filesystem::path &folder);

    /// <summary>
    /// Read a fresh selection, including any project descriptor, before project.create touches the destination.
    /// </summary>
    [[nodiscard]] core::result<sources> prepare(
      editor_context &context,
      const catalogue &available,
      std::string_view project,
      const choices &picked
    );

    /// <summary>
    /// Verify the names and IDs in a destination, including on a case-sensitive drive.
    /// </summary>
    [[nodiscard]] core::result<void> check_target(const std::filesystem::path &root, const sources &files);
}

namespace conjure::editor::support {

    /// <summary>
    /// Publish ready sources under the creation lock, with the project last. Reverse only owned writes on failure.
    /// </summary>
    [[nodiscard]] core::result<void> publish_created_project(
      const std::filesystem::path &root,
      const starter::sources &files,
      const std::filesystem::path &project,
      std::string_view description
    );
}
