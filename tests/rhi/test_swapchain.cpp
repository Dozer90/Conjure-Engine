#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/test_environment.h"
#include "rhi_test_support.h"

#include "conjure/rhi/device.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/rhi_error.h"
#include "conjure/rhi/shader_library.h"
#include "conjure/rhi/swapchain.h"
#include "conjure/rhi/texture_format.h"

#include "rhi/backends/vulkan/vulkan_swapchain_rules.h"

#include "conjure/core/log.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <span>
#include <string_view>
#include <utility>

// swapchain.h: description validation on the null device and the real present path on the WARP
// D3D12 device ([gpu], docs/ARCHITECTURE.md 11 wave 2: "create and present a cleared swapchain").
// Next to them, where the Vulkan backend is compiled, a CPU Vulkan device records the barriers and
// the render pass a frame needs before any swapchain is involved: NVRHI is the API that case pins,
// so it lives in this file, which records through NVRHI already. Its fullscreen triangle is the one
// conjure_shaders built, read from CONJURE_TEST_SHADER_DIR (set by tests/rhi/CMakeLists.txt).

#ifndef CONJURE_TEST_SHADER_DIR
    #define CONJURE_TEST_SHADER_DIR ""
#endif

using namespace conjure;
using namespace conjure::rhi;
using namespace conjure::testing;
using namespace conjure::testing::rhi_support;
using conjure::rhi::vulkan_backend::format_substitution;

TEST_SUITE("rhi/swapchain") {

    TEST_CASE("swapchain_desc - defaults are a 3-buffer vsync RGBA8_SRGB chain without a size") {
        const swapchain_desc desc = {};
        CHECK(desc.width == 0);
        CHECK(desc.height == 0);
        CHECK(desc.bufferCount == 3);
        CHECK(desc.format == texture_format::RGBA8_SRGB);
        CHECK(desc.vsync);
    }

    TEST_CASE("swapchain - a zero size is an invalid description") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        swapchain_desc desc = small_swapchain_desc();
        desc.width = 0;
        CONJURE_CHECK_ERROR(swapchain::create(*created, headless_window(), desc), rhi_error::INVALID_DESC);
        desc = small_swapchain_desc();
        desc.height = 0;
        const core::result<std::unique_ptr<swapchain>> failed = swapchain::create(*created, headless_window(), desc);
        CONJURE_CHECK_ERROR(failed, rhi_error::INVALID_DESC);
        CHECK(failed.get_error().message().find("width and height") != std::string::npos);
    }

    TEST_CASE("swapchain - the buffer count must be between 2 and 16") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        swapchain_desc desc = small_swapchain_desc();
        desc.bufferCount = 1;
        CONJURE_CHECK_ERROR(swapchain::create(*created, headless_window(), desc), rhi_error::INVALID_DESC);
        desc.bufferCount = 0;
        CONJURE_CHECK_ERROR(swapchain::create(*created, headless_window(), desc), rhi_error::INVALID_DESC);
        desc.bufferCount = 17;
        CONJURE_CHECK_ERROR(swapchain::create(*created, headless_window(), desc), rhi_error::INVALID_DESC);
        desc.bufferCount = 2;
        CONJURE_CHECK_OK(swapchain::create(*created, headless_window(), desc));
        desc.bufferCount = 16;
        const core::result<std::unique_ptr<swapchain>> largest = swapchain::create(*created, headless_window(), desc);
        CONJURE_REQUIRE_OK(largest);
        CHECK(largest.value()->buffer_count() == 16);
    }

    TEST_CASE("swapchain - only presentable formats are accepted") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        const std::array<texture_format, 5> accepted = {
            texture_format::RGBA8_UNORM,
            texture_format::RGBA8_SRGB,
            texture_format::BGRA8_SRGB,
            texture_format::BGRA8_UNORM,
            texture_format::RGBA16_FLOAT,
        };
        for (const texture_format format : accepted) {
            CAPTURE(to_string(format));
            swapchain_desc desc = small_swapchain_desc();
            desc.format = format;
            CONJURE_CHECK_OK(swapchain::create(*created, headless_window(), desc));
        }
        const std::array<texture_format, 6> rejected = {
            texture_format::UNKNOWN,
            texture_format::R8_UNORM,
            texture_format::D32_FLOAT,
            texture_format::RGBA32_FLOAT,
            texture_format::BC7_SRGB,
            texture_format::COUNT,
        };
        for (const texture_format format : rejected) {
            CAPTURE(to_string(format));
            swapchain_desc desc = small_swapchain_desc();
            desc.format = format;
            const core::result<std::unique_ptr<swapchain>> failed = swapchain::create(
              *created,
              headless_window(),
              desc
            );
            CONJURE_CHECK_ERROR(failed, rhi_error::INVALID_DESC);
            CHECK(failed.get_error().message().find("cannot be presented") != std::string::npos);
        }
    }

    TEST_CASE("same_class_swapchain_format - pairs each 8-bit swapchain format with its other channel order") {
        using vulkan_backend::same_class_swapchain_format;
        CHECK(same_class_swapchain_format(texture_format::RGBA8_SRGB) == texture_format::BGRA8_SRGB);
        CHECK(same_class_swapchain_format(texture_format::BGRA8_SRGB) == texture_format::RGBA8_SRGB);
        CHECK(same_class_swapchain_format(texture_format::RGBA8_UNORM) == texture_format::BGRA8_UNORM);
        CHECK(same_class_swapchain_format(texture_format::BGRA8_UNORM) == texture_format::RGBA8_UNORM);
        // A partner keeps the encoding: an sRGB format never stands in for a UNORM one or the other way round.
        for (const texture_format format : {texture_format::RGBA8_SRGB, texture_format::BGRA8_UNORM}) {
            CAPTURE(to_string(format));
            CHECK(is_srgb(same_class_swapchain_format(format)) == is_srgb(format));
        }
        CHECK(same_class_swapchain_format(texture_format::RGBA16_FLOAT) == texture_format::UNKNOWN);
        CHECK(same_class_swapchain_format(texture_format::R8_UNORM) == texture_format::UNKNOWN);
        CHECK(same_class_swapchain_format(texture_format::UNKNOWN) == texture_format::UNKNOWN);
        CHECK(same_class_swapchain_format(texture_format::COUNT) == texture_format::UNKNOWN);
    }

    TEST_CASE("choose_surface_format - keeps the requested format when the surface offers it") {
        const std::array<texture_format, 4> offered = {
            texture_format::BGRA8_SRGB,
            texture_format::BGRA8_UNORM,
            texture_format::RGBA8_SRGB,
            texture_format::RGBA8_UNORM,
        };
        for (const texture_format wanted : offered) {
            CAPTURE(to_string(wanted));
            const core::result<vulkan_backend::surface_format_choice> chosen =
              vulkan_backend::choose_surface_format(wanted, offered, format_substitution::ALLOWED);
            CONJURE_REQUIRE_OK(chosen);
            CHECK(chosen.value().format == wanted);
            CHECK_FALSE(chosen.value().substituted);
        }
    }

    TEST_CASE("regression - code sweep F013 the Vulkan surface format chooser substitutes BGRA8 for RGBA8") {
        // An X11 surface offers the BGRA8 pair only: the default RGBA8_SRGB and the editor's RGBA8_UNORM each get
        // their same-class partner instead of a refused swapchain.
        const std::array<texture_format, 2> x11 = {texture_format::BGRA8_UNORM, texture_format::BGRA8_SRGB};
        const core::result<vulkan_backend::surface_format_choice> srgb =
          vulkan_backend::choose_surface_format(texture_format::RGBA8_SRGB, x11, format_substitution::ALLOWED);
        CONJURE_REQUIRE_OK(srgb);
        CHECK(srgb.value().format == texture_format::BGRA8_SRGB);
        CHECK(srgb.value().substituted);
        const core::result<vulkan_backend::surface_format_choice> unorm =
          vulkan_backend::choose_surface_format(texture_format::RGBA8_UNORM, x11, format_substitution::ALLOWED);
        CONJURE_REQUIRE_OK(unorm);
        CHECK(unorm.value().format == texture_format::BGRA8_UNORM);
        CHECK(unorm.value().substituted);
        // The other way round: a surface with the RGBA8 pair only serves a BGRA8 request.
        const std::array<texture_format, 1> rgbaOnly = {texture_format::RGBA8_SRGB};
        const core::result<vulkan_backend::surface_format_choice> bgra =
          vulkan_backend::choose_surface_format(texture_format::BGRA8_SRGB, rgbaOnly, format_substitution::ALLOWED);
        CONJURE_REQUIRE_OK(bgra);
        CHECK(bgra.value().format == texture_format::RGBA8_SRGB);
        CHECK(bgra.value().substituted);
    }

    TEST_CASE("choose_surface_format - refuses when the surface offers neither the format nor its partner") {
        // Only a same-class partner may stand in: an sRGB request never gets a UNORM format.
        const std::array<texture_format, 2> unormOnly = {texture_format::RGBA8_UNORM, texture_format::BGRA8_UNORM};
        const core::result<vulkan_backend::surface_format_choice> refused =
          vulkan_backend::choose_surface_format(texture_format::RGBA8_SRGB, unormOnly, format_substitution::ALLOWED);
        CONJURE_CHECK_ERROR(refused, rhi_error::SWAPCHAIN_CREATION_FAILED);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("neither RGBA8_SRGB nor BGRA8_SRGB") != std::string::npos);
        // A surface that offers no engine format at all.
        CONJURE_CHECK_ERROR(
          vulkan_backend::choose_surface_format(
            texture_format::BGRA8_UNORM,
            std::span<const texture_format>(),
            format_substitution::ALLOWED
          ),
          rhi_error::SWAPCHAIN_CREATION_FAILED
        );
    }

    TEST_CASE("choose_surface_format - a resize keeps the format as created or fails") {
        // The renderer builds its pipelines once for the format as created, so a resize never substitutes: a surface
        // that no longer offers the created format (one recreated on another output) fails instead of changing it.
        const std::array<texture_format, 2> both = {texture_format::BGRA8_UNORM, texture_format::RGBA8_UNORM};
        const core::result<vulkan_backend::surface_format_choice> kept =
          vulkan_backend::choose_surface_format(texture_format::BGRA8_UNORM, both, format_substitution::FORBIDDEN);
        CONJURE_REQUIRE_OK(kept);
        CHECK(kept.value().format == texture_format::BGRA8_UNORM);
        CHECK_FALSE(kept.value().substituted);
        // The same offer would substitute at the first creation, but not on a resize.
        const std::array<texture_format, 1> rgbaOnly = {texture_format::RGBA8_UNORM};
        const core::result<vulkan_backend::surface_format_choice> substituted =
          vulkan_backend::choose_surface_format(texture_format::BGRA8_UNORM, rgbaOnly, format_substitution::ALLOWED);
        CONJURE_REQUIRE_OK(substituted);
        CHECK(substituted.value().substituted);
        const core::result<vulkan_backend::surface_format_choice> refused =
          vulkan_backend::choose_surface_format(texture_format::BGRA8_UNORM, rgbaOnly, format_substitution::FORBIDDEN);
        CONJURE_CHECK_ERROR(refused, rhi_error::SWAPCHAIN_CREATION_FAILED);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("no longer offers BGRA8_UNORM") != std::string::npos);
        // RGBA16_FLOAT stays an invalid description on a resize too.
        const std::array<texture_format, 1> floatOffered = {texture_format::RGBA16_FLOAT};
        CONJURE_CHECK_ERROR(
          vulkan_backend::choose_surface_format(
            texture_format::RGBA16_FLOAT,
            floatOffered,
            format_substitution::FORBIDDEN
          ),
          rhi_error::INVALID_DESC
        );
    }

    TEST_CASE("choose_surface_format - refuses RGBA16_FLOAT as a format the Vulkan backend cannot present") {
        // Management decision D4: a float swapchain needs the extended sRGB linear colour space, which the backend
        // does not enable, so the request is an invalid description even where the surface lists the format.
        const std::array<texture_format, 1> offered = {texture_format::RGBA16_FLOAT};
        const core::result<vulkan_backend::surface_format_choice> refused =
          vulkan_backend::choose_surface_format(texture_format::RGBA16_FLOAT, offered, format_substitution::ALLOWED);
        CONJURE_CHECK_ERROR(refused, rhi_error::INVALID_DESC);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("RGBA16_FLOAT") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F291 a lost Vulkan surface is classified apart from an out-of-date one") {
        using vulkan_backend::classify_surface_result;
        using vulkan_backend::surface_result;
        namespace codes = vulkan_backend::vk_result_code;
        // VK_ERROR_SURFACE_LOST_KHR used to be answered like VK_ERROR_OUT_OF_DATE_KHR, so resize() retried on the
        // lost surface forever. This case checks only that the result now has its own class. The surface recreation
        // that class sets off (vulkan_swapchain::resize) needs a window and a lost surface, which no test can make
        // yet, so it is unverified at runtime.
        CHECK(classify_surface_result(codes::SURFACE_LOST) == surface_result::SURFACE_LOST);
        CHECK(classify_surface_result(codes::OUT_OF_DATE) == surface_result::OUT_OF_DATE);
        CHECK(classify_surface_result(codes::SUCCESS) == surface_result::DONE);
        CHECK(classify_surface_result(codes::SUBOPTIMAL) == surface_result::DONE);
        CHECK(classify_surface_result(codes::DEVICE_LOST) == surface_result::DEVICE_LOST);
        CHECK(classify_surface_result(codes::INITIALISATION_FAILED) == surface_result::DEVICE_LOST);
        // Anything else is a failed frame: VK_ERROR_OUT_OF_HOST_MEMORY (-1), VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST
        // (-1000255000), VK_TIMEOUT (2), VK_NOT_READY (1).
        for (const i32 other : {-1, -1000255000, 2, 1}) {
            CAPTURE(other);
            CHECK(classify_surface_result(other) == surface_result::FAILED);
        }
        // The codes are the specification's (swapchain_vulkan.cpp checks them against vulkan_core.h where the backend
        // is compiled): distinct, and the two errors negative.
        CHECK(codes::SURFACE_LOST != codes::OUT_OF_DATE);
        CHECK(codes::SURFACE_LOST < 0);
        CHECK(codes::OUT_OF_DATE < 0);
    }

    TEST_CASE("swapchain - the description reports the created configuration") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        swapchain_desc desc = small_swapchain_desc(320, 200);
        desc.vsync = true;
        desc.bufferCount = 2;
        const core::result<std::unique_ptr<swapchain>> chain = swapchain::create(*created, headless_window(), desc);
        CONJURE_REQUIRE_OK(chain);
        CHECK(chain.value()->desc().width == 320);
        CHECK(chain.value()->desc().height == 200);
        CHECK(chain.value()->desc().bufferCount == 2);
        CHECK(chain.value()->desc().vsync);
        CHECK(&chain.value()->owner() == created.get());
        const std::string_view expectedLine =
          "created null swapchain 320x200 (2 buffers, RGBA8_SRGB, vsync on, window NONE)";
        CHECK(logs.contains(core::log_level::INFO, expectedLine));
    }

    TEST_CASE("swapchain - a present that observes device loss is logged, propagated and marks the device lost") {
        log_capture logs = {};
        logs.allow_errors();
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        CHECK(target.current_index() == 1);

        created->inject_null_fault(null_fault::PRESENT);
        CONJURE_CHECK_OK(target.acquire());
        const core::result<void> presented = target.present();

        CONJURE_CHECK_ERROR(presented, rhi_error::DEVICE_LOST);
        CHECK(created->is_lost());
        CHECK(logs.contains(core::log_level::ERR, "present failed"));
        CHECK(logs.contains(core::log_level::ERR, "injected null_fault"));
        // The failed present did not advance the image, and every later call sees the lost device.
        CHECK(target.current_index() == 1);
        CONJURE_CHECK_ERROR(target.acquire(), rhi_error::DEVICE_LOST);
        CONJURE_CHECK_ERROR(target.present(), rhi_error::DEVICE_LOST);
        CHECK(created->null_stats().value().presents == 2);
    }

    TEST_CASE("swapchain - an injected ACQUIRE_OUT_OF_DATE refuses one acquire and leaves the device healthy") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        REQUIRE(target.current_index() == 1);

        created->inject_null_fault(null_fault::ACQUIRE_OUT_OF_DATE);
        const core::result<u32> refused = target.acquire();

        CONJURE_CHECK_ERROR(refused, rhi_error::OUT_OF_DATE);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("injected null_fault") != std::string::npos);
        CHECK_FALSE(created->is_lost());
        CHECK(target.current_index() == 1);
        // The fault fired once: the next acquire answers the same index and the chain cycles on.
        const core::result<u32> acquired = target.acquire();
        CONJURE_REQUIRE_OK(acquired);
        CHECK(acquired.value() == 1);
        CONJURE_CHECK_OK(target.present());
        CHECK(target.current_index() == 2);
        CHECK(created->null_stats().value().acquires == 3);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("swapchain - an injected PRESENT_FAILED refuses one present and leaves the device healthy") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        CONJURE_CHECK_OK(target.acquire());

        created->inject_null_fault(null_fault::PRESENT_FAILED);
        const core::result<void> refused = target.present();

        CONJURE_CHECK_ERROR(refused, rhi_error::PRESENT_FAILED);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("injected null_fault") != std::string::npos);
        CHECK_FALSE(created->is_lost());
        // The image was not presented, so the index stays; the swapchain logs only device loss.
        CHECK(target.current_index() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        CHECK(target.current_index() == 1);
        CHECK(created->null_stats().value().presents == 2);
    }

    TEST_CASE("swapchain - an injected PRESENT_OUT_OF_DATE refuses one present as OUT_OF_DATE") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc()
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        CONJURE_CHECK_OK(target.acquire());

        created->inject_null_fault(null_fault::PRESENT_OUT_OF_DATE);
        CONJURE_CHECK_ERROR(target.present(), rhi_error::OUT_OF_DATE);

        CHECK_FALSE(created->is_lost());
        CHECK(target.current_index() == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        CHECK(target.current_index() == 1);
    }

    TEST_CASE("swapchain - [gpu] a headless D3D12 swapchain clears and presents every back buffer") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        const std::unique_ptr<device> created = make_software_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc(256, 128)
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        CHECK(target.buffer_count() == 3);

        nvrhi::IDevice *native = created->native_device();
        nvrhi::CommandListHandle commandList = native->createCommandList();
        REQUIRE(commandList != nullptr);

        for (u32 frame = 0; frame < 6; ++frame) {
            CAPTURE(frame);
            const core::result<u32> acquired = target.acquire();
            CONJURE_REQUIRE_OK(acquired);
            CHECK(acquired.value() < target.buffer_count());
            nvrhi::ITexture *backBuffer = target.back_buffer(acquired.value());
            REQUIRE(backBuffer != nullptr);
            CHECK(backBuffer->getDesc().width == 256);
            CHECK(backBuffer->getDesc().height == 128);

            commandList->open();
            commandList->clearTextureFloat(backBuffer, nvrhi::AllSubresources, nvrhi::Color(0.1f, 0.2f, 0.3f, 1.0f));
            commandList->close();
            native->executeCommandList(commandList);

            CONJURE_CHECK_OK(target.present());
            created->run_garbage_collection();
            CHECK_FALSE(created->is_lost());
        }
        created->wait_idle();
        CHECK(logs.contains(core::log_level::INFO, "created d3d12 swapchain 256x128"));
    }

    TEST_CASE("swapchain - [gpu] a D3D12 swapchain resizes and keeps presenting") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        const std::unique_ptr<device> created = make_software_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc(128, 128)
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();

        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        CONJURE_REQUIRE_OK(target.resize(64, 48));
        CHECK(target.desc().width == 64);
        CHECK(target.desc().height == 48);
        for (u32 index = 0; index < target.buffer_count(); ++index) {
            CAPTURE(index);
            REQUIRE(target.back_buffer(index) != nullptr);
            CHECK(target.back_buffer(index)->getDesc().width == 64);
            CHECK(target.back_buffer(index)->getDesc().height == 48);
        }
        CONJURE_CHECK_ERROR(target.resize(0, 48), rhi_error::INVALID_DESC);
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        created->wait_idle();
        CHECK_FALSE(created->is_lost());
    }

    TEST_CASE("regression - code sweep F288 [gpu] after a failed D3D12 resize acquire and present report OUT_OF_DATE") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        // When the executable runs as one process, an earlier case has switched the D3D12 debug layer on for
        // good, and the layer reports the refusal provoked below as an ERROR of its own.
        logs.allow_errors();
        const std::unique_ptr<device> created = make_software_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc(128, 128)
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());

        // 32768 is twice the D3D12 texture limit, so ResizeBuffers refuses it; the REQUIRE stops the case
        // loudly should WARP ever accept the size.
        const core::result<void> refused = target.resize(32768, 32768);
        CONJURE_CHECK_ERROR(refused, rhi_error::SWAPCHAIN_CREATION_FAILED);
        REQUIRE_FALSE(refused.has_value());
        CHECK(target.buffer_count() == 0);
        CHECK(target.back_buffer(0) == nullptr);
        CONJURE_CHECK_ERROR(target.acquire(), rhi_error::OUT_OF_DATE);
        CONJURE_CHECK_ERROR(target.present(), rhi_error::OUT_OF_DATE);
        CHECK_FALSE(created->is_lost());

        // The next successful resize makes the chain usable again.
        CONJURE_REQUIRE_OK(target.resize(64, 48));
        CHECK(target.buffer_count() == 3);
        REQUIRE(target.back_buffer(2) != nullptr);
        CHECK(target.back_buffer(2)->getDesc().width == 64);
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());
        created->wait_idle();
        CHECK_FALSE(created->is_lost());
    }

    TEST_CASE(
      "regression - code sweep F011 [gpu] a D3D12 swapchain under the debug layer presents, resizes and dies cleanly"
    ) {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        // No allow_errors(): the debug layer's messages are routed to the log, so an error it raises (and the
        // 0x87D break it follows OBJECT_DELETED_WHILE_STILL_IN_USE with) fails the case.
        log_capture logs = {};
        std::unique_ptr<device> created = make_software_device(true);
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc(256, 128)
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();
        nvrhi::IDevice *native = created->native_device();
        nvrhi::CommandListHandle commandList = native->createCommandList();
        REQUIRE(commandList != nullptr);
        const nvrhi::Color clearColour(0.3f, 0.2f, 0.1f, 1.0f);
        const auto presentFrames = [&](u32 frameCount) {
            for (u32 frame = 0; frame < frameCount; ++frame) {
                CAPTURE(frame);
                const core::result<u32> acquired = target.acquire();
                CONJURE_REQUIRE_OK(acquired);
                nvrhi::ITexture *backBuffer = target.back_buffer(acquired.value());
                REQUIRE(backBuffer != nullptr);
                commandList->open();
                commandList->clearTextureFloat(backBuffer, nvrhi::AllSubresources, clearColour);
                commandList->close();
                native->executeCommandList(commandList);
                CONJURE_CHECK_OK(target.present());
            }
        };

        presentFrames(6);
        // Straight after a present, with no wait_idle from the caller: the resize waits for the present itself.
        CONJURE_REQUIRE_OK(target.resize(64, 48));
        CHECK(target.back_buffer(0)->getDesc().width == 64);
        presentFrames(2);
        // The swapchain dies with its last present still queued, as it does when an application quits.
        commandList = nullptr;
        chain.value().reset();
        CHECK_FALSE(created->is_lost());
        created.reset();
        // Warnings are not counted: a machine without the optional "Graphics Tools" feature warns that the
        // layer is unavailable and runs the same sequence without it.
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep F011 [gpu] a device after a debug-layer device reports the inherited layer") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        {
            const std::unique_ptr<device> first = make_software_device(true);
            CHECK(logs.contains(core::log_level::INFO, "debug layer on)"));
        }
        // The layer is an optional Windows feature ("Graphics Tools"); where it is missing nothing is inherited.
        const bool layerInstalled = !logs.contains(core::log_level::WARN, "debug layer requested but unavailable");
        const std::unique_ptr<device> second = make_software_device(false);
        const std::string_view inherited = "debug layer on (enabled by an earlier device of this process)";
        CHECK(logs.contains(core::log_level::INFO, inherited) == layerInstalled);
        CHECK(logs.contains(core::log_level::INFO, "debug layer off)") == !layerInstalled);
    }

    TEST_CASE("regression - code sweep F044 a null swapchain refuses to resize while a back buffer is referenced") {
        log_capture logs = {};
        const std::unique_ptr<device> created = make_null_device();
        core::result<std::unique_ptr<swapchain>> chain = swapchain::create(
          *created,
          headless_window(),
          small_swapchain_desc(64, 32)
        );
        CONJURE_REQUIRE_OK(chain);
        swapchain &target = *chain.value();

        // What a renderer's framebuffer cache does: a framebuffer keeps its attachments alive.
        nvrhi::FramebufferDesc framebufferDesc = {};
        framebufferDesc.addColorAttachment(target.back_buffer(1));
        nvrhi::FramebufferHandle framebuffer = created->native_device()->createFramebuffer(framebufferDesc);
        REQUIRE(framebuffer != nullptr);

        const core::result<void> refused = target.resize(128, 64);
        CONJURE_CHECK_ERROR(refused, rhi_error::SWAPCHAIN_CREATION_FAILED);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("back buffer 1 is still referenced 1 time(s)") != std::string::npos);
        // Refused before anything changed: the chain is the one it was.
        CHECK(target.desc().width == 64);
        CHECK(target.buffer_count() == 3);
        CHECK(created->null_stats().value().resizes == 0);
        CONJURE_CHECK_OK(target.acquire());
        CONJURE_CHECK_OK(target.present());

        framebuffer = nullptr;
        CONJURE_REQUIRE_OK(target.resize(128, 64));
        CHECK(target.desc().width == 128);
        CHECK(target.back_buffer(1)->getDesc().height == 64);
        CHECK(created->null_stats().value().resizes == 1);
    }

    TEST_CASE("swapchain - [gpu] D3D12 rejects window handles it cannot present to") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        const std::unique_ptr<device> created = make_software_device();
        native_window nullHandle = {};
        nullHandle.kind = native_window_kind::WINDOWS;
        CONJURE_CHECK_ERROR(swapchain::create(*created, nullHandle, small_swapchain_desc()), rhi_error::INVALID_DESC);
        native_window wayland = {};
        wayland.kind = native_window_kind::WAYLAND;
        wayland.window = created.get();
        CONJURE_CHECK_ERROR(swapchain::create(*created, wayland, small_swapchain_desc()), rhi_error::INVALID_DESC);
    }

#if CONJURE_RHI_VULKAN
    // Registered only where the Vulkan backend is compiled; it skips (an allowed [gpu] skip on Linux) where the
    // loader finds no CPU Vulkan driver.
    TEST_CASE("regression - [gpu] a Vulkan software device records barriers and a render pass") {
        // NVRHI records with the Vulkan 1.3 commands vkCmdPipelineBarrier2 and vkCmdBeginRendering /
        // vkCmdEndRendering. A device created for Vulkan 1.2 left those dispatcher slots null on a conforming driver
        // (lavapipe), so the first barrier called through a null pointer.
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER);
        log_capture logs = {};
        const std::filesystem::path shaderDirectory = std::filesystem::path(CONJURE_TEST_SHADER_DIR);
        REQUIRE_FALSE(shaderDirectory.empty());
        const std::unique_ptr<device> created = make_software_vulkan_device();
        CHECK(created->backend() == graphics_backend::VULKAN);
        CHECK(created->capabilities().softwareAdapter);
        nvrhi::IDevice &native = *created->native_device();

        core::result<std::unique_ptr<shader_library>> opened = shader_library::open(*created, shaderDirectory);
        CONJURE_REQUIRE_OK(opened);
        const std::unique_ptr<shader_library> library = std::move(opened).value();
        const core::result<shader_blob> vertexBlob = library->get({"fullscreen_triangle", "vs_main", ""});
        CONJURE_REQUIRE_OK(vertexBlob);
        const core::result<shader_blob> pixelBlob = library->get({"fullscreen_triangle", "ps_main", ""});
        CONJURE_REQUIRE_OK(pixelBlob);
        nvrhi::ShaderDesc vertexDesc = {};
        vertexDesc.shaderType = nvrhi::ShaderType::Vertex;
        vertexDesc.entryName = "vs_main";
        const nvrhi::ShaderHandle vertex = native.createShader(
          vertexDesc,
          vertexBlob.value().bytes.data(),
          vertexBlob.value().bytes.size()
        );
        REQUIRE(vertex != nullptr);
        nvrhi::ShaderDesc pixelDesc = {};
        pixelDesc.shaderType = nvrhi::ShaderType::Pixel;
        pixelDesc.entryName = "ps_main";
        const nvrhi::ShaderHandle pixel = native.createShader(
          pixelDesc,
          pixelBlob.value().bytes.data(),
          pixelBlob.value().bytes.size()
        );
        REQUIRE(pixel != nullptr);

        // A buffer that a writeBuffer moves out of its initial state: the move is a vkCmdPipelineBarrier2.
        nvrhi::BufferDesc bufferDesc = {};
        bufferDesc.byteSize = 16;
        bufferDesc.initialState = nvrhi::ResourceStates::ShaderResource;
        bufferDesc.keepInitialState = true;
        bufferDesc.debugName = "vulkan_regression_buffer";
        const nvrhi::BufferHandle buffer = native.createBuffer(bufferDesc);
        REQUIRE(buffer != nullptr);

        constexpr u32 SIZE = 4;
        nvrhi::TextureDesc targetDesc = {};
        targetDesc.width = SIZE;
        targetDesc.height = SIZE;
        targetDesc.format = nvrhi::Format::RGBA8_UNORM;
        targetDesc.isRenderTarget = true;
        targetDesc.initialState = nvrhi::ResourceStates::RenderTarget;
        targetDesc.keepInitialState = true;
        targetDesc.debugName = "vulkan_regression_target";
        const nvrhi::TextureHandle target = native.createTexture(targetDesc);
        REQUIRE(target != nullptr);
        nvrhi::FramebufferDesc framebufferDesc = {};
        framebufferDesc.addColorAttachment(target);
        const nvrhi::FramebufferHandle framebuffer = native.createFramebuffer(framebufferDesc);
        REQUIRE(framebuffer != nullptr);
        nvrhi::TextureDesc stagingDesc = targetDesc;
        stagingDesc.isRenderTarget = false;
        stagingDesc.initialState = nvrhi::ResourceStates::Unknown;
        stagingDesc.keepInitialState = false;
        stagingDesc.debugName = "vulkan_regression_read_back";
        const nvrhi::StagingTextureHandle staging = native.createStagingTexture(
          stagingDesc,
          nvrhi::CpuAccessMode::Read
        );
        REQUIRE(staging != nullptr);

        // The fullscreen triangle's pixel shader writes its push-constant colour (register b1, 16 bytes).
        constexpr u32 COLOUR_BYTES = 4 * sizeof(f32);
        nvrhi::BindingLayoutDesc layoutDesc = {};
        layoutDesc.visibility = nvrhi::ShaderType::All;
        layoutDesc.registerSpace = 0;
        layoutDesc.registerSpaceIsDescriptorSet = true;
        layoutDesc.addItem(nvrhi::BindingLayoutItem::PushConstants(1, COLOUR_BYTES));
        const nvrhi::BindingLayoutHandle layout = native.createBindingLayout(layoutDesc);
        REQUIRE(layout != nullptr);
        nvrhi::BindingSetDesc setDesc = {};
        setDesc.addItem(nvrhi::BindingSetItem::PushConstants(1, COLOUR_BYTES));
        const nvrhi::BindingSetHandle bindings = native.createBindingSet(setDesc, layout);
        REQUIRE(bindings != nullptr);
        nvrhi::GraphicsPipelineDesc pipelineDesc = {};
        pipelineDesc.VS = vertex;
        pipelineDesc.PS = pixel;
        pipelineDesc.primType = nvrhi::PrimitiveType::TriangleList;
        pipelineDesc.renderState.rasterState.setCullNone();
        pipelineDesc.renderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false);
        pipelineDesc.bindingLayouts.push_back(layout);
        const nvrhi::GraphicsPipelineHandle pipeline = native.createGraphicsPipeline(
          pipelineDesc,
          framebuffer->getFramebufferInfo()
        );
        REQUIRE(pipeline != nullptr);

        const nvrhi::CommandListHandle commands = native.createCommandList();
        REQUIRE(commands != nullptr);
        const std::array<u32, 4> words = {1u, 2u, 3u, 4u};
        const std::array<f32, 4> green = {0.0f, 1.0f, 0.0f, 1.0f};
        commands->open();
        commands->writeBuffer(buffer, words.data(), sizeof(words));
        commands->clearTextureFloat(target, nvrhi::AllSubresources, nvrhi::Color(1.0f, 0.0f, 0.0f, 1.0f));
        nvrhi::GraphicsState state = {};
        state.pipeline = pipeline;
        state.framebuffer = framebuffer;
        state.bindings.push_back(bindings);
        state.viewport.addViewportAndScissorRect(nvrhi::Viewport(static_cast<f32>(SIZE), static_cast<f32>(SIZE)));
        commands->setGraphicsState(state);   // vkCmdBeginRendering
        commands->setPushConstants(green.data(), sizeof(green));
        commands->draw(nvrhi::DrawArguments().setVertexCount(3));
        // The copy's barrier ends the render pass first: vkCmdEndRendering.
        commands->copyTexture(staging, nvrhi::TextureSlice(), target, nvrhi::TextureSlice());
        commands->close();
        native.executeCommandList(commands);
        created->wait_idle();
        CHECK_FALSE(created->is_lost());

        usize rowPitch = 0;
        const void *mapped = native.mapStagingTexture(
          staging,
          nvrhi::TextureSlice(),
          nvrhi::CpuAccessMode::Read,
          &rowPitch
        );
        REQUIRE(mapped != nullptr);
        u32 greenPixels = 0;
        for (u32 y = 0; y < SIZE; ++y) {
            for (u32 x = 0; x < SIZE; ++x) {
                std::array<u8, 4> texel = {};
                std::memcpy(
                  texel.data(),
                  static_cast<const std::byte *>(mapped) + static_cast<usize>(y) * rowPitch + x * texel.size(),
                  texel.size()
                );
                if (texel == std::array<u8, 4>{0u, 255u, 0u, 255u}) {
                    ++greenPixels;
                }
            }
        }
        native.unmapStagingTexture(staging);
        CHECK(greenPixels == SIZE * SIZE);
    }
#endif
}
