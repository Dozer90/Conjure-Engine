#include "runtime_platform.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>

namespace conjure::runtime {

    namespace {

        /// <summary>
        /// Makes 'folder' and the parents it lacks. What is there already stays as it is, a link included; what
        /// cannot be made is left to the caller's own look at the folder.
        /// </summary>
        void make_missing_folders(const std::filesystem::path &folder) {
            const auto kind = core::vfs::native_kind_of(folder);
            if (kind.has_value() || kind.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return;
            }
            if (folder.has_relative_path()) {
                make_missing_folders(folder.parent_path());
            }
            // Another player starting at the same time may have made it first.
            (void) core::vfs::create_native_directory(folder);
        }
    }

    std::filesystem::path player_log_file(const std::filesystem::path &state, std::string_view name) {
        if (!state.is_absolute()) {
            return {};
        }
        const std::string key = std::format("{}-{:016x}", engine::game_file_stem(name), core::hash::fnv1a64(name));
        const auto folder = state / "games" / std::u8string(key.begin(), key.end());
        // The user's home or state location may be on another drive. Follow that layout up to Conjure.
        make_missing_folders(state.parent_path());
        // Only the three directories owned by the game and the log itself must be free of links.
        for (const auto &current : {state, state / "games", folder}) {
            auto kind = core::vfs::native_kind_of(current);
            if (!kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
                // A simultaneous launch can create this folder between the two checks.
                (void) core::vfs::create_native_directory(current);
                kind = core::vfs::native_kind_of(current);
            }
            if (!kind.has_value() || kind.value() != core::vfs::native_entry_kind::DIRECTORY) {
                return {};
            }
        }
        const auto file = folder / "conjure_runtime.log";
        const auto kind = core::vfs::native_kind_of(file);
        if (kind.has_value()) {
            std::error_code error = {};
            if (kind.value() != core::vfs::native_entry_kind::REGULAR_FILE
                || std::filesystem::hard_link_count(core::native_path(file), error) != 1 || error) {
                return {};
            }
        } else if (kind.get_error().generic_code() != core::error_code::NOT_FOUND) {
            return {};
        }
        // Probe without truncating. A player must still be able to start with no writable log.
        const core::file_log_sink probe(file, false);
        return probe.is_open() ? file : std::filesystem::path();
    }
}
