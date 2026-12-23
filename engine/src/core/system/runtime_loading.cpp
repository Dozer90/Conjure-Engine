// The runtime-loading gate (docs/CONVENTIONS.md section 9, #222): the startup window, the export's listing and the
// identity check that admit() applies before any runtime-loaded component is opened.

#include "conjure/core/runtime_loading.h"

#include "core/system/system_internal.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/vfs/native_file_system.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <format>
#include <memory>
#include <mutex>
#include <span>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::core;

namespace {

    constexpr std::array<std::string_view, static_cast<usize>(runtime_component::COUNT)> COMPONENT_NAMES = {
        "csharp_runtime",
        "game_module",
        "freetype",
        "graphics_api_loader",
        "window_system",
        "audio_backend",
    };

    // The bytes file_identity() reads at a time.
    constexpr usize IDENTITY_CHUNK_BYTES = 64 * 1024;

    std::atomic<bool> sWindowOpen = true;
    std::atomic<bool> sEnforced = CONJURE_DISTRIBUTION != 0;

    // The listing is replaced whole and read under the lock; admit() copies what it needs before it hashes a file.
    std::mutex sListingMutex = {};
    bool sHasListing = false;
    std::filesystem::path sExportRoot = {};
    std::vector<runtime_component_listing> sListed = {};

    [[nodiscard]] std::string display(runtime_component component) {
        const std::string_view name = runtime_component_name(component);
        return name.empty() ? std::format("component {}", static_cast<u32>(component)) : std::string(name);
    }

    [[nodiscard]] std::string display(const std::filesystem::path &file) {
        return file.empty() ? std::string("(chosen by the library)") : detail::path_to_utf8(file);
    }

    [[nodiscard]] error refused(runtime_component component, const std::filesystem::path &file, std::string_view why) {
        return make_error(
          error_code::PERMISSION_DENIED,
          "runtime loading refused {} '{}': {} (docs/CONVENTIONS.md section 9)",
          display(component),
          display(file),
          why
        );
    }

    /// <summary>
    /// True when 'file' names the listed file 'listed' (both existing and the same file, or equal as normal paths).
    /// </summary>
    [[nodiscard]] bool same_file(const std::filesystem::path &file, const std::filesystem::path &listed) {
        std::error_code failure = {};
        if (std::filesystem::equivalent(native_path(file), native_path(listed), failure) && !failure) {
            return true;
        }
        const std::filesystem::path absoluteFile = std::filesystem::absolute(file, failure).lexically_normal();
        const std::filesystem::path absoluteListed = std::filesystem::absolute(listed, failure).lexically_normal();
        return absoluteFile == absoluteListed;
    }

    /// <summary>
    /// The path a location check compares: the canonical form of what exists of 'path' (real names and case), else
    /// its absolute normal form.
    /// </summary>
    [[nodiscard]] std::filesystem::path comparable(const std::filesystem::path &path) {
        std::error_code failure = {};
        std::filesystem::path resolved = display_path(std::filesystem::weakly_canonical(native_path(path), failure));
        if (failure) {
            failure.clear();
            resolved = std::filesystem::absolute(path, failure);
        }
        return resolved.lexically_normal();
    }

    /// <summary>
    /// True when a listed system component may load 'file': nothing (the library picks its files), a bare name (the
    /// loader looks in the system's libraries only), or a path outside the exported folder 'exportRoot'. A file
    /// inside the export is never a system component, so one placed there cannot pass as the installed runtime.
    /// </summary>
    [[nodiscard]] bool is_system_location(const std::filesystem::path &file, const std::filesystem::path &exportRoot) {
        if (file.empty() || !file.has_parent_path()) {
            return true;
        }
        const std::filesystem::path relative = comparable(file).lexically_relative(comparable(exportRoot));
        return relative.empty() || *relative.begin() == "..";
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Public functions

std::string_view conjure::core::runtime_component_name(runtime_component component) noexcept {
    const usize index = static_cast<usize>(component);
    if (index >= COMPONENT_NAMES.size()) {
        return {};
    }
    return COMPONENT_NAMES[index];
}

std::optional<runtime_component> conjure::core::runtime_component_from_name(std::string_view name) noexcept {
    for (usize index = 0; index < COMPONENT_NAMES.size(); ++index) {
        if (COMPONENT_NAMES[index] == name) {
            return static_cast<runtime_component>(index);
        }
    }
    return std::nullopt;
}

void conjure::core::runtime_loading::open_startup_window() noexcept {
    sWindowOpen.store(true, std::memory_order_release);
}

void conjure::core::runtime_loading::close_startup_window() noexcept {
    sWindowOpen.store(false, std::memory_order_release);
}

bool conjure::core::runtime_loading::is_startup_window_open() noexcept {
    return sWindowOpen.load(std::memory_order_acquire);
}

void conjure::core::runtime_loading::set_listing(
  std::filesystem::path exportRoot,
  std::vector<runtime_component_listing> listed
) {
    const std::scoped_lock lock(sListingMutex);
    sHasListing = true;
    sExportRoot = std::move(exportRoot);
    sListed = std::move(listed);
}

void conjure::core::runtime_loading::clear_listing() {
    const std::scoped_lock lock(sListingMutex);
    sHasListing = false;
    sExportRoot.clear();
    sListed.clear();
}

bool conjure::core::runtime_loading::has_listing() {
    const std::scoped_lock lock(sListingMutex);
    return sHasListing;
}

void conjure::core::runtime_loading::set_enforced(bool enforced) noexcept {
    sEnforced.store(enforced, std::memory_order_release);
}

bool conjure::core::runtime_loading::is_enforced() noexcept {
    return sEnforced.load(std::memory_order_acquire);
}

result<void> conjure::core::runtime_loading::admit(runtime_component component, const std::filesystem::path &file) {
    if (!is_enforced()) {
        return {};
    }
    if (runtime_component_name(component).empty()) {
        return refused(component, file, "it is not an entry of the allowlist");
    }
    if (!is_startup_window_open()) {
        return refused(component, file, "components load only at startup, never mid-game");
    }

    bool hasListing = false;
    std::filesystem::path exportRoot = {};
    std::vector<runtime_component_listing> entries = {};
    {
        const std::scoped_lock lock(sListingMutex);
        hasListing = sHasListing;
        exportRoot = sExportRoot;
        for (const runtime_component_listing &listed : sListed) {
            if (listed.component == component) {
                entries.push_back(listed);
            }
        }
    }
    if (!hasListing) {
        // A run from sources lists nothing and loads every component (doc 19 D64).
        return {};
    }
    if (entries.empty()) {
        return refused(component, file, "the export does not list it");
    }

    bool listsFiles = false;
    bool listsSystem = false;
    for (const runtime_component_listing &entry : entries) {
        if (entry.file.empty()) {
            // A system component: its loader checks what it opened (the class comment), and it never comes from
            // the exported folder.
            if (entry.identity == SYSTEM_IDENTITY) {
                listsSystem = true;
                if (is_system_location(file, exportRoot)) {
                    return {};
                }
            }
            continue;
        }
        listsFiles = true;
        const std::filesystem::path listedPath = exportRoot / entry.file;
        if (file.empty() || !same_file(file, listedPath)) {
            continue;
        }
        CONJURE_TRY_ASSIGN(const std::string identity, file_identity(file));
        if (identity != entry.identity) {
            return refused(
              component,
              file,
              std::format("its identity {} is not the {} the export recorded", identity, entry.identity)
            );
        }
        CONJURE_LOG_DEBUG(LOG_CORE, "runtime loading admitted {} '{}'", display(component), display(file));
        return {};
    }
    if (listsFiles) {
        return refused(component, file, "the export lists other files for it");
    }
    if (listsSystem) {
        return refused(component, file, "the export lists it as a system component, which never loads from the export");
    }
    return refused(component, file, "the export lists it without a usable identity");
}

result<std::string> conjure::core::runtime_loading::file_identity(const std::filesystem::path &file) {
    std::error_code failure = {};
    if (!std::filesystem::is_regular_file(native_path(file), failure)) {
        return make_error(error_code::NOT_FOUND, "'{}' is not a file", detail::path_to_utf8(file));
    }
    const std::filesystem::path absolute = std::filesystem::absolute(file, failure);
    if (failure) {
        return make_error(
          error_code::IO_FAILURE,
          "'{}' has no absolute path: {}",
          detail::path_to_utf8(file),
          system_error_message(failure)
        );
    }
    vfs::native_file_system directory(absolute.parent_path(), true);
    const std::string name = detail::path_to_utf8(absolute.filename());
    result<std::unique_ptr<vfs::file>> opened = directory.open_read(name);
    if (!opened.has_value()) {
        return make_error(
          error_code::IO_FAILURE,
          "'{}' cannot be read for its identity: {}",
          detail::path_to_utf8(file),
          opened.get_error().message()
        );
    }
    vfs::file &reader = *opened.value();
    std::vector<std::byte> chunk(IDENTITY_CHUNK_BYTES);
    u64 hash = hash::FNV1A64_OFFSET_BASIS;
    u64 offset = 0;
    const u64 size = reader.size();
    while (offset < size) {
        CONJURE_TRY_ASSIGN(const usize read, reader.read_at(offset, std::span<std::byte>(chunk)));
        if (read == 0) {
            return make_error(error_code::IO_FAILURE, "'{}' ended early", detail::path_to_utf8(file));
        }
        hash = hash::fnv1a64(std::span<const std::byte>(chunk.data(), read), hash);
        offset += read;
    }
    return std::format("fnv1a64:{:016x}", hash);
}
