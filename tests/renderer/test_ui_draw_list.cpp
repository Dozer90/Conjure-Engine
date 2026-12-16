#include "conjure/testing/doctest.h"

#include "conjure/renderer/ui_draw_list.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/texture_format.h"

#include <limits>

// The game UI's draw data on the renderer's side (docs/design/19_ui_system.md 13.1-13.4): the scissor of each command
// (ui_command_scissor, the rule the CPU rasteriser of the UI goldens and the ImGui backend share), the display-referred
// target predicate the refusal of 13.8 rests on, and a list's clear keeping its capacity. ui_pass sets exactly this
// scissor once per command: the scissor is proved here and the one state per command by test_ui_pass.cpp, with no
// scissor log on the null device.

using namespace conjure;
using namespace conjure::renderer;

namespace {

    [[nodiscard]] bool same_rect(const math::urect &actual, const math::urect &expected) noexcept {
        return actual.x == expected.x && actual.y == expected.y && actual.width == expected.width
          && actual.height == expected.height;
    }

    [[nodiscard]] math::rect clip(f32 left, f32 top, f32 right, f32 bottom) noexcept {
        return math::rect{math::vec2(left, top), math::vec2(right, bottom)};
    }

    constexpr math::urect TARGET = {0, 0, 640, 360};
}

TEST_SUITE("renderer/ui_draw_list") {

    TEST_CASE("ui_draw_list - a clip inside the bounds on whole pixels is its own scissor") {
        CHECK(same_rect(ui_command_scissor(clip(10.0f, 20.0f, 110.0f, 70.0f), TARGET), {10, 20, 100, 50}));
        CHECK(same_rect(ui_command_scissor(clip(0.0f, 0.0f, 640.0f, 360.0f), TARGET), TARGET));
    }

    TEST_CASE("ui_draw_list - fractional clip edges keep the pixels they cut through") {
        // Minimum truncated, maximum rounded up: 10.5 starts in pixel 10, 20.25 ends in pixel 20.
        CHECK(same_rect(ui_command_scissor(clip(10.5f, 4.75f, 20.25f, 9.01f), TARGET), {10, 4, 11, 6}));
        // A clip thinner than a pixel still covers the one it sits in.
        CHECK(same_rect(ui_command_scissor(clip(3.2f, 3.2f, 3.4f, 3.9f), TARGET), {3, 3, 1, 1}));
    }

    TEST_CASE("ui_draw_list - a clip partly outside the bounds is clamped to them") {
        CHECK(same_rect(ui_command_scissor(clip(-50.0f, -10.5f, 30.0f, 20.0f), TARGET), {0, 0, 30, 20}));
        CHECK(same_rect(ui_command_scissor(clip(600.0f, 300.0f, 900.5f, 1000.0f), TARGET), {600, 300, 40, 60}));
        CHECK(same_rect(ui_command_scissor(clip(-1.0e30f, -1.0e30f, 1.0e30f, 1.0e30f), TARGET), TARGET));
    }

    TEST_CASE("ui_draw_list - a clip outside the bounds, empty or inverted gives the empty scissor") {
        CHECK(ui_command_scissor(clip(700.0f, 10.0f, 800.0f, 20.0f), TARGET).is_empty());
        CHECK(ui_command_scissor(clip(-20.0f, -20.0f, -1.0f, 5.0f), TARGET).is_empty());
        CHECK(ui_command_scissor(clip(640.0f, 0.0f, 700.0f, 360.0f), TARGET).is_empty());   // touches the edge only
        CHECK(ui_command_scissor(clip(10.0f, 10.0f, 10.0f, 50.0f), TARGET).is_empty());     // no width
        CHECK(ui_command_scissor(clip(50.0f, 10.0f, 10.0f, 50.0f), TARGET).is_empty());     // inverted
        CHECK(same_rect(ui_command_scissor(clip(700.0f, 10.0f, 800.0f, 20.0f), TARGET), {0, 0, 0, 0}));
        CHECK(ui_command_scissor(clip(0.0f, 0.0f, 10.0f, 10.0f), math::urect{}).is_empty());
    }

    TEST_CASE("ui_draw_list - a NaN or infinite edge is refused rather than drawn unclipped") {
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const f32 infinity = std::numeric_limits<f32>::infinity();
        CHECK(ui_command_scissor(clip(nan, 0.0f, 10.0f, 10.0f), TARGET).is_empty());
        CHECK(ui_command_scissor(clip(0.0f, nan, 10.0f, 10.0f), TARGET).is_empty());
        CHECK(ui_command_scissor(clip(0.0f, 0.0f, nan, 10.0f), TARGET).is_empty());
        CHECK(ui_command_scissor(clip(0.0f, 0.0f, 10.0f, nan), TARGET).is_empty());
        // Infinite edges are only far away: they clamp to the bounds.
        CHECK(same_rect(ui_command_scissor(clip(-infinity, 0.0f, infinity, 10.0f), TARGET), {0, 0, 640, 10}));
    }

    TEST_CASE("ui_draw_list - the scissor stays inside a viewport that does not start at the origin") {
        // A split-screen pane (13.4): the right half of the target.
        const math::urect pane = {320, 0, 320, 360};
        CHECK(same_rect(ui_command_scissor(clip(300.0f, 10.0f, 340.5f, 20.0f), pane), {320, 10, 21, 10}));
        CHECK(same_rect(ui_command_scissor(clip(0.0f, 0.0f, 1000.0f, 1000.0f), pane), pane));
        CHECK(ui_command_scissor(clip(0.0f, 0.0f, 320.0f, 360.0f), pane).is_empty());
        // Bounds whose far edge a float cannot hold exactly still bound the result.
        const math::urect far = {0xFFFFFF00u, 0, 0xFFu, 4};
        const math::urect result = ui_command_scissor(clip(0.0f, 0.0f, 1.0e30f, 4.0f), far);
        CHECK(result.x >= far.x);
        CHECK(u64{result.x} + result.width <= u64{far.x} + far.width);
    }

    TEST_CASE("ui_draw_list - UI draws only into display-referred targets") {
        CHECK(ui_target_is_display_referred(rhi::texture_format::RGBA8_UNORM));
        CHECK(ui_target_is_display_referred(rhi::texture_format::BGRA8_UNORM));
        CHECK_FALSE(ui_target_is_display_referred(rhi::texture_format::RGBA8_SRGB));
        CHECK_FALSE(ui_target_is_display_referred(rhi::texture_format::BGRA8_SRGB));
        CHECK_FALSE(ui_target_is_display_referred(rhi::texture_format::RGBA16_FLOAT));
        CHECK_FALSE(ui_target_is_display_referred(rhi::texture_format::UNKNOWN));
    }

    TEST_CASE("ui_draw_list - clear empties the list, returns it to the swapchain and keeps its capacity") {
        ui_draw_list list = {};
        list.target = render_target_id::from_u64((u64{1} << 32) | 3u);
        list.viewport = math::urect{1, 2, 3, 4};
        list.vertices.resize(64);
        list.indices.resize(96);
        list.commands.resize(5);
        const usize vertexCapacity = list.vertices.capacity();
        const usize indexCapacity = list.indices.capacity();
        const usize commandCapacity = list.commands.capacity();
        list.clear();
        CHECK_FALSE(list.target.is_valid());
        CHECK(list.viewport.is_empty());
        CHECK(list.vertices.empty());
        CHECK(list.indices.empty());
        CHECK(list.commands.empty());
        CHECK(list.vertices.capacity() == vertexCapacity);
        CHECK(list.indices.capacity() == indexCapacity);
        CHECK(list.commands.capacity() == commandCapacity);
    }

    TEST_CASE("ui_draw_list - a list is not the game picture's until extraction marks it, and clear forgets it") {
        ui_draw_list list = {};
        CHECK_FALSE(list.gamePicture);
        list.gamePicture = true;
        list.target = render_target_id::from_u64((u64{1} << 32) | 5u);
        list.clear();
        CHECK_FALSE(list.gamePicture);
        CHECK_FALSE(list.target.is_valid());
    }

    TEST_CASE("ui_draw_list - COVERAGE_TEXT follows SDF_TEXT, in the order of the UI's draw materials") {
        CHECK(static_cast<u32>(ui_material::SOLID) == 0);
        CHECK(static_cast<u32>(ui_material::IMAGE) == 1);
        CHECK(static_cast<u32>(ui_material::SDF_TEXT) == 2);
        CHECK(static_cast<u32>(ui_material::COVERAGE_TEXT) == 3);
    }

    TEST_CASE("ui_draw_list - a command defaults to an empty SOLID draw and a vertex to 24 bytes") {
        const ui_draw_command command = {};
        CHECK(command.material == ui_material::SOLID);
        CHECK(command.indexCount == 0);
        CHECK(command.edgeGain == 0.0f);
        CHECK_FALSE(command.texture.is_valid());
        CHECK(sizeof(ui_vertex) == 24);
        CHECK(static_cast<u32>(ui_material::SDF_TEXT) == 2);
        CHECK(UI_MAX_EDGE_GAIN == 1048576.0f);
    }
}
