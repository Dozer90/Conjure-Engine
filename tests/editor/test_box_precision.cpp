#include "conjure/testing/doctest.h"

#include "editor/core/box_precision.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_ref.h"
    #include "conjure/assets/asset_slot.h"
    #include "conjure/core/math.h"
    #include "conjure/core/uuid.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/material_asset.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/texture_asset.h"

    #include <array>
    #include <cstddef>
    #include <utility>

using namespace conjure;
using namespace conjure::editor;

namespace {

    // A publication like the one a component sees. Each payload outlives its slot.
    template<class T>
    [[nodiscard]] assets::asset_ref<T> publish(assets::asset_slot &slot, T &payload, u64 id) {
        slot.id = core::uuid(0x411u, id);
        slot.object.store(&payload);
        slot.version.fetch_add(1);
        slot.state.store(assets::asset_state::LOADED);
        return assets::asset_ref<T>(slot.id, &slot);
    }

    // In this view the unit square covers [0.25, 0.75] on each axis.
    const math::mat4 POSE = glm::translate(math::mat4(1.0f), math::vec3(0.0f, 0.0f, 0.5f));

    [[nodiscard]] box_precision region(f32 left, f32 top, f32 right, f32 bottom) {
        return {.area = {math::vec2(left, top), math::vec2(right, bottom)}, .viewportHeight = 100};
    }

    [[nodiscard]] renderer::mesh_geometry wedge() {
        renderer::mesh_geometry source = {};
        source.positions = {{-0.5f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.0f}, {-0.5f, -0.5f, 0.0f}};
        source.indices = {0, 1, 2};
        source.submeshMaterialSlots = {2};
        return source;
    }

    // Clear on the left, opaque on the right.
    [[nodiscard]] renderer::texture_asset split_texture() {
        std::array<std::byte, 8> pixels = {};
        pixels[7] = std::byte{255};
        auto image = renderer::texture_asset::from_rgba8(2, 1, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(image.has_value());
        return std::move(image).value();
    }
}

TEST_SUITE("editor/box_precision") {

    TEST_CASE("box_precision - Far rejects even enclosed objects but keeps a straddling picture whole") {
        auto mesh = renderer::mesh_asset::from_geometry(wedge());
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        renderer::sprite_component picture = {};
        auto box = region(0.0f, 0.0f, 1.0f, 1.0f);
        // Both centres are two away and both radii are half the diagonal of a unit square.
        box.view.range.eye = math::vec3(0.0f, 0.0f, 2.5f);
        box.view.range.distance = 1.0f;
        CHECK_FALSE(box.sprite(picture, POSE));
        CHECK_FALSE(box.mesh(model, POSE));
        box.view.range.distance = 1.5f;
        CHECK(box.sprite(picture, POSE));
        CHECK(box.mesh(model, POSE));
        picture.space = renderer::sprite_space::SCREEN;
        picture.size = math::vec2(50.0f);
        CHECK(box.sprite(picture, glm::translate(math::mat4(1.0f), math::vec3(50, 50, 0))));
    }

    TEST_CASE("box_precision - a plain sprite behind the box stays out until an edge is crossed") {
        const renderer::sprite_component picture = {};
        CHECK_FALSE(region(0.3f, 0.3f, 0.7f, 0.7f).sprite(picture, POSE));
        CHECK(region(0.2f, 0.3f, 0.4f, 0.7f).sprite(picture, POSE));
    }

    TEST_CASE("box_precision - an offset frame follows the world and screen axes including flipped and tiled UVs") {
        std::array<std::byte, 4 * 4 * 4> pixels = {};
        for (usize y = 0; y < 2; ++y) {
            for (usize x = 0; x < 2; ++x) {
                pixels[(y * 4 + x) * 4 + 3] = std::byte{255};
            }
        }
        auto image = renderer::texture_asset::from_rgba8(4, 4, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(image.has_value());
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image.value(), 1);
        const auto top = region(0.3f, 0.3f, 0.4f, 0.4f);
        const auto bottom = region(0.6f, 0.6f, 0.7f, 0.7f);
        const auto across = region(0.45f, 0.45f, 0.55f, 0.55f);
        const auto check = [&](const math::mat4 &pose) {
            picture.uvRect = math::vec4(0, 0, 1, 1);
            CHECK_FALSE(top.sprite(picture, pose));      // Strictly inside the visible quarter.
            CHECK_FALSE(bottom.sprite(picture, pose));   // Clear.
            CHECK(across.sprite(picture, pose));
            CHECK(region(0.45f, 0.3f, 0.55f, 0.4f).sprite(picture, pose)); // Right edge above the centre.
            picture.uvRect = math::vec4(1, 1, 0, 0);
            CHECK_FALSE(bottom.sprite(picture, pose));   // Now inside the visible quarter.
            CHECK_FALSE(top.sprite(picture, pose));
            CHECK(across.sprite(picture, pose));
            CHECK(region(0.45f, 0.6f, 0.55f, 0.7f).sprite(picture, pose)); // Left edge below the centre.
        };
        check(POSE);
        picture.space = renderer::sprite_space::SCREEN;
        picture.size = math::vec2(50.0f);
        const auto screen = glm::translate(math::mat4(1.0f), math::vec3(50, 50, 0));
        check(screen);

        image.value().set_wrap(renderer::texture_wrap::REPEAT);
        picture.uvRect = math::vec4(0, 0, 2, 2);
        // The last opaque tile ends at 0.625 on both axes.
        CHECK_FALSE(region(0.54f, 0.54f, 0.6f, 0.6f).sprite(picture, screen));
        CHECK(bottom.sprite(picture, screen));
        image.value().set_wrap(renderer::texture_wrap::MIRROR);
        picture.uvRect = math::vec4(1, 1, 2, 2);
        CHECK_FALSE(bottom.sprite(picture, screen));
        CHECK(across.sprite(picture, screen));
    }

    TEST_CASE("box_precision - clear margins use the visible frame even after a frame change or reload") {
        std::array<std::byte, 8 * 4 * 4> pixels = {};
        for (usize y = 0; y < 4; ++y) {
            for (usize x = 0; x < 8; ++x) {
                if ((x >= 1 && x <= 2 && y >= 1 && y <= 2) || x >= 4) {
                    pixels[(y * 8 + x) * 4 + 3] = std::byte{255};
                }
            }
        }
        auto image = renderer::texture_asset::from_rgba8(8, 4, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(image.has_value());
        std::array<std::byte, 4> white = {};
        white[3] = std::byte{255};
        auto solid = renderer::texture_asset::from_rgba8(1, 1, white, renderer::texture_colour_space::SRGB);
        REQUIRE(solid.has_value());
        assets::asset_slot other = {};
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image.value(), 1);
        picture.uvRect = math::vec4(0, 0, 0.5f, 1);
        box_frame_cache frames = {};
        auto box = region(0.35f, 0.35f, 0.65f, 0.65f);
        box.frames = &frames;
        CHECK(box.sprite(picture, POSE));
        auto background = picture;
        background.texture = publish(other, solid.value(), 2);
        REQUIRE(background.texture.version() == picture.texture.version());
        CHECK_FALSE(box.sprite(background, POSE));    // Same publication version and UVs, different id.
        box.area = region(0.48f, 0.3f, 0.52f, 0.44f).area;
        CHECK(box.sprite(picture, POSE));             // The top of the figure, below a clear margin.
        picture.uvRect = math::vec4(1, 1, 0.5f, 0);
        CHECK_FALSE(box.sprite(picture, POSE));       // A different, opaque frame.
        picture.uvRect = math::vec4(0, 0, 0.5f, 1);
        CHECK(box.sprite(picture, POSE));
        pixels[3] = std::byte{255};
        pixels[(3 * 8 + 3) * 4 + 3] = std::byte{255};
        auto backdrop = renderer::texture_asset::from_rgba8(8, 4, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(backdrop.has_value());
        picture.texture = publish(slot, backdrop.value(), 1);
        CHECK_FALSE(box.sprite(picture, POSE));       // Holes do not make it cease to be a background.
    }

    TEST_CASE("box_precision - an interior drag crossing a face edge takes the mesh but a wall stays out") {
        auto mesh = renderer::mesh_asset::from_geometry(wedge());
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        const auto box = region(0.35f, 0.4f, 0.65f, 0.6f);
        CHECK(box.mesh(model, POSE));
        auto source = wedge();
        source.positions.push_back({0.5f, -0.5f, 0.0f});
        source.indices.insert(source.indices.end(), {1, 3, 2});
        source.submeshIndexCounts = {3, 3};
        source.submeshMaterialSlots = {2, 0};
        auto wall = renderer::mesh_asset::from_geometry(source);
        REQUIRE(wall.has_value());
        model.mesh = publish(slot, wall.value(), 1);
        CHECK_FALSE(box.mesh(model, POSE));
        CHECK_FALSE(box.mesh(model, glm::scale(POSE, math::vec3(-1.0f, 1.0f, 1.0f))));
        CHECK_FALSE(region(0.28f, 0.28f, 0.72f, 0.72f).mesh(model, POSE));  // Corners on the shared diagonal.
        renderer::material_asset invisible = {};
        invisible.desc().alphaMode = renderer::alpha_mode::BLEND;
        invisible.desc().baseColourFactor.a = 0.0f;
        assets::asset_slot surface = {};
        model.materials[0] = publish(surface, invisible, 2);
        CHECK_FALSE(box.mesh(model, POSE));           // Geometry alone decides whether it covers the box.
        model.materials[0] = {};
        CHECK(region(0.65f, 0.7f, 0.7f, 0.8f).mesh(model, POSE));  // Only part two.
    }

    TEST_CASE("box_precision - allow rounding at a diagonal corner without swallowing a real crossing") {
        auto mesh = renderer::mesh_asset::from_geometry(wedge());
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        CHECK_FALSE(region(0.3f, 0.3f, 0.6f, 0.40000004f).mesh(model, POSE));
        CHECK(region(0.3f, 0.3f, 0.6f, 0.4001f).mesh(model, POSE));
    }

    TEST_CASE("box_precision - an upright or flat hairline spans one pixel on solid parts") {
        auto source = wedge();
        source.positions[1] = math::vec3(-0.005f, 0.5f, 0.0f);
        source.positions.push_back({0.5f, -0.5f, 0.0f});
        source.positions.push_back({0.5f, -0.4f, 0.0f});
        source.indices.insert(source.indices.end(), {2, 3, 4});
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        CHECK(region(0.5f, 0.2f, 0.5f, 0.4f).mesh(model, POSE));
        CHECK_FALSE(region(0.51f, 0.2f, 0.51f, 0.4f).mesh(model, POSE));
        auto swap = POSE;
        std::swap(swap[0], swap[1]);
        CHECK(region(0.6f, 0.5f, 0.8f, 0.5f).mesh(model, swap));
    }

    TEST_CASE("box_precision - a compressed mask still uses the original cutout") {
        auto source = wedge();
        source.uv0 = {{0.25f, 0}, {50.25f, 0}, {0.25f, 0}};
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        auto image = split_texture();
        image.set_wrap(renderer::texture_wrap::REPEAT);
        renderer::material_asset material = {};
        assets::asset_slot geometry = {};
        assets::asset_slot surface = {};
        assets::asset_slot texture = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(geometry, mesh.value(), 1);
        model.materials[2] = publish(surface, material, 2);
        material.desc().alphaMode = renderer::alpha_mode::MASK;
        material.desc().alphaCutoff = 0.9f;
        material.desc().textures[0] = publish(texture, image, 3);
        CHECK(region(0.2f, 0.3f, 0.3f, 0.35f).mesh(model, POSE));
        material.desc().alphaCutoff = 0.0f;
        model.colour.a = 0.0f;
        CHECK(region(0.2f, 0.3f, 0.3f, 0.35f).mesh(model, POSE));
    }

    TEST_CASE("box_precision - a receding quad uses reciprocal depth and the nearest clipped blend mip") {
        auto source = wedge();
        source.indices = {0, 1, 2, 1, 3, 2};
        auto image = split_texture();
        image.set_wrap(renderer::texture_wrap::REPEAT);
        renderer::material_asset material = {};
        assets::asset_slot geometry = {};
        assets::asset_slot surface = {};
        assets::asset_slot texture = {};
        renderer::mesh_renderer_component model = {};
        model.materials[2] = publish(surface, material, 2);
        material.desc().alphaMode = renderer::alpha_mode::BLEND;
        material.desc().textures[0] = publish(texture, image, 3);
        const auto crosses = [&](f32 x) {
            auto box = region(x, 0.2f, x, 0.32f);
            box.view.clipFromWorld[2] = math::vec4(0, 0, 0.5f, 1);
            box.view.clipFromWorld[3] = math::vec4(0);
            return box.mesh(model, math::mat4(1.0f));
        };
        // Same projected square, but the right edge lies four times as far away. At x=0.6
        // linear screen interpolation would give u=0.7, on the opaque half.
        source.positions = {{-0.5f, 0.5f, 1}, {2, 2, 4}, {-0.5f, -0.5f, 1}, {2, -2, 4}};
        source.uv0 = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        model.mesh = publish(geometry, mesh.value(), 1);
        CHECK_FALSE(crosses(0.6f));
        CHECK(crosses(0.7f));
        // At the near edge a repeat covers 16 pixels, at the far edge only 1/16 of a pixel.
        source.positions[1] = {8, 8, 16};
        source.positions[3] = {8, -8, 16};
        source.uv0 = {{0, 0}, {50, 0}, {0, 1}, {50, 1}};
        auto repeated = renderer::mesh_asset::from_geometry(source);
        REQUIRE(repeated.has_value());
        model.mesh = publish(geometry, repeated.value(), 1);
        CHECK_FALSE(crosses(0.255f));
        // Stay above the diagonal so only the first triangle can hit. Its first corner is
        // outside the drag and resolves level zero (u=11.32 is clear). Inside the drag the
        // footprint spans 2.4 texels per pixel, so the averaged mip must register the hit.
        CHECK(crosses(0.662f));
        CHECK(crosses(0.745f));  // u=43.04, clear at level zero but covered in the coarse level.
    }

    TEST_CASE("box_precision - magnification keeps a single middle column upright and turned") {
        std::array<std::byte, 64 * 64 * 4> pixels = {};
        for (usize y = 0; y < 64; ++y) {
            pixels[(y * 64 + 31) * 4 + 3] = std::byte{255};
        }
        auto image = renderer::texture_asset::from_rgba8(64, 64, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(image.has_value());
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image.value(), 1);
        auto box = region(0.4375f, 0.32f, 0.55f, 0.34f);
        box.viewportHeight = 1280;  // Ten pixels per texel.
        CHECK(box.sprite(picture, POSE));
        const auto turned = glm::rotate(POSE, glm::radians(45.0f), math::vec3(0, 0, 1));
        box.area = region(0.46f, 0.46f, 0.54f, 0.54f).area;
        CHECK(box.sprite(picture, turned));
    }

    TEST_CASE("box_precision - a one texel diagonal turned level cannot fall between sample rows") {
        std::array<std::byte, 64 * 64 * 4> pixels = {};
        // Leave the upper left clear so the drag also crosses the visible bounds.
        for (usize i = 32; i < 64; ++i) {
            pixels[(i * 64 + i) * 4 + 3] = std::byte{255};
        }
        auto image = renderer::texture_asset::from_rgba8(64, 64, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(image.has_value());
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image.value(), 1);
        const auto turned = glm::rotate(POSE, glm::radians(45.0f), math::vec3(0, 0, 1));
        auto box = region(612.0f / 1280, 619.0f / 1280, 669.0f / 1280, 662.0f / 1280);
        box.viewportHeight = 1280;
        CHECK(box.sprite(picture, turned));
        box.area = region(0.48f, 0.44f, 0.52f, 0.47f).area;
        CHECK_FALSE(box.sprite(picture, turned));
    }

    TEST_CASE("box_precision - a diagonal texel between four clear samples is picked") {
        // The wedge starts at (16, 16) in a 64 pixel view. Each texel spans eight pixels along either
        // axis but only four along the diagonal. (20.5, 20.5) hits (1, 1), all four corners miss it.
        auto source = wedge();
        source.uv0 = {{0.125f, 0.375f}, {1.125f, 1.375f}, {1.125f, -0.625f}};
        auto mesh = renderer::mesh_asset::from_geometry(source);
        CONJURE_REQUIRE_OK(mesh);
        std::array<std::byte, 4 * 4 * 4> pixels = {};
        pixels[(1 * 4 + 1) * 4 + 3] = std::byte{255};
        auto image = renderer::texture_asset::from_rgba8(4, 4, pixels, renderer::texture_colour_space::SRGB);
        CONJURE_REQUIRE_OK(image);
        renderer::material_asset material = {};
        assets::asset_slot geometry = {};
        assets::asset_slot surface = {};
        assets::asset_slot texture = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(geometry, mesh.value(), 1);
        model.materials[2] = publish(surface, material, 2);
        material.desc().alphaMode = renderer::alpha_mode::MASK;
        material.desc().textures[0] = publish(texture, image.value(), 3);
        auto box = region(0.2f, 0.2f, 25.0f / 64, 25.0f / 64);
        box.viewportHeight = 64;
        CHECK(box.mesh(model, POSE));
    }

    TEST_CASE("box_precision - a magnified picture still hits a thin strip at either end of the drag") {
        std::array<std::byte, 8 * 8 * 4> pixels = {};
        pixels[(2 * 8 + 6) * 4 + 3] = std::byte{255};
        auto image = renderer::texture_asset::from_rgba8(8, 8, pixels, renderer::texture_colour_space::SRGB);
        REQUIRE(image.has_value());
        assets::asset_slot texture = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(texture, image.value(), 1);
        auto box = region(0.2f, 0.2f, 0.626f, 0.377f);
        box.viewportHeight = 1024;
        CHECK(box.sprite(picture, POSE));
        box.area.to = math::vec2(0.624f, 0.377f);
        CHECK_FALSE(box.sprite(picture, POSE));
        picture.uvRect = math::vec4(1, 1, 0, 0);
        box.area = region(0.8f, 0.8f, 0.374f, 0.623f).area;
        CHECK(box.sprite(picture, POSE));
    }

    TEST_CASE("box_precision - a blend face can touch just the last pixel of its span") {
        auto mesh = renderer::mesh_asset::from_geometry(wedge());
        CONJURE_REQUIRE_OK(mesh);
        renderer::material_asset material = {};
        material.desc().alphaMode = renderer::alpha_mode::BLEND;
        assets::asset_slot geometry = {};
        assets::asset_slot surface = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(geometry, mesh.value(), 1);
        model.materials[2] = publish(surface, material, 2);
        // At y = 32.5 the sloping edge lies at x = 31.75. Only the centre at 31.5 is inside.
        const auto pose = glm::translate(POSE, math::vec3(1.0f / 128, 0, 0));
        auto box = region(31.0f / 64, 32.0f / 64, 34.0f / 64, 33.0f / 64);
        box.viewportHeight = 64;
        CHECK(box.mesh(model, pose));
        box.area.from.x = 32.0f / 64;
        CHECK_FALSE(box.mesh(model, pose));
    }

    TEST_CASE("box_precision - empty triangle corner and a crossing with no vertex in the box") {
        auto mesh = renderer::mesh_asset::from_geometry(wedge());
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        CHECK_FALSE(region(0.7f, 0.7f, 0.8f, 0.8f).mesh(model, POSE));
        CHECK(region(0.4f, 0.2f, 0.5f, 0.35f).mesh(model, POSE));
        CHECK(region(0.5f, 0.35f, 0.4f, 0.2f).mesh(model, POSE));
        CHECK_FALSE(region(0.3f, 0.3f, 0.35f, 0.35f).mesh(model, POSE));   // background
        const auto flipped = glm::scale(POSE, math::vec3(-1.0f, 2.0f, 1.0f));
        CHECK(region(0.7f, 0.7f, 0.8f, 0.8f).mesh(model, flipped));
        model.layerMask = 0;
        CHECK_FALSE(region(0.0f, 0.0f, 1.0f, 1.0f).mesh(model, POSE));
        model.layerMask = 1;
        slot.object.store(nullptr);
        CHECK_FALSE(region(0.0f, 0.0f, 1.0f, 1.0f).mesh(model, POSE));
    }

    TEST_CASE("box_precision - depth crossings survive but a clipped tip and a collapsed face do not") {
        auto source = wedge();
        source.positions[0].z = -1.0f;
        source.positions[1].z = 1.0f;
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        CHECK(region(0.45f, 0.2f, 0.55f, 0.3f).mesh(model, POSE));
        CHECK_FALSE(region(0.2f, 0.2f, 0.27f, 0.27f).mesh(model, POSE));
        CHECK_FALSE(region(0.73f, 0.2f, 0.8f, 0.27f).mesh(model, POSE));
        CHECK_FALSE(region(0.2f, 0.48f, 0.3f, 0.52f).mesh(model, glm::scale(POSE, math::vec3(1, 0, 1))));
    }

    TEST_CASE("box_precision - the visible part of a face crossing the eye remains pickable") {
        auto source = wedge();
        source.positions[0] = math::vec3(0.0f, 1.5f, -1.0f);
        source.positions[1] = math::vec3(0.5f, 0.5f, 1.0f);
        source.positions[2] = math::vec3(0.0f, -0.5f, 1.0f);
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        assets::asset_slot slot = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(slot, mesh.value(), 1);
        auto edge = region(0.45f, 0.35f, 0.55f, 0.45f);
        // w = z. The far plane is at z = 2, the near plane at z = 0.25.
        edge.view.clipFromWorld[2] = math::vec4(0, 0, -1.0f / 7.0f, 1);
        edge.view.clipFromWorld[3] = math::vec4(0, 0, 2.0f / 7.0f, 0);
        CHECK(edge.mesh(model, math::mat4(1.0f)));
    }

    TEST_CASE("box_precision - cutout reads the assigned slot and second UV set including equality") {
        auto source = wedge();
        source.uv0.assign(3, math::vec2(0.25f));
        source.uv1.assign(3, math::vec2(0.75f));
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        auto image = split_texture();
        renderer::material_asset material = {};
        assets::asset_slot geometry = {};
        assets::asset_slot surface = {};
        assets::asset_slot texture = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(geometry, mesh.value(), 1);
        model.materials[2] = publish(surface, material, 2);
        auto &desc = material.desc();
        desc.alphaMode = renderer::alpha_mode::MASK;
        desc.textures[0] = publish(texture, image, 3);
        const auto edge = region(0.4f, 0.2f, 0.5f, 0.35f);
        CHECK_FALSE(edge.mesh(model, POSE));
        desc.textureUvSets[0] = 1;
        model.colour.a = 0.5f;
        CHECK(edge.mesh(model, POSE));
        desc.baseColourFactor.a = 0.9f;
        CHECK_FALSE(edge.mesh(model, POSE));
        desc.alphaMode = renderer::alpha_mode::BLEND;
        CHECK(edge.mesh(model, POSE));
        desc.baseColourFactor.a = 0.0f;
        CHECK_FALSE(edge.mesh(model, POSE));
        desc.alphaMode = renderer::alpha_mode::SOLID;
        CHECK(edge.mesh(model, POSE));
        // Keep the whole material visible so only the sampled texel can rule the face out.
        desc.alphaMode = renderer::alpha_mode::BLEND;
        desc.baseColourFactor.a = 1.0f;
        desc.textureUvSets[0] = 0;
        CHECK_FALSE(edge.mesh(model, POSE));
    }

    TEST_CASE("box_precision - interpolates vertex opacity inside the part of a face being selected") {
        auto source = wedge();
        source.colours.assign(3, math::vec4(1.0f));
        source.colours[0].a = 0.0f;
        auto mesh = renderer::mesh_asset::from_geometry(source);
        REQUIRE(mesh.has_value());
        renderer::material_asset material = {};
        material.desc().alphaMode = renderer::alpha_mode::MASK;
        assets::asset_slot geometry = {};
        assets::asset_slot surface = {};
        renderer::mesh_renderer_component model = {};
        model.mesh = publish(geometry, mesh.value(), 1);
        model.materials[2] = publish(surface, material, 2);
        CHECK_FALSE(region(0.2f, 0.2f, 0.3f, 0.3f).mesh(model, POSE));
        CHECK(region(0.65f, 0.2f, 0.8f, 0.3f).mesh(model, POSE));
    }

    TEST_CASE("box_precision - sprite frame holes and tint follow changes without moving the box") {
        auto image = split_texture();
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image, 1);
        const auto edge = region(0.2f, 0.3f, 0.4f, 0.7f);
        CHECK_FALSE(edge.sprite(picture, POSE));
        CHECK(region(0.2f, 0.3f, 0.6f, 0.7f).sprite(picture, POSE));
        picture.uvRect = math::vec4(1.0f, 0.0f, 0.0f, 1.0f);
        CHECK(edge.sprite(picture, POSE));
        picture.colour.a = 0.49f / 255.0f;
        CHECK_FALSE(edge.sprite(picture, POSE));
        CHECK(region(0.2f, 0.2f, 0.8f, 0.8f).sprite(picture, POSE));  // wholly enclosed
        picture.colour.a = 0.51f / 255.0f;
        CHECK(edge.sprite(picture, POSE));
        picture.uvRect = math::vec4(0.0f, 0.0f, 0.5f, 1.0f);
        CHECK_FALSE(edge.sprite(picture, POSE));
        slot.object.store(nullptr);
        CHECK(edge.sprite(picture, POSE));                          // unpublished texture draws white
        picture.texture = publish(slot, image, 1);
        CHECK_FALSE(edge.sprite(picture, POSE));
    }

    TEST_CASE("box_precision - screen pictures use top-left pixels at the current size and ignore camera depth") {
        auto image = split_texture();
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image, 1);
        picture.size = math::vec2(40.0f, 20.0f);
        const auto pose = glm::translate(math::mat4(1.0f), math::vec3(40.0f, 15.0f, 200.0f));
        auto edge = region(0.5f, 0.0f, 0.6f, 0.1f);
        CHECK_FALSE(edge.sprite(picture, pose));
        picture.space = renderer::sprite_space::SCREEN;
        CHECK(edge.sprite(picture, pose));
        CHECK_FALSE(region(0.15f, 0.0f, 0.25f, 0.1f).sprite(picture, pose));
        CHECK(region(0.55f, 0.0f, 0.55f, 0.12f).sprite(picture, pose));
        edge.viewportHeight = 200;
        CHECK_FALSE(edge.sprite(picture, pose));
        CHECK(region(0.599f, 0.12f, 0.6001f, 0.121f).sprite(picture, pose));
    }

    TEST_CASE("box_precision - a sprite uses the source wrap and the nearest screen mip") {
        auto image = split_texture();
        assets::asset_slot slot = {};
        renderer::sprite_component picture = {};
        picture.texture = publish(slot, image, 1);
        auto edge = region(0.2f, 0.3f, 0.4f, 0.7f);
        picture.uvRect = math::vec4(-0.25f, 0.0f, -0.25f, 1.0f);
        image.set_wrap(renderer::texture_wrap::REPEAT);
        CHECK(edge.sprite(picture, POSE));
        image.set_wrap(renderer::texture_wrap::MIRROR);
        CHECK_FALSE(edge.sprite(picture, POSE));
        image.set_wrap(renderer::texture_wrap::CLAMP);
        CHECK_FALSE(edge.sprite(picture, POSE));
        picture.uvRect = math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        CHECK_FALSE(edge.sprite(picture, POSE));
        edge.viewportHeight = 2;
        CHECK(edge.sprite(picture, POSE));                         // the 1x1 mip mixes both texels
    }
}
#endif
