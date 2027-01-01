#pragma once

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace conjure::editor {

    /// <summary>
    /// Which action an Example Projects row offers: Download, Cancel, or New Project and Uninstall.
    /// </summary>
    enum class example_state : u8 {
        AVAILABLE,
        DOWNLOADING,
        INSTALLED
    };

    /// <summary>
    /// One game in the list shipped with the editor. Its picture and descriptions are local even before
    /// the user clicks Download. Only an installed example contributes a template and starter items.
    /// </summary>
    struct example_pack {
        std::string id = {};                    // also the project.create template ID
        std::string name = {};
        std::string description = {};           // Example Projects
        std::string summary = {};               // the shorter line in Template
        std::filesystem::path picture = {};     // absolute path to the bundled JXL
        u64 bytes = 0;
        u64 received = 0;
        example_state state = example_state::AVAILABLE;
        std::string disabledReason = {};        // disables Download or Uninstall while nonempty
        std::string error = {};                 // last failure, one line, retry by explicit click
    };

    /// <summary>
    /// The editor's per-user examples, independent of the open project. Main thread. The editor context
    /// keeps this service over project changes and cancels and joins transfers when it closes.
    /// </summary>
    class CONJURE_API example_packs {
        public:
            example_packs() = default;
            virtual ~example_packs() = default;

            example_packs(const example_packs &) = delete;
            example_packs &operator=(const example_packs &) = delete;

            /// <summary>Local snapshot, valid until the next operation on the service.</summary>
            [[nodiscard]] virtual std::span<const example_pack> entries() const noexcept = 0;

            /// <summary>Changes when the installed selection changes. Refresh the form's catalogue then.</summary>
            [[nodiscard]] virtual u64 revision() const noexcept = 0;

            /// <summary>Recheck local installations now, for example on regaining focus. No download.</summary>
            virtual void refresh() = 0;

            /// <summary>Called by editor_context once per tick, including while the start screen is hidden.</summary>
            virtual void tick() = 0;

            /// <summary>Start one user-requested transfer. Later failures appear in the entry's error.</summary>
            [[nodiscard]] virtual core::result<void> download(std::string_view id) = 0;

            /// <summary>Request cancellation of unfinished work. An already installed example is kept.</summary>
            virtual void cancel(std::string_view id) = 0;

            /// <summary>Remove just this installed example. Projects created with it keep their copies.</summary>
            [[nodiscard]] virtual core::result<void> uninstall(std::string_view id) = 0;
    };
}
