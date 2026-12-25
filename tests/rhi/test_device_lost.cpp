#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "rhi_test_support.h"

#include "rhi/backends/null/null_device.h"
#include "rhi/message_callback.h"

#include "conjure/rhi/device.h"
#include "conjure/rhi/rhi_error.h"
#include "conjure/rhi/swapchain.h"

#include "conjure/core/log.h"

#include <nvrhi/nvrhi.h>
#if defined(CONJURE_RHI_VULKAN)
#include <vulkan/vulkan-backend.h>
#endif

#include <array>
#include <memory>

// Device loss (docs/design/02_renderer.md 6, 10 "test_device_lost"). NVRHI reports removal as an
// Error whose text is "Device Removed!"; a Fatal message counts as removal too. The message callback is
// reached through nvrhi::IDevice::getMessageCallback(), the one public route to it, which is why this
// file includes the NVRHI header. Vulkan cases also call Queue directly to inspect its wait result
// and last finished ID, neither of which the public event-query interface exposes.

using namespace conjure;
using namespace conjure::rhi;
using namespace conjure::testing;
using namespace conjure::testing::rhi_support;

#if defined(CONJURE_RHI_VULKAN)
namespace {
    // The pinned NVRHI uses the application's dispatcher. Run its real device and queue with two
    // timeline submissions, replacing only the driver. Restore the table even if an assertion fails.
    struct queue_driver {
        vk::detail::DispatchLoaderDynamic saved = VULKAN_HPP_DEFAULT_DISPATCHER;
        VkResult counterResult = VK_SUCCESS;
        VkResult waitResult = VK_SUCCESS;
        VkResult sparseResult = VK_SUCCESS;
        u64 completed = 1;
        std::array<u64, 2> timelines = {};
        u32 createdTimelines = 0;
        VkSemaphore firstRead = VK_NULL_HANDLE;
        VkSemaphore lastRead = VK_NULL_HANDLE;
        u32 counterReads = 0;
        u32 waits = 0;
        u32 sparseBinds = 0;
        u32 destroyed = 0;

        template <typename Desc, typename Handle>
        static VKAPI_ATTR VkResult VKAPI_CALL create_object(
          VkDevice device, const Desc *, const VkAllocationCallbacks *, Handle *handle
        ) {
            *handle = reinterpret_cast<Handle>(device);
            return VK_SUCCESS;
        }

        template <typename Handle>
        static VKAPI_ATTR void VKAPI_CALL destroy_object(VkDevice device, Handle, const VkAllocationCallbacks *) {
            ++reinterpret_cast<queue_driver *>(device)->destroyed;
        }

        queue_driver() {
            auto &driver = VULKAN_HPP_DEFAULT_DISPATCHER;
            driver.vkCreateSemaphore = [](
              VkDevice device, const VkSemaphoreCreateInfo *, const VkAllocationCallbacks *, VkSemaphore *handle
            ) {
                auto &probe = *reinterpret_cast<queue_driver *>(device);
                if (probe.createdTimelines >= probe.timelines.size()) {
                    return VK_ERROR_INITIALIZATION_FAILED;
                }
                *handle = reinterpret_cast<VkSemaphore>(&probe.timelines[probe.createdTimelines++]);
                return VK_SUCCESS;
            };
            driver.vkCreatePipelineCache = &create_object;
            driver.vkCreateDescriptorSetLayout = &create_object;
            driver.vkDestroySemaphore = &destroy_object;
            driver.vkDestroyPipelineCache = &destroy_object;
            driver.vkDestroyDescriptorSetLayout = &destroy_object;
            driver.vkGetPhysicalDeviceProperties2 = [](VkPhysicalDevice, VkPhysicalDeviceProperties2 *) {};
            driver.vkQueueSubmit = [](VkQueue, u32, const VkSubmitInfo *, VkFence) { return VK_SUCCESS; };
            driver.vkGetSemaphoreCounterValue = [](VkDevice device, VkSemaphore timeline, u64 *value) {
                auto &probe = *reinterpret_cast<queue_driver *>(device);
                if (probe.counterReads == 0) {
                    probe.firstRead = timeline;
                }
                probe.lastRead = timeline;
                ++probe.counterReads;
                *value = probe.counterResult == VK_SUCCESS ? probe.completed : UINT64_MAX;
                return probe.counterResult;
            };
            driver.vkWaitSemaphores = [](VkDevice device, const VkSemaphoreWaitInfo *, u64) {
                auto &probe = *reinterpret_cast<queue_driver *>(device);
                ++probe.waits;
                return probe.waitResult;
            };
            driver.vkGetPhysicalDeviceSparseImageFormatProperties = [](
              VkPhysicalDevice, VkFormat, VkImageType, VkSampleCountFlagBits, VkImageUsageFlags,
              VkImageTiling, u32 *count, VkSparseImageFormatProperties *
            ) { *count = 0; };
            driver.vkGetImageSparseMemoryRequirements =
              [](VkDevice, VkImage, u32 *count, VkSparseImageMemoryRequirements *) { *count = 0; };
            driver.vkQueueBindSparse = [](VkQueue queue, u32, const VkBindSparseInfo *, VkFence) {
                auto &probe = *reinterpret_cast<queue_driver *>(queue);
                ++probe.sparseBinds;
                return probe.sparseResult;
            };
        }

        ~queue_driver() {
            VULKAN_HPP_DEFAULT_DISPATCHER = saved;
        }

        queue_driver(const queue_driver &) = delete;
        queue_driver &operator=(const queue_driver &) = delete;
        queue_driver(queue_driver &&) = delete;
        queue_driver &operator=(queue_driver &&) = delete;

        nvrhi::vulkan::DeviceHandle open(nvrhi::IMessageCallback *callback, bool withCompute = false) {
            nvrhi::vulkan::DeviceDesc desc = {};
            desc.errorCB = callback;
            desc.physicalDevice = reinterpret_cast<VkPhysicalDevice>(this);
            desc.device = reinterpret_cast<VkDevice>(this);
            desc.graphicsQueue = reinterpret_cast<VkQueue>(this);
            desc.graphicsQueueIndex = 0;
            if (withCompute) {
                desc.computeQueue = reinterpret_cast<VkQueue>(&timelines[1]);
                desc.computeQueueIndex = 1;
            }
            return nvrhi::vulkan::createDevice(desc);
        }
    };

    void bind_sparse(nvrhi::vulkan::IDevice &native) {
        nvrhi::TextureDesc desc = {};
        desc.format = nvrhi::Format::RGBA8_UNORM;
        desc.isTiled = true;
        const nvrhi::TextureHandle image = native.createHandleForNativeTexture(
          nvrhi::ObjectTypes::VK_Image, nvrhi::Object(u64{1}), desc
        );
        REQUIRE(image != nullptr);
        native.updateTextureTileMappings(image.Get(), nullptr, 0);
    }
}
#endif

TEST_SUITE("rhi/device_lost") {

#if defined(CONJURE_RHI_VULKAN)
    TEST_CASE("device_lost - two Vulkan queue failures during collection report one removal") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> owner = make_null_device();
        queue_driver driver = {};
        {
            const auto native = driver.open(owner->native_device()->getMessageCallback(), true);
            REQUIRE(native != nullptr);
            REQUIRE(driver.createdTimelines == 2);
            REQUIRE_FALSE(owner->is_lost());
            driver.counterResult = VK_ERROR_DEVICE_LOST;

            native->runGarbageCollection();

            CHECK(driver.counterReads == 2);
            CHECK(driver.firstRead != driver.lastRead);
            CHECK(owner->is_lost());
        }
        CHECK(driver.destroyed == 4);
        CHECK(logs.contains(core::log_level::ERR, "nvrhi: Device Removed! (device lost)"));
        CHECK(logs.count(core::log_level::ERR) == 1);
    }

    TEST_CASE("device_lost - Vulkan queue reports a mid-frame loss and keeps the last completion") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> owner = make_null_device();
        queue_driver driver = {};
        {
            const auto native = driver.open(owner->native_device()->getMessageCallback());
            REQUIRE(native != nullptr);
            auto *queue = static_cast<nvrhi::vulkan::Device *>(native.Get())->getQueue(nvrhi::CommandQueue::Graphics);
            REQUIRE(queue != nullptr);
            REQUIRE(queue->submit(nullptr, 0) == 1);
            REQUIRE(queue->pollCommandList(1));
            REQUIRE(queue->getLastFinishedID() == 1);
            REQUIRE(queue->submit(nullptr, 0) == 2);
            REQUIRE_FALSE(owner->is_lost());
            driver.counterReads = 0;

            SUBCASE("poll the in-flight command list") {
                driver.counterResult = VK_ERROR_DEVICE_LOST;
                CHECK_FALSE(queue->pollCommandList(2));
                CHECK(driver.counterReads == 1);
            }
            SUBCASE("collect while the second submission is in flight") {
                driver.counterResult = VK_ERROR_DEVICE_LOST;
                native->runGarbageCollection();
                CHECK(driver.counterReads == 1);
            }
            SUBCASE("query the completed instance") {
                driver.counterResult = VK_ERROR_DEVICE_LOST;
                CHECK(native->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics) == 0);
                CHECK(driver.counterReads == 1);
            }
            SUBCASE("wait for the in-flight command list") {
                driver.waitResult = VK_ERROR_DEVICE_LOST;
                CHECK_FALSE(queue->waitCommandList(2, UINT64_MAX));
                CHECK(driver.waits == 1);
            }
            SUBCASE("lose the device in the poll before waiting") {
                driver.counterResult = VK_ERROR_DEVICE_LOST;
                CHECK_FALSE(queue->waitCommandList(2, UINT64_MAX));
                CHECK(driver.counterReads == 1);
                CHECK(driver.waits == 0);
            }
            SUBCASE("bind sparse memory") {
                driver.sparseResult = VK_ERROR_DEVICE_LOST;
                bind_sparse(*native);
                CHECK(driver.sparseBinds == 1);
            }
            CHECK(queue->getLastFinishedID() == 1);
            CHECK(owner->is_lost());
            owner->run_garbage_collection();
            CHECK(owner->null_stats().value().garbageCollections == 0);
        }
        CHECK(driver.destroyed == 3);
        CHECK(logs.contains(core::log_level::ERR, "nvrhi: Device Removed! (device lost)"));
        CHECK(logs.count(core::log_level::ERR) == 1);
    }

    TEST_CASE("device_lost - Vulkan queue distinguishes a timeout from loss and finishes a healthy frame") {
        const std::unique_ptr<device> owner = make_null_device();
        queue_driver driver = {};
        {
            const auto native = driver.open(owner->native_device()->getMessageCallback());
            REQUIRE(native != nullptr);
            auto *queue = static_cast<nvrhi::vulkan::Device *>(native.Get())->getQueue(nvrhi::CommandQueue::Graphics);
            REQUIRE(queue != nullptr);
            driver.completed = 0;
            REQUIRE(queue->submit(nullptr, 0) == 1);
            CHECK_FALSE(queue->pollCommandList(1));
            driver.waitResult = VK_TIMEOUT;
            CHECK_FALSE(queue->waitCommandList(1, 0));
            CHECK_FALSE(owner->is_lost());
            driver.waitResult = VK_SUCCESS;
            CHECK(queue->waitCommandList(1, UINT64_MAX));
            CHECK(driver.waits == 2);
            driver.completed = 1;
            CHECK(queue->pollCommandList(1));
            CHECK(native->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics) == 1);
            bind_sparse(*native);
            CHECK(driver.sparseBinds == 1);
            native->runGarbageCollection();
            CHECK(queue->getLastFinishedID() == 1);
            CHECK_FALSE(owner->is_lost());
        }
        CHECK(driver.destroyed == 3);
    }
#endif

    TEST_CASE("device_lost - a silent mark preserves the first removal report on each device") {
        log_capture logs = {};
        logs.allow_errors();
        for (u32 index = 0; index < 2; ++index) {
            const std::unique_ptr<device> owner = make_null_device();
            auto *callback = dynamic_cast<message_callback *>(owner->native_device()->getMessageCallback());
            REQUIRE(callback != nullptr);
            callback->mark_lost();
            REQUIRE(owner->is_lost());
            CHECK(logs.count(core::log_level::ERR) == index);

            owner->simulate_device_loss();
            CHECK(logs.contains(core::log_level::ERR, "nvrhi: Device Removed! (device lost)"));
            CHECK(logs.count(core::log_level::ERR) == index + 1);
            owner->simulate_device_loss();
            CHECK(logs.count(core::log_level::ERR) == index + 1);
        }
    }

    TEST_CASE("device_lost - an injected Fatal message sets is_lost") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IMessageCallback *callback = created->native_device()->getMessageCallback();
        REQUIRE(callback != nullptr);

        callback->message(nvrhi::MessageSeverity::Fatal, "GPU removed by test");

        CHECK(created->is_lost());
        CHECK(logs.contains(core::log_level::ERR, "GPU removed by test"));
        CHECK(logs.contains(core::log_level::ERR, "device lost"));
    }

    TEST_CASE("device_lost - Info, Warning and Error messages are logged at their level and keep the device") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IMessageCallback *callback = created->native_device()->getMessageCallback();
        REQUIRE(callback != nullptr);

        callback->message(nvrhi::MessageSeverity::Info, "info text");
        callback->message(nvrhi::MessageSeverity::Warning, "warning text");
        callback->message(nvrhi::MessageSeverity::Error, "error text");
        callback->message(nvrhi::MessageSeverity::Warning, nullptr);

        CHECK_FALSE(created->is_lost());
        CHECK(logs.contains(core::log_level::INFO, "nvrhi: info text"));
        CHECK(logs.contains(core::log_level::WARN, "nvrhi: warning text"));
        CHECK(logs.contains(core::log_level::ERR, "nvrhi: error text"));
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("device_lost - a lost device refuses to create a swapchain") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        created->simulate_device_loss();
        CONJURE_CHECK_ERROR(
          swapchain::create(*created, headless_window(), small_swapchain_desc()),
          rhi_error::DEVICE_LOST
        );
    }

    TEST_CASE("device_lost - acquire, present and resize fail with DEVICE_LOST once the device is lost") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        CONJURE_CHECK_OK(chain.value()->acquire());
        CONJURE_CHECK_OK(chain.value()->present());

        created->simulate_device_loss();

        CONJURE_CHECK_ERROR(chain.value()->acquire(), rhi_error::DEVICE_LOST);
        CONJURE_CHECK_ERROR(chain.value()->present(), rhi_error::DEVICE_LOST);
        CONJURE_CHECK_ERROR(chain.value()->resize(16, 16), rhi_error::DEVICE_LOST);
        // The back buffers stay readable so the renderer can tear down without dereferencing null.
        CHECK(chain.value()->back_buffer(0) != nullptr);
        const null_device_stats stats = created->null_stats().value();
        CHECK(stats.acquires == 1);
        CHECK(stats.presents == 1);
    }

    TEST_CASE("device_lost - the loss is sticky across garbage collection and wait_idle") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        created->simulate_device_loss();
        created->run_garbage_collection();
        created->wait_idle();
        CHECK(created->is_lost());
    }

    TEST_CASE("device_lost - destroying a lost device and its swapchain is safe") {
        log_capture logs = {};
        logs.allow_errors();
        std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        created->simulate_device_loss();
        chain.value().reset();
        created.reset();
        CHECK(logs.contains(core::log_level::INFO, "destroying null device"));
    }

    TEST_CASE("regression - code sweep A5-2 NVRHI's device-removed Error marks the device lost") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IMessageCallback *callback = created->native_device()->getMessageCallback();
        REQUIRE(callback != nullptr);

        // The exact text and severity the pinned NVRHI sends when a Vulkan submit catches vk::DeviceLostError and
        // when D3D12's GetDeviceRemovedReason fails after executeCommandLists.
        callback->message(nvrhi::MessageSeverity::Error, "Device Removed!");

        CHECK(created->is_lost());
        CHECK(logs.contains(core::log_level::ERR, "nvrhi: Device Removed! (device lost)"));
    }

    TEST_CASE("device_lost - an Error that only mentions removal keeps the device") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IMessageCallback *callback = created->native_device()->getMessageCallback();
        REQUIRE(callback != nullptr);

        // Only NVRHI's report itself is a removal; a validation error quoting it is not.
        callback->message(nvrhi::MessageSeverity::Error, "Device Removed! was reported earlier");
        callback->message(nvrhi::MessageSeverity::Warning, "Device Removed!");

        CHECK_FALSE(created->is_lost());
    }

    TEST_CASE("device_lost - simulate_device_loss sends NVRHI's own removal report") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        created->simulate_device_loss();
        CHECK(created->is_lost());
        CHECK(logs.contains(core::log_level::ERR, "nvrhi: Device Removed! (device lost)"));
    }

    TEST_CASE("regression - code sweep A5-1 garbage collection on a lost device does not reach NVRHI") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        created->simulate_device_loss();
        created->reset_null_stats();

        // A known loss must skip collection entirely, including the Vulkan timeline reads.
        created->run_garbage_collection();

        CHECK(created->null_stats().value().garbageCollections == 0);
    }

    TEST_CASE("regression - code sweep A5-2 swapchain teardown after NVRHI's removal report skips garbage collection") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        nvrhi::IMessageCallback *callback = created->native_device()->getMessageCallback();
        REQUIRE(callback != nullptr);
        created->reset_null_stats();

        callback->message(nvrhi::MessageSeverity::Error, "Device Removed!");
        chain.value().reset();

        const null_device_stats stats = created->null_stats().value();
        CHECK(stats.waitsForIdle == 0);
        CHECK(stats.garbageCollections == 0);
    }

    TEST_CASE("regression - code sweep A5-1 a device whose last wait fails is destroyed without garbage collection") {
        log_capture logs = {};
        logs.allow_errors();
        std::unique_ptr<device> created = make_null_device();
        // A second reference keeps the null NVRHI device, and so its counters, alive after the wrapper is
        // destroyed. Its statistics never touch the message callback the wrapper owned.
        const nvrhi::DeviceHandle native = created->native_device();
        null_backend::null_device *nullDevice = dynamic_cast<null_backend::null_device *>(native.Get());
        REQUIRE(nullDevice != nullptr);
        created->reset_null_stats();
        // The null device's stand-in for NVRHI's waitForIdle answering false after catching vk::DeviceLostError.
        created->inject_null_fault(null_fault::WAIT_IDLE);

        created.reset();

        const null_device_stats stats = nullDevice->stats();
        CHECK(stats.waitsForIdle == 1);
        CHECK(stats.garbageCollections == 0);
        CHECK(logs.contains(core::log_level::ERR, "waitForIdle failed while destroying the null device"));
        CHECK(logs.contains(core::log_level::INFO, "destroying null device"));
    }

    TEST_CASE("device_lost - wait_for_submission on a healthy device waits on the event query") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IDevice &native = *created->native_device();
        const nvrhi::EventQueryHandle query = native.createEventQuery();
        REQUIRE(query != nullptr);
        created->reset_null_stats();

        // A query never set stands for no submission: nothing to wait for.
        CONJURE_CHECK_OK(created->wait_for_submission(0, *query));
        native.setEventQuery(query, nvrhi::CommandQueue::Graphics);
        CONJURE_CHECK_OK(created->wait_for_submission(1, *query));

        CHECK(created->null_stats().value().eventQueryWaits == 1);
        CHECK_FALSE(created->is_lost());
    }

    TEST_CASE("regression - code sweep A6-2 a loss during wait_for_submission fails with DEVICE_LOST") {
        // On Vulkan the RHI wait reports a device lost during the timeline semaphore wait.
        // SUBMISSION_WAIT stands in for it on the null device.
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IDevice &native = *created->native_device();
        const nvrhi::EventQueryHandle query = native.createEventQuery();
        REQUIRE(query != nullptr);
        native.setEventQuery(query, nvrhi::CommandQueue::Graphics);
        created->reset_null_stats();
        created->inject_null_fault(null_fault::SUBMISSION_WAIT);

        const core::result<void> waited = created->wait_for_submission(1, *query);

        CONJURE_CHECK_ERROR(waited, rhi_error::DEVICE_LOST);
        CHECK(created->is_lost());
        CHECK(logs.contains(core::log_level::ERR, "the null device was lost while waiting for submission 1"));
        CHECK(created->null_stats().value().eventQueryWaits == 0);
    }

    TEST_CASE("device_lost - wait_for_submission on a lost device fails without waiting") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        nvrhi::IDevice &native = *created->native_device();
        const nvrhi::EventQueryHandle query = native.createEventQuery();
        REQUIRE(query != nullptr);
        native.setEventQuery(query, nvrhi::CommandQueue::Graphics);
        created->simulate_device_loss();
        created->reset_null_stats();

        CONJURE_CHECK_ERROR(created->wait_for_submission(1, *query), rhi_error::DEVICE_LOST);
        CHECK(created->null_stats().value().eventQueryWaits == 0);
    }
}
