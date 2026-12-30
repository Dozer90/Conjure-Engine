#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/soft_raster.h"
#include "conjure/testing/test_environment.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// icons.h (docs/design/04b_editor_widget_kit.md 3.16.6): the strict SVG subset with its problems by path, the built-in
// icons, and the registry's meshes drawn through a headless ImGui frame.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    [[nodiscard]] icon_parse_result parse_body(std::string_view body, std::string_view root = {}) {
        const std::string text = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"" + std::string(root) +
          ">" + std::string(body) + "</svg>";
        return parse_icon_svg(text);
    }

    [[nodiscard]] std::string describe(const std::vector<icon_problem> &problems) {
        std::string text = {};
        for (const icon_problem &problem : problems) {
            text += to_string(problem) + "\n";
        }
        return text;
    }

    [[nodiscard]] bool has_problem(const icon_parse_result &parsed, std::string_view path, std::string_view fragment) {
        for (const icon_problem &problem : parsed.problems) {
            if (problem.path == path && problem.message.find(fragment) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool near(const math::vec2 &left, const math::vec2 &right, f32 tolerance = 1.0e-3f) noexcept {
        return std::abs(left.x - right.x) <= tolerance && std::abs(left.y - right.y) <= tolerance;
    }

    /// <summary>
    /// The end point of a command (its point for MOVE and LINE, its last for CUBIC).
    /// </summary>
    [[nodiscard]] math::vec2 end_of(const icon_command &command) noexcept {
        return command.kind == icon_command_kind::CUBIC ? command.points[2] : command.points[0];
    }

    constexpr theme_colour WHITE = {255, 255, 255, 255};

    /// <summary>
    /// An icon file with a 16-unit square viewBox around 'body'.
    /// </summary>
    [[nodiscard]] std::string square_icon(std::string_view body) {
        return "<svg viewBox=\"0 0 16 16\">" + std::string(body) + "</svg>";
    }

    /// <summary>
    /// The vertices one draw of an icon wrote with its square at the origin, in a frame of its own.
    /// </summary>
    [[nodiscard]] std::vector<ImDrawVert> drawn_vertices(
      kit_test::kit_test_frame &frame,
      std::string_view name,
      f32 pixelSize,
      const theme_colour &colour = WHITE,
      icon_tint tint = icon_tint::OWN
    ) {
        std::vector<ImDrawVert> vertices = {};
        (void) frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            const int first = drawList.VtxBuffer.Size;
            const token_set &tokens = frame.kit().tokens();
            (void) frame.kit().icons().draw(drawList, name, math::vec2(0.0f, 0.0f), pixelSize, colour, tokens, tint);
            vertices.assign(drawList.VtxBuffer.Data + first, drawList.VtxBuffer.Data + drawList.VtxBuffer.Size);
        });
        return vertices;
    }

    /// <summary>
    /// The vertices as sorted (x, y, colour) keys, positions in thousandths of a pixel: two meshes that cover the same
    /// shape with the same fringes have equal keys whatever order their vertices and triangles came in.
    /// </summary>
    [[nodiscard]] std::vector<std::array<i64, 3>> vertex_keys(const std::vector<ImDrawVert> &vertices) {
        std::vector<std::array<i64, 3>> keys = {};
        for (const ImDrawVert &vertex : vertices) {
            keys.push_back({
              static_cast<i64>(std::lround(vertex.pos.x * 1000.0f)),
              static_cast<i64>(std::lround(vertex.pos.y * 1000.0f)),
              static_cast<i64>(vertex.col)
            });
        }
        std::sort(keys.begin(), keys.end());
        return keys;
    }

    /// <summary>
    /// The bounds of the vertices whose alpha is at least 'minimumAlpha' (every vertex by default).
    /// </summary>
    [[nodiscard]] rect bounds_of(const std::vector<ImDrawVert> &vertices, u32 minimumAlpha = 0) {
        rect bounds{
          math::vec2(std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()),
          math::vec2(std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest())
        };
        for (const ImDrawVert &vertex : vertices) {
            if (((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) < minimumAlpha) {
                continue;
            }
            bounds.min = math::vec2(std::min(bounds.min.x, vertex.pos.x), std::min(bounds.min.y, vertex.pos.y));
            bounds.max = math::vec2(std::max(bounds.max.x, vertex.pos.x), std::max(bounds.max.y, vertex.pos.y));
        }
        return bounds;
    }

    /// <summary>
    /// The vertices of one exact colour.
    /// </summary>
    [[nodiscard]] usize count_colour(const std::vector<ImDrawVert> &vertices, const theme_colour &colour) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        return static_cast<usize>(std::count_if(vertices.begin(), vertices.end(), [packed](const ImDrawVert &vertex) {
            return vertex.col == packed;
        }));
    }

    /// <summary>
    /// True when the parse reported a problem anywhere whose message contains 'fragment'.
    /// </summary>
    [[nodiscard]] bool has_message(const icon_parse_result &parsed, std::string_view fragment) {
        return std::any_of(parsed.problems.begin(), parsed.problems.end(), [fragment](const icon_problem &problem) {
            return problem.message.find(fragment) != std::string::npos;
        });
    }

    /// <summary>
    /// 'count' nested groups around 'inner', as group elements.
    /// </summary>
    [[nodiscard]] std::string nested_groups(usize count, std::string_view inner) {
        std::string text = {};
        for (usize index = 0; index < count; ++index) {
            text += "<g>";
        }
        text += inner;
        for (usize index = 0; index < count; ++index) {
            text += "</g>";
        }
        return text;
    }

    // The mockup's icons, plus check.tick: the checkbox's tick (3.16.12), the kit's one glyph the mockup does not
    // draw, shown to the owner in the Widget gallery.
    // editor UX round 2, UPDATE and items 2, 3, 7 and 12: the owner's three icons (space.global, space.local,
    // snap.magnet) and the house icons of the Scene view's options strip and the Inspector's settings button; the
    // owner's review note on item 12: view.shading.occlusion, the Shaded menu's icon while it shows ambient occlusion.
    constexpr std::array<std::string_view, 71> SPEC_NAMES = {
        "window.minimise", "window.maximise", "window.close", "tool.select", "tool.move", "tool.rotate", "tool.scale",
        "tool.rect", "snap.grid", "play.play", "play.pause", "play.step", "play.stop", "persist.pin",
        "persist.pin.outline", "history.undo", "history.redo", "chevron.down", "action.add", "action.remove", "search",
        "entity.scene", "entity.camera", "entity.script", "entity.group", "entity.prefab",
        "entity.light.directional", "entity.light.point", "entity.light.spot", "entity.light.skylight", "view.icons",
        "component.transform", "component.sprite", "component.script", "check.tick",
        "space.global", "space.local", "snap.magnet", "view.orthographic", "view.shading",
        "view.grid", "view.bounds", "view.physics", "view.gizmos", "view.info", "view.focus", "action.more",
        "view.fly_speed", "view.shading.occlusion", "asset.folder", "asset.folder.empty", "asset.file", "asset.problem",
        // The asset tiles' own filled set (#183).
        "tile.scene", "tile.prefab", "tile.model", "tile.texture", "tile.material", "tile.environment", "tile.sound",
        "tile.music", "tile.font", "tile.ui", "tile.script", "tile.file", "tile.folder", "tile.folder.empty",
        // Conjure's own (#469): the mark a project shows, and the wordmark with its flame apart, for its gradient.
        "brand.mark", "brand.wordmark", "brand.flame",
        "entity.particles",
    };

    // The owner's icons (editor UX round 2, UPDATE), shipped as his path data until the icon pass of #350.
    constexpr std::array<std::string_view, 3> OWNER_ICONS = {"space.global", "space.local", "snap.magnet"};

    /*-----------------------------------------------------------------------*/
    // The icons the mesher's measurements were taken on

    /// <summary>
    /// The names of the icons under data/kit_icons_2026_12: the built-ins of 2026-12-10 as they were drawn when the
    /// mesh baseline and the reference raster's thresholds were measured. The built-ins are redrawn now and then
    /// (#350); what the mesher makes of these drawings must not change with that.
    /// </summary>
    [[nodiscard]] std::vector<std::string> measured_icon_names() {
        std::vector<std::string> names = {};
        const std::filesystem::path folder = std::filesystem::path(CONJURE_EDITOR_TEST_DATA_DIR) / "kit_icons_2026_12";
        for (const std::filesystem::directory_entry &file : std::filesystem::directory_iterator(folder)) {
            names.push_back(file.path().stem().string());
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    /// <summary>
    /// Registers the measured drawings in place of the built-ins of the same names. Returns their names.
    /// </summary>
    std::vector<std::string> use_measured_icons(icon_registry &icons) {
        const std::vector<std::string> names = measured_icon_names();
        for (const std::string &name : names) {
            CAPTURE(name);
            std::ifstream file(
              std::filesystem::path(CONJURE_EDITOR_TEST_DATA_DIR) / "kit_icons_2026_12" / (name + ".svg"),
              std::ios::binary
            );
            REQUIRE(file.is_open());
            const std::string svg((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            (void) icons.remove(name);
            CONJURE_REQUIRE_OK(icons.add(name, svg));
        }
        return names;
    }

    /*-----------------------------------------------------------------------*/
    // Meshes as drawn, and rasterised

    /// <summary>
    /// What one draw of an icon wrote: its vertices, and its indices counted from its first vertex.
    /// </summary>
    struct drawn_mesh {
        std::vector<ImDrawVert> vertices = {};
        std::vector<ImDrawIdx> indices = {};
    };

    /// <summary>
    /// The vertices and indices one draw of an icon wrote at 'position', in a frame of its own; every paint white
    /// (icon_tint::CALLER), so a vertex's alpha is its coverage and no theme colour enters the mesh.
    /// </summary>
    [[nodiscard]] drawn_mesh drawn_mesh_of(
      kit_test::kit_test_frame &frame,
      std::string_view name,
      f32 pixelSize,
      const math::vec2 &position = math::vec2(0.0f, 0.0f)
    ) {
        drawn_mesh mesh = {};
        (void) frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            const int firstVertex = drawList.VtxBuffer.Size;
            const int firstIndex = drawList.IdxBuffer.Size;
            const u32 base = drawList._VtxCurrentIdx;
            const token_set &tokens = frame.kit().tokens();
            (void) frame.kit().icons().draw(drawList, name, position, pixelSize, WHITE, tokens, icon_tint::CALLER);
            const ImDrawVert *vertices = drawList.VtxBuffer.Data;
            mesh.vertices.assign(vertices + firstVertex, vertices + drawList.VtxBuffer.Size);
            for (int index = firstIndex; index < drawList.IdxBuffer.Size; ++index) {
                mesh.indices.push_back(static_cast<ImDrawIdx>(static_cast<u32>(drawList.IdxBuffer[index]) - base));
            }
        });
        return mesh;
    }

    /// <summary>
    /// A mesh drawn in white, rasterised alone by testing::soft_raster over opaque black in a 'side' x 'side' square:
    /// the coverage of each pixel (row by row from the top) and the rasteriser's counters.
    /// </summary>
    struct mesh_raster {
        std::vector<f32> coverage = {};
        testing::raster_stats stats = {};
    };

    [[nodiscard]] mesh_raster rasterise_mesh(const drawn_mesh &mesh, u32 side) {
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
        testing::soft_raster raster(side, side);
        raster.add_texture(testing::raster_texture{
          static_cast<u64>(atlas.TexID),
          static_cast<u32>(width),
          static_cast<u32>(height),
          pixels
        });
        raster.clear(core::rgba8{0, 0, 0, 255});

        // One draw list holding the mesh alone, in one command over the whole square.
        ImDrawList list(ImGui::GetDrawListSharedData());
        list.VtxBuffer.resize(static_cast<int>(mesh.vertices.size()));
        std::copy(mesh.vertices.begin(), mesh.vertices.end(), list.VtxBuffer.Data);
        list.IdxBuffer.resize(static_cast<int>(mesh.indices.size()));
        std::copy(mesh.indices.begin(), mesh.indices.end(), list.IdxBuffer.Data);
        ImDrawCmd command = {};
        command.ClipRect = ImVec4(0.0f, 0.0f, static_cast<f32>(side), static_cast<f32>(side));
        command.TextureId = atlas.TexID;
        command.ElemCount = static_cast<unsigned int>(mesh.indices.size());
        list.CmdBuffer.push_back(command);
        ImDrawData data = {};
        data.Valid = true;
        data.CmdLists.push_back(&list);
        data.CmdListsCount = 1;
        data.TotalVtxCount = list.VtxBuffer.Size;
        data.TotalIdxCount = list.IdxBuffer.Size;
        data.DisplayPos = ImVec2(0.0f, 0.0f);
        data.DisplaySize = ImVec2(static_cast<f32>(side), static_cast<f32>(side));
        data.FramebufferScale = ImVec2(1.0f, 1.0f);

        mesh_raster result = {};
        result.stats = raster.draw(data);
        result.coverage.resize(static_cast<usize>(side) * side);
        for (u32 y = 0; y < side; ++y) {
            for (u32 x = 0; x < side; ++x) {
                result.coverage[static_cast<usize>(y) * side + x] = static_cast<f32>(raster.pixel(x, y).r) / 255.0f;
            }
        }
        return result;
    }

    /*-----------------------------------------------------------------------*/
    // The reference raster (editor UX round 2, UPDATE Tests): an independent rasteriser of a parsed icon's fills,
    // written from the SVG rules alone (no icons.cpp internals), to judge what the mesher draws.

    // Each cubic is cut into this many chords: at 24 px no chord of an icon's curve strays a visible distance.
    constexpr u32 REFERENCE_CHORDS = 128;

    // Each pixel is sampled on a grid of this many samples a side (256 samples a pixel).
    constexpr u32 REFERENCE_SAMPLES = 16;

    // The pixels the meshes and references are compared on lie this far around the icon's square, so the
    // anti-aliasing fringe half a pixel outside it is kept.
    constexpr f32 RASTER_MARGIN = 2.0f;

    using reference_ring = std::vector<math::vec2>;

    /// <summary>
    /// The subpaths of an element's commands in pixels, the viewBox placed as the registry places it ('unit' pixels
    /// a unit, then 'offset'). Each is closed implicitly, as a fill closes it; a command after a closepath starts a
    /// new subpath where the closed one started.
    /// </summary>
    [[nodiscard]] std::vector<reference_ring> reference_rings(
      const std::vector<icon_command> &commands,
      f32 unit,
      const math::vec2 &offset
    ) {
        std::vector<reference_ring> rings = {};
        const auto to_pixels = [&](const math::vec2 &point) {
            return math::vec2(point.x * unit + offset.x, point.y * unit + offset.y);
        };
        math::vec2 current(0.0f, 0.0f);
        math::vec2 start(0.0f, 0.0f);
        bool open = false;
        const auto open_ring = [&]() {
            if (!open) {
                rings.push_back({start});
                open = true;
            }
        };
        for (const icon_command &command : commands) {
            switch (command.kind) {
                case icon_command_kind::MOVE:
                    current = to_pixels(command.points[0]);
                    start = current;
                    rings.push_back({current});
                    open = true;
                    break;
                case icon_command_kind::LINE:
                    open_ring();
                    current = to_pixels(command.points[0]);
                    rings.back().push_back(current);
                    break;
                case icon_command_kind::CUBIC: {
                    open_ring();
                    const math::vec2 first = to_pixels(command.points[0]);
                    const math::vec2 second = to_pixels(command.points[1]);
                    const math::vec2 end = to_pixels(command.points[2]);
                    for (u32 chord = 1; chord <= REFERENCE_CHORDS; ++chord) {
                        const f32 t = static_cast<f32>(chord) / static_cast<f32>(REFERENCE_CHORDS);
                        const f32 u = 1.0f - t;
                        const f32 a = u * u * u;
                        const f32 b = 3.0f * u * u * t;
                        const f32 c = 3.0f * u * t * t;
                        const f32 d = t * t * t;
                        rings.back().push_back(math::vec2(
                          current.x * a + first.x * b + second.x * c + end.x * d,
                          current.y * a + first.y * b + second.y * c + end.y * d
                        ));
                    }
                    current = end;
                    break;
                }
                case icon_command_kind::CLOSE:
                    current = start;
                    open = false;
                    break;
            }
        }
        return rings;
    }

    /// <summary>
    /// The distance from a point to a segment.
    /// </summary>
    [[nodiscard]] f32 distance_to_segment(const math::vec2 &point, const math::vec2 &from, const math::vec2 &to) {
        const f32 dx = to.x - from.x;
        const f32 dy = to.y - from.y;
        const f32 lengthSquared = dx * dx + dy * dy;
        f32 along = 0.0f;
        if (lengthSquared > 0.0f) {
            along = std::clamp(((point.x - from.x) * dx + (point.y - from.y) * dy) / lengthSquared, 0.0f, 1.0f);
        }
        return std::hypot(point.x - (from.x + dx * along), point.y - (from.y + dy * along));
    }

    /// <summary>
    /// What the reference raster gives a 'side' x 'side' square of pixels (row by row from the top): each pixel's
    /// coverage, and the distance from its centre to the nearest outline of a filled element.
    /// </summary>
    struct reference_raster {
        std::vector<f32> coverage = {};
        std::vector<f32> edgeDistance = {};
    };

    /// <summary>
    /// The reference raster of an icon's fills drawn as a 'pixelSize' square at ('margin', 'margin'): per filled
    /// element, the winding number of each of 16 x 16 samples a pixel decides under the element's fill rule whether
    /// the sample is inside (nonzero: not zero; evenodd: odd); the pixel's coverage is the inside share times the
    /// fill opacity, and the elements are composited over each other in order, as a draw list blends them. Strokes
    /// are not drawn: the icons it judges are fills alone.
    /// </summary>
    [[nodiscard]] reference_raster reference_of(const icon_definition &icon, f32 pixelSize, f32 margin, u32 side) {
        const f32 boxWidth = icon.viewBox.width();
        const f32 boxHeight = icon.viewBox.height();
        const f32 unit = pixelSize / std::max(boxWidth, boxHeight);
        const math::vec2 offset(
          margin - icon.viewBox.min.x * unit + (pixelSize - boxWidth * unit) * 0.5f,
          margin - icon.viewBox.min.y * unit + (pixelSize - boxHeight * unit) * 0.5f
        );
        const usize pixelCount = static_cast<usize>(side) * side;
        reference_raster result = {};
        result.coverage.assign(pixelCount, 0.0f);
        result.edgeDistance.assign(pixelCount, std::numeric_limits<f32>::max());

        struct crossing {
            f32 x = 0.0f;
            i32 direction = 0;
        };
        std::vector<crossing> crossings = {};
        std::vector<u32> inside(pixelCount, 0);
        for (const icon_element &element : icon.elements) {
            if (element.fill.kind == icon_paint_kind::NONE || !(element.fillOpacity > 0.0f)) {
                continue;
            }
            const std::vector<reference_ring> rings = reference_rings(element.path, unit, offset);
            std::fill(inside.begin(), inside.end(), 0u);
            for (u32 row = 0; row < side * REFERENCE_SAMPLES; ++row) {
                const f32 y = (static_cast<f32>(row) + 0.5f) / static_cast<f32>(REFERENCE_SAMPLES);
                // Where each edge crosses the sample row, and which way: an edge owns its upper end, not its lower.
                crossings.clear();
                for (const reference_ring &ring : rings) {
                    for (usize index = 0; index < ring.size(); ++index) {
                        const math::vec2 &from = ring[index];
                        const math::vec2 &to = ring[(index + 1) % ring.size()];
                        if ((from.y <= y) == (to.y <= y)) {
                            continue;
                        }
                        const f32 x = from.x + (y - from.y) * (to.x - from.x) / (to.y - from.y);
                        crossings.push_back({x, to.y > from.y ? 1 : -1});
                    }
                }
                std::sort(crossings.begin(), crossings.end(), [](const crossing &left, const crossing &right) {
                    return left.x < right.x;
                });
                // The winding number of a sample sums the crossings to its left.
                usize next = 0;
                i32 winding = 0;
                for (u32 column = 0; column < side * REFERENCE_SAMPLES; ++column) {
                    const f32 x = (static_cast<f32>(column) + 0.5f) / static_cast<f32>(REFERENCE_SAMPLES);
                    while (next < crossings.size() && crossings[next].x < x) {
                        winding += crossings[next].direction;
                        ++next;
                    }
                    const bool filled = element.fillRule == icon_fill_rule::EVENODD ? (winding % 2) != 0 : winding != 0;
                    if (filled) {
                        ++inside[static_cast<usize>(row / REFERENCE_SAMPLES) * side + column / REFERENCE_SAMPLES];
                    }
                }
            }
            const f32 samples = static_cast<f32>(REFERENCE_SAMPLES * REFERENCE_SAMPLES);
            for (usize pixel = 0; pixel < pixelCount; ++pixel) {
                const f32 covered = static_cast<f32>(inside[pixel]) / samples * std::min(element.fillOpacity, 1.0f);
                result.coverage[pixel] += covered * (1.0f - result.coverage[pixel]);
            }
            for (u32 y = 0; y < side; ++y) {
                for (u32 x = 0; x < side; ++x) {
                    const math::vec2 centre(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
                    f32 &nearest = result.edgeDistance[static_cast<usize>(y) * side + x];
                    for (const reference_ring &ring : rings) {
                        for (usize index = 0; index < ring.size(); ++index) {
                            const math::vec2 &next = ring[(index + 1) % ring.size()];
                            nearest = std::min(nearest, distance_to_segment(centre, ring[index], next));
                        }
                    }
                }
            }
        }
        return result;
    }

    // A pixel whose centre lies further than this from every outline lies more than a pixel from any edge.
    constexpr f32 FAR_FROM_EDGE = 1.5f;

    /// <summary>
    /// How a mesh's coverage differs from the reference: the mean absolute difference over the pixels either covers,
    /// and the most coverage the mesh gives a pixel the reference leaves empty that lies more than a pixel from any
    /// edge (a hole the mesh filled, or a shape where there is none).
    /// </summary>
    struct raster_comparison {
        f32 meanError = 0.0f;
        f32 worstFarOutside = 0.0f;
    };

    [[nodiscard]] raster_comparison compare_rasters(const std::vector<f32> &mesh, const reference_raster &reference) {
        raster_comparison result = {};
        f32 errorSum = 0.0f;
        usize footprint = 0;
        for (usize pixel = 0; pixel < mesh.size(); ++pixel) {
            const f32 expected = reference.coverage[pixel];
            if (expected > 0.0f || mesh[pixel] > 0.0f) {
                errorSum += std::abs(mesh[pixel] - expected);
                ++footprint;
            }
            if (expected == 0.0f && reference.edgeDistance[pixel] > FAR_FROM_EDGE) {
                result.worstFarOutside = std::max(result.worstFarOutside, mesh[pixel]);
            }
        }
        result.meanError = footprint > 0 ? errorSum / static_cast<f32>(footprint) : 0.0f;
        return result;
    }

    /// <summary>
    /// The side in pixels of the square a 'pixelSize' icon is compared on.
    /// </summary>
    [[nodiscard]] u32 raster_side(f32 pixelSize) noexcept {
        return static_cast<u32>(pixelSize + 2.0f * RASTER_MARGIN);
    }

    /// <summary>
    /// The mesh and the reference side by side (mesh | reference), white on black, each pixel eight pixels a side, a
    /// grey bar between them, written as a PNG for the owner's review. Returns the error when the folder cannot be made
    /// or the PNG cannot be written.
    /// </summary>
    [[nodiscard]] core::result<void> write_side_by_side(
      const std::vector<f32> &mesh,
      const std::vector<f32> &reference,
      u32 side,
      const std::filesystem::path &path
    ) {
        constexpr u32 ZOOM = 8;
        const u32 panel = side * ZOOM;
        core::image image(panel * 2 + ZOOM, panel);
        image.fill(core::rgba8{0x80, 0x80, 0x80, 0xff});
        const auto level = [](f32 coverage) {
            return static_cast<u8>(std::lround(std::clamp(coverage, 0.0f, 1.0f) * 255.0f));
        };
        for (u32 y = 0; y < panel; ++y) {
            for (u32 x = 0; x < panel; ++x) {
                const usize pixel = static_cast<usize>(y / ZOOM) * side + x / ZOOM;
                const u8 meshLevel = level(mesh[pixel]);
                const u8 referenceLevel = level(reference[pixel]);
                image.set_pixel(x, y, core::rgba8{meshLevel, meshLevel, meshLevel, 0xff});
                image.set_pixel(panel + ZOOM + x, y, core::rgba8{referenceLevel, referenceLevel, referenceLevel, 0xff});
            }
        }
        std::error_code failure = {};
        std::filesystem::create_directories(path.parent_path(), failure);
        if (failure) {
            return core::error(core::error_code::IO_FAILURE, failure.message());
        }
        return image.save_png(path);
    }

    /// <summary>
    /// An icon file drawing every subpath of an icon's fills as a filled path of its own: the union of its subpaths,
    /// what a mesher that knows no holes draws (in the same viewBox, so the reference of the icon itself judges it).
    /// </summary>
    [[nodiscard]] std::string solid_variant(const icon_definition &icon) {
        std::string body = {};
        std::string data = {};
        const auto flush = [&]() {
            if (!data.empty()) {
                body += std::format("<path d=\"{}\" fill=\"currentColor\"/>", data);
                data.clear();
            }
        };
        for (const icon_element &element : icon.elements) {
            for (const icon_command &command : element.path) {
                switch (command.kind) {
                    case icon_command_kind::MOVE:
                        flush();
                        data += std::format("M{} {}", command.points[0].x, command.points[0].y);
                        break;
                    case icon_command_kind::LINE:
                        data += std::format("L{} {}", command.points[0].x, command.points[0].y);
                        break;
                    case icon_command_kind::CUBIC:
                        data += std::format(
                          "C{} {} {} {} {} {}",
                          command.points[0].x,
                          command.points[0].y,
                          command.points[1].x,
                          command.points[1].y,
                          command.points[2].x,
                          command.points[2].y
                        );
                        break;
                    case icon_command_kind::CLOSE:
                        data += "Z";
                        break;
                }
            }
            flush();
        }
        return std::format(
          "<svg viewBox=\"{} {} {} {}\">{}</svg>",
          icon.viewBox.min.x,
          icon.viewBox.min.y,
          icon.viewBox.width(),
          icon.viewBox.height(),
          body
        );
    }

    /// <summary>
    /// True when every element of an icon that paints anything paints a fill alone: what the reference raster draws.
    /// </summary>
    [[nodiscard]] bool fills_only(const icon_definition &icon) noexcept {
        bool filled = false;
        for (const icon_element &element : icon.elements) {
            const bool stroked = element.stroke.kind != icon_paint_kind::NONE && element.strokeOpacity > 0.0f &&
              element.strokeWidth > 0.0f;
            if (stroked) {
                return false;
            }
            filled = filled || element.fill.kind != icon_paint_kind::NONE;
        }
        return filled;
    }

    /// <summary>
    /// One icon drawn at a size and compared with the reference raster of 'reference' (the icon itself by default).
    /// </summary>
    struct icon_check {
        raster_comparison comparison = {};
        mesh_raster mesh = {};
        reference_raster reference = {};
        u32 side = 0;
    };

    [[nodiscard]] icon_check check_against_reference(
      kit_test::kit_test_frame &frame,
      std::string_view name,
      const icon_definition &reference,
      f32 pixelSize
    ) {
        icon_check check = {};
        check.side = raster_side(pixelSize);
        const drawn_mesh mesh = drawn_mesh_of(frame, name, pixelSize, math::vec2(RASTER_MARGIN, RASTER_MARGIN));
        check.mesh = rasterise_mesh(mesh, check.side);
        check.reference = reference_of(reference, pixelSize, RASTER_MARGIN, check.side);
        check.comparison = compare_rasters(check.mesh.coverage, check.reference);
        return check;
    }

#if CONJURE_COMPILER_MSVC
    // Only the MSVC build checks the digests (see the mesh baseline test), so only it has the function.
    /// <summary>
    /// The 64-bit FNV-1a digest of vertex keys, each value's eight bytes from the lowest.
    /// </summary>
    [[nodiscard]] u64 digest_of(const std::vector<std::array<i64, 3>> &keys) noexcept {
        u64 hash = 0xcbf29ce484222325ull;
        for (const std::array<i64, 3> &key : keys) {
            for (const i64 value : key) {
                const u64 bits = static_cast<u64>(value);
                for (u32 byte = 0; byte < 8; ++byte) {
                    hash ^= (bits >> (byte * 8)) & 0xFFull;
                    hash *= 0x100000001b3ull;
                }
            }
        }
        return hash;
    }
#endif
}

namespace {
    /*-----------------------------------------------------------------------*/
    // The reference raster's thresholds

    // Calibrated at c9a29268 (editor-ux2 after ux2.themes) on the mesher before holes, before any hole code was written
    // (editor UX round 2, UPDATE Tests): (a) the built-ins that paint fills alone and have no hole (action.more,
    // play.pause, play.play, play.step, play.stop, snap.magnet, tab.game) at 16, 18 and 24 px: worst mean absolute
    // coverage error 0.06578 (action.more at 24 px; snap.magnet 0.06028 at 16 px), worst far-outside pixel 0; (b)
    // space.global and space.local drawn solid by that mesher: mean 0.37504, 0.37844, 0.38631 and 0.54531, 0.54738,
    // 0.54787 at 16, 18 and 24 px, worst far-outside pixel 0, 0, 1 and 1, 1, 1, so rejected at every size. The
    // thresholds are max(0.06, 1.25 x the worst of (a)) and max(0.25, 1.25 x the worst of (a)); they never change to
    // let a mesher pass.
    constexpr f32 CALIBRATED_WORST_MEAN_ERROR = 0.06578f;
    constexpr f32 CALIBRATED_WORST_FAR_OUTSIDE = 0.0f;
    constexpr f32 REFERENCE_MAX_MEAN_ERROR = std::max(0.06f, 1.25f * CALIBRATED_WORST_MEAN_ERROR);
    constexpr f32 REFERENCE_MAX_FAR_OUTSIDE = std::max(0.25f, 1.25f * CALIBRATED_WORST_FAR_OUTSIDE);
    /// The owner accepted space.global at 16 and 18 px (2026-12-10): its rings are under a pixel wide there, and
    /// ImGui's anti-aliased fill draws them a touch heavier than the reference (0.0845 measured). Only that icon at
    /// those sizes gets this limit; every other icon and size keeps REFERENCE_MAX_MEAN_ERROR.
    constexpr f32 OWNER_ACCEPTED_GLOBAL_MEAN_ERROR = 0.086f;

    /// <summary>
    /// True when a mesh is within the reference raster's thresholds.
    /// </summary>
    [[nodiscard]] bool within_thresholds(const icon_check &check) noexcept {
        return check.comparison.meanError <= REFERENCE_MAX_MEAN_ERROR &&
          check.comparison.worstFarOutside <= REFERENCE_MAX_FAR_OUTSIDE;
    }

    /// <summary>
    /// Registers a 16-unit icon around 'body' under 'name' (once) and checks its mesh at a size against the reference.
    /// </summary>
    [[nodiscard]] icon_check registered_check(
      kit_test::kit_test_frame &frame,
      std::string_view name,
      std::string_view body,
      f32 pixelSize
    ) {
        icon_registry &icons = frame.kit().icons();
        if (!icons.contains(name)) {
            CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
        }
        return check_against_reference(frame, name, *icons.find(name), pixelSize);
    }

    /// <summary>
    /// The mesh's coverage of the pixel holding a point of a 16-unit icon, in viewBox units.
    /// </summary>
    [[nodiscard]] f32 coverage_at(const icon_check &check, f32 pixelSize, f32 x, f32 y) {
        const f32 unit = pixelSize / 16.0f;
        const u32 column = static_cast<u32>(std::floor(RASTER_MARGIN + x * unit));
        const u32 row = static_cast<u32>(std::floor(RASTER_MARGIN + y * unit));
        REQUIRE(column < check.side);
        REQUIRE(row < check.side);
        return check.mesh.coverage[static_cast<usize>(row) * check.side + column];
    }

    // Two circles about (8, 8) of radii 7 and 3.5: both clockwise on screen, or the inner one counter-clockwise.
    constexpr std::string_view SAME_WOUND_CIRCLES =
      "M15 8A7 7 0 1 1 1 8A7 7 0 1 1 15 8ZM11.5 8A3.5 3.5 0 1 1 4.5 8A3.5 3.5 0 1 1 11.5 8Z";
    constexpr std::string_view OPPOSITE_WOUND_CIRCLES =
      "M15 8A7 7 0 1 1 1 8A7 7 0 1 1 15 8ZM11.5 8A3.5 3.5 0 1 0 4.5 8A3.5 3.5 0 1 0 11.5 8Z";

    /*-----------------------------------------------------------------------*/
    // The hostile file

    // Three elements alike, each 1359 points: an outer of 4 + HOSTILE_SLITS points whose right side zigzags, around
    // HOSTILE_SLITS slits of 4 points each, long thin holes across its width. Every edge of an element meets every
    // other in x, so the crossing check tests nearly every pair; every slit's corners are reflex, so each ear is
    // tested against nearly all of them; and every slit is bridged.
    constexpr usize HOSTILE_ELEMENTS = 3;
    constexpr usize HOSTILE_SLITS = 271;
    constexpr usize HOSTILE_POINTS = 4 + HOSTILE_SLITS + 4 * HOSTILE_SLITS;

    /// <summary>
    /// One element of the hostile file, by evenodd, as path data without a closepath (one command a point).
    /// </summary>
    [[nodiscard]] std::string hostile_element() {
        const auto slit_y = [](usize slit) {
            return 2.0f + 12.0f * (static_cast<f32>(slit) + 0.5f) / static_cast<f32>(HOSTILE_SLITS);
        };
        std::string data = "M1 1L15 1";
        for (usize slit = 0; slit < HOSTILE_SLITS; ++slit) {
            data += std::format("L{} {}", slit % 2 == 0 ? 15.0f : 15.05f, slit_y(slit));
        }
        data += "L15 15L1 15";
        for (usize slit = 0; slit < HOSTILE_SLITS; ++slit) {
            data += std::format("M3 {}H13V{}H3", slit_y(slit) - 0.01f, slit_y(slit) + 0.01f);
        }
        return std::format("<path d=\"{}\" fill=\"currentColor\" fill-rule=\"evenodd\"/>", data);
    }

    /*-----------------------------------------------------------------------*/
    // The built-ins' meshes before the hole mesher

    /// <summary>
    /// One built-in's mesh at one size: its vertex and index counts and the digest of its vertex keys.
    /// </summary>
    struct mesh_baseline {
        std::string_view name = {};
        u32 size = 0;
        usize vertices = 0;
        usize indices = 0;
        u64 digest = 0;
    };

    // Captured at c9a29268 (editor-ux2 after ux2.themes, before the hole mesher) with Visual Studio 18 (MSVC) in the
    // Development preset by drawn_mesh_of() at scale 1, every paint white: every built-in of then but space.global and
    // space.local, whose meshes gain their holes by design, at 14, 16, 18 and 24 px.
    constexpr std::array<mesh_baseline, 172> MESH_BASELINE = {{
            {"action.add", 14, 16, 36, 0x7df296f1ad444541ull},
            {"action.add", 16, 8, 12, 0xbb51de484452ea45ull},
            {"action.add", 18, 16, 36, 0x024b6b673366b325ull},
            {"action.add", 24, 8, 12, 0x7308608249cef94dull},
            {"action.more", 14, 48, 198, 0x0643be10099a43adull},
            {"action.more", 16, 48, 198, 0x8e5bd370b41a7a78ull},
            {"action.more", 18, 48, 198, 0x9c4fe2952cf2e5beull},
            {"action.more", 24, 48, 198, 0xb7429faa4ef080beull},
            {"action.remove", 14, 16, 36, 0x088f3e973aa0a791ull},
            {"action.remove", 16, 16, 36, 0xc1e295c2898f16b5ull},
            {"action.remove", 18, 16, 36, 0xe4424edfeb4373edull},
            {"action.remove", 24, 16, 36, 0x40e760f2e80241c9ull},
            {"check.tick", 14, 88, 360, 0x9715e0a665c4ee7eull},
            {"check.tick", 16, 88, 360, 0xd1b024b7abac0df8ull},
            {"check.tick", 18, 88, 360, 0xa996c8487627c15full},
            {"check.tick", 24, 88, 360, 0x7b50ec1341464505ull},
            {"chevron.down", 14, 12, 36, 0x95e29a529e0f8db7ull},
            {"chevron.down", 16, 12, 36, 0x43ffaa296b37ef46ull},
            {"chevron.down", 18, 12, 36, 0x24840e6be9836b05ull},
            {"chevron.down", 24, 12, 36, 0xc537b6d32ae2a130ull},
            {"component.script", 14, 24, 72, 0x81dba70f6ce65e72ull},
            {"component.script", 16, 24, 72, 0x3a41047beb40e7feull},
            {"component.script", 18, 24, 72, 0x72598a92469a663dull},
            {"component.script", 24, 24, 72, 0x2e2044bb074953f3ull},
            {"component.sprite", 14, 68, 288, 0x26f071b3c969bc13ull},
            {"component.sprite", 16, 68, 288, 0x912bdd86f508db78ull},
            {"component.sprite", 18, 68, 288, 0x8dceacc6ed8e5037ull},
            {"component.sprite", 24, 68, 288, 0x8f7f791535381c23ull},
            {"component.transform", 14, 16, 36, 0x050e82055177d745ull},
            {"component.transform", 16, 16, 36, 0x990ac3b3c0b14fedull},
            {"component.transform", 18, 16, 36, 0xa01928a27a946bb5ull},
            {"component.transform", 24, 16, 36, 0xf732d48c32cd4d95ull},
            {"entity.camera", 14, 64, 270, 0x660e867a1cd57bb7ull},
            {"entity.camera", 16, 64, 270, 0xf0d2125ee7ecea14ull},
            {"entity.camera", 18, 64, 270, 0x759ec7588ee55e27ull},
            {"entity.camera", 24, 64, 270, 0x3005dba69d725cffull},
            {"entity.group", 14, 192, 864, 0x50a5e216f0e30eddull},
            {"entity.group", 16, 192, 864, 0xd19d0f17d74a463dull},
            {"entity.group", 18, 192, 864, 0x7dc89fa46ec34c1dull},
            {"entity.group", 24, 192, 864, 0x206df7edf49ec53dull},
            {"entity.prefab", 14, 24, 108, 0x686a632b8354cfebull},
            {"entity.prefab", 16, 24, 108, 0x15c219822feb3e9aull},
            {"entity.prefab", 18, 24, 108, 0xf6be7105234e8fb2ull},
            {"entity.prefab", 24, 24, 108, 0x56478e870d4cb5a2ull},
            {"entity.scene", 14, 48, 216, 0xf67e09fceffef095ull},
            {"entity.scene", 16, 48, 216, 0xbf83358bf60e85cdull},
            {"entity.scene", 18, 48, 216, 0xb1de1a93a85dc265ull},
            {"entity.scene", 24, 48, 216, 0xfa66e57187700cb9ull},
            {"entity.script", 14, 24, 72, 0x81dba70f6ce65e72ull},
            {"entity.script", 16, 24, 72, 0x3a41047beb40e7feull},
            {"entity.script", 18, 24, 72, 0x72598a92469a663dull},
            {"entity.script", 24, 24, 72, 0x2e2044bb074953f3ull},
            {"history.redo", 14, 48, 180, 0x813a26f33cb6385dull},
            {"history.redo", 16, 48, 180, 0xae853cec9bcbe003ull},
            {"history.redo", 18, 48, 180, 0x538ca71041b9e01aull},
            {"history.redo", 24, 48, 180, 0x29b3aa6d14488fb6ull},
            {"history.undo", 14, 48, 180, 0x108581ea520af9fbull},
            {"history.undo", 16, 48, 180, 0x5c05a4c1548926eeull},
            {"history.undo", 18, 48, 180, 0xa6047c730f5f4014ull},
            {"history.undo", 24, 48, 180, 0x89d46c7812a340f5ull},
            {"persist.pin.outline", 14, 144, 606, 0xb3bc8670db8dd0b9ull},
            {"persist.pin.outline", 16, 144, 606, 0xbed90ed053c7a7ceull},
            {"persist.pin.outline", 18, 144, 606, 0x42906c9a2c69a0b0ull},
            {"persist.pin.outline", 24, 144, 606, 0xe7487790d5bef0abull},
            {"persist.pin", 14, 156, 654, 0x2d100402dc81ca24ull},
            {"persist.pin", 16, 156, 654, 0xb8e360d6d56bb9adull},
            {"persist.pin", 18, 156, 654, 0x35117e83e40865c2ull},
            {"persist.pin", 24, 156, 654, 0x3679d474690ce052ull},
            {"play.pause", 14, 16, 60, 0x6e6acdf66f3850ddull},
            {"play.pause", 16, 16, 60, 0xb2b38d7a5585a615ull},
            {"play.pause", 18, 16, 60, 0x3b61c10b35baa261ull},
            {"play.pause", 24, 16, 60, 0xb07467ab0c2d3aa1ull},
            {"play.play", 14, 6, 21, 0x42665656f40c4d7full},
            {"play.play", 16, 6, 21, 0xc2dea37624d2c942ull},
            {"play.play", 18, 6, 21, 0x2c64293903a14481ull},
            {"play.play", 24, 6, 21, 0x21e495a36c5cecd1ull},
            {"play.step", 14, 14, 51, 0x2ffac313f35d7e1dull},
            {"play.step", 16, 14, 51, 0x23002abe5a7b8fcfull},
            {"play.step", 18, 14, 51, 0x02ee6922a66e6e7bull},
            {"play.step", 24, 14, 51, 0xca89b61c75873b0eull},
            {"play.stop", 14, 24, 102, 0xcaa620c108a9d765ull},
            {"play.stop", 16, 24, 102, 0xf9a38d7e03abf239ull},
            {"play.stop", 18, 24, 102, 0x5ebd9000f029a671ull},
            {"play.stop", 24, 24, 102, 0xf09e70af77beb245ull},
            {"search", 14, 56, 234, 0x732a3482eeff7ce9ull},
            {"search", 16, 56, 234, 0x528213f17af6e4e9ull},
            {"search", 18, 56, 234, 0x3da3828796991cf1ull},
            {"search", 24, 72, 306, 0xecdcb627b62aa60dull},
            {"snap.grid", 14, 32, 72, 0x367686150f841abdull},
            {"snap.grid", 16, 32, 72, 0xd5b66836c3e76b51ull},
            {"snap.grid", 18, 32, 72, 0xd95fa8eb4a918721ull},
            {"snap.grid", 24, 32, 72, 0xfc04732643fa07e1ull},
            {"snap.magnet", 14, 100, 426, 0xc310eb78b3c8a599ull},
            {"snap.magnet", 16, 104, 444, 0x5db186fc9f90ea89ull},
            {"snap.magnet", 18, 104, 444, 0xc5c36b93460a7a35ull},
            {"snap.magnet", 24, 104, 444, 0xf560f610869f210dull},
            {"tab.game", 14, 6, 21, 0x63e264a584db330eull},
            {"tab.game", 16, 6, 21, 0x8168e9823416b1eaull},
            {"tab.game", 18, 6, 21, 0x9b81f9198443ca97ull},
            {"tab.game", 24, 6, 21, 0x613bf13908a11db3ull},
            {"tab.scene", 14, 48, 216, 0x8cca05d3f2774c65ull},
            {"tab.scene", 16, 48, 216, 0x87253880948f87e5ull},
            {"tab.scene", 18, 48, 216, 0x1b1e2cc6ccd4b0c9ull},
            {"tab.scene", 24, 48, 216, 0x125bdf9828e0cbd5ull},
            {"tool.move", 14, 80, 180, 0xd4efe1c474d38af5ull},
            {"tool.move", 16, 80, 180, 0x658bde528cfbb7d5ull},
            {"tool.move", 18, 80, 180, 0x456f3b56cc1b6985ull},
            {"tool.move", 24, 80, 180, 0x5d5b7d501eabfbe9ull},
            {"tool.rect", 14, 100, 234, 0x11aa4637a9a53f2dull},
            {"tool.rect", 16, 100, 234, 0x6d8815d1d6d49335ull},
            {"tool.rect", 18, 100, 234, 0xfb8dbabac4a87291ull},
            {"tool.rect", 24, 100, 234, 0xfcd4b6a9fbb742f1ull},
            {"tool.rotate", 14, 64, 252, 0x6fc4485c8fd0075aull},
            {"tool.rotate", 16, 64, 252, 0x69385b51aaa52332ull},
            {"tool.rotate", 18, 64, 252, 0x21c5f0fddcf2c995ull},
            {"tool.rotate", 24, 64, 252, 0x137988c2225deffbull},
            {"tool.scale", 14, 36, 126, 0xcb96853421c285e3ull},
            {"tool.scale", 16, 36, 126, 0x40b6c07b656f926dull},
            {"tool.scale", 18, 36, 126, 0x0d494934b4fb3daaull},
            {"tool.scale", 24, 36, 126, 0xc3496d1396e8de29ull},
            {"tool.select", 14, 100, 432, 0x259db35c4817de67ull},
            {"tool.select", 16, 100, 432, 0x949fee9b2ee4673eull},
            {"tool.select", 18, 100, 432, 0x1b01fb1e6744d116ull},
            {"tool.select", 24, 100, 432, 0xb27a4d00187c7bd5ull},
            {"view.2d", 14, 120, 468, 0x1eb92de577d62c8eull},
            {"view.2d", 16, 120, 468, 0x95c8d81cf0117640ull},
            {"view.2d", 18, 120, 468, 0xa38d72aca66e0c8full},
            {"view.2d", 24, 120, 468, 0xe482a2118bf9ff53ull},
            {"view.bounds", 14, 160, 624, 0x2dee0ea64eec580dull},
            {"view.bounds", 16, 160, 624, 0x014374f00fc2a665ull},
            {"view.bounds", 18, 160, 624, 0xa59c13729629cf19ull},
            {"view.bounds", 24, 160, 624, 0xb4d106e87a11cf41ull},
            {"view.focus", 14, 96, 354, 0xd1f19cf2f32215c5ull},
            {"view.focus", 16, 96, 354, 0x3c27534b1503ac5dull},
            {"view.focus", 18, 96, 354, 0xfcfa46baeaeda58dull},
            {"view.focus", 24, 112, 426, 0x24020db4325ba4a9ull},
            {"view.gizmos", 14, 144, 522, 0x84d3bf1299ad53f9ull},
            {"view.gizmos", 16, 144, 522, 0x7550a07b070875d5ull},
            {"view.gizmos", 18, 144, 522, 0x8ab20945bbda64e4ull},
            {"view.gizmos", 24, 144, 522, 0x5cd627260428fba9ull},
            {"view.grid", 14, 160, 624, 0x67da09c686b9bd4dull},
            {"view.grid", 16, 160, 624, 0x92b2f5f86b385895ull},
            {"view.grid", 18, 160, 624, 0xa9c4b45bd415cfa5ull},
            {"view.grid", 24, 160, 624, 0x2202983a3a572279ull},
            {"view.info", 14, 72, 300, 0xd86c09cc288807cfull},
            {"view.info", 16, 72, 300, 0x4a0c6bcdeef7a459ull},
            {"view.info", 18, 88, 372, 0x4634d65ac84c123dull},
            {"view.info", 24, 88, 372, 0x735315a385088e5eull},
            {"view.orthographic", 14, 288, 1176, 0x1c300bf0c198ebc1ull},
            {"view.orthographic", 16, 288, 1176, 0x4348a5adc6ccc325ull},
            {"view.orthographic", 18, 288, 1176, 0xee2e3c61cd11bb4dull},
            {"view.orthographic", 24, 288, 1176, 0x3b8c7371563db589ull},
            {"view.physics", 14, 56, 234, 0xd9379e0bb2073f61ull},
            {"view.physics", 16, 56, 234, 0xdb5fa75266b9cd59ull},
            {"view.physics", 18, 56, 234, 0xef2d0437e8719490ull},
            {"view.physics", 24, 56, 234, 0x58c6f63303af0731ull},
            {"view.shading", 14, 78, 345, 0x8a061b4ecfe1c416ull},
            {"view.shading", 16, 78, 345, 0xe0346685cae07f8aull},
            {"view.shading", 18, 94, 417, 0x5f18aeefc64539ceull},
            {"view.shading", 24, 104, 462, 0x648469198ff19f99ull},
            {"window.close", 14, 16, 36, 0x418c29541ebbd459ull},
            {"window.close", 16, 16, 36, 0x99a957b8e1d038e5ull},
            {"window.close", 18, 16, 36, 0xac645ee2dc2f0285ull},
            {"window.close", 24, 16, 36, 0xb7c66a2dd7a75065ull},
            {"window.maximise", 14, 16, 72, 0x56d0abe659b94db1ull},
            {"window.maximise", 16, 16, 72, 0xcc8e41b32c72da69ull},
            {"window.maximise", 18, 16, 72, 0x55d2db08dbf189b9ull},
            {"window.maximise", 24, 16, 72, 0x95d10322125851e1ull},
            {"window.minimise", 14, 8, 18, 0x8b1ca629edd78b35ull},
            {"window.minimise", 16, 8, 18, 0xb26b87763210b71dull},
            {"window.minimise", 18, 8, 18, 0xa0a8421a0b625da5ull},
            {"window.minimise", 24, 8, 18, 0x2cc51d2209ace56dull},
    }};

#if CONJURE_COMPILER_MSVC
    struct mesh_digest {
        std::string_view name = {};
        u32 size = 0;
        u64 digest = 0;
    };

    // An outline's joins go through the processor's quick inverse square root, whose last digits differ between
    // processor makers. MESH_BASELINE was captured on an AMD processor. These rows come out differently on an Intel
    // one (the same sources and compiler, on a GitHub-hosted machine); every other row is the same on both.
    constexpr std::array<mesh_digest, 78> INTEL_MESH_DIGESTS = {{
            {"action.more", 14, 0xb47bbcaaddbb0eb1ull},
            {"action.more", 24, 0x6389eed7cbc22c86ull},
            {"action.remove", 14, 0x6442f00421fb2a27ull},
            {"action.remove", 24, 0xc8afa088743f1101ull},
            {"check.tick", 14, 0x50ae08bb344457f9ull},
            {"check.tick", 16, 0x674a96090cbf08e7ull},
            {"check.tick", 18, 0x9b147db2b4e0ada5ull},
            {"check.tick", 24, 0xbcb7abaaed88ef16ull},
            {"component.script", 16, 0x8f94ce06a9eadc9aull},
            {"component.script", 18, 0x08e859abe832af29ull},
            {"component.sprite", 16, 0x96312a94a676bf5aull},
            {"component.sprite", 18, 0x65e9fb2fd3d5c2d8ull},
            {"component.sprite", 24, 0xe8af95d148d756b6ull},
            {"entity.camera", 16, 0x42c5645c47c02d8bull},
            {"entity.camera", 18, 0xf9518708100bb8ddull},
            {"entity.camera", 24, 0x3a2451e6c537da62ull},
            {"entity.group", 24, 0x3d0e7468dac7526dull},
            {"entity.prefab", 18, 0x87a8f4381606a1a6ull},
            {"entity.scene", 16, 0x60b947ef9f349795ull},
            {"entity.scene", 24, 0x83b103ac68dc5981ull},
            {"entity.script", 16, 0x8f94ce06a9eadc9aull},
            {"entity.script", 18, 0x08e859abe832af29ull},
            {"history.redo", 14, 0x2ddbbfdd79631053ull},
            {"history.redo", 18, 0x3f4f84b627c8f986ull},
            {"history.redo", 24, 0x40e2bcf08d8eeb42ull},
            {"history.undo", 14, 0x94c8fad0efe69b51ull},
            {"history.undo", 18, 0x698f64074f83ec04ull},
            {"history.undo", 24, 0x8588d5a8313e5efdull},
            {"persist.pin.outline", 14, 0x19d5646001ea4c41ull},
            {"persist.pin.outline", 16, 0xdb6fd5d688e4edc0ull},
            {"persist.pin.outline", 18, 0xb069136696c50e60ull},
            {"persist.pin.outline", 24, 0xfeb901c88974e884ull},
            {"persist.pin", 14, 0x2b8a35870ed92940ull},
            {"persist.pin", 16, 0x2e2d1dc3e6d773e5ull},
            {"persist.pin", 18, 0x3ae03bd5ed926e76ull},
            {"persist.pin", 24, 0xdc0579d0c62ab8e1ull},
            {"play.pause", 18, 0x15e4513d774af6fdull},
            {"play.play", 18, 0xfec41dcb59496326ull},
            {"play.step", 18, 0x9b22246c6bdbdbf7ull},
            {"play.stop", 18, 0x95cbdb917b4fbb49ull},
            {"search", 14, 0xe3fefd2bb0611ffdull},
            {"search", 16, 0x944ad96de0452fb1ull},
            {"search", 24, 0x38c1c99346283b99ull},
            {"snap.magnet", 14, 0xe109bf789994ad9dull},
            {"snap.magnet", 16, 0x49efa9272fc5944bull},
            {"snap.magnet", 18, 0xce1c859ebf50aa75ull},
            {"tab.scene", 14, 0xd6ca61f8cf4a20fdull},
            {"tab.scene", 16, 0xd39da2c631d42a45ull},
            {"tab.scene", 18, 0x8dff823e92639859ull},
            {"tool.move", 18, 0x6c4f3cddc4cdfbe5ull},
            {"tool.rotate", 14, 0xc965a092af9baad1ull},
            {"tool.rotate", 18, 0xe0a635a49cc24b3dull},
            {"tool.rotate", 24, 0x9f96831dcd6407fcull},
            {"tool.scale", 18, 0x68adcb6b039c21deull},
            {"tool.select", 16, 0xad52501cb817d900ull},
            {"tool.select", 18, 0xb72142101a41c9cbull},
            {"tool.select", 24, 0xc98e22b47804cf70ull},
            {"view.2d", 14, 0xa0490ea9158ee828ull},
            {"view.2d", 16, 0xc58493bca4abe240ull},
            {"view.2d", 18, 0x225840d72d6b9869ull},
            {"view.bounds", 18, 0xa24642c808a14dadull},
            {"view.focus", 14, 0x208a5a8dff108f05ull},
            {"view.focus", 16, 0x757ccf704910d3fdull},
            {"view.focus", 24, 0x55a3dd89a35ae251ull},
            {"view.gizmos", 14, 0xd2dd605f71e9c856ull},
            {"view.gizmos", 16, 0x117c73ba0c1b7689ull},
            {"view.gizmos", 18, 0x20087dc3f93de6d1ull},
            {"view.grid", 14, 0xd94f9e951477732dull},
            {"view.grid", 18, 0x86afe65d8af76dd9ull},
            {"view.info", 14, 0x2517507dc249e617ull},
            {"view.info", 18, 0xc723bbb2b3319059ull},
            {"view.info", 24, 0xfc2d94181e137ccaull},
            {"view.orthographic", 18, 0x9c1832b848304e5dull},
            {"view.shading", 14, 0xb74420f840f7d7d6ull},
            {"view.shading", 16, 0x93d73d5c2878df82ull},
            {"view.shading", 18, 0xe99cf7e1b9da2cc6ull},
            {"view.shading", 24, 0x725e31861a55e7fdull},
            {"window.close", 14, 0x2eda5070daf355e1ull},
    }};

    // The digest the row's mesh has on an Intel processor.
    [[nodiscard]] u64 intel_digest(const mesh_baseline &row) {
        const auto found = std::ranges::find_if(INTEL_MESH_DIGESTS, [&row](const mesh_digest &other) {
            return other.name == row.name && other.size == row.size;
        });
        return found == INTEL_MESH_DIGESTS.end() ? row.digest : found->digest;
    }
#endif
}

TEST_SUITE("editor/kit/icons") {
    TEST_CASE("builtin_icon_names - the mockup's icons under the names of 3.16.6, and the checkbox's tick") {
        const std::span<const std::string_view> names = builtin_icon_names();
        const std::set<std::string_view> embedded(names.begin(), names.end());
        CHECK(embedded.size() == names.size());
        const std::set<std::string_view> expected(SPEC_NAMES.begin(), SPEC_NAMES.end());
        CHECK(embedded == expected);
    }

    TEST_CASE("icon_registry - every built-in parses and registers") {
        testing::log_capture log;
        icon_registry registry;
        CHECK(registry.register_builtins() == builtin_icon_names().size());
        CHECK(registry.size() == builtin_icon_names().size());
        for (const std::string_view name : builtin_icon_names()) {
            CAPTURE(name);
            const icon_definition *icon = registry.find(name);
            REQUIRE(icon != nullptr);
            CHECK_FALSE(icon->elements.empty());
            CHECK(icon->viewBox.width() > 0.0f);
        }
        // The paints the mockup gives: snap.grid strokes in accent, the script icon in the script role.
        const icon_definition *snap = registry.find("snap.grid");
        REQUIRE(snap != nullptr);
        CHECK(snap->elements.front().stroke == icon_paint{icon_paint_kind::TOKEN, colour_token::ACCENT, {}});
        CHECK(registry.find("entity.script")->elements.front().stroke.token == colour_token::SCRIPT);
        CHECK(registry.find("play.play")->elements.front().fill.kind == icon_paint_kind::CURRENT_COLOUR);
        CHECK(registry.find("tool.rect")->elements.front().dashes == std::vector<f32>{1.2f, 2.4f});
        CHECK(registry.find("tool.select")->elements.front().join == icon_line_join::ROUND);
    }

    TEST_CASE("parse_icon_svg - path commands, relative and absolute, with implicit repetition") {
        const icon_parse_result parsed = parse_body("<path d=\"M1 2h3v4H2V5l1 1 1-1L6 7m1 1l-.5.5-1.5.5zM0 0\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        REQUIRE(parsed.value.elements.size() == 1);
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        std::vector<math::vec2> ends = {};
        for (const icon_command &command : path) {
            if (command.kind != icon_command_kind::CLOSE) {
                ends.push_back(end_of(command));
            }
        }
        const std::vector<math::vec2> expected = {
            math::vec2(1.0f, 2.0f), math::vec2(4.0f, 2.0f), math::vec2(4.0f, 6.0f), math::vec2(2.0f, 6.0f),
            math::vec2(2.0f, 5.0f), math::vec2(3.0f, 6.0f), math::vec2(4.0f, 5.0f), math::vec2(6.0f, 7.0f),
            math::vec2(7.0f, 8.0f), math::vec2(6.5f, 8.5f), math::vec2(5.0f, 9.0f), math::vec2(0.0f, 0.0f),
        };
        REQUIRE(ends.size() == expected.size());
        for (usize index = 0; index < ends.size(); ++index) {
            CAPTURE(index);
            CHECK(near(ends[index], expected[index]));
        }
        CHECK(path[11].kind == icon_command_kind::CLOSE);
    }

    TEST_CASE("parse_icon_svg - numbers as SVG writes them: signs and dots start numbers, exponents count") {
        const icon_parse_result parsed = parse_body("<path d=\"M.5-.5l1.5.5 2e1-1E-1\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        REQUIRE(path.size() == 3);
        CHECK(near(end_of(path[0]), math::vec2(0.5f, -0.5f)));
        CHECK(near(end_of(path[1]), math::vec2(2.0f, 0.0f)));
        CHECK(near(end_of(path[2]), math::vec2(22.0f, -0.1f)));
    }

    TEST_CASE("parse_icon_svg - curves become cubics that end where SVG says") {
        const icon_parse_result parsed = parse_body(
          "<path d=\"M0 0C1 2 3 4 5 6S9 10 11 12Q13 14 15 16T19 20c1 1 2 2 3 3s1 1 2 2q1 1 2 2t2 2\"/>"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        REQUIRE(path.size() == 9);
        for (usize index = 1; index < path.size(); ++index) {
            CHECK(path[index].kind == icon_command_kind::CUBIC);
        }
        CHECK(near(end_of(path[2]), math::vec2(11.0f, 12.0f)));
        // S reflects the previous control point (3, 4) about the current point (5, 6).
        CHECK(near(path[2].points[0], math::vec2(7.0f, 8.0f)));
        // Q's control point (13, 14) from (11, 12): the cubic's first control point lies 2/3 of the way.
        CHECK(near(path[3].points[0], math::vec2(11.0f + 2.0f * 2.0f / 3.0f, 12.0f + 2.0f * 2.0f / 3.0f)));
        CHECK(near(end_of(path[4]), math::vec2(19.0f, 20.0f)));
        CHECK(near(end_of(path[8]), math::vec2(28.0f, 29.0f)));
    }

    TEST_CASE("parse_icon_svg - an arc ends at its end point and bulges the way its flags say") {
        // tool.rotate's arc: three quarters of a circle of radius 5 around (8, 8), counter-clockwise.
        const icon_parse_result parsed = parse_body("<path d=\"M13 8a5 5 0 1 1-1.5-3.6\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        REQUIRE(path.size() >= 3);
        CHECK(near(end_of(path.back()), math::vec2(11.5f, 4.4f), 1.0e-3f));
        for (usize index = 1; index < path.size(); ++index) {
            CHECK(path[index].kind == icon_command_kind::CUBIC);
            // Every piece ends on the circle.
            const math::vec2 end = end_of(path[index]);
            const f32 radius = std::sqrt((end.x - 8.0f) * (end.x - 8.0f) + (end.y - 8.0f) * (end.y - 8.0f));
            CHECK(radius == doctest::Approx(5.0f).epsilon(0.02));
        }
        // A zero radius is a straight line; the same start and end draw nothing.
        const icon_parse_result flat = parse_body("<path d=\"M0 0A0 4 0 0 1 4 4M5 5a3 3 0 0 0 0 0\"/>");
        REQUIRE_MESSAGE(flat.ok(), describe(flat.problems));
        CHECK(flat.value.elements.front().path[1].kind == icon_command_kind::LINE);
        CHECK(flat.value.elements.front().path.size() == 3);
        // Radii too small to reach are scaled up: a half circle from (0, 0) to (10, 0).
        const icon_parse_result small = parse_body("<path d=\"M0 0A1 1 0 0 1 10 0\"/>");
        REQUIRE_MESSAGE(small.ok(), describe(small.problems));
        CHECK(near(end_of(small.value.elements.front().path.back()), math::vec2(10.0f, 0.0f)));
    }

    TEST_CASE("parse_icon_svg - the basic shapes as paths") {
        const icon_parse_result parsed = parse_body(
          "<rect x=\"1\" y=\"2\" width=\"4\" height=\"3\"/>"
          "<rect x=\"0\" y=\"0\" width=\"10\" height=\"10\" rx=\"2\"/>"
          "<circle cx=\"5\" cy=\"5\" r=\"3\"/>"
          "<ellipse cx=\"5\" cy=\"5\" rx=\"3\" ry=\"2\"/>"
          "<line x1=\"0\" y1=\"1\" x2=\"5\" y2=\"6\"/>"
          "<polyline points=\"0,0 1,1 2,0\"/>"
          "<polygon points=\"0 0 4 0 2 3\"/>"
          "<rect width=\"0\" height=\"5\"/>"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        // The empty rect renders nothing, so it adds no element.
        REQUIRE(parsed.value.elements.size() == 7);
        const std::vector<icon_element> &shapes = parsed.value.elements;
        CHECK(shapes[0].path.size() == 5);
        CHECK(shapes[0].path.back().kind == icon_command_kind::CLOSE);
        usize cubics = 0;
        for (const icon_command &command : shapes[1].path) {
            cubics += command.kind == icon_command_kind::CUBIC ? 1 : 0;
        }
        CHECK(cubics == 4);
        CHECK(shapes[2].path.size() == 6);
        CHECK(near(end_of(shapes[2].path[1]), math::vec2(5.0f, 8.0f)));
        CHECK(near(end_of(shapes[3].path[1]), math::vec2(5.0f, 7.0f)));
        CHECK(shapes[4].path.size() == 2);
        CHECK(shapes[5].path.size() == 3);
        CHECK(shapes[5].path.back().kind == icon_command_kind::LINE);
        CHECK(shapes[6].path.back().kind == icon_command_kind::CLOSE);
    }

    TEST_CASE("parse_icon_svg - styles inherit, groups translate and scale") {
        const icon_parse_result parsed = parse_body(
          "<g transform=\"translate(2 3) scale(2)\" stroke=\"var(--accent)\" opacity=\"0.5\">"
          "<path d=\"M1 1L2 2\" stroke-width=\"2\" fill=\"none\"/>"
          "<g stroke-dasharray=\"1\" stroke-linecap=\"round\"><path d=\"M0 0h1\" stroke-opacity=\"0.5\"/></g>"
          "</g>"
          "<path d=\"M0 0h1\" fill=\"#ef5b4f\" fill-opacity=\"0.25\"/>",
          " fill=\"currentColor\" stroke=\"currentColor\" stroke-width=\"1.5\" stroke-linejoin=\"bevel\""
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        REQUIRE(parsed.value.elements.size() == 3);
        const icon_element &first = parsed.value.elements[0];
        CHECK(near(end_of(first.path[0]), math::vec2(4.0f, 5.0f)));
        CHECK(near(end_of(first.path[1]), math::vec2(6.0f, 7.0f)));
        CHECK(first.stroke == icon_paint{icon_paint_kind::TOKEN, colour_token::ACCENT, {}});
        CHECK(first.fill.kind == icon_paint_kind::NONE);
        CHECK(first.strokeWidth == doctest::Approx(4.0f));
        CHECK(first.strokeOpacity == doctest::Approx(0.5f));
        CHECK(first.join == icon_line_join::BEVEL);
        const icon_element &second = parsed.value.elements[1];
        CHECK(second.fill.kind == icon_paint_kind::CURRENT_COLOUR);
        CHECK(second.strokeWidth == doctest::Approx(3.0f));
        CHECK(second.dashes == std::vector<f32>{2.0f, 2.0f});     // an odd list repeats, scaled with the group
        CHECK(second.cap == icon_line_cap::ROUND);
        CHECK(second.strokeOpacity == doctest::Approx(0.25f));
        const icon_element &third = parsed.value.elements[2];
        CHECK(third.fill.kind == icon_paint_kind::LITERAL);
        CHECK(third.fill.literal == theme_colour{0xef, 0x5b, 0x4f, 0xff});
        CHECK(third.fillOpacity == doctest::Approx(0.25f));
        CHECK(third.strokeWidth == doctest::Approx(1.5f));
    }

    TEST_CASE("parse_icon_svg - fill-rule on the root, a group and a path, inherited and overridden, a bad value "
      "refused by its path") {
        SUBCASE("nonzero is SVG's initial value") {
            const icon_parse_result parsed = parse_body("<path d=\"M0 0h4v4z\"/>");
            REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
            REQUIRE(parsed.value.elements.size() == 1);
            CHECK(parsed.value.elements.front().fillRule == icon_fill_rule::NONZERO);
        }
        SUBCASE("the root's rule is inherited, a group overrides it for its descendants, a path for itself") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h4v4z\"/>"
              "<g fill-rule=\"nonzero\"><path d=\"M0 0h4v4z\"/><path d=\"M0 0h4v4z\" fill-rule=\"evenodd\"/>"
              "<g><path d=\"M0 0h4v4z\"/></g></g>"
              "<path d=\"M0 0h4v4z\"/>",
              " fill-rule=\"evenodd\""
            );
            REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
            REQUIRE(parsed.value.elements.size() == 5);
            CHECK(parsed.value.elements[0].fillRule == icon_fill_rule::EVENODD);     // from the root
            CHECK(parsed.value.elements[1].fillRule == icon_fill_rule::NONZERO);     // the group's own rule
            CHECK(parsed.value.elements[2].fillRule == icon_fill_rule::EVENODD);     // the path's own rule
            CHECK(parsed.value.elements[3].fillRule == icon_fill_rule::NONZERO);     // through a nested group
            CHECK(parsed.value.elements[4].fillRule == icon_fill_rule::EVENODD);     // the group's rule ends with it
        }
        SUBCASE("a value other than nonzero or evenodd is refused by its path; clip-rule stays outside the subset") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h4v4z\" fill-rule=\"inherit\"/><g fill-rule=\"EvenOdd\"><path d=\"M0 0h4v4z\"/></g>"
              "<path d=\"M0 0h4v4z\" fill-rule=\"\"/><path d=\"M0 0h4v4z\" clip-rule=\"evenodd\"/>",
              " fill-rule=\"odd\""
            );
            CHECK(has_problem(parsed, "svg.fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.path[0].fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.g[0].fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.path[1].fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.path[2].clip-rule", "unsupported attribute"));
            CHECK(parsed.problems.size() == 5);
            const std::string printed = describe(parsed.problems);
            CHECK(printed.find("svg.path[0].fill-rule: expected nonzero or evenodd\n") != std::string::npos);
        }
    }

    TEST_CASE("parse_icon_svg - the owner's three icons load through the kit's SVG subset") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        (void) use_measured_icons(icons);
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);
        for (const std::string_view name : OWNER_ICONS) {
            CAPTURE(name);
            const icon_definition *icon = icons.find(name);
            REQUIRE(icon != nullptr);
            // One path each, painted in the colour the widget passes (his files filled white through a class).
            REQUIRE(icon->elements.size() == 1);
            const icon_element &element = icon->elements.front();
            CHECK(element.fill.kind == icon_paint_kind::CURRENT_COLOUR);
            CHECK(element.stroke.kind == icon_paint_kind::NONE);
            CHECK(element.fillRule == (name == "space.local" ? icon_fill_rule::EVENODD : icon_fill_rule::NONZERO));
            if (name == "space.global") {
                CHECK(icon->viewBox == rect{math::vec2(0.0f, 0.0f), math::vec2(30.0f, 30.0f)});
                const auto subpaths = std::count_if(
                  element.path.begin(),
                  element.path.end(),
                  [](const icon_command &command) {
                      return command.kind == icon_command_kind::MOVE;
                  }
                );
                CHECK(subpaths == 17);
            } else {
                CHECK(icon->viewBox == rect{math::vec2(0.0f, 0.0f), math::vec2(32.0f, 32.0f)});
            }
            // Drawn through the registry at the toolbar's sizes: a mesh, never the crossed box of a refused icon. The
            // two with holes draw solid until the hole mesher lands, and with their holes after: either way a mesh.
            for (const f32 size : {16.0f, 18.0f, 24.0f}) {
                CAPTURE(size);
                const std::vector<ImDrawVert> vertices = drawn_vertices(frame, name, size);
                CHECK_FALSE(vertices.empty());
                CHECK(count_colour(vertices, error) == 0);
            }
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("parse_icon_svg - SVG's initial values: fill black, no stroke, a comment and a declaration skipped") {
        const icon_parse_result parsed = parse_icon_svg(
          "\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- an icon -->\n<svg viewBox=\"0 0 8 8\" width=\"8\" height=\"8\">"
          "<!-- a shape --><path d=\"M0 0h8v8z\"/>\n</svg>\n<!-- done -->"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        REQUIRE(parsed.value.elements.size() == 1);
        const icon_paint black = {icon_paint_kind::LITERAL, colour_token::CLEAR, theme_colour{0, 0, 0, 255}};
        CHECK(parsed.value.elements.front().fill == black);
        CHECK(parsed.value.elements.front().stroke.kind == icon_paint_kind::NONE);
        CHECK(parsed.value.viewBox == rect{math::vec2(0.0f, 0.0f), math::vec2(8.0f, 8.0f)});
    }

    TEST_CASE("parse_icon_svg - refuses what is outside the subset, by path") {
        SUBCASE("an unknown element, skipped with its content") {
            const icon_parse_result parsed = parse_body("<text x=\"1\">A<tspan>b</tspan></text><path d=\"M0 0h1\"/>");
            CHECK(has_problem(parsed, "svg.text[0]", "unsupported element <text>"));
            CHECK(parsed.value.elements.size() == 1);
        }
        SUBCASE("an unknown attribute") {
            const icon_parse_result parsed = parse_body("<path d=\"M0 0h1\" stroke-miterlimit=\"4\"/>");
            CHECK(has_problem(parsed, "svg.path[0].stroke-miterlimit", "unsupported attribute"));
        }
        SUBCASE("the second path of a group is counted by its tag") {
            const icon_parse_result parsed = parse_body("<g><path d=\"M0 0h1\"/><rect/><path d=\"M0 0x\"/></g>");
            CHECK(has_problem(parsed, "svg.g[0].rect[0]", "width and height"));
            CHECK(has_problem(parsed, "svg.g[0].path[1].d", "offset"));
        }
        SUBCASE("paints that are not in the subset") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h1\" fill=\"red\"/><path d=\"M0 0h1\" stroke=\"var(--nope)\"/>"
              "<path d=\"M0 0h1\" stroke=\"#ff000080\"/><path d=\"M0 0h1\" fill=\"url(#gradient)\"/>"
            );
            CHECK(has_problem(parsed, "svg.path[0].fill", "not a paint"));
            CHECK(has_problem(parsed, "svg.path[1].stroke", "not a paint"));
            CHECK(has_problem(parsed, "svg.path[2].stroke", "not a paint"));
            CHECK(has_problem(parsed, "svg.path[3].fill", "not a paint"));
        }
        SUBCASE("a transform that rotates, and transforms outside groups") {
            const icon_parse_result parsed = parse_body(
              "<g transform=\"rotate(45)\"/><path d=\"M0 0h1\" transform=\"scale(2)\"/><g transform=\"\"/>"
            );
            CHECK(has_problem(parsed, "svg.g[0].transform", "translate"));
            CHECK(has_problem(parsed, "svg.path[0].transform", "unsupported attribute"));
            CHECK(has_problem(parsed, "svg.g[1].transform", "translate"));
        }
        SUBCASE("bad presentation values") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h1\" stroke-width=\"-1\" opacity=\"2\" stroke-linecap=\"pointy\" "
              "stroke-linejoin=\"sharp\" stroke-dasharray=\"0 0\"/>"
            );
            CHECK(has_problem(parsed, "svg.path[0].stroke-width", "non-negative"));
            CHECK(has_problem(parsed, "svg.path[0].opacity", "0 to 1"));
            CHECK(has_problem(parsed, "svg.path[0].stroke-linecap", "butt"));
            CHECK(has_problem(parsed, "svg.path[0].stroke-linejoin", "miter"));
            CHECK(has_problem(parsed, "svg.path[0].stroke-dasharray", "positive sum"));
        }
        SUBCASE("shapes with bad geometry") {
            const icon_parse_result parsed = parse_body(
              "<rect width=\"-1\" height=\"2\"/><circle r=\"-2\"/><polyline points=\"1 2 3\"/><path/>"
              "<line x1=\"a\"/><path d=\"L1 1\"/><path d=\"M0 0A1 1 0 2 1 3 3\"/>"
            );
            CHECK(has_problem(parsed, "svg.rect[0]", "negative"));
            CHECK(has_problem(parsed, "svg.circle[0]", "non-negative radii"));
            CHECK(has_problem(parsed, "svg.polyline[0].points", "two coordinate pairs"));
            CHECK(has_problem(parsed, "svg.path[0].d", "missing"));
            CHECK(has_problem(parsed, "svg.line[0].x1", "not a number"));
            CHECK(has_problem(parsed, "svg.path[1].d", "moveto"));
            CHECK(has_problem(parsed, "svg.path[2].d", "large-arc-flag"));
            CHECK(parsed.value.elements.empty());
        }
        SUBCASE("text content, entities, a twice-given attribute and children of a shape") {
            const icon_parse_result parsed = parse_body(
              "hello<path d=\"M0 0h1\" d=\"M1 1\"/><path fill=\"&amp;\" d=\"M0 0\"/><path d=\"M0 0h1\"><g/></path>"
            );
            CHECK(has_problem(parsed, "svg", "text content"));
            CHECK(has_problem(parsed, "svg.path[0].d", "twice"));
            CHECK(has_problem(parsed, "svg.path[1].fill", "entities"));
            CHECK(has_problem(parsed, "svg.path[2]", "takes no children"));
        }
        SUBCASE("the root") {
            CHECK(has_problem(parse_icon_svg("<g/>"), "", "root element must be <svg>"));
            CHECK(has_problem(parse_icon_svg("<svgx viewBox=\"0 0 1 1\"/>"), "", "root element must be <svg>"));
            CHECK(has_problem(parse_icon_svg("<svg/>"), "svg.viewBox", "missing"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 0 4\"/>"), "svg.viewBox", "positive size"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4\"/>"), "svg.viewBox", "four numbers"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\" id=\"a\"/>"), "svg.id", "unsupported"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"/><g/>"), "", "content after the root"));
            CHECK(has_problem(parse_icon_svg(""), "", "root element must be <svg>"));
        }
        SUBCASE("malformed markup stops the scan") {
            const std::string_view unclosed = "<svg viewBox=\"0 0 4 4\"><path d=\"M0 0h1\"/>";
            CHECK(has_problem(parse_icon_svg(unclosed), "svg", "missing </svg>"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><path d=\"M0"), "svg.path[0].d", "not closed"));
            const std::string_view unquoted = "<svg viewBox=\"0 0 4 4\"><path d=M0/></svg>";
            CHECK(has_problem(parse_icon_svg(unquoted), "svg.path[0].d", "quoted"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><path d/></svg>"), "svg.path[0].d", "'='"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"></g>"), "svg", "expected </svg>"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><!-- open"), "", "comment is not closed"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><!DOCTYPE x></svg>"), "svg", "doctypes"));
            CHECK(has_problem(parse_icon_svg("<?xml version=\"1.0\""), "", "declaration is not closed"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><path @/></svg>"), "svg.path[0]", "unexpected"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><>"), "svg", "element name"));
        }
    }

    TEST_CASE("icon_problem - prints with its path, or alone for the document") {
        CHECK(to_string(icon_problem{"svg.path[0].d", "bad"}) == "svg.path[0].d: bad");
        CHECK(to_string(icon_problem{"", "not an icon"}) == "not an icon");
    }

    TEST_CASE("icon_registry - add, find, remove and the failures of add") {
        icon_registry registry;
        CHECK(registry.size() == 0);
        const std::string_view dot = "<svg viewBox=\"0 0 4 4\"><circle cx=\"2\" cy=\"2\" r=\"2\"/></svg>";
        CONJURE_REQUIRE_OK(registry.add("my.dot", dot));
        CHECK(registry.contains("my.dot"));
        CHECK(registry.find("my.dot")->elements.size() == 1);
        CONJURE_CHECK_ERROR(registry.add("my.dot", "<svg viewBox=\"0 0 4 4\"/>"), core::error_code::ALREADY_EXISTS);
        CONJURE_CHECK_ERROR(registry.add("", "<svg viewBox=\"0 0 4 4\"/>"), core::error_code::INVALID_ARGUMENT);
        const core::result<void> bad = registry.add("my.bad", "<svg viewBox=\"0 0 4 4\"><text/><use/></svg>");
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK(bad.get_error().message().find("svg.text[0]") != std::string::npos);
        CHECK(bad.get_error().message().find("svg.use[0]") != std::string::npos);
        CHECK_FALSE(registry.contains("my.bad"));
        CHECK(registry.remove("my.dot"));
        CHECK_FALSE(registry.remove("my.dot"));
        CHECK(registry.find("my.dot") == nullptr);
    }

    TEST_CASE("icon_registry - draws a mesh in the icon's square, cached per pixel size") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        const theme_colour colour = {200, 100, 50, 255};
        u32 written = 0;
        usize first = 0;
        const ImGuiWindow *window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            first = static_cast<usize>(drawList.VtxBuffer.Size);
            written = icons.draw(drawList, "play.play", math::vec2(40.4f, 30.6f), 14.0f, colour, tokens);
        });
        CHECK(written > 0);
        CHECK(icons.cached_meshes() == 1);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // The fill and its anti-aliasing fringe stay within the square at the rounded position (40, 31), give or take
        // the fringe's half pixel.
        const rect bounds = kit_test::vertex_bounds_from(drawList, first);
        CHECK(bounds.min.x >= 40.0f - 1.0f);
        CHECK(bounds.min.y >= 31.0f - 1.0f);
        CHECK(bounds.max.x <= 54.0f + 1.0f);
        CHECK(bounds.max.y <= 45.0f + 1.0f);
        CHECK(kit_test::count_vertices(drawList, colour) > 0);

        // Again at the same size: the cached mesh. Another size: a second mesh.
        (void) frame.frame([&] {
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.play", math::vec2(0.0f, 0.0f), 14.0f, colour, tokens);
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.play", math::vec2(0.0f, 0.0f), 21.0f, colour, tokens);
        });
        CHECK(icons.cached_meshes() == 2);
        icons.drop_meshes();
        CHECK(icons.cached_meshes() == 0);
        // Removing an icon drops its meshes.
        (void) frame.frame([&] {
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.stop", math::vec2(0.0f, 0.0f), 14.0f, colour, tokens);
        });
        CHECK(icons.cached_meshes() == 1);
        CHECK(icons.remove("play.stop"));
        CHECK(icons.cached_meshes() == 0);
        // Nothing for a size that is not positive.
        (void) frame.frame([&] {
            ImDrawList &liveList = *ImGui::GetWindowDrawList();
            CHECK(icons.draw(liveList, "play.play", math::vec2(0.0f, 0.0f), 0.0f, colour, tokens) == 0);
        });
    }

    TEST_CASE("icon_registry - currentColor takes the caller's colour, var(--token) the theme's") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        const theme_colour requested = {10, 20, 30, 255};
        const ImGuiWindow *window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            (void) icons.draw(drawList, "snap.grid", math::vec2(0.0f, 0.0f), 14.0f, requested, tokens);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, tokens.colour(colour_token::ACCENT)) > 0);
        CHECK(kit_test::count_vertices(drawList, requested) == 0);

        // A translucent caller colour fades the whole icon.
        const theme_colour faded = {10, 20, 30, 128};
        const ImGuiWindow *second = frame.frame([&] {
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.stop", math::vec2(0.0f, 0.0f), 14.0f, faded, tokens);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(second), faded) > 0);
    }

    TEST_CASE("icon_registry - every built-in draws at the sizes the kit uses") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        (void) frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            for (const std::string_view name : builtin_icon_names()) {
                for (const f32 size : {10.0f, 12.0f, 14.0f, 16.0f, 24.0f}) {
                    CAPTURE(name);
                    CAPTURE(size);
                    const u32 written = icons.draw(drawList, name, math::vec2(0.0f, 0.0f), size, WHITE, tokens);
                    CHECK(written > 0);
                }
            }
        });
        CHECK(icons.cached_meshes() == builtin_icon_names().size() * 5);
    }

    TEST_CASE("icon_registry - every built-in of fills alone matches a reference raster at the sizes it is shown at") {
        // The mesher's own baseline keeps the drawings it was measured on (use_measured_icons); these are the ones that
        // ship, a hole filled by mistake or a shape left out among them.
        kit_test::kit_test_frame frame;
        const icon_registry &icons = frame.kit().icons();
        usize compared = 0;
        for (const std::string_view name : builtin_icon_names()) {
            const icon_definition *icon = icons.find(name);
            REQUIRE(icon != nullptr);
            if (!fills_only(*icon)) {
                continue;
            }
            // The wordmark is shown half a thousand pixels wide, where this raster would take minutes:
            // test_wordmark.cpp holds the area of its shapes at those sizes instead.
            if (name == "brand.wordmark" || name == "brand.flame") {
                continue;
            }
            const bool tile = name.starts_with("tile.");
            std::array<f32, 2> sizes = tile ? std::array<f32, 2>{58.0f, 87.0f} : std::array<f32, 2>{16.0f, 24.0f};
            if (name == "brand.mark") {
                sizes = {26.0f, 54.0f};
            }
            for (const f32 size : sizes) {
                CAPTURE(name);
                CAPTURE(size);
                const icon_check check = check_against_reference(frame, name, *icon, size);
                CHECK(check.comparison.meanError <= REFERENCE_MAX_MEAN_ERROR);
                CHECK(check.comparison.worstFarOutside <= REFERENCE_MAX_FAR_OUTSIDE);
            }
            ++compared;
        }
        CHECK(compared >= 15);
    }

    TEST_CASE("icon_registry - a missing icon draws a crossed box in the error colour and warns once") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        const ImGuiWindow *window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            for (u32 repeat = 0; repeat < 3; ++repeat) {
                const u32 written = icons.draw(drawList, "no.such.icon", math::vec2(4.0f, 4.0f), 12.0f, {}, tokens);
                CHECK(written > 0);
            }
            (void) icons.draw(drawList, "another.icon", math::vec2(4.0f, 4.0f), 12.0f, theme_colour{}, tokens);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), tokens.colour(colour_token::ERR)) > 0);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "no.such.icon"));
        CHECK(icons.missing_warnings() == 2);
    }

    TEST_CASE("icon_registry - the mesh cuts dashes, shapes caps, maps opacity to alpha and centres the viewBox") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string_view stroke = "fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\"";
        SUBCASE("dashes are cut where the pattern says, with butt ends") {
            const std::string body = std::format("<path d=\"M0 8H16\" {} stroke-dasharray=\"4 4\"/>", stroke);
            CONJURE_REQUIRE_OK(icons.add("test.dashed", square_icon(body)));
            std::set<i64> ends = {};
            for (const ImDrawVert &vertex : drawn_vertices(frame, "test.dashed", 16.0f)) {
                ends.insert(std::lround(vertex.pos.x * 100.0f));
            }
            CHECK(ends == std::set<i64>{0, 400, 800, 1200});
        }
        SUBCASE("butt caps end at the points, square caps half the width beyond, round caps a disc beyond") {
            for (const std::string_view cap : {"butt", "square", "round"}) {
                const std::string body = std::format("<path d=\"M4 8H12\" {} stroke-linecap=\"{}\"/>", stroke, cap);
                CONJURE_REQUIRE_OK(icons.add(std::format("test.{}", cap), square_icon(body)));
            }
            const rect butt = bounds_of(drawn_vertices(frame, "test.butt", 16.0f));
            CHECK(butt.min.x == doctest::Approx(4.0f));
            CHECK(butt.max.x == doctest::Approx(12.0f));
            const rect square = bounds_of(drawn_vertices(frame, "test.square", 16.0f));
            CHECK(square.min.x == doctest::Approx(3.0f));
            CHECK(square.max.x == doctest::Approx(13.0f));
            // A disc of radius 1 and its fringe, which reaches less than a pixel further.
            const rect round = bounds_of(drawn_vertices(frame, "test.round", 16.0f));
            CHECK(round.min.x <= 3.0f);
            CHECK(round.min.x >= 2.0f);
            CHECK(round.max.x >= 13.0f);
            CHECK(round.max.x <= 14.0f);
        }
        SUBCASE("a zero-length subpath shows only its caps") {
            for (const std::string_view cap : {"butt", "round"}) {
                const std::string body = std::format("<path d=\"M8 8h0\" {} stroke-linecap=\"{}\"/>", stroke, cap);
                CONJURE_REQUIRE_OK(icons.add(std::format("test.dot.{}", cap), square_icon(body)));
            }
            CHECK(drawn_vertices(frame, "test.dot.butt", 16.0f).empty());
            const rect dot = bounds_of(drawn_vertices(frame, "test.dot.round", 16.0f));
            CHECK(dot.min.x >= 8.0f - 2.0f);
            CHECK(dot.max.x <= 8.0f + 2.0f);
            CHECK(dot.width() >= 2.0f);
        }
        SUBCASE("fill and stroke opacity become the vertices' alpha") {
            const std::string_view square = "x=\"2\" y=\"2\" width=\"12\" height=\"12\"";
            const std::string filled = std::format("<rect {} fill=\"currentColor\" fill-opacity=\"0.5\"/>", square);
            const std::string stroked = std::format("<rect {} {} stroke-opacity=\"0.25\"/>", square, stroke);
            CONJURE_REQUIRE_OK(icons.add("test.filled", square_icon(filled)));
            CONJURE_REQUIRE_OK(icons.add("test.stroked", square_icon(stroked)));
            const auto most_alpha = [](const std::vector<ImDrawVert> &vertices) {
                u32 most = 0;
                for (const ImDrawVert &vertex : vertices) {
                    most = std::max(most, (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu);
                }
                return most;
            };
            CHECK(most_alpha(drawn_vertices(frame, "test.filled", 16.0f)) == 128);
            CHECK(most_alpha(drawn_vertices(frame, "test.stroked", 16.0f)) == 64);
        }
        SUBCASE("a fill and a stroke are separate runs, the fill first") {
            const std::string_view body =
              "<rect x=\"2\" y=\"2\" width=\"12\" height=\"12\" fill=\"var(--accent)\" stroke=\"currentColor\"/>";
            CONJURE_REQUIRE_OK(icons.add("test.both", square_icon(body)));
            const theme_colour requested = {10, 20, 30, 255};
            const theme_colour accent = frame.kit().tokens().colour(colour_token::ACCENT);
            const std::vector<ImDrawVert> vertices = drawn_vertices(frame, "test.both", 16.0f, requested);
            const ImU32 accentPacked = IM_COL32(accent.r, accent.g, accent.b, accent.a);
            const ImU32 requestedPacked = IM_COL32(requested.r, requested.g, requested.b, requested.a);
            const auto first_of = [&vertices](ImU32 colour) {
                return std::find_if(vertices.begin(), vertices.end(), [colour](const ImDrawVert &vertex) {
                    return vertex.col == colour;
                });
            };
            REQUIRE(first_of(accentPacked) != vertices.end());
            REQUIRE(first_of(requestedPacked) != vertices.end());
            CHECK(first_of(accentPacked) < first_of(requestedPacked));
        }
        SUBCASE("a viewBox that is not square is centred along its shorter side") {
            const std::string_view svg = "<svg viewBox=\"0 0 20 10\"><rect width=\"20\" height=\"10\"/></svg>";
            CONJURE_REQUIRE_OK(icons.add("test.wide", svg));
            // The opaque edge sits half a pixel inside the filled rectangle, which spans y 5 to 15 of the 20 px square.
            const rect inner = bounds_of(drawn_vertices(frame, "test.wide", 20.0f), 255);
            CHECK(kit_test::near(inner, rect{math::vec2(0.5f, 5.5f), math::vec2(19.5f, 14.5f)}, 0.01f));
        }
    }

    TEST_CASE("regression - icons-4 a counter-clockwise fill gets its fringe outside, as a clockwise one does") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // The same triangle wound both ways: (2, 2), (14, 8), (2, 14) runs clockwise on screen.
        const std::string clockwise = square_icon("<path d=\"M2 2L14 8L2 14z\" fill=\"currentColor\"/>");
        const std::string counter = square_icon("<path d=\"M2 2L2 14L14 8z\" fill=\"currentColor\"/>");
        CONJURE_REQUIRE_OK(icons.add("test.clockwise", clockwise));
        CONJURE_REQUIRE_OK(icons.add("test.counter", counter));
        const std::vector<ImDrawVert> clockwiseMesh = drawn_vertices(frame, "test.clockwise", 16.0f);
        const std::vector<ImDrawVert> counterMesh = drawn_vertices(frame, "test.counter", 16.0f);
        REQUIRE_FALSE(clockwiseMesh.empty());
        CHECK(vertex_keys(counterMesh) == vertex_keys(clockwiseMesh));
        // The opaque edge sits half a pixel inside the left edge (x = 2), the transparent fringe half a pixel outside.
        for (const std::vector<ImDrawVert> *mesh : {&clockwiseMesh, &counterMesh}) {
            CHECK(bounds_of(*mesh, 255).min.x == doctest::Approx(2.5f).epsilon(0.001));
            CHECK(bounds_of(*mesh).min.x == doctest::Approx(1.5f).epsilon(0.001));
        }
        // play.play runs counter-clockwise in its file: its opaque core stays inside the triangle, x 3 to 12.
        const rect play = bounds_of(drawn_vertices(frame, "play.play", 14.0f), 255);
        CHECK(play.min.x >= 3.0f);
        CHECK(play.max.x <= 12.0f);
    }

    TEST_CASE("regression - icons-5 a command after z starts a new subpath at the closed one's start") {
        const icon_parse_result parsed = parse_body("<path d=\"M0 0h4v4zl2 2\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        const std::array<icon_command_kind, 6> kinds = {
            icon_command_kind::MOVE, icon_command_kind::LINE, icon_command_kind::LINE, icon_command_kind::CLOSE,
            icon_command_kind::MOVE, icon_command_kind::LINE,
        };
        REQUIRE(path.size() == kinds.size());
        for (usize index = 0; index < kinds.size(); ++index) {
            CAPTURE(index);
            CHECK(path[index].kind == kinds[index]);
        }
        CHECK(near(end_of(path[4]), math::vec2(0.0f, 0.0f)));
        CHECK(near(end_of(path[5]), math::vec2(2.0f, 2.0f)));

        // Filled, the triangle stays a triangle: the line after it is a subpath of its own, too thin to fill.
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string closedSvg = square_icon("<path d=\"M0 0h8v8z\" fill=\"currentColor\"/>");
        const std::string reopenedSvg = square_icon("<path d=\"M0 0h8v8zl0 8\" fill=\"currentColor\"/>");
        CONJURE_REQUIRE_OK(icons.add("test.closed", closedSvg));
        CONJURE_REQUIRE_OK(icons.add("test.reopened", reopenedSvg));
        const std::vector<ImDrawVert> closed = drawn_vertices(frame, "test.closed", 16.0f);
        CHECK(vertex_keys(drawn_vertices(frame, "test.reopened", 16.0f)) == vertex_keys(closed));
    }

    TEST_CASE("regression - icons-7 an icon in a disabled scope takes the caller's colour for every paint") {
        kit_test::kit_test_frame frame;
        const token_set &tokens = frame.kit().tokens();
        const theme_colour accent = tokens.colour(colour_token::ACCENT);
        const theme_colour faint = tokens.colour(colour_token::FAINT);
        // snap.grid strokes in var(--accent): live, the painter keeps the token; disabled, it is faint like the label.
        const ImGuiWindow *live = frame.frame([&] {
            painter::window().icon("snap.grid", math::vec2(0.0f, 0.0f), 14.0f, colour_token::FAINT);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(live), accent) > 0);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(live), faint) == 0);
        const ImGuiWindow *disabled = frame.frame([&] {
            const disabled_scope scope(true);
            painter::window().icon("snap.grid", math::vec2(0.0f, 0.0f), 14.0f, colour_token::FAINT);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(disabled), accent) == 0);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(disabled), faint) > 0);

        // The registry's switch overrides a literal paint as well.
        const std::string literal = square_icon("<rect width=\"8\" height=\"8\" fill=\"#ef5b4f\"/>");
        CONJURE_REQUIRE_OK(frame.kit().icons().add("test.literal", literal));
        const theme_colour red = {0xef, 0x5b, 0x4f, 0xff};
        const theme_colour requested = {10, 20, 30, 255};
        const std::vector<ImDrawVert> own = drawn_vertices(frame, "test.literal", 16.0f, requested);
        const icon_tint everything = icon_tint::CALLER;
        const std::vector<ImDrawVert> caller = drawn_vertices(frame, "test.literal", 16.0f, requested, everything);
        CHECK(count_colour(own, red) > 0);
        CHECK(count_colour(own, requested) == 0);
        CHECK(count_colour(caller, red) == 0);
        CHECK(count_colour(caller, requested) > 0);
    }

    TEST_CASE("regression - icons-1 groups nested deeper than the limit are refused without recursing into them") {
        const std::string_view shape = "<path d=\"M0 0h1\"/>";
        const std::string message = std::format("nested deeper than {}", ICON_MAX_GROUP_DEPTH);
        const icon_parse_result deepest = parse_body(nested_groups(ICON_MAX_GROUP_DEPTH, shape));
        REQUIRE_MESSAGE(deepest.ok(), describe(deepest.problems));
        CHECK(deepest.value.elements.size() == 1);

        std::string tooDeepPath = "svg";
        for (usize index = 0; index <= ICON_MAX_GROUP_DEPTH; ++index) {
            tooDeepPath += ".g[0]";
        }
        const icon_parse_result tooDeep = parse_body(nested_groups(ICON_MAX_GROUP_DEPTH + 1, shape));
        CHECK(has_problem(tooDeep, tooDeepPath, message));
        CHECK(tooDeep.value.elements.empty());

        // Far deeper than a stack could recurse: one problem, the nesting skipped, and the sibling after it still read.
        const icon_parse_result hostile = parse_body(nested_groups(20000, shape) + std::string(shape));
        CHECK(hostile.problems.size() == 1);
        CHECK(has_problem(hostile, tooDeepPath, message));
        CHECK(hostile.value.elements.size() == 1);
    }

    TEST_CASE("regression - icons-14 a file with more elements or attributes than the limits is refused") {
        std::string atLimit = {};
        for (usize index = 0; index < ICON_MAX_ELEMENTS; ++index) {
            atLimit += "<path d=\"M0 0h1\"/>";
        }
        const icon_parse_result full = parse_body(atLimit);
        CHECK(full.ok());
        CHECK(full.value.elements.size() == ICON_MAX_ELEMENTS);

        // Distinct names, each scanned against the ones before: the scan stops at the first element over the limit.
        std::string distinct = {};
        for (usize index = 0; index <= ICON_MAX_ELEMENTS; ++index) {
            distinct += std::format("<x{}/>", index);
        }
        const icon_parse_result tooMany = parse_body(distinct);
        CHECK(has_problem(tooMany, "svg", std::format("more than {} elements", ICON_MAX_ELEMENTS)));
        CHECK(tooMany.problems.size() == ICON_MAX_ELEMENTS + 1);

        // d and then unknown attributes, each reported until the tag holds more than the limit.
        std::string attributes = {};
        for (usize index = 1; index < ICON_MAX_ATTRIBUTES; ++index) {
            attributes += std::format(" a{}=\"\"", index);
        }
        const std::string limitMessage = std::format("more than {} attributes", ICON_MAX_ATTRIBUTES);
        const icon_parse_result most = parse_body("<path d=\"M0 0h1\"" + attributes + "/>");
        CHECK(most.problems.size() == ICON_MAX_ATTRIBUTES - 1);
        CHECK_FALSE(has_message(most, limitMessage));
        const icon_parse_result over = parse_body("<path d=\"M0 0h1\"" + attributes + " extra=\"\"/>");
        CHECK(has_problem(over, "svg.path[0]", limitMessage));
    }

    TEST_CASE("regression - icons-6 an icon with more path commands than the limit is refused") {
        // A moveto, then lines back and forth: 'commands' commands in all.
        const auto back_and_forth = [](usize commands) {
            std::string data = "M0 0";
            for (usize index = 1; index < commands; ++index) {
                data += index % 2 == 1 ? "h1" : "h-1";
            }
            return data;
        };
        const std::string full = std::format("<path d=\"{}\"/>", back_and_forth(ICON_MAX_COMMANDS));
        const icon_parse_result atLimit = parse_body(full);
        REQUIRE_MESSAGE(atLimit.ok(), describe(atLimit.problems));
        CHECK(atLimit.value.elements.front().path.size() == ICON_MAX_COMMANDS);

        // Counted over the whole icon: the second path has the last command and one more, and the scan stops there.
        const std::string body = std::format(
          "<path d=\"{}\"/><path d=\"{}\"/><text/>",
          back_and_forth(ICON_MAX_COMMANDS - 1),
          back_and_forth(2)
        );
        const icon_parse_result over = parse_body(body);
        const std::string limitMessage = std::format("more than {} path commands", ICON_MAX_COMMANDS);
        CHECK(has_problem(over, "svg.path[1].d", limitMessage));
        CHECK_FALSE(has_problem(over, "svg.text[0]", "unsupported"));
        CHECK(over.value.elements.size() == 1);
        // A closepath is a command too, also as the last one.
        const std::string closed = std::format("<path d=\"{}z\"/>", back_and_forth(ICON_MAX_COMMANDS));
        CHECK(has_problem(parse_body(closed), "svg.path[0].d", limitMessage));
    }

    TEST_CASE("regression - icons-6 an icon beyond the mesh limits at a size draws a crossed box and warns once") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);

        // Points: 70 cubics looping over the box, 9 chords each at 16 px and the full 64 at the largest size.
        std::string loops = "M8 0";
        for (usize index = 0; index < 35; ++index) {
            loops += "c16 0 16 16 0 16c-16 0-16-16 0-16";
        }
        const std::string points = std::format("<path d=\"{}\" fill=\"none\" stroke=\"currentColor\"/>", loops);
        CONJURE_REQUIRE_OK(icons.add("test.points", square_icon(points)));
        const std::vector<ImDrawVert> small = drawn_vertices(frame, "test.points", 16.0f);
        CHECK_FALSE(small.empty());
        CHECK(count_colour(small, error) == 0);
        const std::vector<ImDrawVert> refusedPoints = drawn_vertices(frame, "test.points", ICON_MAX_PIXEL_SIZE);
        CHECK(count_colour(refusedPoints, error) > 0);
        CHECK(refusedPoints.size() < 64);
        CHECK(log.contains(core::log_level::WARN, "test.points"));

        // Vertices: 700 sharp round joins of a stroke as wide as the box, each a disc of about two hundred vertices at
        // the largest size, more than 16-bit indices reach.
        std::string zigzag = "M0 0";
        for (usize index = 1; index <= 700; ++index) {
            const f32 x = index % 2 == 1 ? 16.0f : 0.0f;
            zigzag += std::format("L{} {}", x, 16.0f * static_cast<f32>(index) / 700.0f);
        }
        const std::string wide = std::format(
          "<path d=\"{}\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"16\" stroke-linejoin=\"round\"/>",
          zigzag
        );
        CONJURE_REQUIRE_OK(icons.add("test.vertices", square_icon(wide)));
        const std::vector<ImDrawVert> refusedVertices = drawn_vertices(frame, "test.vertices", ICON_MAX_PIXEL_SIZE);
        CHECK(count_colour(refusedVertices, error) > 0);
        CHECK(refusedVertices.size() < 64);
        // The refusal is cached with the mesh: drawn again, it warns no more.
        (void) drawn_vertices(frame, "test.vertices", ICON_MAX_PIXEL_SIZE);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(icons.cached_meshes() == 3);

        // A size above the largest, or not a number, draws nothing.
        CHECK(drawn_vertices(frame, "play.play", ICON_MAX_PIXEL_SIZE * 2.0f).empty());
        CHECK(drawn_vertices(frame, "play.play", std::numeric_limits<f32>::quiet_NaN()).empty());
        CHECK(icons.cached_meshes() == 3);
    }

    TEST_CASE("regression - icons-3 numbers that would overflow the mesh are refused when the icon is parsed") {
        SUBCASE("points far outside the viewBox") {
            const icon_parse_result huge = parse_body("<path d=\"M0 0C1e20 0 -1e20 0 1 1\"/>");
            CHECK(has_problem(huge, "svg.path[0].d", "outside the viewBox"));
            CHECK(huge.value.elements.empty());
            const std::string_view enlarged = "<g transform=\"scale(1e30)\"><rect width=\"1\" height=\"1\"/></g>";
            const icon_parse_result scaled = parse_body(enlarged);
            CHECK(has_problem(scaled, "svg.g[0].rect[0]", "outside the viewBox"));
            // The margin is the viewBox's longer side on every side: (-16, -16) to (32, 32) here.
            CHECK(parse_body("<path d=\"M-16-16L32 32\"/>").ok());
            CHECK(has_problem(parse_body("<path d=\"M-16.5 0\"/>"), "svg.path[0].d", "outside the viewBox"));
        }
        SUBCASE("arcs whose radii overflow or underflow when squared") {
            const icon_parse_result tiny = parse_body("<path d=\"M0 0A1e-30 1e-30 0 0 1 4 4\"/>");
            CHECK(has_problem(tiny, "svg.path[0].d", "radii are out of range"));
            CHECK_FALSE(parse_body("<path d=\"M0 0A1e30 1e30 0 0 1 4 4\"/>").ok());
            CHECK_FALSE(parse_body("<path d=\"M0 0A1 1 0 0 1 3e38 3e38\"/>").ok());
        }
        SUBCASE("a viewBox too small, too large, too far away or lost to rounding") {
            const std::string_view message = "positive size";
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 1e-38 1e-38\"/>"), "svg.viewBox", message));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 2e6 16\"/>"), "svg.viewBox", message));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"2e6 0 16 16\"/>"), "svg.viewBox", message));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"1e6 0 0.001 16\"/>"), "svg.viewBox", message));
            CHECK(parse_icon_svg("<svg viewBox=\"-1e6 -1e6 1e6 1e6\"/>").ok());
            CHECK(parse_icon_svg("<svg viewBox=\"0 0 0.001 0.001\"/>").ok());
        }
        SUBCASE("a stroke wider than the viewBox, or with a dash that overflows") {
            const std::string_view widest = "<path d=\"M0 0h1\" stroke=\"currentColor\" stroke-width=\"1e38\"/>";
            CHECK(has_problem(parse_body(widest), "svg.path[0]", "wider than"));
            const std::string_view doubled =
              "<g transform=\"scale(2)\" stroke=\"currentColor\"><path d=\"M0 0h1\" stroke-width=\"9\"/></g>";
            const icon_parse_result scaled = parse_body(doubled);
            CHECK(has_problem(scaled, "svg.g[0].path[0]", "wider than"));
            CHECK(parse_body("<path d=\"M0 0h1\" stroke=\"currentColor\" stroke-width=\"16\"/>").ok());
            // A dash of 1e38 is a float, twenty times it is not.
            const std::string_view overflowing =
              "<g transform=\"scale(20)\"><path d=\"M0 0h.5\" stroke=\"currentColor\" stroke-width=\".1\" "
              "stroke-dasharray=\"1e38\"/></g>";
            CHECK(has_problem(parse_body(overflowing), "svg.g[0].path[0]", "dash length is out of range"));
        }
        SUBCASE("the wildest curve allowed still draws at the largest size") {
            kit_test::kit_test_frame frame;
            const std::string_view wild =
              "<path d=\"M-16-16C32-16-16 32 32 32\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"16\"/>";
            CONJURE_REQUIRE_OK(frame.kit().icons().add("test.wild", square_icon(wild)));
            CHECK_FALSE(drawn_vertices(frame, "test.wild", ICON_MAX_PIXEL_SIZE).empty());
        }
    }

    TEST_CASE("regression - icons-2 a dash pattern too fine to see is stroked solid, and a huge length is refused") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string line = "<path d=\"M2 8H14\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\"";
        CONJURE_REQUIRE_OK(icons.add("test.solid", square_icon(line + "/>")));
        CONJURE_REQUIRE_OK(icons.add("test.fine", square_icon(line + " stroke-dasharray=\"0.0001\"/>")));
        const std::vector<ImDrawVert> solid = drawn_vertices(frame, "test.solid", 16.0f);
        CHECK(vertex_keys(drawn_vertices(frame, "test.fine", 16.0f)) == vertex_keys(solid));

        // Half the limit is still cut: 512 dashes along 12 px.
        const f32 dash = 12.0f / static_cast<f32>(ICON_MAX_DASHES);
        CONJURE_REQUIRE_OK(icons.add("test.cut", square_icon(line + std::format(" stroke-dasharray=\"{}\"/>", dash))));
        CHECK(drawn_vertices(frame, "test.cut", 16.0f).size() > solid.size() * 256);

        // A segment too long for float steps never reaches the dash walk: the parser refuses it.
        const std::string_view endless = "<path d=\"M0 0H1e20\" stroke=\"currentColor\" stroke-dasharray=\"1\"/>";
        CHECK(has_problem(parse_body(endless), "svg.path[0].d", "outside the viewBox"));
    }

    TEST_CASE("regression - icons-8 a repeated point does not widen the stroke") {
        // A pill's radii take its whole width: no zero-length straight edge is left between its arcs.
        const icon_parse_result pill = parse_body("<rect x=\"5\" y=\"2\" width=\"4\" height=\"12\" rx=\"2\"/>");
        REQUIRE_MESSAGE(pill.ok(), describe(pill.problems));
        const std::vector<icon_command> &path = pill.value.elements.front().path;
        for (usize index = 1; index < path.size(); ++index) {
            CAPTURE(index);
            if (path[index].kind == icon_command_kind::LINE) {
                CHECK_FALSE(near(end_of(path[index]), end_of(path[index - 1])));
            }
        }

        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string_view style = "fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.5\"";
        CONJURE_REQUIRE_OK(icons.add("test.once", square_icon(std::format("<path d=\"M2 8H8H14\" {}/>", style))));
        CONJURE_REQUIRE_OK(icons.add("test.twice", square_icon(std::format("<path d=\"M2 8H8H8H14\" {}/>", style))));
        const std::vector<ImDrawVert> once = drawn_vertices(frame, "test.once", 16.0f);
        CHECK(vertex_keys(drawn_vertices(frame, "test.twice", 16.0f)) == vertex_keys(once));

        // Stroked, the pill reaches half the width and the fringe beyond its ends, 1.75 px, and no further.
        const std::string stroked = std::format("<rect x=\"5\" y=\"2\" width=\"4\" height=\"12\" rx=\"2\" {}/>", style);
        CONJURE_REQUIRE_OK(icons.add("test.pill", square_icon(stroked)));
        const rect bounds = bounds_of(drawn_vertices(frame, "test.pill", 16.0f));
        CHECK(bounds.min.y >= 2.0f - 1.75f - 0.01f);
        CHECK(bounds.max.y <= 14.0f + 1.75f + 0.01f);
    }

    TEST_CASE("regression - icons-9 bevel and round joins cut the corner, and miters stop at SVG's limit") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // A 1.5 px stroke over a peak at (8, 2): its outline reaches no more than half the width and a pixel of fringe
        // above the peak, unless a miter juts out.
        const auto top_of = [&](std::string_view name, std::string_view data, std::string_view join) {
            const std::string body = std::format(
              "<path d=\"{}\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.5\" stroke-linejoin=\"{}\"/>",
              data,
              join
            );
            CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
            return bounds_of(drawn_vertices(frame, name, 16.0f)).min.y;
        };
        const f32 reach = 2.0f - 0.75f - 1.0f;
        const f32 bevel = top_of("test.bevel", "M2 14L8 2L14 14", "bevel");
        // The bevel's edge lies half the width x cos(half the turn) above the peak (cos = sqrt(0.2) here), its fringe
        // half a pixel beyond.
        CHECK(bevel == doctest::Approx(2.0f - 0.75f * std::sqrt(0.2f) - 0.5f).epsilon(0.01));
        CHECK(top_of("test.round", "M2 14L8 2L14 14", "round") >= reach);
        // A miter within the limit (2.24 widths here) is kept; a sharper one (6.7 widths) becomes a bevel.
        CHECK(top_of("test.miter", "M2 14L8 2L14 14", "miter") < reach);
        CHECK(top_of("test.sharp", "M2 14L8 2L6 14", "miter") >= reach);
    }

    TEST_CASE("regression - icons-11 a rebuilt font atlas rebuilds the cached meshes in place") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        // A one-pixel line: ImGui draws it with the baked line texture.
        const std::string_view hairline = "<path d=\"M2 8H14\" fill=\"none\" stroke=\"currentColor\"/>";
        CONJURE_REQUIRE_OK(icons.add("test.hairline", square_icon(hairline)));

        struct atlas_draw {
            std::vector<ImDrawVert> fill = {};
            std::vector<ImDrawVert> line = {};
            ImVec2 whitePixel = ImVec2(0.0f, 0.0f);
            ImVec4 lines = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        };
        const auto draw = [&]() {
            atlas_draw result = {};
            (void) frame.frame([&] {
                ImDrawList &drawList = *ImGui::GetWindowDrawList();
                result.whitePixel = drawList._Data->TexUvWhitePixel;
                result.lines = drawList._Data->TexUvLines[1];
                int first = drawList.VtxBuffer.Size;
                (void) icons.draw(drawList, "play.play", math::vec2(0.0f, 0.0f), 14.0f, WHITE, tokens);
                result.fill.assign(drawList.VtxBuffer.Data + first, drawList.VtxBuffer.Data + drawList.VtxBuffer.Size);
                first = drawList.VtxBuffer.Size;
                (void) icons.draw(drawList, "test.hairline", math::vec2(0.0f, 0.0f), 16.0f, WHITE, tokens);
                result.line.assign(drawList.VtxBuffer.Data + first, drawList.VtxBuffer.Data + drawList.VtxBuffer.Size);
            });
            return result;
        };
        const auto uses_white = [](const atlas_draw &drawn) {
            const auto white = [&drawn](const ImDrawVert &vertex) {
                return vertex.uv.x == drawn.whitePixel.x && vertex.uv.y == drawn.whitePixel.y;
            };
            return !drawn.fill.empty() && std::all_of(drawn.fill.begin(), drawn.fill.end(), white);
        };
        const auto uses_lines = [](const atlas_draw &drawn) {
            const auto line = [&drawn](const ImDrawVert &vertex) {
                const bool start = vertex.uv.x == drawn.lines.x && vertex.uv.y == drawn.lines.y;
                const bool end = vertex.uv.x == drawn.lines.z && vertex.uv.y == drawn.lines.w;
                return start || end;
            };
            return !drawn.line.empty() && std::all_of(drawn.line.begin(), drawn.line.end(), line);
        };

        const atlas_draw before = draw();
        CHECK(uses_white(before));
        CHECK(uses_lines(before));
        CHECK(icons.cached_meshes() == 2);

        // A wider texture moves every custom rectangle of the atlas, the white pixel and the lines included.
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        atlas.TexDesiredWidth = atlas.TexWidth * 2;
        REQUIRE(atlas.Build());
        const atlas_draw rebuilt = draw();
        REQUIRE((rebuilt.whitePixel.x != before.whitePixel.x || rebuilt.whitePixel.y != before.whitePixel.y));
        CHECK(uses_white(rebuilt));
        CHECK(uses_lines(rebuilt));
        CHECK(icons.cached_meshes() == 2);

        // Only the lines moved, the white pixel did not: the meshes are rebuilt all the same.
        const f32 texel = 1.0f / static_cast<f32>(atlas.TexWidth);
        atlas.TexUvLines[1] = ImVec4(
          rebuilt.lines.x + texel,
          rebuilt.lines.y,
          rebuilt.lines.z + texel,
          rebuilt.lines.w
        );
        const atlas_draw shifted = draw();
        REQUIRE(shifted.whitePixel.x == rebuilt.whitePixel.x);
        REQUIRE(shifted.lines.x != rebuilt.lines.x);
        CHECK(uses_lines(shifted));
        CHECK(icons.cached_meshes() == 2);
    }

    TEST_CASE("regression - verifyC-1 a shape with no stroke is not bounded by an inherited stroke width or dash") {
        // SVG's initial stroke width of 1 is wider than this viewBox, but the square has no stroke.
        const std::string_view small = "<svg viewBox=\"0 0 .5 .5\"><rect width=\".5\" height=\".5\"/></svg>";
        const icon_parse_result smallParsed = parse_icon_svg(small);
        REQUIRE_MESSAGE(smallParsed.ok(), describe(smallParsed.problems));
        // An enlarging group scales the width the square inherits to 20 and its dash past the largest float.
        const std::string_view enlarged =
          "<g transform=\"scale(20)\" stroke-dasharray=\"1e38\"><rect width=\".5\" height=\".5\"/></g>";
        const icon_parse_result enlargedParsed = parse_body(enlarged);
        REQUIRE_MESSAGE(enlargedParsed.ok(), describe(enlargedParsed.problems));

        // Both draw their fill, its opaque edge half a pixel inside the square: the whole icon, or 10 px of it.
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        CONJURE_REQUIRE_OK(icons.add("test.small", small));
        CONJURE_REQUIRE_OK(icons.add("test.enlarged", square_icon(enlarged)));
        const rect smallCore = bounds_of(drawn_vertices(frame, "test.small", 16.0f), 255);
        CHECK(kit_test::near(smallCore, rect{math::vec2(0.5f, 0.5f), math::vec2(15.5f, 15.5f)}, 0.01f));
        const rect enlargedCore = bounds_of(drawn_vertices(frame, "test.enlarged", 16.0f), 255);
        CHECK(kit_test::near(enlargedCore, rect{math::vec2(0.5f, 0.5f), math::vec2(9.5f, 9.5f)}, 0.01f));

        // Stroked, the same shapes are refused as before.
        const std::string_view smallStroked =
          "<svg viewBox=\"0 0 .5 .5\" stroke=\"currentColor\"><rect width=\".5\" height=\".5\"/></svg>";
        CHECK(has_problem(parse_icon_svg(smallStroked), "svg.rect[0]", "wider than"));
        const std::string_view enlargedStroked =
          "<g transform=\"scale(20)\" stroke-dasharray=\"1e38\" stroke=\"currentColor\" stroke-width=\".1\">"
          "<rect width=\".5\" height=\".5\"/></g>";
        CHECK(has_problem(parse_body(enlargedStroked), "svg.g[0].rect[0]", "dash length is out of range"));
    }

    TEST_CASE("regression - verifyC-2 a lone moveto draws nothing, a zero-length subpath draws its caps") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // Registers a stroke two units wide along the path data, with more attributes, and returns what it draws.
        const auto draw_path = [&](const std::string &name, std::string_view data, std::string_view more) {
            const std::string body = std::format(
              "<path d=\"{}\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" {}/>",
              data,
              more
            );
            CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
            return drawn_vertices(frame, name, 16.0f);
        };

        SUBCASE("a moveto with nothing drawn after it adds nothing, before a subpath, after one or alone") {
            for (const std::string_view cap : {"round", "square"}) {
                CAPTURE(cap);
                const std::string style = std::format("stroke-linecap=\"{}\"", cap);
                const std::vector<ImDrawVert> line = draw_path(std::format("test.line.{}", cap), "M5 5L9 9", style);
                REQUIRE_FALSE(line.empty());
                const std::string leading = std::format("test.leading.{}", cap);
                CHECK(vertex_keys(draw_path(leading, "M0 0M5 5L9 9", style)) == vertex_keys(line));
                const std::string trailing = std::format("test.trailing.{}", cap);
                CHECK(vertex_keys(draw_path(trailing, "M5 5L9 9M14 14", style)) == vertex_keys(line));
                CHECK(draw_path(std::format("test.lone.{}", cap), "M8 8", style).empty());
            }
        }
        SUBCASE("a moveto followed by a closepath or by segments that go nowhere shows its caps, dashed or not") {
            const std::array<std::string_view, 4> zeroLength = {"M8 8z", "M8 8L8 8", "M8 8h0z", "M8 8c0 0 0 0 0 0"};
            for (const std::string_view cap : {"butt", "round", "square"}) {
                CAPTURE(cap);
                const std::string style = std::format("stroke-linecap=\"{}\"", cap);
                const std::string dashed = style + " stroke-dasharray=\"2 2\"";
                const std::vector<ImDrawVert> dot = draw_path(std::format("test.dot.{}", cap), "M8 8h0", style);
                for (usize index = 0; index < zeroLength.size(); ++index) {
                    CAPTURE(zeroLength[index]);
                    const std::string name = std::format("test.zero.{}.{}", cap, index);
                    CHECK(vertex_keys(draw_path(name, zeroLength[index], style)) == vertex_keys(dot));
                    CHECK(vertex_keys(draw_path(name + ".dashed", zeroLength[index], dashed)) == vertex_keys(dot));
                }
            }
            // The caps: none for butt, a disc around the point for round, a square as wide as the stroke for square.
            CHECK(drawn_vertices(frame, "test.dot.butt", 16.0f).empty());
            const rect disc = bounds_of(drawn_vertices(frame, "test.dot.round", 16.0f));
            CHECK(near(math::vec2((disc.min.x + disc.max.x) * 0.5f, (disc.min.y + disc.max.y) * 0.5f), {8.0f, 8.0f}));
            CHECK(disc.width() >= 2.0f);
            const rect square = bounds_of(drawn_vertices(frame, "test.dot.square", 16.0f));
            CHECK(kit_test::near(square, rect{math::vec2(7.0f, 7.0f), math::vec2(9.0f, 9.0f)}, 0.001f));
        }
    }

    TEST_CASE("regression - icons-open-1 a disc is round at every size, and one under half a pixel still draws") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // A round dot as wide as the stroke at the middle of a 16-unit box, alone in its mesh: ImGui's anti-aliased
        // fill of a polygon, whose transparent fringe vertices sit half a pixel outside each corner along its normal.
        const auto dot_of = [&](f32 width, f32 pixelSize) {
            const std::string name = std::format("test.dot.{}.{}", width, pixelSize);
            if (!icons.contains(name)) {
                const std::string body = std::format(
                  "<path d=\"M8 8h0\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"{}\" "
                  "stroke-linecap=\"round\"/>",
                  width
                );
                CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
            }
            return drawn_vertices(frame, name, pixelSize);
        };

        // From a radius of half a pixel to the widest stroke at the largest size.
        struct dot_case {
            f32 width = 0.0f;               // in viewBox units
            f32 pixelSize = 0.0f;
        };
        const std::array<dot_case, 8> cases = {{
            {1.0f, 16.0f}, {1.5f, 16.0f}, {2.0f, 16.0f}, {4.0f, 16.0f}, {8.0f, 16.0f}, {16.0f, 16.0f}, {16.0f, 64.0f},
            {16.0f, ICON_MAX_PIXEL_SIZE},
        }};
        usize previousSides = 0;
        for (const dot_case &dot : cases) {
            CAPTURE(dot.width);
            CAPTURE(dot.pixelSize);
            const f32 unit = dot.pixelSize / 16.0f;
            const f32 radius = dot.width * unit * 0.5f;
            const math::vec2 centre(8.0f * unit, 8.0f * unit);
            const std::vector<ImDrawVert> vertices = dot_of(dot.width, dot.pixelSize);
            std::vector<f32> fringe = {};
            for (const ImDrawVert &vertex : vertices) {
                if (((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) == 0) {
                    fringe.push_back(std::hypot(vertex.pos.x - centre.x, vertex.pos.y - centre.y));
                }
            }
            REQUIRE(fringe.size() >= 3);
            // One fringe vertex per side, all as far from the dot: a regular polygon around it.
            const f32 nearest = *std::min_element(fringe.begin(), fringe.end());
            const f32 furthest = *std::max_element(fringe.begin(), fringe.end());
            CHECK(furthest - nearest <= 2.0e-3f);
            // At least 12 sides however small it is (no corner turns by more than 30 degrees), more as it grows.
            const usize sides = fringe.size();
            CHECK(sides >= 12);
            CHECK(sides >= previousSides);
            previousSides = sides;
            // Its outline is the circle of the stroke's half width, no side further from it than a flattened curve.
            const f32 halfTurn = std::numbers::pi_v<f32> / static_cast<f32>(sides);
            const f32 outline = furthest - 0.5f / std::cos(halfTurn);
            CHECK(std::abs(outline - radius) <= 2.0e-3f);
            CHECK(outline * (1.0f - std::cos(halfTurn)) <= ICON_FLATTEN_TOLERANCE);
            // A corner lies on the axis, so the cap at the end of a level stroke reaches exactly as far as it should.
            const bool onAxis = std::any_of(vertices.begin(), vertices.end(), [&](const ImDrawVert &vertex) {
                return std::abs(vertex.pos.y - centre.y) <= 2.0e-3f &&
                  std::abs(vertex.pos.x - centre.x - furthest) <= 2.0e-3f;
            });
            CHECK(onAxis);
        }
        CHECK(previousSides > 12);

        // ImGui strokes a line thinner than a pixel one pixel wide, and drops a circle under half a pixel's radius:
        // the dot of a half-unit stroke is the dot of a one-unit stroke, not nothing.
        const std::vector<ImDrawVert> thin = dot_of(0.5f, 16.0f);
        CHECK_FALSE(thin.empty());
        CHECK(vertex_keys(thin) == vertex_keys(dot_of(1.0f, 16.0f)));
    }

    TEST_CASE("regression - phase3b v8 entity.group reads as four outlined squares at 12, 14 and 16 px") {
        // Drawn white on the test window and rasterised: each square's middle and the gaps between the squares stay
        // dark, each square's sides light. The first drawing's squares lay 0.8 units apart with their strokes centred
        // on whole units, so at 14 px the gaps filled in grey and the four read as one block with dark dots.
        kit_test::kit_test_frame frame(math::vec2(64.0f, 64.0f));
        const math::vec2 corner(16.0f, 16.0f);
        for (const f32 size : {12.0f, 14.0f, 16.0f}) {
            CAPTURE(size);
            (void) frame.frame([&] {
                const token_set &tokens = frame.kit().tokens();
                ImDrawList &drawList = *ImGui::GetWindowDrawList();
                (void) frame.kit().icons().draw(drawList, "entity.group", corner, size, WHITE, tokens, icon_tint::OWN);
            });
            ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            unsigned char *pixels = nullptr;
            int width = 0;
            int height = 0;
            atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
            testing::soft_raster raster(64, 64);
            raster.add_texture(testing::raster_texture{
              static_cast<u64>(atlas.TexID),
              static_cast<u32>(width),
              static_cast<u32>(height),
              pixels
            });
            raster.clear(core::rgba8{0, 0, 0, 255});
            REQUIRE(ImGui::GetDrawData() != nullptr);
            (void) raster.draw(*ImGui::GetDrawData());
            // How far a pixel is from the window's own background towards the icon's white.
            const f32 background = static_cast<f32>(raster.pixel(2, 2).r);
            const auto coverage = [&](f32 x, f32 y) {
                const f32 level = static_cast<f32>(raster.pixel(static_cast<u32>(x), static_cast<u32>(y)).r);
                return (level - background) / (255.0f - background);
            };
            // In viewBox units (14 a side) to pixels.
            const f32 unit = size / 14.0f;
            const auto at = [&](f32 units) {
                return std::floor(corner.x + units * unit);
            };
            // The least coverage of the pixels whose centres lie strictly between two places along a line.
            const auto darkest_between = [&](f32 fromUnits, f32 toUnits, f32 acrossUnits, bool horizontal) {
                f32 least = 1.0f;
                for (f32 along = at(fromUnits); along <= at(toUnits); along += 1.0f) {
                    const f32 x = horizontal ? along : at(acrossUnits);
                    const f32 y = horizontal ? at(acrossUnits) : along;
                    least = std::min(least, coverage(x, y));
                }
                return least;
            };
            constexpr f32 DARK = 0.35f;
            constexpr f32 LIGHT = 0.6f;
            for (const f32 row : {3.5f, 10.5f}) {
                CAPTURE(row);
                // The gap between the left and right squares, and the middle of each square.
                CHECK(darkest_between(6.0f, 8.0f, row, true) <= DARK);
                CHECK(darkest_between(2.5f, 4.5f, row, true) <= DARK);
                CHECK(darkest_between(9.5f, 11.5f, row, true) <= DARK);
                // The squares' left and right sides.
                for (const f32 side : {1.5f, 5.5f, 8.5f, 12.5f}) {
                    CAPTURE(side);
                    CHECK(coverage(at(side), at(row)) >= LIGHT);
                }
                // The gap between the top and bottom squares, down the same column.
                CHECK(darkest_between(6.0f, 8.0f, row, false) <= DARK);
            }
        }
    }

    TEST_CASE("icon_registry - the particle spray is six dots, three jets, and a base, apart at every scale") {
        // Drawn as in the Scene view, 24 px at 100 %: what the approved drawing shows light is light, and the gaps that
        // keep its shapes apart are dark.
        kit_test::kit_test_frame frame;
        constexpr std::array<math::vec2, 6> DOTS = {
            math::vec2(3.0f, 9.0f), math::vec2(7.0f, 4.0f), math::vec2(12.0f, 8.0f), math::vec2(16.0f, 2.75f),
            math::vec2(20.75f, 7.0f), math::vec2(18.5f, 12.5f),
        };
        constexpr std::array<math::vec2, 6> LINES = {
            // The middles of the left, the upright, and the right jet, then the base from end to end.
            math::vec2(8.25f, 15.0f), math::vec2(12.0f, 15.0f), math::vec2(14.75f, 16.0f),
            math::vec2(9.0f, 21.0f), math::vec2(12.0f, 21.0f), math::vec2(14.9f, 21.0f),
        };
        constexpr std::array<math::vec2, 9> GAPS = {
            // Between the dots, over the upright jet, between the jets, over the base, and outside.
            math::vec2(9.5f, 5.5f), math::vec2(14.25f, 5.0f), math::vec2(18.5f, 9.5f), math::vec2(7.0f, 8.0f),
            math::vec2(12.0f, 11.0f), math::vec2(9.75f, 13.5f), math::vec2(12.0f, 19.0f),
            math::vec2(3.0f, 21.0f), math::vec2(21.0f, 21.0f),
        };
        constexpr f32 DARK = 0.35f;
        constexpr f32 LIGHT = 0.6f;
        for (const f32 size : {24.0f, 30.0f, 36.0f, 48.0f}) {
            CAPTURE(size);
            const u32 side = raster_side(size);
            const drawn_mesh mesh = drawn_mesh_of(frame, "entity.particles", size, math::vec2(RASTER_MARGIN));
            const mesh_raster drawn = rasterise_mesh(mesh, side);
            CHECK(drawn.stats.outOfRangeTriangles == 0);
            const auto coverage = [&](const math::vec2 &place) {
                const math::vec2 pixel = glm::floor(math::vec2(RASTER_MARGIN) + place * (size / 24.0f));
                return drawn.coverage[static_cast<usize>(pixel.y) * side + static_cast<usize>(pixel.x)];
            };
            for (const math::vec2 &dot : DOTS) {
                CAPTURE(dot.x);
                CAPTURE(dot.y);
                CHECK(coverage(dot) >= LIGHT);
            }
            for (const math::vec2 &line : LINES) {
                CAPTURE(line.x);
                CAPTURE(line.y);
                CHECK(coverage(line) >= LIGHT);
            }
            for (const math::vec2 &gap : GAPS) {
                CAPTURE(gap.x);
                CAPTURE(gap.y);
                CHECK(coverage(gap) <= DARK);
            }
        }
    }

    TEST_CASE("icon_registry - the reference raster covers a known square and disc (self-check)") {
        // editor UX round 2, UPDATE Tests: the reference the owner's icons are judged by is itself checked on shapes
        // whose coverage is known exactly or by area.
        const auto reference_for = [](std::string_view body) {
            const icon_parse_result parsed = parse_icon_svg(square_icon(body));
            REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
            return reference_of(parsed.value, 16.0f, 0.0f, 16);
        };
        const auto total = [](const reference_raster &raster) {
            f32 sum = 0.0f;
            for (const f32 coverage : raster.coverage) {
                sum += coverage;
            }
            return sum;
        };
        const auto at = [](const reference_raster &raster, u32 x, u32 y) {
            return raster.coverage[static_cast<usize>(y) * 16 + x];
        };
        constexpr f32 PI = std::numbers::pi_v<f32>;

        SUBCASE("a square on whole pixels covers exactly those pixels, and knows how far each lies from its edges") {
            const reference_raster square = reference_for("<rect x=\"4\" y=\"4\" width=\"8\" height=\"8\"/>");
            for (u32 y = 0; y < 16; ++y) {
                for (u32 x = 0; x < 16; ++x) {
                    CAPTURE(x);
                    CAPTURE(y);
                    const bool covered = x >= 4 && x < 12 && y >= 4 && y < 12;
                    CHECK(at(square, x, y) == (covered ? 1.0f : 0.0f));
                }
            }
            // The centre (8.5, 8.5) lies 3.5 px from the nearest side, (0.5, 0.5) its corner's diagonal away.
            CHECK(square.edgeDistance[8 * 16 + 8] == doctest::Approx(3.5f));
            CHECK(square.edgeDistance[0] == doctest::Approx(std::hypot(3.5f, 3.5f)));
        }
        SUBCASE("a square on quarter pixels covers its edge pixels by the share inside, half as much at half opacity") {
            const reference_raster square = reference_for("<rect x=\"4.25\" y=\"4\" width=\"7.5\" height=\"8\"/>");
            CHECK(at(square, 4, 6) == 0.75f);
            CHECK(at(square, 11, 6) == 0.75f);
            CHECK(at(square, 8, 6) == 1.0f);
            CHECK(total(square) == doctest::Approx(60.0f));
            const reference_raster faded =
              reference_for("<rect x=\"4.25\" y=\"4\" width=\"7.5\" height=\"8\" fill-opacity=\"0.5\"/>");
            CHECK(at(faded, 4, 6) == 0.375f);
            CHECK(total(faded) == doctest::Approx(30.0f));
        }
        SUBCASE("a disc covers its area, its middle and none of the corners") {
            const reference_raster disc = reference_for("<circle cx=\"8\" cy=\"8\" r=\"6\"/>");
            CHECK(total(disc) == doctest::Approx(36.0f * PI).epsilon(0.002));
            CHECK(at(disc, 7, 7) == 1.0f);
            CHECK(at(disc, 0, 0) == 0.0f);
            CHECK(at(disc, 15, 15) == 0.0f);
        }
        SUBCASE("two circles in one path: a ring under evenodd or wound against each other, a disc wound alike") {
            // Both circles clockwise on screen, then the inner one counter-clockwise.
            const std::string_view outer = "M14 8A6 6 0 1 1 2 8A6 6 0 1 1 14 8Z";
            const std::string_view alike = "M11 8A3 3 0 1 1 5 8A3 3 0 1 1 11 8Z";
            const std::string_view against = "M11 8A3 3 0 1 0 5 8A3 3 0 1 0 11 8Z";
            const auto path = [&](std::string_view inner, std::string_view rule) {
                return reference_for(std::format("<path d=\"{}{}\" fill-rule=\"{}\"/>", outer, inner, rule));
            };
            const std::array<reference_raster, 3> rings = {
              path(alike, "evenodd"),
              path(against, "evenodd"),
              path(against, "nonzero")
            };
            for (const reference_raster &ring : rings) {
                CHECK(total(ring) == doctest::Approx(27.0f * PI).epsilon(0.003));
                CHECK(at(ring, 7, 7) == 0.0f);
                CHECK(at(ring, 8, 3) == 1.0f);
            }
            const reference_raster disc = path(alike, "nonzero");
            CHECK(total(disc) == doctest::Approx(36.0f * PI).epsilon(0.002));
            CHECK(at(disc, 7, 7) == 1.0f);
        }
    }

    TEST_CASE("icon_registry - the owner's icons match a reference raster of the same SVG at 16, 18 and 24 px") {
        // editor UX round 2, UPDATE Tests: the owner's icons drawn white on black through the registry and rasterised
        // by testing::soft_raster, against the reference raster of the same parsed SVG.
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::vector<std::string> measured = use_measured_icons(icons);
        constexpr std::array<f32, 3> SIZES = {16.0f, 18.0f, 24.0f};

        // The calibration set (a) still passes: every measured icon that paints fills alone and has no hole.
        std::vector<std::string_view> holeFree = {};
        for (const std::string &name : measured) {
            const icon_definition *icon = icons.find(name);
            REQUIRE(icon != nullptr);
            if (name != "space.global" && name != "space.local" && fills_only(*icon)) {
                holeFree.push_back(name);
            }
        }
        CHECK(std::find(holeFree.begin(), holeFree.end(), "snap.magnet") != holeFree.end());
        CHECK(holeFree.size() >= 7);
        for (const std::string_view name : holeFree) {
            for (const f32 size : SIZES) {
                CAPTURE(name);
                CAPTURE(size);
                const icon_check check = check_against_reference(frame, name, *icons.find(name), size);
                CHECK(check.comparison.meanError <= REFERENCE_MAX_MEAN_ERROR);
                CHECK(check.comparison.worstFarOutside <= REFERENCE_MAX_FAR_OUTSIDE);
            }
        }

        // The owner's three, each written as mesh | reference for the owner's review.
        for (const std::string_view name : OWNER_ICONS) {
            const icon_definition *icon = icons.find(name);
            REQUIRE(icon != nullptr);
            REQUIRE(fills_only(*icon));
            for (const f32 size : SIZES) {
                CAPTURE(name);
                CAPTURE(size);
                const icon_check check = check_against_reference(frame, name, *icon, size);
                CHECK(check.mesh.stats.outOfRangeTriangles == 0);
                CHECK(check.mesh.stats.unknownTextures == 0);
                const bool accepted = name == "space.global" && size < 24.0f;
                CHECK(check.comparison.meanError <=
                      (accepted ? OWNER_ACCEPTED_GLOBAL_MEAN_ERROR : REFERENCE_MAX_MEAN_ERROR));
                CHECK(check.comparison.worstFarOutside <= REFERENCE_MAX_FAR_OUTSIDE);
                const std::filesystem::path path = testing::environment().outputRoot / "kit_icons" / "owner" /
                  std::format("{}_{}.png", name, static_cast<u32>(size));
                CONJURE_CHECK_OK(write_side_by_side(check.mesh.coverage, check.reference.coverage, check.side, path));
            }
        }

        // The check sees holes: the holed two drawn solid (each subpath a filled path of its own, as the mesher before
        // holes drew them) are rejected at every size.
        for (const std::string_view name : {std::string_view("space.global"), std::string_view("space.local")}) {
            const icon_definition *found = icons.find(name);
            REQUIRE(found != nullptr);
            const icon_definition icon = *found;    // a copy: the add below may move the registry's icons
            const std::string solidName = std::format("test.solid.{}", name);
            CONJURE_REQUIRE_OK(icons.add(solidName, solid_variant(icon)));
            for (const f32 size : SIZES) {
                CAPTURE(name);
                CAPTURE(size);
                const icon_check solid = check_against_reference(frame, solidName, icon, size);
                const bool passes = solid.comparison.meanError <= REFERENCE_MAX_MEAN_ERROR &&
                  solid.comparison.worstFarOutside <= REFERENCE_MAX_FAR_OUTSIDE;
                CHECK_FALSE(passes);
            }
        }
    }

    TEST_CASE("icon_registry - every measured icon's mesh is unchanged by the hole mesher") {
        // editor UX round 2, UPDATE: every measured icon but the two whose meshes gain their holes by design is in the
        // table, and nothing else is.
        kit_test::kit_test_frame frame;
        const std::vector<std::string> measured = use_measured_icons(frame.kit().icons());
        std::set<std::string_view> expected = {};
        for (const std::string &name : measured) {
            if (name != "space.global" && name != "space.local") {
                expected.insert(name);
            }
        }
        std::set<std::string_view> tabled = {};
        for (const mesh_baseline &row : MESH_BASELINE) {
            tabled.insert(row.name);
        }
        CHECK(tabled == expected);
        for (const mesh_baseline &row : MESH_BASELINE) {
            CAPTURE(row.name);
            CAPTURE(row.size);
            const drawn_mesh mesh = drawn_mesh_of(frame, row.name, static_cast<f32>(row.size));
            CHECK(mesh.vertices.size() == row.vertices);
            CHECK(mesh.indices.size() == row.indices);
            // The digest was captured under MSVC; another compiler may round a vertex differently.
#if CONJURE_COMPILER_MSVC
            const u64 digest = digest_of(vertex_keys(mesh.vertices));
            const bool known = digest == row.digest || digest == intel_digest(row);
            CAPTURE(digest);
            CHECK(known);
#endif
        }
    }

    TEST_CASE("icon_registry - both fill rules on a ring") {
        // editor UX round 2, UPDATE: a filled path's subpaths form one region under its rule. Two circles about (8, 8),
        // of radii 7 and 3.5, both clockwise on screen: evenodd makes a ring, nonzero a disc.
        kit_test::kit_test_frame frame;
        testing::log_capture log;
        const std::string evenodd = std::format("<path d=\"{}\" fill-rule=\"evenodd\"/>", SAME_WOUND_CIRCLES);
        const std::string nonzero = std::format("<path d=\"{}\" fill-rule=\"nonzero\"/>", SAME_WOUND_CIRCLES);
        for (const f32 size : {16.0f, 24.0f}) {
            CAPTURE(size);
            const icon_check ring = registered_check(frame, "test.ring.evenodd", evenodd, size);
            CHECK(coverage_at(ring, size, 8.0f, 8.0f) <= 0.02f);
            CHECK(coverage_at(ring, size, 8.0f, 2.5f) >= 0.98f);
            CHECK(coverage_at(ring, size, 13.5f, 8.0f) >= 0.98f);
            CHECK(within_thresholds(ring));
            const icon_check disc = registered_check(frame, "test.ring.nonzero", nonzero, size);
            CHECK(coverage_at(disc, size, 8.0f, 8.0f) >= 0.98f);
            CHECK(coverage_at(disc, size, 8.0f, 2.5f) >= 0.98f);
            CHECK(within_thresholds(disc));
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("icon_registry - a nonzero ring wound the opposite way is a ring, wound the same way a disc") {
        kit_test::kit_test_frame frame;
        testing::log_capture log;
        // The inner circle counter-clockwise: nonzero winds 1 in the band and 0 inside it.
        const std::string opposite = std::format("<path d=\"{}\"/>", OPPOSITE_WOUND_CIRCLES);
        const std::string same = std::format("<path d=\"{}\"/>", SAME_WOUND_CIRCLES);
        const std::string evenodd = std::format("<path d=\"{}\" fill-rule=\"evenodd\"/>", SAME_WOUND_CIRCLES);
        for (const f32 size : {16.0f, 24.0f}) {
            CAPTURE(size);
            const icon_check ring = registered_check(frame, "test.wound.opposite", opposite, size);
            CHECK(coverage_at(ring, size, 8.0f, 8.0f) <= 0.02f);
            CHECK(coverage_at(ring, size, 8.0f, 2.5f) >= 0.98f);
            CHECK(within_thresholds(ring));
            const icon_check disc = registered_check(frame, "test.wound.same", same, size);
            CHECK(coverage_at(disc, size, 8.0f, 8.0f) >= 0.98f);
            CHECK(within_thresholds(disc));
            // The opposite-wound nonzero ring covers what the evenodd ring covers.
            const icon_check even = registered_check(frame, "test.wound.evenodd", evenodd, size);
            f32 largest = 0.0f;
            for (usize pixel = 0; pixel < ring.mesh.coverage.size(); ++pixel) {
                largest = std::max(largest, std::abs(ring.mesh.coverage[pixel] - even.mesh.coverage[pixel]));
            }
            CHECK(largest <= 0.02f);
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("icon_registry - nested holes and a hole touching its outline") {
        kit_test::kit_test_frame frame;
        testing::log_capture log;
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);
        // Four nested squares, 14, 10, 6 and 2 units a side: a frame, a hole, an island in it and a hole in the island,
        // by evenodd with every square clockwise and by nonzero with every other one turned.
        const std::string evenodd =
          "<path d=\"M1 1H15V15H1Z M3 3H13V13H3Z M5 5H11V11H5Z M7 7H9V9H7Z\" fill-rule=\"evenodd\"/>";
        const std::string nonzero = "<path d=\"M1 1H15V15H1Z M3 3V13H13V3Z M5 5H11V11H5Z M7 7V9H9V7Z\"/>";
        const std::array<std::pair<std::string_view, std::string>, 2> nestings = {{
          {"test.nested.evenodd", evenodd},
          {"test.nested.nonzero", nonzero},
        }};
        for (const auto &[name, body] : nestings) {
            for (const f32 size : {16.0f, 24.0f}) {
                CAPTURE(name);
                CAPTURE(size);
                const icon_check nested = registered_check(frame, name, body, size);
                CHECK(within_thresholds(nested));
                if (size == 24.0f) {
                    CHECK(coverage_at(nested, size, 2.0f, 8.0f) >= 0.98f);       // the frame
                    CHECK(coverage_at(nested, size, 4.0f, 8.0f) <= 0.02f);       // the hole
                    CHECK(coverage_at(nested, size, 6.0f, 8.0f) >= 0.98f);       // the island
                    CHECK(coverage_at(nested, size, 8.0f, 8.0f) <= 0.02f);       // the hole in the island
                }
            }
        }

        // Holes that touch the outline: a rectangle along its right side, and a diamond whose corner meets it.
        const std::string alongSide = "<path d=\"M1 1H15V15H1Z M8 5H15V11H8Z\" fill-rule=\"evenodd\"/>";
        const std::string atCorner = "<path d=\"M1 1H15V15H1Z M10 4L15 8L10 12L5 8Z\" fill-rule=\"evenodd\"/>";
        const std::array<std::pair<std::string_view, std::string>, 2> touchings = {{
          {"test.touching.side", alongSide},
          {"test.touching.corner", atCorner},
        }};
        for (const auto &[name, body] : touchings) {
            for (const f32 size : {16.0f, 24.0f}) {
                CAPTURE(name);
                CAPTURE(size);
                const icon_check touching = registered_check(frame, name, body, size);
                CHECK(within_thresholds(touching));
                CHECK(coverage_at(touching, size, 10.5f, 8.0f) <= 0.02f);        // inside the hole
                CHECK(coverage_at(touching, size, 3.0f, 8.0f) >= 0.98f);         // the outline left of it
                CHECK(count_colour(drawn_vertices(frame, name, size), error) == 0);
            }
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - icons-fill degenerate and self-intersecting input draws or is refused without UB") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);
        struct fill_case {
            std::string_view name = {};
            std::string_view body = {};
            bool draws = false;             // drawn, never refused (as each draws today)
        };
        const std::array<fill_case, 10> cases = {{
            {"test.fill.zero_area", "<path d=\"M2 2H14V14H2Z M4 4H10H6Z\" fill-rule=\"evenodd\"/>", true},
            {"test.fill.collinear",
             "<path d=\"M2 2H8H14V8V14H8H2V8Z M5 5V8V11H8H11V8V5H8Z\" fill-rule=\"evenodd\"/>",
             true},
            {"test.fill.duplicate", "<path d=\"M2 2H14V14H2Z M2 2H14V14H2Z M5 5H11V11H5Z\" fill-rule=\"evenodd\"/>"},
            {"test.fill.hole_is_outline", "<path d=\"M2 2H14V14H2Z M2 2V14H14V2Z\"/>"},
            {"test.fill.bowtie", "<path d=\"M2 2L14 14V2L2 14Z\"/>", true},
            {"test.fill.pentagram", "<path d=\"M8 1L12.1 13.7L1.3 5.8H14.7L3.9 13.7Z\" fill-rule=\"evenodd\"/>", true},
            {"test.fill.crossing", "<path d=\"M2 2H10V10H2Z M6 6V14H14V6Z\"/>", true},
            {"test.fill.crossing_hole", "<path d=\"M1 1H15V15H1Z M3 3L13 13V3L3 13Z\" fill-rule=\"evenodd\"/>", true},
            {"test.fill.repeated", "<path d=\"M4 4L4 4L4 4Z M2 2H14V14H2Z M5 5V11H11V5Z\"/>", true},
            {"test.fill.sliver", "<path d=\"M2 2H14V14H2Z M4 8H12V8.0001H4Z\" fill-rule=\"evenodd\"/>", true},
        }};
        for (const fill_case &test : cases) {
            CONJURE_REQUIRE_OK(icons.add(test.name, square_icon(test.body)));
            for (const f32 size : {16.0f, 24.0f}) {
                CAPTURE(test.name);
                CAPTURE(size);
                const u32 warnings = log.count(core::log_level::WARN);
                const drawn_mesh mesh = drawn_mesh_of(frame, test.name, size, math::vec2(RASTER_MARGIN, RASTER_MARGIN));
                for (const ImDrawVert &vertex : mesh.vertices) {
                    CHECK((std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y)));
                }
                for (const ImDrawIdx index : mesh.indices) {
                    CHECK(static_cast<usize>(index) < mesh.vertices.size());
                }
                const mesh_raster raster = rasterise_mesh(mesh, raster_side(size));
                CHECK(raster.stats.outOfRangeTriangles == 0);
                // A drawing, or one crossed box and one WARN.
                const bool refused = count_colour(mesh.vertices, error) > 0;
                CHECK(log.count(core::log_level::WARN) - warnings == (refused ? 1u : 0u));
                if (test.draws) {
                    CHECK_FALSE(refused);
                    CHECK_FALSE(mesh.vertices.empty());
                }
            }
        }

        // The collinear points are cleaned from both rings and the hole stays a hole, never drawn solid.
        for (const f32 size : {16.0f, 24.0f}) {
            CAPTURE(size);
            const icon_check collinear = registered_check(frame, "test.fill.collinear", cases[1].body, size);
            CHECK(coverage_at(collinear, size, 8.0f, 8.0f) <= 0.02f);         // the hole
            CHECK(coverage_at(collinear, size, 3.5f, 8.0f) >= 0.98f);         // the band left of it
        }
    }

    TEST_CASE("regression - icons-fill a hostile holed file near ICON_MAX_MESH_POINTS finishes and draws or is "
      "refused") {
        // HOSTILE_ELEMENTS elements alike (hostile_element), every point one command, so the file stays within
        // ICON_MAX_COMMANDS and its outlines within ICON_MAX_MESH_POINTS. The hole work of one element fits the one
        // budget of a mesh; that of all of them does not, so the icon is refused as one, with one crossed box and one
        // WARN per size, however long it took (the outcome is asserted, never a time).
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);
        const std::string element = hostile_element();
        std::string all = {};
        for (usize index = 0; index < HOSTILE_ELEMENTS; ++index) {
            all += element;
        }
        CONJURE_REQUIRE_OK(icons.add("test.hostile", square_icon(all)));
        CONJURE_REQUIRE_OK(icons.add("test.hostile.one", square_icon(element)));
        usize commands = 0;
        for (const icon_element &shape : icons.find("test.hostile")->elements) {
            commands += shape.path.size();
        }
        CHECK(commands == HOSTILE_ELEMENTS * HOSTILE_POINTS);
        CHECK(commands <= ICON_MAX_MESH_POINTS);
        CHECK(commands > ICON_MAX_MESH_POINTS - 64);

        for (const f32 size : {16.0f, 24.0f}) {
            CAPTURE(size);
            u32 warnings = log.count(core::log_level::WARN);
            const std::vector<ImDrawVert> refused = drawn_vertices(frame, "test.hostile", size);
            CHECK(count_colour(refused, error) > 0);
            CHECK(refused.size() < 64);
            CHECK(log.count(core::log_level::WARN) - warnings == 1);
            CHECK(log.contains(core::log_level::WARN, "test.hostile"));

            // One such element alone draws, its holes and all.
            warnings = log.count(core::log_level::WARN);
            const std::vector<ImDrawVert> one = drawn_vertices(frame, "test.hostile.one", size);
            CHECK(count_colour(one, error) == 0);
            CHECK(one.size() >= 2 * HOSTILE_POINTS);
            CHECK(log.count(core::log_level::WARN) == warnings);
        }
    }

    TEST_CASE("regression - 263 an empty or two-point subpath beside a ring draws what the ring alone draws") {
        // A fill's signed area is read only for subpaths of three or more points; the callers skip shorter ones
        // (a lone move, a single line), so they add nothing to what the ring draws, holed or not.
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        struct degenerate_case {
            std::string_view name = {};
            std::string_view alone = {};
            std::string_view beside = {};
        };
        const std::array<degenerate_case, 2> cases = {{
          {"test.degenerate.ring", "<path d=\"M2 2H14V14H2Z\"/>", "<path d=\"M5 5 M2 2H14V14H2Z M4 4L9 9\"/>"},
          {"test.degenerate.holed",
           "<path d=\"M1 1H15V15H1Z M5 5H11V11H5Z\" fill-rule=\"evenodd\"/>",
           "<path d=\"M3 3 M1 1H15V15H1Z M2 2L4 4 M5 5H11V11H5Z M8 8\" fill-rule=\"evenodd\"/>"},
        }};
        for (const degenerate_case &test : cases) {
            const std::string alone = std::string(test.name) + ".alone";
            const std::string beside = std::string(test.name) + ".beside";
            CONJURE_REQUIRE_OK(icons.add(alone, square_icon(test.alone)));
            CONJURE_REQUIRE_OK(icons.add(beside, square_icon(test.beside)));
            for (const f32 size : {16.0f, 24.0f}) {
                CAPTURE(test.name);
                CAPTURE(size);
                const std::vector<ImDrawVert> ring = drawn_vertices(frame, alone, size);
                CHECK_FALSE(ring.empty());
                CHECK(vertex_keys(drawn_vertices(frame, beside, size)) == vertex_keys(ring));
            }
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }
}
