#include "conjure/platform/file_opener.h"
#include "platform/file_opener_internal.h"

#include "conjure/platform/native_handle.h"
#include "conjure/platform/platform_error.h"
#include "conjure/platform/window.h"

#include "conjure/core/error.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <format>
#include <string_view>

// POSIX backend of file_opener.h: xdg-open, or open on macOS, started without a link to it, so a program that stays
// open holds nothing of the editor's and outlives it.

using namespace conjure;
using namespace conjure::platform;

core::result<void> detail::hand_to_system(window &owner, std::string_view path, open_action action) {
    const bool macos = owner.native_handle().kind == native_handle_kind::COCOA;
    const core::process_detached_desc command = opener_command(macos, path, action);
    const core::result<u32> started = core::process::start_detached(command);
    if (started.has_value()) {
        return core::result<void>::success();
    }
    if (started.get_error().is(core::error_code::NOT_FOUND)) {
        return core::make_error(
          platform_error::FEATURE_UNAVAILABLE,
          missing_opener_message(command.executable, path, action)
        );
    }
    return core::make_error(
      core::error_code::IO_FAILURE,
      std::format("'{}' could not be opened: {}", path, started.get_error().message())
    );
}
