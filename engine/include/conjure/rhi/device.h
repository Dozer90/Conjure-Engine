#pragma once

#include "conjure/rhi/backend.h"
#include "conjure/rhi/native_window.h"
#include "conjure/rhi/null_device_stats.h"

#include "conjure/core/api.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>

// The graphics device (docs/design/02_renderer.md 4.1, R15). A device owns one nvrhi::IDevice
// created over the requested backend; conjure_renderer records into it through native_device().
// NVRHI itself stays in engine/src: this header forward-declares nvrhi::IDevice only.
//
// Threading: creation, destruction, run_garbage_collection, wait_idle and wait_for_submission belong to the render
// thread (the main thread in v1). is_lost() may be read from any thread.

namespace nvrhi {
    class IDevice;
    class IEventQuery;
}

namespace conjure::rhi {

    /// <summary>
    /// A failure the null backend can be told to report once, so the engine's error paths run in
    /// CTest without a GPU: WAIT_IDLE makes the next waitForIdle fail (wait_idle() then marks the
    /// device lost), PRESENT makes the next null swapchain present report device loss.
    /// ACQUIRE_OUT_OF_DATE makes the next null swapchain acquire fail with rhi_error::OUT_OF_DATE and
    /// PRESENT_FAILED the next present with rhi_error::PRESENT_FAILED; neither marks the device lost
    /// or advances the back-buffer index, the way a real swapchain refuses without device loss.
    /// PRESENT_OUT_OF_DATE makes the next present fail with rhi_error::OUT_OF_DATE the same way.
    /// SUBMISSION_WAIT makes the next device::wait_for_submission see device loss, the way a GPU that hangs
    /// while the CPU waits for it is removed (the device is then lost). EVENT_QUERY makes the next
    /// createEventQuery return null and report an error, without marking the device lost.
    /// GRAPHICS_PIPELINE makes the next createGraphicsPipeline return null and report an error, the way a
    /// driver refuses a pipeline, without marking the device lost (a call the null device refuses for a
    /// missing vertex shader does not count). TEXTURE does the same to the next createTexture, the way a device
    /// out of memory refuses a texture (a call refused for a zero size or an unknown format does not count, nor
    /// do staging textures or handles for native textures).
    /// </summary>
    enum class null_fault : u8 {
        NONE = 0,
        WAIT_IDLE,
        PRESENT,
        ACQUIRE_OUT_OF_DATE,
        PRESENT_FAILED,
        GRAPHICS_PIPELINE,
        TEXTURE,
        PRESENT_OUT_OF_DATE,
        SUBMISSION_WAIT,
        EVENT_QUERY
    };

    struct device_desc {
        graphics_backend backend = graphics_backend::NULL_DEVICE;
        bool enableDebugLayer = false;          // D3D12 debug layer / Vulkan validation layers + NVRHI validation
        bool enableGpuValidation = false;       // D3D12 GPU-based validation (needs enableDebugLayer)
        u32 adapterIndex = 0;                   // index among the hardware adapters, highest performance first
        bool preferSoftwareAdapter = false;     // WARP (D3D12) / a CPU ICD (Vulkan); golden tests and CI
        native_window window = {};              // Vulkan: selects the surface instance extensions; NONE = headless
        // NULL_DEVICE only: the device_capabilities::msaaSampleCounts the null device reports, so tests can stand
        // in for a device with fewer counts (Vulkan guarantees only 1 | 4). Must satisfy
        // is_valid_msaa_sample_counts on every backend. The null device only reports it: it creates textures and
        // pipelines of any sample count.
        u32 nullMsaaSampleCounts = MSAA_SAMPLE_COUNTS_ALL;
        // Null backend only: false gives its swapchains back buffers that cannot be transfer destinations, like
        // a Vulkan surface without TRANSFER_DST, so the render-pass clear runs in CTest. Ignored elsewhere.
        bool nullBackBufferTransferDestination = true;
        // Null backend only: the maxTextureDimension2d its capabilities report (at least 1, or the description is
        // INVALID_DESC), so a test stands in for a GPU with a smaller limit, such as a Vulkan GPU at the 4096 minimum.
        // The null device does not refuse a larger texture. Ignored elsewhere.
        u32 nullMaxTextureDimension2d = 16384;
    };

    class CONJURE_API device {
        private:
            struct impl;
            struct create_tag {};

            std::unique_ptr<impl> mImpl{};

            // The swapchain reaches the backend through the private state (engine/src/rhi/device_impl.h).
            friend class swapchain;

        public:
            explicit device(create_tag);
            ~device();

            device(const device &) = delete;
            device &operator=(const device &) = delete;

        public:
            /// <summary>
            /// Creates the NVRHI device for the requested backend. Fails with core::error_code::UNSUPPORTED
            /// when the backend is not compiled in, rhi_error::INVALID_DESC when the description is
            /// inconsistent (backend out of range, GPU validation without the debug layer, nullMsaaSampleCounts
            /// failing is_valid_msaa_sample_counts, a null device with nullMaxTextureDimension2d 0), and
            /// rhi_error::DEVICE_CREATION_FAILED when the API refuses (its message is quoted).
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<device>> create(const device_desc &desc);

            /// <summary>
            /// The backend this device runs on.
            /// </summary>
            [[nodiscard]] graphics_backend backend() const noexcept;

            /// <summary>
            /// The description the device was created from.
            /// </summary>
            [[nodiscard]] const device_desc &desc() const noexcept;

            /// <summary>
            /// Adapter name, limits and queue availability of the created device.
            /// </summary>
            [[nodiscard]] const device_capabilities &capabilities() const noexcept;

            /// <summary>
            /// True once the device was removed: NVRHI reported it (its "Device Removed!" error after a queue
            /// submit), a present, acquire or wait saw it, or the API answers it to a poll (GetDeviceRemovedReason
            /// on D3D12, a timeline semaphore query on Vulkan). Every later present fails with
            /// rhi_error::DEVICE_LOST; the owner must recreate everything.
            /// </summary>
            [[nodiscard]] bool is_lost() const noexcept;

            /// <summary>
            /// Non-owning NVRHI device for in-engine modules. Never exposed to game code.
            /// </summary>
            [[nodiscard]] nvrhi::IDevice *native_device() const noexcept;

            /// <summary>
            /// Releases the resources of command lists that finished executing. Call once per frame. Does
            /// nothing once the device is lost (is_lost()).
            /// </summary>
            void run_garbage_collection();

            /// <summary>
            /// Blocks until the GPU is idle. A failed wait marks the device lost.
            /// </summary>
            void wait_idle();

            /// <summary>
            /// Blocks until the graphics-queue submission 'submissionId' (the value nvrhi's executeCommandLists
            /// returned; 0 is none) has finished on the GPU. 'query' is an event query set on the graphics queue
            /// right after that submission: D3D12 and the null backend wait on it; Vulkan waits on the queue's
            /// timeline semaphore instead, because NVRHI's Vulkan event-query wait throws vk::DeviceLostError on a
            /// lost device. Fails with rhi_error::DEVICE_LOST, and marks the device lost, when the device is lost
            /// before or during the wait. A render-thread call.
            /// </summary>
            [[nodiscard]] core::result<void> wait_for_submission(u64 submissionId, nvrhi::IEventQuery &query);

            /// <summary>
            /// Snapshot of what the null backend recorded; nullopt on D3D12 and Vulkan.
            /// </summary>
            [[nodiscard]] std::optional<null_device_stats> null_stats() const;

            /// <summary>
            /// Resets the null backend's counters; no effect on other backends.
            /// </summary>
            void reset_null_stats();

            /// <summary>
            /// Behaves as if the API reported device removal: routes NVRHI's own "Device Removed!" error
            /// through the message callback so is_lost() becomes true. Exists for the engine's device-loss
            /// tests on every backend.
            /// </summary>
            void simulate_device_loss();

            /// <summary>
            /// Arms one failure on the null backend (null_fault): the first 'matchingCallsToSkip' calls that
            /// match it succeed, the next one reports it and disarms. Arming replaces any failure still armed;
            /// NONE disarms without a failure. No effect on D3D12 and Vulkan.
            /// </summary>
            void inject_null_fault(null_fault fault, u32 matchingCallsToSkip = 0);
    };
}
