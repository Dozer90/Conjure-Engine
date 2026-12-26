#pragma once

#include <filesystem>
#include <string>

// A file the operating system refuses to say anything about, for a case that must not take "cannot tell" for
// "nothing there":
//
//   const uninspectable_file hidden(directory.file("project/project.json"));
//   REQUIRE_MESSAGE(hidden.failure().empty(), hidden.failure());

namespace conjure::testing {

    /// <summary>
    /// Makes asking what is at a path fail for one scope, with elevated rights too, and without an answer that means
    /// "not found". On Windows the file and its folder are there and grant nobody anything; elsewhere the folder is a
    /// link that leads back to itself. The parent of that folder must exist, and the folder itself must not. The
    /// destructor gives the rights back, so that a temp_directory can remove what is left.
    /// </summary>
    class uninspectable_file {
        private:
            std::filesystem::path mFile = {};
            std::string mFailure = {};

        public:
            explicit uninspectable_file(std::filesystem::path file);
            ~uninspectable_file();

            uninspectable_file(const uninspectable_file &) = delete;
            uninspectable_file &operator=(const uninspectable_file &) = delete;

        public:
            /// <summary>
            /// Why the path could not be made this way, or an empty string.
            /// </summary>
            [[nodiscard]] const std::string &failure() const noexcept;
    };

}
