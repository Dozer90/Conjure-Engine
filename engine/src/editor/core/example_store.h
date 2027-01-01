#pragma once

#include "editor/core/example_transfer.h"
#include "editor/core/starter_content.h"

#include "conjure/editor/example_packs.h"

#include "conjure/core/file_lock.h"

#include <memory>
#include <stop_token>
#include <utility>

namespace conjure::editor::starter {
    [[nodiscard]] core::result<std::string> installed(const std::filesystem::path &folder, std::string_view path);
    [[nodiscard]] std::string_view unavailable(const item &entry);
}

namespace conjure::editor::examples {

    struct part {
        std::string path = {};
        std::string digest = {};
        usize size = 0;
        usize item = 0;
        bool bundled = false;
    };

    // Read only from the editor installation. Nothing in the downloaded bytes specifies a path or a length.
    struct definition {
        example_pack entry = {};
        std::string tag = {};
        std::string digest = {};
        std::vector<part> files = {};
        starter::catalogue content = {}; // template first, then its items
    };

    [[nodiscard]] core::result<std::vector<definition>> catalogue(const std::filesystem::path &engine);

    // One held lock per selected pack. Keep them through publication of the new project.
    struct lease {
        core::file_lock lock = {};

        explicit lease(core::file_lock handle) : lock(std::move(handle)) {}
        lease(lease &&) noexcept = default;
        lease(const lease &) = delete;
        lease &operator=(const lease &) = delete;
        lease &operator=(lease &&) = delete;
        ~lease();
    };

    [[nodiscard]] core::result<starter::catalogue> for_creation(
      const editor_context &context,
      std::string_view project,
      const starter::choices &picked,
      std::vector<lease> &held
    );

    [[nodiscard]] std::string archive_name(const definition &pack);
    [[nodiscard]] core::result<void> transfer(
      const std::filesystem::path &engine,
      const definition &pack,
      const source &fetch,
      receiver &output
    );
    [[nodiscard]] core::result<void> unpack(
      core::vfs::file_system &stage,
      const definition &pack,
      std::string_view payload,
      std::stop_token stop
    );
    [[nodiscard]] core::result<lease> acquire(const std::filesystem::path &root, const definition &pack);
    [[nodiscard]] core::result<void> install(
      const std::filesystem::path &engine,
      const std::filesystem::path &root,
      const definition &pack,
      const source &fetch,
      receiver &output
    );
    [[nodiscard]] std::unique_ptr<example_packs> open(
      const std::filesystem::path &engine,
      const std::filesystem::path &config,
      source fetch
    );
}
