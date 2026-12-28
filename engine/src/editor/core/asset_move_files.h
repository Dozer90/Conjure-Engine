#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {

    class undo_payload_store;

    namespace moving {

        // UTF-8 paths relative to the assets folder. A temporary name is only for case changes.
        struct transfer {
            std::string from = "";
            std::string to = "";
            std::string temporary = "";
            std::string identity = "";
            bool folder = false;
        };

        // An empty name means the project file. Store only the documents the move actually edits.
        struct replacement {
            std::string name = "";
            std::string before = "";
            std::string after = "";
            assets::asset_id scriptId = {};  // Only history needs this, recovery uses the two byte checksums.
        };

        struct location {
            std::filesystem::path project = {};
            std::filesystem::path assets = {};
            std::string projectFile = "project.json";   // older move records predate .cnjr
        };

        [[nodiscard]] std::filesystem::path native(std::string_view name);
        [[nodiscard]] std::string text(const std::filesystem::path &path);
        [[nodiscard]] bool valid_name(std::string_view name);
        // A name an entry may have on its way into an Undo slot. No asset can have '#' in its name, a loose file can.
        [[nodiscard]] bool valid_loose_name(std::string_view name);
        [[nodiscard]] bool editable(std::string_view name);
        // A link is refused, unless the step takes links as links. Then what it names identifies it, never followed.
        [[nodiscard]] core::result<std::string> identity(
          const std::filesystem::path &file, bool folder, bool links = false
        );
        [[nodiscard]] core::result<std::string> read_document(const location &root, std::string_view name);

        // A duplicate publishes from (or parks in) a single reserved Undo slot. Its index update
        // runs inside the same recovery window, before the move note is retired.
        struct copy_batch {
            std::string_view slot = {};
            std::function<core::result<void>()> updateIndex = {};
            bool resolution = false;  // Also journal asset-to-asset moves and edits to surviving users.
        };

        [[nodiscard]] core::result<void> apply(
          undo_payload_store &store,
          const location &root,
          std::span<const transfer> entries,
          std::span<const replacement> documents,
          const copy_batch *copy = nullptr
        );

        [[nodiscard]] bool pending(const std::filesystem::path &session);
        [[nodiscard]] bool disputed(const std::filesystem::path &session);
        [[nodiscard]] core::result<bool> old_enough_to_recover(const std::filesystem::path &session);

        // Only startup archives disputes. Live rollback keeps the note for the next open.
        // Deliver startup warnings after the editor has installed its Console sink.
        [[nodiscard]] core::result<void> recover(
          const location &root,
          const std::filesystem::path &session,
          std::vector<std::string> *startupWarnings
        );

    }   // namespace moving
}   // namespace conjure::editor
