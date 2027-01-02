#pragma once

#include "conjure/core/api.h"
#include "conjure/core/log.h"
#include "conjure/core/uuid.h"

#include <string>
#include <string_view>

namespace conjure::editor {
    class editor_context;

    /// <summary>
    /// Where a Console message leads: an object of the open scene, a file or folder in Assets, or nowhere.
    /// </summary>
    struct message_target {
        core::uuid object = {};                     // the object's scene id
        std::string path = "";                      // the file or folder, from "assets"
        std::string_view missing = {};              // why what it is about cannot be shown; "" if it names nothing

        [[nodiscard]] bool found() const noexcept {
            return !object.is_null() || !path.empty();
        }
    };

    /// <summary>
    /// Finds what a message is about. The subject it was logged with comes first. A message that was passed on as text
    /// (an error, a script's exception) has none: its text names an object as messages do, "entity 2:1 (Sphere)", or a
    /// file by its path. The number is good until the scene is built anew, as Stop does; then the name finds the
    /// object, if only one has it.
    /// </summary>
    [[nodiscard]] CONJURE_API message_target find_message_target(
      editor_context &context,
      std::string_view text,
      const core::log_subject &subject
    );
}
