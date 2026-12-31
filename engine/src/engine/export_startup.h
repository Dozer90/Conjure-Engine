#pragma once

#include "conjure/engine/export.h"

#include "conjure/core/error.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/json/value.h"
#include "conjure/core/process.h"
#include "conjure/core/vfs/native_file_system.h"

#include <atomic>
#include <filesystem>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace conjure::engine {

    /// <summary>
    /// Why the game stopped: the last line the player wrote about itself, without its own name in front, or the exit
    /// code when it wrote none.
    /// </summary>
    [[nodiscard]] std::string startup_failure(std::string_view text, i32 code);

    // A fresh report file belongs to this one attempt. Only new milestones buy time.
    struct startup_watch {
        u64 progress = 0;
        f64 last = 0.0;
        bool waitingForFile = false;

        void held(f64 seconds) noexcept;
        void launched(f64 seconds) noexcept;
        [[nodiscard]] core::error timeout() const;
        void observe(core::json::value update, f64 seconds, export_startup_check &check);
        [[nodiscard]] bool expired(f64 seconds) const noexcept;
        [[nodiscard]] bool confirms(core::json::value report, bool scene, bool scripts) const;
    };

    // The last pre-swap check includes added files, empty directories, and replacements.
    struct startup_files {
        std::map<std::filesystem::path, std::optional<core::vfs::native_file_identity>> entries = {};
        bool complete = false;

        [[nodiscard]] core::status record(const std::filesystem::path &stage, bool destination = false);
        [[nodiscard]] core::status verify(
          const std::filesystem::path &stage,
          bool destination = false
        ) const;
    };

    struct startup_game {
        std::filesystem::path project = {};
        std::filesystem::path program = {};
        std::string identity = {};
        bool hasScene = false;
        bool scripting = false;
    };

    [[nodiscard]] core::process_desc startup_command(
      const startup_game &game,
      const std::filesystem::path &scratch
    );

    // Failure to remove a temporary profile is independent of the evidence from the game.
    struct startup_outcome {
        export_startup_check check = {};
        std::string warning = {};

        void complete(
          const core::status &checked,
          const std::filesystem::path &scratch,
          const core::status &removed
        );
    };

    // The worker owns every launch input. The exporter reads only the two flags until join().
    class export_startup {
        private:
            std::atomic<bool> mWaiting = false;
            std::atomic<bool> mDone = false;
            startup_outcome mResult = {};
            startup_game mGame = {};
            startup_files mFiles = {};
            core::jobs::dedicated_thread mThread;

        public:
            explicit export_startup(startup_game game);
            ~export_startup() = default;

        public:
            [[nodiscard]] bool waiting() const noexcept;
            [[nodiscard]] bool finished() const noexcept;
            void finish(bool cancel, export_report &report);
            [[nodiscard]] core::status verify(bool keptFailure) const;

        private:
            void run(std::stop_token stop);
            [[nodiscard]] core::status launch(std::stop_token stop, const std::filesystem::path &scratch);
    };
}
