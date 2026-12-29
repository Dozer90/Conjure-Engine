#pragma once

#include "conjure/renderer/gpu_ids.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/material_asset.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <span>
#include <vector>

// Draw lists (docs/design/02_renderer.md 2.8). One item per (instance, submesh). Opaque and masked
// runs of the same material, mesh, part and culling collapse into instanced draws. The first sort
// packs [variant:7][reverse winding:1][material:22][mesh:22][submesh:4][depth:8]. For wide parts,
// a second stable sort uses the low twelve key bits for the upper twelve bits of its index.
// Blended items sort by [variant:7][0:1][layer:8][inverse depth:24][entity:24] and are never instanced. The
// depth is a small float there, so its order needs no range and holds beyond the camera's Far too, where
// a perspective view still draws what reaches across the limit (R22).
// Both sorts preserve the input order of a blended mesh's parts at equal depth.

namespace conjure::renderer {

    /// <summary>
    /// Largest material and mesh index the opaque key holds (22 bits each) and the submesh bound.
    /// </summary>
    inline constexpr u32 MAX_DRAW_KEY_INDEX = (1u << 22) - 1;
    inline constexpr u32 MAX_DRAW_KEY_SUBMESH = MAX_MESH_SUBMESHES;

    /// <summary>
    /// The material key of the default material an empty material slot draws (#261). MAX_DRAW_KEY_INDEX is the
    /// magenta fallback's key, and a live material keys on its slot index, which stays below this one, so a
    /// default draw never batches with the live material of index 0 or with a fallback draw.
    /// </summary>
    inline constexpr u32 DEFAULT_MATERIAL_DRAW_KEY_INDEX = MAX_DRAW_KEY_INDEX - 1;

    /// <summary>
    /// Which pipeline a draw uses; the high bits of the opaque sort key.
    /// </summary>
    enum class draw_variant : u8 {
        OPAQUE_SURFACE = 0,
        MASKED,
        BLENDED
    };

    struct draw_item {
        u64 sortKey = 0;
        u32 instanceIndex = 0;          // index into the caller's instance array
        u32 submesh = 0;
        u32 materialSlot = 0;
        u32 meshIndex = 0;              // the resolved mesh key (dense index)
        u32 materialIndex = 0;          // the resolved material key (dense index)
        draw_variant variant = draw_variant::OPAQUE_SURFACE;
        bool doubleSided = false;
        u8 layer = 0;
        bool mirrored = false;          // the world transform reverses handedness, even on two-sided materials
    };

    /// <summary>
    /// One drawIndexed: instanceCount consecutive records starting at firstInstance of the GPU
    /// instance buffer, drawn with one mesh submesh and one material.
    /// </summary>
    struct draw_batch {
        draw_variant variant = draw_variant::OPAQUE_SURFACE;
        bool doubleSided = false;
        bool mirrored = false;          // reverse the winding for this one-sided batch
        u32 meshIndex = 0;
        u32 materialIndex = 0;
        u32 submesh = 0;
        u32 firstItem = 0;              // index of the first item of the run in the sorted list
        u32 instanceCount = 0;
    };

    class draw_list_builder {
        private:
            std::vector<draw_item> mItems = {};
            std::vector<u64> mKeys = {};
            std::vector<u32> mOrder = {};
            std::vector<u64> mScratchKeys = {};
            std::vector<u32> mScratchValues = {};
            std::vector<draw_item> mSorted = {};
            std::vector<draw_batch> mBatches = {};
            bool mWideSubmeshes = false;

        public:
            draw_list_builder();
            ~draw_list_builder();

            draw_list_builder(const draw_list_builder &) = delete;
            draw_list_builder &operator=(const draw_list_builder &) = delete;

        public:
            /// <summary>
            /// Starts a new list; capacity is kept.
            /// </summary>
            void clear() noexcept;

            /// <summary>
            /// Adds one item. Blended ties use the entity id, or input order for anonymous items. Asserts
            /// when materialIndex or meshIndex exceed MAX_DRAW_KEY_INDEX or submesh reaches
            /// MAX_DRAW_KEY_SUBMESH. Large opaque and masked parts get an additional stable sort. farPlane is
            /// the range of the depth buckets of opaque and masked items; blended ones need none.
            /// </summary>
            void add(const draw_item &item, f32 viewDepth, f32 farPlane, u32 entityId = 0);

            /// <summary>
            /// Sorts and batches. Opaque / masked runs collapse; blended items get one batch each.
            /// </summary>
            void build();

            [[nodiscard]] std::span<const draw_item> items() const noexcept {
                return mSorted;
            }

            [[nodiscard]] std::span<const draw_batch> batches() const noexcept {
                return mBatches;
            }

            [[nodiscard]] usize item_count() const noexcept {
                return mItems.size();
            }

            /// <summary>
            /// The first opaque / masked key uses variant, material, mesh, the low four bits
            /// of the submesh index and the depth bucket.
            /// </summary>
            [[nodiscard]] static u64 opaque_key(
              draw_variant variant,
              u32 materialIndex,
              u32 meshIndex,
              u32 submesh,
              f32 depthBucket
            ) noexcept;

            /// <summary>
            /// The blended key orders by layer, inverse depth (far first) and the low 24 bits of the entity id.
            /// Depths from 2^-10 to 2^22 metres are told apart to two parts in a million; a nearer one, a
            /// negative one and NaN count as the nearest, a larger one as the furthest.
            /// </summary>
            [[nodiscard]] static u64 blend_key(u8 layer, f32 viewDepth, u32 entityId) noexcept;
    };
}
