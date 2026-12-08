#include "conjure/testing/doctest.h"

#include "renderer_imgui_frame_support.h"

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "conjure/renderer/imgui_renderer.h"

#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/texture_format.h"

#include <imgui.h>
#include <nvrhi/nvrhi.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::testing::imgui_frame_support;

conjure::testing::imgui_frame_support::imgui_context_scope::imgui_context_scope(u32 width, u32 height) {
    mContext = ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<f32>(width), static_cast<f32>(height));
    io.DeltaTime = 1.0f / 60.0f;
    io.Fonts->AddFontDefault();
    unsigned char *pixels = nullptr;
    int atlasWidth = 0;
    int atlasHeight = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    ImGui::StyleColorsDark();
}

conjure::testing::imgui_frame_support::imgui_context_scope::~imgui_context_scope() {
    ImGui::DestroyContext(mContext);
}

frame_target conjure::testing::imgui_frame_support::make_frame_target(
  rhi::device &device,
  u32 width,
  u32 height,
  rhi::texture_format format,
  std::string_view debugName
) {
    nvrhi::IDevice &native = *device.native_device();
    frame_target target = {};
    nvrhi::TextureDesc desc = {};
    desc.width = width;
    desc.height = height;
    desc.format = format == rhi::texture_format::RGBA8_UNORM ? nvrhi::Format::RGBA8_UNORM : nvrhi::Format::SRGBA8_UNORM;
    desc.isRenderTarget = true;
    desc.initialState = nvrhi::ResourceStates::RenderTarget;
    desc.keepInitialState = true;
    desc.debugName = std::string(debugName);
    target.texture = native.createTexture(desc);
    REQUIRE(target.texture != nullptr);
    nvrhi::FramebufferDesc framebufferDesc = {};
    framebufferDesc.addColorAttachment(target.texture);
    target.framebuffer = native.createFramebuffer(framebufferDesc);
    REQUIRE(target.framebuffer != nullptr);
    target.commandList = native.createCommandList();
    REQUIRE(target.commandList != nullptr);
    return target;
}

core::image conjure::testing::imgui_frame_support::draw_and_read_back(
  rhi::device &device,
  renderer::imgui_renderer &backend,
  const frame_target &target,
  ImDrawData *drawData,
  const math::vec4 &clearColour
) {
    nvrhi::IDevice &native = *device.native_device();
    const nvrhi::TextureDesc &targetDesc = target.texture->getDesc();
    nvrhi::TextureDesc stagingDesc = {};
    stagingDesc.width = targetDesc.width;
    stagingDesc.height = targetDesc.height;
    stagingDesc.format = targetDesc.format;
    stagingDesc.dimension = nvrhi::TextureDimension::Texture2D;
    stagingDesc.debugName = targetDesc.debugName + "_read_back";
    nvrhi::StagingTextureHandle staging = native.createStagingTexture(stagingDesc, nvrhi::CpuAccessMode::Read);
    REQUIRE(staging != nullptr);

    target.commandList->open();
    target.commandList->clearTextureFloat(
      target.texture,
      nvrhi::AllSubresources,
      nvrhi::Color(clearColour.x, clearColour.y, clearColour.z, clearColour.w)
    );
    backend.render(drawData, target.framebuffer, *target.commandList);
    target.commandList->copyTexture(staging, nvrhi::TextureSlice(), target.texture, nvrhi::TextureSlice());
    target.commandList->close();
    nvrhi::ICommandList *list = target.commandList.Get();
    native.executeCommandLists(&list, 1);
    device.wait_idle();

    usize rowPitch = 0;
    const void *mapped = native.mapStagingTexture(
      staging,
      nvrhi::TextureSlice(),
      nvrhi::CpuAccessMode::Read,
      &rowPitch
    );
    REQUIRE(mapped != nullptr);
    core::image image(targetDesc.width, targetDesc.height);
    const usize rowBytes = static_cast<usize>(targetDesc.width) * 4;
    REQUIRE(rowPitch >= rowBytes);
    for (u32 y = 0; y < targetDesc.height; ++y) {
        const std::byte *source = static_cast<const std::byte *>(mapped) + static_cast<usize>(y) * rowPitch;
        std::memcpy(image.pixels().data() + static_cast<usize>(y) * rowBytes, source, rowBytes);
    }
    native.unmapStagingTexture(staging);
    return image;
}

#endif
