#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "gltf_test_builder.h"
#include "renderer_test_support.h"

#include "conjure/renderer/gltf_importer.h"
#include "conjure/renderer/jpeg_xl.h"
#include "conjure/renderer/light.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/renderer/model_asset.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// gltf_importer.h (docs/design/02_renderer.md 4.2): .gltf / .glb to CPU meshes, materials,
// textures and the node tree, through cgltf. Every input is generated in-test.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::gltf_builder;

namespace {

    [[nodiscard]] std::vector<std::byte> bytes_of(std::string_view text) {
        std::vector<std::byte> bytes = {};
        for (const char character : text) {
            bytes.push_back(static_cast<std::byte>(character));
        }
        return bytes;
    }

    [[nodiscard]] std::string text_of(std::span<const std::byte> bytes) {
        return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }

    /// <summary>
    /// A cube with a textured material, a plain quad, a two-level node tree and a spot light.
    /// </summary>
    [[nodiscard]] gltf_test_builder scene_builder() {
        gltf_test_builder builder = {};
        const u32 albedo = builder.add_solid_texture(4, 4, 200, 100, 50);
        const u32 normal = builder.add_solid_texture(2, 2, 128, 128, 255);
        material_input textured = {};
        textured.name = "painted";
        textured.baseColour = math::vec4(0.9f, 0.8f, 0.7f, 1.0f);
        textured.metallic = 0.0f;
        textured.roughness = 0.4f;
        textured.baseColourTexture = albedo;
        textured.normalTexture = normal;
        textured.emissive = math::vec3(0.1f, 0.2f, 0.3f);
        const u32 painted = builder.add_material(textured);
        material_input glass = {};
        glass.name = "glass";
        glass.alphaMode = "BLEND";
        glass.doubleSided = true;
        glass.baseColour = math::vec4(1.0f, 1.0f, 1.0f, 0.5f);
        const u32 glassIndex = builder.add_material(glass);
        const u32 cube = builder.add_mesh(gltf_test_builder::cube(0.5f, painted));
        const u32 quad = builder.add_mesh(gltf_test_builder::quad(1.0f, glassIndex));
        node_input root = {};
        root.name = "root";
        root.translation = math::vec3(1.0f, 2.0f, 3.0f);
        root.scale = math::vec3(2.0f);
        const u32 rootIndex = builder.add_node(root);
        node_input cubeNode = {};
        cubeNode.name = "cube";
        cubeNode.mesh = cube;
        cubeNode.parent = rootIndex;
        cubeNode.translation = math::vec3(0.0f, 1.0f, 0.0f);
        builder.add_node(cubeNode);
        node_input quadNode = {};
        quadNode.name = "pane";
        quadNode.mesh = quad;
        builder.add_node(quadNode);
        light_input spot = {};
        spot.type = "spot";
        spot.colour = math::vec3(1.0f, 0.5f, 0.25f);
        spot.intensity = 40.0f;
        spot.range = 12.0f;
        spot.innerCone = 0.2f;
        spot.outerCone = 0.5f;
        const u32 light = builder.add_light(spot);
        node_input lightNode = {};
        lightNode.name = "lamp";
        lightNode.light = light;
        lightNode.parent = rootIndex;
        builder.add_node(lightNode);
        return builder;
    }

    [[nodiscard]] gltf_import_result import_or_fail(
      const gltf_importer &importer,
      std::span<const std::byte> bytes,
      const gltf_import_options &options = {}
    ) {
        core::result<gltf_import_result> imported = importer.import_bytes(bytes, options, nullptr);
        CONJURE_REQUIRE_OK(imported);
        return std::move(imported).value();
    }

    /// <summary>
    /// A hand-written .gltf with one embedded buffer holding 'values' (little-endian floats); 'members'
    /// is spliced in as the further top-level members (bufferViews, accessors, meshes, ...).
    /// </summary>
    [[nodiscard]] std::string embedded_document(std::span<const f32> values, std::string_view members) {
        std::vector<std::byte> buffer(values.size() * sizeof(f32));
        std::memcpy(buffer.data(), values.data(), buffer.size());
        return std::string(R"({"asset": {"version": "2.0"}, "buffers": [{"byteLength": )") +
          std::to_string(buffer.size()) + R"(, "uri": "data:application/octet-stream;base64,)" +
          base64_encode(buffer) + R"("}], )" + std::string(members) + "}";
    }

    /// <summary>
    /// The three positions of a triangle in the XY plane.
    /// </summary>
    constexpr std::array<f32, 9> TRIANGLE_POSITIONS = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};

    /// <summary>
    /// A triangle whose COLOR_0 accessor has the given glTF type and component count.
    /// </summary>
    [[nodiscard]] std::string coloured_triangle(std::string_view colourType, usize colourComponents) {
        std::vector<f32> values(TRIANGLE_POSITIONS.begin(), TRIANGLE_POSITIONS.end());
        values.insert(values.end(), 3 * colourComponents, 0.5f);
        const std::string colourBytes = std::to_string(3 * colourComponents * sizeof(f32));
        return embedded_document(
          values,
          std::string(R"("bufferViews": [{"buffer": 0, "byteLength": 36}, )") +
            R"({"buffer": 0, "byteOffset": 36, "byteLength": )" + colourBytes + "}], " +
            R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}, )" +
            R"({"bufferView": 1, "componentType": 5126, "count": 3, "type": ")" + std::string(colourType) + R"("}], )" +
            R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0, "COLOR_0": 1}}]}], )" +
            R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0)"
        );
    }

    /// <summary>
    /// A triangle shown by one node, with 'material' as its material, 'node' spliced into the node after
    /// its mesh, 'scene' as the scene's root list and 'extra' as further top-level members (each ending
    /// in ", "). The defaults give a valid document.
    /// </summary>
    [[nodiscard]] std::string triangle_document(
      std::string_view material = "{}",
      std::string_view node = "",
      std::string_view extra = "",
      std::string_view scene = "[0]"
    ) {
        return embedded_document(
          TRIANGLE_POSITIONS,
          std::string(R"("bufferViews": [{"buffer": 0, "byteLength": 36}], )") +
            R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}], )" +
            R"("materials": [)" + std::string(material) + "], " +
            R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}], )" +
            R"("nodes": [{"mesh": 0)" + std::string(node) + "}], " + std::string(extra) +
            R"("scenes": [{"nodes": )" + std::string(scene) + R"(}], "scene": 0)"
        );
    }

    /// <summary>
    /// The message of a failed import, or an empty string when it succeeded.
    /// </summary>
    [[nodiscard]] std::string failure_message(const core::result<gltf_import_result> &imported) {
        return imported.has_value() ? std::string() : std::string(imported.get_error().message());
    }

    /// <summary>
    /// How many of the import's warnings contain 'fragment'.
    /// </summary>
    [[nodiscard]] usize import_warning_count(const gltf_import_result &imported, std::string_view fragment) {
        const auto contains = [fragment](const std::string &warning) {
            return warning.find(fragment) != std::string::npos;
        };
        return static_cast<usize>(std::ranges::count_if(imported.warnings, contains));
    }

    /// <summary>
    /// The builder's quad with U running along +Y and V along +X: the tangent generated from its UVs is
    /// QUAD_UV_TANGENT, the one its +Z normal alone gives is QUAD_NORMAL_TANGENT, so the two can be
    /// told apart (with the builder's own UVs both are +X).
    /// </summary>
    [[nodiscard]] mesh_input turned_uv_quad(std::string name, std::optional<u32> material = std::nullopt) {
        mesh_input mesh = gltf_test_builder::quad(1.0f, material);
        mesh.name = std::move(name);
        mesh.uv0 = {math::vec2(0.0f, 0.0f), math::vec2(0.0f, 1.0f), math::vec2(1.0f, 1.0f), math::vec2(1.0f, 0.0f)};
        return mesh;
    }

    constexpr math::vec4 QUAD_UV_TANGENT = math::vec4(0.0f, 1.0f, 0.0f, -1.0f);
    constexpr math::vec4 QUAD_NORMAL_TANGENT = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);

    /// <summary>
    /// A tangent no generator produces for the quad, for meshes that bring their own TANGENT.
    /// </summary>
    constexpr math::vec4 QUAD_FILE_TANGENT = math::vec4(0.0f, -1.0f, 0.0f, 1.0f);

    /// <summary>
    /// Adds a material with a normal texture of its own and returns its index.
    /// </summary>
    [[nodiscard]] u32 add_normal_mapped_material(gltf_test_builder &builder, std::string name, bool unlit = false) {
        material_input material = {};
        material.name = std::move(name);
        material.normalTexture = builder.add_solid_texture(2, 2, 128, 128, 255);
        material.unlit = unlit;
        return builder.add_material(material);
    }

    /// <summary>
    /// Adds the mesh and a root node that shows it; returns the mesh index.
    /// </summary>
    u32 add_placed_mesh(gltf_test_builder &builder, mesh_input mesh) {
        node_input node = {};
        node.name = mesh.name;
        node.mesh = builder.add_mesh(std::move(mesh));
        builder.add_node(node);
        return *node.mesh;
    }

    // Distinct, non-overlapping quads make the vertex and index ranges of every primitive observable.
    [[nodiscard]] gltf_test_builder facade_builder(u32 count) {
        gltf_test_builder builder = {};
        for (u32 index = 0; index < count; ++index) {
            material_input finish = {};
            finish.name = "finish_" + std::to_string(index);
            mesh_input panel = turned_uv_quad("facade", builder.add_material(finish));
            for (math::vec3 &position : panel.positions) {
                position.x += 3.0f * static_cast<f32>(index);
            }
            if (index == 0) {
                add_placed_mesh(builder, std::move(panel));
            } else {
                builder.add_primitive(0, std::move(panel));
            }
        }
        return builder;
    }

    /// <summary>
    /// The options with generateTangents off.
    /// </summary>
    [[nodiscard]] gltf_import_options without_generated_tangents() {
        gltf_import_options options = {};
        options.generateTangents = false;
        return options;
    }

    /// <summary>
    /// True when every vertex of the mesh in [first, first + count) packs 'tangent' (xyz and handedness).
    /// </summary>
    [[nodiscard]] bool tangents_are(const mesh_asset &mesh, usize first, usize count, const math::vec4 &tangent) {
        const std::span<const packed_vertex_attributes> attributes = mesh.streams().attributes;
        if (first + count > attributes.size()) {
            return false;
        }
        const auto matches = [&tangent](const packed_vertex_attributes &vertex) {
            return approx_equal(renderer_support::unpacked_tangent(vertex), tangent);
        };
        return std::ranges::all_of(attributes.subspan(first, count), matches);
    }
}

TEST_SUITE("renderer/gltf_importer") {

    TEST_CASE("gltf_importer - imports meshes, materials, textures and the node tree from an embedded .gltf") {
        const gltf_test_builder builder = scene_builder();
        const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes);

        REQUIRE(result.meshes.size() == 2);
        CHECK(result.meshes[0].name() == "cube");
        CHECK(result.meshes[0].vertex_count() == 24);
        CHECK(result.meshes[0].index_count() == 36);
        CONJURE_CHECK_APPROX(result.meshes[0].bounds().min, math::vec3(-0.5f));
        CONJURE_CHECK_APPROX(result.meshes[0].bounds().max, math::vec3(0.5f));
        CHECK(result.meshes[1].name() == "quad");
        CHECK(result.meshes[1].vertex_count() == 4);
        CHECK(result.meshes[1].index_count() == 6);
        // Normals and uvs came from the file; tangents were generated along +U.
        const packed_vertex_attributes &quadVertex = result.meshes[1].streams().attributes[1];
        CHECK(unpack_snorm16(quadVertex.normal[2]) == doctest::Approx(1.0f));
        CONJURE_CHECK_APPROX(quadVertex.uv0, math::vec2(1.0f, 1.0f));
        CHECK(unpack_snorm16(quadVertex.tangent[0]) == doctest::Approx(1.0f).epsilon(1.0e-3));

        REQUIRE(result.materials.size() == 2);
        REQUIRE(result.materialTextures.size() == 2);
        const material_desc &painted = result.materials[0].desc();
        CHECK(result.materials[0].name() == "painted");
        CONJURE_CHECK_APPROX(painted.baseColourFactor, math::vec4(0.9f, 0.8f, 0.7f, 1.0f));
        CHECK(painted.metallicFactor == doctest::Approx(0.0f));
        CHECK(painted.roughnessFactor == doctest::Approx(0.4f));
        CHECK(painted.normalScale == doctest::Approx(0.75f));
        CONJURE_CHECK_APPROX(painted.emissiveFactor, math::vec3(0.1f, 0.2f, 0.3f));
        CHECK(painted.alphaMode == alpha_mode::SOLID);
        CHECK_FALSE(painted.doubleSided);
        CHECK(result.materialTextures[0][static_cast<usize>(material_texture::BASE_COLOUR)] == 0);
        CHECK(result.materialTextures[0][static_cast<usize>(material_texture::NORMAL)] == 1);
        CHECK(result.materialTextures[0][static_cast<usize>(material_texture::EMISSIVE)] == INVALID_INDEX);
        const material_desc &glass = result.materials[1].desc();
        CHECK(glass.alphaMode == alpha_mode::BLEND);
        CHECK(glass.doubleSided);
        CHECK(glass.baseColourFactor.w == doctest::Approx(0.5f));
        CHECK(std::ranges::all_of(result.materialTextures[1], [](u32 index) { return index == INVALID_INDEX; }));

        REQUIRE(result.textures.size() == 2);
        CHECK(result.textures[0].width() == 4);
        CHECK(result.textures[0].colour_space() == texture_colour_space::SRGB);
        CHECK(result.textures[0].pixel(0, 0) == core::rgba8{200, 100, 50, 255});
        CHECK(result.textures[0].mip_count() == 3);
        CHECK(result.textures[1].colour_space() == texture_colour_space::LINEAR);
        CHECK(result.textures[1].wrap() == texture_wrap::REPEAT);
        CHECK(result.textures[1].filter() == sampler_filter::LINEAR);

        const model_asset &model = result.model;
        REQUIRE(model.nodes().size() == 4);
        CHECK(model.meshes().size() == 2);
        CHECK(model.materials().size() == 2);
        CHECK(model.nodes()[0].name == "root");
        CHECK(model.nodes()[0].parent == INVALID_INDEX);
        CONJURE_CHECK_APPROX(model.nodes()[0].localTransform.position, math::vec3(1.0f, 2.0f, 3.0f));
        CONJURE_CHECK_APPROX(model.nodes()[0].localTransform.scale, math::vec3(2.0f));
        CHECK(model.nodes()[1].name == "cube");
        CHECK(model.nodes()[1].parent == 0);
        CHECK(model.nodes()[1].mesh == 0);
        CHECK(model.nodes()[1].materials[0] == 0);
        CHECK(model.nodes()[1].materials[1] == INVALID_INDEX);
        CHECK(model.nodes()[2].name == "lamp");
        CHECK(model.nodes()[2].parent == 0);
        CHECK(model.nodes()[2].hasLight);
        CHECK(model.nodes()[2].lightData.type == light_type::SPOT);
        CONJURE_CHECK_APPROX(model.nodes()[2].lightData.colour, math::vec3(1.0f, 0.5f, 0.25f));
        CHECK(model.nodes()[2].lightData.intensity == doctest::Approx(40.0f));
        CHECK(model.nodes()[2].lightData.range == doctest::Approx(12.0f));
        CHECK(model.nodes()[2].lightData.innerConeRadians == doctest::Approx(0.2f));
        CHECK(model.nodes()[2].lightData.outerConeRadians == doctest::Approx(0.5f));
        CHECK(model.nodes()[3].name == "pane");
        CHECK(model.nodes()[3].mesh == 1);
        CHECK(model.nodes()[3].materials[0] == 1);
        CHECK(model.root_nodes() == std::vector<u32>{0, 3});
        CHECK(result.warnings.empty());
    }

    TEST_CASE("gltf_importer - options control the lights and the root scale") {
        gltf_test_builder builder = scene_builder();
        gltf_import_options options = {};
        options.importLights = false;
        options.scale = 0.5f;
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(builder.build_embedded()), options);
        CHECK_FALSE(result.model.nodes()[2].hasLight);
        CONJURE_CHECK_APPROX(result.model.nodes()[0].localTransform.position, math::vec3(0.5f, 1.0f, 1.5f));
        CONJURE_CHECK_APPROX(result.model.nodes()[0].localTransform.scale, math::vec3(1.0f));
        // children unscaled
        CONJURE_CHECK_APPROX(result.model.nodes()[1].localTransform.position, math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(result.warnings.empty());
    }

    TEST_CASE("regression - F051 later primitives reuse the authored material without moving the first eight slots") {
        gltf_test_builder builder = {};
        // Equal names and properties still leave three distinct materials that a user can edit separately.
        std::array<u32, 3> materials = {};
        for (u32 &material : materials) {
            material = builder.add_material(material_input{});
        }
        const u32 mesh = add_placed_mesh(builder, turned_uv_quad("stairs", materials[0]));
        constexpr std::array<u32, 12> EXPECTED_SLOTS = {0, 1, 2, 3, 4, 5, 6, 7, 2, 0, 7, 2};
        for (usize part = 1; part < EXPECTED_SLOTS.size(); ++part) {
            builder.add_primitive(mesh, turned_uv_quad("step", materials[part % materials.size()]));
        }
        const gltf_import_result result = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        REQUIRE(result.meshes.size() == 1);
        REQUIRE(result.model.nodes().size() == 1);
        const auto parts = result.meshes[0].submeshes();
        const auto &slots = result.model.nodes()[0].materials;
        REQUIRE(parts.size() == EXPECTED_SLOTS.size());
        for (usize part = 0; part < parts.size(); ++part) {
            CAPTURE(part);
            const u32 slot = parts[part].materialSlot;
            CHECK(slot == EXPECTED_SLOTS[part]);
            REQUIRE(slot < slots.size());
            CHECK(slots[slot] == materials[part % materials.size()]);
        }
        CHECK(result.warnings.empty());
    }

    TEST_CASE("regression - F051 a later bare primitive uses the first bare slot when the last one is painted") {
        gltf_test_builder builder = {};
        const u32 paint = builder.add_material(material_input{});
        const u32 mesh = add_placed_mesh(builder, turned_uv_quad("frame", paint));
        for (u32 part = 1; part < MAX_MATERIAL_SLOTS; ++part) {
            const bool bare = part == 1 || part == 3;
            builder.add_primitive(mesh, bare ? turned_uv_quad("bare") : turned_uv_quad("rail", paint));
        }
        builder.add_primitive(mesh, turned_uv_quad("extra"));
        const gltf_import_result result = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        REQUIRE(result.meshes.size() == 1);
        REQUIRE(result.model.nodes().size() == 1);
        REQUIRE(result.meshes[0].submeshes().size() == MAX_MATERIAL_SLOTS + 1);
        CHECK(result.meshes[0].submeshes().back().materialSlot == 1);
        CHECK(result.model.nodes()[0].materials[1] == INVALID_INDEX);
        CHECK(result.model.nodes()[0].materials.back() == paint);
        CHECK(result.warnings.empty());
    }

    TEST_CASE("regression - #373 an unmatched ninth material keeps the whole mesh and draws on a child") {
        gltf_test_builder builder = {};
        std::array<u32, MAX_MATERIAL_SLOTS + 1> materials = {};
        for (usize index = 0; index < materials.size(); ++index) {
            material_input finish = {};
            finish.name = "finish_" + std::to_string(index);
            materials[index] = builder.add_material(finish);
        }
        const u32 mesh = add_placed_mesh(builder, turned_uv_quad("facade", materials[0]));
        for (usize part = 1; part < materials.size(); ++part) {
            builder.add_primitive(mesh, turned_uv_quad("panel", materials[part]));
        }
        builder.add_primitive(mesh, turned_uv_quad("trim", materials.back()));
        const gltf_import_result result = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        REQUIRE(result.meshes.size() == 3);
        REQUIRE(result.model.nodes().size() == 2);
        const auto parts = result.meshes[0].submeshes();
        REQUIRE(parts.size() == MAX_MATERIAL_SLOTS + 2);
        CHECK(parts[MAX_MATERIAL_SLOTS].materialSlot == MAX_MATERIAL_SLOTS - 1);
        CHECK(parts.back().materialSlot == MAX_MATERIAL_SLOTS - 1);
        CHECK(result.model.nodes()[0].materials.back() == materials[MAX_MATERIAL_SLOTS - 1]);
        CHECK(result.model.nodes()[0].mesh == 1);
        CHECK(result.meshes[1].submeshes().size() == MAX_MATERIAL_SLOTS);
        const model_node &child = result.model.nodes()[1];
        CHECK(child.parent == 0);
        CHECK(child.mesh == 2);
        CHECK(child.materials[0] == materials.back());
        CHECK(child.materials[1] == INVALID_INDEX);
        REQUIRE(result.meshes[2].submeshes().size() == 2);
        CHECK(result.meshes[2].submeshes()[0].materialSlot == 0);
        CHECK(result.meshes[2].submeshes()[1].materialSlot == 0);
        CHECK(result.warnings.empty());
    }

    TEST_CASE("regression - #373 at most 32 parts are made and a larger mesh keeps the F051 warning") {
        const gltf_import_result full = import_or_fail(gltf_importer(), bytes_of(facade_builder(256).build_embedded()));
        REQUIRE(full.meshes.size() == 33);
        CHECK(full.model.nodes().size() == 32);
        CHECK(full.warnings.empty());
        const auto bytes = bytes_of(facade_builder(257).build_embedded());
        const gltf_import_result result = import_or_fail(gltf_importer(), bytes);
        REQUIRE(result.meshes.size() == 1);
        REQUIRE(result.model.nodes().size() == 1);
        CHECK(result.model.nodes()[0].mesh == 0);
        REQUIRE(result.meshes[0].submeshes().size() == 257);
        CHECK(result.meshes[0].submeshes().back().materialSlot == MAX_MATERIAL_SLOTS - 1);
        CHECK(result.warnings.size() == 1);
        CHECK(import_warning_count(result, "facade") == 1);
        CHECK(import_warning_count(result, "part 9") == 1);
        CHECK(import_warning_count(result, "Materials [7]") == 1);
        CHECK(import_warning_count(result, "finish_7") == 1);
        CHECK(import_warning_count(result, "finish_8") == 1);
        CHECK(import_warning_count(result, "split") + import_warning_count(result, "reorder") > 0);
    }

    TEST_CASE("regression - #373 past the part limit normal-map warnings still follow the last slot") {
        gltf_test_builder builder = {};
        const u32 bricks = add_normal_mapped_material(builder, "bricks");
        const u32 tiles = add_normal_mapped_material(builder, "tiles");
        bool bare = false;
        SUBCASE("a default slot hides a normal map") {
            bare = true;
        }
        SUBCASE("a painted slot supplies its own normal map") {
            bare = false;
        }
        const u32 strip = add_placed_mesh(builder, turned_uv_quad("strip"));
        for (u32 index = 1; index < MAX_MATERIAL_SLOTS; ++index) {
            mesh_input quad = turned_uv_quad("panel");
            if (!bare && index + 1 == MAX_MATERIAL_SLOTS) {
                quad.material = bricks;
                quad.tangents.assign(4, QUAD_FILE_TANGENT);
            }
            builder.add_primitive(strip, std::move(quad));
        }
        builder.add_primitive(strip, turned_uv_quad("extra", bare ? bricks : tiles));
        for (u32 index = 0; index < 248; ++index) {
            builder.add_primitive(strip, turned_uv_quad("more", builder.add_material({})));
        }
        const auto bytes = bytes_of(builder.build_embedded());
        const auto plain = import_or_fail(gltf_importer(), bytes, without_generated_tangents());
        REQUIRE(plain.meshes.size() == 1);
        REQUIRE(plain.model.nodes().size() == 1);
        if (bare) {
            REQUIRE(plain.warnings.size() == 1);
            CHECK(import_warning_count(plain, "part 9 uses 'bricks'") == 1);
            CHECK(import_warning_count(plain, "the default material from Materials [7]") == 1);
            CHECK(import_warning_count(plain, "normal texture") == 0);
        } else {
            REQUIRE(plain.warnings.size() == 2);
            CHECK(import_warning_count(plain, "part 9 uses 'tiles'") == 1);
            CHECK(import_warning_count(plain, "the normal texture of material 'bricks' will not shade") == 1);
            CHECK(import_warning_count(plain, "tiles") == 1);
        }
    }

    TEST_CASE("regression - #373 part one keeps late matches and a bare primitive gets its own slot") {
        gltf_test_builder builder = facade_builder(8);
        const auto eight = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        REQUIRE(eight.meshes.size() == 1);
        REQUIRE(eight.model.nodes().size() == 1);
        CHECK(eight.model.nodes()[0].mesh == 0);
        builder.add_primitive(0, turned_uv_quad("extra"));
        builder.add_primitive(0, turned_uv_quad("trim", 3));
        builder.add_primitive(0, turned_uv_quad("more", builder.add_material(material_input{})));
        builder.add_primitive(0, turned_uv_quad("bare"));
        const auto result = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        REQUIRE(result.meshes.size() == 3);
        REQUIRE(result.model.nodes().size() == 2);
        REQUIRE(result.meshes[1].submeshes().size() == 9);
        CHECK(result.meshes[1].submeshes().back().materialSlot == 3);
        CHECK(result.model.nodes()[0].materials == eight.model.nodes()[0].materials);
        REQUIRE(result.meshes[2].submeshes().size() == 3);
        CHECK(result.meshes[2].submeshes()[0].materialSlot == 0);
        CHECK(result.meshes[2].submeshes()[1].materialSlot == 1);
        CHECK(result.meshes[2].submeshes()[2].materialSlot == 0);
        CHECK(result.model.nodes()[1].materials[0] == INVALID_INDEX);
        CHECK(result.model.nodes()[1].materials[1] == 8);
        CHECK(result.warnings.empty());
    }

    TEST_CASE("regression - #373 two nodes reuse three parts with every triangle and all 20 materials") {
        gltf_test_builder builder = facade_builder(20);
        node_input second = {};
        second.name = "copy";
        second.mesh = 0;
        second.light = builder.add_light(light_input{});
        second.translation = math::vec3(7.0f);
        builder.add_node(second);
        add_placed_mesh(builder, turned_uv_quad("next", 0));
        const auto result = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        CHECK(result.warnings.empty());
        REQUIRE(result.meshes.size() == 5);
        REQUIRE(result.model.nodes().size() == 7);
        const auto nodes = result.model.nodes();
        CHECK(nodes[0].mesh == 2);
        CHECK(nodes[1].mesh == 2);
        CHECK(nodes[1].hasLight);
        CHECK(nodes[2].mesh == 1);
        CHECK(result.meshes[1].name() == "next");
        CHECK(nodes[3].name == "facade part 2");
        CHECK(nodes[6].name == "copy part 3");
        for (u32 index = 3; index < 7; ++index) {
            const model_node &child = nodes[index];
            CHECK(child.parent == (index - 3) / 2);
            CHECK(child.mesh == 3 + (index - 3) % 2);
            CHECK_FALSE(child.hasLight);
            CHECK_FALSE(child.hasCamera);
            CONJURE_CHECK_APPROX(child.localTransform.position, math::vec3(0.0f));
            CONJURE_CHECK_APPROX(child.localTransform.scale, math::vec3(1.0f));
        }
        const mesh_asset &whole = result.meshes[0];
        REQUIRE(whole.triangle_count() == 40);
        REQUIRE(whole.vertex_count() == 80);
        u32 first = 0;
        for (u32 part = 0; part < 3; ++part) {
            const auto &mesh = result.meshes[2 + part];
            const u32 count = part == 2 ? 4u : 8u;
            REQUIRE(mesh.vertex_count() == 4 * count);
            REQUIRE(mesh.triangle_count() == 2 * count);
            REQUIRE(mesh.submeshes().size() == count);
            CHECK(mesh.bounds().min.x == doctest::Approx(3.0f * static_cast<f32>(first) - 1.0f));
            CHECK(mesh.bounds().max.x == doctest::Approx(3.0f * static_cast<f32>(first + count - 1) + 1.0f));
            for (u32 slot = 0; slot < count; ++slot) {
                CHECK(mesh.submeshes()[slot].materialSlot == slot);
                CHECK(nodes[part == 0 ? 0 : part + 2].materials[slot] == first + slot);
                CHECK(nodes[part == 0 ? 1 : part + 4].materials[slot] == first + slot);
            }
            for (u32 index = 0; index < mesh.index_count(); ++index) {
                const u32 vertex = mesh.streams().indices[index];
                REQUIRE(vertex < mesh.vertex_count());
                const u32 source = whole.streams().indices[6 * first + index];
                REQUIRE(source < whole.vertex_count());
                CHECK(source == 4 * first + vertex);
                CONJURE_CHECK_APPROX(mesh.streams().positions[vertex], whole.streams().positions[source]);
                CHECK(mesh.streams().attributes[vertex] == whole.streams().attributes[source]);
            }
            first += count;
        }
        CHECK(first == 20);
    }

    TEST_CASE("regression - #373 each split mesh keeps its own children, slots and part paths") {
        auto builder = facade_builder(9);
        const u32 strip = add_placed_mesh(builder, turned_uv_quad("strip", 0));
        for (u32 index = 1; index < 9; ++index) {
            builder.add_primitive(strip, turned_uv_quad("panel", 0));
        }
        auto extra = turned_uv_quad("trim", 1);
        extra.normals.clear();
        builder.add_primitive(strip, std::move(extra));
        const auto result = import_or_fail(gltf_importer(), bytes_of(builder.build_embedded()));
        REQUIRE(result.meshes.size() == 6);
        REQUIRE(result.meshSubPaths.size() == result.meshes.size());
        REQUIRE(result.model.nodes().size() == 4);
        const auto nodes = result.model.nodes();
        for (u32 mesh = 0; mesh < 2; ++mesh) {
            const u32 first = 2 + mesh * 2;
            CHECK(result.meshSubPaths[mesh] == std::format("mesh/{}", mesh));
            CHECK(result.meshSubPaths[first] == std::format("mesh/{}/part/1", mesh));
            CHECK(result.meshSubPaths[first + 1] == std::format("mesh/{}/part/2", mesh));
            CHECK(nodes[mesh].mesh == first);
            CHECK(nodes[mesh + 2].parent == mesh);
            CHECK(nodes[mesh + 2].mesh == first + 1);
        }
        CHECK(nodes[2].materials.front() == 8);
        CHECK(nodes[3].materials.front() == 1);
        const auto slots = result.meshes[4].submeshes();
        REQUIRE(slots.size() == 9);
        for (u32 index = 0; index < MAX_MATERIAL_SLOTS; ++index) {
            CHECK(slots[index].materialSlot == index);
        }
        CHECK(slots.back().materialSlot == MAX_MATERIAL_SLOTS - 1);
        // Missing normals on the last primitive force flat normals across both parts of this mesh.
        CHECK(result.meshes[4].vertex_count() == 9 * 6);
        CHECK(result.meshes[5].vertex_count() == 6);
        CHECK(result.warnings.empty());
    }

    TEST_CASE("regression - #373 whole and split mesh blobs load at the 4096-byte name limit") {
        constexpr usize LIMIT = 4096;
        constexpr usize SUFFIX = std::string_view(" part 1").size();
        for (const usize length : {LIMIT - SUFFIX, LIMIT - SUFFIX + 1, LIMIT}) {
            CAPTURE(length);
            const std::string name(length, 'm');
            gltf_test_builder builder = {};
            node_input node = {};
            // Model node names live in JSON. Keep the complete UTF-8 name even as the suffix passes 4096.
            node.name = length == LIMIT ? "Rig" : std::string(LIMIT - 8, 'n') + "\xe2\x82\xac" "abcde";
            node.mesh = builder.add_mesh(turned_uv_quad(name, builder.add_material({})));
            for (u32 index = 1; index < 9; ++index) {
                builder.add_primitive(*node.mesh, turned_uv_quad("trim", builder.add_material({})));
            }
            builder.add_node(node);
            const auto bytes = bytes_of(builder.build_embedded());
            core::vfs::memory_file_system files = {};
            assets::sub_asset_table ids = {};
            assets::import_context context(
              files, "assets://rig.gltf", "assets/rig.gltf", bytes, {}, "windows",
              renderer_support::test_asset_id(20), ids, {}
            );
            const auto output = gltf_asset_importer().import(context);
            CONJURE_REQUIRE_OK(output);
            REQUIRE_FALSE(output->assets.empty());
            const auto model = model_asset::parse_blob(output->assets.front().payload);
            CONJURE_REQUIRE_OK(model);
            REQUIRE(model->nodes().size() == 2);
            CHECK(model->nodes()[0].name == node.name);
            CHECK(model->nodes()[1].name == node.name + " part 2");
            REQUIRE(model->meshes().size() == 3);
            const std::string prefix = length + SUFFIX > LIMIT ? "mesh_0" : name;
            for (u32 part = 0; part < 3; ++part) {
                CAPTURE(part);
                const std::string path = part == 0 ? "mesh/0" : std::format("mesh/0/part/{}", part);
                const auto asset = std::ranges::find(output->assets, path, &assets::imported_asset::subPath);
                REQUIRE(asset != output->assets.end());
                CHECK(model->meshes()[part] == ids.id_for(path));
                const auto mesh = mesh_asset::parse_blob(asset->payload);
                CONJURE_REQUIRE_OK(mesh);
                const std::string expected = part == 0 ? name : std::format("{} part {}", prefix, part);
                CHECK(mesh->name() == expected);
                CHECK(asset->displayName == expected);
            }
        }
    }

    TEST_CASE("regression - #373 part ids follow the mesh and part number through larger and smaller exports") {
        core::vfs::memory_file_system files = {};
        assets::sub_asset_table ids = {};
        const auto cook = [&](u32 count) {
            const auto bytes = bytes_of(facade_builder(count).build_embedded());
            assets::import_context context(
              files, "assets://facade.gltf", "assets/facade.gltf", bytes, {}, "windows",
              renderer_support::test_asset_id(20), ids, {}
            );
            auto output = gltf_asset_importer().import(context);
            CONJURE_REQUIRE_OK(output);
            return std::move(output).value();
        };
        const auto initial = cook(16);
        const auto larger = cook(17);
        const auto smaller = cook(8);
        const auto modelOf = [](const assets::import_output &output) {
            REQUIRE_FALSE(output.assets.empty());
            auto model = model_asset::parse_blob(output.assets.front().payload);
            CONJURE_REQUIRE_OK(model);
            return std::move(model).value();
        };
        const auto before = modelOf(initial);
        const auto after = modelOf(larger);
        const auto last = modelOf(smaller);
        REQUIRE(before.meshes().size() == 3);
        REQUIRE(after.meshes().size() == 4);
        REQUIRE(last.meshes().size() == 1);
        CHECK(before.meshes()[0] == ids.id_for("mesh/0"));
        CHECK(before.meshes()[1] == ids.id_for("mesh/0/part/1"));
        CHECK(before.meshes()[2] == ids.id_for("mesh/0/part/2"));
        CHECK(after.meshes()[3] == ids.id_for("mesh/0/part/3"));
        for (usize index = 0; index < before.meshes().size(); ++index) {
            CHECK(after.meshes()[index] == before.meshes()[index]);
        }
        CHECK(last.meshes()[0] == before.meshes()[0]);
        REQUIRE(last.nodes().size() == 1);
        CHECK(last.nodes()[0].mesh == 0);
        REQUIRE(last.materials().size() == 8);
        REQUIRE(before.materials().size() == 16);
        REQUIRE(after.materials().size() == 17);
        for (usize index = 0; index < before.materials().size(); ++index) {
            CHECK(after.materials()[index] == before.materials()[index]);
            if (index < last.materials().size()) {
                CHECK(last.materials()[index] == before.materials()[index]);
            }
        }
        const auto &dependencies = smaller.assets.front().dependencies;
        CHECK(std::ranges::find(dependencies, before.meshes()[2]) == dependencies.end());
        for (const auto &asset : smaller.assets) {
            CHECK_FALSE(asset.subPath.starts_with("mesh/0/part/"));
        }
    }

    TEST_CASE("regression - F051 the tangent warning follows a later primitive back to its matching material") {
        gltf_test_builder builder = {};
        const u32 bricks = add_normal_mapped_material(builder, "bricks");
        mesh_input first = turned_uv_quad("tower", bricks);
        first.tangents.assign(4, QUAD_FILE_TANGENT);
        const u32 mesh = add_placed_mesh(builder, first);
        mesh_input bare = turned_uv_quad("window");
        bare.tangents.assign(4, QUAD_FILE_TANGENT);
        for (u32 part = 1; part < MAX_MATERIAL_SLOTS; ++part) {
            builder.add_primitive(mesh, bare);
        }
        builder.add_primitive(mesh, turned_uv_quad("wall", bricks));
        const gltf_import_result result = import_or_fail(
          gltf_importer(),
          bytes_of(builder.build_embedded()),
          without_generated_tangents()
        );
        REQUIRE(result.meshes.size() == 1);
        REQUIRE(result.meshes[0].submeshes().size() == MAX_MATERIAL_SLOTS + 1);
        CHECK(result.meshes[0].submeshes().back().materialSlot == 0);
        CHECK(result.warnings.size() == 1);
        CHECK(import_warning_count(result, "the normal texture of material 'bricks' will not shade") == 1);
    }

    TEST_CASE("regression - code sweep F391 generateTangents false builds tangents from the normal alone") {
        // The option was read from the settings and written back to them, but the importer generated the
        // tangents from the UVs whatever it said and only appended a warning to every import.
        CHECK(GLTF_IMPORTER_VERSION == 6);   // embedded colour textures now have alpha-weighted mips
        gltf_test_builder builder = {};
        add_placed_mesh(builder, turned_uv_quad("plate"));
        const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
        const gltf_importer importer = {};
        const gltf_import_result textured = import_or_fail(importer, bytes);
        const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
        REQUIRE(textured.meshes.size() == 1);
        REQUIRE(plain.meshes.size() == 1);
        const mesh_streams &fromUvs = textured.meshes[0].streams();
        const mesh_streams &fromNormal = plain.meshes[0].streams();
        REQUIRE(fromUvs.attributes.size() == 4);
        REQUIRE(fromNormal.attributes.size() == 4);
        CHECK(tangents_are(textured.meshes[0], 0, 4, QUAD_UV_TANGENT));
        CHECK(tangents_are(plain.meshes[0], 0, 4, QUAD_NORMAL_TANGENT));
        // Nothing but the tangent and its handedness differs.
        for (usize vertex = 0; vertex < fromNormal.attributes.size(); ++vertex) {
            CAPTURE(vertex);
            CONJURE_CHECK_APPROX(
              renderer_support::unpacked_normal(fromNormal.attributes[vertex]),
              math::vec3(0.0f, 0.0f, 1.0f)
            );
            CONJURE_CHECK_APPROX(fromNormal.attributes[vertex].uv0, fromUvs.attributes[vertex].uv0);
            CHECK(fromNormal.attributes[vertex].colour == fromUvs.attributes[vertex].colour);
        }
        CHECK(fromNormal.positions == fromUvs.positions);
        CHECK(fromNormal.indices == fromUvs.indices);
        CHECK(std::ranges::equal(plain.meshes[0].submeshes(), textured.meshes[0].submeshes()));
        CHECK(plain.model == textured.model);
        // No material of the mesh has a normal texture: neither import has anything to say, and the old
        // line that every import with the option off carried is gone.
        CHECK(textured.warnings.empty());
        CHECK(plain.warnings.empty());
    }

    TEST_CASE("gltf_importer - generateTangents false warns for a mesh whose lit material has a normal texture") {
        const gltf_importer importer = {};
        gltf_test_builder builder = {};

        SUBCASE("one warning names the mesh and the material, and only with the option off") {
            const u32 bricks = add_normal_mapped_material(builder, "bricks");
            add_placed_mesh(builder, turned_uv_quad("wall", bricks));
            const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
            const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
            REQUIRE(plain.warnings.size() == 1);
            CHECK(import_warning_count(plain, "mesh 'wall': generateTangents is false and it has no TANGENT") == 1);
            CHECK(import_warning_count(plain, "the normal texture of material 'bricks' will not shade correctly") == 1);
            CHECK(tangents_are(plain.meshes[0], 0, 4, QUAD_NORMAL_TANGENT));
            const gltf_import_result textured = import_or_fail(importer, bytes);
            CHECK(textured.warnings.empty());
            CHECK(tangents_are(textured.meshes[0], 0, 4, QUAD_UV_TANGENT));
        }
        SUBCASE("no material, no normal texture and an unlit material do not warn") {
            material_input flat = {};
            flat.name = "flat";
            flat.baseColourTexture = builder.add_solid_texture(2, 2, 10, 20, 30);
            const u32 flatIndex = builder.add_material(flat);
            const u32 unlit = add_normal_mapped_material(builder, "sign", true);
            add_placed_mesh(builder, turned_uv_quad("bare"));
            add_placed_mesh(builder, turned_uv_quad("painted", flatIndex));
            add_placed_mesh(builder, turned_uv_quad("glowing", unlit));
            const gltf_import_result plain = import_or_fail(
              importer,
              bytes_of(builder.build_embedded()),
              without_generated_tangents()
            );
            REQUIRE(plain.meshes.size() == 3);
            for (const mesh_asset &mesh : plain.meshes) {
                CAPTURE(mesh.name());
                CHECK(tangents_are(mesh, 0, 4, QUAD_NORMAL_TANGENT));
            }
            CHECK(plain.warnings.empty());
        }
        SUBCASE("a mesh that brings TANGENT keeps it under either value and does not warn") {
            const u32 bricks = add_normal_mapped_material(builder, "bricks");
            mesh_input authored = turned_uv_quad("wall", bricks);
            authored.tangents.assign(4, QUAD_FILE_TANGENT);
            add_placed_mesh(builder, authored);
            const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
            const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
            const gltf_import_result textured = import_or_fail(importer, bytes);
            REQUIRE(plain.meshes.size() == 1);
            CHECK(tangents_are(plain.meshes[0], 0, 4, QUAD_FILE_TANGENT));
            CHECK(plain.meshes[0] == textured.meshes[0]);
            CHECK(plain.warnings.empty());
            CHECK(textured.warnings.empty());
        }
        SUBCASE("a mesh with several primitives gets one warning that names each material once") {
            const u32 bricks = add_normal_mapped_material(builder, "bricks");
            const u32 tiles = add_normal_mapped_material(builder, "tiles");
            const u32 house = add_placed_mesh(builder, turned_uv_quad("house", bricks));
            builder.add_primitive(house, turned_uv_quad("roof", tiles));
            builder.add_primitive(house, turned_uv_quad("back", bricks));
            const gltf_import_result plain = import_or_fail(
              importer,
              bytes_of(builder.build_embedded()),
              without_generated_tangents()
            );
            REQUIRE(plain.meshes.size() == 1);
            CHECK(plain.meshes[0].submeshes().size() == 3);
            CHECK(tangents_are(plain.meshes[0], 0, 12, QUAD_NORMAL_TANGENT));
            REQUIRE(plain.warnings.size() == 1);
            CHECK(import_warning_count(plain, "mesh 'house'") == 1);
            CHECK(import_warning_count(plain, "the normal texture of materials 'bricks', 'tiles' will not") == 1);
        }
        SUBCASE("an unmatched primitive draws its normal map on the new part and warns about its tangents") {
            const u32 bricks = add_normal_mapped_material(builder, "bricks");
            const u32 strip = add_placed_mesh(builder, turned_uv_quad("strip"));
            for (u32 primitive = 1; primitive < MAX_MATERIAL_SLOTS; ++primitive) {
                builder.add_primitive(strip, turned_uv_quad("part"));
            }
            builder.add_primitive(strip, turned_uv_quad("extra", bricks));
            const gltf_import_result plain = import_or_fail(
              importer,
              bytes_of(builder.build_embedded()),
              without_generated_tangents()
            );
            REQUIRE(plain.meshes.size() == 3);
            REQUIRE(plain.meshes[0].submeshes().size() == MAX_MATERIAL_SLOTS + 1);
            CHECK(plain.meshes[0].submeshes()[MAX_MATERIAL_SLOTS].materialSlot == MAX_MATERIAL_SLOTS - 1);
            REQUIRE(plain.model.nodes().size() == 2);
            CHECK(plain.model.nodes()[0].materials[MAX_MATERIAL_SLOTS - 1] == INVALID_INDEX);
            CHECK(plain.model.nodes()[1].materials[0] == bricks);
            REQUIRE(plain.warnings.size() == 1);
            CHECK(import_warning_count(plain, "the normal texture of material 'bricks' will not shade") == 1);
        }
        SUBCASE("a mesh without TEXCOORD_0 has the same tangents under either value, the warning follows the option") {
            const u32 bricks = add_normal_mapped_material(builder, "bricks");
            mesh_input unmapped = turned_uv_quad("wall", bricks);
            unmapped.uv0.clear();
            add_placed_mesh(builder, unmapped);
            const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
            const gltf_import_result textured = import_or_fail(importer, bytes);
            const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
            REQUIRE(plain.meshes.size() == 1);
            CHECK(tangents_are(plain.meshes[0], 0, 4, QUAD_NORMAL_TANGENT));
            CHECK(plain.meshes[0] == textured.meshes[0]);
            // The warning is about the option: with it on, a mesh the UVs give nothing for is not reported.
            CHECK(textured.warnings.empty());
            CHECK(plain.warnings.size() == 1);
        }
    }

    TEST_CASE("gltf_importer - with generateTangents off a primitive keeps its TANGENT when others have none") {
        // Tangents used to be decided for a whole mesh: one primitive without TANGENT made the importer
        // drop the tangents the file gave the others. With generateTangents off those would then come
        // from the normal alone, which the normal maps drawn on them cannot use. The default keeps that
        // whole-mesh rule: such a mesh has all of its tangents generated from the UVs.
        const gltf_importer importer = {};
        gltf_test_builder builder = {};
        const u32 bricks = add_normal_mapped_material(builder, "bricks");
        const u32 tiles = add_normal_mapped_material(builder, "tiles");
        mesh_input authored = turned_uv_quad("house", bricks);
        authored.tangents.assign(4, QUAD_FILE_TANGENT);

        SUBCASE("the other primitives get theirs from the normal, and only their materials are reported") {
            const u32 house = add_placed_mesh(builder, authored);
            builder.add_primitive(house, turned_uv_quad("roof", tiles));
            builder.add_primitive(house, authored);
            const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
            // The default does not keep the file's tangents of a mixed mesh (F391 decided the option off).
            const gltf_import_result textured = import_or_fail(importer, bytes);
            REQUIRE(textured.meshes.size() == 1);
            CHECK(tangents_are(textured.meshes[0], 0, 12, QUAD_UV_TANGENT));
            CHECK(textured.warnings.empty());

            const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
            REQUIRE(plain.meshes.size() == 1);
            CHECK(tangents_are(plain.meshes[0], 0, 4, QUAD_FILE_TANGENT));
            CHECK(tangents_are(plain.meshes[0], 4, 4, QUAD_NORMAL_TANGENT));
            CHECK(tangents_are(plain.meshes[0], 8, 4, QUAD_FILE_TANGENT));
            CHECK(plain.model == textured.model);
            // The material of the primitives that kept their tangents shades as authored: not named.
            REQUIRE(plain.warnings.size() == 1);
            CHECK(
              import_warning_count(
                plain,
                "mesh 'house': generateTangents is false and only some of its primitives have a usable TANGENT, "
                "so the tangents of the others are built from the normal alone"
              ) == 1
            );
            CHECK(
              import_warning_count(
                plain,
                "the normal texture of material 'tiles' will not shade correctly on those primitives"
              ) == 1
            );
            CHECK(import_warning_count(plain, "bricks") == 0);
        }
        SUBCASE("nothing is reported when no primitive without TANGENT draws a normal map") {
            const u32 house = add_placed_mesh(builder, authored);
            builder.add_primitive(house, turned_uv_quad("roof"));
            const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
            const gltf_import_result textured = import_or_fail(importer, bytes);
            const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
            REQUIRE(textured.meshes.size() == 1);
            REQUIRE(plain.meshes.size() == 1);
            CHECK(tangents_are(textured.meshes[0], 0, 8, QUAD_UV_TANGENT));
            CHECK(tangents_are(plain.meshes[0], 0, 4, QUAD_FILE_TANGENT));
            CHECK(tangents_are(plain.meshes[0], 4, 4, QUAD_NORMAL_TANGENT));
            CHECK(textured.warnings.empty());
            CHECK(plain.warnings.empty());
        }
        SUBCASE("a primitive on the next part is reported with its own material") {
            // Every primitive up to the owner of the last slot brings TANGENT. The one after it does not.
            mesh_input part = turned_uv_quad("strip");
            part.tangents.assign(4, QUAD_FILE_TANGENT);
            const u32 strip = add_placed_mesh(builder, part);
            for (u32 primitive = 1; primitive + 1 < MAX_MATERIAL_SLOTS; ++primitive) {
                builder.add_primitive(strip, part);
            }
            builder.add_primitive(strip, authored);
            builder.add_primitive(strip, turned_uv_quad("extra", tiles));
            const gltf_import_result plain = import_or_fail(
              importer,
              bytes_of(builder.build_embedded()),
              without_generated_tangents()
            );
            REQUIRE(plain.meshes.size() == 3);
            REQUIRE(plain.meshes[0].submeshes().size() == MAX_MATERIAL_SLOTS + 1);
            CHECK(tangents_are(plain.meshes[0], 0, 4 * MAX_MATERIAL_SLOTS, QUAD_FILE_TANGENT));
            CHECK(tangents_are(plain.meshes[0], 4 * MAX_MATERIAL_SLOTS, 4, QUAD_NORMAL_TANGENT));
            CHECK(tangents_are(plain.meshes[2], 0, 4, QUAD_NORMAL_TANGENT));
            REQUIRE(plain.warnings.size() == 1);
            CHECK(import_warning_count(plain, "the normal texture of material 'tiles' will not shade") == 1);
            CHECK(import_warning_count(plain, "tiles") == 1);
        }
        SUBCASE("a mesh whose normals are generated keeps none of the file's tangents") {
            // The roof has no NORMAL, so the normals of the whole mesh are generated per face, and the
            // tangents the file gave the wall, which belong to normals that are not used, go with them.
            mesh_input roof = turned_uv_quad("roof", tiles);
            roof.normals.clear();
            const u32 house = add_placed_mesh(builder, authored);
            builder.add_primitive(house, roof);
            const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
            const gltf_import_result textured = import_or_fail(importer, bytes);
            REQUIRE(textured.meshes.size() == 1);
            REQUIRE(textured.meshes[0].vertex_count() == 12);   // one vertex per triangle corner
            CHECK(tangents_are(textured.meshes[0], 0, 12, QUAD_UV_TANGENT));
            CHECK(import_warning_count(textured, "TANGENT") == 0);

            const gltf_import_result plain = import_or_fail(importer, bytes, without_generated_tangents());
            REQUIRE(plain.meshes.size() == 1);
            REQUIRE(plain.meshes[0].vertex_count() == 12);
            CHECK(tangents_are(plain.meshes[0], 0, 12, QUAD_NORMAL_TANGENT));
            CHECK(import_warning_count(plain, "TANGENT") == 1);
            CHECK(
              import_warning_count(
                plain,
                "only some of its primitives have a usable TANGENT and its normals are generated, so the file's "
                "tangents are not used and all of them are built from the normal alone"
              ) == 1
            );
            CHECK(import_warning_count(plain, "materials 'bricks', 'tiles' will not shade correctly") == 1);
            CHECK(import_warning_count(plain, "on those primitives") == 0);
        }
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F392 a light without a range gets one from its intensity and wrapT warns"
    ) {
        // KHR_lights_punctual leaves a point or spot light's range undefined (infinite); the importer kept
        // light's default 10 m. It now uses the distance at which intensity / d^2 falls to
        // GLTF_LIGHT_RANGE_CUTOFF, clamped, and warns. texture_asset holds one wrap mode: wrapS is used,
        // and a sampler whose wrapT differs is warned about.
        CHECK(GLTF_IMPORTER_VERSION >= 2);   // imported models change
        const std::string document = embedded_document(
          TRIANGLE_POSITIONS,
          std::string(R"("bufferViews": [{"buffer": 0, "byteLength": 36}], )") +
            R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}], )" +
            R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], )" +
            R"("samplers": [{"wrapS": 33071, "wrapT": 10497}, {"wrapS": 33648, "wrapT": 33648}], )" +
            R"("extensionsUsed": ["KHR_lights_punctual"], "extensions": {"KHR_lights_punctual": {"lights": [)" +
            R"({"name": "bulb", "type": "point", "intensity": 10}, {"type": "spot", "intensity": 1000000}, )" +
            R"({"type": "point", "intensity": 0}, {"type": "directional", "intensity": 3}, )" +
            R"({"type": "point", "intensity": 10, "range": 4}]}}, "nodes": [{"mesh": 0}, )" +
            R"({"extensions": {"KHR_lights_punctual": {"light": 0}}}, )" +
            R"({"extensions": {"KHR_lights_punctual": {"light": 1}}}, )" +
            R"({"extensions": {"KHR_lights_punctual": {"light": 2}}}, )" +
            R"({"extensions": {"KHR_lights_punctual": {"light": 3}}}, )" +
            R"({"extensions": {"KHR_lights_punctual": {"light": 4}}}], )" +
            R"("scenes": [{"nodes": [0, 1, 2, 3, 4, 5]}], "scene": 0)"
        );
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(document));
        const std::span<const model_node> nodes = result.model.nodes();
        REQUIRE(nodes.size() == 6);
        REQUIRE(nodes[1].hasLight);
        CHECK(nodes[1].lightData.range == doctest::Approx(std::sqrt(10.0f / GLTF_LIGHT_RANGE_CUTOFF)));
        CHECK(nodes[1].lightData.range == doctest::Approx(31.62f).epsilon(1.0e-3));
        CHECK(nodes[2].lightData.type == light_type::SPOT);
        CHECK(nodes[2].lightData.range == doctest::Approx(GLTF_MAX_LIGHT_RANGE));
        CHECK(nodes[3].lightData.range == doctest::Approx(GLTF_MIN_LIGHT_RANGE));
        CHECK(nodes[4].lightData.type == light_type::DIRECTIONAL);
        CHECK(nodes[4].lightData.range == doctest::Approx(light().range));   // directional lights ignore it
        CHECK(nodes[5].lightData.range == doctest::Approx(4.0f));
        CHECK(result.warnings.size() == 4);
        CHECK(import_warning_count(result, "has no range") == 3);
        CHECK(import_warning_count(result, "light 0 ('bulb') has no range; using 31.6 m") == 1);
        CHECK(import_warning_count(result, "sampler 0: wrapT REPEAT differs from wrapS CLAMP_TO_EDGE") == 1);
        CHECK(import_warning_count(result, "sampler 1") == 0);

        // Lights that are not imported are not warned about.
        gltf_import_options options = {};
        options.importLights = false;
        const gltf_import_result unlit = import_or_fail(importer, bytes_of(document), options);
        CHECK(import_warning_count(unlit, "has no range") == 0);
        CHECK(unlit.warnings.size() == 1);
    }

    TEST_CASE("gltf_importer - unsupported features warn and are skipped") {
        gltf_test_builder builder = scene_builder();
        builder.use_extension("KHR_materials_volume");
        builder.add_skin_and_animation();
        material_input transformed = {};
        transformed.name = "shifted";
        transformed.baseColourTexture = 0;
        transformed.textureTransform = true;
        static_cast<void>(builder.add_material(transformed));
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(builder.build_embedded()));
        CHECK(result.materials.size() == 3);
        const auto hasWarning = [&result](std::string_view fragment) {
            return std::ranges::any_of(result.warnings, [fragment](const std::string &warning) {
                return warning.find(fragment) != std::string::npos;
            });
        };
        CHECK(hasWarning("KHR_materials_volume"));
        CHECK(hasWarning("skins"));
        CHECK(hasWarning("animations"));
        CHECK(hasWarning("KHR_texture_transform"));
        CHECK(result.materials[2].desc().alphaMode == alpha_mode::SOLID);
    }

    TEST_CASE("regression - image data URIs decode completely with and without base64 padding") {
        // The decoded size is derived from the text; exporters omit the '=' padding, which used to
        // cut one or two bytes off the PNG. Three image sizes cover every length remainder.
        for (const bool padded : {true, false}) {
            for (const u32 edge : {1u, 2u, 3u}) {
                CAPTURE(padded);
                CAPTURE(edge);
                gltf_test_builder builder = {};
                const u32 texture = builder.add_solid_texture(edge, edge, 10, 20, 30);
                material_input material = {};
                material.baseColourTexture = texture;
                const u32 index = builder.add_material(material);
                builder.add_mesh(gltf_test_builder::quad(1.0f, index));
                node_input node = {};
                node.mesh = 0;
                builder.add_node(node);
                builder.use_image_data_uris(padded);
                const std::string text = builder.build_embedded();
                CHECK(text.find("data:image/png;base64,") != std::string::npos);
                const gltf_importer importer = {};
                const gltf_import_result result = import_or_fail(importer, bytes_of(text));
                REQUIRE(result.textures.size() == 1);
                CHECK(result.textures[0].width() == edge);
                CHECK(result.textures[0].height() == edge);
                CHECK(result.textures[0].pixel(0, 0) == core::rgba8{10, 20, 30, 255});
                CHECK(result.warnings.empty());
            }
        }
    }

    TEST_CASE("gltf_importer - an embedded base colour keeps a white cut-out white in its last mip") {
        core::image image(2, 1);
        image.set_pixel(0, 0, core::rgba8{255, 255, 255, 255});
        image.set_pixel(1, 0, core::rgba8{0, 0, 0, 0});
        const auto file = image.encode_png();
        CONJURE_REQUIRE_OK(file);
        gltf_test_builder builder = {};
        material_input material = {};
        material.baseColourTexture = builder.add_encoded_texture(file.value(), "image/png");
        builder.add_mesh(gltf_test_builder::quad(1.0f, builder.add_material(material)));
        node_input node = {};
        node.mesh = 0;
        builder.add_node(node);

        const auto result = import_or_fail(gltf_importer(), builder.build_glb());
        REQUIRE(result.textures.size() == 1);
        const auto &colour = result.textures.front();
        REQUIRE(colour.mip_count() == 2);
        const auto &pixel = colour.mips()[1].pixels;
        REQUIRE(pixel.size() == 4);
        CHECK(pixel[0] == std::byte{255});
        CHECK(pixel[1] == std::byte{255});
        CHECK(pixel[2] == std::byte{255});
        CHECK(pixel[3] == std::byte{128});
    }

    TEST_CASE("gltf_importer - a JPEG XL image decodes from a buffer view, a data URI and a .glb") {
        // glTF names no JPEG XL extension; the importer decodes every image by its signature, so a texture whose
        // source is a JPEG XL file imports like a PNG one, whatever its mimeType says. The base colour is sRGB
        // and the metallic-roughness texture is data (LINEAR), so the second keeps its samples as stored.
        core::image colour(3, 2);
        colour.fill(core::rgba8{220, 120, 20, 255});
        core::image data(2, 2);
        data.fill(core::rgba8{0, 77, 200, 255});
        core::result<std::vector<std::byte>> colourFile = encode_jpeg_xl(colour);
        jpeg_xl_encode_options linear = {};
        linear.colourSpace = texture_colour_space::LINEAR;
        core::result<std::vector<std::byte>> dataFile = encode_jpeg_xl(data, linear);
        CONJURE_REQUIRE_OK(colourFile);
        CONJURE_REQUIRE_OK(dataFile);

        for (const bool dataUris : {false, true}) {
            CAPTURE(dataUris);
            gltf_test_builder builder = {};
            const u32 colourTexture = builder.add_encoded_texture(colourFile.value(), "image/jxl");
            const u32 dataTexture = builder.add_encoded_texture(dataFile.value(), "image/jxl");
            material_input material = {};
            material.baseColourTexture = colourTexture;
            material.metallicRoughnessTexture = dataTexture;
            const u32 index = builder.add_material(material);
            builder.add_mesh(gltf_test_builder::quad(1.0f, index));
            node_input node = {};
            node.mesh = 0;
            builder.add_node(node);
            if (dataUris) {
                builder.use_image_data_uris(true);
            }
            const gltf_importer importer = {};
            std::vector<gltf_import_result> results = {};
            results.push_back(import_or_fail(importer, bytes_of(builder.build_embedded())));
            if (!dataUris) {
                results.push_back(import_or_fail(importer, builder.build_glb()));
            }
            for (const gltf_import_result &result : results) {
                REQUIRE(result.textures.size() == 2);
                CHECK(result.textures[0].colour_space() == texture_colour_space::SRGB);
                CHECK(result.textures[0].width() == 3);
                CHECK(result.textures[0].pixel(2, 1) == core::rgba8{220, 120, 20, 255});
                CHECK(result.textures[1].colour_space() == texture_colour_space::LINEAR);
                CHECK(result.textures[1].pixel(1, 1) == core::rgba8{0, 77, 200, 255});
                CHECK(result.warnings.empty());
            }
        }

        // The picture is optional. Keep the geometry and name JPEG XL in the warning.
        gltf_test_builder broken = {};
        const std::vector<std::byte> truncated(colourFile.value().begin(), colourFile.value().begin() + 12);
        const u32 brokenTexture = broken.add_encoded_texture(truncated, "image/jxl");
        material_input material = {};
        material.baseColourTexture = brokenTexture;
        broken.add_mesh(gltf_test_builder::quad(1.0f, broken.add_material(material)));
        node_input node = {};
        node.mesh = 0;
        broken.add_node(node);
        const gltf_importer importer = {};
        const core::result<gltf_import_result> partial =
          importer.import_bytes(bytes_of(broken.build_embedded()), gltf_import_options(), nullptr);
        CONJURE_REQUIRE_OK(partial);
        CHECK(partial->meshes.size() == 1);
        CHECK(partial->textures.empty());
        REQUIRE(partial->materialTextures.size() == 1);
        CHECK(partial->materialTextures[0][static_cast<usize>(material_texture::BASE_COLOUR)] == INVALID_INDEX);
        CHECK(partial->warnings.size() == 1);
        CHECK(import_warning_count(*partial, "JPEG XL") == 1);
    }

    TEST_CASE("regression - F390 each missing or unreadable texture warns once across all its slots") {
        const std::string text = triangle_document(
          R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":0}},)"
          R"("normalTexture":{"index":0},"occlusionTexture":{"index":1},"emissiveTexture":{"index":2}})",
          "",
          R"("textures":[{"source":0},{"name":"cloth","source":1},{"source":2}],)"
          R"("images":[{"uri":"gone.png"},{"uri":"data:image/test;base64,YWJj"},{"uri":"data:image/png,?"}],)"
        );
        gltf_import_options options = {};
        options.generateTangents = false;
        const gltf_file_reader missing = [](std::string_view) -> core::result<std::vector<std::byte>> {
            return core::make_error(core::error_code::NOT_FOUND, "missing");
        };
        const auto result = gltf_importer().import_bytes(bytes_of(text), options, missing);
        CONJURE_REQUIRE_OK(result);
        CHECK(result->meshes.size() == 1);
        CHECK(result->textures.empty());
        REQUIRE(result->materialTextures.size() == 1);
        for (const u32 index : result->materialTextures[0]) {
            CHECK(index == INVALID_INDEX);
        }
        CHECK(result->warnings.size() == 3);
        CHECK(import_warning_count(*result, "gone.png") == 1);
        CHECK(import_warning_count(*result, "missing") == 1);
        CHECK(import_warning_count(*result, "cloth") == 1);
        CHECK(import_warning_count(*result, "Texture 2") == 1);
        CHECK(import_warning_count(*result, "data:image") == 0);
        CHECK(import_warning_count(*result, "reimport") == 3);
    }

    TEST_CASE("regression - F390 a glTF texture without a source leaves the later picture usable") {
        core::image image(2, 1);
        image.fill(core::rgba8{10, 20, 30, 255});
        const auto png = image.encode_png();
        CONJURE_REQUIRE_OK(png);
        const std::string text = triangle_document(
          R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"normalTexture":{"index":1}})",
          "",
          std::string(R"("textures":[{},{"source":0}],"images":[{"uri":"data:image/png;base64,)") +
            base64_encode(png.value()) + R"("}],)"
        );
        const auto result = import_or_fail(gltf_importer(), bytes_of(text));
        REQUIRE(result.warnings.size() == 1);
        CHECK(import_warning_count(result, "Texture 0") == 1);
        REQUIRE(result.textures.size() == 1);
        CHECK(result.textures[0].colour_space() == texture_colour_space::LINEAR);
        CHECK(result.textureSubPaths == std::vector<std::string>{"texture/1"});
        REQUIRE(result.materialTextures.size() == 1);
        CHECK(result.materialTextures[0][static_cast<usize>(material_texture::BASE_COLOUR)] == INVALID_INDEX);
        CHECK(result.materialTextures[0][static_cast<usize>(material_texture::NORMAL)] == 0);
    }

    TEST_CASE("regression - F390 a glTF side image outside the model directory is still refused") {
        const std::string text = triangle_document(
          "{}", "", R"("textures":[{"source":0}],"images":[{"uri":"../outside.png"}],)"
        );
        temp_directory directory("gltf_image_path");
        const auto result = gltf_importer().import(directory.write_file("room.gltf", text), {});
        CONJURE_CHECK_ERROR(result, core::error_code::NOT_FOUND);
        CHECK(failure_message(result).find("outside") != std::string::npos);
    }

    TEST_CASE("gltf_importer - a texture used as colour and as data is decoded once and warned about") {
        gltf_test_builder builder = {};
        const u32 shared = builder.add_solid_texture(2, 2, 10, 20, 30);
        material_input material = {};
        material.baseColourTexture = shared;
        material.metallicRoughnessTexture = shared;
        const u32 index = builder.add_material(material);
        builder.add_mesh(gltf_test_builder::quad(1.0f, index));
        node_input node = {};
        node.mesh = 0;
        builder.add_node(node);
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(builder.build_embedded()));
        REQUIRE(result.textures.size() == 1);
        CHECK(result.textures[0].colour_space() == texture_colour_space::SRGB);   // first use wins
        REQUIRE(result.warnings.size() == 1);
        CHECK(result.warnings[0].find("both as colour and as data") != std::string::npos);
        CHECK(result.materialTextures[0][static_cast<usize>(material_texture::METALLIC_ROUGHNESS)] == 0);
    }

    TEST_CASE("gltf_importer - unlit, masked and vertex-coloured primitives import their flags and colours") {
        gltf_test_builder builder = {};
        material_input unlit = {};
        unlit.unlit = true;
        unlit.alphaMode = "MASK";
        unlit.alphaCutoff = 0.25f;
        const u32 material = builder.add_material(unlit);
        mesh_input coloured = gltf_test_builder::quad(1.0f, material);
        coloured.colours.assign(4, math::vec4(1.0f, 0.0f, 0.0f, 1.0f));
        coloured.tangents.assign(4, math::vec4(0.0f, 1.0f, 0.0f, -1.0f));
        builder.add_mesh(coloured);
        node_input node = {};
        node.mesh = 0;
        builder.add_node(node);
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(builder.build_embedded()));
        REQUIRE(result.materials.size() == 1);
        CHECK(result.materials[0].desc().unlit);
        CHECK(result.materials[0].desc().alphaMode == alpha_mode::MASK);
        CHECK(result.materials[0].desc().alphaCutoff == doctest::Approx(0.25f));
        REQUIRE(result.meshes.size() == 1);
        const packed_vertex_attributes &vertex = result.meshes[0].streams().attributes[0];
        CHECK(vertex.colour == 0xFF0000FFu);
        CHECK(unpack_snorm16(vertex.tangent[1]) == doctest::Approx(1.0f));
        CHECK(unpack_snorm16(vertex.normal[3]) == doctest::Approx(-1.0f));
    }

    TEST_CASE("gltf_importer - a mesh without normals or indices still imports with flat normals") {
        gltf_test_builder builder = {};
        mesh_input bare = {};
        bare.name = "bare";
        bare.positions = {math::vec3(0.0f), math::vec3(1.0f, 0.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f)};
        builder.add_mesh(bare);
        node_input node = {};
        node.mesh = 0;
        builder.add_node(node);
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(builder.build_embedded()));
        REQUIRE(result.meshes.size() == 1);
        CHECK(result.meshes[0].vertex_count() == 3);
        CHECK(result.meshes[0].index_count() == 3);
        CHECK(unpack_snorm16(result.meshes[0].streams().attributes[0].normal[2]) == doctest::Approx(1.0f));
        CHECK(result.materials.empty());
        CHECK(result.model.nodes()[0].materials[0] == INVALID_INDEX);
    }

    TEST_CASE("gltf_importer - .glb and external .bin files import the same scene as the embedded form") {
        const gltf_test_builder builder = scene_builder();
        const gltf_importer importer = {};
        const gltf_import_result embedded = import_or_fail(importer, bytes_of(builder.build_embedded()));
        const gltf_import_result glb = import_or_fail(importer, builder.build_glb());
        CHECK(glb.meshes.size() == embedded.meshes.size());
        CHECK(glb.meshes[0] == embedded.meshes[0]);
        CHECK(glb.meshes[1] == embedded.meshes[1]);
        CHECK(glb.materials[0] == embedded.materials[0]);
        CHECK(glb.textures[0] == embedded.textures[0]);
        CHECK(glb.model == embedded.model);

        temp_directory directory("gltf");
        const std::vector<std::byte> binary = builder.binary();
        static_cast<void>(directory.write_file("scene.bin", text_of(binary)));
        const std::filesystem::path path = directory.write_file("scene.gltf", builder.build_external("scene.bin"));
        core::result<gltf_import_result> fromFile = importer.import(path, {});
        CONJURE_REQUIRE_OK(fromFile);
        CHECK(fromFile.value().meshes[0] == embedded.meshes[0]);
        CHECK(fromFile.value().textures[1] == embedded.textures[1]);
        CHECK(fromFile.value().model.name() == "scene");
        CHECK(std::ranges::equal(fromFile.value().model.nodes(), embedded.model.nodes()));

        // The reader callback serves external files for import_bytes.
        const std::vector<std::byte> externalText = bytes_of(builder.build_external("scene.bin"));
        std::vector<std::string> requested = {};
        const gltf_file_reader reader = [&](std::string_view relativePath) -> core::result<std::vector<std::byte>> {
            requested.emplace_back(relativePath);
            if (relativePath == "scene.bin") {
                return binary;
            }
            return core::make_error(core::error_code::NOT_FOUND, "missing");
        };
        core::result<gltf_import_result> viaReader = importer.import_bytes(externalText, {}, reader);
        CONJURE_REQUIRE_OK(viaReader);
        CHECK(requested == std::vector<std::string>{"scene.bin"});
        CHECK(viaReader.value().meshes[1] == embedded.meshes[1]);
    }

    TEST_CASE(
      "gltf_importer - malformed input, missing buffers and unsupported topology fail with the documented codes"
    ) {
        const gltf_importer importer = {};
        CONJURE_CHECK_ERROR(importer.import_bytes({}, {}, nullptr), core::error_code::PARSE_FAILURE);
        CONJURE_CHECK_ERROR(
          importer.import_bytes(bytes_of("{ not json"), {}, nullptr),
          core::error_code::PARSE_FAILURE
        );
        CONJURE_CHECK_ERROR(
          importer.import_bytes(bytes_of(R"({"asset": {"version": "1.0"}})"), {}, nullptr),
          core::error_code::PARSE_FAILURE
        );

        const gltf_test_builder builder = scene_builder();
        // External buffer without a reader: NOT_FOUND.
        const std::vector<std::byte> external = bytes_of(builder.build_external("scene.bin"));
        CONJURE_CHECK_ERROR(importer.import_bytes(external, {}, nullptr), core::error_code::NOT_FOUND);
        const gltf_file_reader failing = [](std::string_view) -> core::result<std::vector<std::byte>> {
            return core::make_error(core::error_code::IO_FAILURE, "disk on fire");
        };
        CONJURE_CHECK_ERROR(importer.import_bytes(external, {}, failing), core::error_code::NOT_FOUND);
        temp_directory directory("gltf_fail");
        CONJURE_CHECK_ERROR(importer.import(directory.file("missing.gltf"), {}), core::error_code::NOT_FOUND);
        const std::filesystem::path orphan = directory.write_file("orphan.gltf", builder.build_external("absent.bin"));
        CONJURE_CHECK_ERROR(importer.import(orphan, {}), core::error_code::NOT_FOUND);

        // Lines are not supported.
        gltf_test_builder lines = {};
        mesh_input line = gltf_test_builder::quad();
        line.mode = 1;
        lines.add_mesh(line);
        node_input node = {};
        node.mesh = 0;
        lines.add_node(node);
        CONJURE_CHECK_ERROR(
          importer.import_bytes(bytes_of(lines.build_embedded()), {}, nullptr),
          core::error_code::UNSUPPORTED
        );

        // A truncated .glb is a parse failure.
        std::vector<std::byte> glb = builder.build_glb();
        glb.resize(glb.size() / 2);
        CONJURE_CHECK_ERROR(importer.import_bytes(glb, {}, nullptr), core::error_code::PARSE_FAILURE);
    }

    TEST_CASE("gltf_importer - malformed documents fail with PARSE_FAILURE instead of reading out of bounds") {
        const gltf_importer importer = {};
        const std::string triangleView = R"("bufferViews": [{"buffer": 0, "byteLength": 36}, )";
        const std::string meshAndScene = R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], )"
                                         R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0)";

        SUBCASE("an image buffer view running past its buffer") {
            const std::string text = embedded_document(
              TRIANGLE_POSITIONS,
              triangleView + R"({"buffer": 0, "byteLength": 4096}], )" +
                R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}], )" +
                R"("images": [{"bufferView": 1, "mimeType": "image/png"}], "textures": [{"source": 0}], )" +
                meshAndScene
            );
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("invalid document") != std::string::npos);
        }
        SUBCASE("an accessor whose elements run past its buffer view") {
            const std::string text = embedded_document(
              TRIANGLE_POSITIONS,
              R"("bufferViews": [{"buffer": 0, "byteLength": 36}], )"
              R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 30, "type": "VEC3"}], )" +
                meshAndScene
            );
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("invalid document") != std::string::npos);
        }
        SUBCASE("a byteStride large enough to wrap the accessor range check") {
            // 2^62 * 4 wraps to 0, so cgltf_validate alone sees a 12-byte accessor and the importer
            // then reads element i at 2^62 * i bytes into the view.
            const std::string text = embedded_document(
              TRIANGLE_POSITIONS,
              R"("bufferViews": [{"buffer": 0, "byteLength": 36, "byteStride": 4611686018427387904}], )"
              R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 5, "type": "VEC3"}], )" +
                meshAndScene
            );
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("byteStride above 252") != std::string::npos);
        }
        SUBCASE("an index count large enough to wrap the accessor range check") {
            // 4 * (2^62 + 1) wraps to 4, so cgltf_validate alone accepts the accessor and then scans
            // 2^62 indices for their bound.
            std::vector<f32> values(TRIANGLE_POSITIONS.begin(), TRIANGLE_POSITIONS.end());
            values.resize(values.size() + 3, 0.0f);
            const std::string text = embedded_document(
              values,
              triangleView + R"({"buffer": 0, "byteOffset": 36, "byteLength": 12}], )" +
                R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}, )" +
                R"({"bufferView": 1, "componentType": 5125, "count": 4611686018427387905, "type": "SCALAR"}], )" +
                R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}], )" +
                R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0)"
            );
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("accessor 1 has more elements") != std::string::npos);
        }
        SUBCASE("a sparse count large enough to wrap the sparse range checks") {
            // The sparse indices wrap the same way, and cgltf_validate scans them for their bound.
            const std::string sparse = R"("sparse": {"count": 4611686018427387905, )"
                                       R"("indices": {"bufferView": 1, "componentType": 5125}, )"
                                       R"("values": {"bufferView": 2}})";
            const std::string text = embedded_document(
              TRIANGLE_POSITIONS,
              triangleView + R"({"buffer": 0, "byteLength": 12}, )" +
                R"({"buffer": 0, "byteOffset": 12, "byteLength": 24}], )" +
                R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", )" + sparse +
                "}], " + meshAndScene
            );
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("accessor 0 has more elements") != std::string::npos);
        }
        SUBCASE("two nodes listing each other as children") {
            // Without a scene every parentless node is a root: the cycle has none, so only the
            // validation sees it.
            const std::string nodes = R"({"asset": {"version": "2.0"}, )"
                                      R"("nodes": [{"children": [1]}, {"children": [0]}])";
            const std::string cycle = nodes + "}";
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(cycle), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("invalid document") != std::string::npos);
            const std::string listed = nodes + R"(, "scenes": [{"nodes": [0]}], "scene": 0})";
            CONJURE_CHECK_ERROR(importer.import_bytes(bytes_of(listed), {}, nullptr), core::error_code::PARSE_FAILURE);
        }
        // The documents the builder writes are valid and still import.
        const gltf_test_builder builder = scene_builder();
        CONJURE_CHECK_OK(importer.import_bytes(bytes_of(builder.build_embedded()), {}, nullptr));
        CONJURE_CHECK_OK(importer.import_bytes(builder.build_glb(), {}, nullptr));
    }

    TEST_CASE("regression - a node hierarchy thousands of levels deep imports without exhausting the stack") {
        // Every node is the only child of the previous one; the old recursive walk used one call
        // frame per level and overflowed the stack long before the end of the chain.
        constexpr u32 DEPTH = 10000;
        std::string nodes = {};
        for (u32 index = 0; index + 1 < DEPTH; ++index) {
            nodes += R"({"children": [)" + std::to_string(index + 1) + "]}, ";
        }
        nodes += "{}";
        const std::string text = R"({"asset": {"version": "2.0"}, "nodes": [)" + nodes +
          R"(], "scenes": [{"nodes": [0]}], "scene": 0})";
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(text));
        REQUIRE(result.model.nodes().size() == DEPTH);
        CHECK(result.model.root_nodes() == std::vector<u32>{0});
        u32 misplaced = 0;
        for (u32 index = 1; index < DEPTH; ++index) {
            if (result.model.nodes()[index].parent != index - 1) {
                ++misplaced;
            }
        }
        CHECK(misplaced == 0);
    }

    TEST_CASE(
      "gltf_importer - a COLOR_0 accessor that is not VEC3 or VEC4 fails the import instead of reading out of bounds"
    ) {
        const gltf_importer importer = {};
        const gltf_import_result valid = import_or_fail(importer, bytes_of(coloured_triangle("VEC3", 3)));
        REQUIRE(valid.meshes.size() == 1);
        CHECK(valid.meshes[0].streams().attributes[0].colour == pack_rgba8(math::vec4(0.5f, 0.5f, 0.5f, 1.0f)));
        const std::array<std::pair<std::string_view, usize>, 2> narrow = {
          std::pair<std::string_view, usize>{"SCALAR", 1},
          std::pair<std::string_view, usize>{"VEC2", 2},
        };
        for (const auto &[type, components] : narrow) {
            CAPTURE(type);
            const core::result<gltf_import_result> imported = importer.import_bytes(
              bytes_of(coloured_triangle(type, components)),
              {},
              nullptr
            );
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("COLOR_0") != std::string::npos);
        }
    }

    TEST_CASE("gltf_importer - import refuses buffer URIs outside the model's directory") {
        const gltf_test_builder builder = scene_builder();
        const std::string binary = text_of(builder.binary());
        temp_directory directory("gltf_escape");
        const std::filesystem::path secret = directory.write_file("secret.bin", binary);
        const gltf_importer importer = {};

        const std::filesystem::path climbing = directory.write_file(
          "sub/climbing.gltf",
          builder.build_external("../secret.bin")
        );
        const core::result<gltf_import_result> climbed = importer.import(climbing, {});
        CONJURE_CHECK_ERROR(climbed, core::error_code::NOT_FOUND);
        CHECK(failure_message(climbed).find("outside the model's directory") != std::string::npos);

        const std::u8string absoluteUri = secret.generic_u8string();
        const std::filesystem::path absolute = directory.write_file(
          "sub/absolute.gltf",
          builder.build_external(std::string(reinterpret_cast<const char *>(absoluteUri.data()), absoluteUri.size()))
        );
        const core::result<gltf_import_result> rooted = importer.import(absolute, {});
        CONJURE_CHECK_ERROR(rooted, core::error_code::NOT_FOUND);
        CHECK(failure_message(rooted).find("outside the model's directory") != std::string::npos);

        // A '..' that stays inside the directory and a sub-directory are fine.
        static_cast<void>(directory.write_file("sub/bin/data.bin", binary));
        const std::filesystem::path nested = directory.write_file(
          "sub/nested.gltf",
          builder.build_external("bin/../bin/data.bin")
        );
        core::result<gltf_import_result> imported = importer.import(nested, {});
        CONJURE_REQUIRE_OK(imported);
        CHECK(imported.value().meshes.size() == 2);
        CHECK(imported.value().model.name() == "nested");
    }

    TEST_CASE("gltf_import_options - JSON round-trips, defaults apply and wrong types fail") {
        gltf_import_options options = {};
        options.generateTangents = false;
        options.scale = 0.01f;
        options.importCameras = true;
        options.importLights = false;
        const core::json::document document = gltf_import_options_to_document(options);
        const core::json::value root = document.root();
        CHECK_FALSE(root["generateTangents"].as_bool(true));
        CHECK(root["scale"].as_f64() == doctest::Approx(0.01));
        CHECK(root["importCameras"].as_bool());
        CHECK_FALSE(root["importLights"].as_bool(true));
        core::result<gltf_import_options> restored = gltf_import_options_from_json(root);
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == options);
        core::result<gltf_import_options> defaults = gltf_import_options_from_json(
          core::json::document::object().root()
        );
        CONJURE_REQUIRE_OK(defaults);
        CHECK(defaults.value() == gltf_import_options());
        core::result<gltf_import_options> absent = gltf_import_options_from_json(core::json::value());
        CONJURE_REQUIRE_OK(absent);
        CHECK(absent.value() == gltf_import_options());
        CONJURE_CHECK_ERROR(
          gltf_import_options_from_json(core::json::object({{"scale", "big"}}).root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          gltf_import_options_from_json(core::json::object({{"scale", -1}}).root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          gltf_import_options_from_json(core::json::object({{"importLights", 1}}).root()),
          core::error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          gltf_import_options_from_json(core::json::object({{"generateTangents", "no"}}).root()),
          core::error_code::INVALID_ARGUMENT
        );
        // A null is a wrong type, not "use the default".
        const core::result<core::json::document> nullTangents = core::json::document::parse(
          R"({"generateTangents": null})"
        );
        CONJURE_REQUIRE_OK(nullTangents);
        CONJURE_CHECK_ERROR(
          gltf_import_options_from_json(nullTangents.value().root()),
          core::error_code::INVALID_ARGUMENT
        );
        const core::result<core::json::document> array = core::json::document::parse("[]");
        CONJURE_REQUIRE_OK(array);
        CONJURE_CHECK_ERROR(gltf_import_options_from_json(array.value().root()), core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE(
      "gltf_asset_importer - the model is the primary asset and meshes, materials and textures are sub-assets"
    ) {
        const gltf_asset_importer importer = {};
        CHECK(importer.id() == GLTF_IMPORTER_ID);
        CHECK(importer.version() == GLTF_IMPORTER_VERSION);
        REQUIRE(importer.extensions().size() == 2);
        CHECK(importer.extensions()[0] == ".gltf");
        CHECK(importer.extensions()[1] == ".glb");
        CHECK(importer.default_settings().root()["generateTangents"].as_bool());

        const gltf_test_builder builder = scene_builder();
        core::vfs::memory_file_system fileSystem = {};
        const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
        assets::sub_asset_table subAssets = {};
        assets::import_context context(
          fileSystem,
          "assets://models/scene.gltf",
          "assets/models/scene.gltf",
          bytes,
          {},
          "windows",
          renderer_support::test_asset_id(20),
          subAssets,
          {}
        );
        core::result<assets::import_output> imported = importer.import(context);
        CONJURE_REQUIRE_OK(imported);
        const std::vector<assets::imported_asset> &assets = imported.value().assets;
        REQUIRE(assets.size() == 1 + 2 + 2 + 2);
        const assets::imported_asset *primary = nullptr;
        std::vector<std::string> subPaths = {};
        for (const assets::imported_asset &asset : assets) {
            if (asset.subPath.empty()) {
                primary = &asset;
            } else {
                subPaths.push_back(asset.subPath);
            }
        }
        REQUIRE(primary != nullptr);
        CHECK(primary->type == assets::asset_type_traits<model_asset>::id());
        CHECK(primary->displayName == "scene");
        std::ranges::sort(subPaths);
        CHECK(
          subPaths == std::vector<std::string>{"material/0", "material/1", "mesh/0", "mesh/1", "texture/0", "texture/1"}
        );

        // Sub-asset ids are stable: a second import hands out the same ids.
        core::result<model_asset> model = model_asset::parse_blob(primary->payload);
        CONJURE_REQUIRE_OK(model);
        REQUIRE(model.value().meshes().size() == 2);
        REQUIRE(model.value().materials().size() == 2);
        CHECK(model.value().meshes()[0] == subAssets.id_for("mesh/0"));
        CHECK(model.value().materials()[1] == subAssets.id_for("material/1"));
        CHECK(primary->dependencies.size() == 4);
        CHECK(std::ranges::is_sorted(primary->dependencies));
        CHECK(std::ranges::find(primary->dependencies, subAssets.id_for("mesh/1")) != primary->dependencies.end());

        // The painted material depends on its two textures; the glass one on none.
        for (const assets::imported_asset &asset : assets) {
            if (asset.subPath == "material/0") {
                CHECK(asset.type == assets::asset_type_traits<material_asset>::id());
                CHECK(asset.displayName == "painted");
                REQUIRE(asset.dependencies.size() == 2);
                CHECK(std::ranges::find(asset.dependencies, subAssets.id_for("texture/0")) != asset.dependencies.end());
                core::result<material_asset> material = material_asset::parse_blob(asset.payload);
                CONJURE_REQUIRE_OK(material);
                CHECK(material.value().desc().textures[0].id() == subAssets.id_for("texture/0"));
                CHECK(material.value().desc().textures[2].id() == subAssets.id_for("texture/1"));
            } else if (asset.subPath == "material/1") {
                CHECK(asset.dependencies.empty());
            } else if (asset.subPath == "mesh/0") {
                CHECK(asset.type == assets::asset_type_traits<mesh_asset>::id());
                CHECK(asset.displayName == "cube");
                core::result<mesh_asset> mesh = mesh_asset::parse_blob(asset.payload);
                CONJURE_REQUIRE_OK(mesh);
                CHECK(mesh.value().vertex_count() == 24);
            } else if (asset.subPath == "texture/1") {
                CHECK(asset.type == assets::asset_type_traits<texture_asset>::id());
                core::result<texture_asset> texture = texture_asset::parse_blob(asset.payload);
                CONJURE_REQUIRE_OK(texture);
                CHECK(texture.value().colour_space() == texture_colour_space::LINEAR);
            }
        }

        core::result<assets::import_output> again = importer.import(context);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().assets.size() == assets.size());
        CHECK(again.value().assets[0].payload == assets[0].payload);

        // Warnings reach the context; bad settings and bad files fail.
        gltf_test_builder warned = scene_builder();
        warned.add_skin_and_animation();
        const std::vector<std::byte> warnedBytes = bytes_of(warned.build_embedded());
        assets::import_context warnedContext(
          fileSystem,
          "assets://models/w.gltf",
          "assets/models/w.gltf",
          warnedBytes,
          {},
          "windows",
          renderer_support::test_asset_id(21),
          subAssets,
          {}
        );
        CONJURE_REQUIRE_OK(importer.import(warnedContext));
        CHECK(warnedContext.warnings().size() == 2);
        const core::json::document badSettings = core::json::object({{"scale", "x"}});
        assets::import_context badSettingsContext(
          fileSystem,
          "assets://models/s.gltf",
          "assets/models/s.gltf",
          bytes,
          badSettings.root(),
          "windows",
          renderer_support::test_asset_id(22),
          subAssets,
          {}
        );
        CONJURE_CHECK_ERROR(importer.import(badSettingsContext), assets::assets_error::IMPORT_FAILED);
        const std::vector<std::byte> garbage = bytes_of("{");
        assets::import_context garbageContext(
          fileSystem,
          "assets://models/g.gltf",
          "assets/models/g.gltf",
          garbage,
          {},
          "windows",
          renderer_support::test_asset_id(23),
          subAssets,
          {}
        );
        CONJURE_CHECK_ERROR(importer.import(garbageContext), assets::assets_error::IMPORT_FAILED);

        // External buffers are read as side files next to the source.
        CONJURE_REQUIRE_OK(fileSystem.write_file("assets/models/ext.bin", builder.binary()));
        const std::vector<std::byte> externalBytes = bytes_of(builder.build_external("ext.bin"));
        assets::import_context externalContext(
          fileSystem,
          "assets://models/ext.gltf",
          "assets/models/ext.gltf",
          externalBytes,
          {},
          "windows",
          renderer_support::test_asset_id(24),
          subAssets,
          {}
        );
        CONJURE_REQUIRE_OK(importer.import(externalContext));
        REQUIRE(externalContext.side_files().size() == 1);
        CHECK(externalContext.side_files()[0] == "assets://models/ext.bin");
    }

    TEST_CASE("regression - F390 reimport restores a texture under the ID another material uses") {
        core::vfs::memory_file_system files = {};
        assets::importer_registry importers = {};
        assets::asset_type_registry types = {};
        CONJURE_REQUIRE_OK(conjure::renderer::renderer::register_asset_types(types, importers));
        core::jobs::job_system jobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 0;
        CONJURE_REQUIRE_OK(jobs.start(desc));
        assets::asset_database database(files, importers, types);
        CONJURE_REQUIRE_OK(files.create_directories("assets"));
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.open("cache", "test"));
        const assets::cache_asset_source source(CONJURE_REQUIRE_NOT_NULL(database.cache()), database);

        const std::string text = triangle_document(
          R"({"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},"normalTexture":{"index":1}})",
          "",
          R"("textures":[{"source":0},{"source":1}],"images":[{"uri":"paint.png"},{"uri":"normal.png"}],)"
        );
        const auto writePicture = [&files](u32 width, std::string_view path) {
            core::image image(width, 1);
            image.fill(core::rgba8{40, 50, 60, 255});
            const auto png = image.encode_png();
            CONJURE_REQUIRE_OK(png);
            CONJURE_REQUIRE_OK(files.write_file(path, png.value()));
        };
        writePicture(2, "assets/paint.png");
        writePicture(1, "assets/normal.png");
        CONJURE_REQUIRE_OK(files.write_file("assets/cart.gltf", bytes_of(text)));
        const auto cart = database.add_file("assets://cart.gltf");
        CONJURE_REQUIRE_OK(cart);
        const auto cook = [&](const assets::asset_id &id) {
            const auto imported = database.import(std::array{id}, jobs);
            CONJURE_REQUIRE_OK(imported);
            REQUIRE(imported->sourcesImported == 1);
            return imported->warnings;
        };
        CHECK(cook(*cart).empty());
        const auto paint = source.find_by_path("assets://cart.gltf#texture/0");
        const auto normal = source.find_by_path("assets://cart.gltf#texture/1");
        const auto material = source.find_by_path("assets://cart.gltf#material/0");
        const auto mesh = source.find_by_path("assets://cart.gltf#mesh/0");
        REQUIRE(paint.has_value());
        REQUIRE(normal.has_value());
        REQUIRE(material.has_value());
        REQUIRE(mesh.has_value());
        REQUIRE(paint != normal);

        // Another file uses the very same texture. Never rewrite or reimport it during the repair.
        const std::string signText = R"({"textures":{"baseColour":")" + paint->to_string() + R"("}})";
        CONJURE_REQUIRE_OK(files.write_file("assets/sign.cmat", bytes_of(signText)));
        const auto sign = database.add_file("assets://sign.cmat");
        CONJURE_REQUIRE_OK(sign);
        CHECK(cook(*sign).empty());
        const auto readMaterial = [&source](const assets::asset_id &id) {
            const auto blob = source.read(id);
            CONJURE_REQUIRE_OK(blob);
            auto parsed = material_asset::parse_blob(blob->payload);
            CONJURE_REQUIRE_OK(parsed);
            return std::move(parsed).value();
        };
        constexpr usize COLOUR = static_cast<usize>(material_texture::BASE_COLOUR);
        constexpr usize NORMAL = static_cast<usize>(material_texture::NORMAL);
        const auto reference = readMaterial(*sign).desc().textures[COLOUR].id();
        REQUIRE(reference == *paint);
        CONJURE_REQUIRE_OK(source.read(reference));

        SUBCASE("an I/O error keeps the last good model and its textures") {
            // A directory in place of the side file makes the VFS refuse the read with a non-missing error.
            CONJURE_REQUIRE_OK(files.rename("assets/paint.png", "assets/held.png"));
            CONJURE_REQUIRE_OK(files.create_directories("assets/paint.png"));
            log_capture logs = {};
            logs.allow_errors();
            const auto failed = database.import(std::array{*cart}, jobs);
            CONJURE_REQUIRE_OK(failed);
            CHECK(failed->sourcesFailed == 1);
            CHECK(failed->warnings.empty());
            CHECK(logs.contains(core::log_level::ERR, "paint.png"));
            CONJURE_REQUIRE_OK(source.read(*cart));
            CONJURE_REQUIRE_OK(source.read(reference));
            CHECK(readMaterial(*material).desc().textures[COLOUR].id() == *paint);
        }
        SUBCASE("a missing or damaged picture clears its slots until repaired") {
            SUBCASE("damaged") {
                CONJURE_REQUIRE_OK(files.write_file("assets/paint.png", bytes_of("broken PNG")));
            }
            SUBCASE("missing") {
                CONJURE_REQUIRE_OK(files.rename("assets/paint.png", "assets/held.png"));
            }
            const auto warnings = cook(*cart);
            REQUIRE(warnings.size() == 1);
            CHECK(warnings[0].find("cart.gltf") != std::string::npos);
            CHECK(warnings[0].find("paint.png") != std::string::npos);
            CHECK(warnings[0].find("reimport") != std::string::npos);
            CHECK_FALSE(source.contains(reference));
            CHECK(source.find_by_path("assets://cart.gltf#texture/1") == normal);
            CHECK(source.find_by_path("assets://cart.gltf#mesh/0") == mesh);
            CHECK(source.find_by_path("assets://cart.gltf#material/0") == material);
            CHECK(database.dependencies_of(*material) == std::vector<assets::asset_id>{*normal});
            const auto partial = readMaterial(*material);
            CHECK(partial.desc().textures[COLOUR].id().is_null());
            CHECK(partial.desc().textures[NORMAL].id() == *normal);

            writePicture(4, "assets/paint.png");
            CHECK(cook(*cart).empty());
            CHECK(source.find_by_path("assets://cart.gltf#texture/0") == paint);
            CHECK(source.find_by_path("assets://cart.gltf#texture/1") == normal);
            CHECK(readMaterial(*material).desc().textures[COLOUR].id() == *paint);
            CHECK(readMaterial(*sign).desc().textures[COLOUR].id() == reference);
            const auto repaired = source.read(reference);
            CONJURE_REQUIRE_OK(repaired);
            const auto picture = texture_asset::parse_blob(repaired->payload);
            CONJURE_REQUIRE_OK(picture);
            CHECK(picture->width() == 4);
        }
        jobs.stop();
    }

    TEST_CASE("gltf_asset_importer - collision requires an explicit mode and a cooker") {
        const gltf_asset_importer importer = {};
        CHECK(importer.default_settings().root()["collision"].as_string() == "none");
        CHECK(importer.describe_settings().root()[0]["onlyWhile"].is_object());
        core::vfs::memory_file_system files = {};
        const auto bytes = bytes_of(scene_builder().build_embedded());
        assets::sub_asset_table ids = {};
        const auto cook = [&](const core::json::document &settings) {
            assets::import_context context(
              files, "assets://rig.gltf", "assets/rig.gltf", bytes, settings.root(), "windows",
              renderer_support::test_asset_id(20), ids, {}
            );
            return importer.import(context);
        };
        CONJURE_REQUIRE_OK(cook(core::json::document::object()));
        for (const auto mode : {"exact", "simplified", "guess"}) {
            CAPTURE(mode);
            CHECK_FALSE(cook(core::json::object({{"collision", mode}})).has_value());
        }
        CONJURE_REQUIRE_OK(cook(core::json::object({{"collision", "none"}})));
    }

    TEST_CASE("gltf_asset_importer - generateTangents in the settings reaches the cooked mesh and the warnings") {
        gltf_test_builder builder = {};
        add_placed_mesh(builder, turned_uv_quad("wall", add_normal_mapped_material(builder, "bricks")));
        const std::vector<std::byte> bytes = bytes_of(builder.build_embedded());
        const gltf_asset_importer importer = {};
        core::vfs::memory_file_system fileSystem = {};
        assets::sub_asset_table subAssets = {};
        const core::json::document off = core::json::object({{"generateTangents", false}});
        const core::json::document on = core::json::object({{"generateTangents", true}});

        struct expectation {
            std::string_view name = "";
            core::json::value settings = {};
            math::vec4 tangent = math::vec4(0.0f);
            usize warnings = 0;
        };
        const std::array<expectation, 3> expectations = {
          expectation{"no settings", core::json::value(), QUAD_UV_TANGENT, 0},
          expectation{"generateTangents true", on.root(), QUAD_UV_TANGENT, 0},
          expectation{"generateTangents false", off.root(), QUAD_NORMAL_TANGENT, 1},
        };
        for (const expectation &expected : expectations) {
            CAPTURE(expected.name);
            assets::import_context context(
              fileSystem,
              "assets://models/wall.gltf",
              "assets/models/wall.gltf",
              bytes,
              expected.settings,
              "windows",
              renderer_support::test_asset_id(30),
              subAssets,
              {}
            );
            core::result<assets::import_output> imported = importer.import(context);
            CONJURE_REQUIRE_OK(imported);
            const auto isMesh = [](const assets::imported_asset &asset) {
                return asset.subPath == "mesh/0";
            };
            const auto cooked = std::ranges::find_if(imported.value().assets, isMesh);
            REQUIRE(cooked != imported.value().assets.end());
            core::result<mesh_asset> mesh = mesh_asset::parse_blob(cooked->payload);
            CONJURE_REQUIRE_OK(mesh);
            CHECK(tangents_are(mesh.value(), 0, 4, expected.tangent));
            REQUIRE(context.warnings().size() == expected.warnings);
            if (expected.warnings > 0) {
                CHECK(context.warnings()[0].find("mesh 'wall': generateTangents is false") != std::string::npos);
            }
        }
    }

    TEST_CASE("regression - code sweep A2-2 A8-2 a non-finite material factor fails the import with PARSE_FAILURE") {
        // cgltf reads 1e999 (and 1e39, past the f32 range) as an infinity and a bare nan as NaN. The
        // importer copied them into the material, and the cooked material's JSON writer trapped on them,
        // ending the editor on import.
        const gltf_importer importer = {};
        CONJURE_CHECK_OK(importer.import_bytes(bytes_of(triangle_document()), {}, nullptr));
        struct bad_material {
            std::string_view json = {};
            std::string_view field = {};
        };
        const std::array<bad_material, 7> cases = {
          bad_material{R"({"pbrMetallicRoughness": {"metallicFactor": 1e999}})", "metallicFactor"},
          bad_material{R"({"pbrMetallicRoughness": {"roughnessFactor": nan}})", "roughnessFactor"},
          bad_material{R"({"pbrMetallicRoughness": {"roughnessFactor": 1e39}})", "roughnessFactor"},
          bad_material{R"({"pbrMetallicRoughness": {"baseColorFactor": [1, 1, -1e999, 1]}})", "baseColorFactor"},
          bad_material{R"({"emissiveFactor": [nan, 0, 0]})", "emissiveFactor"},
          bad_material{R"({"alphaMode": "MASK", "alphaCutoff": 1e999})", "alphaCutoff"},
          bad_material{
            R"({"extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 1e999}}})",
            "emissiveStrength"
          },
        };
        for (const bad_material &bad : cases) {
            CAPTURE(bad.json);
            const core::result<gltf_import_result> imported = importer.import_bytes(
              bytes_of(triangle_document(bad.json)),
              {},
              nullptr
            );
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            const std::string message = failure_message(imported);
            CHECK(message.find("material 0") != std::string::npos);
            CHECK(message.find(bad.field) != std::string::npos);
            CHECK(message.find("not a finite number") != std::string::npos);
        }
    }

    TEST_CASE("regression - code sweep A8-2 a non-finite light, camera or node transform fails the import") {
        const gltf_importer importer = {};
        constexpr std::string_view LIT_NODE = R"(, "extensions": {"KHR_lights_punctual": {"light": 0}})";
        const auto lights = [](std::string_view light) {
            return std::string(R"("extensionsUsed": ["KHR_lights_punctual"], )") +
              R"("extensions": {"KHR_lights_punctual": {"lights": [)" + std::string(light) + "]}}, ";
        };
        gltf_import_options withCameras = {};
        withCameras.importCameras = true;
        const auto expectFailure = [&importer](
          const std::string &text,
          const gltf_import_options &options,
          std::string_view owner,
          std::string_view field
        ) {
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), options, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            const std::string message = failure_message(imported);
            CHECK(message.find(owner) != std::string::npos);
            CHECK(message.find(field) != std::string::npos);
            CHECK(message.find("not a finite number") != std::string::npos);
        };

        SUBCASE("light intensity") {
            const std::string text = triangle_document(
              "{}",
              LIT_NODE,
              lights(R"({"type": "point", "intensity": 1e999})")
            );
            expectFailure(text, {}, "light 0", "intensity");
            // With lights off the value never reaches the model.
            gltf_import_options withoutLights = {};
            withoutLights.importLights = false;
            CONJURE_CHECK_OK(importer.import_bytes(bytes_of(text), withoutLights, nullptr));
        }
        SUBCASE("light colour") {
            const std::string text = triangle_document(
              "{}",
              LIT_NODE,
              lights(R"({"type": "point", "color": [1, nan, 1]})")
            );
            expectFailure(text, {}, "light 0", "color");
        }
        SUBCASE("spot cone angle") {
            const std::string text = triangle_document(
              "{}",
              LIT_NODE,
              lights(R"({"type": "spot", "spot": {"outerConeAngle": nan}})")
            );
            expectFailure(text, {}, "light 0", "spot.outerConeAngle");
        }
        SUBCASE("perspective znear") {
            // A NaN znear passes the importer's 'nearPlane <= 0' fix-up.
            const std::string text = triangle_document(
              "{}",
              R"(, "camera": 0)",
              R"("cameras": [{"type": "perspective", "perspective": {"yfov": 1.0, "znear": nan}}], )"
            );
            expectFailure(text, withCameras, "camera 0", "znear");
            CONJURE_CHECK_OK(importer.import_bytes(bytes_of(text), {}, nullptr));
        }
        SUBCASE("orthographic ymag that overflows when doubled") {
            const std::string text = triangle_document(
              "{}",
              R"(, "camera": 0)",
              R"("cameras": [{"type": "orthographic", )"
              R"("orthographic": {"xmag": 1, "ymag": 3e38, "znear": 0.1, "zfar": 100}}], )"
            );
            expectFailure(text, withCameras, "camera 0", "ymag");
        }
        SUBCASE("node translation") {
            const std::string text = triangle_document("{}", R"(, "translation": [1e999, 0, 0])");
            expectFailure(text, {}, "node 0", "translation");
        }
        SUBCASE("root scale overflowing a finite translation") {
            gltf_import_options scaled = {};
            scaled.scale = 1e30f;
            const std::string text = triangle_document("{}", R"(, "translation": [0, 1e10, 0])");
            expectFailure(text, scaled, "node 0", "translation");
            CONJURE_CHECK_OK(importer.import_bytes(bytes_of(text), {}, nullptr));
        }
        SUBCASE("node matrix") {
            const std::string text = triangle_document(
              "{}",
              R"(, "matrix": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, nan, 0, 0, 1])"
            );
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("node 0") != std::string::npos);
        }
    }

    TEST_CASE("regression - code sweep A8-1 a view-less sparse accessor past the vertex limit fails at once") {
        // Four billion VEC3 positions from a file of a few hundred bytes: the importer asked for 48 GB,
        // and the failed allocation ended the process.
        std::vector<f32> values(TRIANGLE_POSITIONS.begin(), TRIANGLE_POSITIONS.end());
        values.push_back(0.0f);   // the one sparse index (u32 0)
        const std::string sparse = R"("sparse": {"count": 1, "indices": {"bufferView": 1, "componentType": 5125}, )"
                                   R"("values": {"bufferView": 0}})";
        const std::string text = embedded_document(
          values,
          R"("bufferViews": [{"buffer": 0, "byteLength": 12}, {"buffer": 0, "byteOffset": 36, "byteLength": 4}], )"
          R"("accessors": [{"componentType": 5126, "count": 4000000000, "type": "VEC3", )" + sparse + "}], " +
            R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], )" +
            R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0)"
        );
        const gltf_importer importer = {};
        const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
        CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
        CHECK(failure_message(imported).find("vertex limit") != std::string::npos);
    }

    TEST_CASE("regression - code sweep A8-1 a view-less sparse POSITION below the vertex limit is still bounded") {
        // Below the 2^28 mesh limit, a few hundred bytes still committed 12 GB or more: every vertex past
        // the sparse ones is a zero no byte of the file backs. At most 2^20 of those are allowed.
        const auto document = [](u64 count) {
            // Sparse elements 1 and 2 take the triangle's last two corners; vertex 0 stays at the origin.
            std::vector<f32> values(TRIANGLE_POSITIONS.begin(), TRIANGLE_POSITIONS.end());
            for (const u32 index : {1u, 2u}) {
                values.push_back(0.0f);
                std::memcpy(&values.back(), &index, sizeof(index));
            }
            const std::string sparse = R"("sparse": {"count": 2, "indices": {"bufferView": 1, )"
                                       R"("componentType": 5125}, "values": {"bufferView": 0}})";
            return embedded_document(
              values,
              R"("bufferViews": [{"buffer": 0, "byteOffset": 12, "byteLength": 24}, )"
              R"({"buffer": 0, "byteOffset": 36, "byteLength": 8}], )"
              R"("accessors": [{"componentType": 5126, "count": )" + std::to_string(count) +
                R"(, "type": "VEC3", )" + sparse + "}], " +
                R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], )" +
                R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0)"
            );
        };
        const gltf_importer importer = {};
        SUBCASE("one past the budget fails before any unpack") {
            const std::string text = document((u64{1} << 20) + 3);
            const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
            CONJURE_CHECK_ERROR(imported, core::error_code::PARSE_FAILURE);
            CHECK(failure_message(imported).find("no sparse element sets") != std::string::npos);
        }
        SUBCASE("a small one still imports, its unset vertex at the origin") {
            const gltf_import_result result = import_or_fail(importer, bytes_of(document(3)));
            REQUIRE(result.meshes.size() == 1);
            CHECK(result.meshes[0].vertex_count() == 3);
            CONJURE_CHECK_APPROX(result.meshes[0].bounds().min, math::vec3(0.0f));
            CONJURE_CHECK_APPROX(result.meshes[0].bounds().max, math::vec3(1.0f, 1.0f, 0.0f));
        }
    }

    TEST_CASE("gltf_importer - a sparse index accessor fails with UNSUPPORTED, not as degenerate triangles") {
        // cgltf_accessor_read_index reads 0 for every element of a sparse accessor, so the triangle
        // imported as (0, 0, 0). A sparse index accessor without a view also had a count nothing bounded.
        std::vector<f32> values(TRIANGLE_POSITIONS.begin(), TRIANGLE_POSITIONS.end());
        values.push_back(0.0f);   // sparse index 0 (u32)
        values.push_back(0.0f);   // its value, written over u32 2 below
        u32 two = 2;
        std::memcpy(&values.back(), &two, sizeof(two));
        const std::string sparse = R"("sparse": {"count": 1, "indices": {"bufferView": 1, "componentType": 5125}, )"
                                   R"("values": {"bufferView": 2}})";
        const std::string text = embedded_document(
          values,
          R"("bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 4}, )"
          R"({"buffer": 0, "byteOffset": 40, "byteLength": 4}], )"
          R"("accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}, )"
          R"({"componentType": 5125, "count": 3, "type": "SCALAR", )" + sparse + "}], " +
            R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}], )" +
            R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0)"
        );
        const gltf_importer importer = {};
        const core::result<gltf_import_result> imported = importer.import_bytes(bytes_of(text), {}, nullptr);
        CONJURE_CHECK_ERROR(imported, core::error_code::UNSUPPORTED);
        CHECK(failure_message(imported).find("sparse index") != std::string::npos);
    }

    TEST_CASE("regression - code sweep A8-3 a root the scene lists many times is imported once") {
        // A three-node chain listed four times, and a fourth node listed twice, imported fourteen nodes: a
        // small file listing a deep chain
        // many times multiplied into billions.
        const std::string text = R"({"asset": {"version": "2.0"}, )"
                                 R"("nodes": [{"name": "a", "children": [1]}, {"name": "b", "children": [2]}, )"
                                 R"({"name": "c"}, {"name": "d"}], )"
                                 R"("scenes": [{"nodes": [0, 3, 0, 0, 3, 0]}], "scene": 0})";
        const gltf_importer importer = {};
        const gltf_import_result result = import_or_fail(importer, bytes_of(text));
        REQUIRE(result.model.nodes().size() == 4);
        CHECK(result.model.nodes()[0].name == "a");
        CHECK(result.model.nodes()[1].name == "b");
        CHECK(result.model.nodes()[2].name == "c");
        CHECK(result.model.nodes()[3].name == "d");
        CHECK(result.model.root_nodes() == std::vector<u32>{0, 3});
        CHECK(import_warning_count(result, "4 more time(s)") == 1);
    }
}
