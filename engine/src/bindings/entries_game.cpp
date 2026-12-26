#include "bindings/entry_support.h"

#include "conjure/core/hash.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"
#include "conjure/platform/user_directories.h"
#include "conjure/scripting/script_runtime.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::bindings::detail;

namespace {
    // Keep ordinary names recognisable. The hash distinguishes names the readable part loses.
    [[nodiscard]] std::string game_directory_name(std::string_view name) {
        const auto plain = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_';
        };
        const bool portable = name.size() <= 64 && core::vfs::path_utils::is_portable_name(name) &&
          std::ranges::all_of(name, [&](char c) { return plain(c) || c == ' ' || c == '.'; });
        if (portable) {
            return std::string(name);
        }
        std::string slug = {};
        for (const char c : name.substr(0, 32)) {
            slug.push_back(plain(c) ? c : '-');
        }
        return std::format("game-{}-{:016x}", slug, core::hash::fnv1a64(name));
    }
}

int32_t conjure::bindings::entries::save_get_directory(char *utf8, int32_t capacity) {
    constexpr native_function_id ID = native_function_id::save_get_directory;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    const auto &context = active_context();
    if (context.project == nullptr || context.config == nullptr) {
        return unavailable(ID, "project");
    }
    std::filesystem::path directory = {};
    if (context.config->editor) {
        const auto &root = context.project->root_directory();
        if (!root.is_absolute()) {
            return unavailable(ID, "editor project directory");
        }
        directory = root / ".conjure" / "play-data";
    } else {
        const auto config = platform::user_config_directory();
        if (!config.has_value()) {
            return fail_entry(ID, config.get_error());
        }
        directory = *config / "Games" / game_directory_name(context.project->description().name);
    }
    const auto bytes = directory.generic_u8string();
    const std::string_view path(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    return marshal::write_utf8(path, utf8, capacity);
}

int32_t conjure::bindings::entries::application_quit() {
    constexpr native_function_id ID = native_function_id::application_quit;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const auto &context = active_context();
    if (context.app == nullptr || context.config == nullptr) {
        return unavailable(ID, "application");
    }
    if (context.config->editor) {
        if (context.scripting == nullptr) {
            return unavailable(ID, "scripting");
        }
        context.scripting->request_play_stop();
    } else {
        context.app->request_quit();
    }
    return 0;
}
