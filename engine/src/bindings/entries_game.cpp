#include "bindings/entry_support.h"

#include "conjure/core/hash.h"
#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/project.h"
#include "conjure/platform/user_directories.h"
#include "conjure/platform/window.h"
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
    constexpr int32_t PLAY_OVERRIDE = 1;

    [[nodiscard]] math::uvec2 game_window_size(const platform::window &window) noexcept {
        const math::uvec2 size = window.window_size();
        return window.is_minimised() || size.x == 0 || size.y == 0 ? window.windowed_size() : size;
    }

    [[nodiscard]] const engine::window_settings &game_window_defaults(const binding_context &context) {
        return context.project != nullptr ? context.project->description().window : context.config->window;
    }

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

int32_t conjure::bindings::entries::window_get_state(int32_t *width, int32_t *height, int32_t *fullscreen) {
    constexpr native_function_id ID = native_function_id::window_get_state;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (width == nullptr || height == nullptr || fullscreen == nullptr) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "window state");
    }
    const auto &context = active_context();
    if (context.config == nullptr || (!context.config->editor && context.window == nullptr)) {
        return unavailable(ID, "window");
    }
    if (context.config->editor) {
        const auto &settings = game_window_defaults(context);
        *width = static_cast<int32_t>(settings.width);
        *height = static_cast<int32_t>(settings.height);
        *fullscreen = settings.fullscreen ? 1 : 0;
    } else {
        const auto size = game_window_size(*context.window);
        *width = static_cast<int32_t>(size.x);
        *height = static_cast<int32_t>(size.y);
        *fullscreen = context.window->is_fullscreen() ? 1 : 0;
    }
    return 0;
}

int32_t conjure::bindings::entries::window_get_title(char *utf8, int32_t capacity) {
    constexpr native_function_id ID = native_function_id::window_get_title;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (capacity < 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "capacity");
    }
    const auto &context = active_context();
    if (context.config == nullptr || (!context.config->editor && context.window == nullptr)) {
        return unavailable(ID, "window");
    }
    const std::string_view title = context.config->editor ? std::string_view(game_window_defaults(context).title) :
                                                           context.window->title();
    return marshal::write_utf8(title, utf8, capacity);
}

int32_t conjure::bindings::entries::window_set_title(const char *utf8, int32_t length) {
    constexpr native_function_id ID = native_function_id::window_set_title;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    const auto text = marshal::read_utf8(utf8, length);
    if (!text.has_value()) {
        return fail_entry(ID, text.get_error());
    }
    if (text->find('\0') != std::string_view::npos || !core::str::is_valid_utf8(*text)) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "title must be UTF-8 without a null character");
    }
    const auto &context = active_context();
    if (context.config == nullptr || (!context.config->editor && context.window == nullptr)) {
        return unavailable(ID, "window");
    }
    if (context.config->editor) {
        return PLAY_OVERRIDE;
    }
    if (context.window->title() != *text) {
        context.window->set_title(*text);
    }
    return 0;
}

int32_t conjure::bindings::entries::window_set_size(int32_t width, int32_t height) {
    constexpr native_function_id ID = native_function_id::window_set_size;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (width <= 0 || height <= 0) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "window dimensions must be positive");
    }
    const auto &context = active_context();
    if (context.config == nullptr || (!context.config->editor && context.window == nullptr)) {
        return unavailable(ID, "window");
    }
    if (context.config->editor) {
        return PLAY_OVERRIDE;
    }
    const math::uvec2 size(static_cast<u32>(width), static_cast<u32>(height));
    if (game_window_size(*context.window) != size && !context.window->is_fullscreen()) {
        context.window->set_size(size);
    }
    return 0;
}

int32_t conjure::bindings::entries::window_set_fullscreen(int32_t fullscreen) {
    constexpr native_function_id ID = native_function_id::window_set_fullscreen;
    CONJURE_BINDINGS_GUARD_STATUS(ID);
    if (fullscreen != 0 && fullscreen != 1) {
        return fail_entry(ID, bindings_error::INVALID_ARGUMENT, "fullscreen must be 0 or 1");
    }
    const auto &context = active_context();
    if (context.config == nullptr || (!context.config->editor && context.window == nullptr)) {
        return unavailable(ID, "window");
    }
    if (context.config->editor) {
        return PLAY_OVERRIDE;
    }
    const bool requested = fullscreen != 0;
    if (context.window->is_fullscreen() != requested) {
        u32 monitor = 0;
        if (requested) {
            monitor = engine::monitor_at(
              context.window->monitors(),
              context.window->position(),
              game_window_size(*context.window)
            ).value_or(0u);
        }
        const auto changed = context.window->set_fullscreen(requested, monitor);
        if (!changed.has_value()) {
            return fail_entry(ID, changed.get_error());
        }
    }
    return 0;
}
