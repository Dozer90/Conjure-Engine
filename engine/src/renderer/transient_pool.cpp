#include "renderer/transient_pool.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/log_category.h"

#include "rhi/texture_format_mapping.h"
#include "conjure/core/assert.h"
#include "conjure/core/hash.h"
#include "conjure/rhi/texture_format.h"

#include <bit>
#include <initializer_list>

using namespace conjure;
using namespace conjure::renderer;

namespace {
    void hash_u64(u64 &hash, u64 value) noexcept {
        for (u32 byteIndex = 0; byteIndex < 8; ++byteIndex) {
            hash = core::hash::fnv1a64_step(hash, static_cast<u8>(value >> (byteIndex * 8)));
        }
    }

    /// <summary>
    /// The name a transient resource is created and reported under: its debug name, "transient" without one
    /// (std::format must never see a null C string).
    /// </summary>
    [[nodiscard]] const char *display_name(const char *debugName) noexcept {
        return debugName != nullptr ? debugName : "transient";
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Descriptions

u64 graph_texture_desc::hash() const noexcept {
    u64 value = core::hash::FNV1A64_OFFSET_BASIS;
    hash_u64(value, width);
    hash_u64(value, height);
    hash_u64(value, arraySize);
    hash_u64(value, mipLevels);
    hash_u64(value, sampleCount);
    hash_u64(value, static_cast<u64>(format));
    hash_u64(value, (isRenderTarget ? 1u : 0u) | (isUnorderedAccess ? 2u : 0u) | (isCubemap ? 4u : 0u));
    for (const f32 channel : {clearValue.r, clearValue.g, clearValue.b, clearValue.a}) {
        // Color compares the two signs of zero equal, so they must reach the same bucket.
        hash_u64(value, channel == 0.0f ? 0u : std::bit_cast<u32>(channel));
    }
    return value;
}

bool graph_texture_desc::same_storage(const graph_texture_desc &other) const noexcept {
    return width == other.width && height == other.height && arraySize == other.arraySize
      && mipLevels == other.mipLevels && sampleCount == other.sampleCount && format == other.format
      && isRenderTarget == other.isRenderTarget && isUnorderedAccess == other.isUnorderedAccess
      && isCubemap == other.isCubemap && clearValue == other.clearValue;
}

const char *graph_texture_desc::multisample_problem() const noexcept {
    if (sampleCount == 1) {
        return nullptr;
    }
    if (sampleCount != 2 && sampleCount != 4 && sampleCount != 8) {
        return "the sample count is not 1, 2, 4 or 8";
    }
    if (!isRenderTarget) {
        return "a multisampled texture is a render or depth target";
    }
    if (isUnorderedAccess) {
        return "a multisampled texture cannot have unordered access";
    }
    if (mipLevels != 1) {
        return "a multisampled texture has one mip level";
    }
    if (isCubemap) {
        return "a multisampled texture cannot be a cubemap";
    }
    if (arraySize != 1) {
        return "a multisampled transient texture is not an array";
    }
    return nullptr;
}

u64 graph_buffer_desc::hash() const noexcept {
    u64 value = core::hash::FNV1A64_OFFSET_BASIS;
    hash_u64(value, byteSize);
    hash_u64(value, structStride);
    hash_u64(value, isUnorderedAccess ? 1u : 0u);
    return value;
}

bool graph_buffer_desc::same_storage(const graph_buffer_desc &other) const noexcept {
    return byteSize == other.byteSize && structStride == other.structStride
      && isUnorderedAccess == other.isUnorderedAccess;
}

/*===========================================================================*/
/*===========================================================================*/
// transient_pool

transient_pool::transient_pool(nvrhi::IDevice &device, framebuffer_cache *framebuffers) :
    mDevice(device),
    mFramebuffers(framebuffers),
    mEvictionFrames(TRANSIENT_EVICTION_FRAMES),
    mMsaaEvictionFrames(TRANSIENT_MSAA_EVICTION_FRAMES) {}

transient_pool::~transient_pool() {}

nvrhi::TextureDesc transient_pool::to_nvrhi(const graph_texture_desc &desc) {
    const char *problem = desc.multisample_problem();
    CONJURE_ASSERT(
      problem == nullptr,
      "transient texture '{}' with {} samples: {}",
      display_name(desc.debugName),
      desc.sampleCount,
      problem != nullptr ? problem : ""
    );

    nvrhi::TextureDesc textureDesc = {};
    textureDesc.width = desc.width;
    textureDesc.height = desc.height;
    textureDesc.arraySize = desc.arraySize;
    textureDesc.mipLevels = desc.mipLevels;
    textureDesc.sampleCount = desc.sampleCount;
    textureDesc.format = rhi::to_nvrhi_format(desc.format);
    textureDesc.debugName = display_name(desc.debugName);
    textureDesc.isShaderResource = true;
    textureDesc.isRenderTarget = desc.isRenderTarget;
    textureDesc.isUAV = desc.isUnorderedAccess;
    if (desc.is_multisampled()) {
        textureDesc.dimension = nvrhi::TextureDimension::Texture2DMS;
    } else if (desc.isCubemap) {
        textureDesc.dimension = desc.arraySize > 6 ? nvrhi::TextureDimension::TextureCubeArray
          : nvrhi::TextureDimension::TextureCube;
    } else {
        textureDesc.dimension = desc.arraySize > 1 ? nvrhi::TextureDimension::Texture2DArray
          : nvrhi::TextureDimension::Texture2D;
    }
    // Tracking starts from a known state without beginTrackingTextureState (design 2.7).
    textureDesc.initialState = desc.isUnorderedAccess && !desc.isRenderTarget ? nvrhi::ResourceStates::UnorderedAccess
                                                                             : nvrhi::ResourceStates::ShaderResource;
    textureDesc.keepInitialState = true;
    if (desc.isRenderTarget) {
        textureDesc.useClearValue = true;
        textureDesc.clearValue = desc.clearValue;
    }
    return textureDesc;
}

nvrhi::BufferDesc transient_pool::to_nvrhi(const graph_buffer_desc &desc) {
    nvrhi::BufferDesc bufferDesc = {};
    bufferDesc.byteSize = desc.byteSize;
    bufferDesc.structStride = desc.structStride;
    bufferDesc.canHaveUAVs = desc.isUnorderedAccess;
    bufferDesc.debugName = display_name(desc.debugName);
    bufferDesc.initialState = desc.isUnorderedAccess ? nvrhi::ResourceStates::UnorderedAccess
      : nvrhi::ResourceStates::ShaderResource;
    bufferDesc.keepInitialState = true;
    return bufferDesc;
}

nvrhi::ITexture *transient_pool::acquire(const graph_texture_desc &desc, u64 frameIndex) {
    // An impossible multisampled description is a caller's mistake: refused before any bucket or device call,
    // so no backend has to refuse it.
    const char *problem = desc.multisample_problem();
    if (problem != nullptr) {
        const char *name = display_name(desc.debugName);
        CONJURE_ASSERT(false, "transient_pool: texture '{}' with {} samples: {}", name, desc.sampleCount, problem);
        CONJURE_LOG_ERROR(
          LOG_RENDERER,
          "transient_pool: refused texture '{}' with {} samples: {}",
          name,
          desc.sampleCount,
          problem
        );
        return nullptr;
    }

    std::vector<pooled_texture> &bucket = mTextures[desc.hash()];
    for (pooled_texture &entry : bucket) {
        // A 64-bit hash may collide: an entry of another description is never handed out.
        if (entry.inUse || !entry.desc.same_storage(desc)) {
            continue;
        }
        entry.desc.shortLived = desc.shortLived;
        entry.inUse = true;
        entry.inUseFrame = frameIndex;
        entry.lastUsedFrame = frameIndex;
        return entry.texture.Get();
    }

    nvrhi::TextureHandle created = mDevice.createTexture(to_nvrhi(desc));
    if (created == nullptr) {
        CONJURE_LOG_ERROR(
          LOG_RENDERER,
          "transient_pool: the device refused texture '{}' ({}x{}, {} samples)",
          display_name(desc.debugName),
          desc.width,
          desc.height,
          desc.sampleCount
        );
        return nullptr;
    }
    ++mTexturesCreated;
    pooled_texture entry = {};
    entry.texture = created;
    entry.desc = desc;
    entry.inUse = true;
    entry.inUseFrame = frameIndex;
    entry.lastUsedFrame = frameIndex;
    bucket.push_back(std::move(entry));
    return bucket.back().texture.Get();
}

nvrhi::IBuffer *transient_pool::acquire_buffer(const graph_buffer_desc &desc, u64 frameIndex) {
    std::vector<pooled_buffer> &bucket = mBuffers[desc.hash()];
    for (pooled_buffer &entry : bucket) {
        if (entry.inUse || !entry.desc.same_storage(desc)) {
            continue;
        }
        entry.inUse = true;
        entry.lastUsedFrame = frameIndex;
        return entry.buffer.Get();
    }
    nvrhi::BufferHandle created = mDevice.createBuffer(to_nvrhi(desc));
    if (created == nullptr) {
        CONJURE_LOG_ERROR(
          LOG_RENDERER,
          "transient_pool: the device refused buffer '{}' ({} bytes)",
          display_name(desc.debugName),
          desc.byteSize
        );
        return nullptr;
    }
    ++mBuffersCreated;
    pooled_buffer entry = {};
    entry.buffer = created;
    entry.desc = desc;
    entry.inUse = true;
    entry.lastUsedFrame = frameIndex;
    bucket.push_back(std::move(entry));
    return bucket.back().buffer.Get();
}

void transient_pool::end_frame(u64 frameIndex) {
    // A bucket left empty is erased, so descriptions no longer used are not walked every frame.
    for (auto bucket = mTextures.begin(); bucket != mTextures.end();) {
        std::vector<pooled_texture> &entries = bucket->second;
        for (auto iterator = entries.begin(); iterator != entries.end();) {
            iterator->inUse = false;
            const bool shortWindow = iterator->desc.is_multisampled() || iterator->desc.shortLived;
            const u32 window = shortWindow ? mMsaaEvictionFrames : mEvictionFrames;
            const bool stale = frameIndex >= iterator->lastUsedFrame
              && frameIndex - iterator->lastUsedFrame > window;
            if (stale) {
                if (mFramebuffers != nullptr) {
                    mFramebuffers->remove_texture(iterator->texture.Get());
                }
                iterator = entries.erase(iterator);
            } else {
                ++iterator;
            }
        }
        if (entries.empty()) {
            bucket = mTextures.erase(bucket);
        } else {
            ++bucket;
        }
    }
    for (auto bucket = mBuffers.begin(); bucket != mBuffers.end();) {
        std::vector<pooled_buffer> &entries = bucket->second;
        for (auto iterator = entries.begin(); iterator != entries.end();) {
            iterator->inUse = false;
            const bool stale = frameIndex >= iterator->lastUsedFrame
              && frameIndex - iterator->lastUsedFrame > mEvictionFrames;
            if (stale) {
                iterator = entries.erase(iterator);
            } else {
                ++iterator;
            }
        }
        if (entries.empty()) {
            bucket = mBuffers.erase(bucket);
        } else {
            ++bucket;
        }
    }
}

void transient_pool::clear() {
    if (mFramebuffers != nullptr) {
        for (auto &[key, bucket] : mTextures) {
            for (pooled_texture &entry : bucket) {
                mFramebuffers->remove_texture(entry.texture.Get());
            }
        }
    }
    mTextures.clear();
    mBuffers.clear();
}

u32 transient_pool::live_texture_count() const noexcept {
    u32 count = 0;
    for (const auto &[key, bucket] : mTextures) {
        count += static_cast<u32>(bucket.size());
    }
    return count;
}

u64 transient_pool::live_multisampled_bytes() const noexcept {
    u64 bytes = 0;
    for (const auto &[key, bucket] : mTextures) {
        for (const pooled_texture &entry : bucket) {
            if (!entry.desc.is_multisampled()) {
                continue;
            }
            // A multisampled entry is a single 2D mip (multisample_problem refused anything else).
            bytes += u64{entry.desc.width} * entry.desc.height * rhi::bytes_per_pixel(entry.desc.format)
              * entry.desc.sampleCount;
        }
    }
    return bytes;
}
