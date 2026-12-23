#include "conjure/platform/file_picker.h"
#include "platform/file_picker_internal.h"

#include "conjure/platform/log_category.h"
#include "conjure/platform/native_handle.h"
#include "conjure/platform/window.h"

#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"

#include <Windows.h>
#include <objbase.h>
#include <shobjidl.h>

#include <atomic>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Windows backend of file_picker.h: the system's IFileOpenDialog (ole32 and shell32, part of Windows), owned by the
// window so it stays in front and the window takes no input while it is up; FOS_NOCHANGEDIR keeps the process's
// working folder. The dialog needs a single-threaded apartment. When the main thread is in one, the dialog shows right
// there and its own message loop serves the window. Otherwise (a multithreaded apartment, which miniaudio's WASAPI
// backend may have made it, or none) it shows on a short-lived thread with an apartment of its own, while the main
// thread processes the window's events until it returns: the dialog's thread sends its owner messages as it opens and
// closes, so the main thread never just blocks.

using namespace conjure;
using namespace conjure::platform;

namespace {

    /// <summary>
    /// Shows the dialog on this thread, whose apartment is single-threaded: the file-system path chosen, as UTF-8.
    /// </summary>
    [[nodiscard]] std::optional<std::string> show_dialog(HWND owner, const file_picker_request &request) {
        IFileOpenDialog *dialog = nullptr;
        const HRESULT created =
          CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (FAILED(created)) {
            CONJURE_LOG_WARN(LOG_PLATFORM, "file picker: no dialog (0x{:08X})", static_cast<u32>(created));
            return std::nullopt;
        }
        const bool folder = request.kind == file_picker_kind::PICK_FOLDER;
        FILEOPENDIALOGOPTIONS options = 0;
        (void) dialog->GetOptions(&options);
        options |= FOS_NOCHANGEDIR | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
        options |= folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST;
        (void) dialog->SetOptions(options);
        // The specs point into the strings, so the strings are all made (and never moved) before the first spec.
        std::vector<std::wstring> texts = {};
        texts.reserve(request.filters.size() * 2);
        for (const file_picker_filter &filter : request.filters) {
            texts.push_back(core::str::to_wide(filter.name));
            texts.push_back(core::str::to_wide(detail::filter_patterns(filter.extensions, ';')));
        }
        std::vector<COMDLG_FILTERSPEC> types = {};
        for (usize index = 0; index + 1 < texts.size(); index += 2) {
            types.push_back(COMDLG_FILTERSPEC{texts[index].c_str(), texts[index + 1].c_str()});
        }
        if (!folder && !types.empty()) {
            (void) dialog->SetFileTypes(static_cast<UINT>(types.size()), types.data());
        }
        // The shell parses only a whole path in its own separators; pick() made the folder absolute, the editor's '/'.
        if (!request.folder.empty()) {
            IShellItem *start = nullptr;
            const std::filesystem::path folderPath =
              std::filesystem::path(core::str::to_wide(request.folder)).make_preferred();
            if (SUCCEEDED(SHCreateItemFromParsingName(folderPath.c_str(), nullptr, IID_PPV_ARGS(&start)))) {
                (void) dialog->SetFolder(start);
                start->Release();
            }
        }
        std::optional<std::string> picked = std::nullopt;
        const HRESULT shown = dialog->Show(owner);
        IShellItem *item = nullptr;
        if (SUCCEEDED(shown) && SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                // In '/', as the editor keeps its paths (the Export dialog's own default is a generic_string()).
                picked = core::str::from_wide(std::filesystem::path(path).generic_wstring());
                CoTaskMemFree(path);
            }
            item->Release();
        } else if (FAILED(shown) && shown != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            CONJURE_LOG_WARN(LOG_PLATFORM, "file picker: the dialog failed (0x{:08X})", static_cast<u32>(shown));
        }
        dialog->Release();
        return picked;
    }
}

std::string detail::find_system_picker(const native_window_handle &owner, std::string &program) {
    (void) owner;
    (void) program;
    return {};
}

std::optional<std::string> detail::show_system_picker(
  window &owner,
  std::string_view program,
  const file_picker_request &request
) {
    (void) program;
    const HWND handle = static_cast<HWND>(owner.native_handle().window);
    APTTYPE apartment = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
    if (SUCCEEDED(CoGetApartmentType(&apartment, &qualifier)) &&
        (apartment == APTTYPE_STA || apartment == APTTYPE_MAINSTA)) {
        return show_dialog(handle, request);
    }
    std::optional<std::string> picked = std::nullopt;
    std::atomic<bool> done = false;
    picking_wait waiting(owner);
    core::jobs::dedicated_thread dialogThread("file picker", [&](std::stop_token) {
        const HRESULT initialised = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(initialised)) {
            picked = show_dialog(handle, request);
            CoUninitialize();
        } else {
            CONJURE_LOG_WARN(LOG_PLATFORM, "file picker: no apartment (0x{:08X})", static_cast<u32>(initialised));
        }
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire)) {
        waiting.wait(PICKER_WAIT_SECONDS);
    }
    dialogThread.join();
    return picked;
}
