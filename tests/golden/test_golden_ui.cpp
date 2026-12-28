#include "conjure/testing/doctest.h"

#include "conjure/testing/golden_image.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/raster_draw_list.h"
#include "conjure/testing/soft_raster.h"
#include "conjure/testing/test_environment.h"
#include "conjure/testing/truetype_builder.h"
#include "golden_test_support.h"

#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"
#include "conjure/renderer/ui_draw_list.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/texture_format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The game UI's draw path on the golden adapter (docs/design/19_ui_system.md 13.3, 13.5; 08_testing.md D11): a
// hand-built pair of ui_draw_lists drawn by the renderer's ui_pass after the blit into an RGBA8_UNORM target on the
// platform's software adapter (WARP on Windows, the CPU Vulkan driver elsewhere: lavapipe in the nightly), read back,
// and compared with the same lists converted to raster_draw_lists and drawn by soft_raster, at D11's limits. No
// reference image is committed: the CPU picture made in the same case is the reference, so golden_image's update mode
// never applies here.
//
// The lists hold what the CPU and GPU paths must agree on: opaque and translucent solid quads (straight blending in
// display space against the GPU's premultiplied blend), a triangle with slanted edges (the fill rule), a solid quad
// under a clip with fractional edges and an unclipped quad after it (a scissor per command), an image drawn 1:1 from
// an RGBA8_SRGB texture (the shader's encode flag), and SDF text from the hand-built test font's outline glyphs at
// 0.75, 1, 1.5, 2 and 4 target pixels per bake pixel, one quad at a fractional position. The text sits in a second
// list, so its draws start past the first list's vertices and indices in ui_pass's buffers. The glyph page is
// uploaded once as zeros and drawn from, then uploaded again at the same size: the frame measured reads the page
// rewritten in place.
//
// The SDF page is baked here, by brute force: the outlines are read from the font's glyf table, their quadratic
// curves flattened, and each texel stores 128 plus its signed distance to the outline (positive inside, nonzero
// winding) in 128 steps per spread, as FreeType's sdf module writes a page (13.3). FreeType arrives in U1-U2; until
// then this bake is the only source of an SDF page. The case reports the largest channel difference per text quad,
// split into pixels where the CPU's coverage is 0 or 1 and edge pixels (13.5's measurement).
//
// A second case draws the same quads as COVERAGE_TEXT (DYNAMIC text) from a coverage page made from the SDF page, as
// the game's own UI on a picture no camera renders into: the renderer's UI-only view clears it to opaque black and
// draws the list (13.4, 13.18), and soft_raster draws it over the same black.

using namespace conjure;
using namespace conjure::golden_test;
using namespace conjure::testing;

namespace {

    /*===========================================================================*/
    // The picture

    constexpr u32 GOLDEN_UI_WIDTH = 384;
    constexpr u32 GOLDEN_UI_HEIGHT = 224;

    // What the view shows where nothing drew: a display colour, read back as the same bytes (render_view::background).
    constexpr core::rgba8 GOLDEN_UI_BACKGROUND = {0x1d, 0x20, 0x26, 0xff};
    // The quad drawn after the clipped one.
    constexpr core::rgba8 GOLDEN_UI_AFTER_CLIP = {0x40, 0xd0, 0x60, 0xff};
    // The text colour, opaque, so a text pixel is either the background, this colour or an edge.
    constexpr core::rgba8 GOLDEN_UI_TEXT = {0xf4, 0xf0, 0xe6, 0xff};

    // The SDF page: two 32 x 32 cells (the ring, then the triangle), baked at 32 pixels to the em with a 6-pixel
    // spread (FreeType's default spread is 8; 13.3's examples use 6).
    constexpr u32 GOLDEN_UI_CELL = 32;
    constexpr u32 GOLDEN_UI_PAGE_WIDTH = 2 * GOLDEN_UI_CELL;
    constexpr u32 GOLDEN_UI_PAGE_HEIGHT = GOLDEN_UI_CELL;
    constexpr f32 GOLDEN_UI_BAKE_EM_PX = 32.0f;
    constexpr f32 GOLDEN_UI_SPREAD_PX = 6.0f;
    // Line segments per quadratic curve when an outline is flattened: the error is far below a bake pixel.
    constexpr u32 GOLDEN_UI_CURVE_STEPS = 16;

    // The image: 32 x 32 RGBA8_SRGB, drawn 1:1 so every sample lands on a texel centre.
    constexpr u32 GOLDEN_UI_IMAGE_SIZE = 32;

    // Distinct asset ids for the page and the image.
    constexpr assets::asset_id GOLDEN_UI_PAGE_ASSET = core::uuid(0x601D'E000u, 1);
    constexpr assets::asset_id GOLDEN_UI_IMAGE_ASSET = core::uuid(0x601D'E000u, 2);

    /*===========================================================================*/
    // The font's outlines

    /// <summary>
    /// One point of a TrueType contour, in font units.
    /// </summary>
    struct golden_ui_point {
        f32 x = 0.0f;
        f32 y = 0.0f;
        bool onCurve = true;
    };

    /// <summary>
    /// A simple glyph as the glyf table stores it: its box (font units) and its contours.
    /// </summary>
    struct golden_ui_glyph {
        math::vec2 boxMin = math::vec2(0.0f);
        math::vec2 boxMax = math::vec2(0.0f);
        std::vector<std::vector<golden_ui_point>> contours = {};
    };

    [[nodiscard]] u32 golden_ui_u8(std::span<const std::byte> data, usize offset) {
        REQUIRE(offset < data.size());
        return static_cast<u32>(data[offset]);
    }

    [[nodiscard]] u32 golden_ui_u16(std::span<const std::byte> data, usize offset) {
        return (golden_ui_u8(data, offset) << 8) | golden_ui_u8(data, offset + 1);
    }

    [[nodiscard]] i32 golden_ui_i16(std::span<const std::byte> data, usize offset) {
        const u32 value = golden_ui_u16(data, offset);
        return value >= 0x8000u ? static_cast<i32>(value) - 0x10000 : static_cast<i32>(value);
    }

    [[nodiscard]] u32 golden_ui_u32(std::span<const std::byte> data, usize offset) {
        return (golden_ui_u16(data, offset) << 16) | golden_ui_u16(data, offset + 2);
    }

    /// <summary>
    /// The bytes of the table 'tag' of an sfnt font, or the case fails.
    /// </summary>
    [[nodiscard]] std::span<const std::byte> golden_ui_table(std::span<const std::byte> font, std::string_view tag) {
        const u32 tables = golden_ui_u16(font, 4);
        for (u32 table = 0; table < tables; ++table) {
            const usize record = 12 + usize{table} * 16;
            REQUIRE(record + 16 <= font.size());
            const std::string_view name(reinterpret_cast<const char *>(font.data() + record), 4);
            if (name != tag) {
                continue;
            }
            const usize offset = golden_ui_u32(font, record + 8);
            const usize length = golden_ui_u32(font, record + 12);
            REQUIRE(offset + length <= font.size());
            return font.subspan(offset, length);
        }
        FAIL("the font has no table " << tag);
        return {};
    }

    /// <summary>
    /// Reads one simple glyph of a TrueType font (the OpenType specification's glyf and loca tables): its box and its
    /// contours, with every flag the format defines (repeats, short and same-as-previous coordinates).
    /// </summary>
    [[nodiscard]] golden_ui_glyph golden_ui_read_glyph(std::span<const std::byte> font, u16 glyph) {
        const std::span<const std::byte> head = golden_ui_table(font, "head");
        const std::span<const std::byte> loca = golden_ui_table(font, "loca");
        const std::span<const std::byte> glyf = golden_ui_table(font, "glyf");
        const bool longOffsets = golden_ui_i16(head, 50) == 1;
        const usize start = longOffsets
          ? usize{golden_ui_u32(loca, usize{glyph} * 4)}
          : usize{golden_ui_u16(loca, usize{glyph} * 2)} * 2;
        const std::span<const std::byte> data = glyf.subspan(start);

        golden_ui_glyph result = {};
        const i32 contourCount = golden_ui_i16(data, 0);
        REQUIRE(contourCount > 0);
        result.boxMin = math::vec2(static_cast<f32>(golden_ui_i16(data, 2)), static_cast<f32>(golden_ui_i16(data, 4)));
        result.boxMax = math::vec2(static_cast<f32>(golden_ui_i16(data, 6)), static_cast<f32>(golden_ui_i16(data, 8)));
        std::vector<u32> ends = {};
        usize offset = 10;
        for (i32 contour = 0; contour < contourCount; ++contour) {
            ends.push_back(golden_ui_u16(data, offset));
            offset += 2;
        }
        const u32 pointCount = ends.back() + 1;
        offset += 2 + golden_ui_u16(data, offset);   // instructionLength and the instructions

        std::vector<u32> flags = {};
        while (flags.size() < pointCount) {
            const u32 flag = golden_ui_u8(data, offset);
            ++offset;
            flags.push_back(flag);
            if ((flag & 0x08u) != 0) {
                u32 repeats = golden_ui_u8(data, offset);
                ++offset;
                for (; repeats > 0; --repeats) {
                    flags.push_back(flag);
                }
            }
        }
        REQUIRE(flags.size() == pointCount);
        const auto read_axis = [&](u32 shortBit, u32 sameBit) {
            std::vector<i32> values = {};
            i32 value = 0;
            for (const u32 flag : flags) {
                if ((flag & shortBit) != 0) {
                    const i32 delta = static_cast<i32>(golden_ui_u8(data, offset));
                    ++offset;
                    value += (flag & sameBit) != 0 ? delta : -delta;
                } else if ((flag & sameBit) == 0) {
                    value += golden_ui_i16(data, offset);
                    offset += 2;
                }
                values.push_back(value);
            }
            return values;
        };
        const std::vector<i32> xs = read_axis(0x02u, 0x10u);
        const std::vector<i32> ys = read_axis(0x04u, 0x20u);

        u32 point = 0;
        for (const u32 end : ends) {
            std::vector<golden_ui_point> contour = {};
            for (; point <= end; ++point) {
                contour.push_back(golden_ui_point{
                  .x = static_cast<f32>(xs[point]),
                  .y = static_cast<f32>(ys[point]),
                  .onCurve = (flags[point] & 0x01u) != 0,
                });
            }
            result.contours.push_back(std::move(contour));
        }
        return result;
    }

    /// <summary>
    /// Appends a quadratic curve from the polyline's last point through 'control' to 'end', in straight segments.
    /// </summary>
    void golden_ui_add_curve(std::vector<math::vec2> &line, const math::vec2 &control, const math::vec2 &end) {
        const math::vec2 from = line.back();
        for (u32 step = 1; step <= GOLDEN_UI_CURVE_STEPS; ++step) {
            const f32 t = static_cast<f32>(step) / static_cast<f32>(GOLDEN_UI_CURVE_STEPS);
            const f32 u = 1.0f - t;
            line.push_back(from * (u * u) + control * (2.0f * u * t) + end * (t * t));
        }
    }

    /// <summary>
    /// A contour as a closed polyline (the last point is the first again), its off-curve points read as TrueType
    /// reads them: one is a quadratic control point, and between two of them lies an implied on-curve point.
    /// </summary>
    [[nodiscard]] std::vector<math::vec2> golden_ui_flatten(const std::vector<golden_ui_point> &contour) {
        const usize count = contour.size();
        usize startIndex = count;
        for (usize index = 0; index < count; ++index) {
            if (contour[index].onCurve) {
                startIndex = index;
                break;
            }
        }
        REQUIRE_MESSAGE(startIndex < count, "every contour of the test font has an on-curve point");
        std::vector<math::vec2> line = {math::vec2(contour[startIndex].x, contour[startIndex].y)};
        bool hasControl = false;
        math::vec2 control = math::vec2(0.0f);
        for (usize step = 1; step <= count; ++step) {
            const golden_ui_point &next = contour[(startIndex + step) % count];
            const math::vec2 position(next.x, next.y);
            if (!next.onCurve) {
                if (hasControl) {
                    golden_ui_add_curve(line, control, (control + position) * 0.5f);
                }
                control = position;
                hasControl = true;
                continue;
            }
            if (hasControl) {
                golden_ui_add_curve(line, control, position);
                hasControl = false;
            } else {
                line.push_back(position);
            }
        }
        return line;
    }

    /// <summary>
    /// The distance from 'point' to the segment from 'a' to 'b'.
    /// </summary>
    [[nodiscard]] f32 golden_ui_segment_distance(const math::vec2 &point, const math::vec2 &a, const math::vec2 &b) {
        const math::vec2 along = b - a;
        const f32 lengthSquared = glm::dot(along, along);
        const f32 t = lengthSquared > 0.0f ? std::clamp(glm::dot(point - a, along) / lengthSquared, 0.0f, 1.0f) : 0.0f;
        return glm::length(point - (a + along * t));
    }

    /// <summary>
    /// Bakes one glyph into a GOLDEN_UI_CELL square cell of 'page' at column 'cellX': the glyph's box centred in the
    /// cell at GOLDEN_UI_BAKE_EM_PX pixels to the em, each texel 128 plus its signed distance to the outline at its
    /// centre (positive inside by the nonzero rule) in 128 steps per GOLDEN_UI_SPREAD_PX, rounded and clamped.
    /// </summary>
    void golden_ui_bake(std::vector<u8> &page, u32 cellX, const golden_ui_glyph &glyph, f32 unitsPerEm) {
        const f32 scale = GOLDEN_UI_BAKE_EM_PX / unitsPerEm;
        const math::vec2 boxSize = (glyph.boxMax - glyph.boxMin) * scale;
        const f32 cell = static_cast<f32>(GOLDEN_UI_CELL);
        REQUIRE(boxSize.x + 2.0f * GOLDEN_UI_SPREAD_PX <= cell);
        REQUIRE(boxSize.y + 2.0f * GOLDEN_UI_SPREAD_PX <= cell);
        // Font units (y up) to cell pixels (y down).
        const math::vec2 offset((cell - boxSize.x) * 0.5f, (cell - boxSize.y) * 0.5f);
        const auto to_pixels = [&](const math::vec2 &units) {
            return math::vec2(
              offset.x + (units.x - glyph.boxMin.x) * scale,
              offset.y + (glyph.boxMax.y - units.y) * scale
            );
        };
        std::vector<std::vector<math::vec2>> lines = {};
        for (const std::vector<golden_ui_point> &contour : glyph.contours) {
            std::vector<math::vec2> line = golden_ui_flatten(contour);
            for (math::vec2 &point : line) {
                point = to_pixels(point);
            }
            lines.push_back(std::move(line));
        }
        for (u32 y = 0; y < GOLDEN_UI_CELL; ++y) {
            for (u32 x = 0; x < GOLDEN_UI_CELL; ++x) {
                const math::vec2 centre(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
                f32 distance = std::numeric_limits<f32>::max();
                i32 winding = 0;
                for (const std::vector<math::vec2> &line : lines) {
                    for (usize index = 0; index + 1 < line.size(); ++index) {
                        const math::vec2 &a = line[index];
                        const math::vec2 &b = line[index + 1];
                        distance = std::min(distance, golden_ui_segment_distance(centre, a, b));
                        const f32 side = (b.x - a.x) * (centre.y - a.y) - (centre.x - a.x) * (b.y - a.y);
                        if (a.y <= centre.y) {
                            winding += (b.y > centre.y && side > 0.0f) ? 1 : 0;
                        } else {
                            winding -= (b.y <= centre.y && side < 0.0f) ? 1 : 0;
                        }
                    }
                }
                const f32 signedDistance = winding != 0 ? distance : -distance;
                const f32 value = std::round(128.0f + signedDistance * 128.0f / GOLDEN_UI_SPREAD_PX);
                page[usize{y} * GOLDEN_UI_PAGE_WIDTH + cellX + x] = static_cast<u8>(std::clamp(value, 0.0f, 255.0f));
            }
        }
    }

    /// <summary>
    /// The SDF page of the hand-built test font's two outline glyphs: the ring in the first cell, the triangle in the
    /// second.
    /// </summary>
    [[nodiscard]] std::vector<u8> golden_ui_bake_page() {
        ligature_font_options options = {};
        options.outlineGlyphs = true;
        const std::vector<std::byte> font = make_ligature_font(options);
        const f32 unitsPerEm = static_cast<f32>(LIGATURE_FONT_UNITS_PER_EM);
        std::vector<u8> page(usize{GOLDEN_UI_PAGE_WIDTH} * GOLDEN_UI_PAGE_HEIGHT, u8{0});
        golden_ui_bake(page, 0, golden_ui_read_glyph(font, outline_glyph_id(options, outline_glyph::RING)), unitsPerEm);
        golden_ui_bake(
          page,
          GOLDEN_UI_CELL,
          golden_ui_read_glyph(font, outline_glyph_id(options, outline_glyph::TRIANGLE)),
          unitsPerEm
        );
        return page;
    }

    /// <summary>
    /// A coverage page from 'sdf': each texel's coverage of the outline, a half on the edge and saturated half a
    /// pixel inside or outside it, as a rasteriser's anti-aliased bitmap holds it (COVERAGE_TEXT's page).
    /// </summary>
    [[nodiscard]] std::vector<u8> golden_ui_coverage_page(const std::vector<u8> &sdf) {
        std::vector<u8> page = {};
        page.reserve(sdf.size());
        for (const u8 distance : sdf) {
            const f32 pixels = (static_cast<f32>(distance) - 128.0f) * GOLDEN_UI_SPREAD_PX / 128.0f;
            const f32 coverage = std::clamp(pixels + 0.5f, 0.0f, 1.0f);
            page.push_back(static_cast<u8>(std::lround(coverage * 255.0f)));
        }
        return page;
    }

    /*===========================================================================*/
    // The lists

    [[nodiscard]] u32 golden_ui_colour(const core::rgba8 &colour) noexcept {
        return pack_raster_colour(colour.r, colour.g, colour.b, colour.a);
    }

    /// <summary>
    /// The whole target as a clip.
    /// </summary>
    [[nodiscard]] math::rect golden_ui_full_clip() noexcept {
        return math::rect{
          math::vec2(0.0f),
          math::vec2(static_cast<f32>(GOLDEN_UI_WIDTH), static_cast<f32>(GOLDEN_UI_HEIGHT))
        };
    }

    /// <summary>
    /// One command of its own drawing 'area' (pixels of the target) with 'uv' across it.
    /// </summary>
    void golden_ui_add_quad(
      renderer::ui_draw_list &list,
      const math::rect &area,
      const math::rect &uv,
      u32 colour,
      const renderer::ui_draw_command &command
    ) {
        const u32 first = static_cast<u32>(list.vertices.size());
        list.vertices.push_back({area.min, uv.min, colour, 0});
        list.vertices.push_back({math::vec2(area.max.x, area.min.y), math::vec2(uv.max.x, uv.min.y), colour, 0});
        list.vertices.push_back({area.max, uv.max, colour, 0});
        list.vertices.push_back({math::vec2(area.min.x, area.max.y), math::vec2(uv.min.x, uv.max.y), colour, 0});
        renderer::ui_draw_command drawn = command;
        drawn.firstIndex = static_cast<u32>(list.indices.size());
        drawn.indexCount = 6;
        for (const u32 corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
            list.indices.push_back(first + corner);
        }
        list.commands.push_back(drawn);
    }

    /// <summary>
    /// A SOLID command under a clip.
    /// </summary>
    [[nodiscard]] renderer::ui_draw_command golden_ui_solid(const math::rect &clip) noexcept {
        renderer::ui_draw_command command = {};
        command.clip = clip;
        command.material = renderer::ui_material::SOLID;
        return command;
    }

    /// <summary>
    /// The first list: solid quads, a slanted triangle, a clipped quad and one after it, and a 1:1 image.
    /// </summary>
    [[nodiscard]] renderer::ui_draw_list golden_ui_shapes(
      renderer::render_target_id target,
      renderer::gpu_texture_id image
    ) {
        renderer::ui_draw_list list = {};
        list.target = target;
        const math::rect noUv = {};
        const math::rect full = golden_ui_full_clip();
        // Opaque, then translucent over it and over the background.
        golden_ui_add_quad(
          list,
          math::rect{math::vec2(8.0f, 8.0f), math::vec2(120.0f, 56.0f)},
          noUv,
          golden_ui_colour({0xe0, 0x60, 0x30, 0xff}),
          golden_ui_solid(full)
        );
        golden_ui_add_quad(
          list,
          math::rect{math::vec2(64.0f, 24.0f), math::vec2(176.0f, 88.0f)},
          noUv,
          golden_ui_colour({0x30, 0xa0, 0xf0, 0x80}),
          golden_ui_solid(full)
        );
        // A translucent quad under a clip whose edges cut through pixels: the scissor keeps those pixels
        // (x 24 to 101, y 70 to 112).
        golden_ui_add_quad(
          list,
          math::rect{math::vec2(16.0f, 64.0f), math::vec2(144.0f, 120.0f)},
          noUv,
          golden_ui_colour({0xff, 0xff, 0xff, 0xc0}),
          golden_ui_solid(math::rect{math::vec2(24.5f, 70.25f), math::vec2(100.75f, 111.5f)})
        );
        // After it, unclipped and outside its clip: it draws only if every command gets its own scissor.
        golden_ui_add_quad(
          list,
          math::rect{math::vec2(120.0f, 96.0f), math::vec2(140.0f, 118.0f)},
          noUv,
          golden_ui_colour(GOLDEN_UI_AFTER_CLIP),
          golden_ui_solid(full)
        );
        // A triangle with slanted edges, its corners off the pixel grid.
        const u32 first = static_cast<u32>(list.vertices.size());
        const u32 green = golden_ui_colour({0x60, 0xe0, 0x80, 0xff});
        list.vertices.push_back({math::vec2(180.25f, 60.5f), math::vec2(0.0f), green, 0});
        list.vertices.push_back({math::vec2(250.0f, 70.75f), math::vec2(0.0f), green, 0});
        list.vertices.push_back({math::vec2(200.5f, 120.0f), math::vec2(0.0f), green, 0});
        renderer::ui_draw_command triangle = golden_ui_solid(full);
        triangle.firstIndex = static_cast<u32>(list.indices.size());
        triangle.indexCount = 3;
        list.indices.insert(list.indices.end(), {first, first + 1, first + 2});
        list.commands.push_back(triangle);
        // The image at 1:1: every pixel centre samples a texel centre.
        renderer::ui_draw_command picture = {};
        picture.clip = full;
        picture.texture = image;
        picture.material = renderer::ui_material::IMAGE;
        const f32 size = static_cast<f32>(GOLDEN_UI_IMAGE_SIZE);
        golden_ui_add_quad(
          list,
          math::rect{math::vec2(208.0f, 8.0f), math::vec2(208.0f + size, 8.0f + size)},
          math::rect{math::vec2(0.0f), math::vec2(1.0f)},
          golden_ui_colour({0xff, 0xff, 0xff, 0xff}),
          picture
        );
        return list;
    }

    /// <summary>
    /// One text quad of the second list: a cell of the page drawn 'scale' target pixels per bake pixel.
    /// </summary>
    struct golden_ui_text_quad {
        std::string_view name = "";
        math::vec2 origin = math::vec2(0.0f);
        u32 cell = 0;               // 0: the ring, 1: the triangle
        f32 scale = 1.0f;           // target pixels per bake pixel (sdf_target_pixels_per_bake_pixel)

        [[nodiscard]] math::rect area() const noexcept {
            return math::rect{origin, origin + math::vec2(static_cast<f32>(GOLDEN_UI_CELL) * scale)};
        }
    };

    const std::array<golden_ui_text_quad, 8> GOLDEN_UI_TEXT_QUADS = {{
      {"ring at 2", {0.0f, 128.0f}, 0, 2.0f},
      {"triangle at 2", {64.0f, 128.0f}, 1, 2.0f},
      {"ring at 1", {136.0f, 128.0f}, 0, 1.0f},
      {"triangle at 1", {168.0f, 128.0f}, 1, 1.0f},
      {"ring at 0.75", {136.0f, 168.0f}, 0, 0.75f},
      {"triangle at 0.75", {160.0f, 168.0f}, 1, 0.75f},
      {"ring at 1.5, fractional", {204.5f, 166.25f}, 0, 1.5f},
      {"ring at 4", {256.0f, 96.0f}, 0, 4.0f},
    }};

    /// <summary>
    /// The second list: text from 'page' in 'material'; SDF_TEXT quads take the edge gain the paint step computes,
    /// COVERAGE_TEXT reads none.
    /// </summary>
    [[nodiscard]] renderer::ui_draw_list golden_ui_text(
      renderer::render_target_id target,
      renderer::gpu_texture_id page,
      renderer::ui_material material = renderer::ui_material::SDF_TEXT
    ) {
        renderer::ui_draw_list list = {};
        list.target = target;
        const f32 cellWidth = static_cast<f32>(GOLDEN_UI_CELL) / static_cast<f32>(GOLDEN_UI_PAGE_WIDTH);
        for (const golden_ui_text_quad &quad : GOLDEN_UI_TEXT_QUADS) {
            renderer::ui_draw_command command = {};
            command.clip = golden_ui_full_clip();
            command.texture = page;
            command.material = material;
            const f32 sizePx = GOLDEN_UI_BAKE_EM_PX * quad.scale;
            if (material == renderer::ui_material::SDF_TEXT) {
                command.edgeGain = sdf_edge_gain(
                  GOLDEN_UI_SPREAD_PX,
                  sdf_target_pixels_per_bake_pixel(sizePx, 1.0f, GOLDEN_UI_BAKE_EM_PX),
                  1.0f
                );
            }
            const f32 left = cellWidth * static_cast<f32>(quad.cell);
            golden_ui_add_quad(
              list,
              quad.area(),
              math::rect{math::vec2(left, 0.0f), math::vec2(left + cellWidth, 1.0f)},
              golden_ui_colour(GOLDEN_UI_TEXT),
              command
            );
        }
        return list;
    }

    [[nodiscard]] raster_material golden_ui_raster_material(renderer::ui_material material) {
        switch (material) {
            case renderer::ui_material::SOLID:
                return raster_material::SOLID;
            case renderer::ui_material::IMAGE:
                return raster_material::TEXTURE;
            case renderer::ui_material::SDF_TEXT:
                return raster_material::SDF;
            case renderer::ui_material::COVERAGE_TEXT:
                return raster_material::COVERAGE;
        }
        FAIL("a material soft_raster does not draw");
        return raster_material::SOLID;
    }

    /// <summary>
    /// The list as soft_raster reads it: the same vertices, indices, clips and edge gains, each texture by its id.
    /// </summary>
    [[nodiscard]] raster_draw_list golden_ui_to_raster(const renderer::ui_draw_list &list) {
        raster_draw_list result = {};
        for (const renderer::ui_vertex &vertex : list.vertices) {
            result.vertices.push_back(
              raster_vertex{vertex.position.x, vertex.position.y, vertex.uv.x, vertex.uv.y, vertex.colour}
            );
        }
        result.indices = list.indices;
        for (const renderer::ui_draw_command &command : list.commands) {
            raster_command converted = {};
            converted.clip = raster_clip{
              command.clip.min.x,
              command.clip.min.y,
              command.clip.max.x,
              command.clip.max.y
            };
            converted.texture = command.texture.to_u64();
            converted.firstIndex = command.firstIndex;
            converted.indexCount = command.indexCount;
            converted.edgeGain = command.edgeGain;
            converted.material = golden_ui_raster_material(command.material);
            result.commands.push_back(converted);
        }
        return result;
    }

    /// <summary>
    /// The image's texels: colour ramps across and down, a checker in blue, translucent in its lowest quarter.
    /// </summary>
    [[nodiscard]] std::vector<u8> golden_ui_image_pixels() {
        std::vector<u8> pixels = {};
        for (u32 y = 0; y < GOLDEN_UI_IMAGE_SIZE; ++y) {
            for (u32 x = 0; x < GOLDEN_UI_IMAGE_SIZE; ++x) {
                pixels.push_back(static_cast<u8>(x * 8));
                pixels.push_back(static_cast<u8>(y * 8));
                pixels.push_back(((x / 4 + y / 4) % 2) == 0 ? u8{0x20} : u8{0xd0});
                pixels.push_back(y >= GOLDEN_UI_IMAGE_SIZE * 3 / 4 ? u8{0x70} : u8{0xff});
            }
        }
        return pixels;
    }

    /*===========================================================================*/
    // The measurement

    [[nodiscard]] i32 golden_ui_difference(const core::rgba8 &a, const core::rgba8 &b) noexcept {
        const i32 red = std::abs(i32{a.r} - i32{b.r});
        const i32 green = std::abs(i32{a.g} - i32{b.g});
        const i32 blue = std::abs(i32{a.b} - i32{b.b});
        const i32 alpha = std::abs(i32{a.a} - i32{b.a});
        return std::max(std::max(red, green), std::max(blue, alpha));
    }

    /// <summary>
    /// The largest channel difference between the two pictures inside one text quad, split into the pixels the CPU
    /// covers 0 or 1 (the background or the text colour exactly) and the edge pixels between.
    /// </summary>
    struct golden_ui_text_error {
        i32 flat = 0;
        i32 edge = 0;
        u32 edgePixels = 0;
    };

    /// <summary>
    /// A range of pixel columns and rows, the right and bottom ends excluded.
    /// </summary>
    struct golden_ui_pixel_bounds {
        u32 left = 0;
        u32 top = 0;
        u32 right = 0;
        u32 bottom = 0;
    };

    /// <summary>
    /// The pixels 'area' touches, from the floor of its min to the ceiling of its max, clamped to 'image'.
    /// </summary>
    [[nodiscard]] golden_ui_pixel_bounds golden_ui_bounds(const core::image &image, const math::rect &area) {
        return golden_ui_pixel_bounds{
          .left = static_cast<u32>(std::floor(area.min.x)),
          .top = static_cast<u32>(std::floor(area.min.y)),
          .right = std::min(static_cast<u32>(std::ceil(area.max.x)), image.width()),
          .bottom = std::min(static_cast<u32>(std::ceil(area.max.y)), image.height()),
        };
    }

    /// <summary>
    /// 13.5's measurement of 'gpu' against 'cpu' inside 'area', over the given background.
    /// </summary>
    [[nodiscard]] golden_ui_text_error golden_ui_measure(
      const core::image &cpu,
      const core::image &gpu,
      const core::rgba8 &background,
      const math::rect &area
    ) {
        golden_ui_text_error error = {};
        const golden_ui_pixel_bounds bounds = golden_ui_bounds(cpu, area);
        for (u32 y = bounds.top; y < bounds.bottom; ++y) {
            for (u32 x = bounds.left; x < bounds.right; ++x) {
                const core::rgba8 expected = cpu.pixel(x, y);
                const i32 difference = golden_ui_difference(expected, gpu.pixel(x, y));
                if (expected == background || expected == GOLDEN_UI_TEXT) {
                    error.flat = std::max(error.flat, difference);
                } else {
                    error.edge = std::max(error.edge, difference);
                    ++error.edgePixels;
                }
            }
        }
        return error;
    }

    /// <summary>
    /// Pixels of 'image' inside 'area' that are not the background: what was drawn there.
    /// </summary>
    [[nodiscard]] u32 golden_ui_drawn_pixels(
      const core::image &image,
      const core::rgba8 &background,
      const math::rect &area
    ) {
        u32 drawn = 0;
        const golden_ui_pixel_bounds bounds = golden_ui_bounds(image, area);
        for (u32 y = bounds.top; y < bounds.bottom; ++y) {
            for (u32 x = bounds.left; x < bounds.right; ++x) {
                drawn += image.pixel(x, y) == background ? 0u : 1u;
            }
        }
        return drawn;
    }

    /// <summary>
    /// The golden backend's software adapter without a debug layer (as imgui_frame's device), its shader library and
    /// a renderer on it, destroyed in reverse order.
    /// </summary>
    struct golden_ui_renderer {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<rhi::shader_library> shaders = nullptr;
        std::unique_ptr<renderer::renderer> instance = nullptr;
    };

    /// <summary>
    /// Creates a golden_ui_renderer and its display-referred RGBA8_UNORM target of the picture's size, as the runtime's
    /// swapchain (13.3), or fails the case.
    /// </summary>
    [[nodiscard]] golden_ui_renderer golden_ui_make_renderer(renderer::render_target_id &target) {
        golden_ui_renderer created = {};
        rhi::device_desc deviceDesc = {};
        deviceDesc.backend = golden_backend();
        deviceDesc.preferSoftwareAdapter = true;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        created.device = std::move(device).value();
        REQUIRE(created.device->backend() == golden_backend());
        core::result<std::unique_ptr<rhi::shader_library>> shaders =
          rhi::shader_library::open(*created.device, shader_directory());
        CONJURE_REQUIRE_OK(shaders);
        created.shaders = std::move(shaders).value();
        renderer::renderer_desc rendererDesc = {};
        rendererDesc.device = created.device.get();
        rendererDesc.shaders = created.shaders.get();
        rendererDesc.cascadeResolution = 512;
        rendererDesc.atlasResolution = 1024;
        rendererDesc.enableImGui = false;
        core::result<std::unique_ptr<renderer::renderer>> instance = renderer::renderer::create(rendererDesc);
        CONJURE_REQUIRE_OK(instance);
        created.instance = std::move(instance).value();
        renderer::render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(GOLDEN_UI_WIDTH, GOLDEN_UI_HEIGHT);
        targetDesc.colourFormat = rhi::texture_format::RGBA8_UNORM;
        targetDesc.withDepth = false;
        core::result<renderer::render_target_id> createdTarget = created.instance->create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(createdTarget);
        target = createdTarget.value();
        return created;
    }

    /// <summary>
    /// Renders one frame of 'scene' or fails the case.
    /// </summary>
    void golden_ui_render(renderer::renderer &instance, renderer::render_scene &scene) {
        ++scene.frameIndex;
        CONJURE_REQUIRE_OK(instance.render(scene));
    }
}

TEST_SUITE("golden/ui") {

    TEST_CASE("golden - ui_draw_list on " CONJURE_GOLDEN_BACKEND " matches soft_raster within D11's tolerance") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        require_golden_run();
        log_capture logs = {};
        renderer::render_target_id target = {};
        const golden_ui_renderer golden = golden_ui_make_renderer(target);
        renderer::renderer *const instance = golden.instance.get();

        // The page goes up as zeros first; the image as RGBA8_SRGB, one mip; it keeps the texture's
        // default wrap, REPEAT, which the UI pass clamps.
        const std::vector<u8> page = golden_ui_bake_page();
        const std::vector<u8> blankPage(page.size(), u8{0});
        const renderer::gpu_texture_id pageId = instance->upload_glyph_page(
          GOLDEN_UI_PAGE_ASSET,
          GOLDEN_UI_PAGE_WIDTH,
          GOLDEN_UI_PAGE_HEIGHT,
          std::as_bytes(std::span<const u8>(blankPage))
        );
        REQUIRE(pageId.is_valid());
        const std::vector<u8> imagePixels = golden_ui_image_pixels();
        core::result<renderer::texture_asset> imageAsset = renderer::texture_asset::from_rgba8(
          GOLDEN_UI_IMAGE_SIZE,
          GOLDEN_UI_IMAGE_SIZE,
          std::as_bytes(std::span<const u8>(imagePixels)),
          renderer::texture_colour_space::SRGB,
          false
        );
        CONJURE_REQUIRE_OK(imageAsset);
        imageAsset.value().set_filter(renderer::sampler_filter::LINEAR);
        const renderer::gpu_texture_id imageId = instance->upload_texture(GOLDEN_UI_IMAGE_ASSET, imageAsset.value());
        REQUIRE(imageId.is_valid());

        // One view of an empty scene into the target: the background, tonemapped and blitted.
        renderer::render_scene scene = {};
        renderer::render_view view = {};
        view.target = target;
        view.flags = renderer::view_flags::NO_POST_PROCESS | renderer::view_flags::SKIP_SHADOWS;
        view.background = GOLDEN_UI_BACKGROUND;
        scene.views.push_back(view);
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        golden_ui_render(*instance, scene);
        core::result<core::image> withoutUi = instance->read_back(target);
        CONJURE_REQUIRE_OK(withoutUi);
        // The picture soft_raster starts from: one colour, the background's bytes up to the encoder's rounding.
        const core::rgba8 background = withoutUi.value().pixel(0, 0);
        u32 otherPixels = 0;
        for (u32 y = 0; y < GOLDEN_UI_HEIGHT; ++y) {
            for (u32 x = 0; x < GOLDEN_UI_WIDTH; ++x) {
                otherPixels += withoutUi.value().pixel(x, y) == background ? 0u : 1u;
            }
        }
        REQUIRE(otherPixels == 0);
        CHECK(golden_ui_difference(background, GOLDEN_UI_BACKGROUND) <= 1);

        const renderer::ui_draw_list shapes = golden_ui_shapes(target, imageId);
        const renderer::ui_draw_list text = golden_ui_text(target, pageId);
        scene.add_ui_list() = shapes;
        scene.add_ui_list() = text;
        // A frame drawn from the blank page, then the baked page written into the same texture.
        golden_ui_render(*instance, scene);
        CHECK(instance->upload_glyph_page(
                GOLDEN_UI_PAGE_ASSET,
                GOLDEN_UI_PAGE_WIDTH,
                GOLDEN_UI_PAGE_HEIGHT,
                std::as_bytes(std::span<const u8>(page))
              ) == pageId);
        golden_ui_render(*instance, scene);
        const renderer::render_stats &stats = instance->stats();
        CHECK(stats.uiListsDrawn == 2);
        CHECK(stats.uiListsRefused == 0);
        CHECK(stats.uiCommandsRefused == 0);
        CHECK(stats.uploadsPending == 0);
        CHECK(stats.count("ui_pass") == 1);
        REQUIRE_FALSE(stats.passNames.empty());
        CHECK(std::string_view(stats.passNames.back()) == "ui_pass");
        core::result<core::image> gpu = instance->read_back(target);
        CONJURE_REQUIRE_OK(gpu);
        REQUIRE(gpu.value().width() == GOLDEN_UI_WIDTH);
        REQUIRE(gpu.value().height() == GOLDEN_UI_HEIGHT);

        // The same lists on the CPU, over the same background.
        soft_raster raster(GOLDEN_UI_WIDTH, GOLDEN_UI_HEIGHT);
        raster.clear(background);
        raster.add_texture(raster_texture{
          .id = pageId.to_u64(),
          .width = GOLDEN_UI_PAGE_WIDTH,
          .height = GOLDEN_UI_PAGE_HEIGHT,
          .pixels = page.data(),
          .format = raster_texture_format::R8,
        });
        raster.add_texture(raster_texture{
          .id = imageId.to_u64(),
          .width = GOLDEN_UI_IMAGE_SIZE,
          .height = GOLDEN_UI_IMAGE_SIZE,
          .pixels = imagePixels.data(),
          .format = raster_texture_format::RGBA8,
        });
        for (const renderer::ui_draw_list *list : {&shapes, &text}) {
            const raster_stats drawn = raster.draw(golden_ui_to_raster(*list));
            CHECK(drawn.commands == list->commands.size());
            CHECK(drawn.rejectedCommands == 0);
            CHECK(drawn.unknownTextures == 0);
            CHECK(drawn.outOfRangeTriangles == 0);
        }
        const core::image cpu = raster.to_image();

        // A scissor per command on the GPU: the clipped quad is cut at its clip, and the quad after it draws in full.
        CHECK(gpu.value().pixel(20, 90) == background);
        CHECK(gpu.value().pixel(105, 90) == background);
        CHECK(golden_ui_difference(gpu.value().pixel(60, 95), background) > 100);
        // The scissor's edges, from the clip (24.5, 70.25)-(100.75, 111.5): a pixel the clip cuts through is kept
        // (columns 24 to 100, rows 70 to 111) and the first pixel past each edge is not, on all four sides.
        CHECK(golden_ui_difference(gpu.value().pixel(24, 90), background) > 100);
        CHECK(golden_ui_difference(gpu.value().pixel(100, 90), background) > 100);
        CHECK(gpu.value().pixel(23, 90) == background);
        CHECK(gpu.value().pixel(101, 90) == background);
        CHECK(golden_ui_difference(gpu.value().pixel(60, 70), background) > 100);
        CHECK(golden_ui_difference(gpu.value().pixel(60, 111), background) > 100);
        CHECK(gpu.value().pixel(60, 69) == background);
        CHECK(gpu.value().pixel(60, 112) == background);
        CHECK(golden_ui_difference(gpu.value().pixel(130, 108), GOLDEN_UI_AFTER_CLIP) <= 1);

        // 13.5's measurement: per text quad, the largest channel difference where the CPU's coverage is 0 or 1 and on
        // its edge pixels. Every quad drew text on both sides, and where coverage is 0 or 1 the two agree within
        // 1/255 (13.5), which D11 over the whole picture cannot see in one small quad. The edge figure is reported.
        for (const golden_ui_text_quad &quad : GOLDEN_UI_TEXT_QUADS) {
            CAPTURE(quad.name);
            CHECK(golden_ui_drawn_pixels(cpu, background, quad.area()) > 0);
            CHECK(golden_ui_drawn_pixels(gpu.value(), background, quad.area()) > 0);
            const golden_ui_text_error error = golden_ui_measure(cpu, gpu.value(), background, quad.area());
            MESSAGE(std::format(
              "{} on {}: largest difference {} where coverage is 0 or 1, {} on {} edge pixels",
              quad.name,
              CONJURE_GOLDEN_BACKEND,
              error.flat,
              error.edge,
              error.edgePixels
            ));
            CHECK(error.flat <= 1);
        }
        i32 largest = 0;
        for (u32 y = 0; y < GOLDEN_UI_HEIGHT; ++y) {
            for (u32 x = 0; x < GOLDEN_UI_WIDTH; ++x) {
                largest = std::max(largest, golden_ui_difference(cpu.pixel(x, y), gpu.value().pixel(x, y)));
            }
        }
        MESSAGE(std::format("largest channel difference over the picture: {}", largest));

        golden_options options = {};
        options.backendName = std::string(golden_image::platform_backend_name());
        const golden_result verdict = golden_image::compare_images(cpu, gpu.value(), options);
        if (!verdict.passed) {
            // Both pictures and their difference, for the nightly's uploaded test_output.
            const std::filesystem::path output = golden_image::output_directory("ui_draw_list", options);
            std::error_code ignored = {};
            std::filesystem::create_directories(output, ignored);
            CHECK(gpu.value().save_png(output / "actual.png").has_value());
            CHECK(cpu.save_png(output / "soft_raster.png").has_value());
            CHECK(golden_image::make_diff(cpu, gpu.value()).save_png(output / "diff.png").has_value());
        }
        CHECK_MESSAGE(verdict.passed, verdict.message);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("golden - COVERAGE_TEXT on a UI-only view on " CONJURE_GOLDEN_BACKEND " matches soft_raster") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        require_golden_run();
        log_capture logs = {};
        renderer::render_target_id target = {};
        const golden_ui_renderer golden = golden_ui_make_renderer(target);
        renderer::renderer &instance = *golden.instance;
        const std::vector<u8> page = golden_ui_coverage_page(golden_ui_bake_page());
        const renderer::gpu_texture_id pageId = instance.upload_glyph_page(
          GOLDEN_UI_PAGE_ASSET,
          GOLDEN_UI_PAGE_WIDTH,
          GOLDEN_UI_PAGE_HEIGHT,
          std::as_bytes(std::span<const u8>(page))
        );
        REQUIRE(pageId.is_valid());

        // No view: the game's list on its picture takes the UI-only view.
        renderer::render_scene scene = {};
        scene.shadows.enabled = false;
        scene.ssao.enabled = false;
        renderer::ui_draw_list text = golden_ui_text(target, pageId, renderer::ui_material::COVERAGE_TEXT);
        text.gamePicture = true;
        scene.add_ui_list() = text;
        golden_ui_render(instance, scene);
        const renderer::render_stats &stats = instance.stats();
        CHECK(stats.uiOnlyViews == 1);
        CHECK(stats.viewsRendered == 0);
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.uiListsRefused == 0);
        CHECK(stats.uiCommandsRefused == 0);
        CHECK(stats.uploadsPending == 0);
        REQUIRE(stats.passNames.size() == 1);
        CHECK(std::string_view(stats.passNames[0]) == "ui_pass");
        core::result<core::image> gpu = instance.read_back(target);
        CONJURE_REQUIRE_OK(gpu);
        REQUIRE(gpu.value().width() == GOLDEN_UI_WIDTH);
        REQUIRE(gpu.value().height() == GOLDEN_UI_HEIGHT);
        // The clear: opaque black where no text drew.
        constexpr core::rgba8 black = {0x00, 0x00, 0x00, 0xff};
        CHECK(gpu.value().pixel(0, 0) == black);
        CHECK(gpu.value().pixel(GOLDEN_UI_WIDTH - 1, 0) == black);

        soft_raster raster(GOLDEN_UI_WIDTH, GOLDEN_UI_HEIGHT);
        raster.clear(black);
        raster.add_texture(raster_texture{
          .id = pageId.to_u64(),
          .width = GOLDEN_UI_PAGE_WIDTH,
          .height = GOLDEN_UI_PAGE_HEIGHT,
          .pixels = page.data(),
          .format = raster_texture_format::R8,
        });
        const raster_stats drawn = raster.draw(golden_ui_to_raster(text));
        CHECK(drawn.commands == text.commands.size());
        CHECK(drawn.rejectedCommands == 0);
        CHECK(drawn.unknownTextures == 0);
        const core::image cpu = raster.to_image();

        for (const golden_ui_text_quad &quad : GOLDEN_UI_TEXT_QUADS) {
            CAPTURE(quad.name);
            CHECK(golden_ui_drawn_pixels(cpu, black, quad.area()) > 0);
            CHECK(golden_ui_drawn_pixels(gpu.value(), black, quad.area()) > 0);
            const golden_ui_text_error error = golden_ui_measure(cpu, gpu.value(), black, quad.area());
            MESSAGE(std::format(
              "COVERAGE_TEXT {} on {}: largest difference {} where coverage is 0 or 1, {} on {} edge pixels",
              quad.name,
              CONJURE_GOLDEN_BACKEND,
              error.flat,
              error.edge,
              error.edgePixels
            ));
            CHECK(error.flat <= 1);
        }

        golden_options options = {};
        options.backendName = std::string(golden_image::platform_backend_name());
        const golden_result verdict = golden_image::compare_images(cpu, gpu.value(), options);
        if (!verdict.passed) {
            const std::filesystem::path output = golden_image::output_directory("ui_coverage_text", options);
            std::error_code ignored = {};
            std::filesystem::create_directories(output, ignored);
            CHECK(gpu.value().save_png(output / "actual.png").has_value());
            CHECK(cpu.save_png(output / "soft_raster.png").has_value());
            CHECK(golden_image::make_diff(cpu, gpu.value()).save_png(output / "diff.png").has_value());
        }
        CHECK_MESSAGE(verdict.passed, verdict.message);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }
}
