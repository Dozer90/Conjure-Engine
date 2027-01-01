#pragma once

#include "conjure/editor/editor_command.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/scene/prefab_nested.h"

namespace conjure::editor {

    class editor_context;

    namespace support {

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
