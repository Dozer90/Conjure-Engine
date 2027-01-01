#pragma once

#include "conjure/editor/editor_command.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/scene/prefab_nested.h"

namespace conjure::editor {

    class editor_context;

    namespace support {

        // A copy added to a document must never lead back to its own source.
        [[nodiscard]] core::status check_draft_child(editor_context &context, const assets::asset_id &inner);

        struct draft_source {
            std::string path = {};
            std::string bytes = {};
            bool fromModel = false;
        };

        [[nodiscard]] core::result<draft_source> read_source(
          const assets::asset_database &database,
          const assets::asset_id &id
        );

        [[nodiscard]] core::result<scene::prefab_draft> recover_prefab_draft(
          editor_context &context,
          const assets::asset_id &id,
          std::string bytes,
          const std::string &path
        );

        [[nodiscard]] core::result<command_outcome> save_as_prefab_draft(
          command_invocation &invocation,
          const scene::scene &source,
          scene::prefab_draft &draft,
          std::string_view wanted
        );

        /// <summary>
        /// Reads the source and its nested prefabs from the project, even when an older version is published.
        /// </summary>
        [[nodiscard]] core::result<scene::prefab_draft> open_prefab_draft(
          editor_context &context,
          const assets::asset_id &id
        );

        /// <summary>
        /// For a project command with MUTATES and ON_DISK. Only the private scene supplies the new values.
        /// On success the draft has the saved baseline and the outcome carries the project history step.
        /// On failure keep the edits and the previous baseline. No-op saves have no history step.
        /// </summary>
        [[nodiscard]] core::result<command_outcome> save_prefab_draft(
          command_invocation &invocation,
          const scene::scene &source,
          scene::prefab_draft &draft
        );
    }
}
