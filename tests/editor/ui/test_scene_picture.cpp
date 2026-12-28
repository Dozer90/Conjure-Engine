#include "conjure/testing/doctest.h"

#include "ui/picture_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "editor/ui/scene_picture.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/editor/editor_camera.h"
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/texture_format.h"
    #include "editor/core/scene_view.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

// editor/ui/scene_picture.h (docs/design/04_editor.md 3.10, 3.14): the picture the Scene and Game panels share.
// The target follows the rectangle in framebuffer pixels every frame, a splitter drag included, a texture is handed out
// to be drawn (shown_texture) only while it names the live target's colour texture in the ImGui renderer that holds
// it, and the registration is given back when the picture goes. The panels draw it (the Scene panel through
// kit::picture: test_viewport_panel.cpp). Everything runs on the null device, through a renderer with a null
// swapchain where an ImGui renderer is needed.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    [[nodiscard]] renderer::render_view any_view() {
        return make_editor_camera_view(editor_camera{}, {}, true);
    }

    /// <summary>
    /// One frame: the rectangle at (40, 30) of 'size', the picture rendered with 'instance'; true when it hands out a
    /// texture to draw, which is then always its registered one.
    /// </summary>
    bool picture_frame(
      imgui_frame_scope &scope,
      scene_picture &picture,
      renderer::renderer *instance,
      const math::vec2 &size
    ) {
        scope.begin_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f), ImGuiCond_Always);
        ImGui::Begin("picture");
        picture.set_rectangle(math::vec2(40.0f, 30.0f), size);
        (void) picture.render(instance, any_view());
        const u64 shown = picture.shown_texture();
        ImGui::End();
        scope.end_frame();
        if (shown != 0) {
            CHECK(shown == picture.texture_id());
        }
        return shown != 0;
    }
}

TEST_SUITE("editor/ui/scene_picture") {

    TEST_CASE("scene_picture - queues and shows nothing without a renderer or before its rectangle is known") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        scene_picture picture("test");
        CHECK_FALSE(picture.has_rectangle());
        CHECK_FALSE(picture.has_target());
        CHECK(picture.target_id() == 0);
        // No rectangle yet: nothing to size a target to.
        CHECK_FALSE(picture.render(&fixture.window_renderer(), any_view()));
        CHECK(fixture.window_renderer().submitted_view_count() == 0);
        scope.begin_frame();
        ImGui::Begin("picture");
        CHECK(picture.shown_texture() == 0);
        picture.set_rectangle(math::vec2(10.0f, 10.0f), math::vec2(64.0f, 32.0f));
        // No renderer (the editor's headless start).
        CHECK_FALSE(picture.render(nullptr, any_view()));
        CHECK(picture.shown_texture() == 0);
        ImGui::End();
        scope.end_frame();
        CHECK(picture.views_submitted() == 0);
        CHECK(picture.texture_id() == 0);
        CHECK_FALSE(picture.has_target());
    }

    TEST_CASE("scene_picture - draws into a target of the rectangle's framebuffer pixels and shows it") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(2.0f, 1.5f);
        renderer::renderer &instance = fixture.window_renderer();
        const u32 texturesBefore = instance.imgui()->texture_count();
        {
            scene_picture picture("test");
            CHECK(picture_frame(scope, picture, &instance, math::vec2(160.0f, 90.0f)));
            CHECK(picture.has_target());
            CHECK(picture.target_size() == math::uvec2(320, 135));
            CHECK(picture.views_submitted() == 1);
            CHECK(instance.submitted_view_count() == 1);
            REQUIRE(picture.texture_id() != 0);
            CHECK(instance.imgui()->texture_count() == texturesBefore + 1);
            CHECK(picture.shown_texture() == picture.texture_id());
            fixture.end_frame();
            const renderer::render_scene *drawn = fixture.last_window_scene();
            REQUIRE(drawn != nullptr);
            REQUIRE(drawn->views.size() == 1);
            CHECK(drawn->views[0].target.to_u64() == picture.target_id());
            CHECK(instance.stats().viewsRendered == 1);

            // A logical size of zero still makes a one-pixel target: a collapsed panel keeps a picture.
            CHECK(picture_frame(scope, picture, &instance, math::vec2(0.0f, 0.0f)));
            CHECK(picture.target_size() == math::uvec2(2, 2));
            fixture.end_frame();
        }
        // The registration is given back with the picture.
        CHECK(instance.imgui()->texture_count() == texturesBefore);
    }

    TEST_CASE("scene_picture - changing coverage renews the ImGui registration without replacing the target") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &instance = fixture.window_renderer();
        scene_picture picture("test");
        const auto draw = [&](renderer::view_flags flags) {
            scope.begin_frame();
            picture.set_rectangle(math::vec2(40.0f, 30.0f), math::vec2(160.0f, 90.0f));
            renderer::render_view view = any_view();
            view.flags = flags;
            REQUIRE(picture.render(&instance, view));
            scope.end_frame();
            fixture.end_frame();
            return picture.shown_texture();
        };
        const u64 opaque = draw(renderer::view_flags::NONE);
        REQUIRE(opaque != 0);
        const u64 target = picture.target_id();
        const u32 registered = instance.imgui()->texture_count();
        const u64 transparent = draw(renderer::view_flags::KEEP_COVERAGE_ALPHA);
        REQUIRE(transparent != 0);
        CHECK(transparent != opaque);
        CHECK(draw(renderer::view_flags::KEEP_COVERAGE_ALPHA) == transparent);
        CHECK(draw(renderer::view_flags::NONE) != transparent);
        CHECK(picture.target_id() == target);
        CHECK(instance.imgui()->texture_count() == registered);
    }

    TEST_CASE("scene_picture - prepare keeps the target and its texture and queues no view") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &instance = fixture.window_renderer();
        scene_picture picture("test");
        CHECK_FALSE(picture.prepare(&instance));
        scope.begin_frame();
        picture.set_rectangle(math::vec2(40.0f, 30.0f), math::vec2(160.0f, 90.0f));
        CHECK(picture.prepare(&instance));
        scope.end_frame();
        CHECK(picture.has_target());
        CHECK(picture.target_size() == math::uvec2(160, 90));
        CHECK(picture.texture_id() != 0);
        CHECK(picture.views_submitted() == 0);
        CHECK(instance.submitted_view_count() == 0);
        fixture.end_frame();
        CHECK(instance.stats().viewsRendered == 0);
    }

    TEST_CASE("scene_picture - draws into a target of the colour format it was made with") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &instance = fixture.window_renderer();
        // The Scene panel's picture keeps the default; the Game panel's asks for the display-referred format.
        scene_picture scenePicture("scene");
        scene_picture gamePicture("game", picture_format::RGBA8_UNORM);
        CHECK(scenePicture.format() == picture_format::RGBA8_SRGB);
        CHECK(gamePicture.format() == picture_format::RGBA8_UNORM);
        CHECK(picture_frame(scope, scenePicture, &instance, math::vec2(64.0f, 32.0f)));
        CHECK(picture_frame(scope, gamePicture, &instance, math::vec2(64.0f, 32.0f)));
        const renderer::render_target *sceneTarget =
          instance.get_render_target(renderer::render_target_id::from_u64(scenePicture.target_id()));
        const renderer::render_target *gameTarget =
          instance.get_render_target(renderer::render_target_id::from_u64(gamePicture.target_id()));
        REQUIRE(sceneTarget != nullptr);
        REQUIRE(gameTarget != nullptr);
        CHECK(sceneTarget->desc().colourFormat == rhi::texture_format::RGBA8_SRGB);
        CHECK(gameTarget->desc().colourFormat == rhi::texture_format::RGBA8_UNORM);
        fixture.end_frame();
    }

    TEST_CASE("scene_picture - a framebuffer scale that is not a positive number sizes the target a pixel a unit") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &instance = fixture.window_renderer();
        scene_picture picture("test");
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(0.0f, -1.0f);
        CHECK(picture_frame(scope, picture, &instance, math::vec2(64.0f, 32.0f)));
        CHECK(picture.target_size() == math::uvec2(64, 32));
        fixture.end_frame();
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    }

    TEST_CASE("scene_picture - the target follows the rectangle in the same frame while the left button is down") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &instance = fixture.window_renderer();
        scene_picture picture("test");
        (void) picture_frame(scope, picture, &instance, math::vec2(100.0f, 100.0f));
        CHECK(picture.target_size() == math::uvec2(100, 100));
        const u64 target = picture.target_id();
        const u64 texture = picture.texture_id();
        const u32 textures = instance.imgui()->texture_count();
        REQUIRE(texture != 0);
        // A splitter drag: the rectangle grows while the button is held, and each frame's target has that frame's
        // size, so the picture is never stretched.
        scope.set_mouse(math::vec2(5.0f, 5.0f), true);
        CHECK(picture_frame(scope, picture, &instance, math::vec2(200.0f, 100.0f)));
        CHECK(picture.target_size() == math::uvec2(200, 100));
        CHECK(picture_frame(scope, picture, &instance, math::vec2(240.0f, 100.0f)));
        CHECK(picture.target_size() == math::uvec2(240, 100));
        scope.set_mouse(math::vec2(5.0f, 5.0f), false);
        CHECK(picture_frame(scope, picture, &instance, math::vec2(240.0f, 100.0f)));
        CHECK(picture.target_size() == math::uvec2(240, 100));
        // Resized in place: the target and its colour texture, and so the registration, are the same.
        CHECK(picture.target_id() == target);
        CHECK(picture.texture_id() == texture);
        CHECK(instance.imgui()->texture_count() == textures);
        CHECK(picture.shown_texture() == texture);
        CHECK(picture.views_submitted() == 4);
        fixture.end_frame();
    }

    TEST_CASE("scene_picture - a target made again gets its new colour texture registered") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &instance = fixture.window_renderer();
        scene_picture picture("test");
        (void) picture_frame(scope, picture, &instance, math::vec2(64.0f, 64.0f));
        const u64 firstTexture = picture.texture_id();
        const u32 textures = instance.imgui()->texture_count();
        fixture.end_frame();
        // Destroyed behind the picture's back: the next render makes a new target with a new colour texture,
        // and the old handle, which would now draw the font atlas, is let go.
        instance.destroy_render_target(renderer::render_target_id::from_u64(picture.target_id()));
        CHECK(picture.shown_texture() == 0);
        CHECK(picture_frame(scope, picture, &instance, math::vec2(64.0f, 64.0f)));
        CHECK(picture.has_target());
        CHECK(picture.texture_id() != 0);
        CHECK(picture.texture_id() != firstTexture);
        CHECK(instance.imgui()->texture_count() == textures);
        CHECK(picture.shown_texture() == picture.texture_id());
        fixture.end_frame();
    }

    TEST_CASE("scene_picture - a renderer without an ImGui renderer draws the view and shows nothing") {
        editor_test::picture_editor fixture = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        renderer::renderer &windowRenderer = fixture.window_renderer();
        const u32 texturesBefore = windowRenderer.imgui()->texture_count();
        {
            scene_picture picture("test");
            CHECK_FALSE(picture_frame(scope, picture, &fixture.engine_renderer(), math::vec2(64.0f, 64.0f)));
            CHECK(picture.has_target());
            CHECK(picture.views_submitted() == 1);
            CHECK(picture.texture_id() == 0);
            fixture.end_frame();
            CHECK(fixture.engine_renderer().stats().viewsRendered == 1);

            // Registered with the window's ImGui renderer, then moved to a renderer without one (what an engine
            // restart looks like): the texture of the other renderer is never drawn, and the destructor leaves
            // that ImGui renderer alone, since it cannot tell whether it is still alive.
            CHECK(picture_frame(scope, picture, &windowRenderer, math::vec2(64.0f, 64.0f)));
            CHECK(windowRenderer.imgui()->texture_count() == texturesBefore + 1);
            CHECK_FALSE(picture_frame(scope, picture, &fixture.engine_renderer(), math::vec2(64.0f, 64.0f)));
            fixture.end_frame();
        }
        CHECK(windowRenderer.imgui()->texture_count() == texturesBefore + 1);
    }
}

#endif
