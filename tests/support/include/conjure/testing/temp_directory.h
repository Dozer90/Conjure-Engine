#pragma once

#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <string_view>

// Scratch directories for tests (docs/design/08_testing.md 4.3). File I/O in tests happens here and
// nowhere else.
//
//   temp_directory directory = {};
//   CONJURE_REQUIRE_OK(directory.write_text("scene.json", "{}"));
//   auto loaded = document::parse_file(directory.file("scene.json"));

namespace conjure::testing {

    /// <summary>
    /// A unique, empty directory under environment().temporaryRoot (<build>/test_tmp/<executable>;
    /// the system temporary directory when no environment was installed), named &lt;prefix&gt;_&lt;8 hex
    /// digits&gt; (only the digits without a prefix) and deleted recursively on destruction. A name
    /// another instance or test process already holds is never reused. Removal failure is a WARN, not
    /// a test failure.
    /// </summary>
    class temp_directory {
        private:
            std::filesystem::path mPath = {};

        public:
            temp_directory();
            explicit temp_directory(std::string_view prefix);
            ~temp_directory();

            temp_directory(const temp_directory &) = delete;
            temp_directory &operator=(const temp_directory &) = delete;

        public:
            /// <summary>
            /// Absolute path of the directory.
            /// </summary>
            [[nodiscard]] const std::filesystem::path &path() const noexcept {
                return mPath;
            }

            /// <summary>
            /// Path of a file or sub-path inside the directory, its name in UTF-8; nothing is created.
            /// </summary>
            [[nodiscard]] std::filesystem::path file(std::string_view name) const;

            /// <summary>
            /// Creates (when missing) and returns a folder inside the directory named "projekt_ü_λ_日本": Latin-1, Greek
            /// and CJK characters, which no single legacy code page of Windows holds. The folder of a case that also
            /// runs on a project outside ASCII (code sweep F193). Fails the case when it cannot be created.
            /// </summary>
            [[nodiscard]] std::filesystem::path unicode() const;

            /// <summary>
            /// Creates (when missing) and returns a folder inside the directory past Windows' MAX_PATH, in its usual
            /// form: long_directory(*this, PAST_MAX_PATH). The folder of a case that also runs on a project in a deep
            /// folder (code sweep F190, F193); the case's own file calls take extended_length_path().
            /// </summary>
            [[nodiscard]] std::filesystem::path deep() const;

            /// <summary>
            /// Writes (or overwrites) a text file inside the directory, creating parent directories. Works past
            /// Windows' MAX_PATH: the calls go through extended_length_path(); messages name the classic path.
            /// </summary>
            [[nodiscard]] core::result<void> write_text(std::string_view name, std::string_view text) const;

            /// <summary>
            /// Writes a file inside the directory and returns its full path. Fails the case when the
            /// file cannot be written. Prefer write_text; this form exists for the older tests.
            /// </summary>
            std::filesystem::path write_file(std::string_view relativePath, std::string_view contents) const;
    };

    /// <summary>
    /// A unique, empty directory p&lt;pid&gt;_&lt;8 hex digits&gt; under &lt;temporary root&gt;/leaked_libraries/
    /// (the root temp_directory uses) for a shared library a case leaves mapped until the process exits:
    /// core::dynamic_library::leak(), or a FAULTED module's binary. Windows cannot delete a mapped file, so there
    /// the destructor's removal may fail and stays silent, and construction first removes what other processes left
    /// in leaked_libraries/ (a library a live process maps is locked and stays; a directory another live process
    /// has not loaded its library into yet can go, so cases using this do not run in parallel copies of one test
    /// program). Elsewhere a mapped file can be deleted and the destructor removes the directory.
    /// </summary>
    class leaked_library_directory {
        private:
            std::filesystem::path mPath = {};

        public:
            leaked_library_directory();
            ~leaked_library_directory();

            leaked_library_directory(const leaked_library_directory &) = delete;
            leaked_library_directory &operator=(const leaked_library_directory &) = delete;

        public:
            /// <summary>
            /// Absolute path of the directory.
            /// </summary>
            [[nodiscard]] const std::filesystem::path &path() const noexcept {
                return mPath;
            }
    };

    /// <summary>
    /// A folder length past Windows' MAX_PATH (260) with room for the files below it, for long_directory().
    /// </summary>
    inline constexpr usize PAST_MAX_PATH = 300;

    /// <summary>
    /// The form of a path that a test's own file calls use to reach a folder past Windows' MAX_PATH (260): on
    /// Windows the absolute, normalised path behind the extended-length prefix \\?\ (\\?\UNC\ for a share,
    /// \\server\share\...), and a path already in a literal form (\\?\, \\.\ or \??\) unchanged;
    /// elsewhere the path unchanged, since Linux and macOS have no such limit. A temp_directory writes its files
    /// and removes itself through this form, so a case may build a folder past the limit inside one.
    /// </summary>
    [[nodiscard]] std::filesystem::path extended_length_path(const std::filesystem::path &path);

    /// <summary>
    /// Creates and returns a folder below 'directory' whose absolute path has at least 'minimumLength'
    /// characters, made of 40-character segments, so a case can run past Windows' MAX_PATH (260). The path
    /// is returned in its classic form. Fails the case when the folder cannot be created.
    /// </summary>
    std::filesystem::path long_directory(const temp_directory &directory, usize minimumLength);

    /// <summary>
    /// Copies the program 'program' into 'directory' as 'name' plus the program's extension, with the program's
    /// permissions (the execute bit on Linux and macOS), and writes 'replay' beside it as '<copy>.replay': the file a
    /// copy of conjure_process_child takes its arguments from (tests/core/system/process_child.cpp), so the copy can
    /// stand in for another tool. Returns the copy's path; IO_FAILURE (core) when a file cannot be copied or written.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> replaying_copy(
      const temp_directory &directory,
      const std::filesystem::path &program,
      std::string_view name,
      std::string_view replay
    );
}
