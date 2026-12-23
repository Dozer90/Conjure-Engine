#pragma once

#include "conjure/modules/module_abi.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>

// The shared-library half of load_one (docs/design/07_modules.md 3.3): everything that happens
// before any C++ object crosses into the module. Every failure here is side-effect free except for
// a closed library handle.

namespace conjure::modules::detail {

    struct opened_binary {
        core::dynamic_library library = {};
        conjure_module_entry_fn entry = nullptr;
        std::filesystem::path loadedPath = {};      // the shadow copy when one was made
    };

    /// <summary>
    /// The checks a native load makes before it copies or opens anything: SHARED_LIBRARIES_DISABLED when
    /// desc.allowSharedLibraries is off, else BINARY_NOT_FOUND when 'binaryPath' is not a regular file (looked up
    /// in its extended-length form, conjure/core/native_path.h); the message names the module and the path.
    /// </summary>
    [[nodiscard]] core::result<void> check_module_binary(
      const module_manifest &manifest,
      const std::filesystem::path &binaryPath,
      const module_manager_desc &desc
    );

    /// <summary>
    /// Runs check_module_binary, shadow copies the binary to
    /// &lt;shadowDirectory&gt;/&lt;name&gt;/&lt;copyIndex&gt;/ when 'shadowDirectory' (the manager's
    /// instance folder) is not empty (an empty one opens the binary in place; an empty one while
    /// desc.shadowCopyBinaries is on is asserted once the host loads shared libraries and the binary exists),
    /// opens it, looks up the two entry symbols, runs describe() and compares the ABI signature and name with the
    /// manifest. A path past Windows' classic limit is opened in its extended-length form (conjure/core/native_path.h).
    /// SHARED_LIBRARIES_DISABLED, BINARY_NOT_FOUND, BINARY_COPY_FAILED, BINARY_LOAD_FAILED (naming the
    /// path in its classic form, and its length and MAX_PATH for such a path on Windows),
    /// ENTRY_SYMBOL_MISSING, ABI_MISMATCH or NAME_MISMATCH on failure. A failure after a
    /// complete copy removes that copy's folder; a copy that failed halfway stays until the instance folder goes.
    /// </summary>
    [[nodiscard]] core::result<opened_binary> open_module_binary(
      const module_manifest &manifest,
      const std::filesystem::path &binaryPath,
      const module_manager_desc &desc,
      const std::filesystem::path &shadowDirectory,
      u32 copyIndex
    );
}
