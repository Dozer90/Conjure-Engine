#include "startup_report.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_context.h"
#include "conjure/scene/scene_manager.h"

#if defined(CONJURE_RUNTIME_WITH_BINDINGS) && CONJURE_RUNTIME_WITH_BINDINGS
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <format>
#include <mutex>
#include <span>
#include <string_view>

using namespace conjure;
using namespace conjure::runtime;

struct startup_report::fault {
    std::mutex mutex = {};
    std::string message = {};
};

startup_report::startup_report() = default;

startup_report::~startup_report() {
    if (mSink != nullptr) {
        core::log::remove_sink(mSink);
    }
}

core::status startup_report::attach(const std::filesystem::path &file, engine::application_desc &desc) {
    const auto kind = core::vfs::native_kind_of(file);
    if (kind.has_value() || kind.get_error().generic_code() != core::error_code::NOT_FOUND) {
        return core::error(core::error_code::IO_FAILURE, "startup report needs a new file");
    }
    mFile = file;
    CONJURE_TRY(publish(false));
    // Guard.Report logs the first OnStart exception. STARTED means attempted, and FAULTED
    // alone would miss it because most callbacks are disabled only on their third fault.
    mFault = std::make_shared<fault>();
    mSink = std::make_shared<core::callback_log_sink>([first = mFault](const core::log_message &message) {
        const bool exception = message.level >= core::log_level::ERR
          && message.text.find(" threw: ") != std::string_view::npos;
        const bool rejected = message.level == core::log_level::WARN && message.text.starts_with("run_phase(");
        if (message.category == "scripting" && (exception || rejected)) {
            const std::scoped_lock lock(first->mutex);
            if (first->message.empty()) {
                first->message = message.text.substr(0, message.text.find('\n'));
            }
        }
    });
    core::log::add_sink(mSink);
    desc.progress = [this](const engine::engine_context &context, engine::application_progress stage) {
        advance(context, stage);
    };
    return core::status::success();
}

void startup_report::advance(const engine::engine_context &context, engine::application_progress stage) {
    ++mProgress;
    if (stage == engine::application_progress::READY) {
        if (context.config->startupSceneOverride.empty()) {
            mScene = "none";
        } else if (context.scenes != nullptr && !context.scenes->loaded_scenes().empty()) {
            mScene = "loaded";
        } else {
            mFailure = "The configured startup scene did not load.";
        }
    } else if (stage == engine::application_progress::FRAME) {
        ++mFrames;
        if (mFrames == 1 || mFrames == 60) {
            inspect_scripts(context);
        }
    }
    // Fast runs can finish before the parent polls. Coalesce writes, never signal a busy
    // timer as progress. A temporarily locked file is retried at the next milestone.
    if (mSinceWrite.elapsed_seconds() >= 0.10) {
        CONJURE_UNUSED(publish(false));
        mSinceWrite.start();
    }
}

void startup_report::inspect_scripts(const engine::engine_context &context) {
    if (!context.config->scripting.enabled) {
        mScripts = "disabled";
        return;
    }
    if (!mFailure.empty()) {
        return;
    }
#if defined(CONJURE_RUNTIME_WITH_BINDINGS) && CONJURE_RUNTIME_WITH_BINDINGS
    auto *scripts = context.scripting;
    if (scripts == nullptr || scripts->backend() != scripting::script_backend::DOTNET
        || scripts->status() != scripting::script_host_status::READY) {
        mFailure = "The .NET script host did not start.";
        return;
    }
    if (!context.config->scripting.gameAssembly.empty() && !scripts->is_assembly_loaded()) {
        mFailure = "The game's script assembly did not load.";
        return;
    }
    if (scripts->stats().dispatchedStart) {
        // The first update can already have destroyed the last live instance.
        mScripts = "started";
    } else if (mScripts == "pending") {
        mScripts = "ready";
    }
    scripts->store().for_each_set([&](u32, scripting::script_set &set) {
        if (!scripts->is_entity_active(set.owner)) {
            return;
        }
        for (const auto &entry : set.entries) {
            using flags = scripting::script_entry_flags;
            if (entry.has_flag(flags::SWITCHED_OFF) || entry.has_flag(flags::INACTIVE)) {
                continue;
            }
            if (!entry.is_live() || entry.has_flag(flags::CLASS_MISSING) || entry.has_flag(flags::FAULTED)) {
                mFailure = std::format("Script '{}' could not run.", entry.className);
                return;
            }
            // A script created by the last update's flush has no start pass until frame 61.
            if (entry.has_flag(flags::CREATED) && entry.has_flag(flags::STARTED)) {
                mScripts = "started";
            } else if (mFrames == 60 && !entry.has_flag(flags::CREATED)) {
                mFailure = std::format("Script '{}' did not start.", entry.className);
                return;
            }
        }
    });
#else
    mFailure = "This player has no scripting support.";
#endif
}

core::status startup_report::publish(bool complete) {
    const std::string text = core::json::object({
      {"progress", mProgress},
      {"frames", mFrames},
      {"scene", mScene},
      {"scripts", mScripts},
      {"complete", complete},
    }).to_string();
    return core::vfs::write_private_file(mFile, std::as_bytes(std::span<const char>(text)));
}

core::status startup_report::finish() {
    {
        const std::scoped_lock lock(mFault->mutex);
        if (!mFault->message.empty()) {
            return core::error(core::error_code::BACKEND_FAILURE, mFault->message);
        }
    }
    if (!mFailure.empty()) {
        return core::error(core::error_code::BACKEND_FAILURE, mFailure);
    }
    if (mFrames != 60) {
        return core::make_error(core::error_code::BACKEND_FAILURE, "Game quit after {} of 60 frames.", mFrames);
    }
    // The supervisor can have the previous milestone open when the final replace runs on Windows.
    core::steady_clock clock = {};
    for (int attempt = 0;; ++attempt) {
        auto written = publish(true);
        if (written.has_value() || !written.get_error().is(core::error_code::IO_FAILURE) || attempt == 10) {
            return written;
        }
        clock.sleep_until(clock.now_seconds() + 0.01);
    }
}
