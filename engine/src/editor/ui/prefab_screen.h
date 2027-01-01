#pragma once

#include "editor/ui/scene_picture.h"

#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/hierarchy_cache.h"

#include "conjure/core/uuid.h"

#include <memory>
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

    class prefab_screen {
        private:
            struct page {
                u64 token = 0;
                hierarchy_cache hierarchy = {};
            };

            std::vector<std::unique_ptr<page>> mPages = {};
            scene_picture mPicture;
            std::shared_ptr<const renderer::selection_outline> mOutline = {};
            selection_set mEmpty = {};

        public:
            prefab_screen();
            ~prefab_screen();

        public:
            void draw(editor_context &context);

        private:
            [[nodiscard]] core::uuid draw_tree(prefab_view &view, hierarchy_cache &cache, f32 width);
            void draw_scene(editor_context &context, prefab_view &view, hierarchy_cache &cache);
    };
}
