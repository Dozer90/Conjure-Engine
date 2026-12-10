#include "rhi/backends/null/null_swapchain.h"

#include "rhi/backends/null/null_device.h"
#include "rhi/backends/null/null_resources.h"
#include "rhi/message_callback.h"
#include "rhi/texture_format_mapping.h"

#include "conjure/rhi/rhi_error.h"

#include "conjure/core/error.h"

#include <format>
#include <utility>

using namespace conjure;
using namespace conjure::rhi;
using namespace conjure::rhi::null_backend;

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

null_swapchain::null_swapchain(null_device &device, const swapchain_desc &desc, bool transferDestination) :
    mDevice(device),
    mDesc(desc),
    mTransferDestination(transferDestination) {
    create_back_buffers();
    mDevice.record([](null_device_stats &stats) {
        ++stats.swapchainsCreated;
    });
}

null_swapchain::~null_swapchain() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<u32> null_swapchain::acquire() {
    mDevice.record([](null_device_stats &stats) {
        ++stats.acquires;
    });
    if (mDevice.consume_fault(null_fault::ACQUIRE_OUT_OF_DATE)) {
        // What a minimised window or a failed resize gives a real swapchain: the device is healthy and
        // the caller skips the frame until an acquire succeeds again.
        return core::make_error(rhi_error::OUT_OF_DATE, "null acquire refused as out of date (injected null_fault)");
    }
    return mCurrentIndex;
}

core::result<void> null_swapchain::present() {
    mDevice.record([](null_device_stats &stats) {
        ++stats.presents;
    });
    if (mDevice.consume_fault(null_fault::PRESENT)) {
        // Mirrors the D3D12 and Vulkan backends: the present that observes removal marks the device
        // lost and reports DEVICE_LOST; the image is not advanced.
        mDevice.messages().mark_lost();
        return core::make_error(rhi_error::DEVICE_LOST, "null present reported device loss (injected null_fault)");
    }
    if (mDevice.consume_fault(null_fault::PRESENT_FAILED)) {
        // A refusal without removal (DXGI_ERROR_INVALID_CALL, an unexpected VkResult): the device stays
        // healthy and the image is not advanced.
        return core::make_error(rhi_error::PRESENT_FAILED, "null present refused (injected null_fault)");
    }
    if (mDevice.consume_fault(null_fault::PRESENT_OUT_OF_DATE)) {
        // A Vulkan surface that changed under the swapchain (VK_ERROR_OUT_OF_DATE_KHR): the device stays healthy,
        // the image is not advanced, and the caller resizes.
        return core::make_error(rhi_error::OUT_OF_DATE, "null present refused as out of date (injected null_fault)");
    }
    mCurrentIndex = (mCurrentIndex + 1) % mDesc.bufferCount;
    return core::result<void>::success();
}

core::result<void> null_swapchain::resize(u32 width, u32 height) {
    if (width == 0 || height == 0) {
        return core::make_error(rhi_error::INVALID_DESC, "swapchain size must be non-zero, got {}x{}", width, height);
    }
    // DXGI's ResizeBuffers refuses while anything outside the swapchain references a back buffer. The null
    // chain refuses the same way, so "drop the framebuffers over the back buffers, then resize" is a rule
    // the headless tests enforce and not one only a real window can break (code sweep F044).
    for (u32 index = 0; index < mBackBuffers.size(); ++index) {
        const unsigned long references = mBackBuffers[index]->GetRefCount();
        if (references > 1) {
            return core::make_error(
              rhi_error::SWAPCHAIN_CREATION_FAILED,
              "null swapchain resize refused: back buffer {} is still referenced {} time(s) outside the swapchain "
              "(a framebuffer over it must be released first)",
              index,
              references - 1
            );
        }
    }
    mDesc.width = width;
    mDesc.height = height;
    mBackBuffers.clear();
    create_back_buffers();
    mCurrentIndex = 0;
    mDevice.record([](null_device_stats &stats) {
        ++stats.resizes;
    });
    return core::result<void>::success();
}

nvrhi::ITexture *null_swapchain::back_buffer(u32 index) const noexcept {
    if (index >= mBackBuffers.size()) {
        return nullptr;
    }
    return mBackBuffers[index].Get();
}

u32 null_swapchain::buffer_count() const noexcept {
    // The number of back_buffer() indices that answer non-null, like every other backend.
    return static_cast<u32>(mBackBuffers.size());
}

u32 null_swapchain::current_index() const noexcept {
    return mCurrentIndex;
}

const swapchain_desc &null_swapchain::desc() const noexcept {
    return mDesc;
}

bool null_swapchain::back_buffer_transfer_destination() const noexcept {
    return mTransferDestination;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

void null_swapchain::create_back_buffers() {
    mBackBuffers.reserve(mDesc.bufferCount);
    for (u32 index = 0; index < mDesc.bufferCount; ++index) {
        nvrhi::TextureDesc textureDesc = {};
        textureDesc.width = mDesc.width;
        textureDesc.height = mDesc.height;
        textureDesc.format = to_nvrhi_format(mDesc.format);
        textureDesc.dimension = nvrhi::TextureDimension::Texture2D;
        textureDesc.isRenderTarget = true;
        textureDesc.isShaderResource = false;
        textureDesc.initialState = nvrhi::ResourceStates::Present;
        textureDesc.keepInitialState = true;
        textureDesc.debugName = std::format("swapchain buffer {}", index);
        nvrhi::TextureHandle texture =
          mDevice.createHandleForNativeTexture(nvrhi::ObjectTypes::SharedHandle, nullptr, textureDesc);
        null_texture *created = dynamic_cast<null_texture *>(texture.Get());
        if (created != nullptr) {
            created->set_transfer_destination(mTransferDestination);
        }
        mBackBuffers.emplace_back(std::move(texture));
    }
}
