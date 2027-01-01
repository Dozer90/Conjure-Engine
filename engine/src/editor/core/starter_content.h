#pragma once

#include "conjure/core/result.h"
#include "conjure/core/vfs/native_file_system.h"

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
        std::vector<std::string> subgroups = {}; // below pack, from the outermost group in
        std::string mainScene = {};             // relative to assets, empty for the usual main scene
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
    /// The form's catalogue, including installed examples. Each example's pack and its subgroups are
    /// contiguous, in display order. The complete project has the example's ID and an empty pack.
    /// </summary>
    [[nodiscard]] core::result<catalogue> read(const editor_context &context);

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
    /// The directories a project creation attempt added, up to and including the project root.
    /// If publication fails, undo just those creations while the same directories are still empty.
    /// </summary>
    class new_project_path {
        private:
            struct directory {
                std::filesystem::path path = {};
                core::vfs::native_file_identity identity = {};
            };

            std::vector<directory> mMade = {};

        public:
            new_project_path() = default;
            ~new_project_path();

            new_project_path(const new_project_path &) = delete;
            new_project_path &operator=(const new_project_path &) = delete;

            /// <summary>True only if this attempt created the project root itself.</summary>
            [[nodiscard]] core::result<bool> create(const std::filesystem::path &root);

            void keep() noexcept {
                mMade.clear();
            }
    };

    /// <summary>
    /// Add root Git rules if missing and publish under the creation lock, with the project last.
    /// Reverse only owned writes on failure.
    /// </summary>
    [[nodiscard]] core::result<void> publish_created_project(
      const std::filesystem::path &root,
      starter::sources files,
      const std::filesystem::path &project,
      std::string_view description
    );
}
