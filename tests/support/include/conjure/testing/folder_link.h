#pragma once

#include "conjure/testing/temp_directory.h"

#include <filesystem>
#include <string>

// A folder reached through a link, as a user or a tool might make one, for a case that must follow it or must not:
//
//   const std::string failure = link_folder(directory.file("target"), directory.file("link"));
//   REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);

namespace conjure::testing {

    /// <summary>
    /// Links &lt;link&gt; to the folder &lt;target&gt;: a junction on Windows, which any account can make (creating a
    /// symbolic link there needs administrator rights or developer mode; std::filesystem cannot make a junction, so
    /// cmd's mklink /J does), a symbolic link elsewhere. Returns why the link could not be made, or an empty string.
    /// </summary>
    [[nodiscard]] std::string link_folder(const std::filesystem::path &target, const std::filesystem::path &link);

    /// <summary>
    /// link_folder() for a &lt;link&gt; whose path may be past Windows' MAX_PATH, where cmd makes no junction: the link
    /// is made in &lt;directory&gt;, which must be on the same volume, and moved to its place. &lt;target&gt; is a
    /// short absolute path. Returns why the link could not be made, or an empty string.
    /// </summary>
    [[nodiscard]] std::string link_folder_at_any_depth(
      const temp_directory &directory,
      const std::filesystem::path &target,
      const std::filesystem::path &link
    );

}
