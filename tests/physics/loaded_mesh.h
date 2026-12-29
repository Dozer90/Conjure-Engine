#pragma once

// loaded_mesh publishes a collision mesh through a memory source and an asset manager and binds a ref to it,
// for the tests that put a mesh or a convex hull into a physics world.

#include "conjure/testing/doctest.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/physics/collision_mesh_asset.h"
#include "conjure/physics/register.h"

#include <memory>
#include <utility>

namespace physics_test {

    /// <summary>
    /// Publishes a mesh through a memory source and an asset manager, binding a ref to it.
    /// </summary>
    class loaded_mesh {
        public:
            conjure::core::jobs::job_system jobs = {};
            conjure::assets::memory_asset_source *source = nullptr;
            std::unique_ptr<conjure::assets::asset_manager> manager = nullptr;
            conjure::assets::asset_handle handle = {};
            conjure::core::uuid id = {};

        public:
            explicit loaded_mesh(
              const conjure::physics::collision_mesh_asset &mesh,
              conjure::core::uuid assetId = conjure::core::uuid(0x5EEDu, 0x7u)
            ) :
                id(assetId) {
                conjure::assets::asset_manager_desc desc = {};
                desc.jobs = &jobs;
                auto owned = std::make_unique<conjure::assets::memory_asset_source>();
                source = owned.get();
                desc.source = std::move(owned);
                manager = std::make_unique<conjure::assets::asset_manager>(std::move(desc));
                conjure::assets::importer_registry importers = {};
                CONJURE_REQUIRE_OK(conjure::physics::register_asset_types(manager->types(), importers));

                conjure::assets::cooked_blob_header header = {};
                header.type = conjure::assets::asset_type_traits<conjure::physics::collision_mesh_asset>::id();
                header.typeVersion = 1;
                header.importerVersion = 1;
                header.id = id;
                source->add(conjure::assets::make_cooked_blob(header, {}, mesh.to_payload()));
                const conjure::core::result<conjure::assets::asset_handle> loaded = manager->load_blocking(id);
                CONJURE_REQUIRE_OK(loaded);
                handle = loaded.value();
                REQUIRE(handle.state() == conjure::assets::asset_state::LOADED);
            }

            ~loaded_mesh() {
                handle.reset();
                manager->shutdown();
            }

            [[nodiscard]] conjure::assets::asset_ref<conjure::physics::collision_mesh_asset> ref() const {
                return handle.ref<conjure::physics::collision_mesh_asset>();
            }
    };
}
