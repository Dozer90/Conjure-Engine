#pragma once

#include "conjure/editor/example_packs.h"
#include "conjure/editor/kit/layout.h"

#include "conjure/core/types.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {
    class recent_icons;

    // The start screen's list. Only the service owns the transfer and the installed state. The screen
    // may disappear, for instance when a recent project opens, without interrupting a download.
    class example_projects final {
        private:
            struct card {
                std::string id = {};
                std::filesystem::path picture = {};
                std::string path = {};    // UTF-8 for the start screen's picture cache
                example_state state = example_state::AVAILABLE;
                u64 bytes = 0;
                std::string size = {};
                std::string problem = {};
            };

            std::vector<card> mCards = {};

        public:
            /// <summary>
            /// Draws the service's current snapshot. Returns the requested New Project template ID,
            /// empty unless an installed example was chosen. It stays valid until the next draw.
            /// </summary>
            [[nodiscard]] std::string_view draw(
              editor_context &context,
              example_packs &service,
              recent_icons &pictures,
              const kit::rect &area
            );
    };
}
