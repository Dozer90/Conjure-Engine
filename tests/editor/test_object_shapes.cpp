#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "editor/core/object_shapes.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/json/document.h"
    #include "conjure/core/uuid.h"
    #include "conjure/ecs/world.h"
    #include "conjure/renderer/components.h"
    #include "conjure/scene/scene.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// editor/core/object_shapes.h: what a light reaches and a camera sees as world-space lines: a directional light's
// arrow of one size on the screen, a point light's sphere, a spot light's two cones, and a camera's view, the last two
// whole when they are selected and only their near end otherwise. How the Scene view paints them, which it leaves out,
// and that the Icons switch hides them: tests/editor/ui/panels/test_viewport_panel.cpp.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr f32 TOLERANCE = 1.0e-3f;

    struct recorded_line {
        math::vec3 from = math::vec3(0.0f);
        math::vec3 to = math::vec3(0.0f);
        overlay_mark mark = overlay_mark::OBJECT;
        bool fades = false;
    };

    /// <summary>
    /// Keeps every line it is handed, up to its limit, for a view in which a pixel is 'pixel' metres.
    /// </summary>
    class shape_sink final : public overlay_line_sink {
        private:
            std::vector<recorded_line> mLines = {};
            f32 mPixel = 0.01f;
            usize mLimit = std::numeric_limits<usize>::max();
            bool mBlind = false;

        public:
            shape_sink() = default;

            explicit shape_sink(f32 pixel, usize limit = std::numeric_limits<usize>::max()) :
                mPixel(pixel),
                mLimit(limit) {}

            ~shape_sink() override = default;

        public:
            [[nodiscard]] bool line(const math::vec3 &from, const math::vec3 &to, overlay_mark mark) override {
                return keep({from, to, mark, false});
            }

            [[nodiscard]] bool fading_line(
              const math::vec3 &from,
              const math::vec3 &to,
              overlay_mark mark
            ) override {
                return keep({from, to, mark, true});
            }

            [[nodiscard]] f32 pixel_size(const math::vec3 &point) const override {
                (void) point;
                return mPixel;
            }

            [[nodiscard]] bool sees(const math::aabb &bounds) const override {
                CHECK(bounds.is_valid());
                return !mBlind;
            }

            void look_away() noexcept {
                mBlind = true;
            }

            [[nodiscard]] const std::vector<recorded_line> &lines() const noexcept {
                return mLines;
            }

            [[nodiscard]] math::aabb extent(overlay_mark mark) const noexcept {
                math::aabb box = {};
                for (const recorded_line &line : mLines) {
                    if (line.mark == mark) {
                        box.expand(line.from);
                        box.expand(line.to);
                    }
                }
                return box;
            }

            [[nodiscard]] usize fading() const noexcept {
                return static_cast<usize>(std::ranges::count_if(mLines, &recorded_line::fades));
            }

        private:
            [[nodiscard]] bool keep(const recorded_line &line) {
                if (mLines.size() >= mLimit) {
                    return false;
                }
                mLines.push_back(line);
                return true;
            }
    };

    [[nodiscard]] bool near(const math::vec3 &actual, const math::vec3 &expected) noexcept {
        return glm::length(actual - expected) <= TOLERANCE * std::max(1.0f, glm::length(expected));
    }

    [[nodiscard]] bool near(f32 actual, f32 expected) noexcept {
        return std::abs(actual - expected) <= TOLERANCE * std::max(1.0f, std::abs(expected));
    }

    [[nodiscard]] bool near(const math::aabb &actual, const math::vec3 &min, const math::vec3 &max) noexcept {
        return actual.is_valid() && near(actual.min, min) && near(actual.max, max);
    }

    [[nodiscard]] object_shape view_shape(f32 nearPlane, f32 farPlane) {
        object_shape shape = {};
        shape.kind = object_shape_kind::FRUSTUM;
        shape.nearPlane = nearPlane;
        shape.farPlane = farPlane;
        shape.height = 1.0f;
        return shape;
    }
}

TEST_SUITE("editor/object_shapes") {

    TEST_CASE("object_shapes - a directional light's one arrow points where it shines, one size on the screen") {
        object_shape shape = {};
        shape.position = math::vec3(1.0f, 2.0f, 3.0f);
        shape.forward = math::vec3(0.0f, -1.0f, 0.0f);
        for (const f32 pixel : {0.01f, 0.1f}) {
            CAPTURE(pixel);
            shape_sink sink(pixel);
            CHECK(emit_object_shape(shape, 1.0f, false, sink));
            const math::aabb box = sink.extent(overlay_mark::OBJECT);
            CHECK(near(box.max.y, 2.0f));
            CHECK(near(box.min.y, 2.0f - LIGHT_ARROW_LENGTH * pixel));
            // A shaft from the light itself and the four lines of the head, all ending at the tip.
            const math::vec3 tip = shape.position + shape.forward * (LIGHT_ARROW_LENGTH * pixel);
            REQUIRE(sink.lines().size() == 5);
            CHECK(sink.lines().front().from == shape.position);
            for (const recorded_line &line : sink.lines()) {
                CHECK(near(line.to, tip));
                CHECK(std::abs(line.from.x - 1.0f) < LIGHT_ARROW_LENGTH * pixel * 0.1f);
            }
            CHECK(box.max.x > 1.0f);
            CHECK(box.max.z > 3.0f);
        }
    }

    TEST_CASE("object_shapes - a point light's circles lie on its range, few of them far away") {
        object_shape shape = {};
        shape.kind = object_shape_kind::SPHERE;
        shape.position = math::vec3(-2.0f, 0.0f, 4.0f);
        shape.range = 3.0f;
        shape_sink close(0.001f);
        CHECK(emit_object_shape(shape, 1.0f, false, close));
        for (const recorded_line &line : close.lines()) {
            CHECK(near(glm::length(line.from - shape.position), 3.0f));
            CHECK(near(glm::length(line.to - shape.position), 3.0f));
        }
        CHECK(near(close.extent(overlay_mark::OBJECT), shape.position - 3.0f, shape.position + 3.0f));
        shape_sink distant(1.0f);
        CHECK(emit_object_shape(shape, 1.0f, false, distant));
        CHECK(distant.lines().size() < close.lines().size() / 4);
        CHECK(distant.lines().size() >= 24);
    }

    TEST_CASE("object_shapes - a selected point light shows its inner range inside its range") {
        object_shape shape = {};
        shape.kind = object_shape_kind::SPHERE;
        shape.position = math::vec3(-2.0f, 0.0f, 4.0f);
        shape.range = 3.0f;
        shape.innerRange = 1.25f;
        shape_sink sink(0.001f);
        CHECK(emit_object_shape(shape, 1.0f, true, sink));
        CHECK(near(sink.extent(overlay_mark::OBJECT), shape.position - 3.0f, shape.position + 3.0f));
        CHECK(near(sink.extent(overlay_mark::OBJECT_INNER), shape.position - 1.25f, shape.position + 1.25f));
        shape_sink other(0.001f);
        CHECK(emit_object_shape(shape, 1.0f, false, other));
        CHECK_FALSE(other.extent(overlay_mark::OBJECT_INNER).is_valid());
        // None without one, and none on or past the range, where the light ends.
        for (const f32 inner : {0.0f, 3.0f, 5.0f}) {
            CAPTURE(inner);
            shape.innerRange = inner;
            shape_sink one(0.001f);
            CHECK(emit_object_shape(shape, 1.0f, true, one));
            CHECK_FALSE(one.extent(overlay_mark::OBJECT_INNER).is_valid());
        }
    }

    TEST_CASE("object_shapes - a selected spot light shows its outer cone and, apart from it, its inner one") {
        object_shape shape = {};
        shape.kind = object_shape_kind::CONE;
        shape.forward = math::vec3(0.0f, 0.0f, -1.0f);
        shape.range = 10.0f;
        shape.innerRadians = 0.3f;
        shape.outerRadians = 0.6f;
        shape_sink sink(0.001f);
        CHECK(emit_object_shape(shape, 1.0f, true, sink));
        CHECK(sink.fading() == 0);
        const math::aabb outer = sink.extent(overlay_mark::OBJECT);
        const math::aabb inner = sink.extent(overlay_mark::OBJECT_INNER);
        CHECK(near(outer.max.x, 10.0f * std::sin(0.6f)));
        CHECK(near(inner.max.x, 10.0f * std::sin(0.3f)));
        CHECK(near(inner.min.z, -10.0f * std::cos(0.3f)));
        // The light ends at its range along the axis too, past the outer cone's rim.
        CHECK(near(outer.min.z, -10.0f));
        for (const recorded_line &line : sink.lines()) {
            CHECK(glm::length(line.from) <= 10.0f + TOLERANCE * 10.0f);
            CHECK(glm::length(line.to) <= 10.0f + TOLERANCE * 10.0f);
        }
        // The two arcs of its end cross the axis: past the rim they reach as far to one side as to the other.
        math::aabb end = {};
        for (const recorded_line &line : sink.lines()) {
            if (line.to.z < -10.0f * std::cos(0.6f) - 0.1f) {
                end.expand(line.to);
            }
        }
        REQUIRE(end.is_valid());
        CHECK(end.max.x > 4.0f);
        CHECK(near(end.min.x, -end.max.x));
        CHECK(near(end.min.y, -end.max.y));
        SUBCASE("a distant one, drawn with few lines, still ends at its range") {
            shape_sink distant(2.0f);
            CHECK(emit_object_shape(shape, 1.0f, true, distant));
            CHECK(distant.lines().size() < sink.lines().size() / 2);
            CHECK(near(distant.extent(overlay_mark::OBJECT).min.z, -10.0f));
        }
        SUBCASE("an inner cone as wide as the outer one is not drawn twice") {
            shape.innerRadians = 0.6f;
            shape_sink one(0.001f);
            CHECK(emit_object_shape(shape, 1.0f, true, one));
            CHECK_FALSE(one.extent(overlay_mark::OBJECT_INNER).is_valid());
            CHECK(one.extent(overlay_mark::OBJECT).is_valid());
        }
    }

    TEST_CASE("object_shapes - another spot light shows its cones' edges, which fade between 0.5 m and 1 m") {
        object_shape shape = {};
        shape.kind = object_shape_kind::CONE;
        shape.forward = math::vec3(0.0f, 0.0f, -1.0f);
        shape.range = 10.0f;
        shape.innerRadians = 0.3f;
        shape.outerRadians = 0.6f;
        shape_sink sink = {};
        CHECK(emit_object_shape(shape, 1.0f, false, sink));
        // Four edges a cone, each in two pieces, and nothing at the far end.
        CHECK(sink.lines().size() == 16);
        CHECK(sink.fading() == 8);
        for (const recorded_line &line : sink.lines()) {
            CHECK(near(glm::length(line.from), line.fades ? 0.5f : 0.0f));
            CHECK(near(glm::length(line.to), line.fades ? 1.0f : 0.5f));
            const f32 radians = line.mark == overlay_mark::OBJECT_INNER ? 0.3f : 0.6f;
            CHECK(near(-line.to.z / glm::length(line.to), std::cos(radians)));
        }
        SUBCASE("one that reaches less than a metre is whole and doesn't fade") {
            shape.range = 0.9f;
            shape_sink whole = {};
            CHECK(emit_object_shape(shape, 1.0f, false, whole));
            CHECK(whole.fading() == 0);
            CHECK(near(whole.extent(overlay_mark::OBJECT).min.z, -0.9f));
        }
        SUBCASE("one that reaches exactly a metre ends where its edges do") {
            shape.range = 1.0f;
            shape_sink exact = {};
            CHECK(emit_object_shape(shape, 1.0f, false, exact));
            CHECK(exact.fading() == 8);
        }
    }

    TEST_CASE("object_shapes - a selected camera shows its whole view, which ends at one distance everywhere") {
        // One metre high at one metre away, twice as wide.
        object_shape shape = view_shape(0.5f, 20.0f);
        SUBCASE("at the origin") {}
        SUBCASE("moved and turned") {
            shape.position = math::vec3(3.0f, 4.0f, 5.0f);
            shape.forward = math::vec3(0.0f, 1.0f, 0.0f);
            shape.up = math::vec3(1.0f, 0.0f, 0.0f);
        }
        shape_sink sink = {};
        CHECK(emit_object_shape(shape, 2.0f, true, sink));
        CHECK(sink.fading() == 0);
        const math::vec3 right = glm::cross(shape.forward, shape.up);
        // Right, up, and ahead of the camera.
        const auto seen = [&](const math::vec3 &point) {
            const math::vec3 offset = point - shape.position;
            return math::vec3(glm::dot(offset, right), glm::dot(offset, shape.up), glm::dot(offset, shape.forward));
        };
        usize ends = 0;
        std::array<usize, 4> corners = {};
        math::aabb box = {};
        for (const recorded_line &line : sink.lines()) {
            for (const math::vec3 &point : {seen(line.from), seen(line.to)}) {
                CAPTURE(point.x);
                CAPTURE(point.y);
                CAPTURE(point.z);
                box.expand(point);
                CHECK(std::abs(point.x) <= point.z + TOLERANCE * 20.0f);
                CHECK(std::abs(point.y) <= point.z * 0.5f + TOLERANCE * 20.0f);
                if (near(point.z, 0.5f)) {
                    continue;
                }
                ++ends;
                CHECK(near(glm::length(point), 20.0f));
                for (usize corner = 0; corner < corners.size(); ++corner) {
                    const math::vec2 side(corner % 2 == 0 ? -1.0f : 1.0f, corner < 2 ? -0.5f : 0.5f);
                    if (near(point, glm::normalize(math::vec3(side, 1.0f)) * 20.0f)) {
                        ++corners[corner];
                    }
                }
            }
        }
        CHECK(ends > 8);
        // An edge and two arcs meet in every far corner.
        for (const usize lines : corners) {
            CHECK(lines == 3);
        }
        // The arcs over the middle reach the full distance straight ahead, and the sides bulge past the corners.
        const f32 wide = 20.0f * std::sin(std::atan(1.0f));
        const f32 high = 20.0f * std::sin(std::atan(0.5f));
        CHECK(near(box, {-wide, -high, 0.5f}, {wide, high, 20.0f}));
    }

    TEST_CASE("object_shapes - a very wide camera with a short reach never ends before its near plane") {
        // The near plane's corners are 2.7 m away, further than the camera's Far of 1 m.
        object_shape shape = view_shape(0.9f, 1.0f);
        shape.height = 4.0f;
        shape_sink sink = {};
        CHECK(emit_object_shape(shape, 1.0f, true, sink));
        CHECK(near(sink.extent(overlay_mark::OBJECT).max.z, -0.9f));
        CHECK(near(sink.extent(overlay_mark::OBJECT).min.z, -2.7f));
    }

    TEST_CASE("object_shapes - another camera shows its near plane and edges that fade between 1 m and 1.5 m") {
        shape_sink sink = {};
        CHECK(emit_object_shape(view_shape(0.5f, 20.0f), 1.0f, false, sink));
        CHECK(sink.lines().size() == 12);
        CHECK(sink.fading() == 4);
        for (const recorded_line &line : sink.lines()) {
            CHECK(near(line.from.z, line.fades ? -1.5f : -0.5f));
            const bool front = near(line.to.z, -0.5f);
            CHECK((front || near(line.to.z, line.fades ? -2.0f : -1.5f)));
        }
        SUBCASE("a view shorter than 1.5 m is whole and doesn't fade") {
            shape_sink whole = {};
            CHECK(emit_object_shape(view_shape(0.5f, 1.9f), 1.0f, false, whole));
            CHECK(whole.fading() == 0);
            CHECK(near(whole.extent(overlay_mark::OBJECT).min.z, -1.9f));
        }
        SUBCASE("one of exactly 1.5 m ends where its edges do") {
            shape_sink exact = {};
            CHECK(emit_object_shape(view_shape(0.5f, 2.0f), 1.0f, false, exact));
            CHECK(exact.fading() == 4);
            CHECK(near(exact.extent(overlay_mark::OBJECT).min.z, -2.0f));
        }
    }

    TEST_CASE("object_shapes - an orthographic camera's view is as high at both ends") {
        object_shape shape = view_shape(0.0f, 8.0f);
        shape.kind = object_shape_kind::BOX;
        shape.height = 6.0f;
        shape_sink sink = {};
        CHECK(emit_object_shape(shape, 1.5f, true, sink));
        CHECK(sink.lines().size() == 12);
        CHECK(near(sink.extent(overlay_mark::OBJECT), {-4.5f, -3.0f, -8.0f}, {4.5f, 3.0f, 0.0f}));
        shape_sink none = {};
        CHECK(emit_object_shape(shape, 0.0f, true, none));
        CHECK(none.lines().empty());
    }

    TEST_CASE("object_shapes - what the view can't show costs no line, and a full sink says so") {
        object_shape shape = view_shape(0.5f, 20.0f);
        shape.range = 5.0f;
        shape.innerRange = 2.0f;
        shape.innerRadians = 0.2f;
        shape.outerRadians = 0.5f;
        for (const object_shape_kind kind : {
          object_shape_kind::DIRECTION, object_shape_kind::SPHERE, object_shape_kind::CONE,
          object_shape_kind::FRUSTUM, object_shape_kind::BOX
        }) {
            CAPTURE(static_cast<u32>(kind));
            shape.kind = kind;
            for (const bool selected : {false, true}) {
                CAPTURE(selected);
                shape_sink away = {};
                away.look_away();
                CHECK(emit_object_shape(shape, 1.0f, selected, away));
                CHECK(away.lines().empty());
                shape_sink all = {};
                REQUIRE(emit_object_shape(shape, 1.0f, selected, all));
                CHECK_FALSE(all.lines().empty());
                for (usize limit = 0; limit < all.lines().size(); ++limit) {
                    CAPTURE(limit);
                    shape_sink full(0.01f, limit);
                    CHECK_FALSE(emit_object_shape(shape, 1.0f, selected, full));
                    CHECK(full.lines().size() == limit);
                }
            }
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("object_shapes - an entity's shape follows its component and its pose, not its scale") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        const auto shape_of = [&] {
            scene::scene &scene = editor.scene();
            const ecs::entity entity = scene.find_guid(*core::uuid::parse(guid));
            REQUIRE(scene.world().is_alive(entity));
            const math::mat4 pose = glm::translate(math::mat4(1.0f), math::vec3(1.0f, 2.0f, 3.0f)) *
              glm::mat4_cast(glm::angleAxis(math::HALF_PI, math::vec3(1.0f, 0.0f, 0.0f))) *
              glm::scale(math::mat4(1.0f), math::vec3(4.0f));
            return object_shape_of(
              scene.world(), entity, scene.world().mask_of(entity), overlay_pick_components(scene), pose
            );
        };
        const auto add = [&](std::string_view type, const core::json::document &value) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}, {"value", value}}));
        };
        CHECK_FALSE(shape_of().has_value());

        SUBCASE("a directional light shines along its own down") {
            add("light", core::json::object({{"lightData", core::json::object({{"type", "DIRECTIONAL"}})}}));
            const std::optional<object_shape> shape = shape_of();
            REQUIRE(shape.has_value());
            CHECK(shape->kind == object_shape_kind::DIRECTION);
            CHECK(near(shape->position, math::vec3(1.0f, 2.0f, 3.0f)));
            CHECK(near(shape->forward, math::vec3(0.0f, 0.0f, -1.0f)));
            CHECK(shape->tint == std::optional(math::vec3(1.0f)));
        }
        SUBCASE("a point light's range is in metres, whatever the scale") {
            add("light", core::json::object({
              {"lightData", core::json::object({{"type", "POINT"}, {"range", 7.0f}, {"innerRange", 2.0f}})},
            }));
            const std::optional<object_shape> shape = shape_of();
            REQUIRE(shape.has_value());
            CHECK(shape->kind == object_shape_kind::SPHERE);
            CHECK(shape->range == 7.0f);
            CHECK(shape->innerRange == 2.0f);
        }
        SUBCASE("a spot light's cones") {
            add("light", core::json::object({{"lightData", core::json::object({
              {"type", "SPOT"}, {"range", 7.0f}, {"innerConeRadians", 0.25f}, {"outerConeRadians", 0.5f},
            })}}));
            const std::optional<object_shape> shape = shape_of();
            REQUIRE(shape.has_value());
            CHECK(shape->kind == object_shape_kind::CONE);
            CHECK(shape->innerRadians == 0.25f);
            CHECK(shape->outerRadians == 0.5f);
        }
        SUBCASE("a spot light never opens further than to its sides") {
            add("light", core::json::object({
              {"lightData", core::json::object({{"type", "SPOT"}, {"range", 7.0f}})},
            }));
            // A script or an old file can hold more than the Inspector takes; the renderer stops at the sides too.
            scene::scene &scene = editor.scene();
            const ecs::entity entity = scene.find_guid(*core::uuid::parse(guid));
            CONJURE_REQUIRE_NOT_NULL(scene.world().get<renderer::light_component>(entity))
              .lightData.outerConeRadians = 2.5f;
            const std::optional<object_shape> shape = shape_of();
            REQUIRE(shape.has_value());
            CHECK(shape->outerRadians == math::HALF_PI);
        }
        SUBCASE("a point light without a range has none") {
            add("light", core::json::object({
              {"lightData", core::json::object({{"type", "POINT"}, {"range", 0.0f}})},
            }));
            CHECK_FALSE(shape_of().has_value());
        }
        SUBCASE("a camera looks along its own back") {
            add("camera", core::json::object({{"cameraData", core::json::object({
              {"nearPlane", 0.5f}, {"farPlane", 30.0f}, {"verticalFovRadians", math::HALF_PI},
            })}}));
            const std::optional<object_shape> shape = shape_of();
            REQUIRE(shape.has_value());
            CHECK(shape->kind == object_shape_kind::FRUSTUM);
            CHECK(near(shape->forward, math::vec3(0.0f, 1.0f, 0.0f)));
            CHECK(near(shape->up, math::vec3(0.0f, 0.0f, 1.0f)));
            CHECK(shape->nearPlane == 0.5f);
            CHECK(shape->farPlane == 30.0f);
            CHECK(near(shape->height, 2.0f));
        }
        SUBCASE("an orthographic camera's view is as high as the camera says") {
            add("camera", core::json::object({{"cameraData", core::json::object({
              {"projection", "ORTHOGRAPHIC"}, {"orthographicHeight", 6.0f},
            })}}));
            const std::optional<object_shape> shape = shape_of();
            REQUIRE(shape.has_value());
            CHECK(shape->kind == object_shape_kind::BOX);
            CHECK(shape->height == 6.0f);
        }
        SUBCASE("a camera whose far plane is not past its near one has none") {
            add("camera", core::json::object({{"cameraData", core::json::object({
              {"nearPlane", 5.0f}, {"farPlane", 5.0f},
            })}}));
            CHECK_FALSE(shape_of().has_value());
        }
    }
#endif
}
