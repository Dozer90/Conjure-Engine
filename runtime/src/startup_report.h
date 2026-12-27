#pragma once

#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/application_desc.h"

#include <filesystem>
#include <memory>
#include <string>

namespace conjure::core {
    class log_sink;
}

namespace conjure::runtime {

    // A scanner or the supervisor may still have the previous milestone open. Only the
    // final report needs to wait. Match the engine's flush window for a held file.
    template <typename Publish>
    [[nodiscard]] core::status finish_startup_report(core::clock &clock, Publish publish) {
        constexpr int ATTEMPTS = 41;
        for (int attempt = 1;; ++attempt) {
            auto written = publish();
            if (written.has_value() || !written.get_error().is(core::error_code::IO_FAILURE) || attempt == ATTEMPTS) {
                return written;
            }
            clock.sleep_until(clock.now_seconds() + 0.05);
        }
    }

    /// <summary>
    /// A single headless run. Only the application thread writes the progress file. The log sink
    /// also receives worker messages, so the first managed fault has its own synchronised lifetime.
    /// </summary>
    class startup_report {
        private:
            struct fault;

            std::filesystem::path mFile = {};
            std::shared_ptr<fault> mFault = {};
            std::shared_ptr<core::log_sink> mSink = {};
            core::stopwatch mSinceWrite = {};
            std::string mScene = "pending";
            std::string mScripts = "pending";
            std::string mFailure = {};
            u64 mProgress = 0;
            u64 mFrames = 0;

        public:
            startup_report();
            ~startup_report();
            startup_report(const startup_report &) = delete;
            startup_report &operator=(const startup_report &) = delete;

        public:
            /// <summary>Begins reporting before initialise(). The application borrows this object.</summary>
            [[nodiscard]] core::status attach(const std::filesystem::path &file, engine::application_desc &desc);

            /// <summary>Confirms startup only after all 60 frames and a clean shutdown.</summary>
            [[nodiscard]] core::status finish();

        private:
            void advance(const engine::engine_context &context, engine::application_progress stage);
            void inspect_scripts(const engine::engine_context &context);
            [[nodiscard]] core::status publish(bool complete);
    };
}
