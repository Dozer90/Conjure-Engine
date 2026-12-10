#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The runtime-loading gate (docs/CONVENTIONS.md section 9, #222). A Distribution build loads code at run time only
// from the allowlist of runtime-loaded components in tools/portability/runtime_components.json, which
// CONVENTIONS.md section 9 links, and each listed component only
//
//   - at startup: between open_startup_window() and close_startup_window(), which the application of the runtime
//     host calls around its startup steps; the window is open from the start of the process until the first close,
//     so processes that are no runtime host (the tests) keep it open;
//   - when the export lists it: an exported project.json names its runtime components (project_description
//     runtimeComponents), and a project that names them installs the list with set_listing(); a run from sources
//     lists nothing and loads every component (doc 19 D64);
//   - after its identity check: a listed file is hashed (file_identity()) and must match the identity the export
//     recorded; a listed system component (no file) comes from the system, never from the exported folder, and is
//     checked by its loader once loaded (the Vulkan loader's vkGetInstanceProcAddr, hostfxr's exports).
//
// Every site that loads a component asks admit() first and loads nothing when it refuses. tools/check_portability.py
// fails CI when a loading call is not one of the listed sites or does not ask admit() for its component.
//
// The gate is enforced by default in Distribution builds only; Debug and Development builds (the editor, hot
// reload, the tests) admit everything. set_enforced() exists for the tests: shipped code never calls it, which the
// check enforces too. Thread-safe: every function may be called from any thread.
//
//   CONJURE_TRY(runtime_loading::admit(runtime_component::GAME_MODULE, binaryPath));
//   CONJURE_TRY_ASSIGN(dynamic_library library, dynamic_library::load(binaryPath));

namespace conjure::core {

    /// <summary>
    /// The entries of the allowlist of runtime-loaded components that engine code loads itself. The names and order
    /// follow tools/portability/runtime_components.json; the window-system libraries of GLFW and the audio backends
    /// of miniaudio, which those libraries load from the platform and audio startup, are entries of that list too.
    /// </summary>
    enum class runtime_component : u8 {
        CSHARP_RUNTIME = 0,         // the .NET host (hostfxr) and through it the game's managed assemblies
        GAME_MODULE = 1,            // a native module the export lists (the game module and its native modules)
        FREETYPE = 2,               // conjure_freetype (doc 19 D64)
        GRAPHICS_API_LOADER = 3,    // the system's Vulkan loader
        WINDOW_SYSTEM = 4,          // the window-system libraries GLFW loads (X11, Wayland, xkbcommon, ...)
        AUDIO_BACKEND = 5,          // the operating-system audio libraries miniaudio loads (ALSA, PulseAudio, ...)
        COUNT = 6
    };

    /// <summary>
    /// One runtime component an export lists. 'file' is relative to the exported folder ("modules/game/bin/...")
    /// and empty for a system component, which the operating system or the installed .NET provides; 'identity' is
    /// file_identity() of that file, or "system".
    /// </summary>
    struct runtime_component_listing {
        runtime_component component = runtime_component::COUNT;
        std::filesystem::path file = {};
        std::string identity = {};

        [[nodiscard]] bool operator==(const runtime_component_listing &) const = default;
    };

    /// <summary>
    /// The stable name of a component as runtime_components.json and project.json spell it ("game_module"), "" for
    /// values outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view runtime_component_name(runtime_component component) noexcept;

    /// <summary>
    /// The component of a name runtime_component_name() returns; nullopt for any other text.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<runtime_component> runtime_component_from_name(
      std::string_view name
    ) noexcept;

    namespace runtime_loading {

        /// <summary>
        /// The identity value of a listed system component.
        /// </summary>
        inline constexpr std::string_view SYSTEM_IDENTITY = "system";

        /// <summary>
        /// Opens the startup window: components may load until close_startup_window(). The runtime host's
        /// application calls it before its first startup step, so a second application in the same process starts
        /// with an open window.
        /// </summary>
        CONJURE_API void open_startup_window() noexcept;

        /// <summary>
        /// Closes the startup window: from now on admit() refuses every component while the gate is enforced. The
        /// runtime host's application calls it once its startup ends, whether it succeeded or not.
        /// </summary>
        CONJURE_API void close_startup_window() noexcept;

        /// <summary>
        /// True between open_startup_window() and close_startup_window(), and before the first close.
        /// </summary>
        [[nodiscard]] CONJURE_API bool is_startup_window_open() noexcept;

        /// <summary>
        /// Installs the components an export lists, relative to its folder 'exportRoot'. From now on admit() admits
        /// only listed components, a listed file only at its path below 'exportRoot' and with its identity.
        /// </summary>
        CONJURE_API void set_listing(std::filesystem::path exportRoot, std::vector<runtime_component_listing> listed);

        /// <summary>
        /// Removes the listing (a run from sources): admit() no longer asks for one.
        /// </summary>
        CONJURE_API void clear_listing();

        /// <summary>
        /// True while a listing is installed.
        /// </summary>
        [[nodiscard]] CONJURE_API bool has_listing();

        /// <summary>
        /// Turns the gate on or off. On by default in Distribution builds, off otherwise. For tests only: shipped
        /// code never calls it (tools/check_portability.py).
        /// </summary>
        CONJURE_API void set_enforced(bool enforced) noexcept;

        /// <summary>
        /// True while admit() applies its conditions.
        /// </summary>
        [[nodiscard]] CONJURE_API bool is_enforced() noexcept;

        /// <summary>
        /// Asks whether 'component' may load 'file' now (the path the loader is about to open, a bare library name
        /// for a system library, or empty when a third-party library picks the files itself). Success when the gate
        /// is not enforced. Otherwise PERMISSION_DENIED (core) when the startup window is closed, when a listing is
        /// installed that does not list the component, when the component is listed as a system component and
        /// 'file' lies inside the exported folder, or when the component lists files and 'file' is none of them or
        /// its identity differs from the listed one (IO_FAILURE when the file cannot be read for the check). The
        /// message names the component, the file and the rule.
        /// </summary>
        [[nodiscard]] CONJURE_API result<void> admit(runtime_component component, const std::filesystem::path &file);

        /// <summary>
        /// The identity of a file as an export records it: "fnv1a64:" followed by the 16 lower-case hexadecimal
        /// digits of the 64-bit FNV-1a hash of its bytes. NOT_FOUND when the file does not exist, IO_FAILURE when
        /// it cannot be read.
        /// </summary>
        [[nodiscard]] CONJURE_API result<std::string> file_identity(const std::filesystem::path &file);
    }
}
