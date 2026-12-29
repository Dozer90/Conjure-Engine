#include "engine/game_icon.h"

#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/vfs/mount_table.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/platform/platform_error.h"
#include "conjure/platform/window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <system_error>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {
    [[nodiscard]] bool below_icon_root(const std::filesystem::path &path, const std::filesystem::path &folder) {
        const auto relative = path.lexically_relative(folder);
        return !relative.empty() && *relative.begin() != std::filesystem::path("..");
    }

    // Recent projects include ones nobody has trusted. Never let an icon look elsewhere on this machine or network.
    [[nodiscard]] core::result<std::filesystem::path> icon_file(const project &game) {
        const std::string &named = game.description().icon;
        if (named.empty()) {
            return core::make_error(core::error_code::NOT_FOUND, "no icon of its own");
        }
        CONJURE_TRY_ASSIGN(const auto parts, core::vfs::mount_table::split(named));
        const auto &root = game.root_directory();
        const auto file = game.assets_directory() / std::u8string(parts.second.begin(), parts.second.end());
        if (parts.first != "assets" || !below_icon_root(file.lexically_normal(), root.lexically_normal())) {
            return core::make_error(core::error_code::NOT_FOUND, "'{}' is not in the project", named);
        }
        std::error_code error = {};
        const auto realRoot = core::canonical_path(root, error);
        const auto real = error ? std::filesystem::path() : core::canonical_path(file, error);
        if (error || !below_icon_root(real, realRoot) ||
          !std::filesystem::is_regular_file(core::native_path(real), error)) {
            return core::make_error(core::error_code::NOT_FOUND, "'{}' is not a file in the project", named);
        }
        return real;
    }

    // Upright brand.mark.svg from the editor kit. Its four cubic contours in the original view box,
    // including the even-odd cutout. The player needs the mark even without the editor or any data files.
    [[nodiscard]] core::image upright_mark() {
        constexpr u32 SIDE = 256;
        constexpr u32 SAMPLES = 4;
        constexpr u32 GRID = SIDE * SAMPLES;
        struct point {
            f32 x = 0.0f;
            f32 y = 0.0f;
        };
        struct curve {
            f32 x1 = 0.0f;
            f32 y1 = 0.0f;
            f32 x2 = 0.0f;
            f32 y2 = 0.0f;
            f32 x3 = 0.0f;
            f32 y3 = 0.0f;
        };
        std::vector<std::vector<f32>> rows(GRID);
        const auto trace = [&rows](point origin, std::initializer_list<curve> path) {
            point last = origin;
            for (const auto &segment : path) {
                for (u32 i = 1; i <= 16; ++i) {
                    const f32 t = static_cast<f32>(i) / 16.0f;
                    const f32 s = 1.0f - t;
                    const auto cubic = [s, t](f32 a, f32 b, f32 c, f32 d) {
                        return s * s * s * a + 3.0f * s * t * (s * b + t * c) + t * t * t * d;
                    };
                    const point next = {
                      cubic(origin.x, segment.x1, segment.x2, segment.x3),
                      cubic(origin.y, segment.y1, segment.y2, segment.y3)
                    };
                    const auto sample = [](f32 y) {
                        return static_cast<u32>(std::clamp(std::ceil((y + 6.86f) * 4.0f - 0.5f), 0.0f, 1024.0f));
                    };
                    const u32 end = sample(std::max(last.y, next.y));
                    for (u32 row = sample(std::min(last.y, next.y)); row < end; ++row) {
                        const f32 y = (static_cast<f32>(row) + 0.5f) / 4.0f - 6.86f;
                        const f32 x = std::lerp(last.x, next.x, (y - last.y) / (next.y - last.y));
                        rows[row].push_back((x - 426.35f) * 4.0f);
                    }
                    last = next;
                }
                origin = last;
            }
        };
        trace({528.28f, 0.00f}, {
          {528.28f, 0.00f, 548.70f, 23.38f, 524.00f, 52.77f},
          {495.01f, 87.26f, 483.47f, 100.78f, 485.73f, 128.18f},
          {487.26f, 146.81f, 502.66f, 165.34f, 520.96f, 173.46f},
          {524.69f, 171.60f, 527.35f, 168.34f, 530.30f, 162.81f},
          {523.10f, 157.77f, 518.22f, 157.71f, 518.22f, 157.71f},
          {518.22f, 157.71f, 529.26f, 157.41f, 541.85f, 139.73f},
          {546.27f, 133.52f, 549.26f, 127.52f, 551.28f, 122.25f},
          {555.25f, 109.17f, 555.41f, 100.45f, 555.41f, 100.45f},
          {555.41f, 100.45f, 555.38f, 107.68f, 558.33f, 118.94f},
          {560.24f, 124.87f, 563.44f, 132.09f, 568.79f, 139.69f},
          {581.40f, 157.60f, 592.25f, 157.60f, 592.25f, 157.60f},
          {592.25f, 157.60f, 587.30f, 157.67f, 579.99f, 162.82f},
          {582.21f, 166.91f, 584.76f, 170.07f, 588.47f, 172.71f},
          {605.15f, 164.16f, 621.71f, 146.47f, 623.09f, 122.74f},
          {625.45f, 82.28f, 599.64f, 63.80f, 599.64f, 63.80f},
          {599.64f, 63.80f, 597.60f, 77.67f, 585.97f, 87.66f},
          {600.86f, 36.47f, 552.87f, 3.22f, 528.28f, 0.00f}
        });
        trace({537.65f, 109.38f}, {
          {537.65f, 109.38f, 533.49f, 109.45f, 528.81f, 116.46f},
          {524.23f, 123.32f, 524.43f, 129.00f, 524.43f, 129.00f},
          {524.43f, 129.00f, 524.14f, 123.33f, 518.97f, 116.48f},
          {513.69f, 109.48f, 509.53f, 109.42f, 509.53f, 109.42f},
          {509.53f, 109.42f, 513.72f, 109.31f, 518.25f, 102.20f},
          {522.89f, 94.93f, 522.69f, 88.58f, 522.69f, 88.58f},
          {522.69f, 88.58f, 522.97f, 94.82f, 528.30f, 102.18f},
          {533.52f, 109.38f, 537.65f, 109.38f, 537.65f, 109.38f}
        });
        trace({491.73f, 31.02f}, {
          {491.73f, 31.02f, 503.78f, 49.21f, 500.41f, 70.01f},
          {509.69f, 59.11f, 514.99f, 52.98f, 514.99f, 52.98f},
          {514.99f, 52.98f, 513.08f, 40.71f, 491.73f, 31.02f}
        });
        trace({567.29f, 206.48f}, {
          {579.87f, 187.06f, 590.46f, 186.88f, 590.46f, 186.88f},
          {590.46f, 186.88f, 579.97f, 186.87f, 567.36f, 167.34f},
          {554.74f, 147.81f, 554.75f, 131.58f, 554.75f, 131.58f},
          {554.75f, 131.58f, 554.53f, 148.11f, 542.05f, 167.38f},
          {529.57f, 186.66f, 518.87f, 186.99f, 518.87f, 186.99f},
          {518.87f, 186.99f, 529.47f, 187.14f, 541.99f, 206.52f},
          {554.50f, 225.90f, 554.58f, 242.28f, 554.58f, 242.28f},
          {554.58f, 242.28f, 554.72f, 225.90f, 567.29f, 206.48f}
        });
        core::image mark(SIDE, SIDE);
        for (u32 y = 0; y < SIDE; ++y) {
            std::array<u32, SIDE> covered = {};
            for (u32 sub = 0; sub < SAMPLES; ++sub) {
                auto &edges = rows[y * SAMPLES + sub];
                std::sort(edges.begin(), edges.end());
                for (usize i = 1; i < edges.size(); i += 2) {
                    const auto start = static_cast<u32>(std::max(0.0f, std::ceil(edges[i - 1] - 0.5f)));
                    for (u32 x = start; x < GRID && static_cast<f32>(x) + 0.5f < edges[i]; ++x) {
                        ++covered[x / SAMPLES];
                    }
                }
            }
            for (u32 x = 0; x < SIDE; ++x) {
                mark.set_pixel(x, y, {76, 141, 255, static_cast<u8>((255 * covered[x] + 8) / 16)});
            }
        }
        return mark;
    }

    [[nodiscard]] u8 icon_byte(f32 value) {
        return static_cast<u8>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    }

    struct square_view {
        std::span<const std::byte> pixels = {};
        u32 stride = 0;
        u32 side = 0;
        usize offset = 0;

        [[nodiscard]] bool transparent() const {
            for (u32 y = 0; y < side; ++y) {
                for (u32 x = 0; x < side; ++x) {
                    if (pixels[4 * (offset + static_cast<usize>(y) * stride + x) + 3] != std::byte{0}) {
                        return false;
                    }
                }
            }
            return true;
        }
    };

    // Area average in premultiplied linear light. A one-texel footprint interpolates small pictures.
    [[nodiscard]] core::image resized_icon(const square_view &source, u32 side) {
        static const auto linear = [] {
            std::array<f32, 256> table = {};
            for (usize i = 0; i < table.size(); ++i) {
                const f32 e = static_cast<f32>(i) / 255.0f;
                table[i] = e <= 0.04045f ? e / 12.92f : std::pow((e + 0.055f) / 1.055f, 2.4f);
            }
            return table;
        }();
        const auto encode = [](f32 v) {
            return icon_byte(v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
        };
        const f32 scale = static_cast<f32>(source.side) / static_cast<f32>(side);
        const auto interval = [scale, limit = static_cast<f32>(source.side)](u32 index) {
            const f32 centre = (static_cast<f32>(index) + 0.5f) * scale;
            const f32 radius = 0.5f * std::max(1.0f, scale);
            return std::pair(std::max(0.0f, centre - radius), std::min(limit, centre + radius));
        };
        const auto overlap = [](u32 i, f32 first, f32 end) {
            return std::min(end, static_cast<f32>(i + 1)) - std::max(first, static_cast<f32>(i));
        };
        core::image image(side, side);
        for (u32 y = 0; y < side; ++y) {
            const auto [top, bottom] = interval(y);
            for (u32 x = 0; x < side; ++x) {
                const auto [left, right] = interval(x);
                std::array<f32, 3> colour = {};
                f32 alpha = 0.0f;
                for (u32 row = static_cast<u32>(top); row < static_cast<u32>(std::ceil(bottom)); ++row) {
                    const f32 height = overlap(row, top, bottom);
                    const usize at = source.offset + static_cast<usize>(row) * source.stride;
                    for (u32 col = static_cast<u32>(left); col < static_cast<u32>(std::ceil(right)); ++col) {
                        const usize base = 4 * (at + col);
                        const f32 a = static_cast<f32>(std::to_integer<u8>(source.pixels[base + 3])) / 255.0f;
                        const f32 weight = height * overlap(col, left, right) * a;
                        for (usize channel = 0; channel < 3; ++channel) {
                            colour[channel] += weight * linear[static_cast<u8>(source.pixels[base + channel])];
                        }
                        alpha += weight;
                    }
                }
                core::rgba8 pixel = {0, 0, 0, 0};
                if (alpha > 0.0f) {
                    pixel = {encode(colour[0] / alpha), encode(colour[1] / alpha), encode(colour[2] / alpha),
                             icon_byte(alpha / ((right - left) * (bottom - top)))};
                }
                image.set_pixel(x, y, pixel);
            }
        }
        return image;
    }

    [[nodiscard]] std::vector<core::image> icon_sizes(core::image largest) {
        std::vector<core::image> icons = {};
        icons.reserve(game_icon::SIZES.size());
        for (const u32 side : game_icon::SIZES) {
            if (side != largest.width()) {
                icons.push_back(resized_icon({largest.pixels(), largest.width(), largest.width()}, side));
            }
        }
        icons.push_back(std::move(largest));
        return icons;
    }

    [[nodiscard]] const std::vector<core::image> &default_icons() {
        static const auto icons = icon_sizes(upright_mark());
        return icons;
    }

    [[nodiscard]] core::result<core::image> chosen_icon(const project &game, std::vector<std::string> &warnings) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CONJURE_TRY_ASSIGN(const auto picture, game_icon::read_picture(game, false));
        const auto &level = picture.mips().front();
        const u32 width = level.width;
        const u32 height = level.height;
        const auto &pixels = level.pixels;
#else
        CONJURE_TRY_ASSIGN(const auto file, icon_file(game));
        CONJURE_TRY_ASSIGN(const auto picture, core::image::load_file(file));
        const u32 width = picture.width();
        const u32 height = picture.height();
        const auto pixels = picture.pixels();
#endif
        // Same crop as texture_asset::read_preview, without the editor's display mask.
        const u32 side = std::min(width, height);
        square_view crop = {pixels, width, side, static_cast<usize>((height - side) / 2) * width + (width - side) / 2};
        if (width != height && crop.transparent()) {
            crop.offset = 0;
        }
        if (crop.transparent()) {
            return core::make_error(core::error_code::UNSUPPORTED, "a transparent picture");
        }
        if (side < game_icon::SIZES.back()) {
            warnings.emplace_back("The game icon may look soft. Choose a square picture at least 256 pixels across.");
        }
        return resized_icon(crop, game_icon::SIZES.back());
    }
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
core::result<renderer::texture_asset> game_icon::read_picture(const project &game, bool generateMips) {
    CONJURE_TRY_ASSIGN(const auto file, icon_file(game));
    return renderer::texture_asset::load_from_file(file, renderer::texture_colour_space::SRGB, generateMips);
}
#endif

std::vector<core::image> game_icon::pictures(const project &game, std::vector<std::string> &warnings) {
    if (!game.description().icon.empty()) {
        auto picture = chosen_icon(game, warnings);
        if (picture) {
            return icon_sizes(std::move(picture).value());
        }
        warnings.push_back(std::format(
          "Couldn't use '{}' as the game icon. Using Conjure's icon.", game.description().icon
        ));
    }
    return default_icons();
}

core::result<std::vector<core::image>> game_icon::load(const std::filesystem::path &root) {
    core::vfs::native_file_system files(root, true);
    std::vector<core::image> icons = {};
    for (const u32 side : SIZES) {
        const auto file = std::format("cooked/icons/{}.png", side);
        CONJURE_TRY_ASSIGN(const auto handle, files.open_read(file));
        const auto size = handle->size();
        if (size < 24 || size > 512 * 1024) {
            return core::make_error(core::error_code::PARSE_FAILURE, "invalid size of '{}'", file);
        }
        std::vector<std::byte> bytes(static_cast<usize>(size));
        CONJURE_TRY_ASSIGN(const usize read, handle->read_at(0, bytes));
        // Bound both the input and the decoded allocation before giving this external file to the PNG decoder.
        const auto matches = [&bytes, side](usize offset) {
            return bytes[offset] == std::byte{0} && bytes[offset + 1] == std::byte{0} &&
              static_cast<u8>(bytes[offset + 2]) == (side >> 8) &&
              static_cast<u8>(bytes[offset + 3]) == (side & 255u);
        };
        if (read != size || !matches(16) || !matches(20)) {
            return core::make_error(core::error_code::PARSE_FAILURE, "wrong window icon size in '{}'", file);
        }
        CONJURE_TRY_ASSIGN(auto icon, core::image::load_png(bytes));
        if (icon.width() != side || icon.height() != side) {
            return core::make_error(core::error_code::PARSE_FAILURE, "wrong image in '{}'", file);
        }
        icons.push_back(std::move(icon));
    }
    return icons;
}

void game_icon::apply(platform::window &window, const std::filesystem::path &root) {
    const auto icons = load(root);
    if (!icons) {
        CONJURE_LOG_WARN(LOG_ENGINE, "Using Conjure's window icon: {}", icons.get_error().message());
    }
    const auto set = window.set_icon(icons ? *icons : default_icons());
    if (!set && !set.get_error().is(platform::platform_error::FEATURE_UNAVAILABLE)) {
        CONJURE_LOG_WARN(LOG_ENGINE, "Couldn't set the game's window icon: {}", set.get_error().message());
    }
}
