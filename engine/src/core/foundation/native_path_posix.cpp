// POSIX backend of native_path.h: Linux and macOS have no classic path limit like Windows' MAX_PATH below their
// PATH_MAX, so every path is used as given.

#include "conjure/core/native_path.h"

std::filesystem::path conjure::core::native_path(const std::filesystem::path &path) {
    return path;
}

std::filesystem::path conjure::core::native_walk_root(const std::filesystem::path &path) {
    return path;
}

std::filesystem::path conjure::core::display_path(const std::filesystem::path &path) {
    return path;
}

std::filesystem::path conjure::core::canonical_path(const std::filesystem::path &path, std::error_code &error) {
    error.clear();
    if (path.empty()) {
        return path;
    }
    // Absolute first: weakly_canonical leaves a relative path relative when nothing of it exists.
    const std::filesystem::path absolute = std::filesystem::absolute(path, error);
    if (error) {
        return {};
    }
    return std::filesystem::weakly_canonical(absolute, error);
}
