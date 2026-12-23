#include "conjure/platform/file_picker.h"
#include "platform/file_picker_internal.h"

#include "conjure/platform/backend.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/log_category.h"
#include "conjure/platform/native_handle.h"
#include "conjure/platform/window.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"

#if CONJURE_PLATFORM_HAS_GLFW
    #include "platform/glfw/glfw_window.h"
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// The half of file_picker.h every system shares: the window without a picker, the absolute start folder and the check
// of the path given back, the wait that keeps a window answering while a dialog is up, and zenity's and kdialog's
// arguments, output and failures (file_picker_internal.h).

using namespace conjure;
using namespace conjure::platform;

namespace {

    /// <summary>
    /// A path from UTF-8 text, through char8_t: a narrow string would be read in the ANSI code page on Windows.
    /// </summary>
    [[nodiscard]] std::filesystem::path picker_path_from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    /// <summary>
    /// A path as UTF-8 text with '/', as the editor keeps its paths.
    /// </summary>
    [[nodiscard]] std::string picker_utf8_from_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }
}

file_picker::file_picker(window &owner) :
    mOwner(&owner) {
    const native_window_handle handle = owner.native_handle();
    if (handle.kind == native_handle_kind::NONE) {
        mReason = "This session has no file picker: type the path.";
        return;
    }
    mReason = detail::find_system_picker(handle, mProgram);
}

std::optional<std::string> file_picker::pick(const file_picker_request &request) {
    if (!available()) {
        return std::nullopt;
    }
    CONJURE_ASSERT(core::jobs::is_main_thread(), "file_picker::pick must run on the main thread");
    file_picker_request asked = request;
    asked.folder = detail::absolute_folder(request.folder);
    return detail::checked_pick(detail::show_system_picker(*mOwner, mProgram, asked));
}

detail::picking_wait::picking_wait(window &owner) :
    mOwner(&owner) {
#if CONJURE_PLATFORM_HAS_GLFW
    if (owner.backend() == backend_kind::GLFW) {
        mFrom = static_cast<glfw::glfw_window &>(owner).pending_event_count();
    }
#endif
}

void detail::picking_wait::wait(f64 seconds) {
#if CONJURE_PLATFORM_HAS_GLFW
    if (mOwner->backend() == backend_kind::GLFW) {
        static_cast<glfw::glfw_window &>(*mOwner).wait_events(seconds, mFrom, &filter_while_picking);
        return;
    }
#endif
    std::this_thread::sleep_for(std::chrono::duration<f64>(seconds));
}

bool detail::dropped_while_picking(const event &value) noexcept {
    if (const key_event *key = event_as<key_event>(value); key != nullptr) {
        return key->action != button_action::RELEASE;
    }
    if (const mouse_button_event *button = event_as<mouse_button_event>(value); button != nullptr) {
        return button->action != button_action::RELEASE;
    }
    return event_as<text_event>(value) != nullptr || event_as<mouse_scroll_event>(value) != nullptr;
}

void detail::filter_while_picking(std::vector<event> &pending, usize from) {
    from = std::min(from, pending.size());
    usize newestMove = pending.size();
    for (usize index = pending.size(); index > from; --index) {
        if (event_as<mouse_move_event>(pending[index - 1]) != nullptr) {
            newestMove = index - 1;
            break;
        }
    }
    usize kept = from;
    for (usize index = from; index < pending.size(); ++index) {
        const bool olderMove = event_as<mouse_move_event>(pending[index]) != nullptr && index != newestMove;
        if (olderMove || dropped_while_picking(pending[index])) {
            continue;
        }
        if (kept != index) {
            pending[kept] = std::move(pending[index]);
        }
        ++kept;
    }
    pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(kept), pending.end());
}

std::string detail::absolute_folder(std::string_view folder) {
    if (folder.empty()) {
        return {};
    }
    std::error_code error = {};
    const std::filesystem::path absolute = std::filesystem::absolute(picker_path_from_utf8(folder), error);
    return error ? std::string(folder) : picker_utf8_from_path(absolute);
}

std::optional<std::string> detail::checked_pick(std::optional<std::string> picked) {
    if (!picked.has_value()) {
        return std::nullopt;
    }
    std::error_code error = {};
    if (!std::filesystem::exists(core::native_path(picker_path_from_utf8(*picked)), error)) {
        CONJURE_LOG_WARN(LOG_PLATFORM, "file picker: the dialog gave back '{}', which does not exist", *picked);
        return std::nullopt;
    }
    return picked;
}

std::string detail::filter_patterns(std::string_view extensions, char separator) {
    std::string patterns = {};
    usize start = 0;
    while (start < extensions.size()) {
        const usize space = std::min(extensions.find(' ', start), extensions.size());
        const std::string_view extension = extensions.substr(start, space - start);
        start = space + 1;
        if (extension.empty()) {
            continue;
        }
        if (!patterns.empty()) {
            patterns += separator;
        }
        patterns += extension == "*" ? std::string("*") : std::format("*.{}", extension);
    }
    return patterns;
}

std::vector<std::string> detail::picker_arguments(
  std::string_view program,
  const file_picker_request &request,
  u64 parent
) {
    const bool folder = request.kind == file_picker_kind::PICK_FOLDER;
    std::vector<std::string> arguments = {};
    if (program == "kdialog") {
        if (parent != 0) {
            arguments.emplace_back("--attach");
            arguments.push_back(std::to_string(parent));
        }
        arguments.emplace_back(folder ? "--getexistingdirectory" : "--getopenfilename");
        // The start is a plain argument: "." without one, and "./" before one that would read as an option.
        std::string start = request.folder.empty() ? std::string(".") : request.folder;
        if (start.starts_with('-')) {
            start.insert(0, "./");
        }
        arguments.push_back(std::move(start));
        std::string filters = {};
        for (const file_picker_filter &filter : request.filters) {
            const std::string patterns = filter_patterns(filter.extensions, ' ');
            filters += std::format("{}{} ({})", filters.empty() ? "" : "\n", filter.name, patterns);
        }
        if (!folder && !filters.empty()) {
            arguments.push_back(std::move(filters));
        }
        return arguments;
    }
    arguments.emplace_back("--file-selection");
    if (parent != 0) {
        arguments.push_back(std::format("--attach={}", parent));
    }
    if (folder) {
        arguments.emplace_back("--directory");
    }
    // A trailing '/' opens the folder itself instead of choosing it in its parent.
    if (!request.folder.empty()) {
        arguments.push_back("--filename=" + request.folder + (request.folder.ends_with('/') ? "" : "/"));
    }
    for (const file_picker_filter &filter : request.filters) {
        if (!folder) {
            const std::string patterns = filter_patterns(filter.extensions, ' ');
            arguments.push_back(std::format("--file-filter={} | {}", filter.name, patterns));
        }
    }
    return arguments;
}

std::optional<std::string> detail::picker_output_path(std::string_view output) {
    std::string_view path = output;
    if (path.ends_with('\n')) {
        path.remove_suffix(1);
        if (path.ends_with('\r')) {
            path.remove_suffix(1);
        }
    }
    if (path.empty()) {
        return std::nullopt;
    }
    return std::string(path);
}

std::string detail::picker_exit_problem(std::string_view program, i32 exitCode, std::string_view errors) {
    if (exitCode == 0 || exitCode == 1) {
        return {};
    }
    std::string_view line = {};
    while (!errors.empty() && line.empty()) {
        const usize end = std::min(errors.find('\n'), errors.size());
        line = errors.substr(0, end);
        errors.remove_prefix(std::min(end + 1, errors.size()));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
    }
    if (line.empty()) {
        return std::format("{} ended with exit code {} and said nothing", program, exitCode);
    }
    return std::format("{} ended with exit code {}: {}", program, exitCode, line);
}
