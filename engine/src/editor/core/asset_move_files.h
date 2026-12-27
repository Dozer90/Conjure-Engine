#pragma once

#include "conjure/core/result.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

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
        };

        struct location {
            std::filesystem::path project = {};
            std::filesystem::path assets = {};
        };

        [[nodiscard]] std::filesystem::path native(std::string_view name);
        [[nodiscard]] std::string text(const std::filesystem::path &path);
        [[nodiscard]] bool valid_name(std::string_view name);
        [[nodiscard]] bool editable(std::string_view name);
        [[nodiscard]] core::result<std::string> identity(const std::filesystem::path &file, bool folder);
        [[nodiscard]] core::result<std::string> read_document(const location &root, std::string_view name);

        [[nodiscard]] core::result<void> apply(
          undo_payload_store &store,
          const location &root,
          std::span<const transfer> entries,
          std::span<const replacement> documents
        );

        [[nodiscard]] bool pending(const std::filesystem::path &session);
        [[nodiscard]] bool disputed(const std::filesystem::path &session);
        [[nodiscard]] core::result<void> recover(
          const location &root,
          const std::filesystem::path &session,
          bool startup
        );

    }   // namespace moving
}   // namespace conjure::editor
