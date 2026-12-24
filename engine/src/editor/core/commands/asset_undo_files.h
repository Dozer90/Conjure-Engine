#pragma once

#include "editor/core/undo_payload_store.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"

#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// The undo files (undo_payload_store.h) that the asset commands name in their arguments (F756). Only history passes
// such arguments: a payload belongs to one undo step, and another request that moved its file away would break it.
//
//   asset.restore {contentFile}   the payload whose file goes to args.path
//   asset.restore {keepFile}      the payload that gets the file which is at args.path before
//   asset.delete {keepFiles}      {"<uuid>": "<payload>"}: the payloads that get the deleted sources

namespace conjure::editor {

    class editor_context;
}

namespace conjure::editor::support {

    /// <summary>
    /// The payload an argument names. IO_ERROR, naming the asset at 'path', when no request holds one of that name.
    /// </summary>
    [[nodiscard]] core::result<std::shared_ptr<undo_payload>> undo_file(
      editor_context &context,
      std::string_view name,
      std::string_view path
    );

    /// <summary>
    /// Whether 'payload' has its file. IO_ERROR naming the asset otherwise; 'outRetry' says whether another try may
    /// find it, because the undo folder cannot be reached now. A file that another program changed is moved to the
    /// recovered folder: undo cannot use it any more.
    /// </summary>
    [[nodiscard]] core::result<void> check_undo_file(editor_context &context, undo_payload &payload, bool &outRetry);

    /// <summary>
    /// Moves the sources of a deletion into the payloads expected for them. One that cannot be kept refuses the
    /// deletion, except that a file only a redo needs is let go with a WARN unless 'needsAll'.
    /// </summary>
    class undo_file_keeper final : public assets::deleted_source_keeper {
        private:
            undo_payload_store *mStore = nullptr;
            std::vector<std::pair<assets::asset_id, std::shared_ptr<undo_payload>>> mPayloads = {};
            std::optional<core::error> mFailure = std::nullopt;
            bool mNeedsAll = false;
            bool mUndoFailed = false;

        public:
            undo_file_keeper(editor_context &context, bool needsAll);

        public:
            /// <summary>
            /// Adds the payloads that args.keepFiles of an asset.delete names. INVALID_ARGS for anything but an object
            /// of uuids and names.
            /// </summary>
            [[nodiscard]] core::result<void> expect_named(editor_context &context, const core::json::value &keepFiles);

            void expect(const assets::asset_id &id, std::shared_ptr<undo_payload> payload);

            [[nodiscard]] bool empty() const noexcept {
                return mPayloads.empty();
            }

            /// <summary>
            /// The payload expected for the source of 'id'; null when it is not kept in a file.
            /// </summary>
            [[nodiscard]] std::shared_ptr<undo_payload> payload_of(const assets::asset_id &id) const;

            /// <summary>
            /// args.keepFiles for the payloads expected.
            /// </summary>
            [[nodiscard]] core::json::document named() const;

            [[nodiscard]] std::vector<std::shared_ptr<undo_payload>> payloads() const;

            /// <summary>
            /// Why a source refused the deletion; std::nullopt while none did.
            /// </summary>
            [[nodiscard]] const std::optional<core::error> &failure() const noexcept {
                return mFailure;
            }

            /// <summary>
            /// Whether that source is one an undo needs.
            /// </summary>
            [[nodiscard]] bool undo_failed() const noexcept {
                return mUndoFailed;
            }

            [[nodiscard]] core::result<bool> keep(
              const assets::asset_id &id,
              core::vfs::file_system &files,
              std::string_view path
            ) override;

            [[nodiscard]] core::result<void> give_back(
              const assets::asset_id &id,
              core::vfs::file_system &files,
              std::string_view path
            ) override;
    };
}
