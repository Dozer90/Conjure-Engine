#pragma once

#include "prefab_test_kit.h"
#include "scene_test_fixture.h"

#include "conjure/testing/doctest.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/archetype.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/register.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the cases that load connected prefabs through the asset manager share: files built in memory are cooked into
// the fixture's memory source the way their importers cook them, and the parts of the loaded scene are found by name.

namespace prefab_loading_kit {

    namespace assets = conjure::assets;
    namespace core = conjure::core;
    namespace ecs = conjure::ecs;
    namespace scene = conjure::scene;
    using scene_test::scene_fixture;

    inline void register_types(scene_fixture &fixture) {
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(scene::register_asset_types(fixture.assets.types(), importers, fixture.registry));
    }

    inline void cook_text(
      scene_fixture &fixture,
      const assets::asset_id &id,
      assets::asset_type_id type,
      std::string_view text,
      std::vector<assets::asset_id> dependencies
    ) {
        assets::cooked_blob_header header = {};
        header.type = type;
        header.typeVersion = 1;
        header.importerVersion = 2;
        header.id = id;
        const std::byte *begin = reinterpret_cast<const std::byte *>(text.data());
        fixture.source->add(
          assets::make_cooked_blob(header, std::move(dependencies), std::vector<std::byte>(begin, begin + text.size()))
        );
    }

    /// <summary>
    /// Puts a version 2 file into the memory source the way its importer cooks it: the text write_prefab_file
    /// gives, and the assets the file names as dependencies.
    /// </summary>
    inline void cook(scene_fixture &fixture, const assets::asset_id &id, const scene::prefab_file &file) {
        const core::result<std::string> text = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(text);
        const assets::asset_type_id type = file.kind == scene::prefab_file_kind::SCENE ?
          assets::asset_type_traits<scene::scene_asset>::id() :
          assets::asset_type_traits<scene::prefab_asset>::id();
        std::vector<assets::asset_id> dependencies = scene::file_asset_ids(file, fixture.registry);
        std::erase(dependencies, id);
        cook_text(fixture, id, type, text.value(), std::move(dependencies));
    }

    [[nodiscard]] inline std::string name_of(const scene_fixture &fixture, ecs::entity entity) {
        const scene::name *label = fixture.world.get<scene::name>(entity);
        return label == nullptr ? std::string() : label->value.to_string();
    }

    [[nodiscard]] inline ecs::entity root_named(scene_fixture &fixture, std::string_view name) {
        for (const scene::root_entry &root : fixture.active().roots()) {
            if (name_of(fixture, root.entity) == name) {
                return root.entity;
            }
        }
        return ecs::NULL_ENTITY;
    }

    [[nodiscard]] inline ecs::entity only_child(scene_fixture &fixture, ecs::entity parent) {
        const auto children = fixture.active().tree().children_of(parent);
        REQUIRE(children.size() == 1);
        return children.front();
    }

    [[nodiscard]] inline ecs::entity child_named(scene_fixture &fixture, ecs::entity parent, std::string_view name) {
        for (const ecs::entity child : fixture.active().tree().children_of(parent)) {
            if (name_of(fixture, child) == name) {
                return child;
            }
        }
        return ecs::NULL_ENTITY;
    }

    inline void collect_named(
      scene_fixture &fixture,
      ecs::entity from,
      std::string_view name,
      std::vector<ecs::entity> &out
    ) {
        if (name_of(fixture, from) == name) {
            out.push_back(from);
        }
        for (const ecs::entity child : fixture.active().tree().children_of(from)) {
            collect_named(fixture, child, name, out);
        }
    }

    /// <summary>
    /// Every entity of the fixture's scene with that name.
    /// </summary>
    // The change-detection version of the chunk column that holds this entity's component, 0 without one.
    [[nodiscard]] inline conjure::u64 column_version(
      const ecs::world &world,
      ecs::entity target,
      ecs::component_id id
    ) {
        for (const ecs::archetype *owner : world.archetypes()) {
            if (owner->mask() != world.mask_of(target)) {
                continue;
            }
            for (conjure::u32 chunkIndex = 0; chunkIndex < owner->chunk_count(); ++chunkIndex) {
                const std::span<const ecs::entity> rows = owner->chunk_entities(chunkIndex);
                if (std::find(rows.begin(), rows.end(), target) != rows.end()) {
                    return owner->chunk_column_version(chunkIndex, id);
                }
            }
        }
        return 0;
    }

    [[nodiscard]] inline std::vector<ecs::entity> all_named(scene_fixture &fixture, std::string_view name) {
        std::vector<ecs::entity> found = {};
        for (const scene::root_entry &root : fixture.active().roots()) {
            collect_named(fixture, root.entity, name, found);
        }
        return found;
    }

    /// <summary>
    /// Loads the scene asset 'id' and puts it into the fixture's scene with the guids of the file.
    /// </summary>
    inline void open(scene_fixture &fixture, const assets::asset_id &id) {
        const core::result<assets::asset_handle> loaded = fixture.assets.load_blocking(id);
        CONJURE_REQUIRE_OK(loaded);
        const scene::scene_asset &document = CONJURE_REQUIRE_NOT_NULL(loaded->get<scene::scene_asset>());
        CONJURE_REQUIRE_OK(scene::scene_serializer::load_scene(
          fixture.active(), document, scene::SCENE_ID_AUTHORED, scene::guid_policy::KEEP
        ));
    }
}
