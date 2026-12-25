#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "renderer_test_support.h"

#include "renderer/framebuffer_cache.h"
#include "renderer/transient_pool.h"

#include "conjure/renderer/limits.h"

#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>

// The transient pool and the framebuffer cache (docs/design/02_renderer.md R3, 2.7, 10
// "test_transient_pool"): keyed by description without the debug name, never reused within a
// frame, evicted after the window, with the framebuffers that referenced an evicted texture dropped.
// Multisampled textures (anti-aliasing design 2.2 decision 11, 3.3) are Texture2DMS render targets with
// their own short eviction window.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {

    struct pool_fixture {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<framebuffer_cache> framebuffers = nullptr;
        std::unique_ptr<transient_pool> pool = nullptr;

        pool_fixture() {
            device = renderer_support::make_device();
            framebuffers = std::make_unique<framebuffer_cache>(*device->native_device());
            pool = std::make_unique<transient_pool>(*device->native_device(), framebuffers.get());
        }

        ~pool_fixture() {
            pool.reset();
            framebuffers.reset();
        }

        pool_fixture(const pool_fixture &) = delete;
        pool_fixture &operator=(const pool_fixture &) = delete;
    };

    [[nodiscard]] graph_texture_desc hdr_desc(const char *name = "hdr") {
        graph_texture_desc desc = {};
        desc.width = 128;
        desc.height = 64;
        desc.format = rhi::texture_format::RGBA16_FLOAT;
        desc.isRenderTarget = true;
        desc.debugName = name;
        return desc;
    }

    /// <summary>
    /// A render target of the MSAA set of one view (anti-aliasing design 2.3) at a size and sample count.
    /// </summary>
    [[nodiscard]] graph_texture_desc msaa_desc(
      rhi::texture_format format,
      u32 width,
      u32 height,
      u32 sampleCount,
      const char *name
    ) {
        graph_texture_desc desc = {};
        desc.width = width;
        desc.height = height;
        desc.sampleCount = sampleCount;
        desc.format = format;
        desc.isRenderTarget = true;
        desc.debugName = name;
        return desc;
    }

    /// <summary>
    /// The three multisampled targets one view uses under MSAA: HDR colour, depth and view normals.
    /// </summary>
    [[nodiscard]] std::array<graph_texture_desc, 3> msaa_set(u32 width, u32 height, u32 sampleCount) {
        return {{
          msaa_desc(rhi::texture_format::RGBA16_FLOAT, width, height, sampleCount, "msaa_hdr"),
          msaa_desc(rhi::texture_format::D32_FLOAT, width, height, sampleCount, "msaa_depth"),
          msaa_desc(rhi::texture_format::RG16_SNORM, width, height, sampleCount, "msaa_normals"),
        }};
    }

    /// <summary>
    /// Bytes of one MSAA set: 8 + 4 + 4 bytes per sample of each pixel.
    /// </summary>
    [[nodiscard]] u64 msaa_set_bytes(u32 width, u32 height, u32 sampleCount) {
        return u64{width} * height * sampleCount * (8 + 4 + 4);
    }

    /// <summary>
    /// Acquires one MSAA set for a frame, failing the case when the pool refuses a texture of it.
    /// </summary>
    void acquire_set(transient_pool &pool, u32 width, u32 height, u32 sampleCount, u64 frameIndex) {
        for (const graph_texture_desc &desc : msaa_set(width, height, sampleCount)) {
            CAPTURE(desc.debugName);
            REQUIRE(pool.acquire(desc, frameIndex) != nullptr);
        }
    }
}

TEST_SUITE("renderer/transient_pool") {

    TEST_CASE("graph_texture_desc - the hash and same_storage ignore the debug name and cover every other field") {
        const graph_texture_desc a = hdr_desc("a");
        const graph_texture_desc b = hdr_desc("b");
        CHECK(a.hash() == b.hash());
        CHECK(a.same_storage(b));
        graph_texture_desc c = a;
        c.width = 129;
        CHECK(c.hash() != a.hash());
        CHECK_FALSE(c.same_storage(a));
        c = a;
        c.format = rhi::texture_format::R11G11B10_FLOAT;
        CHECK(c.hash() != a.hash());
        c = a;
        c.isUnorderedAccess = true;
        CHECK(c.hash() != a.hash());
        CHECK_FALSE(c.same_storage(a));
        c = a;
        c.isCubemap = true;
        CHECK(c.hash() != a.hash());
        c = a;
        c.mipLevels = 3;
        CHECK(c.hash() != a.hash());
        c = a;
        c.arraySize = 4;
        CHECK(c.hash() != a.hash());
        for (const u32 sampleCount : {2u, 4u, 8u}) {
            CAPTURE(sampleCount);
            c = a;
            c.sampleCount = sampleCount;
            CHECK(c.hash() != a.hash());
            CHECK_FALSE(c.same_storage(a));
            CHECK_FALSE(a.same_storage(c));
        }
        graph_texture_desc fourSamples = a;
        fourSamples.sampleCount = 4;
        graph_texture_desc eightSamples = a;
        eightSamples.sampleCount = 8;
        CHECK(fourSamples.hash() != eightSamples.hash());
        CHECK_FALSE(fourSamples.same_storage(eightSamples));
        graph_buffer_desc x = {};
        x.byteSize = 1024;
        x.structStride = 16;
        x.debugName = "x";
        graph_buffer_desc y = x;
        y.debugName = "y";
        CHECK(x.hash() == y.hash());
        CHECK(x.same_storage(y));
        y.isUnorderedAccess = true;
        CHECK(x.hash() != y.hash());
        CHECK_FALSE(x.same_storage(y));
        y = x;
        y.structStride = 32;
        CHECK(x.hash() != y.hash());
    }

    TEST_CASE("regression - #319 transient targets are created and reused by optimized clear colour") {
        pool_fixture fixture = {};
        const graph_texture_desc black = hdr_desc();
        graph_texture_desc other = black;
        other.clearValue = nvrhi::Color(-0.0f);
        CHECK(black.same_storage(other));
        CHECK(black.hash() == other.hash());
        other.clearValue = nvrhi::Color(0.25f, 0.5f, 0.75f, 1.0f);
        CHECK_FALSE(black.same_storage(other));
        CHECK(black.hash() != other.hash());

        nvrhi::ITexture &first = CONJURE_REQUIRE_NOT_NULL(fixture.pool->acquire(black, 1));
        CHECK(first.getDesc().clearValue == nvrhi::Color(0.0f));
        fixture.pool->end_frame(1);
        nvrhi::ITexture &second = CONJURE_REQUIRE_NOT_NULL(fixture.pool->acquire(other, 2));
        CHECK(&first != &second);
        CHECK(second.getDesc().useClearValue);
        CHECK(second.getDesc().clearValue == other.clearValue);
        CHECK(fixture.pool->bucket_count() == 2);
        fixture.pool->end_frame(2);
        CHECK(fixture.pool->acquire(black, 3) == &first);
        CHECK(fixture.pool->acquire(other, 3) == &second);
        CHECK(fixture.pool->textures_created() == 2);
    }

    TEST_CASE("transient_pool - to_nvrhi maps the graph description onto a kept-state NVRHI texture") {
        graph_texture_desc desc = hdr_desc("mapped");
        nvrhi::TextureDesc mapped = transient_pool::to_nvrhi(desc);
        CHECK(mapped.width == 128);
        CHECK(mapped.height == 64);
        CHECK(mapped.format == nvrhi::Format::RGBA16_FLOAT);
        CHECK(mapped.isRenderTarget);
        CHECK(mapped.isShaderResource);
        CHECK_FALSE(mapped.isUAV);
        CHECK(mapped.keepInitialState);
        CHECK(mapped.initialState == nvrhi::ResourceStates::ShaderResource);
        CHECK(mapped.dimension == nvrhi::TextureDimension::Texture2D);
        CHECK(mapped.useClearValue);
        CHECK(std::string(mapped.debugName) == "mapped");
        desc.isRenderTarget = false;
        desc.isUnorderedAccess = true;
        desc.arraySize = 6;
        desc.isCubemap = true;
        desc.mipLevels = 4;
        mapped = transient_pool::to_nvrhi(desc);
        CHECK(mapped.isUAV);
        CHECK(mapped.initialState == nvrhi::ResourceStates::UnorderedAccess);
        CHECK(mapped.dimension == nvrhi::TextureDimension::TextureCube);
        CHECK(mapped.mipLevels == 4);
        desc.isCubemap = false;
        CHECK(transient_pool::to_nvrhi(desc).dimension == nvrhi::TextureDimension::Texture2DArray);
        desc.arraySize = 12;
        desc.isCubemap = true;
        CHECK(transient_pool::to_nvrhi(desc).dimension == nvrhi::TextureDimension::TextureCubeArray);
        desc.debugName = nullptr;
        CHECK(std::string(transient_pool::to_nvrhi(desc).debugName) == "transient");

        graph_buffer_desc bufferDesc = {};
        bufferDesc.byteSize = 4096;
        bufferDesc.structStride = 64;
        bufferDesc.isUnorderedAccess = true;
        bufferDesc.debugName = "lists";
        const nvrhi::BufferDesc mappedBuffer = transient_pool::to_nvrhi(bufferDesc);
        CHECK(mappedBuffer.byteSize == 4096);
        CHECK(mappedBuffer.structStride == 64);
        CHECK(mappedBuffer.canHaveUAVs);
        CHECK(mappedBuffer.keepInitialState);
        CHECK(mappedBuffer.initialState == nvrhi::ResourceStates::UnorderedAccess);
        CHECK(std::string(mappedBuffer.debugName) == "lists");
    }

    TEST_CASE("transient_pool - a texture is never handed out twice in a frame and is reused the next frame") {
        pool_fixture fixture = {};
        nvrhi::ITexture *first = fixture.pool->acquire(hdr_desc("one"), 1);
        nvrhi::ITexture *second = fixture.pool->acquire(hdr_desc("two"), 1);
        REQUIRE(first != nullptr);
        REQUIRE(second != nullptr);
        CHECK(first != second);
        CHECK(fixture.pool->textures_created() == 2);
        CHECK(fixture.pool->live_texture_count() == 2);
        // A different description is a different bucket.
        graph_texture_desc other = hdr_desc("other");
        other.format = rhi::texture_format::RGBA8_UNORM;
        nvrhi::ITexture *third = fixture.pool->acquire(other, 1);
        REQUIRE(third != nullptr);
        CHECK(third != first);
        CHECK(fixture.pool->textures_created() == 3);
        fixture.pool->end_frame(1);

        nvrhi::ITexture *again = fixture.pool->acquire(hdr_desc("one"), 2);
        CHECK((again == first || again == second));
        CHECK(fixture.pool->textures_created() == 3);
        nvrhi::ITexture *third2 = fixture.pool->acquire(hdr_desc("three"), 2);
        CHECK(third2 != again);
        CHECK((third2 == first || third2 == second));
        nvrhi::ITexture *fourth = fixture.pool->acquire(hdr_desc("four"), 2);
        CHECK(fourth != again);
        CHECK(fourth != third2);
        CHECK(fixture.pool->textures_created() == 4);
        CHECK(fixture.pool->live_texture_count() == 4);
        fixture.pool->end_frame(2);
        fixture.pool->reset_counters();
        CHECK(fixture.pool->textures_created() == 0);
        CHECK(fixture.pool->buffers_created() == 0);
    }

    TEST_CASE("transient_pool - buffers pool the same way") {
        pool_fixture fixture = {};
        graph_buffer_desc desc = {};
        desc.byteSize = 2048;
        desc.structStride = 8;
        desc.isUnorderedAccess = true;
        nvrhi::IBuffer *first = fixture.pool->acquire_buffer(desc, 1);
        nvrhi::IBuffer *second = fixture.pool->acquire_buffer(desc, 1);
        REQUIRE(first != nullptr);
        REQUIRE(second != nullptr);
        CHECK(first != second);
        CHECK(fixture.pool->buffers_created() == 2);
        fixture.pool->end_frame(1);
        nvrhi::IBuffer *again = fixture.pool->acquire_buffer(desc, 2);
        CHECK((again == first || again == second));
        CHECK(fixture.pool->buffers_created() == 2);
        fixture.pool->end_frame(2);
        fixture.pool->set_eviction_frames(1);
        fixture.pool->end_frame(10);
        nvrhi::IBuffer *fresh = fixture.pool->acquire_buffer(desc, 11);
        CHECK(fresh != nullptr);
        CHECK(fixture.pool->buffers_created() == 3);
    }

    TEST_CASE("transient_pool - unused textures are evicted after the window and their framebuffers dropped") {
        pool_fixture fixture = {};
        fixture.pool->set_eviction_frames(2);
        nvrhi::ITexture *texture = fixture.pool->acquire(hdr_desc(), 1);
        REQUIRE(texture != nullptr);
        nvrhi::FramebufferDesc framebufferDesc = {};
        framebufferDesc.addColorAttachment(texture);
        nvrhi::IFramebuffer *framebuffer = fixture.framebuffers->get(framebufferDesc);
        REQUIRE(framebuffer != nullptr);
        CHECK(fixture.framebuffers->get(framebufferDesc) == framebuffer);
        CHECK(fixture.framebuffers->size() == 1);
        CHECK(fixture.framebuffers->hits() == 1);
        CHECK(fixture.framebuffers->misses() == 1);
        fixture.pool->end_frame(1);
        CHECK(fixture.pool->live_texture_count() == 1);
        fixture.pool->end_frame(2);
        fixture.pool->end_frame(3);
        CHECK(fixture.pool->live_texture_count() == 1);   // exactly the window: still kept
        fixture.pool->end_frame(4);
        CHECK(fixture.pool->live_texture_count() == 0);
        CHECK(fixture.framebuffers->size() == 0);
        // Using it every frame keeps it alive indefinitely.
        for (u64 frame = 5; frame < 30; ++frame) {
            CHECK(fixture.pool->acquire(hdr_desc(), frame) != nullptr);
            fixture.pool->end_frame(frame);
        }
        CHECK(fixture.pool->live_texture_count() == 1);
        CHECK(fixture.pool->textures_created() == 2);
        // The default window is the documented constant.
        transient_pool defaults(*fixture.device->native_device(), nullptr);
        CHECK(defaults.acquire(hdr_desc(), 1) != nullptr);
        defaults.end_frame(1);
        defaults.end_frame(1 + TRANSIENT_EVICTION_FRAMES);
        CHECK(defaults.live_texture_count() == 1);
        defaults.end_frame(2 + TRANSIENT_EVICTION_FRAMES);
        CHECK(defaults.live_texture_count() == 0);
    }

    TEST_CASE("regression - sweep-2026-11-12 F381 F728 a bucket whose resources were all evicted is erased") {
        // end_frame used to keep every bucket ever created and walk all of them each frame.
        pool_fixture fixture = {};
        fixture.pool->set_eviction_frames(1);
        graph_buffer_desc bufferDesc = {};
        bufferDesc.byteSize = 512;
        bufferDesc.structStride = 4;
        CHECK(fixture.pool->bucket_count() == 0);
        REQUIRE(fixture.pool->acquire(hdr_desc(), 1) != nullptr);
        REQUIRE(fixture.pool->acquire_buffer(bufferDesc, 1) != nullptr);
        graph_texture_desc kept = hdr_desc("kept");
        kept.width = 32;
        REQUIRE(fixture.pool->acquire(kept, 1) != nullptr);
        CHECK(fixture.pool->bucket_count() == 3);
        fixture.pool->end_frame(1);
        CHECK(fixture.pool->bucket_count() == 3);

        // Only the 'kept' description is used again: the other two buckets empty and go.
        REQUIRE(fixture.pool->acquire(kept, 3) != nullptr);
        fixture.pool->end_frame(3);
        CHECK(fixture.pool->bucket_count() == 1);
        CHECK(fixture.pool->live_texture_count() == 1);
        fixture.pool->end_frame(5);
        CHECK(fixture.pool->bucket_count() == 0);
        CHECK(fixture.pool->live_texture_count() == 0);

        // An erased bucket is recreated on demand.
        CHECK(fixture.pool->acquire(hdr_desc(), 6) != nullptr);
        CHECK(fixture.pool->bucket_count() == 1);
        CHECK(fixture.pool->textures_created() == 3);
    }

    TEST_CASE("transient_pool - clear releases everything and the framebuffers that referenced it") {
        pool_fixture fixture = {};
        nvrhi::ITexture *a = fixture.pool->acquire(hdr_desc("a"), 1);
        nvrhi::ITexture *b = fixture.pool->acquire(hdr_desc("b"), 1);
        REQUIRE(a != nullptr);
        REQUIRE(b != nullptr);
        nvrhi::FramebufferDesc both = {};
        both.addColorAttachment(a);
        both.addColorAttachment(b);
        nvrhi::FramebufferDesc onlyA = {};
        onlyA.addColorAttachment(a);
        CHECK(fixture.framebuffers->get(both) != nullptr);
        CHECK(fixture.framebuffers->get(onlyA) != nullptr);
        CHECK(fixture.framebuffers->size() == 2);
        CHECK(framebuffer_cache::hash(both) != framebuffer_cache::hash(onlyA));
        fixture.framebuffers->remove_texture(b);
        CHECK(fixture.framebuffers->size() == 1);
        fixture.pool->clear();
        CHECK(fixture.pool->live_texture_count() == 0);
        CHECK(fixture.framebuffers->size() == 0);
        CHECK(fixture.pool->acquire(hdr_desc("c"), 2) != nullptr);
        CHECK(fixture.pool->textures_created() == 3);
        fixture.framebuffers->clear();
        CHECK(fixture.framebuffers->size() == 0);
    }

    TEST_CASE("framebuffer_cache - the key covers the attachment textures, subresources and the depth attachment") {
        pool_fixture fixture = {};
        graph_texture_desc arrayDesc = hdr_desc("array");
        arrayDesc.arraySize = 2;
        arrayDesc.mipLevels = 2;
        nvrhi::ITexture *colour = fixture.pool->acquire(arrayDesc, 1);
        graph_texture_desc depthDesc = hdr_desc("depth");
        depthDesc.format = rhi::texture_format::D32_FLOAT;
        nvrhi::ITexture *depth = fixture.pool->acquire(depthDesc, 1);
        REQUIRE(colour != nullptr);
        REQUIRE(depth != nullptr);
        nvrhi::FramebufferDesc slice0 = {};
        slice0.addColorAttachment(colour, nvrhi::TextureSubresourceSet(0, 1, 0, 1));
        nvrhi::FramebufferDesc slice1 = {};
        slice1.addColorAttachment(colour, nvrhi::TextureSubresourceSet(0, 1, 1, 1));
        nvrhi::FramebufferDesc mip1 = {};
        mip1.addColorAttachment(colour, nvrhi::TextureSubresourceSet(1, 1, 0, 1));
        nvrhi::FramebufferDesc withDepth = slice0;
        withDepth.setDepthAttachment(depth);
        CHECK(framebuffer_cache::hash(slice0) != framebuffer_cache::hash(slice1));
        CHECK(framebuffer_cache::hash(slice0) != framebuffer_cache::hash(mip1));
        CHECK(framebuffer_cache::hash(slice0) != framebuffer_cache::hash(withDepth));
        CHECK(framebuffer_cache::hash(slice0) == framebuffer_cache::hash(slice0));
        nvrhi::IFramebuffer *first = fixture.framebuffers->get(slice0);
        nvrhi::IFramebuffer *second = fixture.framebuffers->get(slice1);
        nvrhi::IFramebuffer *third = fixture.framebuffers->get(withDepth);
        REQUIRE(first != nullptr);
        CHECK(first != second);
        CHECK(first != third);
        CHECK(fixture.framebuffers->size() == 3);
        CHECK(fixture.framebuffers->get(slice0) == first);
        CHECK(fixture.framebuffers->misses() == 3);
        CHECK(fixture.framebuffers->hits() == 1);
        // Removing the depth texture drops only the framebuffer that used it.
        fixture.framebuffers->remove_texture(depth);
        CHECK(fixture.framebuffers->size() == 2);
        CHECK(fixture.framebuffers->get(slice0) == first);
        // An empty description is refused without being cached.
        CHECK(fixture.framebuffers->get(nvrhi::FramebufferDesc()) == nullptr);
        CHECK(fixture.framebuffers->size() == 2);
    }

    TEST_CASE("transient_pool - a refused texture logs an ERROR and returns null without poisoning the bucket") {
        pool_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        graph_texture_desc huge = hdr_desc("huge");
        huge.width = 0;   // the null device refuses a zero-sized texture
        huge.height = 0;
        nvrhi::ITexture *refused = fixture.pool->acquire(huge, 1);
        if (refused == nullptr) {
            CHECK(logs.contains(core::log_level::ERR, "refused texture"));
            CHECK(fixture.pool->textures_created() == 0);
        }
        CHECK(fixture.pool->acquire(hdr_desc(), 1) != nullptr);
    }

    TEST_CASE("transient_pool - a refused transient without a debug name logs it as 'transient'") {
        // The device-refusal ERRORs formatted a null debugName: std::format of a null C string is undefined.
        pool_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        SUBCASE("a single-sample texture") {
            graph_texture_desc desc = hdr_desc(nullptr);
            desc.width = 0;   // the null device always refuses a zero-sized texture
            desc.height = 0;
            CHECK(fixture.pool->acquire(desc, 1) == nullptr);
            CHECK(logs.contains(core::log_level::ERR, "refused texture 'transient' (0x0, 1 samples)"));
        }
        SUBCASE("a multisampled texture") {
            const graph_texture_desc desc = msaa_desc(rhi::texture_format::RGBA16_FLOAT, 0, 0, 4, nullptr);
            REQUIRE(desc.multisample_problem() == nullptr);
            CHECK(fixture.pool->acquire(desc, 1) == nullptr);
            CHECK(logs.contains(core::log_level::ERR, "refused texture 'transient' (0x0, 4 samples)"));
        }
        SUBCASE("a buffer") {
            graph_buffer_desc desc = {};
            desc.byteSize = 0;   // the null device always refuses an empty buffer
            desc.debugName = nullptr;
            CHECK(fixture.pool->acquire_buffer(desc, 1) == nullptr);
            CHECK(logs.contains(core::log_level::ERR, "refused buffer 'transient' (0 bytes)"));
        }
        CHECK(fixture.pool->textures_created() == 0);
        CHECK(fixture.pool->buffers_created() == 0);
    }

    TEST_CASE("transient_pool - to_nvrhi maps a multisampled description onto a Texture2DMS with its count") {
        for (const u32 sampleCount : {2u, 4u, 8u}) {
            CAPTURE(sampleCount);
            const graph_texture_desc colour = msaa_desc(rhi::texture_format::RGBA16_FLOAT, 96, 48, sampleCount, "c");
            CHECK(colour.is_multisampled());
            CHECK(colour.multisample_problem() == nullptr);
            const nvrhi::TextureDesc mapped = transient_pool::to_nvrhi(colour);
            CHECK(mapped.dimension == nvrhi::TextureDimension::Texture2DMS);
            CHECK(mapped.sampleCount == sampleCount);
            CHECK(mapped.width == 96);
            CHECK(mapped.height == 48);
            CHECK(mapped.arraySize == 1);
            CHECK(mapped.mipLevels == 1);
            CHECK(mapped.format == nvrhi::Format::RGBA16_FLOAT);
            CHECK(mapped.isRenderTarget);
            CHECK(mapped.isShaderResource);
            CHECK_FALSE(mapped.isUAV);
            CHECK(mapped.keepInitialState);
            CHECK(mapped.initialState == nvrhi::ResourceStates::ShaderResource);
            const graph_texture_desc depth = msaa_desc(rhi::texture_format::D32_FLOAT, 96, 48, sampleCount, "d");
            const nvrhi::TextureDesc mappedDepth = transient_pool::to_nvrhi(depth);
            CHECK(mappedDepth.dimension == nvrhi::TextureDimension::Texture2DMS);
            CHECK(mappedDepth.sampleCount == sampleCount);
            CHECK(mappedDepth.format == nvrhi::Format::D32);
        }
        // One sample stays the plain 2D texture it always was.
        const graph_texture_desc single = hdr_desc("single");
        CHECK_FALSE(single.is_multisampled());
        CHECK(single.multisample_problem() == nullptr);
        const nvrhi::TextureDesc mappedSingle = transient_pool::to_nvrhi(single);
        CHECK(mappedSingle.dimension == nvrhi::TextureDimension::Texture2D);
        CHECK(mappedSingle.sampleCount == 1);
    }

    TEST_CASE("transient_pool - an impossible multisampled description asserts and is refused without the device") {
        graph_texture_desc desc = msaa_desc(rhi::texture_format::RGBA16_FLOAT, 64, 64, 4, "impossible");
        std::string reason = {};
        SUBCASE("unordered access") {
            desc.isUnorderedAccess = true;
            reason = "unordered access";
        }
        SUBCASE("mips") {
            desc.mipLevels = 2;
            reason = "one mip level";
        }
        SUBCASE("a cubemap") {
            desc.isCubemap = true;
            desc.arraySize = 6;
            reason = "cubemap";
        }
        SUBCASE("an array") {
            desc.arraySize = 2;
            reason = "not an array";
        }
        SUBCASE("not a render target") {
            // D3D12 creates a multisampled resource only with ALLOW_RENDER_TARGET or ALLOW_DEPTH_STENCIL.
            desc.isRenderTarget = false;
            reason = "render or depth target";
        }
        SUBCASE("a sample count that is not 2, 4 or 8") {
            for (const u32 sampleCount : {0u, 3u, 16u}) {
                CAPTURE(sampleCount);
                graph_texture_desc counted = desc;
                counted.sampleCount = sampleCount;
                REQUIRE(counted.multisample_problem() != nullptr);
                CHECK(std::string(counted.multisample_problem()) == "the sample count is not 1, 2, 4 or 8");
            }
            desc.sampleCount = 3;
            reason = "not 1, 2, 4 or 8";
        }
        CAPTURE(reason);
        REQUIRE(desc.multisample_problem() != nullptr);
        CHECK(std::string(desc.multisample_problem()).find(reason) != std::string::npos);
        CONJURE_CHECK_ASSERTS(static_cast<void>(transient_pool::to_nvrhi(desc)));

        pool_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        nvrhi::ITexture *refused = nullptr;
        {
            // The refusal and its ERROR do not depend on asserts, which Distribution compiles out.
            expect_assert guard = {};
            refused = fixture.pool->acquire(desc, 1);
            CHECK(guard.count() == (CONJURE_ASSERTS_ENABLED ? 1u : 0u));
        }
        CHECK(refused == nullptr);
        CHECK(logs.contains(core::log_level::ERR, "refused texture 'impossible' with"));
        CHECK(fixture.pool->textures_created() == 0);
        CHECK(fixture.pool->bucket_count() == 0);
        CHECK(fixture.device->null_stats()->texturesCreated == 0);

        // The same flags on one sample are an ordinary texture.
        graph_texture_desc single = desc;
        single.sampleCount = 1;
        CHECK(single.multisample_problem() == nullptr);
    }

    TEST_CASE("transient_pool - a multisampled texture is pooled apart from its single-sample twin and reused") {
        pool_fixture fixture = {};
        const graph_texture_desc multisampled = msaa_desc(rhi::texture_format::RGBA16_FLOAT, 128, 64, 4, "msaa");
        nvrhi::ITexture *single = fixture.pool->acquire(hdr_desc("single"), 1);
        nvrhi::ITexture *first = fixture.pool->acquire(multisampled, 1);
        REQUIRE(single != nullptr);
        REQUIRE(first != nullptr);
        CHECK(first != single);
        CHECK(first->getDesc().sampleCount == 4);
        CHECK(first->getDesc().dimension == nvrhi::TextureDimension::Texture2DMS);
        CHECK(single->getDesc().sampleCount == 1);
        CHECK(fixture.pool->bucket_count() == 2);
        CHECK(fixture.pool->live_multisampled_bytes() == u64{128} * 64 * 8 * 4);
        fixture.pool->end_frame(1);

        CHECK(fixture.pool->acquire(multisampled, 2) == first);
        CHECK(fixture.pool->acquire(hdr_desc("single"), 2) == single);
        CHECK(fixture.pool->textures_created() == 2);
        fixture.pool->end_frame(2);
    }

    TEST_CASE("transient_pool - a reused single-sample texture follows its most recent eviction policy") {
        pool_fixture fixture = {};
        const graph_texture_desc ordinary = hdr_desc();
        graph_texture_desc brief = ordinary;
        brief.shortLived = true;
        CHECK(ordinary.hash() == brief.hash());
        CHECK(ordinary.same_storage(brief));
        CHECK(brief.same_storage(ordinary));

        nvrhi::ITexture *texture = fixture.pool->acquire(brief, 1);
        REQUIRE(texture != nullptr);
        fixture.pool->end_frame(1);
        CHECK(fixture.pool->acquire(ordinary, 2) == texture);
        fixture.pool->end_frame(2);
        const u64 later = 3 + TRANSIENT_MSAA_EVICTION_FRAMES;
        fixture.pool->end_frame(later);
        CHECK(fixture.pool->live_texture_count() == 1);

        const u64 reused = later + 1;
        CHECK(fixture.pool->acquire(brief, reused) == texture);
        CHECK(fixture.pool->textures_created() == 1);
        CHECK(fixture.pool->live_multisampled_bytes() == 0);
        fixture.pool->end_frame(reused);
        fixture.pool->end_frame(reused + TRANSIENT_MSAA_EVICTION_FRAMES);
        CHECK(fixture.pool->live_texture_count() == 1);
        fixture.pool->end_frame(reused + TRANSIENT_MSAA_EVICTION_FRAMES + 1);
        CHECK(fixture.pool->live_texture_count() == 0);
    }

    TEST_CASE("transient_pool - resized Scene masks release both textures and their framebuffer on the short window") {
        pool_fixture fixture = {};
        constexpr u32 SIZES = 30;
        for (u32 frame = 1; frame <= SIZES; ++frame) {
            CAPTURE(frame);
            graph_texture_desc mask = hdr_desc("selection_mask");
            mask.format = rhi::texture_format::R32_FLOAT;
            mask.width += frame;
            mask.shortLived = true;
            graph_texture_desc depth = mask;
            depth.format = rhi::texture_format::D32_FLOAT;
            depth.debugName = "selection_depth";
            nvrhi::ITexture &colourTarget = CONJURE_REQUIRE_NOT_NULL(fixture.pool->acquire(mask, frame));
            nvrhi::ITexture &depthTarget = CONJURE_REQUIRE_NOT_NULL(fixture.pool->acquire(depth, frame));
            nvrhi::FramebufferDesc framebuffer = {};
            framebuffer.addColorAttachment(&colourTarget);
            framebuffer.setDepthAttachment(&depthTarget);
            REQUIRE(fixture.framebuffers->get(framebuffer) != nullptr);
            fixture.pool->end_frame(frame);
            const u32 kept = std::min(frame, TRANSIENT_MSAA_EVICTION_FRAMES + 1);
            CHECK(fixture.pool->live_texture_count() == 2 * kept);
            CHECK(fixture.framebuffers->size() == kept);
        }
        fixture.pool->end_frame(SIZES + TRANSIENT_MSAA_EVICTION_FRAMES + 1);
        CHECK(fixture.pool->live_texture_count() == 0);
        CHECK(fixture.framebuffers->size() == 0);
    }

    TEST_CASE("transient_pool - multisampled textures leave after the MSAA window, single-sample ones keep theirs") {
        pool_fixture fixture = {};
        nvrhi::ITexture *multisampled = fixture.pool->acquire(
          msaa_desc(rhi::texture_format::RGBA16_FLOAT, 64, 64, 4, "msaa"),
          1
        );
        REQUIRE(multisampled != nullptr);
        REQUIRE(fixture.pool->acquire(hdr_desc(), 1) != nullptr);
        nvrhi::FramebufferDesc framebufferDesc = {};
        framebufferDesc.addColorAttachment(multisampled);
        REQUIRE(fixture.framebuffers->get(framebufferDesc) != nullptr);
        CHECK(fixture.framebuffers->size() == 1);

        // The default MSAA window: kept while unused for exactly TRANSIENT_MSAA_EVICTION_FRAMES frames.
        fixture.pool->end_frame(1);
        fixture.pool->end_frame(1 + TRANSIENT_MSAA_EVICTION_FRAMES);
        CHECK(fixture.pool->live_texture_count() == 2);
        CHECK(fixture.pool->live_multisampled_bytes() > 0);
        fixture.pool->end_frame(2 + TRANSIENT_MSAA_EVICTION_FRAMES);
        CHECK(fixture.pool->live_texture_count() == 1);
        CHECK(fixture.pool->live_multisampled_bytes() == 0);
        CHECK(fixture.framebuffers->size() == 0);

        // The single-sample texture keeps the long window.
        fixture.pool->end_frame(1 + TRANSIENT_EVICTION_FRAMES);
        CHECK(fixture.pool->live_texture_count() == 1);
        fixture.pool->end_frame(2 + TRANSIENT_EVICTION_FRAMES);
        CHECK(fixture.pool->live_texture_count() == 0);

        SUBCASE("the MSAA window can be set apart from the other one") {
            fixture.pool->set_msaa_eviction_frames(10);
            fixture.pool->set_eviction_frames(1);
            const u64 start = 200;
            const graph_texture_desc depth = msaa_desc(rhi::texture_format::D32_FLOAT, 32, 32, 2, "depth");
            REQUIRE(fixture.pool->acquire(depth, start) != nullptr);
            REQUIRE(fixture.pool->acquire(hdr_desc(), start) != nullptr);
            fixture.pool->end_frame(start + 2);
            CHECK(fixture.pool->live_texture_count() == 1);
            CHECK(fixture.pool->live_multisampled_bytes() == u64{32} * 32 * 4 * 2);
            fixture.pool->end_frame(start + 10);
            CHECK(fixture.pool->live_texture_count() == 1);
            fixture.pool->end_frame(start + 11);
            CHECK(fixture.pool->live_texture_count() == 0);
        }
    }

    TEST_CASE(
      "regression - code sweep W3-AA-L3 thirty successive sizes at 4 samples keep at most two multisampled sets alive"
    ) {
        // A view whose size changes (an editor panel resized step by step) makes every size a new pool key.
        // With the single-sample window every old MSAA set stayed for TRANSIENT_EVICTION_FRAMES frames: thirty
        // sizes kept thirty sets (about 4 GB at 1080p and 4x). Each size here is held for one frame more than
        // the MSAA window, so its set is evicted while the next one is in use: never more than two sets.
        pool_fixture fixture = {};
        constexpr u32 SIZE_COUNT = 30;
        constexpr u32 FRAMES_PER_SIZE = TRANSIENT_MSAA_EVICTION_FRAMES + 1;
        constexpr u32 SAMPLES = 4;
        u64 frame = 1;
        for (u32 sizeIndex = 0; sizeIndex < SIZE_COUNT; ++sizeIndex) {
            // Growing sizes: the current set is the largest alive, so two sets are at most twice its bytes.
            const u32 width = 64 + 8 * sizeIndex;
            const u32 height = 32 + 4 * sizeIndex;
            for (u32 repeat = 0; repeat < FRAMES_PER_SIZE; ++repeat) {
                CAPTURE(sizeIndex);
                CAPTURE(repeat);
                acquire_set(*fixture.pool, width, height, SAMPLES, frame);
                REQUIRE(fixture.pool->acquire(hdr_desc("hdr"), frame) != nullptr);
                // The single-sample HDR of each size stays on the long window.
                graph_texture_desc sized = hdr_desc("sized");
                sized.format = rhi::texture_format::R11G11B10_FLOAT;
                sized.width = width;
                sized.height = height;
                REQUIRE(fixture.pool->acquire(sized, frame) != nullptr);
                CHECK(fixture.pool->live_multisampled_bytes() <= 2 * msaa_set_bytes(width, height, SAMPLES));
                fixture.pool->end_frame(frame);
                CHECK(fixture.pool->live_multisampled_bytes() <= 2 * msaa_set_bytes(width, height, SAMPLES));
                ++frame;
            }
        }
        // Thirty single-sample sized textures and the shared HDR are all still pooled, plus one MSAA set.
        CHECK(fixture.pool->live_texture_count() == SIZE_COUNT + 1 + 3);
        const u32 lastWidth = 64 + 8 * (SIZE_COUNT - 1);
        const u32 lastHeight = 32 + 4 * (SIZE_COUNT - 1);
        CHECK(fixture.pool->live_multisampled_bytes() == msaa_set_bytes(lastWidth, lastHeight, SAMPLES));
    }

    TEST_CASE("transient_pool - a size that changes every frame at 4 samples keeps at most the window plus two sets") {
        // The stated limit of the MSAA window for a viewport drag (limits.h TRANSIENT_MSAA_EVICTION_FRAMES):
        // the sets of the last TRANSIENT_MSAA_EVICTION_FRAMES + 2 frames during a frame, one fewer after it.
        pool_fixture fixture = {};
        constexpr u32 SAMPLES = 4;
        constexpr u32 TEXTURES_PER_SET = 3;
        constexpr u32 SETS_DURING = TRANSIENT_MSAA_EVICTION_FRAMES + 2;
        constexpr u32 SETS_AFTER = TRANSIENT_MSAA_EVICTION_FRAMES + 1;
        for (u32 frame = 1; frame <= 30; ++frame) {
            CAPTURE(frame);
            acquire_set(*fixture.pool, 64 + frame, 64, SAMPLES, frame);
            const u32 setsDuring = fixture.pool->live_texture_count() / TEXTURES_PER_SET;
            CHECK(setsDuring <= SETS_DURING);
            fixture.pool->end_frame(frame);
            const u32 setsAfter = fixture.pool->live_texture_count() / TEXTURES_PER_SET;
            CHECK(setsAfter <= SETS_AFTER);
            // Once the drag is longer than the window the bound is reached, not just respected.
            if (frame > SETS_AFTER) {
                CHECK(setsDuring == SETS_DURING);
                CHECK(setsAfter == SETS_AFTER);
            }
        }
    }
}
