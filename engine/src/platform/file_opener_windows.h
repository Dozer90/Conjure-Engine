#pragma once

#include <Windows.h>
#include <shellapi.h>

namespace conjure::platform::detail {

    /// <summary>
    /// Prepares the folder request. On success the caller frees info.lpIDList with CoTaskMemFree.
    /// </summary>
    [[nodiscard]] DWORD prepare_folder_open(HWND owner, const wchar_t *folder, SHELLEXECUTEINFOW &info);
}
