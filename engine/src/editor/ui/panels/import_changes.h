#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"

#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor::ui {

    /// <summary>
    /// The import settings waiting for Apply in Properties. One merge patch per source, in first-edit order.
    /// Undo here affects neither another file nor the editor's command history. Main thread only.
    /// </summary>
    class import_changes final {
        private:
            struct change {
                std::string key = {};
                core::json::document value = {};
            };

            struct file_changes {
                assets::asset_id id = {};
                core::json::document patch = core::json::document::object();
                std::vector<change> history = {};
            };

            std::vector<file_changes> mFiles = {};
            core::json::document mEmpty = core::json::document::object();

        public:
            /// <summary>
            /// Stage one value, or JSON null to leave the setting out of the sidecar. Going back to the stored value
            /// clears that row. The base is the settings object from the sidecar, which can omit any of the defaults.
            /// </summary>
            void edit(
              assets::asset_id id,
              std::string_view key,
              const core::json::document &value,
              const core::json::document &base,
              const core::json::document &defaults
            );

            /// <summary>
            /// Adopt an outside edit. Keep the waiting changes that still differ from the new base.
            /// </summary>
            void rebase(
              assets::asset_id id,
              const core::json::document &base,
              const core::json::document &defaults
            );

            /// <summary>
            /// Take back the last waiting edit of this file. False when the panel has nothing to undo.
            /// </summary>
            [[nodiscard]] bool undo(assets::asset_id id);

            /// <summary>
            /// Forget one file's changes after Apply or Revert.
            /// </summary>
            void revert(assets::asset_id id);

            /// <summary>
            /// Drop all changes when leaving the project.
            /// </summary>
            void clear();

            /// <summary>
            /// The options for asset.import, empty when unchanged. Valid until the next mutation.
            /// </summary>
            [[nodiscard]] const core::json::document &options(assets::asset_id id) const;

            /// <summary>
            /// A snapshot of the files to ask about on close, safe to iterate while applying them.
            /// </summary>
            [[nodiscard]] std::vector<assets::asset_id> pending() const;
    };
}
