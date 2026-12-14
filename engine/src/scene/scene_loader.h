#pragma once

#include "conjure/scene/prefab.h"
#include "conjure/scene/scene_serializer.h"

#include "conjure/assets/asset_loader.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"

#include <cstddef>
#include <span>

// The asset loaders of conjure.scene.scene and conjure.scene.prefab (docs/design/13_scene.md 4.7): the
// cooked payload is canonical JSON, parsed on the load job against the component registry (lookups are
// thread-safe); finalise hands the parsed document through unchanged. Before a module's binary closes, both
// swap their archive for a copy without that module's component values, so the old archive (and the values the
// binary made) is destroyed by the binary's own code (07_modules.md 3.6, before-U0 review W1 S3).

namespace conjure::scene::detail {

    class scene_asset_loader final : public assets::typed_asset_loader<scene_asset, scene_document> {
        private:
            const ecs::component_registry *mRegistry = nullptr;

        public:
            explicit scene_asset_loader(const ecs::component_registry &registry);
            ~scene_asset_loader() override;

        protected:
            [[nodiscard]] core::result<scene_document> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<scene_asset> finalise_typed(
              const assets::finalise_context &context,
              scene_document &&intermediate
            ) const override;

        public:
            /// <summary>
            /// The document is both the intermediate and the published payload, so either stage is read alike.
            /// </summary>
            [[nodiscard]] bool release_component_values(
              assets::asset_payload &object,
              assets::asset_payload_stage stage,
              std::span<const u16> componentIds
            ) const override;
    };

    class prefab_asset_loader final : public assets::typed_asset_loader<prefab_asset, prefab_asset> {
        private:
            const ecs::component_registry *mRegistry = nullptr;

        public:
            explicit prefab_asset_loader(const ecs::component_registry &registry);
            ~prefab_asset_loader() override;

        protected:
            [[nodiscard]] core::result<prefab_asset> load_cpu_typed(
              const assets::load_context &context,
              std::span<const std::byte> payloadBytes
            ) const override;
            [[nodiscard]] core::result<prefab_asset> finalise_typed(
              const assets::finalise_context &context,
              prefab_asset &&intermediate
            ) const override;

        public:
            /// <summary>
            /// The prefab is both the intermediate and the published payload, so either stage is read alike.
            /// </summary>
            [[nodiscard]] bool release_component_values(
              assets::asset_payload &object,
              assets::asset_payload_stage stage,
              std::span<const u16> componentIds
            ) const override;
    };
}
