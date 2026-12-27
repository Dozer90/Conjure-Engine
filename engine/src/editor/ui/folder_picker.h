#pragma once

#include "editor/ui/panels/asset_folders.h"

#include "conjure/editor/kit/popups.h"

#include <set>
#include <span>
#include <string>
#include <string_view>

namespace conjure::editor::ui::support {

    enum class new_item : u8 {
        FOLDER,
        MATERIAL,
        SCRIPT,
        PREFAB,
        SCENE
    };

    // The popup and Locate both search full names. A row index is never an identity between frames.
    struct prompt_tree {
        std::string query = {};
        std::set<std::string, std::less<>> collapsed = {};

        /// Returns false when no script can be picked. The result indexes the original list, even after filtering.
        [[nodiscard]] bool scripts(std::span<const std::string> classes, usize &selected, bool appearing);
    };

    /// The Location field of a prompt. Keeps a project-relative folder, including "" for the assets root.
    class folder_picker final {
        private:
            asset_folder_list mFolders = {};
            prompt_tree mTree = {};
            std::string mPath = {};
            std::string mExclude = {};
            std::string mCursor = {};
            std::string mNewName = {};
            std::string mNewError = {};
            std::string mLastReason = {};
            bool mCreating = false;
            bool mFocusNew = false;
            bool mChosen = false;
            bool mDefaultMissing = false;
            bool mTouched = false;
            bool mInvalid = false;

            [[nodiscard]] bool popup(editor_context &context, std::string_view browser, bool opening);
            [[nodiscard]] bool create_folder(editor_context &context);
            [[nodiscard]] bool available(editor_context &context);

        public:
            /// Only a conventional starting folder (e.g. scripts) may be created with the first file there.
            void reset(editor_context &context, std::string_view folder, bool allowMissing = false);

            [[nodiscard]] const std::string &folder() const noexcept {
                return mPath;
            }

            [[nodiscard]] bool chosen() const noexcept {
                return mChosen;
            }

            [[nodiscard]] std::string child(std::string_view leaf) const;

            /// Draw Location alone for imports, or Name and Location together. Return whether the form may submit.
            [[nodiscard]] bool destination(
              editor_context &context, const kit::rect &anchor, std::string_view browser,
              std::string_view exclude, bool opening
            );
            [[nodiscard]] bool draw(
              editor_context &context,
              kit::modal_dialog &dialog,
              std::string_view browser,
              std::string &problem
            );
            [[nodiscard]] bool named(
              editor_context &context,
              kit::modal_dialog &dialog,
              std::string_view browser,
              new_item item,
              std::string &name,
              std::string &problem,
              bool waiting = false
            );
    };

}   // namespace conjure::editor::ui::support
