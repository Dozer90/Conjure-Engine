#pragma once

#include "conjure/testing/doctest.h"

#include "editor_test_support.h"
#include "gltf_test_builder.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/editor_context.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/scene/scene.h"

#include <string>
#include <string_view>
#include <utility>

namespace conjure::testing {

    // The strip runs from lower right to upper left through (-0.5, 1.5). Combining scales and rotations
    // separately turns it the other way and leaves even the top of its world box below y = 1.
    [[nodiscard]] inline std::string mirrored_strip(editor_test::headless_editor &editor, f32 depth = 0.0f) {
        const auto parent = editor.create_entity("Mirror");
        const auto strip = editor.create_entity("Strip", parent);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent}, {"scale", core::json::array({-1, 3, 1})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", strip}, {"rotation", core::json::array({0, 0, 45})},
          {"position", core::json::array({0.0f, 0.0f, depth})},
        }));
        (void) editor.ok("component.add", core::json::object({
          {"entity", strip}, {"type", "sprite"},
          {"value", core::json::object({{"size", core::json::array({2.0f, 0.2f})}})},
        }));
        return strip;
    }

    // Keep the publications alive for both the command and the panel paths.
    struct box_card {
        std::string guid = {};
        assets::asset_handle model = {};
        assets::asset_handle material = {};
    };

    [[nodiscard]] inline box_card import_box_card(editor_test::headless_editor &editor) {
        using gltf_builder::gltf_test_builder;
        auto &context = editor.context();
        auto &files = context.filesystem();
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        core::image image(2, 2);
        for (u32 y = 0; y < 2; ++y) {
            image.set_pixel(0, y, core::rgba8{255, 255, 255, 0});
            image.set_pixel(1, y, core::rgba8{255, 255, 255, 255});
        }
        const auto png = image.encode_png();
        CONJURE_REQUIRE_OK(png);
        CONJURE_REQUIRE_OK(files.write_file("assets://leaf.png", png.value()));
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "leaf.png"}}));
        const auto texture = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(texture.has_value());
        const auto material = core::json::object({
          {"name", "Leaf"}, {"alphaMode", "mask"},
          {"textures", core::json::object({{"baseColour", texture->to_string()}})},
        });
        CONJURE_REQUIRE_OK(files.write_text_file("assets://leaf.cmat", material.to_string()));
        const auto made = editor.ok("asset.import", core::json::object({{"source", "leaf.cmat"}}));
        const auto id = core::uuid::parse(made.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        gltf_test_builder builder = {};
        builder.add_node({.mesh = builder.add_mesh(gltf_test_builder::quad(2.0f))});
        CONJURE_REQUIRE_OK(files.write_text_file("assets://card.gltf", builder.build_embedded()));
        (void) editor.ok("asset.import", core::json::object({{"source", "card.gltf"}}));
        const auto mesh = database.find_by_path("assets://card.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto guid = editor.create_entity("Card");
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "mesh_renderer"},
          {"value", core::json::object({{"mesh", mesh->to_string()}})},
        }));
        (void) editor.ok("component.set", core::json::object({
          {"entity", guid}, {"path", "mesh_renderer.materials[0]"}, {"value", id->to_string()},
        }));
        const auto modelHold = manager.load(*mesh);
        const auto materialHold = manager.load(*id);
        manager.flush();
        REQUIRE(modelHold.state() == assets::asset_state::LOADED);
        REQUIRE(materialHold.state() == assets::asset_state::LOADED);
        REQUIRE(manager.state_of(*texture) == assets::asset_state::LOADED);
        const auto ref = assets::asset_ref<renderer::material_asset>(*id, manager.find_slot(*id));
        const auto &loaded = CONJURE_REQUIRE_NOT_NULL(ref.get());
        REQUIRE(loaded.desc().textures[0].id() == *texture);
        REQUIRE_FALSE(loaded.desc().textures[0].is_bound());
        return {guid, modelHold, materialHold};
    }

    /// <summary>
    /// A flat sign of two parts, each 2 m wide and high: the left one draws with material slot 2, the right one with 0.
    /// 'wide' false leaves the right part alone, moved to the middle.
    /// </summary>
    [[nodiscard]] inline renderer::mesh_asset sign_mesh(bool wide = true) {
        renderer::mesh_geometry source = {};
        const auto add = [&](f32 left, u32 slot) {
            const u32 first = static_cast<u32>(source.positions.size());
            source.positions.insert(source.positions.end(), {
              {left, -1.0f, 0.0f}, {left + 2.0f, -1.0f, 0.0f}, {left + 2.0f, 1.0f, 0.0f}, {left, 1.0f, 0.0f},
            });
            source.indices.insert(
              source.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3}
            );
            source.submeshIndexCounts.push_back(6);
            source.submeshMaterialSlots.push_back(slot);
        };
        if (wide) {
            add(-2.0f, 2);
        }
        add(wide ? 0.0f : -1.0f, 0);
        auto mesh = renderer::mesh_asset::from_geometry(source);
        CONJURE_REQUIRE_OK(mesh);
        return std::move(mesh).value();
    }

    /// <summary>
    /// Gives the entity a Mesh Renderer that draws the mesh 'slot' holds.
    /// </summary>
    inline void show_mesh(
      editor_test::headless_editor &editor,
      const std::string &guid,
      assets::asset_slot &slot,
      renderer::mesh_asset &mesh
    ) {
        if (slot.version.load() == 0) {
            slot.id = core::uuid::generate();
            slot.object.store(&mesh);
            slot.version.fetch_add(1);
            slot.state.store(assets::asset_state::LOADED);
        }
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "mesh_renderer"}}));
        auto &scene = editor.scene();
        const auto type = scene.world().registry().find(core::string_id(renderer::MESH_RENDERER_COMPONENT_TYPE_NAME));
        auto *model = static_cast<renderer::mesh_renderer_component *>(
          scene.world().get_raw(scene.find_guid(*core::uuid::parse(guid)), type, true)
        );
        CONJURE_REQUIRE_NOT_NULL(model).mesh = assets::asset_ref<renderer::mesh_asset>(slot.id, &slot);
        editor.pump(1);
    }

    /// <summary>
    /// The asset id a field of a component holds, as component.get writes it.
    /// </summary>
    [[nodiscard]] inline std::string held_by(
      editor_test::headless_editor &editor,
      const std::string &guid,
      std::string_view path
    ) {
        const auto value = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", path}}));
        return std::string(value.root()["value"].as_string(""));
    }
}
