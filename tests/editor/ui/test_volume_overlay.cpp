#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/soft_raster.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"

#include "editor/core/scene_view_items.h"
#include "editor/ui/scene_overlays.h"
#include "editor/ui/volume_overlay.h"

#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/theme.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_scene.h"
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// editor/ui/volume_overlay.h: what the Scene view draws over a Post Process Volume, and where its handles lie. The
// overlay draws alone in a kit frame, so every vertex is its own. Expected places come from the shape and the camera
// (a view ray that touches the fade, a tangent from the eye), never from the overlay's own steps. The drags, the tools
// and the tint around it: ui/panels/test_viewport_panel.cpp.

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    const math::vec3 EYE(6.0f, 4.0f, 8.0f);
    const math::vec2 DISPLAY(1280.0f, 720.0f);
    const core::uuid CAVE(1, 1);
    const core::uuid HALL(1, 2);

    constexpr f32 PIN_LENGTH = 26.0f;
    constexpr f32 ANYWHERE = 1.0e6f;

    // A line's opaque core is its width less ImGui's fringe of one pixel: half a pixel for the solid lines of 1.5, a
    // fifth of one for the dashes of 1.2.
    struct stroke {
        math::vec2 from = {};
        math::vec2 to = {};
        theme_colour colour = {};
        f32 core = 0.0f;

        [[nodiscard]] bool solid() const noexcept {
            return core > 0.35f;
        }

        [[nodiscard]] f32 length() const noexcept {
            return glm::distance(from, to);
        }
    };

    [[nodiscard]] math::vec2 place_of(const ImDrawVert &vertex) noexcept {
        return math::vec2(vertex.pos.x, vertex.pos.y);
    }

    [[nodiscard]] theme_colour colour_of(ImU32 packed) noexcept {
        const auto channel = [packed](int shift) {
            return static_cast<u8>((packed >> shift) & 0xffu);
        };
        return {
          channel(IM_COL32_R_SHIFT), channel(IM_COL32_G_SHIFT), channel(IM_COL32_B_SHIFT), channel(IM_COL32_A_SHIFT)
        };
    }

    /// <summary>
    /// The anti-aliased lines among 'vertices': four across each end, clear, in colour, in colour, and clear.
    /// </summary>
    [[nodiscard]] std::vector<stroke> strokes_in(const std::vector<ImDrawVert> &vertices) {
        std::vector<stroke> found = {};
        for (usize index = 0; index + 8 <= vertices.size();) {
            const auto *line = vertices.data() + index;
            const ImU32 ink = line[1].col;
            bool matches = (ink & IM_COL32_A_MASK) != 0;
            for (usize part = 0; part < 8; ++part) {
                const bool inner = part % 4 == 1 || part % 4 == 2;
                matches = matches && line[part].col == (inner ? ink : ink & ~IM_COL32_A_MASK);
            }
            if (!matches) {
                ++index;
                continue;
            }
            stroke entry = {};
            entry.from = (place_of(line[1]) + place_of(line[2])) * 0.5f;
            entry.to = (place_of(line[5]) + place_of(line[6])) * 0.5f;
            entry.colour = colour_of(ink);
            entry.core = glm::distance(place_of(line[1]), place_of(line[2]));
            found.push_back(entry);
            index += 8;
        }
        return found;
    }

    [[nodiscard]] usize count_solid(const std::vector<stroke> &strokes, u8 alpha) {
        return static_cast<usize>(std::ranges::count_if(strokes, [alpha](const stroke &line) {
            return line.solid() && line.colour.a == alpha;
        }));
    }

    [[nodiscard]] usize count_dashes(const std::vector<stroke> &strokes) {
        return static_cast<usize>(std::ranges::count_if(strokes, [](const stroke &line) {
            return !line.solid();
        }));
    }

    [[nodiscard]] volume_target volume_of(
      const renderer::post_process_volume_component &data,
      const math::transform &pose = {},
      const core::uuid &guid = CAVE
    ) {
        // As the Scene walk places it, from the matrix the hierarchy gives.
        const auto placed = math::transform::from_matrix(pose.to_matrix());
        volume_target target = {};
        target.shape = renderer::make_post_process_shape(data, placed);
        target.guid = guid;
        target.scale = placed.scale;
        target.size = data.size;
        target.offset = data.offset;
        target.radius = data.radius;
        target.sphere = data.shape == renderer::volume_shape::SPHERE;
        return target;
    }

    /// <summary>
    /// A box of 4 by 2 by 3 metres that fades over one.
    /// </summary>
    [[nodiscard]] renderer::post_process_volume_component box_data() {
        renderer::post_process_volume_component data = {};
        data.size = math::vec3(4.0f, 2.0f, 3.0f);
        data.fadeDistance = 1.0f;
        return data;
    }

    [[nodiscard]] renderer::post_process_volume_component sphere_data() {
        renderer::post_process_volume_component data = {};
        data.shape = renderer::volume_shape::SPHERE;
        data.radius = 1.5f;
        data.fadeDistance = 1.0f;
        return data;
    }

    /// <summary>
    /// The 'side'th of 48 directions around the volume, above and below it.
    /// </summary>
    [[nodiscard]] math::vec3 around(i32 side) {
        const f32 azimuth = static_cast<f32>(side) * math::TWO_PI / 48.0f;
        const f32 elevation = std::sin(static_cast<f32>(side) * 0.71f) * 1.3f;
        return math::vec3(
          std::sin(azimuth) * std::cos(elevation), std::sin(elevation), std::cos(azimuth) * std::cos(elevation)
        );
    }

    /// <summary>
    /// How far a point lies outside the solid outline, in world metres.
    /// </summary>
    [[nodiscard]] f32 outside(const renderer::post_process_shape &shape, const math::vec3 &point) {
        const auto local = glm::abs(shape.worldToBox * (point - shape.centre)) - shape.halfSize;
        return glm::length(glm::max(local, math::vec3(0.0f))) - shape.radius;
    }

    struct volume_picture {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        kit_test::kit_test_frame frame{DISPLAY};
        const kit::rect picture = kit::rect::at(math::vec2(0.0f), DISPLAY);
        volume_overlay overlay = {};
        std::vector<volume_target> volumes = {};
        std::vector<core::uuid> selected = {CAVE};
        core::uuid primary = CAVE;
        std::optional<volume_pin> held = {};
        std::vector<ImDrawVert> outlines = {};
        std::vector<ImDrawVert> handles = {};

        explicit volume_picture(const volume_target &volume) {
            volumes.push_back(volume);
            context.camera().set_vertical_fov(math::radians(60.0f));
            context.camera().set_look_at(EYE, math::vec3(0.0f));
        }

        void look(const math::vec3 &eye, const math::vec3 &target = math::vec3(0.0f)) {
            context.camera().set_look_at(eye, target);
        }

        void look_flat() {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            look(math::vec3(0.0f, 0.0f, 10.0f));
            REQUIRE(context.camera().is_orthographic());
        }

        // The outlines, then the handles with the one of 'hot' lit.
        void draw(std::optional<volume_control> hot = {}) {
            frame.frame([&] {
                ImDrawList *list = ImGui::GetWindowDrawList();
                const auto written = [list](int first) {
                    return std::vector<ImDrawVert>(list->VtxBuffer.begin() + first, list->VtxBuffer.end());
                };
                const int first = list->VtxBuffer.Size;
                CHECK(overlay.draw(context, picture, volumes, selected, primary, held ? &*held : nullptr));
                outlines = written(first);
                const int second = list->VtxBuffer.Size;
                const auto lit = hot ? pin(*hot) : std::nullopt;
                overlay.draw_pins(lit ? &*lit : nullptr);
                handles = written(second);
            });
        }

        // Every handle there is: the nearest one to each place of a grid over the picture.
        [[nodiscard]] std::vector<volume_pin> pins() const {
            std::vector<const volume_pin *> seen = {};
            for (f32 y = 4.0f; y < DISPLAY.y; y += 8.0f) {
                for (f32 x = 4.0f; x < DISPLAY.x; x += 8.0f) {
                    const auto *near = overlay.hit(math::vec2(x, y), ANYWHERE);
                    if (near != nullptr && std::ranges::find(seen, near) == seen.end()) {
                        seen.push_back(near);
                    }
                }
            }
            std::vector<volume_pin> result = {};
            for (const auto *entry : seen) {
                result.push_back(*entry);
            }
            return result;
        }

        [[nodiscard]] std::optional<volume_pin> pin(volume_control control) const {
            const auto all = pins();
            const auto found = std::ranges::find(all, control, &volume_pin::control);
            return found == all.end() ? std::nullopt : std::optional(*found);
        }

        [[nodiscard]] volume_pin require_pin(volume_control control) const {
            const auto found = pin(control);
            REQUIRE(found.has_value());
            return *found;
        }

        [[nodiscard]] std::optional<math::vec2> seen_at(const math::vec3 &point) const {
            const auto &camera = context.camera();
            const auto clip = camera.projection_matrix(DISPLAY.x / DISPLAY.y) * camera.view_matrix();
            return project_to_picture(clip, point, picture);
        }

        [[nodiscard]] math::vec2 at(const math::vec3 &point) const {
            const auto place = seen_at(point);
            REQUIRE(place.has_value());
            return *place;
        }

        // How near the view ray through a pixel comes to the solid outline: the distance is convex along the ray.
        [[nodiscard]] f32 passing(const renderer::post_process_shape &shape, const math::vec2 &pixel) const {
            const auto ray = context.camera().screen_ray(pixel / DISPLAY, DISPLAY.x / DISPLAY.y);
            const auto distance = [&](f32 along) {
                return outside(shape, ray.origin + ray.direction * along);
            };
            f32 low = -50.0f;
            f32 high = 50.0f;
            for (u32 step = 0; step < 60; ++step) {
                const f32 third = (high - low) / 3.0f;
                if (distance(low + third) <= distance(high - third)) {
                    high -= third;
                } else {
                    low += third;
                }
            }
            return distance((low + high) * 0.5f);
        }

        [[nodiscard]] theme_colour accent() {
            return frame.kit().tokens().colour(kit::colour_token::ACCENT);
        }
    };

    /// <summary>
    /// How many pixels around 'centre' show 'ink', among those whose offset from it 'counts' accepts.
    /// </summary>
    template <typename CountsType>
    [[nodiscard]] usize pixels_of(
      const testing::soft_raster &raster, const theme_colour &ink, const math::vec2 &centre, CountsType &&counts
    ) {
        const auto near = [](u8 shown, u8 expected) {
            return std::abs(i32{shown} - i32{expected}) <= 12;
        };
        usize found = 0;
        for (i32 y = -12; y <= 12; ++y) {
            for (i32 x = -12; x <= 12; ++x) {
                const math::vec2 place = glm::floor(centre) + math::vec2(math::ivec2(x, y)) + 0.5f;
                const core::rgba8 pixel = raster.pixel(static_cast<u32>(place.x), static_cast<u32>(place.y));
                if (counts(place - centre) && near(pixel.r, ink.r) && near(pixel.g, ink.g) && near(pixel.b, ink.b)) {
                    ++found;
                }
            }
        }
        return found;
    }

    [[nodiscard]] kit::hsv_colour hsv_of(const theme_colour &colour) noexcept {
        return kit::to_hsv(
          static_cast<f32>(colour.r) / 255.0f, static_cast<f32>(colour.g) / 255.0f, static_cast<f32>(colour.b) / 255.0f
        );
    }

    struct fade_place {
        math::vec3 middle = {};
        math::vec2 screen = {};
    };

    /// <summary>
    /// Where the hollow dot of an upright box of 'half' extents around the origin may lie: on each edge between a side
    /// the eye sees and one it does not, where a line from the eye just touches the rounded fade.
    /// </summary>
    [[nodiscard]] std::vector<fade_place> fade_places(
      const volume_picture &view, const math::vec3 &eye, const math::vec3 &half, f32 fade
    ) {
        std::vector<fade_place> places = {};
        for (i32 index = 0; index < 12; ++index) {
            const i32 a = index / 4;
            const i32 b = (a + 1) % 3;
            math::vec3 u(0.0f);
            math::vec3 v(0.0f);
            u[a] = (index & 1) != 0 ? 1.0f : -1.0f;
            v[b] = (index & 2) != 0 ? 1.0f : -1.0f;
            const math::vec3 middle = u * half + v * half;
            const f32 x = glm::dot(eye - middle, u);
            const f32 y = glm::dot(eye - middle, v);
            const f32 distance = std::hypot(x, y);
            if ((x > 0.0f) == (y > 0.0f) || distance <= fade) {
                continue;
            }
            // Of the two tangents, the one away from the box. It has to touch the quarter round the edge.
            const f32 towards = std::atan2(y, x);
            const f32 turn = std::acos(fade / distance);
            f32 angle = towards + turn;
            if (std::cos(towards - turn) + std::sin(towards - turn) > std::cos(angle) + std::sin(angle)) {
                angle = towards - turn;
            }
            if (std::cos(angle) < 0.0f || std::sin(angle) < 0.0f) {
                continue;
            }
            const auto screen = view.seen_at(middle + (u * std::cos(angle) + v * std::sin(angle)) * fade);
            if (screen && view.picture.contains(*screen)) {
                places.push_back({middle, *screen});
            }
        }
        return places;
    }
}

TEST_SUITE("editor/ui/volume_overlay") {
    TEST_CASE("volume_overlay - one pin for each side of the box that can be seen, on the side that faces the camera") {
        volume_picture view(volume_of(box_data()));
        const math::vec3 half = box_data().size * 0.5f;
        for (i32 side = 0; side < 48; ++side) {
            CAPTURE(side);
            const math::vec3 eye = around(side) * 12.0f;
            view.look(eye);
            view.draw();
            const auto pins = view.pins();
            std::array<usize, 5> found = {};
            for (const auto &pin : pins) {
                ++found[static_cast<usize>(pin.control)];
                if (pin.control == volume_control::FADE) {
                    continue;
                }
                REQUIRE(pin.edits_box());
                const auto axis = static_cast<glm::length_t>(pin.control);
                CAPTURE(axis);
                math::vec3 normal(0.0f);
                normal[axis] = static_cast<f32>(pin.side);
                CONJURE_CHECK_APPROX(pin.direction, normal);
                CHECK(glm::dot(normal, eye) >= 0.0f);
                CHECK(pin.value == box_data().size[axis]);
                // It stands in the middle of its side and points along the side's normal.
                const auto foot = view.at(normal * half);
                CHECK(testing::approx_equal(pin.foot, foot, 0.05f));
                const auto along = glm::normalize(view.at(normal * (half[axis] + 0.01f)) - foot);
                CHECK(testing::approx_equal(pin.screen, foot + along * PIN_LENGTH, 0.5f));
            }
            CHECK(found[0] == 1);
            CHECK(found[1] == 1);
            // Straight in front of the camera the depth would point at the eye.
            CHECK(found[2] == (side == 0 ? 0 : 1));
            CHECK(found[3] == 0);
            CHECK(found[4] == 1);
        }
        // Half a degree beside it the depth's pin would swing around with every small turn.
        view.look(math::vec3(0.1f, 0.0f, 12.0f));
        view.draw();
        CHECK(view.pin(volume_control::WIDTH).has_value());
        CHECK_FALSE(view.pin(volume_control::DEPTH).has_value());
    }

    TEST_CASE("volume_overlay - the fade dot lies on the silhouette edge farthest from the pins") {
        volume_picture view(volume_of(box_data()));
        const math::vec3 half = box_data().size * 0.5f;
        for (i32 side = 0; side < 48; ++side) {
            CAPTURE(side);
            const math::vec3 eye = around(side) * 12.0f;
            view.look(eye);
            view.draw();
            const auto pins = view.pins();
            const auto nearest_pin = [&pins](const math::vec2 &place) {
                f32 nearest = ANYWHERE;
                for (const auto &pin : pins) {
                    if (pin.edits_box()) {
                        nearest = std::min(nearest, glm::distance(pin.screen, place));
                    }
                }
                return nearest;
            };
            const auto fade = view.require_pin(volume_control::FADE);
            CHECK(fade.value == 1.0f);
            const auto places = fade_places(view, eye, half, 1.0f);
            REQUIRE_FALSE(places.empty());
            const bool onEdge = std::ranges::any_of(places, [&fade](const fade_place &place) {
                return testing::approx_equal(place.middle, fade.origin, 1.0e-4f) &&
                  glm::distance(place.screen, fade.screen) < 0.5f;
            });
            CHECK(onEdge);
            for (const auto &place : places) {
                CAPTURE(place.middle);
                CHECK(nearest_pin(fade.screen) >= nearest_pin(place.screen) - 0.5f);
            }
            CHECK(testing::approx_equal(fade.foot, view.at(fade.origin), 0.05f));
        }
    }

    TEST_CASE("volume_overlay - the pointer takes the nearest handle within reach") {
        volume_picture view(volume_of(box_data()));
        view.draw();
        const auto width = view.require_pin(volume_control::WIDTH);
        const auto depth = view.require_pin(volume_control::DEPTH);
        const auto hit = [&view](const math::vec2 &place, f32 reach) {
            const auto *found = view.overlay.hit(place, reach);
            return found != nullptr ? std::optional(found->control) : std::nullopt;
        };
        CHECK(hit(glm::mix(width.screen, depth.screen, 0.45f), ANYWHERE) == volume_control::WIDTH);
        CHECK(hit(glm::mix(width.screen, depth.screen, 0.55f), ANYWHERE) == volume_control::DEPTH);
        CHECK(hit(width.screen + math::vec2(0.0f, 6.9f), 7.0f) == volume_control::WIDTH);
        CHECK_FALSE(hit(width.screen + math::vec2(0.0f, 7.1f), 7.0f).has_value());
        CHECK_FALSE(hit(glm::mix(width.screen, depth.screen, 0.5f), 7.0f).has_value());
    }

    TEST_CASE("volume_overlay - a volume under 48 pixels keeps its outlines and has no handles") {
        renderer::post_process_volume_component data = {};
        std::vector<math::vec3> corners = {};
        SUBCASE("a box") {
            data = box_data();
            for (u32 corner = 0; corner < 8; ++corner) {
                const math::vec3 sign(math::uvec3(corner & 1u, corner >> 1u & 1u, corner >> 2u & 1u));
                corners.push_back((sign - 0.5f) * data.size);
            }
        }
        SUBCASE("a sphere") {
            // Far away its silhouette is the circle across the view.
            data = sphere_data();
            const auto look = glm::normalize(EYE);
            const auto right = glm::normalize(glm::cross(math::vec3(0.0f, 1.0f, 0.0f), look));
            corners = {right * data.radius, -right * data.radius};
        }
        volume_picture view(volume_of(data));
        const auto extent = [&](f32 distance) {
            view.look(glm::normalize(EYE) * distance);
            math::vec2 low(ANYWHERE);
            math::vec2 high(-ANYWHERE);
            for (const auto &corner : corners) {
                low = glm::min(low, view.at(corner));
                high = glm::max(high, view.at(corner));
            }
            return std::max(high.x - low.x, high.y - low.y);
        };
        const auto distance_for = [&](f32 pixels) {
            f32 near = 5.0f;
            f32 far = 200.0f;
            for (u32 step = 0; step < 40; ++step) {
                const f32 middle = (near + far) * 0.5f;
                (extent(middle) > pixels ? near : far) = middle;
            }
            return near;
        };
        REQUIRE(extent(distance_for(49.0f)) == doctest::Approx(49.0f).epsilon(0.005));
        view.draw();
        CHECK_FALSE(view.pins().empty());
        REQUIRE(extent(distance_for(47.0f)) == doctest::Approx(47.0f).epsilon(0.005));
        view.draw();
        CHECK(view.pins().empty());
        CHECK(view.handles.empty());
        const auto strokes = strokes_in(view.outlines);
        CHECK(count_solid(strokes, 255) > 0);
        CHECK(count_dashes(strokes) > 0);
    }

    TEST_CASE("volume_overlay - inside a volume only the solid outline stays") {
        SUBCASE("a box") {
            volume_picture view(volume_of(box_data()));
            view.look(math::vec3(0.5f, 0.2f, 0.3f), math::vec3(5.0f, 0.0f, 0.0f));
            view.draw();
            const auto strokes = strokes_in(view.outlines);
            // From within every edge is as near as the others, so none is weaker.
            CHECK(count_solid(strokes, 255) > 0);
            CHECK(count_solid(strokes, 255) == strokes.size());
            CHECK(view.pins().empty());
            CHECK(view.handles.empty());
        }
        SUBCASE("a sphere") {
            volume_picture view(volume_of(sphere_data()));
            view.look(math::vec3(0.5f, 0.2f, 0.3f), math::vec3(5.0f, 0.0f, 0.0f));
            view.draw();
            const auto strokes = strokes_in(view.outlines);
            CHECK_FALSE(strokes.empty());
            CHECK(count_solid(strokes, 255) == strokes.size());
            CHECK(view.pins().empty());
            CHECK(view.handles.empty());
        }
    }

    TEST_CASE("volume_overlay - a flat view is never inside a volume") {
        // The 2D camera stands 10 m in front of the scene, well within this box.
        auto data = box_data();
        data.size.z = 60.0f;
        volume_picture view(volume_of(data));
        view.look_flat();
        view.draw();
        CHECK(count_dashes(strokes_in(view.outlines)) > 0);
        CHECK_FALSE(view.pins().empty());
    }

    TEST_CASE("volume_overlay - edges behind the box are weaker, and so is every volume that is not selected") {
        volume_picture view(volume_of(box_data()));
        // Above the front right corner the eye sees three sides, which nine edges bound.
        view.draw();
        auto strokes = strokes_in(view.outlines);
        CHECK(count_solid(strokes, 255) == 9);
        CHECK(count_solid(strokes, 97) == 3);
        CHECK(count_dashes(strokes) > 50);
        for (const auto &line : strokes) {
            REQUIRE(theme_colour{line.colour.r, line.colour.g, line.colour.b, 255} == view.accent());
        }

        // The same box beside it, not selected: no dashes, no handles, a third as strong.
        view.selected.clear();
        view.primary = {};
        view.draw();
        strokes = strokes_in(view.outlines);
        CHECK(count_solid(strokes, 89) == 9);
        CHECK(count_solid(strokes, 34) == 3);
        CHECK(strokes.size() == 12);
        CHECK(view.pins().empty());
        CHECK(view.handles.empty());

        // Switched off it is weaker still, selected or not.
        view.volumes.front().active = false;
        view.draw();
        for (const auto &line : strokes_in(view.outlines)) {
            CHECK(line.colour.a <= 45);
        }
        view.selected = {CAVE};
        view.primary = CAVE;
        view.draw();
        CHECK(count_solid(strokes_in(view.outlines), 128) == 9);
    }

    TEST_CASE("volume_overlay - of several selected volumes only the primary one has handles") {
        math::transform beside = {};
        beside.position = math::vec3(0.0f, 0.0f, -6.0f);
        volume_picture view(volume_of(box_data()));
        view.volumes.push_back(volume_of(box_data(), beside, HALL));
        view.selected = {CAVE, HALL};
        for (const auto &primary : view.selected) {
            view.primary = primary;
            view.draw();
            const auto strokes = strokes_in(view.outlines);
            CHECK(count_solid(strokes, 255) == 18);
            const auto pins = view.pins();
            CHECK(pins.size() == 4);
            for (const auto &pin : pins) {
                CHECK((pin.origin.z < -3.0f) == (primary == HALL));
            }
            REQUIRE(view.overlay.target.has_value());
            CHECK(view.overlay.target->guid == primary);
            // Both show where their fade ends.
            for (const auto &volume : view.volumes) {
                const bool dashed = std::ranges::any_of(strokes, [&](const stroke &line) {
                    return !line.solid() && std::abs(view.passing(volume.shape, line.from) - 1.0f) < 0.05f;
                });
                CHECK(dashed);
            }
        }
        // A box selection previews its volumes without a primary one.
        view.primary = {};
        view.draw();
        CHECK(view.pins().empty());
        CHECK_FALSE(view.overlay.target.has_value());
    }

    TEST_CASE("volume_overlay - the dashed line runs where the fade ends, rounded at the corners, from any side") {
        renderer::post_process_volume_component data = box_data();
        math::transform pose = {};
        math::vec3 eye = EYE;
        bool flat = false;
        SUBCASE("a box") {
        }
        SUBCASE("a box seen from below") {
            eye = math::vec3(-5.0f, -7.0f, 4.0f);
        }
        SUBCASE("a turned box with uneven scale and an offset") {
            data.offset = math::vec3(0.5f, 0.0f, -0.5f);
            pose.rotation = glm::angleAxis(0.6f, glm::normalize(math::vec3(1.0f, 2.0f, 0.5f)));
            pose.scale = math::vec3(0.75f, 1.5f, 0.5f);
        }
        SUBCASE("a turned box in 2D") {
            pose.rotation = glm::angleAxis(0.35f, math::vec3(0.0f, 0.0f, 1.0f));
            flat = true;
        }
        SUBCASE("a sphere") {
            data = sphere_data();
        }
        SUBCASE("a sphere in 2D") {
            data = sphere_data();
            flat = true;
        }
        volume_picture view(volume_of(data, pose));
        if (flat) {
            view.look_flat();
        } else {
            view.look(eye);
        }
        view.draw();
        const auto &shape = view.volumes.front().shape;
        const auto centre = view.at(shape.centre);
        std::array<usize, 24> sectors = {};
        f32 dashed = 0.0f;
        f32 worst = 0.0f;
        for (const auto &line : strokes_in(view.outlines)) {
            if (line.solid()) {
                continue;
            }
            dashed += line.length();
            // ImGui draws a line half a pixel down and to the right.
            for (const auto &end : {line.from - 0.5f, line.to - 0.5f}) {
                worst = std::max(worst, std::abs(view.passing(shape, end) - 1.0f));
            }
            const auto away = line.from - centre;
            const f32 turn = std::atan2(away.y, away.x) / math::TWO_PI + 0.5f;
            ++sectors[std::min<usize>(static_cast<usize>(turn * 24.0f), 23)];
            CHECK(line.length() <= 4.05f);
        }
        // Closer than two pixels to the true line, and all the way around.
        CHECK(worst < 0.03f);
        CHECK(std::ranges::count(sectors, usize{0}) == 0);
        CHECK(dashed > 100.0f);
    }

    TEST_CASE("volume_overlay - a volume without a fade has no dashed line and keeps a fade handle on its edge") {
        auto data = box_data();
        data.fadeDistance = 0.0f;
        volume_picture view(volume_of(data));
        view.draw();
        const auto strokes = strokes_in(view.outlines);
        CHECK(strokes.size() == 12);
        CHECK(count_dashes(strokes) == 0);
        const auto fade = view.require_pin(volume_control::FADE);
        CHECK(fade.value == 0.0f);
        CHECK(testing::approx_equal(fade.screen, fade.foot, 0.01f));
        CHECK(glm::length(fade.direction) == doctest::Approx(1.0f));
    }

    TEST_CASE("volume_overlay - a sphere shows its silhouette and three rings around the world's axes") {
        volume_picture view(volume_of(sphere_data()));
        const auto &shape = view.volumes.front().shape;
        for (const auto &eye : {EYE, math::vec3(-3.0f, 6.0f, 5.0f)}) {
            view.look(eye);
            view.draw();
            const auto strokes = strokes_in(view.outlines);
            CHECK(count_solid(strokes, 255) == 96);
            CHECK(count_solid(strokes, 140) + count_solid(strokes, 41) == 3 * 64);
            CHECK(count_solid(strokes, 41) > 64);
            for (const auto &line : strokes) {
                if (line.solid() && line.colour.a == 255) {
                    CHECK(std::abs(view.passing(shape, line.from)) < 0.01f);
                }
            }
            // Two rings meet at each end of each world axis, and each ends a line there and starts the next. The end on
            // the eye's side is in front, its opposite behind.
            for (i32 index = 0; index < 6; ++index) {
                CAPTURE(index);
                math::vec3 end(0.0f);
                end[index / 2] = index % 2 == 0 ? shape.radius : -shape.radius;
                const auto place = view.at(end);
                usize touching = 0;
                usize front = 0;
                for (const auto &line : strokes) {
                    if (line.solid() && line.colour.a != 255 &&
                        std::min(glm::distance(line.from, place), glm::distance(line.to, place)) < 0.1f) {
                        ++touching;
                        front += line.colour.a == 140 ? 1u : 0u;
                    }
                }
                CHECK(touching == 4);
                CHECK(front == (glm::dot(end, eye) > shape.radius * shape.radius ? 4 : 0));
            }
        }
        view.look_flat();
        view.draw();
        const auto strokes = strokes_in(view.outlines);
        CHECK(count_solid(strokes, 255) == 96);
        CHECK(count_solid(strokes, 140) + count_solid(strokes, 41) == 0);
    }

    TEST_CASE("volume_overlay - a sphere's radius pin stands at its right and the fade dot at its upper left") {
        volume_picture view(volume_of(sphere_data()));
        const auto &shape = view.volumes.front().shape;
        SUBCASE("in 3D") {
        }
        SUBCASE("in 2D") {
            view.look_flat();
        }
        view.draw();
        REQUIRE(view.pins().size() == 2);
        const auto centre = view.at(shape.centre);
        const auto radius = view.require_pin(volume_control::RADIUS);
        CHECK(radius.value == 1.5f);
        CHECK(radius.foot.x > centre.x + 50.0f);
        CHECK(std::abs(radius.foot.y - centre.y) < 0.5f);
        CHECK(std::abs(view.passing(shape, radius.foot)) < 0.01f);
        CHECK(testing::approx_equal(radius.screen, radius.foot + math::vec2(PIN_LENGTH, 0.0f), 0.5f));
        const auto fade = view.require_pin(volume_control::FADE);
        CHECK(fade.value == 1.0f);
        CHECK(fade.screen.x < fade.foot.x);
        CHECK(fade.screen.y < fade.foot.y);
        CHECK(centre.x - fade.screen.x == doctest::Approx(centre.y - fade.screen.y).epsilon(0.01));
        CHECK(std::abs(view.passing(shape, fade.foot)) < 0.01f);
        CHECK(std::abs(view.passing(shape, fade.screen) - 1.0f) < 0.01f);
    }

    TEST_CASE("volume_overlay - a box in 2D has no pin for the depth it cannot show") {
        volume_picture view(volume_of(box_data()));
        view.look_flat();
        view.draw();
        CHECK(view.pins().size() == 3);
        CHECK(view.pin(volume_control::WIDTH).has_value());
        CHECK(view.pin(volume_control::HEIGHT).has_value());
        CHECK_FALSE(view.pin(volume_control::DEPTH).has_value());
        CHECK(view.pin(volume_control::FADE).has_value());
    }

    TEST_CASE("volume_overlay - a mirrored or flattened axis moves or drops its own pin") {
        math::transform pose = {};
        SUBCASE("mirrored and uneven") {
            pose.scale = math::vec3(-2.0f, 1.0f, 0.5f);
            volume_picture view(volume_of(box_data(), pose));
            view.look(EYE * 1.5f);
            view.draw();
            // The side to the camera's right is the volume's own left one.
            const auto width = view.require_pin(volume_control::WIDTH);
            CHECK(width.side == -1);
            CONJURE_CHECK_APPROX(width.direction, math::vec3(1.0f, 0.0f, 0.0f));
            CHECK(width.scale == doctest::Approx(2.0f));
            CHECK(width.value == 4.0f);
            CHECK(testing::approx_equal(width.foot, view.at(math::vec3(4.0f, 0.0f, 0.0f)), 0.05f));
            const auto depth = view.require_pin(volume_control::DEPTH);
            CHECK(depth.side == 1);
            CHECK(depth.scale == doctest::Approx(0.5f));
            CHECK(testing::approx_equal(depth.foot, view.at(math::vec3(0.0f, 0.0f, 0.75f)), 0.05f));
        }
        SUBCASE("flattened") {
            pose.scale = math::vec3(1.0f, 0.0f, 1.0f);
            volume_picture view(volume_of(box_data(), pose));
            view.draw();
            CHECK(view.pin(volume_control::WIDTH).has_value());
            CHECK_FALSE(view.pin(volume_control::HEIGHT).has_value());
            CHECK(view.pin(volume_control::DEPTH).has_value());
        }
    }

    TEST_CASE("volume_overlay - pins and their feet are solid, the fade dot is hollow, and the pointed one is white") {
        volume_picture view(volume_of(box_data()));
        std::optional<volume_control> hot = {};
        SUBCASE("none pointed at") {
        }
        SUBCASE("a side") {
            hot = volume_control::WIDTH;
        }
        SUBCASE("the fade") {
            hot = volume_control::FADE;
        }
        view.draw(hot);
        const auto raster = kit_test::rasterise_last_frame(view.frame);
        const theme_colour white{255, 255, 255, 255};
        const auto strokes = strokes_in(view.handles);
        REQUIRE_FALSE(strokes.empty());
        // The first wide line is a stem's border; with the fade lit the outline's own white lines come before it.
        const auto stem = std::ranges::find_if(strokes, [](const stroke &line) {
            return line.core > 2.0f;
        });
        REQUIRE(stem != strokes.end());
        const auto border = stem->colour;
        const auto pins = view.pins();
        REQUIRE(pins.size() == 4);
        for (const auto &pin : pins) {
            CAPTURE(static_cast<u32>(pin.control));
            const auto ink = hot == pin.control ? white : view.accent();
            // Dots lie on whole pixels. The stem runs into this one from the foot, so look at the half past it.
            const auto centre = glm::round(pin.screen - 6.0f) + 6.0f;
            const auto along = glm::normalize(pin.screen - pin.foot);
            const auto middle = [](const math::vec2 &offset) {
                return glm::length(offset) < 2.0f;
            };
            const auto dot = [along](const math::vec2 &offset) {
                return glm::length(offset) < 5.6f && glm::dot(offset, along) > 0.0f;
            };
            const auto besideStem = [along](const math::vec2 &offset) {
                return glm::length(offset) < 10.0f && std::abs(offset.x * along.y - offset.y * along.x) > 2.0f;
            };
            if (pin.control == volume_control::FADE) {
                CHECK(pixels_of(raster, border, centre, middle) >= 8);
                CHECK(pixels_of(raster, ink, centre, middle) == 0);
                CHECK(pixels_of(raster, ink, centre, dot) > 0);
                CHECK(pin.square[0] == pin.square[2]);
                continue;
            }
            CHECK(pixels_of(raster, ink, centre, middle) >= 8);
            CHECK(pixels_of(raster, border, centre, dot) > 0);
            CHECK(pixels_of(raster, ink, pin.foot, besideStem) >= 3);
        }
    }

    TEST_CASE("volume_overlay - a pin's border is the theme's accent, only darker") {
        volume_picture view(volume_of(box_data()));
        for (const auto name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            view.frame.kit().apply_theme(kit_test::builtin(name));
            view.draw();
            const auto strokes = strokes_in(view.handles);
            REQUIRE_FALSE(strokes.empty());
            // The stem is painted twice: wide in the border's colour, then narrow in the accent.
            const auto border = strokes.front().colour;
            CHECK(strokes.front().core == doctest::Approx(3.0f).epsilon(0.001));
            CHECK(border.a == 255);
            const auto accent = hsv_of(view.accent());
            const auto dark = hsv_of(border);
            CHECK(dark.v < accent.v * 0.5f);
            CHECK(dark.v > accent.v * 0.3f);
            CHECK(dark.s >= accent.s - 0.03f);
            if (accent.s > 0.1f) {
                const f32 turn = std::abs(dark.h - accent.h);
                CHECK(std::min(turn, 1.0f - turn) < 0.03f);
            }
        }
    }

    TEST_CASE("volume_overlay - pointing at a pin lights its side alone, pointing at the fade its line") {
        volume_picture view(volume_of(box_data()));
        const math::vec3 half = box_data().size * 0.5f;
        const auto accent = view.accent();
        const auto lit_area = [&] {
            kit::rect area{math::vec2(ANYWHERE), math::vec2(-ANYWHERE)};
            for (const auto &vertex : view.handles) {
                if (colour_of(vertex.col) == theme_colour{accent.r, accent.g, accent.b, 45}) {
                    area.min = glm::min(area.min, place_of(vertex));
                    area.max = glm::max(area.max, place_of(vertex));
                }
            }
            return area;
        };
        view.draw();
        CHECK(lit_area().empty());
        for (const auto control : {volume_control::WIDTH, volume_control::HEIGHT, volume_control::DEPTH}) {
            CAPTURE(static_cast<u32>(control));
            view.draw(control);
            const auto axis = static_cast<glm::length_t>(control);
            math::vec2 low(ANYWHERE);
            math::vec2 high(-ANYWHERE);
            for (u32 corner = 0; corner < 4; ++corner) {
                math::vec3 place(0.0f);
                place[axis] = half[axis];
                place[(axis + 1) % 3] = (corner & 1u) != 0 ? half[(axis + 1) % 3] : -half[(axis + 1) % 3];
                place[(axis + 2) % 3] = (corner & 2u) != 0 ? half[(axis + 2) % 3] : -half[(axis + 2) % 3];
                low = glm::min(low, view.at(place));
                high = glm::max(high, view.at(place));
            }
            const auto area = lit_area();
            CHECK(testing::approx_equal(area.min, low, 3.0f));
            CHECK(testing::approx_equal(area.max, high, 3.0f));
        }
        view.draw(volume_control::FADE);
        CHECK(lit_area().empty());
        usize white = 0;
        for (const auto &line : strokes_in(view.handles)) {
            // The stem of the dot is white too, but wider.
            if (line.colour == theme_colour{255, 255, 255, 255} && line.core < 0.55f) {
                ++white;
                CHECK(std::abs(view.passing(view.volumes.front().shape, line.from) - 1.0f) < 0.03f);
            }
        }
        CHECK(white == 96);
    }

    TEST_CASE("volume_overlay - a held handle stays on its side while the camera moves around") {
        volume_picture view(volume_of(box_data()));
        view.draw();
        const math::vec3 across(-EYE.x, EYE.y, EYE.z);
        for (const auto control : {volume_control::WIDTH, volume_control::FADE}) {
            CAPTURE(static_cast<u32>(control));
            view.held.reset();
            view.look(EYE);
            view.draw();
            const auto grip = view.require_pin(control);
            view.look(across);
            view.draw();
            // Nobody holds it, so it changes sides with the camera.
            CHECK(view.require_pin(control).side != grip.side);
            view.held = grip;
            view.draw();
            const auto kept = view.require_pin(control);
            CHECK(kept.side == grip.side);
            CONJURE_CHECK_APPROX(kept.direction, grip.direction);
            CONJURE_CHECK_APPROX(kept.origin, grip.origin);
        }
    }

    TEST_CASE("volume_overlay - a volume at the eye or past the picture's edge stays inside the picture") {
        volume_picture view(volume_of(box_data()));
        const std::array<std::pair<math::vec3, math::vec3>, 5> places = {{
          {{2.05f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}},
          {{2.4f, 0.3f, 1.8f}, {-1.0f, 0.2f, 0.0f}},
          {{0.0f, 1.2f, 3.0f}, {3.0f, 1.0f, -1.0f}},
          {{0.0f, 0.0f, 4.0f}, {4.0f, 0.0f, 0.0f}},
          {{0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 8.0f}},
        }};
        for (const auto &[eye, target] : places) {
            CAPTURE(eye);
            view.look(eye, target);
            view.draw();
            for (const auto &line : strokes_in(view.outlines)) {
                for (const auto &end : {line.from, line.to}) {
                    REQUIRE(std::isfinite(end.x + end.y));
                    CHECK(end.x >= -2.0f);
                    CHECK(end.x <= DISPLAY.x + 2.0f);
                    CHECK(end.y >= -2.0f);
                    CHECK(end.y <= DISPLAY.y + 2.0f);
                }
            }
            for (const auto &pin : view.pins()) {
                CHECK(view.picture.contains(pin.screen));
            }
        }
        // The last look is away from it.
        CHECK(view.outlines.empty());
        CHECK(view.pins().empty());
    }

    TEST_CASE("volume_overlay - each change of the picture shows at once") {
        math::transform beside = {};
        beside.position = math::vec3(0.0f, 0.0f, -6.0f);
        volume_picture view(volume_of(box_data()));
        view.volumes.push_back(volume_of(box_data(), beside, HALL));
        view.selected = {CAVE, HALL};
        view.draw();
        const auto before = view.outlines;
        const auto places = [](const std::vector<ImDrawVert> &vertices) {
            math::vec2 sum(0.0f);
            u64 strength = 0;
            for (const auto &vertex : vertices) {
                sum += place_of(vertex);
                strength += colour_of(vertex.col).a;
            }
            return std::pair(sum, strength);
        };
        SUBCASE("nothing") {
            view.draw();
            CHECK(places(view.outlines) == places(before));
        }
        SUBCASE("the camera") {
            view.look(EYE * 1.01f);
            view.draw();
            CHECK(places(view.outlines) != places(before));
        }
        SUBCASE("the shape") {
            view.volumes.front().shape.halfSize.y = 1.25f;
            view.draw();
            CHECK(places(view.outlines) != places(before));
        }
        SUBCASE("the selection") {
            view.selected = {CAVE};
            view.draw();
            CHECK(places(view.outlines) != places(before));
        }
        SUBCASE("the primary volume") {
            view.primary = HALL;
            view.draw();
            CHECK(view.require_pin(volume_control::WIDTH).origin.z == -6.0f);
        }
    }
}

#endif
