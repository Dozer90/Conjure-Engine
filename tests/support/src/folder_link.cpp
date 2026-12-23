#include "conjure/testing/folder_link.h"

#include "conjure/testing/child_process.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"

#include <format>
#include <system_error>

std::string conjure::testing::link_folder(const std::filesystem::path &target, const std::filesystem::path &link) {
    if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
        // process_desc takes UTF-8; path::string() would give the active code page, which cannot spell every name.
        core::process_desc desc = {};
        desc.executable = "cmd";
        desc.arguments = {
          "/c",
          "mklink",
          "/J",
          utf8_argument(std::filesystem::path(link).make_preferred()),
          utf8_argument(std::filesystem::path(target).make_preferred()),
        };
        desc.mergeStderr = true;
        desc.timeoutSeconds = 30.0;
        const core::result<core::process_result> made = core::process::run(desc);
        if (!made.has_value()) {
            return std::format("cmd /c mklink /J did not start: {}", made.get_error().message());
        }
        if (made->timedOut) {
            return "cmd /c mklink /J did not finish within 30 seconds";
        }
        if (made->exitCode != 0) {
            // mklink may fail without a word: the reason is never empty, so a caller cannot take it for a link.
            return std::format(
              "cmd /c mklink /J exited with {}: {}",
              made->exitCode,
              made->standardOutput.empty() ? std::string("no output") : made->standardOutput
            );
        }
        return {};
    } else {
        std::error_code failure = {};
        std::filesystem::create_directory_symlink(target, link, failure);
        if (!failure) {
            return {};
        }
        return std::format("create_directory_symlink failed ({}): {}", failure.value(), failure.message());
    }
}

std::string conjure::testing::link_folder_at_any_depth(
  const temp_directory &directory,
  const std::filesystem::path &target,
  const std::filesystem::path &link
) {
    const std::filesystem::path made = directory.file("link_to_move");
    std::string refused = link_folder(target, made);
    if (!refused.empty()) {
        return refused;
    }
    // Renaming a link moves the link itself on every platform, not what it points at.
    std::error_code failure = {};
    std::filesystem::rename(extended_length_path(made), extended_length_path(link), failure);
    if (failure) {
        return std::format("moving the link to its place failed ({}): {}", failure.value(), failure.message());
    }
    return {};
}
