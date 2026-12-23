#pragma once

#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <system_error>

// Paths past Windows' classic limit (code sweep F190). A Win32 call refuses the usual form of a path of MAX_PATH (260)
// characters or more, CreateDirectoryW one of 248 or more, and the loader fails a library with an embedded manifest
// (every MSVC build of a module) from about 250 characters on, even in a process that opted into long paths. All of
// them take the extended-length form (\\?\C:\..., \\?\UNC\server\share\...) up to about 32,767 characters.
//
// So a path is stored, compared, shown and written to files in its usual form, and turned into the form the system
// takes only where it is handed to a file, folder or library call:
//
//   if (std::filesystem::exists(core::native_path(folder / "project.json"), error)) { ... }
//
// The system hands the extended-length form back from a walk or a canonical path; display_path() takes the prefix off
// again. The functions of conjure/core/vfs/native_file_system.h, json::document's file functions, file_lock, image and
// the log file take a path in its usual form and do this themselves. Linux and macOS have no such limit: there every
// function returns the path unchanged. The programs do not declare longPathAware in their manifests: that works only
// on a PC whose owner turned long paths on in Windows, and there it would hide a call that forgot this header.

namespace conjure::core {

    /// <summary>
    /// The length (in UTF-16 code units) from which native_path() returns the extended-length form on Windows: the
    /// limit of CreateDirectoryW, the lowest one, which is also below the loader's limit for a library with a manifest.
    /// </summary>
    inline constexpr usize EXTENDED_PATH_THRESHOLD = 248;

    /// <summary>
    /// The form of 'path' a file, folder or library call takes whatever its length. Windows: when the path or its
    /// absolute form has EXTENDED_PATH_THRESHOLD characters or more, it is returned absolute, normalised (no "." or
    /// "..", backslashes) and with the extended-length prefix (\\?\, or \\?\UNC\ for a share). A path already in a
    /// literal form (\\?\, \\.\ or \??\, or one the standard library completes to such a form, as it does
    /// "//?/C:/...") is only normalised, since Windows takes those as they are. Any other path is returned unchanged.
    /// Linux and macOS: the path unchanged. Callable from any thread.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path native_path(const std::filesystem::path &path);

    /// <summary>
    /// Like native_path() without the length threshold, for calls that go on below the path (a recursive walk,
    /// remove_all, a recursive copy, a listing whose entries are used as they come): a short root can hold an entry
    /// past the limit, and a walk that started from the usual form ends there. Windows: the absolute, normalised,
    /// extended-length form of any path. Linux and macOS: the path unchanged. Callable from any thread.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path native_walk_root(const std::filesystem::path &path);

    /// <summary>
    /// The usual form of a path a system call handed back: the one to compare, show to a person, write to a file or
    /// give to another program. Windows: \\?\C:\... becomes C:\... and \\?\UNC\server\share\... becomes
    /// \\server\share\...; a path that has no usual form (\\.\, a volume name) and every other path is returned
    /// unchanged. Linux and macOS: the path unchanged. Callable from any thread.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path display_path(const std::filesystem::path &path);

    /// <summary>
    /// The path the file system knows 'path' by, in its usual form and whatever its length: absolute, with links
    /// resolved and names spelled as on disk in the part that exists, the missing rest appended as written. For
    /// comparing paths and for asking whether one lies inside another. A link to something missing counts as missing.
    /// The path that was given does not have to exist; an empty one stays empty. When the system cannot answer for
    /// another reason (no permission, a drive that is not ready) 'error' says so and the result is empty; otherwise
    /// 'error' is cleared. Use this in place of std::filesystem::weakly_canonical: given the extended-length form of a
    /// file that is not there yet, Microsoft's drops the prefix and goes on from the wrong folder.
    /// Callable from any thread.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path canonical_path(
      const std::filesystem::path &path,
      std::error_code &error
    );
}
