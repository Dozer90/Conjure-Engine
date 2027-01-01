#pragma once

#include "conjure/core/file_lock.h"
#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor {

    class editor_context;
    struct prefab_view;

    // One writer per interactive project session. The job owns bytes, never a live scene.
    class scene_autosave {
        public:
            struct recovery {
                bool prefab = false;
                std::string name = "";
                std::string path = "";
                std::string time = "";
                std::string sourceHash = "";
                std::string asset = "";
                std::string metaHash = "";
                u64 size = 0;               // of the scene alone, in bytes
                u64 format = 0;             // the format version of the scene's text, 0 when it is not known

                [[nodiscard]] std::string local_time() const;
            };

        private:
            struct slot {
                recovery details = {};
                std::filesystem::path file = {};
                core::file_lock lock = {};
                std::string checksum = {};
            };

            struct write_result {
                std::string error = "";
                std::string checksum = "";
            };

            std::filesystem::path mProject = {};
            std::filesystem::path mFolder = {};
            std::string mProjectFile = "";
            std::string mComputer = "";
            slot mActive = {};
            std::map<u64, std::unique_ptr<scene_autosave>> mDrafts = {};
            std::vector<slot> mOffers = {};
            std::shared_ptr<write_result> mWrite = {};
            core::jobs::job_handle mHandle = {};
            std::string mSourceHash = "";
            std::string mOriginal = "";
            std::string mCapturedPath = "";
            u64 mCaptured = 0;
            f64 mDue = 0.0;
            u64 mFirstScene = 0;        // the scene generation the project opened with
            u64 mFirstEdits = 0;        // and its edits
            bool mScheduled = false;
            bool mDragging = false;
            bool mWarned = false;
            bool mRecovered = false;

        public:
            explicit scene_autosave(editor_context &context);
            ~scene_autosave();

            scene_autosave(const scene_autosave &) = delete;
            scene_autosave &operator=(const scene_autosave &) = delete;

        public:
            static void begin(editor_context &context);
            [[nodiscard]] static scene_autosave *get(editor_context &context);
            [[nodiscard]] static std::unique_ptr<scene_autosave> detach(editor_context &context);

            /// <summary>
            /// The file the open scene now belongs to, which scripts read as Scene.ActivePath. Its record keeps the
            /// name it was loaded from until then. Only while editing. A new scene has no record.
            /// </summary>
            static void set_loaded_path(editor_context &context, const std::string &path);

            /// <summary>
            /// A command has rewritten a scene's file itself, as a deletion that puts another asset in its place does.
            /// For the open scene's file that is no change from outside, so a recovered scene can still be saved to it.
            /// </summary>
            void source_rewritten(std::string_view path, std::string_view before, std::string_view after);

            /// <summary>
            /// The open scene's file has the name 'path' now: it was moved or renamed, or a save gave it another.
            /// </summary>
            void source_moved(const std::string &path);

            void tick(editor_context &context, bool beforePlay = false);
            void reset_scene(editor_context &context);
            void retire();
            void retire_draft(editor_context &context, u64 token);

            /// <summary>
            /// The open scene is as its file has it again, as after an Undo back to the last Save. Removes its copy and
            /// stops a planned one. What the copies say about the scene's file stays for the next one.
            /// </summary>
            void drop_copy();

            void set_dragging(bool dragging) noexcept {
                mDragging = dragging;
            }

            [[nodiscard]] bool recovered() const noexcept {
                return mRecovered;
            }

            [[nodiscard]] core::result<void> save_recovered(editor_context &context, std::string &path);

            [[nodiscard]] const recovery *offer() const noexcept {
                return mOffers.empty() ? nullptr : &mOffers.back().details;
            }

            /// <summary>
            /// True while the scene is the one the project opened with and nobody has edited it. A copy may take its
            /// place without asking first.
            /// </summary>
            [[nodiscard]] bool untouched(const editor_context &context) const noexcept;

            [[nodiscard]] core::result<void> open_copy(editor_context &context);
            [[nodiscard]] core::result<void> discard_copy();

            /// <summary>
            /// Saves the waiting copy as a new scene, whose file and .meta must not exist yet, and removes the copy.
            /// The open scene and its Undo history stay as they are. 'path' becomes the spelling on disk.
            /// </summary>
            [[nodiscard]] core::result<void> save_copy(editor_context &context, std::string &path);

            /// <summary>
            /// How large a copy's scene is, and how far from its saved file: "48.2 KB, 310 bytes less than the saved
            /// file". The saved one counts as Save would write it now if it is the open scene. If it isn't, its file
            /// counts without line breaks and spaces, and may lack fields that are newer than it is. A scene without
            /// a saved file has only its own size.
            /// </summary>
            [[nodiscard]] static std::string size_text(editor_context &context, const recovery &copy);

            /// <summary>
            /// The saved file the open recovered scene was made from; empty for a scene that never had one.
            /// </summary>
            [[nodiscard]] const std::string &original() const noexcept {
                return mOriginal;
            }

            /// <summary>
            /// Leaves the waiting copy on disk. It is offered again the next time the project opens.
            /// </summary>
            void later();

            /// <summary>
            /// The reason, in words for a person, why the open scene can't give way to another one right now.
            /// </summary>
            [[nodiscard]] static core::result<void> can_replace_scene(editor_context &context);

            /// <summary>
            /// later() for the copy that is open. The copy is made to hold the scene as it is now, then 'openSaved'
            /// puts the saved scene in its place. When either fails, the recovered scene stays open with its copy. A
            /// scene that was saved meanwhile needs no copy and gets none.
            /// </summary>
            [[nodiscard]] core::result<void> leave_copy(
              editor_context &context, const std::function<core::result<void>()> &openSaved
            );

        private:
            scene_autosave() = default;
            [[nodiscard]] scene_autosave &writer_for(u64 token);
            void tick_drafts(editor_context &context);
            [[nodiscard]] core::result<void> capture_draft(editor_context &context, const prefab_view &view);
            [[nodiscard]] core::result<void> recover_draft(editor_context &context);
            [[nodiscard]] core::result<void> store(
              editor_context &context,
              std::string metadata,
              std::string bytes,
              u64 revision,
              const std::string &path
            );
            void discover();
            void finish(editor_context &context);
            void warn(std::string_view problem);
            // Whether the last copy was made of the scene as it is now. Its file may be gone since.
            [[nodiscard]] bool captured(const editor_context &context) const noexcept;
            [[nodiscard]] core::result<void> capture(editor_context &context);
            [[nodiscard]] core::result<void> remove(slot &record);
    };

}   // namespace conjure::editor
