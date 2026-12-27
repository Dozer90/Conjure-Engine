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

    std::filesystem::path player_log_file(const std::filesystem::path &state, std::string_view name) {
        if (!state.is_absolute()) {
            return {};
        }
        const std::string key = std::format("{}-{:016x}", engine::game_file_stem(name), core::hash::fnv1a64(name));
        const auto folder = state / "games" / std::u8string(key.begin(), key.end());
        // The user's home or state location may be on another drive. Follow that layout up to Conjure.
        std::error_code parentError = {};
        std::filesystem::create_directories(core::native_path(state.parent_path()), parentError);
        if (parentError) {
            return {};
        }
        // Only the three directories owned by the game and the log itself must be free of links.
        for (const auto &current : {state, state / "games", folder}) {
            auto kind = core::vfs::native_kind_of(current);
            if (!kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
                // A simultaneous launch can create this folder between the two checks.
                std::error_code ignored = {};
                std::filesystem::create_directory(core::native_path(current), ignored);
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
