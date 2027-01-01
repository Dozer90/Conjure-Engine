#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "renderer_test_support.h"

#include "conjure/renderer/imgui_renderer.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"

// imgui_renderer.h (docs/design/02_renderer.md 3.11, R16): the Dear ImGui backend, compiled in
// editor builds only. The ImGui context is created here (renderer_imgui_frame_support.h) because the engine's
// imgui_layer (which owns it in production) belongs to another module; <imgui.h> and <nvrhi/nvrhi.h> are the
// sanctioned third-party includes of this test file and its frame helpers.

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "renderer_imgui_frame_support.h"

#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/swapchain.h"
#include "conjure/rhi/texture_format.h"

#include <imgui.h>
#include <nvrhi/nvrhi.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::imgui_frame_support;
using namespace conjure::testing::renderer_support;

namespace {
    // The size of the backends' target and of the ImGui display.
    constexpr u32 TARGET_WIDTH = 256;
    constexpr u32 TARGET_HEIGHT = 128;

    /// <summary>
    /// An ImGui context with a built font atlas and a 256 x 128 display (imgui_context_scope), destroyed with the
    /// scope.
    /// </summary>
    class imgui_scope {
        private:
            imgui_context_scope mContext{TARGET_WIDTH, TARGET_HEIGHT};

        public:
            /// <summary>
            /// Builds one frame with a window and a few widgets and returns its draw data.
            /// </summary>
            [[nodiscard]] static ImDrawData *frame(bool withWindow, ImTextureID image = 0) {
                ImGui::NewFrame();
                if (withWindow) {
                    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f));
                    ImGui::SetNextWindowSize(ImVec2(200.0f, 100.0f));
                    ImGui::Begin("test");
                    ImGui::Text("hello renderer");
                    ImGui::Button("press");
                    if (image != 0) {
                        ImGui::Image(image, ImVec2(32.0f, 32.0f));
                    }
                    ImGui::End();
                }
                ImGui::Render();
                return ImGui::GetDrawData();
            }
    };

    /// <summary>
    /// A device, its shader library, the textures a test's resolver hands out and the backend drawing into a
    /// 256 x 128 target, destroyed in reverse order (the textures outlive the backend's binding sets).
    /// </summary>
    struct backend_fixture {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<rhi::shader_library> shaders = nullptr;
        std::vector<nvrhi::TextureHandle> sampled = {};
        std::unique_ptr<imgui_renderer> backend = nullptr;
        frame_target frame = {};
    };

    /// <summary>
    /// The device and the shader library, without a backend yet (attach_backend adds it).
    /// </summary>
    [[nodiscard]] backend_fixture make_device_fixture(bool software = false) {
        backend_fixture fixture = {};
        fixture.device = make_device(software);
        fixture.shaders = open_shaders(*fixture.device);
        return fixture;
    }

    /// <summary>
    /// A shader-readable 4 x 4 texture of the given format on the fixture's device, kept by the fixture.
    /// </summary>
    [[nodiscard]] nvrhi::ITexture *add_sampled_texture(backend_fixture &fixture, nvrhi::Format format) {
        nvrhi::TextureDesc desc = {};
        desc.width = 4;
        desc.height = 4;
        desc.format = format;
        desc.isShaderResource = true;
        desc.initialState = nvrhi::ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        desc.debugName = "imgui_test_sampled";
        nvrhi::TextureHandle texture = fixture.device->native_device()->createTexture(desc);
        REQUIRE(texture != nullptr);
        fixture.sampled.push_back(texture);
        return texture.Get();
    }

    /// <summary>
    /// Creates the backend for a target format and the target, framebuffer and command list it draws with.
    /// </summary>
    void attach_backend(backend_fixture &fixture, imgui_texture_resolver resolver, rhi::texture_format targetFormat) {
        core::result<std::unique_ptr<imgui_renderer>> created =
          imgui_renderer::create(
            *fixture.device,
            *fixture.shaders,
            targetFormat,
            std::move(resolver)
          );
        CONJURE_REQUIRE_OK(created);
        fixture.backend = std::move(created).value();
        fixture.frame =
          make_frame_target(*fixture.device, TARGET_WIDTH, TARGET_HEIGHT, targetFormat, "imgui_test_target");
    }

    [[nodiscard]] backend_fixture make_backend(
      imgui_texture_resolver resolver,
      rhi::texture_format targetFormat = rhi::texture_format::RGBA8_SRGB
    ) {
        backend_fixture fixture = make_device_fixture();
        attach_backend(fixture, std::move(resolver), targetFormat);
        return fixture;
    }

    void render_once(backend_fixture &fixture, ImDrawData *drawData) {
        fixture.frame.commandList->open();
        fixture.backend->render(drawData, fixture.frame.framebuffer, *fixture.frame.commandList);
        fixture.frame.commandList->close();
        nvrhi::ICommandList *list = fixture.frame.commandList.Get();
        fixture.device->native_device()->executeCommandLists(&list, 1);
    }

    /// <summary>
    /// Fills every texel of a 4 x 4 RGBA8 texture with one value (each channel, alpha 255).
    /// </summary>
    void fill_texture(backend_fixture &fixture, nvrhi::ITexture *texture, u8 value) {
        std::array<u8, 4 * 4 * 4> texels = {};
        for (usize index = 0; index < texels.size(); ++index) {
            texels[index] = (index % 4 == 3) ? u8{255} : value;
        }
        fixture.frame.commandList->open();
        fixture.frame.commandList->writeTexture(texture, 0, 0, texels.data(), 4 * 4);
        fixture.frame.commandList->close();
        nvrhi::ICommandList *list = fixture.frame.commandList.Get();
        fixture.device->native_device()->executeCommandLists(&list, 1);
    }

    /// <summary>
    /// Clears the fixture's target to transparent black, draws one frame and reads the target's red channel
    /// back at the given pixels (waits for the GPU).
    /// </summary>
    [[nodiscard]] std::vector<u8> draw_and_read_red(
      backend_fixture &fixture,
      ImDrawData *drawData,
      const std::vector<math::uvec2> &pixels
    ) {
        const core::image texels =
          draw_and_read_back(*fixture.device, *fixture.backend, fixture.frame, drawData, math::vec4(0.0f));
        std::vector<u8> reds = {};
        for (const math::uvec2 &pixel : pixels) {
            reds.push_back(texels.pixel(pixel.x, pixel.y).r);
        }
        return reds;
    }
}

TEST_SUITE("renderer/imgui_renderer") {

    TEST_CASE("imgui_renderer - create builds the pipeline for the target format and reports the protocol") {
        log_capture logs = {};
        imgui_scope imgui = {};
        backend_fixture fixture = make_backend(nullptr);
        CHECK(fixture.backend->texture_count() == 0);
        CHECK(fixture.backend->stats().drawCalls == 0);
#ifdef IMGUI_HAS_TEXTURES
        CHECK(imgui_renderer::uses_texture_protocol());
        CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasTextures) != 0);
#else
        CHECK_FALSE(imgui_renderer::uses_texture_protocol());
#endif
        CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) != 0);
        CHECK(ImGui::GetIO().BackendRendererName != nullptr);
        const std::optional<rhi::null_device_stats> stats = fixture.device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->graphicsPipelinesCreated == 1);
        CHECK(stats->inputLayoutsCreated == 1);
        CHECK(stats->samplersCreated >= 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("imgui_renderer - a null or empty frame draws nothing while a window draws and uploads the font atlas") {
        imgui_scope imgui = {};
        backend_fixture fixture = make_backend(nullptr);
        render_once(fixture, nullptr);
        CHECK(fixture.backend->stats().drawCalls == 0);
        CHECK(fixture.backend->stats().vertices == 0);

        render_once(fixture, imgui_scope::frame(false));
        CHECK(fixture.backend->stats().drawCalls == 0);
        CHECK(fixture.backend->texture_count() == 1);   // the font atlas exists after the first frame

        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        const imgui_render_stats &stats = fixture.backend->stats();
        CHECK(stats.drawCalls >= 1);
        CHECK(stats.vertices > 0);
        CHECK(stats.indices > 0);
        CHECK(stats.commandsClipped == 0);
        CHECK(fixture.backend->texture_count() == 1);
        const std::optional<rhi::null_device_stats> nullStats = fixture.device->null_stats();
        REQUIRE(nullStats.has_value());
        CHECK(nullStats->draws == stats.drawCalls);
        CHECK(nullStats->bufferWrites >= 2);
        // The font atlas is uploaded once, not every frame.
        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.device->null_stats()->textureWrites == 0);
        CHECK(fixture.backend->stats().texturesCreated == 0);
        CHECK(fixture.backend->stats().texturesUpdated == 0);
    }

    TEST_CASE("regression - invalidate_font_atlas re-uploads an atlas rebuilt at the same address") {
        imgui_scope imgui = {};
        backend_fixture fixture = make_backend(nullptr);
        // Each call is counted, so an owner's call can be checked.
        CHECK(fixture.backend->font_atlas_invalidations() == 0);
        fixture.backend->invalidate_font_atlas();
        CHECK(fixture.backend->font_atlas_invalidations() == 1);
        render_once(fixture, imgui_scope::frame(true));
        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.device->null_stats()->textureWrites == 0);
#ifdef IMGUI_HAS_TEXTURES
        // The texture protocol carries atlas changes itself; the call is a harmless no-op.
        fixture.backend->invalidate_font_atlas();
        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.device->null_stats()->textureWrites == 0);
#else
        // Same pixels, same size, same TexID: only the explicit invalidation can tell a rebuild.
        fixture.backend->invalidate_font_atlas();
        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.device->null_stats()->textureWrites == 1);
        CHECK(fixture.backend->stats().texturesUpdated == 1);
        CHECK(fixture.backend->stats().texturesCreated == 0);
        CHECK(fixture.backend->texture_count() == 1);
        // Resetting the TexID after a rebuild has the same effect.
        ImGui::GetIO().Fonts->SetTexID(0);
        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.device->null_stats()->textureWrites == 1);
        CHECK(ImGui::GetIO().Fonts->TexID != 0);
        // And a quiet frame uploads nothing again.
        fixture.device->reset_null_stats();
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.device->null_stats()->textureWrites == 0);
#endif
    }

#ifndef IMGUI_HAS_TEXTURES
    TEST_CASE("imgui_renderer - [gpu] a font texture that grows with frames in flight, then a new backend, draw it") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // What the editor's typography does when a text brings new characters: texels written into the atlas, then the
        // atlas twice as tall. Each step is drawn by a frame whose commands hold the texture id from before it.
        log_capture logs = {};
        imgui_scope imgui = {};
        backend_fixture fixture = make_device_fixture(true);
        attach_backend(fixture, nullptr, rhi::texture_format::RGBA8_UNORM);
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
        REQUIRE(pixels != nullptr);
        constexpr int BLOCK = 4;
        const auto fill_block = [&](int top, unsigned int texel) {
            for (int y = top; y < top + BLOCK; ++y) {
                for (int x = width - BLOCK; x < width; ++x) {
                    atlas.TexPixelsRGBA32[y * width + x] = texel;
                }
            }
        };
        // A frame that shows the 4 x 4 block at the texture's right edge, 'top' rows down.
        const auto block_frame = [&](int top) {
            ImGui::NewFrame();
            const f32 rows = static_cast<f32>(atlas.TexHeight);
            const f32 middle = 1.0f - 2.0f / static_cast<f32>(width);
            const f32 row = (static_cast<f32>(top) + 2.0f) / rows;
            ImGui::GetBackgroundDrawList()->AddImage(
              atlas.TexID,
              ImVec2(0.0f, 0.0f),
              ImVec2(32.0f, 32.0f),
              ImVec2(middle, row),
              ImVec2(middle, row)
            );
            ImGui::Render();
            return ImGui::GetDrawData();
        };
        const std::vector<math::uvec2> probe = {math::uvec2(16, 16)};
        const int first = height - BLOCK;
        fill_block(first, IM_COL32(200, 200, 200, 255));
        fixture.backend->invalidate_font_atlas();
        render_once(fixture, block_frame(first));
        render_once(fixture, block_frame(first));

        // New texels at the same size, with those frames still queued.
        fill_block(first, IM_COL32(120, 120, 120, 255));
        fixture.backend->invalidate_font_atlas();
        CHECK(draw_and_read_red(fixture, block_frame(first), probe) == std::vector<u8>{120});
        CHECK(fixture.backend->stats().texturesUpdated == 1);

        // Twice as tall, again behind queued frames.
        render_once(fixture, block_frame(first));
        render_once(fixture, block_frame(first));
        const usize texels = static_cast<usize>(width) * static_cast<usize>(height);
        unsigned int *taller = static_cast<unsigned int *>(IM_ALLOC(texels * 2 * sizeof(unsigned int)));
        std::copy_n(atlas.TexPixelsRGBA32, texels, taller);
        std::fill_n(taller + texels, texels, 0u);
        IM_FREE(atlas.TexPixelsRGBA32);
        atlas.TexPixelsRGBA32 = taller;
        atlas.TexHeight = height * 2;
        const int second = atlas.TexHeight - BLOCK;
        fill_block(second, IM_COL32(60, 60, 60, 255));
        fixture.backend->invalidate_font_atlas();
        CHECK(draw_and_read_red(fixture, block_frame(second), probe) == std::vector<u8>{60});
        CHECK(fixture.backend->stats().texturesCreated == 1);
        CHECK(fixture.backend->stats().texturesDestroyed == 1);
        CHECK(fixture.backend->texture_count() == 1);
        CHECK(draw_and_read_red(fixture, block_frame(first), probe) == std::vector<u8>{120});

        // A backend made anew, as after a lost device, is told nothing and draws the current texture.
        fixture.backend = nullptr;
        attach_backend(fixture, nullptr, rhi::texture_format::RGBA8_UNORM);
        CHECK(draw_and_read_red(fixture, block_frame(second), probe) == std::vector<u8>{60});
        CHECK(fixture.backend->font_atlas_invalidations() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

    TEST_CASE("imgui_renderer - registered renderer textures draw through the resolver and stale ones fall back") {
        imgui_scope imgui = {};
        headless_renderer renderer = make_headless_renderer();
        const gpu_texture_id uploaded = renderer->upload_texture(
          test_asset_id(1),
          texture_asset::solid_colour(core::rgba8{255, 0, 0, 255}, texture_colour_space::SRGB, 4, 4)
        );
        CONJURE_REQUIRE_OK(renderer->render(render_scene()));
        u32 resolved = 0;
        u32 unresolved = 0;
        imgui_texture_resolver resolver = [&](gpu_texture_id id) -> nvrhi::ITexture * {
            if (id == uploaded) {
                ++resolved;
                return nullptr;   // the null device texture is private to the renderer; count the lookup
            }
            ++unresolved;
            return nullptr;
        };
        backend_fixture fixture = make_backend(resolver);
        const u64 handle = fixture.backend->register_texture(uploaded);
        CHECK(handle != 0);
        CHECK(fixture.backend->texture_count() == 1);
        gpu_texture_id stale = {};
        stale.index = 77;
        stale.generation = 3;
        const u64 staleHandle = fixture.backend->register_texture(stale);
        CHECK(staleHandle != handle);
        CHECK(fixture.backend->texture_count() == 2);

        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(handle)));
        CHECK(fixture.backend->stats().drawCalls >= 1);
        CHECK(resolved >= 1);
        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(staleHandle)));
        CHECK(fixture.backend->stats().drawCalls >= 1);
        CHECK(unresolved >= 1);
        // An unknown handle draws the font atlas texel instead of crashing.
        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(0x7777777700000001ull)));
        CHECK(fixture.backend->stats().drawCalls >= 1);

        fixture.backend->unregister_texture(staleHandle);
        CHECK(fixture.backend->texture_count() == 2);   // the font atlas and the live registration
        fixture.backend->unregister_texture(staleHandle);
        fixture.backend->unregister_texture(0);
        fixture.backend->unregister_texture(handle);
        CHECK(fixture.backend->texture_count() == 1);
        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.backend->stats().drawCalls >= 1);
    }

    TEST_CASE("imgui_renderer - without a resolver registered textures never resolve and the frame still draws") {
        imgui_scope imgui = {};
        backend_fixture fixture = make_backend(nullptr);
        gpu_texture_id id = {};
        id.index = 1;
        id.generation = 1;
        const u64 handle = fixture.backend->register_texture(id);
        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(handle)));
        CHECK(fixture.backend->stats().drawCalls >= 1);
        CHECK(fixture.backend->texture_count() == 2);
    }

    TEST_CASE("imgui_renderer - draw data whose scissors fall outside the target is clipped, not drawn") {
        imgui_scope imgui = {};
        backend_fixture fixture = make_backend(nullptr);
        // A primitive whose clip rectangle lies entirely outside the 256 x 128 target.
        ImGui::NewFrame();
        ImDrawList *background = ImGui::GetBackgroundDrawList();
        background->PushClipRect(ImVec2(1000.0f, 1000.0f), ImVec2(1050.0f, 1050.0f), false);
        background->AddRectFilled(ImVec2(1000.0f, 1000.0f), ImVec2(1050.0f, 1050.0f), IM_COL32(255, 0, 0, 255));
        background->PopClipRect();
        ImGui::Render();
        render_once(fixture, ImGui::GetDrawData());
        CHECK(fixture.backend->stats().drawCalls == 0);
        CHECK(fixture.backend->stats().commandsClipped >= 1);
        // The same primitive inside the target draws.
        ImGui::NewFrame();
        ImDrawList *visible = ImGui::GetBackgroundDrawList();
        visible->PushClipRect(ImVec2(10.0f, 10.0f), ImVec2(60.0f, 60.0f), false);
        visible->AddRectFilled(ImVec2(10.0f, 10.0f), ImVec2(60.0f, 60.0f), IM_COL32(255, 0, 0, 255));
        visible->PopClipRect();
        ImGui::Render();
        render_once(fixture, ImGui::GetDrawData());
        CHECK(fixture.backend->stats().drawCalls == 1);
        CHECK(fixture.backend->stats().commandsClipped == 0);
    }

    TEST_CASE(
      "imgui_renderer - the renderer owns a backend only with a swapchain in editor builds and draws it after the views"
    ) {
        imgui_scope imgui = {};
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 256;
        swapchainDesc.height = 128;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device,
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device, *shaders);
        desc.swapchain = swapchain.value().get();
        desc.enableImGui = true;
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        REQUIRE(instance.imgui() != nullptr);
        // With a back-buffer clear (the editor's), the clear is recorded before the ImGui pass, never over it
        // (code sweep F374).
        instance.set_back_buffer_clear(math::vec4(0.1f, 0.2f, 0.3f, 1.0f));
        device->reset_null_stats();
        instance.set_imgui_draw_data(imgui_scope::frame(true));
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().drawCalls >= 1);
        CHECK(instance.imgui()->stats().drawCalls >= 1);
        CHECK(instance.stats().backBufferCleared);
        const std::vector<std::string> markers = device->null_stats()->markerNames;
        const auto clearMarker = std::find(markers.begin(), markers.end(), "clear_back_buffer");
        const auto imguiMarker = std::find(markers.begin(), markers.end(), "imgui");
        REQUIRE(clearMarker != markers.end());
        REQUIRE(imguiMarker != markers.end());
        CHECK(clearMarker < imguiMarker);
        instance.set_back_buffer_clear(std::nullopt);
        // The draw data is consumed: the next frame without new data draws nothing.
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().drawCalls == 0);
        // A render target's colour texture can be shown through the backend.
        render_target_desc targetDesc = {};
        targetDesc.size = math::uvec2(16, 16);
        core::result<render_target_id> target = instance.create_render_target(targetDesc);
        CONJURE_REQUIRE_OK(target);
        const gpu_texture_id colour = instance.get_render_target(target.value())->colour_texture();
        const u64 handle = instance.imgui()->register_texture(colour);
        instance.set_imgui_draw_data(imgui_scope::frame(true, static_cast<ImTextureID>(handle)));
        CONJURE_REQUIRE_OK(instance.render(render_scene()));
        CHECK(instance.stats().drawCalls >= 1);
        CHECK(instance.imgui()->stats().pointSampledDraws == 0);
        instance.imgui()->unregister_texture(handle);
        // An uploaded texture is sampled with its own filter: the renderer's resolver hands it on.
        u32 asset = 1;
        for (const sampler_filter filter : {sampler_filter::LINEAR, sampler_filter::POINT}) {
            texture_asset picture =
              texture_asset::solid_colour(core::rgba8{255, 0, 0, 255}, texture_colour_space::SRGB, 4, 4);
            picture.set_filter(filter);
            const gpu_texture_id uploaded = instance.upload_texture(test_asset_id(asset++), picture);
            CONJURE_REQUIRE_OK(instance.render(render_scene()));
            const u64 shown = instance.imgui()->register_texture(uploaded);
            instance.set_imgui_draw_data(imgui_scope::frame(true, static_cast<ImTextureID>(shown)));
            CONJURE_REQUIRE_OK(instance.render(render_scene()));
            CHECK(instance.imgui()->stats().pointSampledDraws == (filter == sampler_filter::POINT ? 1u : 0u));
            const u64 sharp = instance.imgui()->register_texture(uploaded, false, true);
            instance.set_imgui_draw_data(imgui_scope::frame(true, static_cast<ImTextureID>(sharp)));
            CONJURE_REQUIRE_OK(instance.render(render_scene()));
            CHECK(instance.imgui()->stats().pointSampledDraws == 1);
            instance.imgui()->unregister_texture(sharp);
            instance.set_imgui_draw_data(imgui_scope::frame(true, static_cast<ImTextureID>(shown)));
            CONJURE_REQUIRE_OK(instance.render(render_scene()));
            CHECK(instance.imgui()->stats().pointSampledDraws == (filter == sampler_filter::POINT ? 1u : 0u));
            instance.imgui()->unregister_texture(shown);
        }

        renderer_desc disabled = desc;
        disabled.enableImGui = false;
        core::result<std::unique_ptr<renderer_type>> plain = renderer_type::create(disabled);
        CONJURE_REQUIRE_OK(plain);
        CHECK(plain.value()->imgui() == nullptr);
        plain.value().reset();
        created.value().reset();
    }

    TEST_CASE("imgui_renderer - on an RGBA8_UNORM target only a draw of an sRGB texture encodes the texel") {
        // Code sweep F400 option B: the sampler decodes an *_SRGB texture to linear, and a UNORM target stores
        // display values, so that draw has imgui.hlsl encode the texel again; the font atlas and a UNORM
        // texture already hold display values and pass through.
        log_capture logs = {};
        imgui_scope imgui = {};
        backend_fixture fixture = make_device_fixture();
        nvrhi::ITexture *srgbTexture = add_sampled_texture(fixture, nvrhi::Format::SRGBA8_UNORM);
        nvrhi::ITexture *unormTexture = add_sampled_texture(fixture, nvrhi::Format::RGBA8_UNORM);
        gpu_texture_id srgbId = {};
        srgbId.index = 1;
        srgbId.generation = 1;
        gpu_texture_id unormId = {};
        unormId.index = 2;
        unormId.generation = 1;
        attach_backend(
          fixture,
          [=](gpu_texture_id id) -> nvrhi::ITexture * {
              if (id == srgbId) {
                  return srgbTexture;
              }
              return id == unormId ? unormTexture : nullptr;
          },
          rhi::texture_format::RGBA8_UNORM
        );
        CHECK(fixture.backend->target_format() == rhi::texture_format::RGBA8_UNORM);
        const u64 srgbHandle = fixture.backend->register_texture(srgbId);
        const u64 unormHandle = fixture.backend->register_texture(unormId);

        // The window and its text use the font atlas; the image is the one draw of the sRGB texture.
        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(srgbHandle)));
        CHECK(fixture.backend->stats().drawCalls >= 2);
        CHECK(fixture.backend->stats().srgbEncodedDraws == 1);

        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(unormHandle)));
        CHECK(fixture.backend->stats().drawCalls >= 2);
        CHECK(fixture.backend->stats().srgbEncodedDraws == 0);

        render_once(fixture, imgui_scope::frame(true));
        CHECK(fixture.backend->stats().drawCalls >= 1);
        CHECK(fixture.backend->stats().srgbEncodedDraws == 0);

        // The flag follows the texture each frame: back to the sRGB one, encoded again.
        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(srgbHandle)));
        CHECK(fixture.backend->stats().srgbEncodedDraws == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F400 a float texture is encoded on an RGBA8_UNORM target, not on an sRGB one") {
        // A float texture holds linear values (a float render target, an HDR texture asset), like an *_SRGB one
        // once the sampler decoded it, so on the editor's UNORM target its draw is encoded too; passing it
        // through would show mid-grey 0.214 as code 55 instead of 128. On an *_SRGB target the hardware encodes.
        log_capture logs = {};
        imgui_scope imgui = {};
        constexpr std::array<nvrhi::Format, 2> FLOAT_FORMATS = {
          nvrhi::Format::RGBA16_FLOAT,
          nvrhi::Format::R11G11B10_FLOAT,
        };
        constexpr std::array<rhi::texture_format, 2> TARGET_FORMATS = {
          rhi::texture_format::RGBA8_UNORM,
          rhi::texture_format::RGBA8_SRGB,
        };
        for (const rhi::texture_format targetFormat : TARGET_FORMATS) {
            for (const nvrhi::Format textureFormat : FLOAT_FORMATS) {
                CAPTURE(rhi::to_string(targetFormat));
                CAPTURE(nvrhi::getFormatInfo(textureFormat).name);
                backend_fixture fixture = make_device_fixture();
                nvrhi::ITexture *floatTexture = add_sampled_texture(fixture, textureFormat);
                attach_backend(
                  fixture,
                  [=](gpu_texture_id) -> nvrhi::ITexture * {
                      return floatTexture;
                  },
                  targetFormat
                );
                gpu_texture_id id = {};
                id.index = 1;
                id.generation = 1;
                const u64 handle = fixture.backend->register_texture(id);
                render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(handle)));
                CHECK(fixture.backend->stats().drawCalls >= 2);
                const bool unormTarget = targetFormat == rhi::texture_format::RGBA8_UNORM;
                CHECK(fixture.backend->stats().srgbEncodedDraws == (unormTarget ? 1u : 0u));
            }
        }

        // The documented path end to end: render targets shown through the renderer's own backend on the
        // editor's UNORM swapchain. A float or sRGB target holds linear values and is encoded; an RGBA8_UNORM
        // target already holds display values (render_target_desc::colourFormat) and passes through.
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 256;
        swapchainDesc.height = 128;
        swapchainDesc.format = rhi::texture_format::RGBA8_UNORM;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain = rhi::swapchain::create(
          *device,
          rhi::native_window(),
          swapchainDesc
        );
        CONJURE_REQUIRE_OK(swapchain);
        renderer_desc desc = headless_desc(*device, *shaders);
        desc.swapchain = swapchain.value().get();
        desc.enableImGui = true;
        core::result<std::unique_ptr<renderer_type>> created = renderer_type::create(desc);
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        REQUIRE(instance.imgui() != nullptr);
        struct target_case {
            rhi::texture_format format = rhi::texture_format::UNKNOWN;
            u32 encodedDraws = 0;
        };
        constexpr std::array<target_case, 4> TARGETS = {{
          {rhi::texture_format::RGBA16_FLOAT, 1},
          {rhi::texture_format::R11G11B10_FLOAT, 1},
          {rhi::texture_format::RGBA8_SRGB, 1},
          {rhi::texture_format::RGBA8_UNORM, 0},
        }};
        for (const target_case &targetCase : TARGETS) {
            CAPTURE(rhi::to_string(targetCase.format));
            render_target_desc targetDesc = {};
            targetDesc.size = math::uvec2(16, 16);
            targetDesc.colourFormat = targetCase.format;
            core::result<render_target_id> target = instance.create_render_target(targetDesc);
            CONJURE_REQUIRE_OK(target);
            const gpu_texture_id colour = instance.get_render_target(target.value())->colour_texture();
            const u64 handle = instance.imgui()->register_texture(colour);
            instance.set_imgui_draw_data(imgui_scope::frame(true, static_cast<ImTextureID>(handle)));
            CONJURE_REQUIRE_OK(instance.render(render_scene()));
            CHECK(instance.imgui()->stats().drawCalls >= 2);
            CHECK(instance.imgui()->stats().srgbEncodedDraws == targetCase.encodedDraws);
            instance.imgui()->unregister_texture(handle);
            instance.destroy_render_target(target.value());
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
        created.value().reset();
    }

    TEST_CASE("imgui_renderer - [gpu] half-transparent sprites and particles match in Scene and Game without sky") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        imgui_scope imgui = {};
        backend_fixture fixture = make_device_fixture(true);
        auto created = renderer_type::create(headless_desc(*fixture.device, *fixture.shaders));
        CONJURE_REQUIRE_OK(created);
        renderer_type &instance = *created.value();
        render_scene scene = {};
        const math::vec4 halfRed = math::vec4(1.0f, 0.0f, 0.0f, 0.5f);
        SUBCASE("sprite") {
            scene.sprites.emplace_back().colour = halfRed;
        }
        SUBCASE("particle") {
            particle &spark = scene.particles.emplace_back();
            spark.size = 1.0f;
            spark.colour = halfRed;
            spark.additive = false;
        }
        // Use both panels' real formats. Sample their centres, then present these through the editor's
        // ImGui pass over black. Without the coverage flag the Scene centre takes a second factor of 0.5.
        const math::uvec2 size = math::uvec2(64);
        const render_target_id game = make_target(instance, size, true, rhi::texture_format::RGBA8_UNORM);
        const render_target_id panel = make_target(instance, size);
        render_view view = look_at_view(math::vec3(0.0f, 0.0f, 2.0f), math::vec3(0.0f), game);
        view.flags = view_flags::NO_POST_PROCESS;
        scene.views.push_back(view);
        view.target = panel;
        view.flags |= view_flags::KEEP_COVERAGE_ALPHA;
        scene.views.push_back(view);
        CONJURE_REQUIRE_OK(instance.render(scene));
        auto gameImage = instance.read_back(game);
        auto panelImage = instance.read_back(panel);
        CONJURE_REQUIRE_OK(gameImage);
        CONJURE_REQUIRE_OK(panelImage);
        const core::rgba8 gamePixel = gameImage.value().pixel(32, 32);
        const core::rgba8 panelPixel = panelImage.value().pixel(32, 32);
        CHECK(gamePixel.a == 255);
        CHECK(std::abs(static_cast<i32>(panelPixel.a) - 128) <= 1);
        nvrhi::ITexture *gameTexture = add_sampled_texture(fixture, nvrhi::Format::RGBA8_UNORM);
        nvrhi::ITexture *panelTexture = add_sampled_texture(fixture, nvrhi::Format::SRGBA8_UNORM);
        gpu_texture_id gameId = {};
        gameId.index = 1;
        gameId.generation = 1;
        gpu_texture_id panelId = gameId;
        panelId.index = 2;
        attach_backend(
          fixture,
          [=](gpu_texture_id id) { return id == gameId ? gameTexture : panelTexture; },
          rhi::texture_format::RGBA8_UNORM
        );
        std::array<core::rgba8, 16> pixels = {};
        fixture.frame.commandList->open();
        pixels.fill(gamePixel);
        fixture.frame.commandList->writeTexture(gameTexture, 0, 0, pixels.data(), 16);
        pixels.fill(panelPixel);
        fixture.frame.commandList->writeTexture(panelTexture, 0, 0, pixels.data(), 16);
        fixture.frame.commandList->close();
        nvrhi::ICommandList *list = fixture.frame.commandList.Get();
        fixture.device->native_device()->executeCommandLists(&list, 1);

        const u64 normal = fixture.backend->register_texture(gameId);
        const u64 covered = fixture.backend->register_texture(panelId, true);
        const u64 straight = fixture.backend->register_texture(panelId);
        ImGui::NewFrame();
        ImDrawList *draw = ImGui::GetBackgroundDrawList();
        draw->AddImage(static_cast<ImTextureID>(normal), ImVec2(0, 0), ImVec2(16, 32));
        draw->AddImage(static_cast<ImTextureID>(covered), ImVec2(16, 0), ImVec2(32, 32));
        draw->AddImage(static_cast<ImTextureID>(straight), ImVec2(32, 0), ImVec2(48, 32));
        draw->AddImage(
          static_cast<ImTextureID>(covered), ImVec2(48, 0), ImVec2(64, 32),
          ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 128)
        );
        ImGui::Render();
        const std::vector<u8> reds = draw_and_read_red(
          fixture, ImGui::GetDrawData(), {{8, 16}, {24, 16}, {40, 16}, {56, 16}}
        );
        REQUIRE(reds.size() == 4);
        CHECK(std::abs(static_cast<i32>(reds[0]) - 188) <= 2);
        CHECK(std::abs(static_cast<i32>(reds[1]) - reds[0]) <= 1);
        CHECK(std::abs(static_cast<i32>(reds[2]) - 94) <= 2);
        CHECK(std::abs(static_cast<i32>(reds[3]) - 94) <= 2);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F400 [gpu] ImGui writes authored colours and sRGB textures to a UNORM target") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // On WARP: a flat rectangle of vertex colour 128, an image of an sRGB texture holding code 128 and an
        // image of a UNORM texture holding 128. On the editor's RGBA8_UNORM target all three must read back 128:
        // the vertex colour lands as authored and the sRGB texel, decoded by the sampler, is encoded again (a
        // missing encode reads back 55). On an RGBA8_SRGB target today's behaviour stays: the hardware encodes
        // whatever the shader writes, so the vertex colour and the UNORM texel come out lighter (188).
        log_capture logs = {};
        imgui_scope imgui = {};
        const std::vector<math::uvec2> probes = {math::uvec2(8, 16), math::uvec2(24, 16), math::uvec2(40, 16)};
        constexpr std::array<rhi::texture_format, 2> TARGET_FORMATS = {
          rhi::texture_format::RGBA8_UNORM,
          rhi::texture_format::RGBA8_SRGB,
        };
        for (const rhi::texture_format targetFormat : TARGET_FORMATS) {
            CAPTURE(rhi::to_string(targetFormat));
            backend_fixture fixture = make_device_fixture(true);
            nvrhi::ITexture *srgbTexture = add_sampled_texture(fixture, nvrhi::Format::SRGBA8_UNORM);
            nvrhi::ITexture *unormTexture = add_sampled_texture(fixture, nvrhi::Format::RGBA8_UNORM);
            gpu_texture_id srgbId = {};
            srgbId.index = 1;
            srgbId.generation = 1;
            gpu_texture_id unormId = {};
            unormId.index = 2;
            unormId.generation = 1;
            attach_backend(
              fixture,
              [=](gpu_texture_id id) -> nvrhi::ITexture * {
                  if (id == srgbId) {
                      return srgbTexture;
                  }
                  return id == unormId ? unormTexture : nullptr;
              },
              targetFormat
            );
            fill_texture(fixture, srgbTexture, 128);
            fill_texture(fixture, unormTexture, 128);
            const u64 srgbHandle = fixture.backend->register_texture(srgbId);
            const u64 unormHandle = fixture.backend->register_texture(unormId);

            ImGui::NewFrame();
            ImDrawList *background = ImGui::GetBackgroundDrawList();
            background->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(16.0f, 32.0f), IM_COL32(128, 128, 128, 255));
            background->AddImage(static_cast<ImTextureID>(srgbHandle), ImVec2(16.0f, 0.0f), ImVec2(32.0f, 32.0f));
            background->AddImage(static_cast<ImTextureID>(unormHandle), ImVec2(32.0f, 0.0f), ImVec2(48.0f, 32.0f));
            ImGui::Render();
            const std::vector<u8> reds = draw_and_read_red(fixture, ImGui::GetDrawData(), probes);
            REQUIRE(reds.size() == 3);
            const bool unormTarget = targetFormat == rhi::texture_format::RGBA8_UNORM;
            CHECK(fixture.backend->stats().srgbEncodedDraws == (unormTarget ? 1u : 0u));
            const auto withinOneStep = [](u8 actual, i32 expected) {
                return std::abs(static_cast<i32>(actual) - expected) <= 1;
            };
            CAPTURE(static_cast<i32>(reds[0]));
            CAPTURE(static_cast<i32>(reds[1]));
            CAPTURE(static_cast<i32>(reds[2]));
            if (unormTarget) {
                CHECK(withinOneStep(reds[0], 128));
                CHECK(withinOneStep(reds[1], 128));
                CHECK(withinOneStep(reds[2], 128));
            } else {
                CHECK(withinOneStep(reds[0], 188));
                CHECK(withinOneStep(reds[1], 128));
                CHECK(withinOneStep(reds[2], 188));
            }
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("imgui_renderer - [gpu] a POINT texture is drawn sharp, a LINEAR one smooth, a new filter taken up") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // A 4 x 4 texture, black on its left half and white on its right, drawn 16 times as large: beside the edge at
        // x 32 a point sample keeps black and white, a linear one mixes them.
        log_capture logs = {};
        imgui_scope imgui = {};
        backend_fixture fixture = make_device_fixture(true);
        nvrhi::ITexture *texture = add_sampled_texture(fixture, nvrhi::Format::RGBA8_UNORM);
        sampler_filter filter = sampler_filter::LINEAR;
        attach_backend(
          fixture,
          [texture, &filter](gpu_texture_id) -> imgui_sampled_texture {
              return {texture, filter};
          },
          rhi::texture_format::RGBA8_UNORM
        );
        std::array<u8, 4 * 4 * 4> texels = {};
        for (usize index = 0; index < texels.size(); ++index) {
            const bool white = index / 4 % 4 >= 2;
            texels[index] = index % 4 == 3 || white ? u8{255} : u8{0};
        }
        fixture.frame.commandList->open();
        fixture.frame.commandList->writeTexture(texture, 0, 0, texels.data(), 4 * 4);
        fixture.frame.commandList->close();
        nvrhi::ICommandList *list = fixture.frame.commandList.Get();
        fixture.device->native_device()->executeCommandLists(&list, 1);
        gpu_texture_id id = {};
        id.index = 1;
        id.generation = 1;
        const u64 handle = fixture.backend->register_texture(id);
        const std::vector<math::uvec2> probes = {math::uvec2(30, 32), math::uvec2(33, 32)};
        const auto draw = [&] {
            ImGui::NewFrame();
            ImGui::GetBackgroundDrawList()->AddImage(
              static_cast<ImTextureID>(handle),
              ImVec2(0.0f, 0.0f),
              ImVec2(64.0f, 64.0f)
            );
            ImGui::Render();
            const std::vector<u8> reds = draw_and_read_red(fixture, ImGui::GetDrawData(), probes);
            REQUIRE(reds.size() == 2);
            return reds;
        };
        std::vector<u8> reds = draw();
        CAPTURE(static_cast<i32>(reds[0]));
        CAPTURE(static_cast<i32>(reds[1]));
        CHECK(reds[0] > 60);
        CHECK(reds[0] < 128);
        CHECK(reds[1] > 128);
        CHECK(reds[1] < 195);
        CHECK(fixture.backend->stats().pointSampledDraws == 0);
        // The same texture with another filter (a reimport): the next frame samples it so.
        filter = sampler_filter::POINT;
        reds = draw();
        CHECK(reds[0] == 0);
        CHECK(reds[1] == 255);
        CHECK(fixture.backend->stats().pointSampledDraws == 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("imgui_renderer - on an sRGB target no draw encodes, an sRGB texture included") {
        log_capture logs = {};
        imgui_scope imgui = {};
        backend_fixture fixture = make_device_fixture();
        nvrhi::ITexture *srgbTexture = add_sampled_texture(fixture, nvrhi::Format::SRGBA8_UNORM);
        attach_backend(
          fixture,
          [=](gpu_texture_id) -> nvrhi::ITexture * {
              return srgbTexture;
          },
          rhi::texture_format::RGBA8_SRGB
        );
        CHECK(fixture.backend->target_format() == rhi::texture_format::RGBA8_SRGB);
        gpu_texture_id id = {};
        id.index = 1;
        id.generation = 1;
        const u64 handle = fixture.backend->register_texture(id);
        render_once(fixture, imgui_scope::frame(true, static_cast<ImTextureID>(handle)));
        CHECK(fixture.backend->stats().drawCalls >= 2);
        CHECK(fixture.backend->stats().srgbEncodedDraws == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("imgui_renderer - a context created after the backend learns its name and capability flags") {
        // The editor's order: the renderer (and this backend) start before engine::imgui_layer creates the
        // context, so create() finds no context to declare itself in.
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        backend_fixture fixture = make_backend(nullptr);
        fixture.backend->attach_to_current_context();   // without a context: nothing to do, nothing breaks
        {
            imgui_scope imgui = {};
            CHECK(ImGui::GetIO().BackendRendererName == nullptr);
            CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) == 0);
            fixture.backend->attach_to_current_context();
            REQUIRE(ImGui::GetIO().BackendRendererName != nullptr);
            CHECK(std::string_view(ImGui::GetIO().BackendRendererName) == "conjure_renderer");
            CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) != 0);
#ifdef IMGUI_HAS_TEXTURES
            CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasTextures) != 0);
#endif
            // Declaring twice changes nothing.
            const ImGuiBackendFlags flags = ImGui::GetIO().BackendFlags;
            fixture.backend->attach_to_current_context();
            CHECK(ImGui::GetIO().BackendFlags == flags);
        }
        {
            // A context whose owner never declared the backend gets the flags from the first frame drawn.
            imgui_scope imgui = {};
            CHECK(ImGui::GetIO().BackendRendererName == nullptr);
            render_once(fixture, imgui_scope::frame(true));
            CHECK(fixture.backend->stats().drawCalls >= 1);
            CHECK(ImGui::GetIO().BackendRendererName != nullptr);
            CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) != 0);
        }
    }

    TEST_CASE("imgui_renderer - destroying the backend withdraws its declaration from a context that lives on") {
        imgui_scope imgui = {};
        {
            backend_fixture fixture = make_backend(nullptr);
            CHECK(ImGui::GetIO().BackendRendererName != nullptr);
            CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) != 0);
        }
        CHECK(ImGui::GetIO().BackendRendererName == nullptr);
        CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) == 0);
        // The context still builds its next frame (no backend: nothing is drawn, nothing asserts).
        const ImDrawData *drawData = imgui_scope::frame(true);
        CHECK(drawData != nullptr);
    }

    TEST_CASE("imgui_renderer - a missing imgui shader fails creation with SHADER_NOT_FOUND") {
        imgui_scope imgui = {};
        temp_directory directory("imgui_shaders");
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> empty = open_written_shaders(*device, directory);
        const core::result<std::unique_ptr<imgui_renderer>> created =
          imgui_renderer::create(*device, *empty, rhi::texture_format::RGBA8_SRGB, nullptr);
        CONJURE_CHECK_ERROR(created, renderer_error::SHADER_NOT_FOUND);
        const std::string message = created.get_error().message();
        CHECK(message.find("shader 'imgui'") != std::string::npos);
        CHECK(message.find("entry 'vs_main'") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F395 imgui_renderer checks its whole program before it creates a shader") {
        // The index carries the vertex stage of the imgui program but not the pixel stage. A backend that
        // asked the library for its two blobs by name would create the vertex shader and then fail;
        // resolved through shader_asset's table, the program is refused before any device object exists.
        imgui_scope imgui = {};
        temp_directory directory("partial_imgui_shaders");
        std::unique_ptr<rhi::device> device = make_device();
        const std::array<index_stage, 1> stages = {{{"imgui", "vs_main", "vertex", ""}}};
        std::unique_ptr<rhi::shader_library> partial = open_written_shaders(*device, directory, stages);
        REQUIRE(partial->contains({"imgui", "vs_main", ""}));
        const core::result<std::unique_ptr<imgui_renderer>> created =
          imgui_renderer::create(*device, *partial, rhi::texture_format::RGBA8_SRGB, nullptr);
        CONJURE_CHECK_ERROR(created, renderer_error::SHADER_NOT_FOUND);
        const std::string message = created.get_error().message();
        CHECK(message.find("shader 'imgui'") != std::string::npos);
        CHECK(message.find("entry 'ps_main'") != std::string::npos);
        const std::optional<rhi::null_device_stats> stats = device->null_stats();
        REQUIRE(stats.has_value());
        CHECK(stats->shadersCreated == 0);
        CHECK(stats->bindingLayoutsCreated == 0);
        CHECK(partial->loaded_blob_count() == 0);
    }
}

#else

TEST_SUITE("renderer/imgui_renderer") {

    TEST_CASE("imgui_renderer - the header compiles to nothing outside editor builds") {
        CHECK(true);
    }
}

#endif
