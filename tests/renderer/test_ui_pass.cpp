#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "renderer_test_support.h"

#include "conjure/renderer/limits.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/ui_draw_list.h"

#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/native_window.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/swapchain.h"
#include "conjure/rhi/texture_format.h"

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// The game UI's draw path on the null device (docs/design/19_ui_system.md 13.2-13.4, 13.8): a UI list into a
// display-referred target adds ui_pass after the blit of the last view into that target and sets the graphics state
// once per drawn command (the scissor of each is ui_command_scissor, proved in test_ui_draw_list.cpp; the null device
// keeps no scissor log); a list naming an RGBA8_SRGB target is refused with one WARN naming
// UI_TARGET_NOT_DISPLAY_REFERRED; the same two hold for a list into the swapchain's back buffer; a view without UI
// has no ui_pass; bad lists and commands are counted, never drawn, and the rest of a list draws; text waits for its
// glyph page; glyph pages upload whole and are rewritten in place; and a steady frame with UI allocates nothing.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::renderer_support;

namespace {

    constexpr math::uvec2 TARGET_SIZE = math::uvec2(64, 32);
    constexpr std::string_view REFUSAL = "UI_TARGET_NOT_DISPLAY_REFERRED";

    [[nodiscard]] render_view ui_view(render_target_id target) {
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 5.0f), math::vec3(0.0f), target);
        view.flags = view_flags::SKIP_SHADOWS;
        return view;
    }

    /// <summary>
    /// A list of 'quads' solid quads into 'target', one command each, every one inside the target.
    /// </summary>
    void add_quads(render_scene &scene, render_target_id target, u32 quads) {
        ui_draw_list &list = scene.add_ui_list();
        list.target = target;
        for (u32 quad = 0; quad < quads; ++quad) {
            const f32 left = static_cast<f32>(quad * 4);
            const u32 first = static_cast<u32>(list.vertices.size());
            const u32 colour = 0xFF20C0FFu;
            list.vertices.push_back({math::vec2(left, 0.0f), math::vec2(0.0f), colour, 0});
            list.vertices.push_back({math::vec2(left + 4.0f, 0.0f), math::vec2(0.0f), colour, 0});
            list.vertices.push_back({math::vec2(left + 4.0f, 4.0f), math::vec2(0.0f), colour, 0});
            list.vertices.push_back({math::vec2(left, 4.0f), math::vec2(0.0f), colour, 0});
            const u32 firstIndex = static_cast<u32>(list.indices.size());
            for (const u32 corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
                list.indices.push_back(first + corner);
            }
            ui_draw_command command = {};
            command.clip = math::rect{math::vec2(left, 0.0f), math::vec2(left + 4.0f, 4.0f)};
            command.firstIndex = firstIndex;
            command.indexCount = 6;
            list.commands.push_back(command);
        }
    }

    /// <summary>
    /// Renders one frame on fresh null-device counters and returns the graphics states it set.
    /// </summary>
    [[nodiscard]] u32 graphics_states_of_frame(headless_renderer &fixture, render_scene &scene) {
        ++scene.frameIndex;
        fixture.device->reset_null_stats();
        REQUIRE(fixture->render(scene).has_value());
        const std::optional<rhi::null_device_stats> stats = fixture.device->null_stats();
        REQUIRE(stats.has_value());
        return stats->graphicsStateChanges;
    }

    /// <summary>
    /// The position of the n-th executed pass named 'name' (0: the first), or nullopt.
    /// </summary>
    [[nodiscard]] std::optional<usize> pass_index(
      const render_stats &stats,
      std::string_view name,
      u32 occurrence = 0
    ) {
        for (usize index = 0; index < stats.passNames.size(); ++index) {
            if (name == stats.passNames[index]) {
                if (occurrence == 0) {
                    return index;
                }
                --occurrence;
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// A validated null device, its shader library, a null swapchain of the given format and a renderer presenting
    /// to it, destroyed in reverse order (the make_presenting_renderer of test_renderer_failures.cpp, with a format).
    /// </summary>
    struct ui_presenting_renderer {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<rhi::shader_library> shaders = nullptr;
        std::unique_ptr<rhi::swapchain> swapchain = nullptr;
        std::unique_ptr<renderer_type> instance = nullptr;
    };

    /// <summary>
    /// Creates the four objects of a ui_presenting_renderer whose back buffers are 'format', or fails the case.
    /// </summary>
    [[nodiscard]] ui_presenting_renderer make_ui_presenting_renderer(rhi::texture_format format) {
        ui_presenting_renderer created = {};
        created.device = make_device();
        created.shaders = open_shaders(*created.device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = TARGET_SIZE.x;
        swapchainDesc.height = TARGET_SIZE.y;
        swapchainDesc.format = format;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *created.device,
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        created.swapchain = std::move(swapchain).value();
        renderer_desc desc = headless_desc(*created.device, *created.shaders);
        desc.swapchain = created.swapchain.get();
        core::result<std::unique_ptr<renderer_type>> instance = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(instance);
        created.instance = std::move(instance).value();
        return created;
    }

    /// <summary>
    /// Renders one frame of a presenting renderer on fresh null-device counters and returns the graphics states it
    /// set.
    /// </summary>
    [[nodiscard]] u32 presented_graphics_states_of_frame(ui_presenting_renderer &fixture, render_scene &scene) {
        ++scene.frameIndex;
        fixture.device->reset_null_stats();
        REQUIRE(fixture.instance->render(scene).has_value());
        const std::optional<rhi::null_device_stats> stats = fixture.device->null_stats();
        REQUIRE(stats.has_value());
        return stats->graphicsStateChanges;
    }

    [[nodiscard]] u32 render_frames(renderer_type &instance, render_scene &scene, u32 count) {
        u32 rendered = 0;
        for (u32 frame = 0; frame < count; ++frame) {
            ++scene.frameIndex;
            if (instance.render(scene).has_value()) {
                ++rendered;
            }
        }
        return rendered;
    }
}

TEST_SUITE("renderer/ui_pass") {

    TEST_CASE("ui_pass - a UI list into an RGBA8_UNORM target draws after the blit, one graphics state per command") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        const u32 withoutUi = graphics_states_of_frame(fixture, scene);
        CHECK_FALSE(fixture->stats().executed("ui_pass"));
        const u32 drawCallsWithoutUi = fixture->stats().drawCalls;

        add_quads(scene, target, 3);
        // A fourth command clipped away entirely: no scissor, no state, no draw.
        ui_draw_command hidden = scene.uiLists[0].commands[0];
        hidden.clip = math::rect{math::vec2(100.0f, 100.0f), math::vec2(120.0f, 120.0f)};
        scene.uiLists[0].commands.push_back(hidden);
        const u32 withUi = graphics_states_of_frame(fixture, scene);
        const render_stats &stats = fixture->stats();
        CHECK(withUi == withoutUi + 3);
        CHECK(stats.drawCalls == drawCallsWithoutUi + 3);
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.uiListsRefused == 0);
        CHECK(stats.uiCommandsRefused == 0);
        CHECK(stats.count("ui_pass") == 1);
        const std::optional<usize> blit = pass_index(stats, "blit");
        const std::optional<usize> ui = pass_index(stats, "ui_pass");
        REQUIRE(blit.has_value());
        REQUIRE(ui.has_value());
        CHECK(*ui == *blit + 1);
        CHECK(*ui + 1 == stats.passNames.size());
        CHECK(warning_count(logs, "UI") == 0);
    }

    TEST_CASE("ui_pass - a list into an RGBA8_SRGB target is refused with one WARN until a frame without it") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_SRGB);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        add_quads(scene, target, 2);
        for (u32 frame = 0; frame < 3; ++frame) {
            ++scene.frameIndex;
            REQUIRE(fixture->render(scene).has_value());
            CHECK(fixture->stats().uiListsRefused == 1);
            CHECK(fixture->stats().uiListsDrawn == 0);
            CHECK_FALSE(fixture->stats().executed("ui_pass"));
        }
        CHECK(warning_count(logs, REFUSAL) == 1);
        CHECK(warning_count(logs, "RGBA8_SRGB") == 1);

        // A frame without the list re-arms the warning; the list's return logs it again.
        scene.uiListCount = 0;
        ++scene.frameIndex;
        REQUIRE(fixture->render(scene).has_value());
        CHECK(fixture->stats().uiListsRefused == 0);
        add_quads(scene, target, 1);
        ++scene.frameIndex;
        REQUIRE(fixture->render(scene).has_value());
        CHECK(warning_count(logs, REFUSAL) == 2);
    }

    TEST_CASE("ui_pass - a UI list into an RGBA8_UNORM swapchain draws after the blit, one graphics state per "
              "command") {
        // The game's window: the view and the list name no target, so both go to the swapchain's back buffer.
        log_capture logs = {};
        ui_presenting_renderer fixture = make_ui_presenting_renderer(rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(render_target_id()));
        const u32 withoutUi = presented_graphics_states_of_frame(fixture, scene);
        CHECK(fixture.instance->stats().viewsRendered == 1);
        CHECK_FALSE(fixture.instance->stats().executed("ui_pass"));
        const u32 drawCallsWithoutUi = fixture.instance->stats().drawCalls;

        add_quads(scene, render_target_id(), 3);
        const u32 withUi = presented_graphics_states_of_frame(fixture, scene);
        const render_stats &stats = fixture.instance->stats();
        CHECK(stats.viewsRendered == 1);
        CHECK(withUi == withoutUi + 3);
        CHECK(stats.drawCalls == drawCallsWithoutUi + 3);
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.uiListsRefused == 0);
        CHECK(stats.uiCommandsRefused == 0);
        CHECK(stats.count("ui_pass") == 1);
        const std::optional<usize> blit = pass_index(stats, "blit");
        const std::optional<usize> ui = pass_index(stats, "ui_pass");
        REQUIRE(blit.has_value());
        REQUIRE(ui.has_value());
        CHECK(*ui == *blit + 1);
        CHECK(warning_count(logs, "UI") == 0);
    }

    TEST_CASE("ui_pass - a list into an RGBA8_SRGB swapchain is refused with one WARN") {
        log_capture logs = {};
        ui_presenting_renderer fixture = make_ui_presenting_renderer(rhi::texture_format::RGBA8_SRGB);
        render_scene scene = {};
        scene.views.push_back(ui_view(render_target_id()));
        add_quads(scene, render_target_id(), 2);
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            ++scene.frameIndex;
            REQUIRE(fixture.instance->render(scene).has_value());
            CHECK(fixture.instance->stats().viewsRendered == 1);
            CHECK(fixture.instance->stats().uiListsRefused == 1);
            CHECK(fixture.instance->stats().uiListsDrawn == 0);
            CHECK_FALSE(fixture.instance->stats().executed("ui_pass"));
        }
        CHECK(warning_count(logs, REFUSAL) == 1);
        CHECK(warning_count(logs, "RGBA8_SRGB") == 1);
    }

    TEST_CASE("ui_pass - a view without UI has no ui_pass and its pass count is unchanged") {
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        const render_target_id other = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        scene.views.push_back(ui_view(other));
        ++scene.frameIndex;
        REQUIRE(fixture->render(scene).has_value());
        const u32 passesWithoutUi = static_cast<u32>(fixture->stats().passNames.size());
        CHECK_FALSE(fixture->stats().executed("ui_pass"));

        // UI into the second target only: one more pass, in that view's graph alone.
        add_quads(scene, other, 1);
        ++scene.frameIndex;
        REQUIRE(fixture->render(scene).has_value());
        CHECK(fixture->stats().passNames.size() == passesWithoutUi + 1);
        CHECK(fixture->stats().count("ui_pass") == 1);
        CHECK(*pass_index(fixture->stats(), "ui_pass") > *pass_index(fixture->stats(), "blit", 1));
        CHECK(fixture->stats().passNames.size() <= MAX_VIEWS * MAX_PASSES_PER_VIEW);
    }

    TEST_CASE("ui_pass - a list draws once, after the blit of the last view into its target") {
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        // Split screen (13.4): two views into one target, each over half of it.
        render_view left = ui_view(target);
        left.viewport = math::urect{0, 0, 32, 32};
        render_view right = ui_view(target);
        right.viewport = math::urect{32, 0, 32, 32};
        scene.views.push_back(left);
        scene.views.push_back(right);
        add_quads(scene, target, 2);
        ++scene.frameIndex;
        REQUIRE(fixture->render(scene).has_value());
        const render_stats &stats = fixture->stats();
        CHECK(stats.viewsRendered == 2);
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.count("ui_pass") == 1);
        CHECK(*pass_index(stats, "ui_pass") == *pass_index(stats, "blit", 1) + 1);
    }

    TEST_CASE("ui_pass - a list for a target no view renders into is refused and warned about once") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        const render_target_id unseen = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        add_quads(scene, unseen, 1);
        add_quads(scene, render_target_id(), 1);   // the swapchain of a headless renderer
        for (u32 frame = 0; frame < 2; ++frame) {
            ++scene.frameIndex;
            REQUIRE(fixture->render(scene).has_value());
            CHECK(fixture->stats().uiListsRefused == 2);
            CHECK_FALSE(fixture->stats().executed("ui_pass"));
        }
        CHECK(warning_count(logs, "no view renders into") == 1);
    }

    TEST_CASE("ui_pass - a command with an index past its list's vertices is refused and the rest of the list draws") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        const u32 withoutUi = graphics_states_of_frame(fixture, scene);
        add_quads(scene, target, 2);
        scene.uiLists[0].indices[4] = 8;   // in the first command's range; two quads hold vertices 0 to 7
        const u32 withUi = graphics_states_of_frame(fixture, scene);
        CHECK(withUi == withoutUi + 1);
        CHECK(fixture->stats().uiCommandsRefused == 1);
        CHECK(fixture->stats().uiListsRefused == 0);
        CHECK(fixture->stats().uiListsDrawn == 1);
        CHECK(warning_count(logs, "UI command(s) refused") == 1);
    }

    TEST_CASE("ui_pass - a list without indices or vertices draws nothing and writes no empty buffer range") {
        // The validated null device logs an ERROR for command-list misuse, which fails a case holding a log_capture.
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        const u32 withoutUi = graphics_states_of_frame(fixture, scene);

        // One command and no arrays: nothing can draw, so the list is skipped and no ui_pass joins the graph.
        ui_draw_list &empty = scene.add_ui_list();
        empty.target = target;
        empty.commands.push_back(ui_draw_command{});
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi);
        CHECK_FALSE(fixture->stats().executed("ui_pass"));
        CHECK(fixture->stats().uiListsRefused == 0);
        CHECK(fixture->stats().uiCommandsRefused == 0);

        // Indices but no vertex: the pass runs, writes only the indices and refuses the command.
        empty.indices = {0, 1, 2};
        empty.commands[0].indexCount = 3;
        empty.commands[0].clip = math::rect{math::vec2(0.0f), math::vec2(8.0f)};
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi);
        CHECK(fixture->stats().executed("ui_pass"));
        CHECK(fixture->stats().uiListsDrawn == 1);
        CHECK(fixture->stats().uiCommandsRefused == 1);
        CHECK(warning_count(logs, "UI command(s) refused") == 1);
    }

    TEST_CASE("ui_pass - an SDF_TEXT command draws nothing until its page is ready, an IMAGE samples white") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        const u32 withoutUi = graphics_states_of_frame(fixture, scene);

        // White reads as the inside of every glyph: drawn, each quad would be a solid box in the text colour.
        add_quads(scene, target, 2);
        ui_draw_command &text = scene.uiLists[0].commands[0];
        text.material = ui_material::SDF_TEXT;
        text.texture = gpu_texture_id();
        text.edgeGain = 0.25f;
        ui_draw_command &image = scene.uiLists[0].commands[1];
        image.material = ui_material::IMAGE;
        image.texture = gpu_texture_id();
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi + 1);
        CHECK(fixture->stats().uiListsDrawn == 1);
        CHECK(fixture->stats().uiCommandsRefused == 0);
        CHECK(warning_count(logs, "UI") == 0);
    }

    TEST_CASE("ui_pass - commands with a bad range, material or edge gain are refused and the rest draw") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        add_quads(scene, target, 1);
        // The SDF_TEXT commands read a ready page, so only their edge gain decides whether they draw.
        const std::vector<std::byte> pixels(4 * 4, std::byte{128});
        const gpu_texture_id page = fixture->upload_glyph_page(test_asset_id(45), 4, 4, pixels);
        const u32 withoutBad = graphics_states_of_frame(fixture, scene);
        const u32 drawCalls = fixture->stats().drawCalls;

        ui_draw_list &list = scene.uiLists[0];
        const ui_draw_command good = list.commands[0];
        ui_draw_command pastEnd = good;
        pastEnd.firstIndex = 4;                         // 4 + 6 > the list's 6 indices
        ui_draw_command unknownMaterial = good;
        unknownMaterial.material = static_cast<ui_material>(9);
        ui_draw_command notFinite = good;
        notFinite.material = ui_material::SDF_TEXT;
        notFinite.texture = page;
        notFinite.edgeGain = std::numeric_limits<f32>::quiet_NaN();
        ui_draw_command negative = notFinite;
        negative.edgeGain = -1.0f;
        ui_draw_command tooSteep = notFinite;
        tooSteep.edgeGain = UI_MAX_EDGE_GAIN;
        ui_draw_command steepest = notFinite;
        steepest.edgeGain = 1048575.0f;                 // the largest gain below the bound draws
        ui_draw_command remainder = good;
        remainder.indexCount = 5;                       // one whole triangle, two indices ignored
        list.commands.insert(
          list.commands.end(),
          {pastEnd, unknownMaterial, notFinite, negative, tooSteep, steepest, remainder}
        );
        for (u32 frame = 0; frame < 2; ++frame) {
            const u32 withBad = graphics_states_of_frame(fixture, scene);
            CHECK(fixture->stats().uiCommandsRefused == 5);
            CHECK(withBad == withoutBad + 2);
            CHECK(fixture->stats().drawCalls == drawCalls + 2);
            CHECK(fixture->stats().uiListsDrawn == 1);
        }
        CHECK(warning_count(logs, "UI command(s) refused") == 1);
    }

    TEST_CASE("ui_pass - a glyph page uploads whole, a command draws from it, a page of the same size is rewritten in "
              "place and a bad size is refused") {
        log_capture logs = {};
        headless_renderer fixture = make_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        const u32 withoutUi = graphics_states_of_frame(fixture, scene);

        const std::vector<std::byte> pixels(16 * 8, std::byte{128});
        const gpu_texture_id page = fixture->upload_glyph_page(test_asset_id(41), 16, 8, pixels);
        CHECK(page.is_valid());
        CHECK(fixture->find_texture(test_asset_id(41)) == page);
        CHECK(fixture->pending_upload_count() == 1);

        add_quads(scene, target, 1);
        scene.uiLists[0].commands[0].material = ui_material::SDF_TEXT;
        scene.uiLists[0].commands[0].texture = page;
        scene.uiLists[0].commands[0].edgeGain = 0.25f;
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi + 1);
        CHECK(fixture->stats().uploadsCompleted == 1);
        CHECK(fixture->stats().fallbacksUsed == 0);
        CHECK(fixture->stats().uiListsDrawn == 1);
        CHECK(fixture->stats().uiCommandsRefused == 0);
        CHECK(fixture.device->null_stats()->texturesCreated >= 1);
        // The textures a frame with this scene creates by itself (none once the renderer is warm).
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi + 1);
        const u32 steadyTextures = fixture.device->null_stats()->texturesCreated;

        // Uploaded again under the same asset at the same size: the same id, written into the same texture.
        const std::vector<std::byte> rewritten(16 * 8, std::byte{200});
        CHECK(fixture->upload_glyph_page(test_asset_id(41), 16, 8, rewritten) == page);
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi + 1);
        CHECK(fixture->stats().uploadsCompleted == 1);
        CHECK(fixture->stats().fallbacksUsed == 0);
        CHECK(fixture.device->null_stats()->texturesCreated == steadyTextures);

        // At a new size: the same id, a new texture, and the text still draws from it.
        const std::vector<std::byte> larger(32 * 8, std::byte{64});
        CHECK(fixture->upload_glyph_page(test_asset_id(41), 32, 8, larger) == page);
        CHECK(graphics_states_of_frame(fixture, scene) == withoutUi + 1);
        CHECK(fixture->stats().uploadsCompleted == 1);
        CHECK(fixture->stats().fallbacksUsed == 0);
        CHECK(fixture.device->null_stats()->texturesCreated == steadyTextures + 1);

        CHECK_FALSE(fixture->upload_glyph_page(test_asset_id(42), 0, 8, pixels).is_valid());
        CHECK_FALSE(fixture->upload_glyph_page(test_asset_id(43), 16, 4, pixels).is_valid());
        const std::vector<std::byte> wide(texture_asset::MAX_DIMENSION + 1, std::byte{0});
        const u32 tooWide = texture_asset::MAX_DIMENSION + 1;
        CHECK_FALSE(fixture->upload_glyph_page(test_asset_id(44), tooWide, 1, wide).is_valid());
        CHECK(warning_count(logs, "upload_glyph_page") == 3);
    }

    TEST_CASE("ui_pass - a steady frame with UI allocates nothing") {
        log_capture logs = {};
        headless_renderer fixture = make_raw_headless_renderer();
        const render_target_id target = make_target(*fixture, TARGET_SIZE, false, rhi::texture_format::RGBA8_UNORM);
        render_scene scene = {};
        scene.views.push_back(ui_view(target));
        add_quads(scene, target, 4);
        add_quads(scene, target, 2);
        CHECK(render_frames(*fixture, scene, 2) == 2);
        CHECK(fixture->stats().uiListsDrawn == 2);

        u32 rendered = 0;
        CONJURE_CHECK_NO_ALLOCATIONS(rendered = render_frames(*fixture, scene, 8));
        CHECK(rendered == 8);
        CHECK(fixture->stats().uiListsDrawn == 2);
        CHECK(fixture->stats().count("ui_pass") == 1);
    }
}
