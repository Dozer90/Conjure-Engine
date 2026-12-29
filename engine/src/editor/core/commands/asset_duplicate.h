#pragma once

#include "editor/core/asset_move_files.h"
#include "conjure/editor/editor_command.h"

#include "conjure/assets/asset_database.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace conjure::editor::duplicating {

    // Root names are relative to Assets. The private staging tree uses the root index
    // instead of a filename, so selections from unrelated parents cannot collide.
    struct copy_root {
        std::string from = "";
        std::string to = "";
        bool folder = false;
        bool sidecar = false;
        assets::asset_database::folder_records records = {};
    };

    using inventory = std::map<std::string, std::string>;

    struct history {
        std::vector<copy_root> roots = {};
        std::shared_ptr<undo_payload> slot = {};
        inventory contents = {};
        std::vector<assets::asset_id> deferred = {};
        assets::asset_id firstPrefab = {};
        u64 bytes = 0;
        u64 files = 0;

        [[nodiscard]] usize memory() const noexcept;
    };

    struct source {
        std::string path = "";
        std::string staged = "";
        std::string target = "";
        std::string replacement = "";   // Only regenerated documents and metadata.
        assets::asset_id originalId = {};
        assets::asset_id id = {};
        u64 size = 0;
        bool folder = false;
    };

    struct plan {
        moving::location location = {};
        std::shared_ptr<history> saved = std::make_shared<history>();
        std::vector<source> sources = {};
        inventory original = {};
        std::filesystem::path stage = {};
    };

    // 'stem' plus 'ending', or the first name after it that no file, record, or .meta has: "level 2", "level 3". Letter
    // case makes no new name. All are relative to Assets, and the folder doesn't have to be there yet.
    [[nodiscard]] core::result<std::string> first_free_name(
      editor_context &context, std::string stem, std::string_view ending
    );

    // The size and a digest of what a file holds, as an inventory notes them.
    [[nodiscard]] core::result<std::string> file_contents(const std::filesystem::path &path);
    void clean_stage(const std::filesystem::path &project, const std::filesystem::path &stage, bool unfinished);
    [[nodiscard]] core::error changed(std::string_view path);
    [[nodiscard]] core::result<void> prepare(plan &work, editor_context &context, const core::json::value &paths);
    [[nodiscard]] core::result<void> check_inputs(const plan &work, editor_context &context);
    [[nodiscard]] core::result<void> check_available(editor_context &context, bool undoCopies = false);
    [[nodiscard]] core::result<command_outcome> publish(editor_context &context, plan &work);
    [[nodiscard]] core::result<command_outcome> replay(editor_context &context, const history &saved, bool undo);

    void keep_copy(command_inverse &inverse, std::shared_ptr<history> saved);
    [[nodiscard]] core::result<command_outcome> duplicate(command_invocation &invocation, const history *previous);

}   // namespace conjure::editor::duplicating
