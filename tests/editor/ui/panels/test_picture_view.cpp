#include "conjure/testing/doctest.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
#include "editor/ui/panels/picture_view.h"

namespace conjure::editor::ui {

    TEST_SUITE("editor/picture_view") {

        TEST_CASE("picture_view - zoom anchors the pixel and pan stops at the edges") {
            picture_view view = {};
            const kit::rect area = {{10, 20}, {546, 556}};
            view.resize(area, {1024, 1024}, 12);
            CHECK(view.image.scale == 0.5f);
            CHECK(view.image.origin == math::vec2(22, 32));
            const math::vec2 pointer(186, 352);
            view.zoom(1.0f, pointer);
            CHECK(view.pixel_at(pointer) == math::uvec2(328, 640));
            CHECK_FALSE(view.pixel_at({9, 32}).has_value());
            view.zoom(64.0f, pointer);
            CHECK(view.image.scale == 32.0f);
            CHECK(view.pixel_at(pointer) == math::uvec2(328, 640));
            view.pan({99999, -99999});
            CHECK(view.image.origin == math::vec2(10, 556 - 32768));
            view.resize(area, {1024, 1024}, 12);
            CHECK(view.image.origin == math::vec2(10, 556 - 32768));
            view.fit();
            CHECK(view.image.origin == math::vec2(22, 32));
            view.resize(area, {32, 16}, 18);
            CHECK(view.image.scale == 1.0f);
            CHECK_FALSE(view.pixel_at(view.image.at(32, 0)).has_value());
        }

        TEST_CASE("picture_view - margins and gutters stay outside the frame at every zoom") {
            const renderer::sprite_grid grid = {.columns = 2, .rows = 2, .width = 40, .height = 40,
                                                .margin = 4, .spacing = 6};
            for (const f32 scale : {0.5f, 1.0f, 2.5f, 32.0f}) {
                picture_view view = {};
                view.resize({{0, 0}, {54, 54}}, {100, 100}, 2);
                view.zoom(scale, {27, 27});
                const auto &image = view.image;
                CHECK_FALSE(image.cell_at(grid, image.at(2, 2)).has_value());
                CHECK_FALSE(image.cell_at(grid, image.at(48, 50)).has_value());
                CHECK_FALSE(image.cell_at(grid, image.at(52, 46)).has_value());
                CHECK_FALSE(image.cell_at(grid, image.at(94, 54)).has_value());
                CHECK(image.cell_at(grid, {27, 27}) == 3u);
                CHECK(image.cell(grid, 3).min == math::vec2(27, 27));
                CHECK(view.pixel_at({27, 27}) == math::uvec2(50, 50));
            }
        }
    }
}
#endif
