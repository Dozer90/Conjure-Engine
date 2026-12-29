#include "editor/ui/splash.h"

#include "editor/kit/builtin_icon_data.h"
#include "editor/kit/text/font_loader.h"
#include "editor/kit/wordmark.h"

#include "conjure/editor/kit/icons.h"

#include "conjure/core/executable_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_version.h"

// Keep stb's own heap and maths. The card has no ImGui context, and the editor can be changing its allocator.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr u32 CARD_EDGE = 0x121418;
        constexpr u32 CARD_PANEL = 0x1d2026;
        constexpr u32 CARD_TEXT = 0xc9ced8;
        constexpr u32 CARD_MUTED = 0x9aa1ad;
        constexpr u32 CARD_TRACK = 0x363b45;
        constexpr u32 CARD_ACCENT = 0x4c8dff;

        i32 pixels(f32 value) {
            return static_cast<i32>(std::round(value));
        }

        usize offset(i32 x, i32 y, i32 width) {
            return static_cast<usize>(y * width + x);
        }

        // The native window clips the outside of the six-pixel corners. Fill only the rounded
        // interior, including when replacing the lower part of the picture for a new label.
        void fill_panel(splash_frame &frame, f32 scale, i32 firstRow) {
            const i32 edge = pixels(scale);
            const i32 radius = pixels(6.0f * scale) - edge;
            for (i32 y = std::max(firstRow, edge); y < frame.height - edge; ++y) {
                const i32 distance = std::min(y, frame.height - 1 - y) - edge;
                const i32 dy = std::max(0, radius - 1 - distance);
                const i32 inset = edge + radius - static_cast<i32>(std::sqrt(radius * radius - dy * dy));
                std::fill_n(frame.pixels.data() + offset(inset, y, frame.width), frame.width - 2 * inset, CARD_PANEL);
            }
        }

        void ink(splash_frame &frame, i32 x, i32 y, u32 colour, u32 coverage) {
            if (x < 0 || x >= frame.width || y < 0 || y >= frame.height || coverage == 0) {
                return;
            }
            auto &target = frame.pixels[offset(x, y, frame.width)];
            const auto channel = [&](u32 shift) {
                const u32 from = (target >> shift) & 255u;
                const u32 to = (colour >> shift) & 255u;
                return ((from * (255u - coverage) + to * coverage + 127u) / 255u) << shift;
            };
            target = channel(16) | channel(8) | channel(0);
        }

        struct card_face {
            std::vector<std::byte> bytes = {};
            stbtt_fontinfo info = {};
            f32 scale = 0.0f;

            bool load(core::vfs::native_file_system &files, std::string_view file, f32 size) {
                const auto stat = files.stat(file);
                if (!stat || stat->size > kit::text::MAX_FONT_FILE_SIZE) {
                    return false;
                }
                auto read = files.read_file(file);
                if (!read || !kit::text::check_font_data(*read)) {
                    return false;
                }
                bytes = std::move(read).value();
                if (!stbtt_InitFont(&info, reinterpret_cast<const u8 *>(bytes.data()), 0)) {
                    return false;
                }
                scale = stbtt_ScaleForMappingEmToPixels(&info, size);
                return true;
            }

            // Measure and paint with identical fractional advances.
            f32 write(
              std::string_view text, splash_frame *frame = nullptr, i32 x = 0, i32 y = 0, u32 colour = 0
            ) const {
                f32 pen = 0.0f;
                int previous = 0;
                for (const char32_t point : core::str::to_utf32(text)) {
                    const int glyph = stbtt_FindGlyphIndex(&info, static_cast<int>(point));
                    pen += scale * static_cast<f32>(stbtt_GetGlyphKernAdvance(&info, previous, glyph));
                    if (frame != nullptr) {
                        draw(*frame, glyph, pen, x, y, colour);
                    }
                    int advance = 0;
                    stbtt_GetGlyphHMetrics(&info, glyph, &advance, nullptr);
                    pen += scale * static_cast<f32>(advance);
                    previous = glyph;
                }
                return pen;
            }

            void draw(splash_frame &frame, int glyph, f32 pen, i32 x, i32 y, u32 colour) const {
                int left = 0;
                int top = 0;
                int right = 0;
                int bottom = 0;
                const f32 shift = pen - std::floor(pen);
                stbtt_GetGlyphBitmapBoxSubpixel(&info, glyph, scale, scale, shift, 0.0f, &left, &top, &right, &bottom);
                const int width = right - left;
                const int height = bottom - top;
                if (width <= 0 || height <= 0 || width > frame.width || height > frame.height) {
                    return;
                }
                std::vector<u8> mask(static_cast<usize>(width * height));
                stbtt_MakeGlyphBitmapSubpixel(
                  &info, mask.data(), width, height, width, scale, scale, shift, 0.0f, glyph
                );
                for (int row = 0; row < height; ++row) {
                    for (int column = 0; column < width; ++column) {
                        ink(frame, x + static_cast<i32>(pen) + left + column, y + top + row, colour,
                          mask[offset(column, row, width)]);
                    }
                }
            }
        };

        // The kit's two embedded brand icons contain only filled contours. Treat the paths like a large glyph,
        // rasterising each ring separately so the even-odd counters and spark do not depend on winding.
        void contour_mask(
          std::vector<u8> &mask, const kit::icon_element &element, i32 width, i32 height, f32 scale
        ) {
            std::vector<u8> ring(mask.size());
            std::vector<stbtt_vertex> vertices = {};
            const auto finish = [&]() {
                if (vertices.empty()) {
                    return;
                }
                std::fill(ring.begin(), ring.end(), u8{0});
                stbtt__bitmap bitmap = {width, height, width, ring.data()};
                stbtt_Rasterize(
                  &bitmap, 0.25f, vertices.data(), static_cast<int>(vertices.size()), scale, scale,
                  0.0f, 0.0f, 0, 0, 0, nullptr
                );
                for (usize i = 0; i < mask.size(); ++i) {
                    mask[i] = static_cast<u8>(std::abs(static_cast<int>(mask[i]) - static_cast<int>(ring[i])));
                }
                vertices.clear();
            };
            for (const auto &command : element.path) {
                using kind = kit::icon_command_kind;
                if (command.kind == kind::CLOSE) {
                    finish();
                    continue;
                }
                stbtt_vertex vertex = {};
                const auto &end = command.points[command.kind == kind::CUBIC ? 2u : 0u];
                vertex.x = static_cast<short>(pixels(end.x));
                vertex.y = static_cast<short>(pixels(end.y));
                if (command.kind == kind::MOVE) {
                    finish();
                    vertex.type = STBTT_vmove;
                } else if (command.kind == kind::LINE) {
                    vertex.type = STBTT_vline;
                } else {
                    vertex.type = STBTT_vcubic;
                    vertex.cx = static_cast<short>(pixels(command.points[0].x));
                    vertex.cy = static_cast<short>(pixels(command.points[0].y));
                    vertex.cx1 = static_cast<short>(pixels(command.points[1].x));
                    vertex.cy1 = static_cast<short>(pixels(command.points[1].y));
                }
                vertices.push_back(vertex);
            }
            finish();
        }

        bool draw_brand(splash_frame &frame, f32 scale, bool flame) {
            const std::string_view name = flame ? "brand.flame" : "brand.wordmark";
            for (const auto &icon : kit::builtin_icon_data::files()) {
                if (icon.name != name) {
                    continue;
                }
                const auto svg = kit::parse_icon_svg(
                  std::string_view(reinterpret_cast<const char *>(icon.svg.data()), icon.svg.size())
                );
                if (!svg.ok()) {
                    return false;
                }
                const i32 width = pixels(176.0f * scale);
                const f32 factor = static_cast<f32>(width) / kit::WORDMARK_BOX.x;
                const i32 height = pixels(kit::WORDMARK_BOX.y * factor);
                std::vector<u8> mask(static_cast<usize>(width * height));
                for (const auto &element : svg.value.elements) {
                    std::fill(mask.begin(), mask.end(), u8{0});
                    contour_mask(mask, element, width, height, factor);
                    for (i32 y = 0; y < height; ++y) {
                        for (i32 x = 0; x < width; ++x) {
                            const u8 coverage = mask[offset(x, y, width)];
                            if (coverage == 0) {
                                continue;
                            }
                            u32 colour = 0xffffff;
                            if (flame || element.fill.kind == kit::icon_paint_kind::LITERAL) {
                                const auto tint = flame ? kit::flame_colour(math::vec2(x, y) / factor) :
                                  element.fill.literal;
                                colour = (static_cast<u32>(tint.r) << 16) | (static_cast<u32>(tint.g) << 8) | tint.b;
                            }
                            ink(frame, pixels(22.0f * scale) + x, pixels(20.0f * scale) + y, colour, coverage);
                        }
                    }
                }
                return true;
            }
            return false;
        }
    }

    struct splash_picture::data {
        f32 scale = 1.0f;
        card_face label = {};
        card_face version = {};
        splash_frame frame = {};
        std::string line = {};
        engine::startup_stage stage = engine::startup_stage::STARTING;
        std::string project = {};
    };

    splash_picture::splash_picture() :
        mData(std::make_unique<data>()) {}

    splash_picture::~splash_picture() = default;

    bool splash_picture::prepare(f32 scale) {
        if (!(scale >= 0.5f && scale <= 8.0f)) {
            return false;
        }
        auto &card = *mData;
        card.scale = scale;
        card.line.clear();
        core::vfs::native_file_system fonts(core::executable_directory() / kit::text::FONT_FOLDER_NAME, true);
        if (!card.label.load(fonts, "Inter-Medium.ttf", 14.0f * scale) ||
            !card.version.load(fonts, "FiraCode-Medium.ttf", 12.5f * scale)) {
            return false;
        }
        auto &frame = card.frame;
        frame.width = pixels(392.0f * scale);
        frame.height = pixels(150.0f * scale);
        frame.pixels.assign(static_cast<usize>(frame.width * frame.height), CARD_EDGE);
        fill_panel(frame, scale, 0);
        if (!draw_brand(frame, scale, false) || !draw_brand(frame, scale, true)) {
            return false;
        }
        const std::string version = std::format("v {}", engine::engine_release_version_string());
        const int x = pixels(370.0f * scale - card.version.write(version));
        card.version.write(version, &frame, x, pixels(53.0f * scale), CARD_MUTED);
        return true;
    }

    const splash_frame &splash_picture::draw(engine::startup_stage stage, std::string_view project, u64 milliseconds) {
        auto &card = *mData;
        auto &frame = card.frame;
        const auto px = [&](f32 value) { return pixels(value * card.scale); };
        if (card.line.empty() || stage != card.stage || project != card.project) {
            card.project = project;
            card.stage = stage;
            card.line = splash_label(stage, project, 348.0f * card.scale, [&](std::string_view value) {
                return card.label.write(value);
            });
            fill_panel(frame, card.scale, px(84.0f));
            card.label.write(card.line, &frame, px(22.0f), px(111.0f), CARD_TEXT);
        }
        const int left = px(22.0f + static_cast<f32>(splash_highlight(milliseconds)));
        const int right = left + px(97.0f);
        for (int y = px(125.0f); y < px(128.0f); ++y) {
            for (int x = px(22.0f); x < px(370.0f); ++x) {
                frame.pixels[offset(x, y, frame.width)] = x >= left && x < right ? CARD_ACCENT : CARD_TRACK;
            }
        }
        return frame;
    }
}
