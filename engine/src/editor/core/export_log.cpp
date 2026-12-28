#include "editor/core/export_log.h"

#include "editor/core/undo_payload_store.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/export.h"
#include "core/foundation/local_time.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <mutex>
#include <set>
#include <span>
#include <system_error>
#include <thread>
#include <utility>

namespace conjure::editor {

    namespace {
        constexpr std::string_view EXPORT_LOG_FOLDER = ".conjure/logs";
        constexpr std::string_view EXPORT_LOG_FILE = "export.log";
        constexpr std::string_view EARLIER_EXPORT_LOG_FILE = "export_previous.log";
        constexpr std::string_view EXPORT_LOG_LOCK = "export.lock";
        constexpr std::string_view EXPORT_LOG_CATEGORY = "export";

        [[nodiscard]] std::string local_date_and_time() {
            std::tm local = {};
            if (!core::detail::local_time_of(std::time(nullptr), local)) {
                return "unknown";
            }
            return std::format(
              "{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
              local.tm_year + 1900,
              local.tm_mon + 1,
              local.tm_mday,
              local.tm_hour,
              local.tm_min,
              local.tm_sec
            );
        }
    }

    std::string_view export_step_title(std::string_view step) noexcept {
        struct titled_step {
            std::string_view step = {};
            std::string_view title = {};
        };
        constexpr auto &NAMES = engine::export_pipeline::STEP_NAMES;
        constexpr std::array TITLES = {
            titled_step{IMPORT_EXPORT_STEP, "Prepare Assets"},
            titled_step{NAMES[0], "Build C++ Add-On"},
            titled_step{NAMES[1], "Prepare Assets"},
            titled_step{NAMES[2], "Build Scripts"},
            titled_step{NAMES[3], "Copy the Player"},
            titled_step{NAMES[4], "Copy the Player"},
            titled_step{NAMES[5], "Export Files"},
            titled_step{"check_startup", "Final Checks"},
        };
        const auto found = std::ranges::find(TITLES, step, &titled_step::step);
        return found == TITLES.end() ? std::string_view() : found->title;
    }

    /*-----------------------------------------------------------------------*/
    // The lines that are not in the file yet

    class export_log::collector final : public core::log_sink {
        private:
            std::mutex mMutex = {};
            std::string mText = "";
            std::set<std::string, std::less<>> mWarnings = {};

        public:
            void write(const core::log_message &message) override {
                const std::scoped_lock lock(mMutex);
                if (message.level == core::log_level::WARN) {
                    // The export names a warning of the assets again, and the end of an export names them all.
                    constexpr std::string_view PREFIX = "export: ";
                    std::string_view warning = message.text;
                    if (warning.starts_with(PREFIX)) {
                        warning.remove_prefix(PREFIX.size());
                    }
                    if (!mWarnings.emplace(warning).second) {
                        return;
                    }
                }
                // Each line of a message is a line of its own in the file, with the time and the level.
                std::string_view rest = message.text;
                bool more = true;
                while (more) {
                    const usize end = rest.find('\n');
                    more = end != std::string_view::npos;
                    core::log_message line = message;
                    line.text = rest.substr(0, end);
                    mText += core::format_log_line(line);
                    mText += '\n';
                    rest.remove_prefix(more ? end + 1 : rest.size());
                }
            }

            [[nodiscard]] std::string take() {
                const std::scoped_lock lock(mMutex);
                return std::exchange(mText, std::string());
            }
    };

    /*-----------------------------------------------------------------------*/
    // The file

    export_log::export_log(std::vector<std::string_view> steps) :
        mCollector(std::make_shared<collector>()),
        mSteps(std::move(steps)) {
        core::log::add_sink(mCollector);
    }

    export_log::~export_log() {
        core::log::remove_sink(mCollector);
        (void) mLock.release_and_remove();
    }

    core::result<void> export_log::prepare(
      const std::filesystem::path &root,
      const std::filesystem::path &folder
    ) {
        // With the .gitignore that keeps what is in it out of the game's repository.
        CONJURE_TRY(make_state_folder(root));
        const core::result<void> made = core::vfs::create_native_directory(folder);
        if (!made.has_value() && !made.get_error().is(core::error_code::ALREADY_EXISTS)) {
            return made;
        }
        auto lock = core::file_lock::try_acquire(folder / EXPORT_LOG_LOCK, core::file_lock_open::CREATE);
        if (!lock.has_value()) {
            // A volume without file locks still gets its log file, as the add-ons are built there too.
            if (lock.get_error().generic_code() == core::error_code::UNSUPPORTED) {
                return core::result<void>::success();
            }
            return lock.get_error();
        }
        mLock = std::move(lock).value();
        if (!mLock.held()) {
            return core::error(core::error_code::ALREADY_EXISTS, "Another export of this project uses it.");
        }
        return core::result<void>::success();
    }

    void export_log::open(const std::filesystem::path &root, std::string_view details) {
        const std::filesystem::path folder = root / EXPORT_LOG_FOLDER;
        if (const core::result<void> ready = prepare(root, folder); !ready.has_value()) {
            give_up(ready.get_error().message());
            return;
        }
        mFile = folder / EXPORT_LOG_FILE;
        // Without an earlier file there is nothing to keep. One that can't be moved is replaced below.
        std::error_code ignored = {};
        std::filesystem::rename(
          core::native_path(mFile),
          core::native_path(folder / EARLIER_EXPORT_LOG_FILE),
          ignored
        );
        const std::string start = std::format(
          "Conjure Export Log\nTime: {}\nEngine Version: {}\n{}\n",
          local_date_and_time(),
          engine::engine_release_version_string(),
          details
        );
        const core::result<void> made = core::vfs::write_native_file_atomic(mFile, std::as_bytes(std::span(start)));
        if (!made.has_value()) {
            give_up(made.get_error().message());
            return;
        }
        save();
    }

    void export_log::begin_step(std::string_view step) {
        const auto title = export_step_title(step);
        const bool pipelineStep = std::ranges::find(engine::export_pipeline::STEP_NAMES, step) !=
          engine::export_pipeline::STEP_NAMES.end();
        const bool idle = pipelineStep && std::ranges::find(mSteps, step) == mSteps.end();
        if (idle || title == mTitle) {
            return;
        }
        if (!mTitle.empty()) {
            write(core::log_level::INFO, std::format("{}: {:.1f} s", mTitle, mWatch.elapsed_seconds()));
        }
        mTitle = title;
        mWatch.restart();
        if (!mTitle.empty()) {
            write(core::log_level::INFO, mTitle);
        }
        // Should the editor die now, the file names the step that ran.
        save();
    }

    void export_log::stop_step(core::log_level level, std::string_view how) {
        if (!mTitle.empty()) {
            write(level, std::format("{} {} after {:.1f} s", mTitle, how, mWatch.elapsed_seconds()));
            mTitle = {};
        }
    }

    void export_log::write(core::log_level level, std::string_view text) {
        if (mCollector != nullptr) {
            mCollector->write({
              .level = level,
              .category = EXPORT_LOG_CATEGORY,
              .text = text,
              .timestamp = std::chrono::system_clock::now(),
              .threadId = std::this_thread::get_id()
            });
        }
    }

    void export_log::end(core::log_level level, std::string_view result) {
        write(level, result);
        save();
        core::log::remove_sink(mCollector);
        mCollector.reset();
        (void) mLock.release_and_remove();
    }

    void export_log::save() {
        if (mCollector == nullptr || mFile.empty() || !mProblem.empty()) {
            return;
        }
        const std::string text = mCollector->take();
        std::ofstream stream(core::native_path(mFile), std::ios::binary | std::ios::app);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();
        if (stream.fail()) {
            give_up("The file can't be opened, or the disk is full.");
        }
    }

    void export_log::give_up(std::string_view problem) {
        mProblem = problem;
        // Nothing takes the lines any more.
        core::log::remove_sink(mCollector);
        mCollector.reset();
        CONJURE_LOG_WARN(LOG_EDITOR, "the log file of the export could not be written: {}", mProblem);
    }
}
