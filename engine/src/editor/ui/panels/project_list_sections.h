#pragma once

#include "editor/core/project_lists.h"

#include "conjure/editor/kit/containers.h"

#include <filesystem>
#include <string>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// One private draft for the three movable lists, which two pages show. No references into an editor project
    /// survive a draw. Apply, including Apply on exit, always goes through the settings command.
    class project_list_sections {
        private:
            std::filesystem::path mRoot = {};
            project_lists mBase = {};
            project_lists mDraft = {};
            std::vector<project_lists> mUndo = {};
            std::string mError = {};
            std::string mReview = {};
            usize mPage = 0;
            usize mDragging = 0;
            f64 mGain = 0.0;

            // Of the draw between begin() and end().
            project_lists mShown = {};
            project_lists mNext = {};
            std::string mProblem = {};      // the file's lists can't be read
            bool mRunning = false;

        public:
            /// Every frame a page is drawn: begin(), at most one of the two pages' lists, then end(), which takes the
            /// edit and shows Undo, Revert, and Apply on any page while the draft waits.
            void begin(editor_context &context);
            void draw_layers(kit::property_grid &grid);
            void draw_sound_groups(kit::property_grid &grid);
            void end(editor_context &context, kit::property_grid &grid);
            [[nodiscard]] bool pending() const noexcept;
            [[nodiscard]] std::string question(editor_context &context) const;
            bool undo();
            void discard();
            bool apply(editor_context &context);

        private:
            void record(project_lists next);
            void actions(editor_context &context, kit::property_section &section);
            void draw_objects(kit::property_section &section, const project_lists &shown, project_lists &next);
            void draw_collisions(kit::property_section &section, const project_lists &shown, project_lists &next);
            void draw_pairs(const project_lists &shown, project_lists &next, usize pageSize);
            void draw_groups(kit::property_section &section, const project_lists &shown, project_lists &next);
            [[nodiscard]] std::string impacts(editor_context &context) const;
    };
}
