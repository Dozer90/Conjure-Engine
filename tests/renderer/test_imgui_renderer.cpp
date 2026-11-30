#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "renderer_test_support.h"

#include "conjure/renderer/imgui_renderer.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"

// imgui_renderer.h (docs/design/02_renderer.md 3.11, R16): the Dear ImGui backend, compiled in
// editor builds only. The ImGui context is created here because the engine's imgui_layer (which
// owns it in production) belongs to another module; <imgui.h> is the sanctioned third-party include
// of this one test file.

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/mesh_asset.h"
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
using namespace conjure::testing::renderer_support;

namespace {

    /// <summary>
    /// An ImGui context with a built font atlas, destroyed with the scope.
    /// </summary>
    class imgui_scope {
        private:
            ImGuiContext *mContext = nullptr;

        public:
            imgui_scope() {
                mContext = ImGui::CreateContext();
                ImGuiIO &io = ImGui::GetIO();
                io.DisplaySize = ImVec2(256.0f, 128.0f);
                io.DeltaTime = 1.0f / 60.0f;
                io.IniFilename = nullptr;
                io.LogFilename = nullptr;
                unsigned char *pixels = nullptr;
                int width = 0;
                int height = 0;
                io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            }

            ~imgui_scope() {
                ImGui::DestroyContext(mContext);
            }

            imgui_scope(const imgui_scope &) = delete;
            imgui_scope &operator=(const imgui_scope &) = delete;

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
        nvrhi::TextureHandle target = nullptr;
        nvrhi::FramebufferHandle framebuffer = nullptr;
        nvrhi::CommandListHandle commandList = nullptr;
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
        nvrhi::IDevice &native = *fixture.device->native_device();
        const bool unorm = targetFormat == rhi::texture_format::RGBA8_UNORM;
        nvrhi::TextureDesc desc = {};
        desc.width = 256;
        desc.height = 128;
        desc.format = unorm ? nvrhi::Format::RGBA8_UNORM : nvrhi::Format::SRGBA8_UNORM;
        desc.isRenderTarget = true;
        desc.initialState = nvrhi::ResourceStates::RenderTarget;
        desc.keepInitialState = true;
        desc.debugName = "imgui_test_target";
        fixture.target = native.createTexture(desc);
        REQUIRE(fixture.target != nullptr);
        nvrhi::FramebufferDesc framebufferDesc = {};
        framebufferDesc.addColorAttachment(fixture.target);
        fixture.framebuffer = native.createFramebuffer(framebufferDesc);
        REQUIRE(fixture.framebuffer != nullptr);
        fixture.commandList = native.createCommandList();
        REQUIRE(fixture.commandList != nullptr);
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
        fixture.commandList->open();
        fixture.backend->render(drawData, fixture.framebuffer, *fixture.commandList);
        fixture.commandList->close();
        nvrhi::ICommandList *list = fixture.commandList.Get();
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
        fixture.commandList->open();
        fixture.commandList->writeTexture(texture, 0, 0, texels.data(), 4 * 4);
        fixture.commandList->close();
        nvrhi::ICommandList *list = fixture.commandList.Get();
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
        nvrhi::IDevice &native = *fixture.device->native_device();
        fixture.commandList->open();
        fixture.commandList->clearTextureFloat(fixture.target, nvrhi::AllSubresources, nvrhi::Color(0.0f));
        fixture.backend->render(drawData, fixture.framebuffer, *fixture.commandList);
        nvrhi::TextureDesc stagingDesc = {};
        stagingDesc.width = fixture.target->getDesc().width;
        stagingDesc.height = fixture.target->getDesc().height;
        stagingDesc.format = fixture.target->getDesc().format;
        stagingDesc.dimension = nvrhi::TextureDimension::Texture2D;
        stagingDesc.debugName = "imgui_test_read_back";
        nvrhi::StagingTextureHandle staging = native.createStagingTexture(stagingDesc, nvrhi::CpuAccessMode::Read);
        REQUIRE(staging != nullptr);
        fixture.commandList->copyTexture(staging, nvrhi::TextureSlice(), fixture.target, nvrhi::TextureSlice());
        fixture.commandList->close();
        nvrhi::ICommandList *list = fixture.commandList.Get();
        native.executeCommandLists(&list, 1);
        fixture.device->wait_idle();
        usize rowPitch = 0;
        const void *mapped = native.mapStagingTexture(
          staging,
          nvrhi::TextureSlice(),
          nvrhi::CpuAccessMode::Read,
          &rowPitch
        );
        REQUIRE(mapped != nullptr);
        std::vector<u8> reds = {};
        for (const math::uvec2 &pixel : pixels) {
            const u8 *row = static_cast<const u8 *>(mapped) + static_cast<usize>(pixel.y) * rowPitch;
            reds.push_back(row[static_cast<usize>(pixel.x) * 4]);
        }
        native.unmapStagingTexture(staging);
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
        instance.imgui()->unregister_texture(handle);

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
