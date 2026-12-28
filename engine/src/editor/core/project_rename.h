#pragma once

#include "conjure/core/result.h"
#include "conjure/core/vfs/native_file_system.h"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <vector>

namespace conjure::editor {

    // One window request, shared unchanged across trust, unsaved work, and the frame boundary.
    // No protocol value can construct or confirm it.
    struct project_rename {
        std::filesystem::path source = {};
        std::filesystem::path target = {};
        std::filesystem::path assets = {};      // the folder the project keeps its assets in, which can lie elsewhere
        core::vfs::native_file_identity folder = {};
        core::vfs::native_file_identity file = {};
        std::vector<std::byte> bytes = {};

        // No offer for a .cnjr or a cooked game. Inspecting a source creates nothing in its folder.
        [[nodiscard]] static core::result<std::shared_ptr<const project_rename>> inspect(
          const std::filesystem::path &selected
        );

        [[nodiscard]] core::result<void> verify(bool moved = false) const;
        [[nodiscard]] core::result<void> commit() const;
    };
}
