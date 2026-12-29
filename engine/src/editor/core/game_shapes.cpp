#include "editor/core/game_shapes.h"

#include "conjure/editor/editor_context.h"

#include "conjure/core/string_utils.h"
#include "conjure/engine/aspect_ratio.h"
#include "conjure/engine/engine_context.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/rhi/device.h"
#endif

#include <algorithm>
#include <format>
#include <vector>

namespace conjure::editor {

    namespace {
        struct device_size {
            std::string_view name = {};
            u32 width = 0;
            u32 height = 0;
        };

        // Panel pixels in portrait order. Keep models with identical dimensions separately selectable.
        constexpr device_size APPLE[] = {
          {"iPhone SE (3rd generation)", 750, 1334},
          {"iPhone 17", 1206, 2622},
          {"iPhone Air", 1260, 2736},
          {"iPhone 18 Pro", 1206, 2622},
          {"iPhone 18 Pro Max", 1320, 2868},
          {"iPad mini (A20 Pro)", 1512, 2316},
          {"iPad 11-inch (A16)", 1640, 2360},
          {"iPad Air 11-inch (M4)", 1640, 2360},
          {"iPad Pro 13-inch (M5)", 2064, 2752},
        };
        constexpr device_size ANDROID[] = {
          {"Pixel 11", 1080, 2424},
          {"Pixel 11 Pro", 1280, 2856},
          {"Pixel 11 Pro XL", 1344, 2992},
          {"Galaxy S26", 1080, 2340},
          {"Galaxy S26 Ultra", 1440, 3120},
          {"Galaxy A57 5G", 1080, 2340},
          {"Galaxy Tab S12+", 1752, 2800},
        };

        void add_devices(std::vector<game_preset> &rows, std::string_view group, std::span<const device_size> devices) {
            for (const auto &device : devices) {
                for (const bool portrait : {true, false}) {
                    const auto name = std::format("{} {}", device.name, portrait ? "Portrait" : "Landscape");
                    const u32 width = portrait ? device.width : device.height;
                    const u32 height = portrait ? device.height : device.width;
                    rows.push_back({{name, width, height, true}, group, name, device.name, portrait});
                }
            }
        }
    }

    std::span<const game_preset> game_presets() {
        static const auto presets = [] {
            std::vector<game_preset> rows = {
              {{"16:9", 16, 9}, "Ratios", "16:9 Landscape"},
              {{"9:16", 9, 16}, "Ratios", "9:16 Portrait"},
              {{"4:3", 4, 3}, "Ratios", "4:3 Landscape"},
              {{"3:4", 3, 4}, "Ratios", "3:4 Portrait"},
              {{"1280x720", 1280, 720, true}, "Pixel Sizes", "1280 × 720"},
              {{"1920x1080", 1920, 1080, true}, "Pixel Sizes", "1920 × 1080"},
              {{"1080x1920", 1080, 1920, true}, "Pixel Sizes", "1080 × 1920"},
              {{"800x600", 800, 600, true}, "Pixel Sizes", "800 × 600"},
            };
            add_devices(rows, "Apple", APPLE);
            add_devices(rows, "Android", ANDROID);
            return rows;
        }();
        return presets;
    }

    bool valid_custom_shape(const game_shape &shape) {
        if (shape.name.empty() || shape.name.size() > MAX_PREVIEW_NAME ||
          core::str::trim(shape.name) != shape.name || core::str::iequals(shape.name, "free") ||
          core::str::iequals(shape.name, "Free Aspect") || shape.name.find_first_of("\r\n\t") != std::string::npos ||
          shape.name.find('\0') != std::string::npos || shape.width == 0 || shape.height == 0) {
            return false;
        }
        const u32 limit = shape.pixels ? 65535u : engine::aspect_ratio::MAX_SIDE;
        return shape.width <= limit && shape.height <= limit &&
          std::ranges::none_of(game_presets(), [&](const game_preset &preset) {
              return core::str::iequals(preset.shape.name, shape.name) || core::str::iequals(preset.label, shape.name);
          });
    }

    bool preview_visible(const game_previews &menu, std::string_view name) {
        return std::ranges::find(menu.hidden, name) == menu.hidden.end();
    }

    const game_shape *find_game_shape(const game_previews &menu, std::string_view name) {
        if (name == "free" || !preview_visible(menu, name)) {
            return nullptr;
        }
        for (const auto &preset : game_presets()) {
            if (preset.shape.name == name) {
                return &preset.shape;
            }
        }
        const auto row = std::ranges::find(menu.custom, name, &game_shape::name);
        return row == menu.custom.end() ? nullptr : &*row;
    }

    std::string game_shape_problem(const editor_context &context, const game_shape &shape) {
        u32 limit = 16384;  // The default device limit for a session without a renderer.
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (const auto *device = context.engine_context().device; device != nullptr) {
            limit = device->capabilities().maxTextureDimension2d;
        }
#else
        (void) context;
#endif
        if (shape.pixels && (shape.width > limit || shape.height > limit)) {
            return std::format(
              "Can't preview {} × {}. This device supports up to {} pixels per side.",
              shape.width, shape.height, limit
            );
        }
        return {};
    }
}
