#pragma once

#include "editor/core/asset_move_files.h"
#include "conjure/editor/editor_command.h"

#include "conjure/core/containers/flat_hash_map.h"

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace conjure::assets {
    class asset_database;
}

namespace conjure::editor::moving {

    using rename_map = core::flat_hash_map<std::string, std::string>;

    struct history {
        std::vector<replacement> edits = {};
        // Sorted original relative names, kinds, and primary IDs. New entries can ride with a moved folder.
        std::vector<std::string> layout = {};

        [[nodiscard]] usize memory() const noexcept;
    };

    // One place that names a moved file by its path. updateScripts rewrites those that say so.
    struct path_use {
        std::string file = "";
        usize line = 0;             // 0 when the file could not be read
        std::string path = "";
        bool rewrites = false;
    };

    struct changes {
        location root = {};
        rename_map names = {};
        rename_map foldedFiles = {};
        std::vector<std::pair<std::string, std::string>> paths = {};
        std::vector<transfer> entries = {};
        std::vector<replacement> documents = {};
        // Scripts whose literal paths can follow the move. They join the documents only when asked for.
        std::vector<replacement> scripts = {};
        // Optional reader of the same literal paths as Move. A side file is relative to its document.
        std::function<void(std::string_view, std::string_view)> observe = {};
        // An inherited path belongs to the base widget, never to a matching pointer in this document.
        std::function<void(std::string_view, std::string_view)> inherited = {};
        std::function<void(std::string_view)> required = {};   // widget pointers that refuse None
        usize scriptPaths = 0;
        bool updateScripts = false;
        std::vector<std::string> warnings = {};
        std::vector<path_use> uses = {};
        std::vector<std::string> facts = {};
        std::vector<std::string> stamps = {};
        std::string scene = "";
    };

    [[nodiscard]] std::string stem(const assets::asset_database &database, std::string_view name);
    // The glyph list the importer looks for beside a font: 'title.glyphs.json' for 'title.font.json'.
    // Empty for any other name.
    [[nodiscard]] std::string glyph_list_of(std::string_view name);
    // That list with its spelling on disk, or empty when the font has none.
    [[nodiscard]] core::result<std::string> glyph_list_beside(
      const std::filesystem::path &assets, std::string_view name
    );
    [[nodiscard]] std::string destination(const changes &plan, std::string_view relative);
    [[nodiscard]] core::result<void> gather_references(editor_context &context, changes &plan);
    [[nodiscard]] core::result<std::string> splice_document(
      const std::string &source, const core::json::document &next, std::string_view name
    );
    [[nodiscard]] core::result<void> visit_paths(
      changes &plan,
      const std::string &name,
      const std::string &source,
      const assets::asset_database *database = nullptr
    );
    [[nodiscard]] core::result<void> prepare_resolution(
      editor_context &context, changes &plan, const core::json::value &moves
    );
    void keep_move(command_inverse &inverse, std::shared_ptr<history> saved);
    [[nodiscard]] core::result<command_outcome> move_assets(
      command_invocation &invocation,
      const history *previous
    );

}   // namespace conjure::editor::moving
