#pragma once

#include "conjure/core/clock.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The log file of an export: <project>/.conjure/logs/export.log, and beside it export_previous.log, the one of the
// export before. The folder is Conjure's own: neither the Assets panel nor an exported game has it. The file is a help
// only. One that can't be written is a warning in the log, and the export goes on. So does a second export of the
// project from another editor, which gets no file: the first one keeps export.lock beside its own.

namespace conjure::editor {

    /// <summary>
    /// The title of a step that project.export tells of, as a person reads it. Steps that belong together share one.
    /// Empty for what is no step, such as "done".
    /// </summary>
    [[nodiscard]] std::string_view export_step_title(std::string_view step) noexcept;

    /// <summary>
    /// Collects what is logged from its creation until end(), on any thread, and writes it to the file each time a step
    /// begins. A warning that comes again, however it got here, stands there once. Main thread only.
    /// </summary>
    class export_log {
        private:
            class collector;

            std::shared_ptr<collector> mCollector = nullptr;    // null once the export has ended
            std::vector<std::string_view> mSteps = {};
            core::file_lock mLock = {};                         // from open() to end()
            std::filesystem::path mFile = {};
            std::string mProblem = "";
            std::string_view mTitle = {};                       // of the step that runs; empty: none
            core::stopwatch mWatch = {};

        public:
            /// <summary>
            /// 'steps' are those with work in this project. Nothing is said about the others.
            /// </summary>
            explicit export_log(std::vector<std::string_view> steps);
            ~export_log();

            export_log(const export_log &) = delete;
            export_log &operator=(const export_log &) = delete;
            export_log(export_log &&) = delete;
            export_log &operator=(export_log &&) = delete;

        public:
            /// <summary>
            /// Makes the file in the project at 'root', the export's 'details' at its start. An export that is refused
            /// never gets here, and leaves the files of the earlier ones alone.
            /// </summary>
            void open(const std::filesystem::path &root, std::string_view details);

            /// <summary>
            /// 'step' runs now, and the one before it has ended. "done" only ends the last one.
            /// </summary>
            void begin_step(std::string_view step);

            /// <summary>
            /// The step that runs did not get to its end: 'how' is "failed" or "stopped".
            /// </summary>
            void stop_step(core::log_level level, std::string_view how);

            /// <summary>
            /// A line of the export's own.
            /// </summary>
            void write(core::log_level level, std::string_view text);

            /// <summary>
            /// The last line of the file. Nothing is collected after it.
            /// </summary>
            void end(core::log_level level, std::string_view result);

            /// <summary>
            /// The file, empty before open() and for an export that has none.
            /// </summary>
            [[nodiscard]] const std::filesystem::path &file() const noexcept {
                return mFile;
            }

            /// <summary>
            /// Why the file could not be written, empty when nothing went wrong.
            /// </summary>
            [[nodiscard]] const std::string &problem() const noexcept {
                return mProblem;
            }

        private:
            /// <summary>
            /// Makes the folder and takes the lock.
            /// </summary>
            [[nodiscard]] core::result<void> prepare(
              const std::filesystem::path &root,
              const std::filesystem::path &folder
            );

            void save();
            void give_up(std::string_view problem);
    };
}
