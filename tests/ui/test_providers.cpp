#include "conjure/testing/doctest.h"
#include "ui_test_support.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/providers.h"
#include "conjure/ui/ui_document.h"
#include "ui/elements/elements.h"
#include "ui/layout.h"

#include "conjure/core/math.h"
#include "conjure/text/text_layout.h"

#include <optional>
#include <string>

// providers.h (docs/design/19_ui_system.md 11.2, 13.2): layout sizes images through the image-metrics provider the
// engine installs, never through a renderer type, so these cases also run where the renderer is not built. The
// provider here is a test-local fake.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    class providers_test_images final : public image_metrics_provider {
        public:
            std::optional<image_metrics> bar = std::nullopt;

        public:
            [[nodiscard]] std::optional<image_metrics> find_image(assets::asset_id image) const noexcept override {
                return image == BAR_ID ? bar : std::nullopt;
            }
    };

    class providers_test_fonts final : public font_provider {
        public:
            text::font_family family = {};
            mutable std::optional<assets::asset_id> asked = std::nullopt;
            bool resolves = true;

        public:
            [[nodiscard]] const text::font_family *find_family(assets::asset_id id) const noexcept override {
                asked = id;
                return resolves ? &family : nullptr;
            }
    };

    // A root panel holding a FIT image at (10, 20) and a FIXED 40 x 30 image beside it, both of bar.png.
    [[nodiscard]] detail::element_tree providers_test_tree(ui_import_fixture &fixture) {
        const std::string json = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 4,
            "nextMemberId": 1, "contract": {"name": "Images", "properties": [], "events": []},
            "root": {"id": 1, "type": "panel", "name": "Root", "children": [
              {"id": 2, "type": "image", "name": "Fit", "image": "assets://ui/bar.png", "layout": {"pivot": [0, 0],
               "x": {"anchor": 0, "position": 10}, "y": {"anchor": 0, "position": 20}}},
              {"id": 3, "type": "image", "name": "Fixed", "image": "assets://ui/bar.png", "layout": {"pivot": [0, 0],
               "x": {"anchor": 0, "position": 100, "size": {"mode": "FIXED", "value": 40}},
               "y": {"anchor": 0, "position": 20, "size": {"mode": "FIXED", "value": 30}}}}]},
            "bindings": [], "routes": []})";
        const assets::imported_asset cooked = fixture.cook("images.ui.json", json);
        const core::result<ui_document> document = fixture.load<ui_document>(cooked.payload);
        REQUIRE(document.has_value());
        return detail::element_tree(instance_handle{(1u << INSTANCE_SLOT_BITS) | 1u, 1}, document.value().program());
    }

    [[nodiscard]] math::rect providers_test_surface(f32 width, f32 height) {
        return math::rect{.min = math::vec2(0.0f), .max = math::vec2(width, height)};
    }
}

TEST_SUITE("ui/providers") {

    TEST_CASE("providers - an image is laid out at its texture's size through the provider, times the scale") {
        ui_import_fixture fixture = {};
        detail::element_tree tree = providers_test_tree(fixture);
        providers_test_images images = {};
        images.bar = image_metrics{.width = 64, .height = 32};
        const detail::layout_services services = {.images = &images};

        const math::rect reference = providers_test_surface(1920.0f, 1080.0f);
        REQUIRE(detail::layout_tree(tree, {.surface = reference, .scale = 1.0f}, services));
        CHECK(tree.elements()[1].rect == math::rect{.min = {10.0f, 20.0f}, .max = {74.0f, 52.0f}});
        CHECK(tree.elements()[2].rect == math::rect{.min = {100.0f, 20.0f}, .max = {140.0f, 50.0f}});

        const math::rect doubled = providers_test_surface(3840.0f, 2160.0f);
        REQUIRE(detail::layout_tree(tree, {.surface = doubled, .scale = 2.0f}, services));
        CHECK(tree.elements()[1].rect == math::rect{.min = {20.0f, 40.0f}, .max = {148.0f, 104.0f}});
        CHECK(tree.elements()[2].rect == math::rect{.min = {200.0f, 40.0f}, .max = {280.0f, 100.0f}});
    }

    TEST_CASE("providers - an image not loaded yet measures nothing and is laid out again once its size is known") {
        ui_import_fixture fixture = {};
        detail::element_tree tree = providers_test_tree(fixture);
        providers_test_images images = {};
        const detail::layout_services services = {.images = &images};
        const detail::layout_frame frame = {.surface = providers_test_surface(1920.0f, 1080.0f), .scale = 1.0f};

        REQUIRE(detail::layout_tree(tree, frame, services));
        CHECK(tree.elements()[1].rect.size() == math::vec2(0.0f));
        CHECK(tree.elements()[2].rect.size() == math::vec2(40.0f, 30.0f));
        CHECK(tree.needs_layout(frame.surface, frame.scale));

        // Still loading: asked again each layout.
        CHECK(detail::layout_tree(tree, frame, services));
        CHECK(tree.elements()[1].rect.size() == math::vec2(0.0f));

        images.bar = image_metrics{.width = 64, .height = 32, .colourSpace = image_colour_space::LINEAR};
        CHECK(detail::layout_tree(tree, frame, services));
        CHECK(tree.elements()[1].rect.size() == math::vec2(64.0f, 32.0f));
        CHECK_FALSE(tree.needs_layout(frame.surface, frame.scale));
        CHECK_FALSE(detail::layout_tree(tree, frame, services));
    }

    TEST_CASE("providers - with no provider a FIT image measures nothing until one is installed") {
        ui_import_fixture fixture = {};
        detail::element_tree tree = providers_test_tree(fixture);
        const detail::layout_frame frame = {.surface = providers_test_surface(1280.0f, 720.0f), .scale = 2.0f / 3.0f};

        REQUIRE(detail::layout_tree(tree, frame, {}));
        CHECK(tree.elements()[1].rect.size() == math::vec2(0.0f));
        CHECK(tree.elements()[2].rect.size().x == doctest::Approx(40.0f * 2.0f / 3.0f));
        CHECK(tree.elements()[2].rect.size().y == doctest::Approx(20.0f));
        CHECK_FALSE(tree.needs_layout(frame.surface, frame.scale));

        // Installing a provider drops the measures, and the image takes its texture's size.
        providers_test_images images = {};
        images.bar = image_metrics{.width = 64, .height = 32};
        tree.invalidate_content();
        REQUIRE(detail::layout_tree(tree, frame, {.images = &images}));
        CHECK(tree.elements()[1].rect.size().x == doctest::Approx(64.0f * 2.0f / 3.0f));
        CHECK(tree.elements()[1].rect.size().y == doctest::Approx(32.0f * 2.0f / 3.0f));
    }

    TEST_CASE("providers - a FIT image with no image measures nothing and leaves its tree steady") {
        ui_import_fixture fixture = {};
        const std::string json = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 3,
            "nextMemberId": 1, "contract": {"name": "Blank", "properties": [], "events": []},
            "root": {"id": 1, "type": "panel", "name": "Root", "children": [
              {"id": 2, "type": "image", "name": "Fit", "layout": {"pivot": [0, 0],
               "x": {"anchor": 0, "position": 10}, "y": {"anchor": 0, "position": 20}}}]},
            "bindings": [], "routes": []})";
        const assets::imported_asset cooked = fixture.cook("blank.ui.json", json);
        const core::result<ui_document> document = fixture.load<ui_document>(cooked.payload);
        REQUIRE(document.has_value());
        detail::element_tree tree(instance_handle{(1u << INSTANCE_SLOT_BITS) | 1u, 1}, document.value().program());
        providers_test_images images = {};
        const detail::layout_frame frame = {.surface = providers_test_surface(1920.0f, 1080.0f), .scale = 1.0f};

        REQUIRE(detail::layout_tree(tree, frame, {.images = &images}));
        CHECK(tree.elements()[1].rect.size() == math::vec2(0.0f));
        CHECK_FALSE(detail::layout_tree(tree, frame, {.images = &images}));
    }

    TEST_CASE("providers - a family resolves through the font provider, and to the tofu family when it finds none") {
        const text::font_family &tofu = detail::resolve_family(nullptr, BAR_ID);
        CHECK(tofu.is_tofu());

        providers_test_fonts fonts = {};
        CHECK(&detail::resolve_family(&fonts, BAR_ID) == &fonts.family);
        CHECK(fonts.asked == BAR_ID);

        // A label with no font of its own asks for the null id: the provider answers with ui.default_font.
        CHECK(&detail::resolve_family(&fonts, {}) == &fonts.family);
        REQUIRE(fonts.asked.has_value());
        CHECK(fonts.asked->is_null());

        fonts.resolves = false;
        CHECK(&detail::resolve_family(&fonts, BAR_ID) == &tofu);
    }
}
