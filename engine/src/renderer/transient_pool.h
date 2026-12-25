#pragma once

#include "renderer/framebuffer_cache.h"

#include "conjure/renderer/limits.h"

#include "conjure/core/types.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

#include <unordered_map>
#include <vector>

// Pooled transient resources of the render graph (docs/design/02_renderer.md R3, 2.7). Textures are
// bucketed by the hash of their storage fields, and a hash match is confirmed with same_storage before
// an entry is reused. One texture is never handed out twice within a frame. A texture unused for longer
// than its eviction window is released at end_frame, which drops its framebuffers and any empty bucket.
// Multisampled textures and large short-lived targets such as the Scene selection mask use the short window.

namespace conjure::renderer {

    struct graph_texture_desc {
        u32 width = 1;
        u32 height = 1;
        u32 arraySize = 1;
        u32 mipLevels = 1;
        u32 sampleCount = 1;                            // 1, 2, 4 or 8; above 1 only a single-mip 2D render target
        rhi::texture_format format = rhi::texture_format::RGBA8_UNORM;
        bool isRenderTarget = false;
        bool isUnorderedAccess = false;
        bool isCubemap = false;
        nvrhi::Color clearValue = {};                   // optimized clear value for render targets
        const char *debugName = "transient";
        bool shortLived = false;                       // Use the MSAA eviction window even at one sample.

        /// <summary>
        /// The pool key excludes the debug name and the eviction policy.
        /// </summary>
        [[nodiscard]] u64 hash() const noexcept;

        /// <summary>
        /// Storage equality excludes the debug name and the eviction policy.
        /// </summary>
        [[nodiscard]] bool same_storage(const graph_texture_desc &other) const noexcept;

        /// <summary>
        /// True when sampleCount is above 1.
        /// </summary>
        [[nodiscard]] bool is_multisampled() const noexcept {
            return sampleCount > 1;
        }

        /// <summary>
        /// Why the device cannot create this description as a multisampled texture: a sample count other than
        /// 1, 2, 4 or 8, or above 1 without isRenderTarget (a multisampled texture is a render or depth target)
        /// or together with unordered access (it cannot be written by compute), mips, a cubemap or an array.
        /// nullptr when the description is valid, as every description with sampleCount 1 is.
        /// </summary>
        [[nodiscard]] const char *multisample_problem() const noexcept;
    };

    struct graph_buffer_desc {
        u64 byteSize = 0;
        u32 structStride = 0;
        bool isUnorderedAccess = false;
        const char *debugName = "transient";

        [[nodiscard]] u64 hash() const noexcept;
        [[nodiscard]] bool same_storage(const graph_buffer_desc &other) const noexcept;
    };

    class transient_pool {
        private:
            struct pooled_texture {
                nvrhi::TextureHandle texture = nullptr;
                graph_texture_desc desc = {};           // confirms a bucket's hash match (same_storage)
                u64 lastUsedFrame = 0;
                u64 inUseFrame = 0;
                bool inUse = false;
            };

            struct pooled_buffer {
                nvrhi::BufferHandle buffer = nullptr;
                graph_buffer_desc desc = {};            // confirms a bucket's hash match (same_storage)
                u64 lastUsedFrame = 0;
                bool inUse = false;
            };

            nvrhi::IDevice &mDevice;                        // set by the only constructor; outlives the pool
            framebuffer_cache *mFramebuffers = nullptr;     // notified on eviction; optional
            std::unordered_map<u64, std::vector<pooled_texture>> mTextures = {};
            std::unordered_map<u64, std::vector<pooled_buffer>> mBuffers = {};
            u32 mTexturesCreated = 0;
            u32 mBuffersCreated = 0;
            u32 mEvictionFrames = TRANSIENT_EVICTION_FRAMES;
            u32 mMsaaEvictionFrames = TRANSIENT_MSAA_EVICTION_FRAMES;

        public:
            transient_pool(nvrhi::IDevice &device, framebuffer_cache *framebuffers);
            ~transient_pool();

            transient_pool(const transient_pool &) = delete;
            transient_pool &operator=(const transient_pool &) = delete;

        public:
            /// <summary>
            /// A texture matching the description that is free this frame, created when none is. The most
            /// recent request determines whether an idle single-sample texture uses the short window.
            /// Returns nullptr, with an ERROR, when the device refuses the description, and asserts, then
            /// returns nullptr with an ERROR, when the description has a multisample_problem() (without
            /// asking the device).
            /// </summary>
            [[nodiscard]] nvrhi::ITexture *acquire(const graph_texture_desc &desc, u64 frameIndex);

            /// <summary>
            /// A buffer matching the description that is free this frame, created when none is.
            /// </summary>
            [[nodiscard]] nvrhi::IBuffer *acquire_buffer(const graph_buffer_desc &desc, u64 frameIndex);

            /// <summary>
            /// Releases every in-use mark and evicts resources unused for longer than their eviction window.
            /// Multisampled and short-lived textures use the MSAA window.
            /// </summary>
            void end_frame(u64 frameIndex);

            /// <summary>
            /// Releases everything.
            /// </summary>
            void clear();

            /// <summary>
            /// Textures currently pooled (in use or free).
            /// </summary>
            [[nodiscard]] u32 live_texture_count() const noexcept;

            /// <summary>
            /// Bytes of the multisampled textures currently pooled (in use or free): width x height x bytes
            /// per pixel x samples of each, the MSAA memory the short eviction window bounds.
            /// </summary>
            [[nodiscard]] u64 live_multisampled_bytes() const noexcept;

            /// <summary>
            /// Texture and buffer buckets currently held; end_frame erases the ones it empties.
            /// </summary>
            [[nodiscard]] usize bucket_count() const noexcept {
                return mTextures.size() + mBuffers.size();
            }

            /// <summary>
            /// Textures created since the last reset_counters().
            /// </summary>
            [[nodiscard]] u32 textures_created() const noexcept {
                return mTexturesCreated;
            }

            [[nodiscard]] u32 buffers_created() const noexcept {
                return mBuffersCreated;
            }

            void reset_counters() noexcept {
                mTexturesCreated = 0;
                mBuffersCreated = 0;
            }

            /// <summary>
            /// Frames an ordinary single-sample texture or a buffer may stay unused before eviction
            /// (TRANSIENT_EVICTION_FRAMES by default).
            /// </summary>
            void set_eviction_frames(u32 frames) noexcept {
                mEvictionFrames = frames;
            }

            /// <summary>
            /// Frames a multisampled or short-lived texture may stay unused before eviction
            /// (TRANSIENT_MSAA_EVICTION_FRAMES by default).
            /// </summary>
            void set_msaa_eviction_frames(u32 frames) noexcept {
                mMsaaEvictionFrames = frames;
            }

            /// <summary>
            /// The NVRHI description of a graph texture: keepInitialState with ShaderResource for
            /// render targets and depth, UnorderedAccess for compute outputs; Texture2DMS with the sample
            /// count above one sample. Asserts when the description has a multisample_problem(), and then
            /// still maps it field for field (acquire() never passes such a description to the device).
            /// </summary>
            [[nodiscard]] static nvrhi::TextureDesc to_nvrhi(const graph_texture_desc &desc);

            [[nodiscard]] static nvrhi::BufferDesc to_nvrhi(const graph_buffer_desc &desc);
    };
}
