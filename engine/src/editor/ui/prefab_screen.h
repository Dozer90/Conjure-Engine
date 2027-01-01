#pragma once

#include "conjure/editor/ui/hierarchy_cache.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/ui/property_drawer.h"

#include "conjure/core/uuid.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::renderer {
    struct selection_outline;
}

namespace conjure::editor {
    class editor_context;
    struct prefab_view;
}

namespace conjure::editor::ui {

    inline constexpr std::string_view PREFAB_READ_ONLY = "This prefab is read-only. Choose Back to edit the scene.";

    // In a menu, put the explanation next to the actions it disables.
    [[nodiscard]] bool prefab_menu_notice(const editor_context &context);

    // Both Assets and the Hierarchy use the same import wait and stale-document checks.
    void request_prefab_view(editor_context &context, const core::uuid &id);

    // The docking nodes and the Assets and Console panels stay put. Never give an editing panel
    // the parked scene to draw. Only the foreground document needs a picture, even deep in a stack.
    class prefab_screen {
        private:
            struct page {
                u64 token = 0;
                hierarchy_cache hierarchy = {};
                std::string search = {};
            };

            std::vector<std::unique_ptr<page>> mPages = {};
            viewport_panel mViewport = {};
            property_drawer_registry mDrawers = {};
            std::shared_ptr<const renderer::selection_outline> mOutline = {};
            core::uuid mOpen = {};
            bool mHadPopup = false;
            bool mBack = false;
            bool mDrawn = false;

        public:
            [[nodiscard]] bool begin(editor_context &context);
            void draw(editor_context &context, std::string_view name, kit::panel_shell &shell);
            void finish(editor_context &context);
            void release(editor_context &context);

        private:
            void draw_tree(editor_context &context, prefab_view &view, page &current, kit::panel_shell &shell);
            void draw_inspector(editor_context &context, prefab_view &view);
            void draw_path(const prefab_view &view);
            void draw_scene(editor_context &context, prefab_view &view, hierarchy_cache &cache);
    };

}
