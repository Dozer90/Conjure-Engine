#include "core/foundation/console_output.h"

#include <Windows.h>
#include <io.h>

#include <cstdio>

namespace {
    constexpr DWORD COLOUR_MODE = ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;

    struct changed_mode {
        HANDLE handle = nullptr;
        DWORD added = 0;
    };

    // Console modes belong to the screen buffer. stdout and stderr can be separate handles to the
    // same buffer. Share the changes across all automatic sinks and undo them only for the last one.
    // The logger can use this from global constructors and destructors, including the built-in sink's.
    struct console_modes {
        SRWLOCK lock = SRWLOCK_INIT;
        conjure::usize users = 0;
        changed_mode output = {};
        changed_mode error = {};
    };

    constinit console_modes sModes = {};

    HANDLE stream_handle(std::FILE *stream) noexcept {
        // In a GUI process the CRT can return -2 for a stream with no console.
        const int descriptor = _fileno(stream);
        if (descriptor < 0) {
            return nullptr;
        }
        const auto handle = _get_osfhandle(descriptor);
        return handle == -1 ? nullptr : reinterpret_cast<HANDLE>(handle);
    }

    changed_mode enable_colour(std::FILE *stream) noexcept {
        const HANDLE handle = stream_handle(stream);
        DWORD mode = 0;
        CONSOLE_SCREEN_BUFFER_INFO info = {};
        if (handle == nullptr || !GetConsoleMode(handle, &mode) || !GetConsoleScreenBufferInfo(handle, &info)) {
            return {};
        }
        if ((mode & COLOUR_MODE) == COLOUR_MODE) {
            return {};
        }

        // Keep the original buffer accessible even if the program redirects this stream later.
        HANDLE saved = nullptr;
        const HANDLE process = GetCurrentProcess();
        if (!DuplicateHandle(process, handle, process, &saved, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            return {};
        }
        if (!SetConsoleMode(saved, mode | COLOUR_MODE)) {
            CloseHandle(saved);
            return {};
        }
        return {.handle = saved, .added = COLOUR_MODE & ~mode};
    }

    void restore_colour(changed_mode &change) noexcept {
        if (change.handle == nullptr) {
            return;
        }
        // Preserve unrelated flags that a console host may have changed meanwhile.
        DWORD mode = 0;
        if (GetConsoleMode(change.handle, &mode)) {
            SetConsoleMode(change.handle, mode & ~change.added);
        }
        CloseHandle(change.handle);
        change = {};
    }
}

bool conjure::core::detail::acquire_console_colour() noexcept {
    // A zero-sized query includes the terminator in the required length.
    if (GetEnvironmentVariableW(L"NO_COLOR", nullptr, 0) > 1) {
        return false;
    }
    AcquireSRWLockExclusive(&sModes.lock);
    if (sModes.users == 0) {
        sModes.output = enable_colour(stdout);
        sModes.error = enable_colour(stderr);
    }
    ++sModes.users;
    ReleaseSRWLockExclusive(&sModes.lock);
    return true;
}

void conjure::core::detail::release_console_colour() noexcept {
    AcquireSRWLockExclusive(&sModes.lock);
    --sModes.users;
    if (sModes.users == 0) {
        restore_colour(sModes.error);
        restore_colour(sModes.output);
    }
    ReleaseSRWLockExclusive(&sModes.lock);
}

bool conjure::core::detail::supports_console_colour(std::FILE *stream) noexcept {
    const HANDLE handle = stream_handle(stream);
    DWORD mode = 0;
    return handle != nullptr && GetConsoleMode(handle, &mode) && (mode & COLOUR_MODE) == COLOUR_MODE;
}
