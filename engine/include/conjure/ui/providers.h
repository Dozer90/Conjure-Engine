#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/types.h"

#include <optional>

// The interfaces through which the game UI reads what other modules own (docs/design/19_ui_system.md 3.1, 11.2,
// 12.8, 13.2): conjure_ui never links the renderer or reads project settings, so the engine installs a provider and
// layout and paint ask it. ui_subsystem implements image_metrics_provider from the renderer's texture assets and
// font_provider from the loaded font families and ui.default_font; a headless test built with
// CONJURE_WITH_RENDERER=OFF installs fakes. Later waves add the anchor resolver (13.6) and the time-zone provider
// (12.9) here.
//
//   class fixed_images final : public ui::image_metrics_provider {
//       std::optional<ui::image_metrics> find_image(assets::asset_id) const noexcept override {
//           return ui::image_metrics{.width = 64, .height = 32};
//       }
//   };
//   runtime.set_image_metrics_provider(&images);      // main thread; nullptr removes it

namespace conjure::text {
    class font_family;
}

namespace conjure::ui {

    /// <summary>
    /// How an image's texels are sampled (19 11.2): an sRGB texture decodes to linear when sampled.
    /// </summary>
    enum class image_colour_space : u8 {
        SRGB,
        LINEAR
    };

    /// <summary>
    /// What layout needs of an image: its size in pixels and its colour space. 9-slice insets are authored on the
    /// image node, never read from the texture (11.2).
    /// </summary>
    struct image_metrics {
        u32 width = 0;
        u32 height = 0;
        image_colour_space colourSpace = image_colour_space::SRGB;

        [[nodiscard]] bool operator==(const image_metrics &) const noexcept = default;
    };

    /// <summary>
    /// Answers image sizes for layout (19 11.2, 13.2). Called on the main thread during step 4; the provider must
    /// outlive its installation.
    /// </summary>
    class CONJURE_API image_metrics_provider {
        public:
            image_metrics_provider();
            virtual ~image_metrics_provider();

            image_metrics_provider(const image_metrics_provider &) = delete;
            image_metrics_provider &operator=(const image_metrics_provider &) = delete;

        public:
            /// <summary>
            /// The image's metrics, or nothing while it is not loaded or is not an image: layout then sizes a FIT
            /// image at zero and draws it white until it is ready (13.2).
            /// </summary>
            [[nodiscard]] virtual std::optional<image_metrics> find_image(assets::asset_id image) const noexcept = 0;
    };

    /// <summary>
    /// Resolves the font family a label draws with (19 12.8). Called on the main thread during step 4; the provider
    /// must outlive its installation.
    /// </summary>
    class CONJURE_API font_provider {
        public:
            font_provider();
            virtual ~font_provider();

            font_provider(const font_provider &) = delete;
            font_provider &operator=(const font_provider &) = delete;

        public:
            /// <summary>
            /// The family 'family' names, or for the null id the project's default family (ui.default_font); nullptr
            /// when none resolves, and the text then draws with the tofu family. A family still loading is the asset
            /// system's fallback, the tofu family. The family must stay alive until the next step 4.
            /// </summary>
            [[nodiscard]] virtual const text::font_family *find_family(assets::asset_id family) const noexcept = 0;
    };
}
