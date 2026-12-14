#include "conjure/testing/folder_link.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"

#include <system_error>

std::string conjure::testing::link_folder(const std::filesystem::path &target, const std::filesystem::path &link) {
    if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
        core::process_desc desc = {};
        desc.executable = "cmd";
        desc.arguments = {
            "/c",
            "mklink",
            "/J",
            std::filesystem::path(link).make_preferred().string(),
            std::filesystem::path(target).make_preferred().string(),
        };
        desc.mergeStderr = true;
        desc.timeoutSeconds = 30.0;
        const core::result<core::process_result> made = core::process::run(desc);
        if (!made.has_value()) {
            return made.get_error().message();
        }
        return made->exitCode == 0 ? std::string() : made->standardOutput;
    } else {
        std::error_code failure = {};
        std::filesystem::create_directory_symlink(target, link, failure);
        return failure ? failure.message() : std::string();
    }
}
