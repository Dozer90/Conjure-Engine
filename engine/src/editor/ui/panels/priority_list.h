#pragma once

#include "editor/ui/panels/priority_order.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/core/json/document.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/property_drawer.h"

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace conjure::editor::ui::priorities {

    struct cell {
        std::string pointer = {};
        std::string path = {};
        const core::reflect::field_info *field = nullptr;
        core::json::document value = {};
        std::vector<std::string> labels = {};
        std::vector<std::string_view> names = {};
        bool changed = false;
    };

    struct row_fields {
        cell rank = {};
        cell value = {};
        cell tick = {};
    };

    // These use the Inspector's Play rules, including the combined status of a volume's tick and value.
    [[nodiscard]] kit::pin_state field_pin(
      editor_context &context,
      const entry &item,
      const cell &value,
      const cell *tick,
      bool toggle
    );

    class priority_list final : public editor_panel {
        private:
            const property_drawer_registry &mDrawers;
            group mGroup = group::POST;
            usize mSetting = 1;
            order_list mOrder = {};
            scene_moment mMoment = {};
            std::unordered_map<usize, row_fields> mFields = {};
            property_draw_context mDraw = {};   // kept: a new one's strings allocate with MSVC's debug iterators
            std::optional<persist_entry> mTarget = {};
            core::uuid mFollow = {};
            kind mKind = {};
            u32 mReveal = 0;
            u64 mHoldThrough = 0;
            bool mEditing = false;
            bool mNewGroup = true;

        public:
            explicit priority_list(const property_drawer_registry &drawers);
            ~priority_list() override;

        public:
            /// <summary>Opened on an Inspector field, with that entity in view.</summary>
            void show(std::string_view type, core::uuid entity);

            /// <summary>A double click or Enter asks the workspace to bring the Inspector forward.</summary>
            [[nodiscard]] std::optional<persist_entry> take_target();

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;
            void decorate(editor_context &context, kit::panel_shell &shell) override;

        private:
            void controls(editor_context &context);
            void draw_row(editor_context &context, kit::table_view &table, usize index);
            void select(editor_context &context, const entry &item, bool inspect);
    };
}

#endif
