#pragma once

#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    // An open picker owns a snapshot of file identities, never a rule to include future files.
    class include_files final {
        private:
            struct item {
                std::string path = {};
                core::uuid id = {};             // null for a folder
                std::string_view icon = {};     // from the tile catalogue
                usize depth = 0;
                usize end = 0;                  // one past this branch, including nested files
                usize files = 0;
                usize chosen = 0;
                bool folded = false;
                bool matches = false;
            };

            std::filesystem::path mProject = {};
            std::vector<std::string> mOriginal = {};
            std::vector<item> mItems = {};
            std::vector<usize> mVisible = {};
            std::string mSearch = {};
            std::string mHint = {};
            std::string mProblem = {};
            std::string mFeedback = {};
            usize mSelected = 0;
            bool mOpening = false;

        public:
            void request(editor_context &context, std::string_view type = {}, std::string_view prefix = {});
            bool draw(editor_context &context);
            [[nodiscard]] std::string_view feedback(const editor_context &context) const;

        private:
            void filter();
            void select(usize index);
            void draw_tree();
            [[nodiscard]] std::string count() const;
            bool save(editor_context &context);
    };
}
