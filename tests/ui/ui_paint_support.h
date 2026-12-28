#pragma once

#include "conjure/testing/doctest.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "text_test_support.h"
#include "ui_test_support.h"

#include "conjure/ui/context.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/providers.h"
#include "conjure/ui/ui_document.h"
#include "ui/elements/elements.h"
#include "ui/input_router.h"
#include "ui/layout.h"
#include "ui/paint.h"

#include "conjure/core/math.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Shared by the element, layout, paint and pointer tests: a screen document written inline, a font provider holding
// the hand-built test font, an image provider of fixed sizes, and a rig that runs step 4's layout and paint for one
// GAME context the way the runtime does (the pool's frame, then layout, then paint) with the fake glyph rasteriser.

namespace conjure::ui::testing {

    /// <summary>
    /// A SCREEN document whose root panel (id 1, transparent, filling the surface) holds 'children' (JSON nodes,
    /// comma-separated, ids 2-99); its contract declares the event "Clicked".
    /// </summary>
    [[nodiscard]] inline std::string screen_json(std::string_view children, std::string_view routes = {}) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 100,
            "nextMemberId": 10, "contract": {"name": "TestScreen", "properties": [],
            "events": [{"id": 1, "name": "Clicked", "payload": []}]},
            "root": {"id": 1, "type": "panel", "name": "Root", "children": [)";
        text += children;
        text += R"(]}, "bindings": [], "routes": [)";
        text += routes;
        text += "]}";
        return text;
    }

    /// <summary>
    /// A node of a FIXED size at a POINT of its parent; 'extra' adds members ("\"colour\": [1, 0, 0, 1]").
    /// </summary>
    [[nodiscard]] inline std::string fixed_node(
      u32 id,
      std::string_view type,
      math::vec4 place,
      std::string_view extra = {},
      std::string_view children = {}
    ) {
        std::string text = "{\"id\": " + std::to_string(id) + ", \"type\": \"" + std::string(type) +
          "\", \"name\": \"N" + std::to_string(id) + "\", \"layout\": {\"pivot\": [0, 0], \"x\": {\"anchor\": 0, " +
          "\"position\": " + std::to_string(place.x) + ", \"size\": {\"mode\": \"FIXED\", \"value\": " +
          std::to_string(place.z) + "}}, \"y\": {\"anchor\": 0, \"position\": " + std::to_string(place.y) +
          ", \"size\": {\"mode\": \"FIXED\", \"value\": " + std::to_string(place.w) + "}}}";
        if (!extra.empty()) {
            text += ", ";
            text += extra;
        }
        if (!children.empty()) {
            text += ", \"children\": [";
            text += children;
            text += "]";
        }
        text += "}";
        return text;
    }

    /// <summary>
    /// The test font for every label, or no family at all ('resolves' false: labels draw the tofu family).
    /// </summary>
    class test_fonts final : public font_provider {
        public:
            text::font_family family = {};
            bool resolves = true;

        public:
            [[nodiscard]] const text::font_family *find_family(assets::asset_id) const noexcept override {
                return resolves ? &family : nullptr;
            }
    };

    /// <summary>
    /// Image sizes by asset id; an image not listed is not loaded yet.
    /// </summary>
    class test_images final : public image_metrics_provider {
        public:
            std::vector<std::pair<assets::asset_id, image_metrics>> known = {};

        public:
            [[nodiscard]] std::optional<image_metrics> find_image(assets::asset_id image) const noexcept override {
                for (const auto &[id, metrics] : known) {
                    if (id == image) {
                        return metrics;
                    }
                }
                return std::nullopt;
            }
    };

    /// <summary>
    /// The instance handle the rig gives its n-th tree.
    /// </summary>
    [[nodiscard]] inline instance_handle rig_instance(u32 slot) {
        return instance_handle{(static_cast<u32>(GAME_CONTEXT) << INSTANCE_SLOT_BITS) | slot, 1};
    }

    /// <summary>
    /// Step 4's layout and paint for one GAME context, with the fake rasteriser installed for the rig's life; after
    /// paint the router forgets a press its button lost.
    /// </summary>
    class paint_rig {
        public:
            text::testing::scoped_fake_rasteriser fake = {};
            ui_import_fixture documents = {};
            text::layout_cache layouts = text::layout_cache(64);
            text::glyph_pool pool;
            test_fonts fonts = {};
            test_images images = {};
            ui_context context = ui_context(GAME_CONTEXT, {});
            detail::painter painter = {};
            detail::input_router router = {};
            draw_data out = {};
            std::vector<detail::element_tree> trees = {};
            std::vector<detail::element_tree *> presented = {};
            u32 layoutsRun = 0;

            detail::pointer_state pointer = {};

        public:
            paint_rig() :
                paint_rig(text::glyph_pool_desc{}) {}

            explicit paint_rig(const text::glyph_pool_desc &poolDesc) :
                pool(poolDesc) {
                text::testing::text_import_fixture fontFixture = {};
                fonts.family = fontFixture.family_of(conjure::testing::make_ligature_font());
            }

        public:
            /// <summary>
            /// Imports a document and presents an instance of it above the ones before; returns its tree.
            /// </summary>
            detail::element_tree &show(std::string_view json) {
                const assets::imported_asset cooked = documents.cook("screen.ui.json", json);
                const core::result<ui_document> document = documents.load<ui_document>(cooked.payload);
                REQUIRE(document.has_value());
                trees.emplace_back(rig_instance(static_cast<u32>(trees.size())), document.value().program());
                presented.clear();
                for (detail::element_tree &tree : trees) {
                    presented.push_back(&tree);
                }
                return trees.back();
            }

            /// <summary>
            /// One frame of step 4 on a surface: the pool's frame, layout of every tree, then paint.
            /// </summary>
            void frame(const math::rect &surface) {
                context.set_surface(surface);
                pool.begin_frame();
                const detail::layout_services layoutServices = {.text = {&layouts, &fonts}, .images = &images};
                for (detail::element_tree &tree : trees) {
                    const detail::layout_frame layoutFrame = detail::layout_frame_of(context, tree);
                    layoutsRun += detail::layout_tree(tree, layoutFrame, layoutServices) ? 1u : 0u;
                }
                const detail::paint_frame paintFrame = {.surface = surface};
                const detail::paint_services paintServices = {.layouts = &layouts, .pool = &pool, .fonts = &fonts};
                painter.paint(presented, paintFrame, paintServices, out, router.hits());
                router.forget_lost_press();
            }

            void frame(f32 width = 1920.0f, f32 height = 1080.0f) {
                frame(math::rect{.min = math::vec2(0.0f), .max = math::vec2(width, height)});
            }

            /// <summary>
            /// Step 1 for one event, as the runtime routes it.
            /// </summary>
            [[nodiscard]] detail::route_outcome route(const platform::event &event) {
                pointer.observe(event);
                return router.route(event, pointer);
            }

            [[nodiscard]] bool captures_pointer() const {
                return router.captures_pointer(pointer);
            }

            /// <summary>
            /// The draw commands of one material.
            /// </summary>
            [[nodiscard]] std::vector<draw_command> commands_of(draw_material material) const {
                std::vector<draw_command> found = {};
                for (const draw_command &command : out.commands) {
                    if (command.material == material) {
                        found.push_back(command);
                    }
                }
                return found;
            }

            /// <summary>
            /// The quads drawn with one material.
            /// </summary>
            [[nodiscard]] u32 quads_of(draw_material material) const {
                u32 quads = 0;
                for (const draw_command &command : commands_of(material)) {
                    quads += command.indexCount / 6;
                }
                return quads;
            }

            /// <summary>
            /// The pixel rectangle of the quad whose first index is 'firstIndex'.
            /// </summary>
            [[nodiscard]] math::rect quad_rect(u32 firstIndex) const {
                const u32 base = out.indices[firstIndex];
                return math::rect{.min = out.vertices[base].position, .max = out.vertices[base + 2].position};
            }

            [[nodiscard]] math::rect quad_uv(u32 firstIndex) const {
                const u32 base = out.indices[firstIndex];
                return math::rect{.min = out.vertices[base].uv, .max = out.vertices[base + 2].uv};
            }
    };

    [[nodiscard]] inline platform::event pointer_at(f32 x, f32 y) {
        return platform::mouse_move_event{.position = math::vec2(x, y)};
    }

    [[nodiscard]] inline platform::event left_button(platform::button_action action) {
        return platform::mouse_button_event{.button = platform::mouse_button::LEFT, .action = action};
    }
}
