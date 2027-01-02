#pragma once

#include "editor/core/prefab_changes.h"
#include "editor/ui/ui_common.h"

#include "conjure/core/event.h"
#include "conjure/core/uuid.h"

#include <memory>
#include <string>
#include <vector>

namespace conjure::editor::kit {
    class modal_dialog;
}

namespace conjure::editor::ui {
    // The controller is local to one Inspector. Choosing a different root here never
    // changes the selection, or any scene or prefab state.
    class copy_changes_window {
        private:
            struct choice {
                core::uuid guid = {};
                std::string name = {};
            };

            struct cell_row {
                usize source = 0;
                bool continuation = false;
                std::string before = {};
                std::string after = {};
                std::string heading = {};
            };

            std::vector<choice> mChoices = {};
            usize mIndex = 0;
            changes::comparison mShown = {};
            std::string mPlace = {};            // where the prefab's file is, as a person says it: "assets/..."
            std::string mProblem = {};
            std::string mRefusal = {};
            std::string mApplied = {};
            support::tracked_command mCommand = {};
            u64 mEpoch = 0;
            bool mApplyAll = false;
            std::string mExpanded = {};
            std::vector<cell_row> mRows = {};
            f32 mWidth = 0.0f;
            f32 mScale = 0.0f;
            u64 mFonts = 0;
            u64 mRevision = 0;
            core::uuid mDocument = {};
            u64 mDatabase = 0;
            u64 mVersion = 0;
            std::weak_ptr<const scene::scene_text> mText = {};
            core::event_subscription mSelection = {};
            bool mOpening = true;
            bool mChanged = true;

        public:
            // Returns false on Close, Escape or when the document goes away.
            [[nodiscard]] bool draw(editor_context &context);

        private:
            void read_selection(editor_context &context);
            void refresh(editor_context &context);
            void header(editor_context &context, kit::modal_dialog &dialog);
            void lay_out(f32 width);
            void table(bool enabled, const changes::line *&picked, bool &apply);
            void perform(editor_context &context, bool apply, const changes::line *only);
    };
}
