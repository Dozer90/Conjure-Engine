#include "conjure/platform/file_opener.h"
#include "platform/file_opener_internal.h"
#include "platform/file_opener_windows.h"
#include "platform/file_picker_internal.h"

#include "conjure/platform/native_handle.h"
#include "conjure/platform/window.h"

#include "conjure/core/error.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/result.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"

#include <Windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj_core.h>

#include <atomic>
#include <filesystem>
#include <format>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>

// Windows backend of file_opener.h: the shell (shell32, part of Windows). Shell extensions need a single-threaded
// apartment, which the main thread need not be in (file_picker_windows.cpp), so each call runs on a short-lived thread
// with one of its own while the main thread serves the window's events: the shell may send the owner messages, and a
// program can take seconds to start.

using namespace conjure;
using namespace conjure::platform;

namespace {

    static_assert(detail::WIN32_FILE_NOT_FOUND == ERROR_FILE_NOT_FOUND);
    static_assert(detail::WIN32_PATH_NOT_FOUND == ERROR_PATH_NOT_FOUND);
    static_assert(detail::WIN32_NO_ASSOCIATION == ERROR_NO_ASSOCIATION);

    /// <summary>
    /// ShellExecuteExW with 'verb', whose failure is the answer (0 on success). Only "openas" may show a window of its
    /// own: the shell's error boxes would say in the system's words what the editor says itself.
    /// </summary>
    [[nodiscard]] DWORD execute(HWND owner, const std::wstring &file, const wchar_t *verb, bool mayAsk) {
        SHELLEXECUTEINFOW info = {};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOASYNC | (mayAsk ? 0u : static_cast<ULONG>(SEE_MASK_FLAG_NO_UI));
        info.hwnd = owner;
        info.lpVerb = verb;
        info.lpFile = file.c_str();
        info.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&info) != FALSE ? ERROR_SUCCESS : GetLastError();
    }

    /// <summary>
    /// The system's error for opening 'file', 0 when it went well. A choice of programs the person closed did too.
    /// </summary>
    [[nodiscard]] DWORD open_file(HWND owner, const std::wstring &file) {
        DWORD failure = execute(owner, file, L"open", false);
        if (detail::asks_for_program(failure)) {
            failure = execute(owner, file, L"openas", true);
        }
        return failure == ERROR_CANCELLED ? ERROR_SUCCESS : failure;
    }

    [[nodiscard]] DWORD open_directory(HWND owner, const std::wstring &folder) {
        SHELLEXECUTEINFOW info = {};
        const DWORD prepared = detail::prepare_folder_open(owner, folder.c_str(), info);
        if (prepared != ERROR_SUCCESS) {
            return prepared;
        }
        const DWORD failure = ShellExecuteExW(&info) != FALSE ? ERROR_SUCCESS : GetLastError();
        CoTaskMemFree(info.lpIDList);
        return failure;
    }

    /// <summary>
    /// Opens the folder of 'file' in the Explorer with the file selected; the system's error, 0 when it went well.
    /// </summary>
    [[nodiscard]] DWORD show_file(const std::wstring &file) {
        PIDLIST_ABSOLUTE item = nullptr;
        HRESULT outcome = SHParseDisplayName(file.c_str(), nullptr, &item, 0, nullptr);
        if (SUCCEEDED(outcome)) {
            outcome = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
            CoTaskMemFree(item);
        }
        return SUCCEEDED(outcome) ? ERROR_SUCCESS : detail::error_of_hresult(static_cast<u32>(outcome));
    }
}

DWORD detail::prepare_folder_open(HWND owner, const wchar_t *folder, SHELLEXECUTEINFOW &info) {
    // A bare name in lpFile lets the shell try a neighbouring .exe or .bat before the directory.
    PIDLIST_ABSOLUTE item = nullptr;
    constexpr SFGAOF required = SFGAO_FOLDER | SFGAO_FILESYSTEM;
    SFGAOF attributes = 0;
    const HRESULT parsed = SHParseDisplayName(folder, nullptr, &item, required, &attributes);
    if (FAILED(parsed)) {
        return error_of_hresult(static_cast<u32>(parsed));
    }
    if ((attributes & required) != required) {
        CoTaskMemFree(item);
        return ERROR_DIRECTORY;
    }
    info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_IDLIST | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = L"open";
    info.lpIDList = item;
    info.nShow = SW_SHOWNORMAL;
    return ERROR_SUCCESS;
}

core::result<void> detail::hand_to_system(window &owner, std::string_view path, open_action action) {
    const HWND handle = static_cast<HWND>(owner.native_handle().window);
    // The shell parses only a whole path in its own separators.
    const std::wstring file = std::filesystem::path(core::str::to_wide(path)).make_preferred().wstring();
    DWORD failure = ERROR_SUCCESS;
    std::atomic<bool> done = false;
    picking_wait waiting(owner);
    core::jobs::dedicated_thread shellThread("file opener", [&](std::stop_token) {
        const HRESULT initialised = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(initialised)) {
            if (action == open_action::OPEN_FOLDER) {
                failure = open_directory(handle, file);
            } else {
                failure = action == open_action::OPEN ? open_file(handle, file) : show_file(file);
            }
            CoUninitialize();
        } else {
            failure = detail::error_of_hresult(static_cast<u32>(initialised));
        }
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire)) {
        waiting.wait(PICKER_WAIT_SECONDS);
    }
    shellThread.join();
    if (failure == ERROR_SUCCESS) {
        return core::result<void>::success();
    }
    return core::make_error(
      core::error_code::IO_FAILURE,
      std::format(
        "Windows could not open '{}': {}",
        path,
        core::system_error_message(std::error_code(static_cast<int>(failure), std::system_category()))
      )
    );
}
