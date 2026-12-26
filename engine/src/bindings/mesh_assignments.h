#pragma once

#include "conjure/bindings/native_api_entries.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/core/containers/flat_hash_map.h"
    #include "conjure/core/types.h"
    #include "conjure/ecs/component.h"
    #include "conjure/ecs/entity.h"
    #include "conjure/ecs/observer.h"
    #include "conjure/renderer/limits.h"

    #include <array>
    #include <cstdint>
#endif

namespace conjure::bindings::detail {

    // Owned by the bindings subsystem. Only slots assigned by scripts occupy space in the maps. Keys include the
    // generation. The maps and observers run on the main thread and never retain component pointers.
    class mesh_assignments {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        private:
            struct change {
                assets::asset_id original = {};
                assets::asset_handle current = {};
                assets::asset_handle pending = {};
            };

            const binding_context &mContext;
            ecs::component_id mComponent = {};
            ecs::observer_id mRemoved = {};
            ecs::observer_id mDestroyed = {};
            // Mesh, followed by the material slots.
            static constexpr usize SLOT_COUNT = 1 + renderer::MAX_MATERIAL_SLOTS;
            std::array<core::flat_hash_map<u64, change>, SLOT_COUNT> mSlots = {};
            // Only pending requests and one-shot checks after removal need a world lookup.
            std::array<core::flat_hash_set<u64>, SLOT_COUNT> mQueued = {};

        public:
            explicit mesh_assignments(const binding_context &context);
            ~mesh_assignments();

            mesh_assignments(const mesh_assignments &) = delete;
            mesh_assignments &operator=(const mesh_assignments &) = delete;

        public:
            /// <summary>
            /// Assign now if drawable or keep the previous look while loading.
            /// </summary>
            [[nodiscard]] int32_t set(ecs::entity target, int32_t slot, assets::asset_id id);

            /// <summary>
            /// How many slot checks are due at frame start. Skip the update when all assignments have settled.
            /// </summary>
            [[nodiscard]] usize queued_count() const noexcept;

            /// <summary>
            /// Publish completed requests before bounds synchronisation and release displaced holds.
            /// </summary>
            void update();

        private:
            [[nodiscard]] bool advance(change &item, ecs::entity target, usize index);
#endif
    };
}
