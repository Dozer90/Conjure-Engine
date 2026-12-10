#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "rhi_test_support.h"

#include "rhi/backends/null/null_device.h"

#include "conjure/rhi/device.h"
#include "conjure/rhi/rhi_error.h"
#include "conjure/rhi/swapchain.h"

#include "conjure/core/log.h"

#include <nvrhi/nvrhi.h>

#include <memory>

// Device loss (docs/design/02_renderer.md 6, 10 "test_device_lost"). NVRHI reports removal as an
// Error whose text is "Device Removed!"; a Fatal message counts as removal too. The message callback is
// reached through nvrhi::IDevice::getMessageCallback(), the one public route to it, which is why this
// file includes the NVRHI header.

using namespace conjure;
using namespace conjure::rhi;
using namespace conjure::testing;
using namespace conjure::testing::rhi_support;

TEST_SUITE("rhi/device_lost") {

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

        // On Vulkan NVRHI's collection queries a timeline semaphore and throws vk::DeviceLostError on a lost device.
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
        // On Vulkan the renderer's frames-in-flight wait went through NVRHI's event-query wait, which throws
        // vk::DeviceLostError when the GPU is lost while the CPU waits; nothing catches it. The rhi wait reports the
        // loss instead, and SUBMISSION_WAIT stands in for it on the null device.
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
