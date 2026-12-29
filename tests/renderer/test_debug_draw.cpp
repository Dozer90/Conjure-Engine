#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"

#include "renderer/debug_font.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/limits.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <cmath>
#include <functional>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// debug_draw.h (docs/design/02_renderer.md 3.10): line vertices packed as the GPU consumes them,
// shape helpers with known vertex counts, the per-list cap, and the facade with timed entries. Debug text
// (wave 3 GAP-CSHARP 2.5): stroke glyphs expanded against the view of each append, centred, a constant
// height on screen, timed labels that follow the camera, and the byte limits with their counters.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {
    constexpr math::vec4 RED = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);

    [[nodiscard]] math::aabb unit_box() {
        math::aabb box = {};
        box.min = math::vec3(-1.0f);
        box.max = math::vec3(1.0f);
        return box;
    }

    constexpr f32 ORTHOGRAPHIC_HEIGHT = 10.0f;

    /// <summary>
    /// A perspective camera (60 degrees) at 'eye' looking down -Z, filling a picture 'height' pixels high.
    /// </summary>
    [[nodiscard]] debug_text_view perspective_view(const math::vec3 &eye, f32 height = 720.0f) {
        debug_text_view view = {};
        view.worldFromView = glm::translate(math::mat4(1.0f), eye);
        view.cameraData = camera();
        view.viewportHeightPixels = height;
        return view;
    }

    /// <summary>
    /// An orthographic camera ORTHOGRAPHIC_HEIGHT world units high at 'eye' looking down -Z.
    /// </summary>
    [[nodiscard]] debug_text_view orthographic_view(const math::vec3 &eye, f32 height, f32 uiScale) {
        debug_text_view view = perspective_view(eye, height);
        view.cameraData.projection = projection_type::ORTHOGRAPHIC;
        view.cameraData.orthographicHeight = ORTHOGRAPHIC_HEIGHT;
        view.uiScale = uiScale;
        return view;
    }

    /// <summary>
    /// One font unit in world space for an orthographic view at UI scale 1: the cap height (six units) is
    /// DEBUG_TEXT_PIXEL_HEIGHT pixels of ORTHOGRAPHIC_HEIGHT / viewportHeightPixels each.
    /// </summary>
    [[nodiscard]] f32 font_unit(const debug_text_view &view) {
        return DEBUG_TEXT_PIXEL_HEIGHT * (ORTHOGRAPHIC_HEIGHT / view.viewportHeightPixels) / 6.0f;
    }

    /// <summary>
    /// The vertices the font draws for 'text': two per stroke of every glyph, line feeds drawing nothing.
    /// </summary>
    [[nodiscard]] usize vertices_of(std::string_view text) {
        usize vertices = 0;
        usize offset = 0;
        while (offset < text.size()) {
            const char32_t codePoint = next_utf8_code_point(text, offset);
            if (codePoint != U'\n') {
                vertices += 2 * debug_glyph(codePoint).size();
            }
        }
        return vertices;
    }

    struct vertex_bounds {
        math::vec3 min = math::vec3(0.0f);
        math::vec3 max = math::vec3(0.0f);
    };

    /// <summary>
    /// The box around a list of vertices; a zero box for an empty list.
    /// </summary>
    [[nodiscard]] vertex_bounds bounds_of(std::span<const debug_vertex> vertices) {
        vertex_bounds bounds = {};
        if (vertices.empty()) {
            return bounds;
        }
        bounds.min = vertices.front().position;
        bounds.max = vertices.front().position;
        for (const debug_vertex &vertex : vertices) {
            bounds.min = glm::min(bounds.min, vertex.position);
            bounds.max = glm::max(bounds.max, vertex.position);
        }
        return bounds;
    }

    /// <summary>
    /// The height of the drawn vertices on screen, in framebuffer pixels, for text 'depth' in front of the
    /// view's camera (whose up axis is +Y).
    /// </summary>
    [[nodiscard]] f32 height_in_pixels(std::span<const debug_vertex> vertices, const debug_text_view &view, f32 depth) {
        const vertex_bounds bounds = bounds_of(vertices);
        const camera &lens = view.cameraData;
        f32 worldPerPixel = lens.orthographicHeight / view.viewportHeightPixels;
        if (lens.projection == projection_type::PERSPECTIVE) {
            worldPerPixel = 2.0f * depth * std::tan(lens.verticalFovRadians * 0.5f) / view.viewportHeightPixels;
        }
        return (bounds.max.y - bounds.min.y) / worldPerPixel;
    }
}

TEST_SUITE("renderer/debug_draw") {

    TEST_CASE("pack_debug_colour - packs RGBA8 with red in the low byte and clamps to [0, 1]") {
        CHECK(pack_debug_colour(math::vec4(1.0f, 0.0f, 0.0f, 1.0f)) == 0xFF0000FFu);
        CHECK(pack_debug_colour(math::vec4(0.0f, 1.0f, 0.0f, 1.0f)) == 0xFF00FF00u);
        CHECK(pack_debug_colour(math::vec4(0.0f, 0.0f, 1.0f, 1.0f)) == 0xFFFF0000u);
        CHECK(pack_debug_colour(math::vec4(0.0f, 0.0f, 0.0f, 0.0f)) == 0u);
        CHECK(pack_debug_colour(math::vec4(2.0f, -1.0f, 0.5f, 1.0f)) == 0xFF8000FFu);
        const u32 half = pack_debug_colour(math::vec4(0.5f, 0.5f, 0.5f, 0.5f));
        CHECK((half & 0xFF) == 128);
        CHECK(((half >> 24) & 0xFF) == 128);
    }

    TEST_CASE("debug_vertex - mirrors the 16 byte GPU vertex") {
        static_assert(sizeof(debug_vertex) == 16, "16 bytes");
        debug_vertex vertex = {};
        CHECK(vertex.colour == 0xFFFFFFFFu);
        CONJURE_CHECK_APPROX(vertex.position, math::vec3(0.0f));
        debug_vertex other = vertex;
        CHECK(other == vertex);
        other.colour = 1;
        CHECK_FALSE(other == vertex);
    }

    TEST_CASE("debug_draw_buffer - every shape appends its documented number of vertices") {
        debug_draw_buffer buffer = {};
        CHECK(buffer.empty());
        buffer.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        CHECK(buffer.depth_tested().size() == 2);
        buffer.box(unit_box(), RED);
        CHECK(buffer.depth_tested().size() == 2 + 24);
        buffer.sphere(math::vec3(0.0f), 1.0f, RED, debug_depth::TESTED, 24);
        CHECK(buffer.depth_tested().size() == 2 + 24 + 3 * 24 * 2);
        buffer.frustum(clip_from_view(camera(), 1.0f), RED);
        CHECK(buffer.depth_tested().size() == 2 + 24 + 144 + 24);
        buffer.axes(math::mat4(1.0f), 2.0f);
        CHECK(buffer.depth_tested().size() == 2 + 24 + 144 + 24 + 6);
        buffer.grid(math::vec3(0.0f), 2, 1.0f, RED);
        CHECK(buffer.depth_tested().size() == 2 + 24 + 144 + 24 + 6 + 2 * 5 * 2);
        CHECK(buffer.overlay().empty());
        CHECK(buffer.dropped_count() == 0);
        CHECK_FALSE(buffer.empty());
        // A sphere with fewer than three segments still draws three.
        debug_draw_buffer coarse = {};
        coarse.sphere(math::vec3(0.0f), 1.0f, RED, debug_depth::TESTED, 1);
        CHECK(coarse.depth_tested().size() == 3 * 3 * 2);
    }

    TEST_CASE("debug_draw_buffer - shapes carry their colour and geometry") {
        debug_draw_buffer buffer = {};
        buffer.line(math::vec3(1.0f, 2.0f, 3.0f), math::vec3(4.0f, 5.0f, 6.0f), RED, debug_depth::OVERLAY);
        REQUIRE(buffer.overlay().size() == 2);
        CONJURE_CHECK_APPROX(buffer.overlay()[0].position, math::vec3(1.0f, 2.0f, 3.0f));
        CONJURE_CHECK_APPROX(buffer.overlay()[1].position, math::vec3(4.0f, 5.0f, 6.0f));
        CHECK(buffer.overlay()[0].colour == 0xFF0000FFu);
        CHECK(buffer.depth_tested().empty());

        buffer.box(unit_box(), RED);
        for (const debug_vertex &vertex : buffer.depth_tested()) {
            CHECK(math::absolute(vertex.position.x) == doctest::Approx(1.0f));
            CHECK(math::absolute(vertex.position.y) == doctest::Approx(1.0f));
            CHECK(math::absolute(vertex.position.z) == doctest::Approx(1.0f));
        }

        debug_draw_buffer axes = {};
        axes.axes(glm::translate(math::mat4(1.0f), math::vec3(10.0f, 0.0f, 0.0f)), 3.0f);
        REQUIRE(axes.depth_tested().size() == 6);
        CONJURE_CHECK_APPROX(axes.depth_tested()[0].position, math::vec3(10.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(axes.depth_tested()[1].position, math::vec3(13.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(axes.depth_tested()[3].position, math::vec3(10.0f, 3.0f, 0.0f));
        CONJURE_CHECK_APPROX(axes.depth_tested()[5].position, math::vec3(10.0f, 0.0f, 3.0f));
        CHECK((axes.depth_tested()[0].colour & 0xFF) == 0xFF);           // X is red
        CHECK(((axes.depth_tested()[2].colour >> 8) & 0xFF) == 0xFF);    // Y is green
        CHECK(((axes.depth_tested()[4].colour >> 16) & 0xFF) == 0xFF);   // Z is blue

        debug_draw_buffer sphere = {};
        sphere.sphere(math::vec3(1.0f, 2.0f, 3.0f), 2.0f, RED);
        for (const debug_vertex &vertex : sphere.depth_tested()) {
            CHECK(glm::length(vertex.position - math::vec3(1.0f, 2.0f, 3.0f)) == doctest::Approx(2.0f).epsilon(1.0e-3));
        }
    }

    TEST_CASE("debug_draw_buffer - an invalid box adds nothing and a frustum spans the view volume") {
        debug_draw_buffer buffer = {};
        buffer.box(math::aabb(), RED);
        CHECK(buffer.empty());
        camera value = {};
        value.nearPlane = 1.0f;
        value.farPlane = 10.0f;
        buffer.frustum(clip_from_view(value, 1.0f), RED);
        REQUIRE(buffer.depth_tested().size() == 24);
        f32 nearest = 1.0e9f;
        f32 farthest = 0.0f;
        for (const debug_vertex &vertex : buffer.depth_tested()) {
            nearest = std::min(nearest, -vertex.position.z);
            farthest = std::max(farthest, -vertex.position.z);
        }
        CHECK(nearest == doctest::Approx(1.0f).epsilon(1.0e-3));
        CHECK(farthest == doctest::Approx(10.0f).epsilon(1.0e-3));
    }

    TEST_CASE("debug_draw_buffer - each list is capped at MAX_DEBUG_VERTICES and the excess is counted") {
        debug_draw_buffer buffer = {};
        const u32 lines = MAX_DEBUG_VERTICES / 2;
        for (u32 index = 0; index < lines; ++index) {
            buffer.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        }
        CHECK(buffer.depth_tested().size() == MAX_DEBUG_VERTICES);
        CHECK(buffer.dropped_count() == 0);
        buffer.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        CHECK(buffer.depth_tested().size() == MAX_DEBUG_VERTICES);
        CHECK(buffer.dropped_count() == 2);
        buffer.box(unit_box(), RED);
        CHECK(buffer.dropped_count() == 2 + 24);
        // The overlay list has its own cap.
        buffer.line(math::vec3(0.0f), math::vec3(1.0f), RED, debug_depth::OVERLAY);
        CHECK(buffer.overlay().size() == 2);
        CHECK(buffer.dropped_count() == 26);
        buffer.clear();
        CHECK(buffer.empty());
        CHECK(buffer.dropped_count() == 0);
    }

    TEST_CASE("debug_draw_buffer - append copies both lists and clear keeps nothing") {
        debug_draw_buffer a = {};
        a.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        a.line(math::vec3(0.0f), math::vec3(2.0f), RED, debug_depth::OVERLAY);
        debug_draw_buffer b = {};
        b.box(unit_box(), RED);
        b.append(a);
        CHECK(b.depth_tested().size() == 26);
        CHECK(b.overlay().size() == 2);
        CONJURE_CHECK_APPROX(b.overlay()[1].position, math::vec3(2.0f));
        b.append(a);
        CHECK(b.depth_tested().size() == 28);
        b.clear();
        CHECK(b.empty());
        CHECK(a.depth_tested().size() == 2);
    }

    TEST_CASE("debug_draw - immediate shapes are drawn once and timed shapes live for their duration") {
        debug_draw facade = {};
        facade.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        facade.box(unit_box(), RED, 1.0f);
        facade.sphere(math::vec3(0.0f), 1.0f, RED, 2.5f);
        facade.axes(math::mat4(1.0f), 1.0f, 0.0f);
        CHECK(facade.timed_entry_count() == 2);

        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK(frame.depth_tested().size() == 2 + 24 + 144 + 6);
        // The immediate shapes are gone, the timed ones stay.
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.depth_tested().size() == 24 + 144);

        facade.tick(1.0f);
        CHECK(facade.timed_entry_count() == 1);
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.depth_tested().size() == 144);
        facade.tick(2.0f);
        CHECK(facade.timed_entry_count() == 0);
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.empty());
    }

    TEST_CASE("debug_draw - submit adds a prepared buffer, clear drops everything") {
        debug_draw facade = {};
        debug_draw_buffer shape = {};
        shape.line(math::vec3(0.0f), math::vec3(1.0f), RED, debug_depth::OVERLAY);
        facade.submit(shape);
        facade.submit(shape, 5.0f);
        CHECK(facade.timed_entry_count() == 1);
        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK(frame.overlay().size() == 4);
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.overlay().size() == 2);
        facade.clear();
        CHECK(facade.timed_entry_count() == 0);
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.empty());
    }

    TEST_CASE("regression - code sweep A7-3 timed shapes beyond the budget are dropped and counted") {
        log_capture logs = {};
        debug_draw facade = {};
        debug_depth depth = debug_depth::TESTED;
        SUBCASE("the depth-tested list fills first") {
            depth = debug_depth::TESTED;
        }
        SUBCASE("the overlay list fills first") {
            depth = debug_depth::OVERLAY;
        }
        const debug_depth other = depth == debug_depth::TESTED ? debug_depth::OVERLAY : debug_depth::TESTED;
        const math::vec3 start = math::vec3(0.0f);
        const math::vec3 end = math::vec3(1.0f);

        // Queue one line short of the cap using a small reusable block.
        constexpr u32 BLOCK_VERTICES = 2048;
        constexpr u32 BLOCKS = MAX_DEBUG_VERTICES / BLOCK_VERTICES;
        static_assert(BLOCKS * BLOCK_VERTICES == MAX_DEBUG_VERTICES);
        debug_draw_buffer tail = {};
        for (u32 index = 0; index < BLOCK_VERTICES - 2; index += 2) {
            tail.line(start, end, RED, depth);
        }
        debug_draw_buffer block = tail;
        block.line(start, end, RED, depth);
        const auto fill = [&]() {
            for (u32 index = 1; index < BLOCKS; ++index) {
                facade.submit(block, 1.0f);
            }
            facade.submit(tail, 1.0f);
        };
        fill();
        CHECK(facade.timed_entry_count() == BLOCKS);
        CHECK(facade.stats().timedShapesDropped == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);

        facade.box(unit_box(), RED, 5.0f, depth);
        CHECK(facade.timed_entry_count() == BLOCKS);
        CHECK(facade.stats().timedShapesDropped == 1);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "MAX_DEBUG_VERTICES"));
        debug_draw_buffer mixed = {};
        mixed.line(start, end, RED, depth);
        mixed.line(start, end, RED, other);
        facade.submit(mixed, 5.0f);       // fills the list exactly
        facade.submit(mixed, 5.0f);       // neither half may survive
        facade.line(start, end, RED, 5.0f, other);
        CHECK(facade.timed_entry_count() == BLOCKS + 2);
        CHECK(facade.stats().timedShapesDropped == 2);

        facade.tick(0.5f);
        facade.line(start, end, RED, 5.0f, depth);
        CHECK(facade.stats().timedShapesDropped == 3);
        CHECK(logs.count(core::log_level::WARN) == 1);
        facade.tick(0.5f);
        CHECK(facade.timed_entry_count() == 2);
        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK(frame.depth_tested().size() == (depth == debug_depth::TESTED ? 2u : 4u));
        CHECK(frame.overlay().size() == (depth == debug_depth::OVERLAY ? 2u : 4u));

        // The expired blocks fit again. A frame without drops arms the next warning.
        facade.tick(0.5f);
        fill();
        CHECK(facade.timed_entry_count() == BLOCKS + 2);
        facade.box(unit_box(), RED, 5.0f, depth);
        CHECK(facade.timed_entry_count() == BLOCKS + 2);
        CHECK(facade.stats().timedShapesDropped == 4);
        CHECK(logs.count(core::log_level::WARN) == 2);
        facade.clear();
        facade.box(unit_box(), RED, 5.0f, depth);
        CHECK(facade.timed_entry_count() == 1);
        CHECK(facade.stats().timedShapesDropped == 4);
    }

    TEST_CASE("regression - A7-3 fixed step gaps do not repeat the timed shape warning") {
        for (const debug_depth depth : {debug_depth::TESTED, debug_depth::OVERLAY}) {
            CAPTURE(depth);
            log_capture logs = {};
            debug_draw facade = {};
            debug_draw_buffer half = {};
            const math::vec3 start = math::vec3(0.0f);
            const math::vec3 end = math::vec3(1.0f);
            for (u32 index = 0; index < MAX_DEBUG_VERTICES / 4; ++index) {
                half.line(start, end, RED, depth);
            }
            const auto line = [&]() {
                facade.line(start, end, RED, 1.0f, depth);
            };
            facade.submit(half, 8.0f);
            facade.submit(half, 1.0f);
            line();
            facade.tick(0.25f);
            facade.tick(0.25f);    // A frame without a fixed step submits nothing, but the list is full.
            line();
            CHECK(facade.stats().timedShapesDropped == 2);
            CHECK(logs.count(core::log_level::WARN) == 1);

            facade.tick(0.5f);     // Back at half, but there was a drop this frame.
            line();
            facade.submit(half, 1.0f);
            facade.tick(0.25f);
            facade.tick(0.25f);    // No drops, but still one line over half in this depth mode.
            facade.submit(half, 1.0f);
            CHECK(facade.stats().timedShapesDropped == 4);
            CHECK(logs.count(core::log_level::WARN) == 1);

            facade.tick(0.25f);
            facade.tick(0.25f);    // The line expires on a drop-free tick, leaving exactly half.
            facade.submit(half, 1.0f);
            line();
            line();
            CHECK(facade.stats().timedShapesDropped == 6);
            CHECK(logs.count(core::log_level::WARN) == 2);
        }
    }

    TEST_CASE("debug_draw - empty timed shapes do not occupy the queue") {
        debug_draw facade = {};
        facade.submit(debug_draw_buffer{}, 1.0f);
        facade.box(math::aabb(), RED, 1.0f);
        CHECK(facade.timed_entry_count() == 0);
        CHECK(facade.stats().timedShapesDropped == 0);
    }

    TEST_CASE("debug_draw - the depth mode is a typed argument that cannot be confused with a duration") {
        // The facade takes the duration where the buffer takes the depth mode: neither converts into the other.
        static_assert(!std::is_convertible_v<bool, debug_depth>, "a bool is not a depth mode");
        static_assert(!std::is_convertible_v<debug_depth, f32>, "a depth mode is not a duration");
        debug_draw facade = {};
        facade.line(math::vec3(0.0f), math::vec3(1.0f), RED, 0.0f, debug_depth::OVERLAY);
        facade.box(unit_box(), RED, 0.0f, debug_depth::OVERLAY);
        facade.sphere(math::vec3(0.0f), 1.0f, RED, 0.0f, debug_depth::OVERLAY);
        facade.axes(math::mat4(1.0f), 1.0f, 0.0f, debug_depth::OVERLAY);
        CHECK(facade.timed_entry_count() == 0);
        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK(frame.overlay().size() == 2 + 24 + 144 + 6);
        CHECK(frame.depth_tested().empty());

        debug_draw_buffer buffer = {};
        buffer.frustum(clip_from_view(camera(), 1.0f), RED, debug_depth::OVERLAY);
        buffer.grid(math::vec3(0.0f), 1, 1.0f, RED, debug_depth::OVERLAY);
        buffer.axes(math::mat4(1.0f), 1.0f, debug_depth::OVERLAY);
        CHECK(buffer.overlay().size() == 24 + 2 * 3 * 2 + 6);
        CHECK(buffer.depth_tested().empty());
    }

    TEST_CASE("regression - sweep-2026-11-12 F398 dropped vertices are carried through append and append_to") {
        const u32 lines = MAX_DEBUG_VERTICES / 2 + 1;
        debug_draw_buffer full = {};
        for (u32 index = 0; index < lines; ++index) {
            full.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        }
        REQUIRE(full.dropped_count() == 2);
        debug_draw_buffer copy = {};
        copy.append(full);
        CHECK(copy.depth_tested().size() == MAX_DEBUG_VERTICES);
        CHECK(copy.dropped_count() == 2);

        // The facade's immediate list drops at the same cap; the frame buffer reports those drops.
        debug_draw facade = {};
        for (u32 index = 0; index < lines; ++index) {
            facade.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        }
        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK(frame.depth_tested().size() == MAX_DEBUG_VERTICES);
        CHECK(frame.dropped_count() == 2);
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.empty());
        CHECK(frame.dropped_count() == 0);   // the immediate list and its count were cleared
    }

    TEST_CASE("debug_draw - immediate and timed shapes from several threads all reach append_to [parallel]") {
        constexpr usize JOB_COUNT = 4;
        constexpr u32 LINES_PER_JOB = 1000;
        debug_draw facade = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        std::vector<std::function<void()>> work = {};
        for (usize job = 0; job < JOB_COUNT; ++job) {
            work.emplace_back([&facade]() {
                for (u32 index = 0; index < LINES_PER_JOB; ++index) {
                    const f32 offset = static_cast<f32>(index);
                    facade.line(math::vec3(offset), math::vec3(offset + 1.0f), RED);
                }
                facade.box(unit_box(), RED, 1.0f);
            });
        }
        const core::jobs::job_handle handle = jobs.schedule(work);
        jobs.wait(handle);
        jobs.stop();

        CHECK(facade.timed_entry_count() == JOB_COUNT);
        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK(frame.depth_tested().size() == JOB_COUNT * (LINES_PER_JOB * 2 + 24));
        CHECK(frame.dropped_count() == 0);
    }

    TEST_CASE("debug_draw - text expands into two vertices per glyph stroke against a view") {
        debug_draw facade = {};
        const debug_text_view view = perspective_view(math::vec3(0.0f));
        const math::vec3 anchor = math::vec3(0.0f, 0.0f, -10.0f);
        debug_draw_buffer frame = {};

        SUBCASE("overlay by default, in the colour given") {
            facade.text(anchor, "AB", RED);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == vertices_of("AB"));
            CHECK(frame.depth_tested().empty());
            REQUIRE_FALSE(frame.overlay().empty());
            CHECK(frame.overlay()[0].colour == pack_debug_colour(RED));
        }
        SUBCASE("depth-tested when asked") {
            facade.text(anchor, "AB", RED, 0.0f, debug_depth::TESTED);
            facade.append_to(frame, view);
            CHECK(frame.depth_tested().size() == vertices_of("AB"));
            CHECK(frame.overlay().empty());
        }
        SUBCASE("lowercase draws the uppercase strokes and other characters a question mark") {
            facade.text(anchor, "ab\xC3\xA9", RED);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == vertices_of("AB?"));
        }
        SUBCASE("malformed UTF-8 draws a question mark per bad byte") {
            facade.text(anchor, "A\xFF\x80", RED);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == vertices_of("A??"));
        }
        SUBCASE("spaces and line feeds draw nothing") {
            facade.text(anchor, " \n ", RED);
            facade.append_to(frame, view);
            CHECK(frame.empty());
            CHECK(facade.stats().textQueued == 1);
        }
        SUBCASE("empty text queues nothing") {
            facade.text(anchor, "", RED);
            facade.append_to(frame, view);
            CHECK(frame.empty());
            CHECK(facade.stats().textQueued == 0);
        }
        SUBCASE("a hundred labels of sixteen characters stay far below the vertex cap") {
            constexpr std::string_view LABEL = "ENEMY 042 HP 100";
            for (u32 index = 0; index < 100; ++index) {
                facade.text(anchor + math::vec3(static_cast<f32>(index), 0.0f, 0.0f), LABEL, RED);
            }
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == 100 * vertices_of(LABEL));
            CHECK(frame.overlay().size() < MAX_DEBUG_VERTICES / 32);
            CHECK(frame.dropped_count() == 0);
        }
        // This frame's text is drawn once.
        frame.clear();
        facade.append_to(frame, view);
        CHECK(frame.empty());
    }

    TEST_CASE("debug_draw - text is centred on its anchor and each line feed starts a line below") {
        debug_draw facade = {};
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        const math::vec3 anchor = math::vec3(3.0f, 2.0f, -5.0f);
        const f32 unit = font_unit(view);
        debug_draw_buffer frame = {};

        SUBCASE("one glyph: its centre is the anchor and its baseline passes through it") {
            facade.text(anchor, "I", RED);
            facade.append_to(frame, view);
            const vertex_bounds bounds = bounds_of(frame.overlay());
            CHECK(bounds.min.x == doctest::Approx(anchor.x - 1.0f * unit));
            CHECK(bounds.max.x == doctest::Approx(anchor.x + 1.0f * unit));
            CHECK(bounds.min.y == doctest::Approx(anchor.y));
            CHECK(bounds.max.y == doctest::Approx(anchor.y + 6.0f * unit));
            CHECK(bounds.min.z == doctest::Approx(anchor.z));
            CHECK(bounds.max.z == doctest::Approx(anchor.z));
        }
        SUBCASE("several glyphs: the line is as wide as its glyphs without the last gap, centred") {
            facade.text(anchor, "LL", RED);
            facade.append_to(frame, view);
            const vertex_bounds bounds = bounds_of(frame.overlay());
            // Two cells of 4 units with one gap of 1: 9 units, from -4.5 to +4.5.
            CHECK(bounds.min.x == doctest::Approx(anchor.x - 4.5f * unit));
            CHECK(bounds.max.x == doctest::Approx(anchor.x + 4.5f * unit));
        }
        SUBCASE("a second line sits one line height lower and is centred on its own") {
            facade.text(anchor, "LLL\nL", RED);
            facade.append_to(frame, view);
            REQUIRE(frame.overlay().size() == vertices_of("LLLL"));
            const std::span<const debug_vertex> secondLine = frame.overlay().subspan(vertices_of("LLL"));
            const vertex_bounds bounds = bounds_of(secondLine);
            CHECK(bounds.min.y == doctest::Approx(anchor.y - 9.0f * unit));
            CHECK(bounds.min.x == doctest::Approx(anchor.x - 2.0f * unit));
            CHECK(bounds.max.x == doctest::Approx(anchor.x + 2.0f * unit));
        }
    }

    TEST_CASE("debug_draw - text is 14 pixels high at any depth, times the UI scale") {
        debug_draw facade = {};
        debug_draw_buffer frame = {};
        const math::vec3 eye = math::vec3(1.0f, 2.0f, 3.0f);

        SUBCASE("perspective, near and far") {
            const debug_text_view view = perspective_view(eye);
            for (const f32 depth : {2.0f, 10.0f, 40.0f}) {
                CAPTURE(depth);
                frame.clear();
                facade.text(eye + math::vec3(0.0f, 0.0f, -depth), "I", RED);
                facade.append_to(frame, view);
                CHECK(height_in_pixels(frame.overlay(), view, depth) == doctest::Approx(14.0f));
            }
        }
        SUBCASE("orthographic") {
            const debug_text_view view = orthographic_view(eye, 720.0f, 1.0f);
            facade.text(eye + math::vec3(0.0f, 0.0f, -25.0f), "I", RED);
            facade.append_to(frame, view);
            CHECK(height_in_pixels(frame.overlay(), view, 25.0f) == doctest::Approx(14.0f));
        }
        SUBCASE("a UI scale of 1.5 gives 21 pixels") {
            debug_text_view view = perspective_view(eye);
            view.uiScale = 1.5f;
            facade.text(eye + math::vec3(0.0f, 0.0f, -10.0f), "I", RED);
            facade.append_to(frame, view);
            CHECK(height_in_pixels(frame.overlay(), view, 10.0f) == doctest::Approx(21.0f));
        }
        SUBCASE("a UI scale that is not a positive finite number counts as 1") {
            debug_text_view view = orthographic_view(eye, 1080.0f, 0.0f);
            const f32 infinite = std::numeric_limits<f32>::infinity();
            for (const f32 scale : {0.0f, -2.0f, std::numeric_limits<f32>::quiet_NaN(), infinite}) {
                CAPTURE(scale);
                view.uiScale = scale;
                frame.clear();
                facade.text(eye + math::vec3(0.0f, 0.0f, -5.0f), "I", RED);
                facade.append_to(frame, view);
                CHECK(height_in_pixels(frame.overlay(), view, 5.0f) == doctest::Approx(14.0f));
            }
        }
    }

    TEST_CASE("debug_draw - text at or behind a perspective camera's eye draws nothing") {
        debug_draw facade = {};
        const debug_text_view view = perspective_view(math::vec3(0.0f));
        facade.text(math::vec3(0.0f, 0.0f, 5.0f), "BEHIND", RED);
        facade.text(math::vec3(0.0f), "AT THE EYE", RED);
        debug_draw_buffer frame = {};
        facade.append_to(frame, view);
        CHECK(frame.empty());
        CHECK(facade.stats().lastAppendVertices == 0);
        CHECK(facade.stats().textDroppedWithoutView == 0);
    }

    TEST_CASE("debug_draw - text seen through a camera that gives no positive finite pixel size draws nothing") {
        debug_draw facade = {};
        debug_text_view view = perspective_view(math::vec3(0.0f, 0.0f, 10.0f));

        SUBCASE("an orthographic camera zero units high") {
            view.cameraData.projection = projection_type::ORTHOGRAPHIC;
            view.cameraData.orthographicHeight = 0.0f;
        }
        SUBCASE("a perspective camera whose field of view is not a number") {
            view.cameraData.verticalFovRadians = std::numeric_limits<f32>::quiet_NaN();
        }
        facade.text(math::vec3(0.0f), "LABEL", RED);
        debug_draw_buffer frame = {};
        facade.append_to(frame, view);
        CHECK(frame.empty());
        CHECK(facade.stats().lastAppendVertices == 0);
        CHECK(facade.stats().textDroppedWithoutView == 0);
    }

    TEST_CASE("debug_draw - text whose duration is not positive lives this frame only, NaN included") {
        debug_draw facade = {};
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        const math::vec3 anchor = math::vec3(0.0f, 0.0f, -1.0f);
        f32 duration = 0.0f;

        SUBCASE("NaN") {
            duration = std::numeric_limits<f32>::quiet_NaN();
        }
        SUBCASE("negative") {
            duration = -1.0f;
        }
        CAPTURE(duration);
        facade.text(anchor, "NOW", RED, duration);
        debug_draw_buffer frame = {};
        facade.append_to(frame, view);
        CHECK(frame.overlay().size() == vertices_of("NOW"));
        facade.tick(1.0f);
        frame.clear();
        facade.append_to(frame, view);
        CHECK(frame.empty());

        // Nothing of it is left in the timed arena: the whole arena still takes timed text.
        const std::string block(MAX_DEBUG_TEXT_BYTES, 'X');
        const u32 blocks = MAX_DEBUG_TEXT_ARENA_BYTES / MAX_DEBUG_TEXT_BYTES;
        for (u32 index = 0; index < blocks; ++index) {
            facade.text(anchor, block, RED, 1.0f);
        }
        CHECK(facade.stats().textDroppedArenaFull == 0);
    }

    TEST_CASE("regression - code sweep W3-CS-L5 a shape whose duration is NaN is drawn once instead of forever") {
        // The shapes tested 'durationSeconds <= 0', so a NaN duration made a timed entry that tick() could never
        // expire, while text with a NaN duration was this frame's.
        debug_draw facade = {};
        const f32 notANumber = std::numeric_limits<f32>::quiet_NaN();

        SUBCASE("line") {
            facade.line(math::vec3(0.0f), math::vec3(1.0f), RED, notANumber);
        }
        SUBCASE("box") {
            facade.box(unit_box(), RED, notANumber);
        }
        SUBCASE("sphere") {
            facade.sphere(math::vec3(0.0f), 1.0f, RED, notANumber);
        }
        SUBCASE("axes") {
            facade.axes(math::mat4(1.0f), 1.0f, notANumber);
        }
        SUBCASE("submit") {
            debug_draw_buffer shape = {};
            shape.line(math::vec3(0.0f), math::vec3(1.0f), RED);
            facade.submit(shape, notANumber);
        }
        CHECK(facade.timed_entry_count() == 0);
        debug_draw_buffer frame = {};
        facade.append_to(frame);
        CHECK_FALSE(frame.depth_tested().empty());
        facade.tick(1.0f);
        frame.clear();
        facade.append_to(frame);
        CHECK(frame.empty());
    }

    TEST_CASE("debug_draw - a timed label follows a moving camera") {
        debug_draw facade = {};
        const math::vec3 anchor = math::vec3(0.0f, 0.0f, -10.0f);
        facade.text(anchor, "LABEL", RED, 5.0f);

        // The first camera looks down -Z from the origin, the second down -X from the anchor's right side.
        const debug_text_view facingZ = perspective_view(math::vec3(0.0f));
        debug_text_view facingX = perspective_view(math::vec3(10.0f, 0.0f, -10.0f));
        const math::mat4 turn = glm::rotate(math::mat4(1.0f), math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        facingX.worldFromView = facingX.worldFromView * turn;

        debug_draw_buffer first = {};
        facade.append_to(first, facingZ);
        debug_draw_buffer second = {};
        facade.append_to(second, facingX);
        REQUIRE(first.overlay().size() == vertices_of("LABEL"));
        REQUIRE(second.overlay().size() == first.overlay().size());

        // Each set lies in the plane through the anchor that faces its own camera, and the two planes differ.
        const vertex_bounds inFirst = bounds_of(first.overlay());
        const vertex_bounds inSecond = bounds_of(second.overlay());
        CHECK(inFirst.min.z == doctest::Approx(anchor.z));
        CHECK(inFirst.max.z == doctest::Approx(anchor.z));
        CHECK(inFirst.max.x - inFirst.min.x > 0.1f);
        CHECK(inSecond.min.x == doctest::Approx(anchor.x).epsilon(1.0e-4));
        CHECK(inSecond.max.x == doctest::Approx(anchor.x).epsilon(1.0e-4));
        CHECK(inSecond.max.z - inSecond.min.z > 0.1f);
    }

    TEST_CASE("debug_draw - long lived lines and labels count every fast frame before expiry") {
        debug_draw facade = {};
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        const math::vec3 anchor(0.0f, 0.0f, -1.0f);
        facade.line(anchor, math::vec3(1.0f), RED, 131073.0f);
        facade.text(anchor, "HP", RED, 131073.0f);
        // At this magnitude a float loses the entire 1/144 s tick. Jump to just before the deadline
        // after those small ticks have accounted for a little over a second.
        for (u32 frame = 0; frame < 145; ++frame) {
            facade.tick(1.0f / 144.0f);
        }
        facade.tick(131071.5f);
        debug_draw_buffer frame = {};
        facade.append_to(frame, view);
        REQUIRE(frame.depth_tested().size() == 2);
        REQUIRE(frame.overlay().size() == vertices_of("HP"));
        facade.tick(0.5f);
        frame.clear();
        facade.append_to(frame, view);
        CHECK(frame.depth_tested().empty());
        CHECK(frame.overlay().empty());
    }

    TEST_CASE("debug_draw - timed text expires and its arena bytes are reclaimed") {
        debug_draw facade = {};
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        const math::vec3 anchor = math::vec3(0.0f, 0.0f, -1.0f);
        debug_draw_buffer frame = {};

        SUBCASE("a label lives for its duration") {
            facade.text(anchor, "HP", RED, 1.0f);
            facade.tick(0.5f);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == vertices_of("HP"));
            facade.tick(0.6f);
            frame.clear();
            facade.append_to(frame, view);
            CHECK(frame.empty());
        }
        SUBCASE("a label that outlives an earlier one is drawn from its moved bytes") {
            facade.text(anchor, "SHORT", RED, 1.0f);
            facade.text(anchor, "KEEP\nME", RED, 3.0f);
            facade.tick(2.0f);
            facade.append_to(frame, view);
            debug_draw reference = {};
            reference.text(anchor, "KEEP\nME", RED);
            debug_draw_buffer expected = {};
            reference.append_to(expected, view);
            REQUIRE(frame.overlay().size() == expected.overlay().size());
            for (usize index = 0; index < expected.overlay().size(); ++index) {
                CAPTURE(index);
                CHECK(frame.overlay()[index] == expected.overlay()[index]);
            }
        }
        SUBCASE("an arena filled by timed text accepts text again once it expired") {
            const std::string block(MAX_DEBUG_TEXT_BYTES, 'X');
            const u32 blocks = MAX_DEBUG_TEXT_ARENA_BYTES / MAX_DEBUG_TEXT_BYTES;
            for (u32 index = 0; index < blocks; ++index) {
                facade.text(anchor, block, RED, 1.0f);
            }
            CHECK(facade.stats().textQueued == blocks);
            CHECK(facade.stats().textDroppedArenaFull == 0);
            facade.text(anchor, "X", RED);
            facade.text(anchor, "X", RED, 1.0f);
            CHECK(facade.stats().textDroppedArenaFull == 2);
            facade.tick(1.0f);
            facade.text(anchor, block, RED, 1.0f);
            facade.text(anchor, "X", RED);
            CHECK(facade.stats().textDroppedArenaFull == 2);
            CHECK(facade.stats().textQueued == blocks + 2);
        }
    }

    TEST_CASE("debug_draw - text over MAX_DEBUG_TEXT_BYTES is cut at a code point and counted") {
        debug_draw facade = {};
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        const math::vec3 anchor = math::vec3(0.0f, 0.0f, -1.0f);
        debug_draw_buffer frame = {};

        SUBCASE("1,500 bytes keep the first 1,024") {
            facade.text(anchor, std::string(1500, 'L'), RED);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == MAX_DEBUG_TEXT_BYTES * vertices_of("L"));
            CHECK(facade.stats().textTruncated == 1);
            CHECK(facade.stats().textQueued == 1);
        }
        SUBCASE("a two-byte character across the limit is left out whole") {
            std::string text(MAX_DEBUG_TEXT_BYTES - 1, 'L');
            text += "\xC3\xA9";
            facade.text(anchor, text, RED);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == (MAX_DEBUG_TEXT_BYTES - 1) * vertices_of("L"));
            CHECK(facade.stats().textTruncated == 1);
        }
        SUBCASE("exactly MAX_DEBUG_TEXT_BYTES is kept whole") {
            facade.text(anchor, std::string(MAX_DEBUG_TEXT_BYTES, 'L'), RED);
            facade.append_to(frame, view);
            CHECK(frame.overlay().size() == MAX_DEBUG_TEXT_BYTES * vertices_of("L"));
            CHECK(facade.stats().textTruncated == 0);
        }
    }

    TEST_CASE("debug_draw - without a view this frame's text is dropped and counted, timed text waits") {
        debug_draw facade = {};
        const math::vec3 anchor = math::vec3(0.0f, 0.0f, -1.0f);
        facade.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        facade.text(anchor, "NOW", RED);
        facade.text(anchor, "LATER", RED, 2.0f);
        debug_text_view noView = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        debug_draw_buffer frame = {};

        SUBCASE("the overload without a view") {
            facade.append_to(frame);
        }
        SUBCASE("a zero height") {
            noView.viewportHeightPixels = 0.0f;
            facade.append_to(frame, noView);
        }
        SUBCASE("a height that is not a number") {
            noView.viewportHeightPixels = std::numeric_limits<f32>::quiet_NaN();
            facade.append_to(frame, noView);
        }
        SUBCASE("an infinite height") {
            noView.viewportHeightPixels = std::numeric_limits<f32>::infinity();
            facade.append_to(frame, noView);
        }
        // The shapes are drawn; the text is not.
        CHECK(frame.depth_tested().size() == 2);
        CHECK(frame.overlay().empty());
        CHECK(facade.stats().textDroppedWithoutView == 1);
        CHECK(facade.stats().lastAppendVertices == 2);

        // The next append with a view draws the timed label only: this frame's text is gone.
        frame.clear();
        facade.append_to(frame, orthographic_view(math::vec3(0.0f), 720.0f, 1.0f));
        CHECK(frame.overlay().size() == vertices_of("LATER"));
        CHECK(facade.stats().textDroppedWithoutView == 1);
    }

    TEST_CASE("debug_draw - stats count every vertex of the last append, lines and text") {
        debug_draw facade = {};
        CHECK(facade.stats() == debug_draw_stats{});
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        facade.line(math::vec3(0.0f), math::vec3(1.0f), RED);
        facade.box(unit_box(), RED, 1.0f);
        facade.text(math::vec3(0.0f, 0.0f, -1.0f), "OK", RED);
        // The target's earlier vertices are not the append's.
        debug_draw_buffer frame = {};
        frame.line(math::vec3(0.0f), math::vec3(2.0f), RED);
        facade.append_to(frame, view);
        CHECK(facade.stats().lastAppendVertices == 2 + 24 + vertices_of("OK"));
        CHECK(facade.stats().textQueued == 1);
        frame.clear();
        facade.append_to(frame, view);
        CHECK(facade.stats().lastAppendVertices == 24);
        facade.clear();
        facade.append_to(frame, view);
        CHECK(facade.stats().lastAppendVertices == 0);
        CHECK(facade.stats().textQueued == 1);          // clear keeps the counters
    }

    TEST_CASE("debug_draw - clear drops queued and timed text") {
        debug_draw facade = {};
        const debug_text_view view = orthographic_view(math::vec3(0.0f), 720.0f, 1.0f);
        facade.text(math::vec3(0.0f, 0.0f, -1.0f), "NOW", RED);
        facade.text(math::vec3(0.0f, 0.0f, -1.0f), "LATER", RED, 5.0f);
        facade.clear();
        debug_draw_buffer frame = {};
        facade.append_to(frame, view);
        CHECK(frame.empty());
        CHECK(facade.stats().textDroppedWithoutView == 0);
        // The arena is empty again: a full arena's worth is accepted.
        const std::string block(MAX_DEBUG_TEXT_BYTES, 'X');
        for (u32 index = 0; index < MAX_DEBUG_TEXT_ARENA_BYTES / MAX_DEBUG_TEXT_BYTES; ++index) {
            facade.text(math::vec3(0.0f), block, RED, 1.0f);
        }
        CHECK(facade.stats().textDroppedArenaFull == 0);
    }

    TEST_CASE("debug_draw - a steady frame of text and lines allocates nothing") {
        debug_draw facade = {};
        const debug_text_view view = perspective_view(math::vec3(0.0f));
        debug_draw_buffer frame = {};
        const auto run_frame = [&]() {
            facade.tick(1.0f / 60.0f);
            for (u32 index = 0; index < 50; ++index) {
                const math::vec3 anchor = math::vec3(static_cast<f32>(index), 0.0f, -10.0f);
                facade.text(anchor, "STEADY LABEL", RED);
                facade.line(anchor, anchor + math::vec3(0.0f, 1.0f, 0.0f), RED);
            }
            facade.text(math::vec3(0.0f, 0.0f, -10.0f), "TIMED", RED, 0.09f);
            frame.clear();
            facade.append_to(frame, view);
        };
        // Warm-up: the arenas, the record lists and the frame lists grow to their steady size. A timed label
        // lives through five ticks of 1/60 s and expires at the sixth, so six are alive at every append.
        for (u32 index = 0; index < 10; ++index) {
            run_frame();
        }
        CONJURE_CHECK_NO_ALLOCATIONS(run_frame());
        CHECK(frame.overlay().size() == 50 * vertices_of("STEADY LABEL") + 6 * vertices_of("TIMED"));
    }

    TEST_CASE("debug_draw - text from several threads all reaches append_to [parallel]") {
        constexpr usize JOB_COUNT = 4;
        constexpr u32 LABELS_PER_JOB = 50;
        debug_draw facade = {};
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc jobsDesc = {};
        jobsDesc.workerCount = environment().jobThreadCount;
        CONJURE_REQUIRE_OK(jobs.start(jobsDesc));
        std::vector<std::function<void()>> work = {};
        for (usize job = 0; job < JOB_COUNT; ++job) {
            work.emplace_back([&facade]() {
                for (u32 index = 0; index < LABELS_PER_JOB; ++index) {
                    facade.text(math::vec3(static_cast<f32>(index), 0.0f, -5.0f), "JOB", RED);
                }
                facade.text(math::vec3(0.0f, 0.0f, -5.0f), "TIMED", RED, 1.0f);
            });
        }
        const core::jobs::job_handle handle = jobs.schedule(work);
        jobs.wait(handle);
        jobs.stop();

        debug_draw_buffer frame = {};
        facade.append_to(frame, perspective_view(math::vec3(0.0f)));
        CHECK(frame.overlay().size() == JOB_COUNT * (LABELS_PER_JOB * vertices_of("JOB") + vertices_of("TIMED")));
        CHECK(facade.stats().textQueued == JOB_COUNT * (LABELS_PER_JOB + 1));
    }
}
