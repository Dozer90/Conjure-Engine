#include "conjure/testing/child_process.h"

#include "conjure/core/clock.h"

#include <system_error>
#include <thread>

using namespace conjure;
using namespace conjure::core;

f64 conjure::testing::seconds_since(u64 startTicks) {
    return ticks_to_seconds(ticks_now() - startTicks);
}

std::string conjure::testing::utf8_argument(const std::filesystem::path &path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}

bool conjure::testing::wait_for_marker(
  const std::filesystem::path &marker,
  const process &running,
  f64 timeoutSeconds
) {
    const u64 start = ticks_now();
    while (seconds_since(start) < timeoutSeconds) {
        std::error_code ignored = {};
        if (std::filesystem::exists(marker, ignored)) {
            return true;
        }
        if (!running.is_running()) {
            return std::filesystem::exists(marker, ignored);
        }
        std::this_thread::yield();
    }
    return false;
}

process_desc conjure::testing::lock_hold_desc(
  const std::filesystem::path &childExecutable,
  const std::filesystem::path &lockPath,
  const std::filesystem::path &ready,
  const std::filesystem::path &release
) {
    process_desc desc = {};
    desc.executable = utf8_argument(childExecutable);
    desc.arguments = {"lock-hold", utf8_argument(lockPath), utf8_argument(ready), utf8_argument(release)};
    return desc;
}
