#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"

#include "renderer/culling.h"
#include "renderer/passes/passes.h"
#include "renderer/ribbon_batch.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/renderer/camera.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/sprite_batch.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {
    struct stroke {
        render_scene scene = {};
        render_view view = {};
        frame_view_state frame = {};
        ribbon_batch batch = {};

        stroke() {
            view.cameraData.projection = projection_type::ORTHOGRAPHIC;
            frame.view = &view;
            frame.frustum = frustum_from_clip(clip_from_view(view.cameraData, 1.0f));
            scene.ribbonPoints = {{{-1, 0, -4}, 0.0f}, {{1, 0, -4}, 1.0f}};
            auto &line = scene.ribbons.emplace_back();
            line.count = 2;
            line.startWidth = 0.5f;
            line.endWidth = 0.5f;
        }

        void draw() {
            batch.build(scene, frame);
            for (const auto index : batch.indices()) {
                REQUIRE(index < batch.vertices().size());
            }
        }
    };
}

TEST_SUITE("renderer/ribbon_batch") {

    TEST_CASE("ribbon_batch - widths and colours follow progress and each open cap rounds independently") {
        stroke picture = {};
        auto &line = picture.scene.ribbons.front();
        line.count = 3;
        line.startColour = math::vec4(1, 0, 0, 1);
        line.endColour = math::vec4(0, 0, 1, 0);
        line.endWidth = 1.5f;
        picture.scene.ribbonPoints = {{{-1, 0, -4}, 0.0f}, {{-0.5f, 0, -4}, 0.25f}, {{1, 0, -4}, 1.0f}};
        picture.draw();
        const auto vertices = picture.batch.vertices();
        REQUIRE(vertices.size() == 6);
        REQUIRE(picture.batch.indices().size() == 12);
        CHECK(glm::distance(vertices[0].position, vertices[1].position) == 0.5f);
        CHECK(glm::distance(vertices[2].position, vertices[3].position) == 0.75f);
        CHECK(glm::distance(vertices[4].position, vertices[5].position) == 1.5f);
        CHECK(vertices[0].colour == 0xff0000ffu);
        CHECK(vertices[2].colour == 0xbf4000bfu);
        CHECK(vertices[4].colour == 0x00ff0000u);
        CHECK(vertices[2].uv.x == 0.25f);
        for (const bool first : {true, false}) {
            line.roundStart = first;
            line.roundEnd = !first;
            picture.draw();
            const auto rounded = picture.batch.vertices();
            REQUIRE(picture.batch.indices().size() > 12);
            const auto ends = std::ranges::minmax_element(rounded, {}, [](const auto &v) { return v.position.x; });
            CONJURE_CHECK_APPROX(ends.min->position.x, first ? -1.25f : -1.0f);
            CONJURE_CHECK_APPROX(ends.max->position.x, first ? 1.0f : 1.75f);
        }
    }

    TEST_CASE("ribbon_batch - closed paths share the closing edge without end caps") {
        stroke picture = {};
        auto &line = picture.scene.ribbons.front();
        line.closed = true;
        line.roundStart = true;
        line.roundEnd = true;
        picture.draw();
        CHECK(picture.batch.indices().empty());
        picture.scene.ribbonPoints = {
          {{-1, -1, -4}, 0.0f}, {{1, -1, -4}, 0.3f}, {{1, 1, -4}, 0.7f}, {{-1, 1, -4}, 1.0f},
        };
        line.count = 4;
        picture.draw();
        const auto indices = picture.batch.indices();
        REQUIRE(indices.size() == 24);
        CHECK(picture.batch.vertices().size() == 8);
        CHECK(indices[18] == 6);
        CHECK(indices[20] == 0);
        CHECK(indices[23] == 1);
    }

    TEST_CASE("ribbon_batch - even a short sharp turn has a shared inside vertex and no spike") {
        stroke picture = {};
        picture.scene.ribbons.front().count = 3;
        picture.scene.ribbonPoints = {{{-1, 0, -4}, 0.0f}, {{0, 0, -4}, 0.9f}, {{-0.1f, 0.01f, -4}, 1.0f}};
        picture.draw();
        const auto vertices = picture.batch.vertices();
        const auto indices = picture.batch.indices();
        REQUIRE(vertices.size() == 7);
        REQUIRE(indices.size() == 15);
        const auto inside = indices[2];
        CHECK(std::ranges::find(indices.subspan(3, 6), inside) != indices.subspan(3, 6).end());
        CHECK(std::ranges::find(indices.last(6), inside) != indices.last(6).end());
        for (const auto &vertex : vertices) {
            CHECK(glm::distance(vertex.position, math::vec3(0, 0, -4)) <= 1.1f);
            CHECK(std::abs(vertex.position.y) <= 0.26f);
        }
    }

    TEST_CASE("ribbon_batch - perspective faces each eye while Flat stays in XY") {
        stroke picture = {};
        picture.view.cameraData.projection = projection_type::PERSPECTIVE;
        picture.view.cameraPosition = math::vec3(0, 2, 0);
        picture.draw();
        REQUIRE(picture.batch.vertices().size() == 4);
        const auto first = picture.batch.vertices()[0].position;
        CHECK(first.z < -4.0f);
        picture.view.cameraPosition.y = -2.0f;
        picture.draw();
        REQUIRE(picture.batch.vertices().size() == 4);
        CHECK(picture.batch.vertices()[0].position.z > -4.0f);
        picture.scene.ribbons.front().flat = true;
        picture.draw();
        REQUIRE(picture.batch.vertices().size() == 4);
        CONJURE_CHECK_APPROX(picture.batch.vertices()[0].position, math::vec3(-1.0f, 0.25f, -4.0f));
    }

    TEST_CASE("ribbon_batch - a receding stroke retains its width along both eye rays") {
        stroke picture = {};
        picture.view.cameraData.projection = projection_type::PERSPECTIVE;
        picture.scene.ribbonPoints = {{{0, 1, -2}, 0.0f}, {{0, 1, -8}, 1.0f}};
        picture.frame.frustum = frustum_from_clip(clip_from_view(picture.view.cameraData, 1.0f));
        picture.draw();
        const auto vertices = picture.batch.vertices();
        REQUIRE(vertices.size() == 4);
        CONJURE_CHECK_APPROX(vertices[0].position, math::vec3(0.25f, 1, -2));
        CONJURE_CHECK_APPROX(vertices[2].position, math::vec3(0.25f, 1, -8));
    }

    TEST_CASE("ribbon_batch - crossing spans survive the frustum and a changed radial limit") {
        stroke picture = {};
        picture.scene.ribbonPoints = {{{-12, 0, -4}, 0.0f}, {{12, 0, -4}, 1.0f}};
        picture.frame.farLimit = radial_far_limit{.distance = 4.0f};
        picture.draw();
        REQUIRE(picture.batch.indices().size() == 6);
        // The limit counts from the sphere round a span, so only a short one lies beyond it here.
        picture.scene.ribbonPoints = {{{-1, 0, -4}, 0.0f}, {{1, 0, -4}, 1.0f}};
        picture.draw();
        REQUIRE(picture.batch.indices().size() == 6);
        picture.frame.farLimit->distance = 2.0f;
        picture.draw();
        CHECK(picture.batch.indices().empty());
        picture.frame.farLimit->distance = 3.9f;
        picture.draw();
        CHECK(picture.batch.indices().size() == 6);
    }

    TEST_CASE("ribbon_batch - warm moving paths merge after sprite ties without allocating") {
        stroke picture = {};
        auto &line = picture.scene.ribbons.front();
        line.order = 1;
        auto &sprites = picture.scene.sprites;
        sprites.resize(3);
        sprites[0].order = 1;
        sprites[1].order = 2;
        sprites[2].layer = 1;
        sprite_batcher batcher = {};
        batcher.build(sprites);
        const auto render = [&] {
            picture.frame.ownWorldRuns = false;
            picture.batch.build(picture.scene, picture.frame);
            picture.batch.merge(picture.frame, picture.scene, batcher, batcher.indices(), 12, 18);
        };
        render();
        render();
        const auto &runs = picture.frame.worldRuns;
        REQUIRE(runs.size() == 3);
        CHECK(runs[0].firstIndex == 0);
        CHECK(runs[0].indexCount == 6);
        CHECK(runs[1].firstIndex == 18);
        CHECK(picture.batch.first_vertex(runs[1]) == 12);
        CHECK(runs[2].firstIndex == 6);
        CHECK(runs[2].indexCount == 12);
        allocation_scope scope = {};
        render();
        picture.scene.ribbonPoints.front().position.x = -2.0f;
        render();
        CHECK(scope.allocation_count() == 0);
        REQUIRE(picture.batch.vertices().size() == 4);
        CHECK(picture.batch.vertices().front().position.x == -2.0f);
    }
}
