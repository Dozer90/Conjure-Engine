#pragma once

#include "conjure/rhi/device.h"
#include "conjure/rhi/native_window.h"
#include "conjure/rhi/texture_format.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <memory>

// The swapchain (docs/design/02_renderer.md 4.1). Back buffers are NVRHI textures wrapped around
// the API's buffers (createHandleForNativeTexture), in the Present state with keepInitialState,
// so the renderer's framebuffer cache and automatic barriers treat them like any other target.
//
// Threading: render thread only. The swapchain must be destroyed before its device.

namespace nvrhi {
    class ITexture;
}

namespace conjure::rhi {

    struct swapchain_desc {
        u32 width = 0;                                          // pixels; the window's framebuffer size
        u32 height = 0;
        u32 bufferCount = 3;                                    // 2..16
        // RGBA8_UNORM, RGBA8_SRGB, BGRA8_UNORM, BGRA8_SRGB or RGBA16_FLOAT (not on Vulkan)
        texture_format format = texture_format::RGBA8_SRGB;
        bool vsync = true;
    };

    class CONJURE_API swapchain {
        private:
            struct impl;
            struct create_tag {};

            std::unique_ptr<impl> mImpl{};

        public:
            explicit swapchain(create_tag);
            ~swapchain();

            swapchain(const swapchain &) = delete;
            swapchain &operator=(const swapchain &) = delete;

        public:
            /// <summary>
            /// Creates a swapchain presenting to 'window' (ignored by the null device; a NONE handle on
            /// D3D12 creates a windowless composition swapchain). Fails with rhi_error::INVALID_DESC for a
            /// zero size, a buffer count outside 2..16 or a format the API cannot present,
            /// rhi_error::DEVICE_LOST on a lost device and rhi_error::SWAPCHAIN_CREATION_FAILED when the
            /// API refuses. On Vulkan a format the surface does not offer is replaced by its same-class
            /// partner (RGBA8 <-> BGRA8, same encoding) with a WARN; RGBA16_FLOAT is INVALID_DESC there.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<swapchain>> create(
              device &device,
              const native_window &window,
              const swapchain_desc &desc
            );

            /// <summary>
            /// Acquires the next back buffer and returns its index. Fails with rhi_error::DEVICE_LOST,
            /// rhi_error::OUT_OF_DATE (resize and try again: the surface changed or was lost on Vulkan,
            /// and resize() recreates a lost surface; or a previous resize() failed and left no back buffers
            /// on any backend) or rhi_error::PRESENT_FAILED for any other refusal by the API.
            /// </summary>
            [[nodiscard]] core::result<u32> acquire();

            /// <summary>
            /// Presents the acquired back buffer. Fails with rhi_error::DEVICE_LOST (the device is then
            /// marked lost), rhi_error::OUT_OF_DATE (resize and retry: the surface changed or was lost on
            /// Vulkan, and resize() recreates a lost surface; or a previous resize() failed and left no back
            /// buffers on any backend) or rhi_error::PRESENT_FAILED for any other refusal by the API.
            /// </summary>
            [[nodiscard]] core::result<void> present();

            /// <summary>
            /// Recreates the back buffers at a new size after waiting for the GPU (the last present
            /// included); an image acquired but not yet presented is discarded. The caller must first
            /// release everything it holds over a back buffer (a framebuffer, a texture handle): while a
            /// reference is left, D3D12 and the null backend refuse with SWAPCHAIN_CREATION_FAILED.
            /// renderer::resize_swapchain does both in the right order. On Vulkan, resize() first
            /// recreates a surface the platform lost; the format stays the one created, and a surface that no
            /// longer offers it fails with SWAPCHAIN_CREATION_FAILED. Fails with rhi_error::INVALID_DESC for a
            /// zero size, rhi_error::DEVICE_LOST, rhi_error::OUT_OF_DATE (Vulkan: the surface is currently empty,
            /// e.g. the window is minimised; retry later) or rhi_error::SWAPCHAIN_CREATION_FAILED. Every
            /// back_buffer() pointer is invalid afterwards; after a failure buffer_count() may be 0, and
            /// while it is, acquire() and present() fail with rhi_error::OUT_OF_DATE, until a later
            /// resize() succeeds.
            /// </summary>
            [[nodiscard]] core::result<void> resize(u32 width, u32 height);

            /// <summary>
            /// Non-owning back buffer texture, or nullptr for an index >= buffer_count().
            /// </summary>
            [[nodiscard]] nvrhi::ITexture *back_buffer(u32 index) const noexcept;

            /// <summary>
            /// Number of back buffers that exist right now: back_buffer(i) is non-null exactly for
            /// i < buffer_count(). Equals desc().bufferCount except after a failed resize().
            /// </summary>
            [[nodiscard]] u32 buffer_count() const noexcept;

            /// <summary>
            /// Index of the back buffer the next draws target (the last acquire() result).
            /// </summary>
            [[nodiscard]] u32 current_index() const noexcept;

            /// <summary>
            /// True when the back buffers can be the destination of a transfer command (clearTextureFloat, a
            /// copy or a writeTexture into them). Always on D3D12. On Vulkan, whether the surface offered
            /// TRANSFER_DST usage at the last create or resize: only COLOR_ATTACHMENT is guaranteed. On the
            /// null backend, device_desc::nullBackBufferTransferDestination. When false, write the back
            /// buffers through render passes only; renderer::render then clears them with a draw.
            /// </summary>
            [[nodiscard]] bool back_buffer_transfer_destination() const noexcept;

            /// <summary>
            /// The current description: size after resize(), format (as created, which may be the Vulkan
            /// substitute) and buffer count as created.
            /// </summary>
            [[nodiscard]] const swapchain_desc &desc() const noexcept;

            /// <summary>
            /// The device this swapchain was created on.
            /// </summary>
            [[nodiscard]] device &owner() const noexcept;
    };
}
