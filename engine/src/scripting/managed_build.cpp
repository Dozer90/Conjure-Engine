#include "conjure/scripting/managed_build.h"

#include "scripting/scripting_internal.h"

#include "conjure/scripting/log_category.h"
#include "conjure/scripting/scripting_error.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>

using namespace conjure;
using namespace conjure::scripting;

namespace {

    /// <summary>
    /// Parses one MSBuild line: `<path>(<line>,<col>): error|warning <CODE>: <message> [<project>]`. The
    /// path may contain spaces and drive colons; the location may also be `(<line>)` alone; the trailing
    /// `[project.csproj]` is removed from the message.
    /// </summary>
    [[nodiscard]] std::optional<build_diagnostic> parse_line(std::string_view line) {
        const std::string_view trimmed = core::str::trim(line);
        usize keyword = std::string_view::npos;
        bool isError = false;
        const usize errorAt = trimmed.find(": error ");
        const usize warningAt = trimmed.find(": warning ");
        if (errorAt != std::string_view::npos && (warningAt == std::string_view::npos || errorAt < warningAt)) {
            keyword = errorAt;
            isError = true;
        } else if (warningAt != std::string_view::npos) {
            keyword = warningAt;
        }
        if (keyword == std::string_view::npos) {
            return std::nullopt;
        }

        build_diagnostic diagnostic = {};
        diagnostic.isError = isError;

        // Location: "path(line,col)" or "path(line)" or a bare path / tool name.
        const std::string_view location = core::str::trim(trimmed.substr(0, keyword));    // "MSBUILD : error"
        const usize open = location.rfind('(');
        if (open != std::string_view::npos && location.ends_with(')')) {
            const std::string_view numbers = location.substr(open + 1, location.size() - open - 2);
            const usize comma = numbers.find(',');
            const std::string_view lineText = comma == std::string_view::npos ? numbers : numbers.substr(0, comma);
            const std::optional<u32> lineNumber = core::str::parse_integer<u32>(core::str::trim(lineText));
            if (lineNumber.has_value()) {
                diagnostic.file = std::string(location.substr(0, open));
                diagnostic.line = *lineNumber;
                if (comma != std::string_view::npos) {
                    const std::string_view columnText = core::str::trim(numbers.substr(comma + 1));
                    diagnostic.column = core::str::parse_integer<u32>(columnText).value_or(0);
                }
            } else {
                diagnostic.file = std::string(location);
            }
        } else {
            diagnostic.file = std::string(location);
        }

        // Code and message: "CS1002: message [project]".
        std::string_view rest = trimmed.substr(keyword + (isError ? 8 : 10));
        const usize colon = rest.find(':');
        if (colon == std::string_view::npos) {
            return std::nullopt;
        }
        diagnostic.code = std::string(core::str::trim(rest.substr(0, colon)));
        std::string_view message = core::str::trim(rest.substr(colon + 1));
        if (message.ends_with(']')) {
            const usize bracket = message.rfind('[');
            if (bracket != std::string_view::npos) {
                message = core::str::trim(message.substr(0, bracket));
            }
        }
        diagnostic.message = std::string(message);
        return diagnostic;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Free functions

std::string conjure::scripting::msbuild_escape(std::string_view value) {
    std::string escaped = {};
    escaped.reserve(value.size());
    for (const char character : value) {
        switch (character) {
            case '%': {
                escaped += "%25";
                break;
            }
            case ';': {
                escaped += "%3B";
                break;
            }
            case ',': {
                escaped += "%2C";
                break;
            }
            case '"': {
                escaped += "%22";
                break;
            }
            default: {
                escaped += character;
                break;
            }
        }
    }
    return escaped;
}


/*===========================================================================*/
/*===========================================================================*/
// build_report

u32 build_report::error_count() const noexcept {
    u32 count = 0;
    for (const build_diagnostic &diagnostic : diagnostics) {
        if (diagnostic.isError) {
            ++count;
        }
    }
    return count;
}

u32 build_report::warning_count() const noexcept {
    return static_cast<u32>(diagnostics.size()) - error_count();
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

managed_build_runner::managed_build_runner(core::jobs::job_system *jobs) :
    mJobs(jobs) {}

managed_build_runner::~managed_build_runner() {
    wait();
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

void managed_build_runner::build(
  const std::filesystem::path &projectPath,
  std::string_view configuration,
  std::function<void(const build_report &)> onComplete
) {
    build_request request = {};
    request.projectPath = projectPath;
    request.configuration = std::string(configuration);
    build(request, std::move(onComplete));
}

void managed_build_runner::build(const build_request &request, std::function<void(const build_report &)> onComplete) {
    CONJURE_ASSERT(!is_building(), "managed_build_runner::build while a build runs");
    if (is_building()) {
        return;
    }
    ++mBuildCount;
    mState->building.store(true, std::memory_order_release);

    const std::shared_ptr<shared_state> state = mState;
    const std::string dotnet = mDotnetExecutable;
    const build_request copy = request;
    mStop = std::stop_source();
    auto work = [state, dotnet, copy, stop = mStop.get_token(), onComplete = std::move(onComplete)]() mutable {
        build_report report = run_blocking(copy, dotnet, stop);
        // The callback runs on the main thread; the flag drops only once the report is queued so a caller
        // that waits and drains always sees it.
        core::jobs::post_to_main_thread([onComplete = std::move(onComplete), report = std::move(report)]() {
            if (onComplete) {
                onComplete(report);
            }
        });
        state->building.store(false, std::memory_order_release);
    };

    if (mJobs == nullptr || !mJobs->is_running()) {
        work();
        return;
    }
    // A dedicated thread, not a job: dotnet runs for seconds and would hold a worker that long (code sweep F134).
    // The previous build's thread has finished (is_building() was false), so replacing it joins at once.
    mThread = std::make_unique<core::jobs::dedicated_thread>(
      "dotnet-build",
      [work = std::move(work)](std::stop_token) mutable {
          work();
      }
    );
}

bool managed_build_runner::is_building() const noexcept {
    return mState->building.load(std::memory_order_acquire);
}

void managed_build_runner::wait() {
    if (mThread != nullptr) {
        mThread->join();
        mThread.reset();
    }
}

void managed_build_runner::cancel() {
    mStop.request_stop();
}

void managed_build_runner::set_dotnet_executable(std::string executable) {
    mDotnetExecutable = std::move(executable);
}

std::vector<build_diagnostic> managed_build_runner::parse_output(std::string_view msbuildOutput) {
    std::vector<build_diagnostic> diagnostics = {};
    for (const std::string_view line : core::str::split_lines(msbuildOutput)) {
        std::optional<build_diagnostic> diagnostic = parse_line(line);
        if (!diagnostic.has_value()) {
            continue;
        }
        // MSBuild repeats every diagnostic once per project in the summary; keep one.
        const bool seen = std::find(diagnostics.begin(), diagnostics.end(), *diagnostic) != diagnostics.end();
        if (!seen) {
            diagnostics.push_back(std::move(*diagnostic));
        }
    }
    return diagnostics;
}

core::process_desc managed_build_runner::command_line(const build_request &request, std::string_view dotnet) {
    core::process_desc desc = {};
    desc.executable = std::string(dotnet);
    // core::process takes UTF-8 arguments; path::string() would hand it the ANSI code page on Windows.
    desc.arguments = {"build", detail::path_to_utf8(request.projectPath), "-c", request.configuration};
    if (!request.outputDirectory.empty()) {
        desc.arguments.push_back("-o");
        desc.arguments.push_back(msbuild_escape(detail::path_to_utf8(request.outputDirectory)));
    }
    if (!request.artifactsDirectory.empty()) {
        desc.arguments.push_back("--artifacts-path");
        desc.arguments.push_back(msbuild_escape(detail::path_to_utf8(request.artifactsDirectory)));
    }
    desc.arguments.push_back("--nologo");
    desc.arguments.push_back("-clp:NoSummary");
    // No ContinuousIntegrationBuild (code sweep F776): in a git repository with a commit it maps the source paths in
    // the .pdb to /_/, and the user must be able to step through the scripts this builds. Only an export passes it
    // (engine/src/engine/export_commands.cpp), into intermediates of its own.
    if (!request.targetsFile.empty()) {
        desc.arguments.push_back(
          "-p:CustomAfterMicrosoftCommonTargets=" + msbuild_escape(detail::path_to_utf8(request.targetsFile))
        );
    }
    for (const auto &[name, value] : request.properties) {
        desc.arguments.push_back("-p:" + name + "=" + msbuild_escape(value));
    }
    desc.captureStdout = true;
    desc.captureStderr = true;
    desc.mergeStderr = true;
    desc.timeoutSeconds = request.timeoutSeconds;
    // dotnet picks its SDK through the global.json in or above this directory.
    desc.workingDirectory = request.workingDirectory;
    // dotnet's first-run telemetry banner and MSBuild node reuse only add noise and lingering processes.
    desc.environment = {{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}, {"MSBUILDNODEREUSE", "0"}};
    return desc;
}

build_report managed_build_runner::run_blocking(
  const build_request &request,
  std::string_view dotnet,
  const std::stop_token &stop
) {
    build_report report = {};
    const core::process_desc command = command_line(request, dotnet);
    if (request.compiling) {
        *request.compiling = true;
    }
    core::result<core::process_result> run = core::process::run(command, stop);
    if (request.compiling) {
        *request.compiling = false;
    }
    if (!run.has_value()) {
        report.launch = run.get_error();
        report.succeeded = false;
        CONJURE_LOG_WARN(LOG_SCRIPTING, "dotnet build could not start: {}", run.get_error());
        return report;
    }
    const core::process_result &result = run.value();
    report.exitCode = result.exitCode;
    report.timedOut = result.timedOut;
    report.output = result.standardOutput;
    report.elapsedSeconds = result.elapsedSeconds;
    report.diagnostics = parse_output(report.output);
    report.succeeded = result.exitCode == 0 && !result.timedOut;
    if (report.timedOut) {
        report.launch = core::make_error(
          scripting_error::BUILD_FAILED,
          "dotnet build took longer than {:g} s and was stopped",
          request.timeoutSeconds
        );
    } else if (!report.succeeded) {
        report.launch = core::make_error(
          scripting_error::BUILD_FAILED,
          "dotnet build of '{}' exited with {} ({} error(s))",
          detail::path_to_utf8(request.projectPath),
          result.exitCode,
          report.error_count()
        );
    }
    return report;
}
