#include "glyph_rasteriser.h"

#include "conjure/text/font_document.h"
#include "conjure/text/register.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/error.h"

#include <array>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

// The process's rasteriser installation point (glyph_rasteriser.h) and the component's install and uninstall
// (register.h).

namespace conjure::text {

    namespace {

        // The two C entry points the conjure_freetype component exports (docs/design/19_ui_system.md 12.1.15).
        constexpr std::array<const char *, 2> GLYPH_RASTERISER_COMPONENT_ENTRY_POINTS = {
          "conjure_freetype_identity",
          "conjure_freetype_create"
        };

        struct glyph_rasteriser_installation {
            std::mutex mutex = {};
            std::shared_ptr<detail::glyph_rasteriser> rasteriser = {};
        };

        // A function-local static, so the installation exists before any caller and outlives every glyph pool.
        [[nodiscard]] glyph_rasteriser_installation &glyph_rasteriser_installed() noexcept {
            static glyph_rasteriser_installation sInstallation = {};
            return sInstallation;
        }

        [[nodiscard]] std::string glyph_rasteriser_file_name(const core::dynamic_library &library) {
            const std::u8string name = library.path().filename().generic_u8string();
            std::string text = {};
            text.reserve(name.size());
            for (const char8_t character : name) {
                text.push_back(static_cast<char>(character));
            }
            return text;
        }
    }

    namespace detail {

        glyph_face::~glyph_face() = default;

        glyph_rasteriser_context::~glyph_rasteriser_context() = default;

        glyph_rasteriser::~glyph_rasteriser() = default;

        void install_glyph_rasteriser(std::shared_ptr<glyph_rasteriser> rasteriser) noexcept {
            glyph_rasteriser_installation &installation = glyph_rasteriser_installed();
            std::shared_ptr<glyph_rasteriser> previous = {};
            {
                const std::lock_guard<std::mutex> lock(installation.mutex);
                previous = std::exchange(installation.rasteriser, std::move(rasteriser));
            }
            // The previous rasteriser is released outside the lock: its destructor may run component code.
        }

        std::shared_ptr<glyph_rasteriser> installed_glyph_rasteriser() noexcept {
            glyph_rasteriser_installation &installation = glyph_rasteriser_installed();
            const std::lock_guard<std::mutex> lock(installation.mutex);
            return installation.rasteriser;
        }
    }

    core::result<void> install_freetype_component(const core::dynamic_library &library) {
        if (!library.is_loaded()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "no rasteriser component library is loaded");
        }

        const std::string fileName = glyph_rasteriser_file_name(library);
        for (const char *entryPoint : GLYPH_RASTERISER_COMPONENT_ENTRY_POINTS) {
            if (library.symbol(entryPoint) == nullptr) {
                return core::make_error(
                  font_error::FONT_RASTERISER_MISMATCH,
                  "{} is not a conjure_freetype component: it exports no {}",
                  fileName,
                  std::string_view(entryPoint)
                );
            }
        }

        // The identity check and the adapter over the component's C table are built with the component itself.
        return core::make_error(
          font_error::FONT_RASTERISER_MISMATCH,
          "{}: this build has no adapter for the conjure_freetype interface",
          fileName
        );
    }

    void uninstall_glyph_rasteriser() noexcept {
        detail::install_glyph_rasteriser(nullptr);
    }
}
