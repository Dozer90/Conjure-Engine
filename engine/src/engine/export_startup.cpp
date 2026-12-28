#include "engine/export_startup.h"

#include "engine/export_folder.h"

#include "conjure/engine/log_category.h"

#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/process.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"

#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {
    [[nodiscard]] std::string startup_path(const std::filesystem::path &file) {
        const auto text = file.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    [[nodiscard]] core::result<std::filesystem::path> startup_scratch() {
        std::error_code error = {};
        auto folder = std::filesystem::temp_directory_path(error);
        if (!error) {
            folder = std::filesystem::absolute(folder, error);
        }
        if (error) {
            return core::error(core::error_code::IO_FAILURE, "Cannot find the temporary folder for the startup check.");
        }
        const auto scratch = folder / std::format("conjure_startup_{}", core::uuid::generate());
        CONJURE_TRY(core::vfs::create_native_directory(scratch));
        return scratch;
    }

    // A scanner or a player descendant just told to exit may still have a handle open.
    [[nodiscard]] core::status clear_startup_scratch(const std::filesystem::path &scratch) {
        core::steady_clock clock = {};
        for (int attempt = 0;; ++attempt) {
            auto removed = core::vfs::remove_native_entry_below(
              scratch.parent_path(),
              scratch.filename(),
              core::vfs::native_cleanup::TREE
            );
            if (removed.has_value() || attempt == 10) {
                return removed;
            }
            clock.sleep_until(clock.now_seconds() + 0.05);
        }
    }

    [[nodiscard]] core::json::document read_milestone(const std::filesystem::path &file) {
        using kind = core::vfs::native_entry_kind;
        if (core::vfs::native_kind_of(file).value_or(kind::OTHER) != kind::REGULAR_FILE) {
            return {};
        }
        const auto identity = core::vfs::identify_native_file(file);
        if (!identity.has_value() || identity->size > 4096) {
            return {};
        }
        return core::json::document::parse_file(file).value_or(core::json::document());
    }

    void keep_diagnostic(std::string &tail, std::string_view text) {
        constexpr usize MAX_BYTES = 4096;
        tail.append(text.substr(text.size() > MAX_BYTES ? text.size() - MAX_BYTES : 0));
        if (tail.size() > MAX_BYTES) {
            tail.erase(0, tail.size() - MAX_BYTES);
        }
    }
}

std::string conjure::engine::startup_failure(std::string_view text, i32 code) {
    // A crash can leave only unrelated warnings or the tail of a line in the error pipe.
    constexpr std::string_view PREFIX = "conjure_runtime: ";
    while (!text.empty()) {
        const auto end = text.find_last_of("\r\n");
        const auto line = end == std::string_view::npos ? text : text.substr(end + 1);
        if (line.starts_with(PREFIX) && line.size() > PREFIX.size() && core::str::is_valid_utf8(line)) {
            return std::string(line);
        }
        if (end == std::string_view::npos) {
            break;
        }
        text = text.substr(0, end);
    }
    return std::format("The game exited with code {}.", code);
}

void startup_watch::held(f64 seconds) noexcept {
    if (!waitingForFile) {
        waitingForFile = true;
        last = seconds;
    }
}

void startup_watch::launched(f64 seconds) noexcept {
    waitingForFile = false;
    last = seconds;
}

core::error startup_watch::timeout() const {
    if (waitingForFile) {
        return core::error(
          core::error_code::TIMEOUT,
          "The game could not start within 30 seconds because another program, often a security scan, "
          "is using its file."
        );
    }
    return core::error(core::error_code::TIMEOUT, "The game made no progress for 30 seconds.");
}

void startup_watch::observe(core::json::value update, f64 seconds, export_startup_check &check) {
    const u64 next = update["progress"].as_u64();
    const u64 frames = update["frames"].as_u64(61);
    if (next <= progress || frames > 60 || frames < check.frames) {
        return;
    }
    progress = next;
    last = seconds;
    check.frames = static_cast<u32>(frames);
    check.scene = update["scene"].as_string("pending");
    check.scripts = update["scripts"].as_string("pending");
}

bool startup_watch::expired(f64 seconds) const noexcept {
    return seconds - last >= 30.0;
}

bool startup_watch::confirms(core::json::value report, bool scene, bool scripts) const {
    const auto state = report["scripts"].as_string();
    const bool ready = scripts ? state == "started" || state == "ready" : state == "disabled";
    return report["complete"].as_bool() && report["frames"].as_u64() == 60
      && report["progress"].as_u64() >= 60 && report["progress"].as_u64() >= progress
      && report["scene"].as_string() == (scene ? "loaded" : "none") && ready;
}

core::status startup_files::record(const std::filesystem::path &stage, bool destination) {
    using kind = core::vfs::native_entry_kind;
    // The staged game is the export's own work. In the destination a person has to find the file.
    const auto refuse = [destination](const std::filesystem::path &entry, const core::error &cause) {
        if (!destination) {
            return cause;
        }
        return core::make_error(
          core::error_code::IO_FAILURE,
          "The export folder contains a link or an unreadable file: '{}'",
          startup_path(entry)
        );
    };
    complete = false;
    entries.clear();
    std::vector<std::filesystem::path> folders = {stage};
    while (!folders.empty()) {
        const auto folder = std::move(folders.back());
        folders.pop_back();
        const auto type = core::vfs::native_kind_of(folder);
        if (!type.has_value()) {
            return refuse(folder, type.get_error());
        }
        if (*type != kind::DIRECTORY) {
            return refuse(folder, core::error(core::error_code::IO_FAILURE, "The staged game folder changed."));
        }
        const auto contents = core::vfs::list_native_directory(folder);
        if (!contents.has_value()) {
            return refuse(folder, contents.get_error());
        }
        for (const auto &entry : *contents) {
            if (destination && folder == stage && entry.path.filename() == EXPORT_WORK_DIRECTORY) {
                continue;
            }
            if (entry.kind == kind::DIRECTORY) {
                entries.emplace(entry.path, std::nullopt);
                folders.push_back(entry.path);
            } else if (entry.kind == kind::REGULAR_FILE) {
                const auto identity = core::vfs::identify_native_file(entry.path);
                if (!identity.has_value()) {
                    return refuse(entry.path, identity.get_error());
                }
                entries.emplace(entry.path, *identity);
            } else {
                const auto text = std::format("Unexpected entry in the staged game: {}", startup_path(entry.path));
                return refuse(entry.path, core::error(core::error_code::IO_FAILURE, text));
            }
        }
    }
    complete = true;
    return core::status::success();
}

core::status startup_files::verify(const std::filesystem::path &stage, bool destination) const {
    if (!complete) {
        return core::error(core::error_code::IO_FAILURE, "The export files could not be verified.");
    }
    startup_files now = {};
    CONJURE_TRY(now.record(stage, destination));
    const auto changed = [](const std::filesystem::path &entry) {
        return core::make_error(
          core::error_code::IO_FAILURE,
          "The export folder has changed at '{}'. Check its contents and export again.",
          startup_path(entry)
        );
    };
    for (const auto &[path, before] : entries) {
        const auto found = now.entries.find(path);
        // A scan may change attributes alone. Keep the file identity, size, and last write checks.
        if (found == now.entries.end() || before.has_value() != found->second.has_value()
            || (before && !before->same_file_and_time(*found->second))) {
            if (destination) {
                return changed(path);
            }
            return core::make_error(core::error_code::IO_FAILURE, "The staged game changed: {}", startup_path(path));
        }
    }
    if (entries.size() != now.entries.size()) {
        std::filesystem::path folder = {};
        for (const auto &[path, file] : now.entries) {
            if (entries.contains(path)) {
                continue;
            }
            if (destination) {
                return changed(path);
            }
            if (file) {
                return core::make_error(
                  core::error_code::IO_FAILURE,
                  "The game added a file to its own folder during startup: {}",
                  startup_path(path.lexically_relative(stage))
                );
            }
            if (folder.empty()) {
                folder = path;
            }
        }
        return core::make_error(
          core::error_code::IO_FAILURE,
          "The game added a folder during startup: {}",
          startup_path(folder.lexically_relative(stage))
        );
    }
    return core::status::success();
}

export_startup::export_startup(startup_game game) :
    mGame(std::move(game)),
    mThread("export startup", [this](std::stop_token stop) { run(stop); }) {}

bool export_startup::waiting() const noexcept {
    return mWaiting.load();
}

bool export_startup::finished() const noexcept {
    return mDone.load();
}

void startup_outcome::complete(
  const core::status &checked,
  const std::filesystem::path &scratch,
  const core::status &removed
) {
    if (checked.has_value()) {
        check.status = "passed";
    } else {
        check.status = checked.get_error().is(core::error_code::TIMEOUT) ? "timedOut" : "failed";
        check.cause = checked.get_error().message();
    }
    if (!removed.has_value()) {
        warning = std::format(
          "Could not remove temporary folder '{}' ({}).", startup_path(scratch), removed.get_error().message()
        );
    }
}

void export_startup::finish(bool cancel, export_report &report) {
    if (cancel) {
        mThread.request_stop();
    }
    mThread.join();
    if (cancel) {
        mResult.check.status = "cancelled";
    }
    report.startupCheck = std::move(mResult.check);
    if (!mResult.warning.empty()) {
        CONJURE_LOG_WARN(LOG_ENGINE, "export: {}", mResult.warning);
        report.warnings.push_back(std::move(mResult.warning));
    }
}

core::status export_startup::verify(bool keptFailure) const {
    if (keptFailure) {
        CONJURE_TRY_ASSIGN(const auto identity, core::runtime_loading::file_identity(mGame.program));
        if (identity != mGame.identity) {
            return core::error(core::error_code::IO_FAILURE, "The staged player changed before publication.");
        }
    }
    return mFiles.verify(mGame.project);
}

void export_startup::run(std::stop_token stop) {
    const core::stopwatch duration = {};
    // Keep needs the complete original stage even if the temporary profile could not be created or the player
    // was held by a scanner until the timeout. A retry must not bless files added in the meantime.
    if (const auto recorded = mFiles.record(mGame.project); !recorded.has_value()) {
        mResult.check.status = "failed";
        mResult.check.cause = recorded.get_error().message();
    } else if (auto scratch = startup_scratch(); !scratch.has_value()) {
        mResult.check.status = "failed";
        mResult.check.cause = scratch.get_error().message();
    } else {
        const auto checked = launch(stop, *scratch);
        mResult.complete(checked, *scratch, clear_startup_scratch(*scratch));
    }
    mResult.check.durationMs = duration.elapsed_seconds() * 1000.0;
    mDone.store(true);
}

core::process_desc conjure::engine::startup_command(const startup_game &game, const std::filesystem::path &scratch) {
    const auto file = scratch / "startup.json";
    const auto home = startup_path(scratch);
    core::process_desc desc = {};
    desc.executable = startup_path(game.program);
    desc.workingDirectory = scratch;
    desc.superviseTree = true;
    desc.arguments = {
      "--project", startup_path(game.project), "--headless", "--audio", "null", "--frames", "60",
      "--log-level", "info", "--log-file", startup_path(scratch / "game.log"), "--startup-report", startup_path(file)
    };
    if (game.scripting) {
        desc.arguments.emplace_back("--scripting");
    }
    // Child only. Conjure Save uses APPDATA, XDG_CONFIG_HOME or HOME. The explicit log path
    // bypasses per-game logs. This is not containment for arbitrary project code.
    for (const char *key : {"HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_STATE_HOME",
                            "XDG_CACHE_HOME", "XDG_DATA_HOME", "DOTNET_CLI_HOME", "TEMP", "TMP", "TMPDIR"}) {
        desc.environment.emplace_back(key, home);
    }
    return desc;
}

core::status export_startup::launch(std::stop_token stop, const std::filesystem::path &scratch) {
    const auto file = scratch / "startup.json";
    auto desc = startup_command(mGame, scratch);
    core::steady_clock clock = {};
    const core::stopwatch elapsed = {};
    startup_watch watch = {};
    desc.cancelLaunch = [&]() {
        return stop.stop_requested() || (watch.waitingForFile && watch.expired(elapsed.elapsed_seconds()));
    };
    const auto stopped = [&]() -> core::status {
        if (stop.stop_requested()) {
            return core::error(core::error_code::CANCELLED, "The startup check was cancelled.");
        }
        return watch.timeout();
    };
    std::optional<core::process> player = {};
    while (!player) {
        if (desc.cancelLaunch()) {
            return stopped();
        }
        if (!core::vfs::is_file_in_use(mGame.program).value_or(false)) {
            CONJURE_TRY_ASSIGN(const auto identity, core::runtime_loading::file_identity(mGame.program));
            if (identity != mGame.identity) {
                return core::error(core::error_code::IO_FAILURE, "The staged player changed before launch.");
            }
            auto started = core::process::start(desc);
            if (started.has_value()) {
                player.emplace(std::move(started).value());
                watch.launched(elapsed.elapsed_seconds());
                break;
            }
            if (desc.cancelLaunch()) {
                return stopped();
            }
            if (!core::vfs::is_file_in_use(mGame.program).value_or(false)) {
                return started.get_error();
            }
        }
        watch.held(elapsed.elapsed_seconds());
        mWaiting.store(true);
        clock.sleep_until(clock.now_seconds() + 0.10);
    }
    mWaiting.store(false);
    std::string diagnostic = {};
    while (player->is_running()) {
        if (stop.stop_requested() || watch.expired(elapsed.elapsed_seconds())) {
            player->kill();
            CONJURE_TRY(player->wait());
            return stopped();
        }
        std::string chunk = {};
        player->read_output(chunk);
        chunk.clear();
        player->read_error(chunk);
        keep_diagnostic(diagnostic, chunk);
        watch.observe(read_milestone(file).root(), elapsed.elapsed_seconds(), mResult.check);
        clock.sleep_until(clock.now_seconds() + 0.025);
    }
    CONJURE_TRY_ASSIGN(const auto ended, player->wait());
    mResult.check.exitCode = ended.exitCode;
    keep_diagnostic(diagnostic, ended.standardError);
    const auto receipt = read_milestone(file);
    watch.observe(receipt.root(), elapsed.elapsed_seconds(), mResult.check);
    if (ended.exitCode != 0) {
        return core::error(core::error_code::BACKEND_FAILURE, startup_failure(diagnostic, ended.exitCode));
    }
    if (!watch.confirms(receipt.root(), mGame.hasScene, mGame.scripting)) {
        return core::error(core::error_code::BACKEND_FAILURE, "The game quit without confirming 60 startup frames.");
    }
    return core::status::success();
}
