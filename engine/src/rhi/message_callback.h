#pragma once

#include <nvrhi/nvrhi.h>

#include <atomic>
#include <string_view>

// Routes NVRHI messages to LOG_RHI (docs/design/02_renderer.md 6): Info -> INFO, Warning -> WARN,
// Error -> ERROR, Fatal -> ERROR. NVRHI's device-removal report, an Error whose text is
// NVRHI_DEVICE_REMOVED_MESSAGE, and any Fatal message also set the lost flag that device::is_lost() reads.
// One instance per device; it must outlive the NVRHI device it was handed to.

namespace conjure::rhi {

    /// <summary>
    /// The text of NVRHI's device-removal report. The pinned NVRHI sends it at MessageSeverity::Error, never Fatal,
    /// when a Vulkan queue operation detects loss or D3D12's GetDeviceRemovedReason fails after executeCommandLists.
    /// An NVRHI update must keep this spelling or change it here.
    /// </summary>
    inline constexpr std::string_view NVRHI_DEVICE_REMOVED_MESSAGE = "Device Removed!";

    class message_callback final : public nvrhi::IMessageCallback {
        private:
            std::atomic<bool> mLost = false;
            std::atomic<bool> mRemovalReported = false;

        public:
            message_callback();
            ~message_callback() override;

        public:
            /// <summary>
            /// NVRHI entry point; safe from any thread.
            /// </summary>
            void message(nvrhi::MessageSeverity severity, const char *messageText) override;

            /// <summary>
            /// True once NVRHI's device-removal report or a Fatal message arrived, or mark_lost() was called.
            /// </summary>
            [[nodiscard]] bool is_lost() const noexcept {
                return mLost.load(std::memory_order_acquire);
            }

            /// <summary>
            /// Records device removal detected by a backend (DXGI_ERROR_DEVICE_REMOVED, VK_ERROR_DEVICE_LOST).
            /// </summary>
            void mark_lost() noexcept {
                mLost.store(true, std::memory_order_release);
            }
    };
}
