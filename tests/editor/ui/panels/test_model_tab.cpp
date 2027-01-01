#include "conjure/testing/doctest.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor_test_support.h"
#include "gltf_test_builder.h"
#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/kit/typography.h"
#include "editor/ui/panels/model_preview.h"
#include "editor/ui/prefab_screen.h"
#include "editor/ui/scene_overlays.h"
#include "engine/subsystems/renderer_components.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_slot.h"
#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/archetype.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/asset_properties_panel.h"
#include "conjure/renderer/material_asset.h"
#include "conjure/renderer/mesh_asset.h"
#include "conjure/scene/components.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    struct imported_pair {
        editor_test::headless_editor editor{editor_test::one_worker_options()};
        editor_context &context = editor.context();
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        assets::asset_id id = {};

        explicit imported_pair(const char *collision = "none") {
            using testing::gltf_builder::gltf_test_builder;
            gltf_test_builder builder = {};
            const auto paint = builder.add_material({.name = "Blue"});
            const auto cube = builder.add_mesh(gltf_test_builder::cube(0.5f, paint));
            const auto root = builder.add_node({.translation = {3, 0, 0}, .scale = {2, 1, 1}});
            builder.add_node({.mesh = cube, .parent = root});
            builder.add_node({.mesh = cube, .parent = root, .translation = {2, 0, 0}});
            CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://pair.gltf", builder.build_embedded()));
            import_pair(collision, 1.0f);
            const auto file = database.find_by_path("assets://pair.gltf");
            REQUIRE(file.has_value());
            id = *file;
        }

        void import_pair(const char *collision, f32 scale) {
            const auto options = core::json::object({{"collision", collision}, {"scale", scale}});
            (void) editor.ok("asset.import", core::json::object({{"source", "pair.gltf"}, {"options", options}}));
        }

        assets::asset_handle load(assets::asset_id asset) {
            auto handle = manager.load(asset);
            REQUIRE(editor_test::pump_until(editor, [&] { return handle.is_terminal(); }));
            REQUIRE(handle.state() == assets::asset_state::LOADED);
            return handle;
        }
    };
}

TEST_SUITE("editor/model_tab") {
    TEST_CASE("model_tab - Fit frames every corner after orbit pan and zoom at either aspect") {
        model_camera view = {};
        const math::aabb box = {{-11, -1, -8}, {12, 1, 8}};
        for (const f32 aspect : {0.65f, 1.7f}) {
            view.fit(box, aspect);
            const auto &camera = view.camera;
            CHECK(view.fitting);
            CHECK(camera.target() == box.center());
            const auto clip = camera.projection_matrix(aspect) * camera.view_matrix();
            for (const auto point : box.corners()) {
                const auto p = clip * math::vec4(point, 1);
                CHECK(p.w > 0);
                CHECK(std::abs(p.x) < p.w);
                CHECK(std::abs(p.y) < p.w);
            }
            const auto before = camera.position();
            view.move({42, 32}, false, 480, 0);
            CHECK_FALSE(view.fitting);
            CHECK(camera.target() == box.center());
            CHECK(camera.position() != before);
            const f32 distance = glm::distance(camera.target(), camera.position());
            view.move({10, 20}, true, 480, 0);
            CHECK(camera.target() != box.center());
            CHECK(glm::distance(camera.target(), camera.position()) == doctest::Approx(distance));
            view.move({0, 0}, false, 480, 1);
            CHECK(glm::distance(camera.target(), camera.position()) < distance);
            view.fit(box, aspect);
            CHECK(camera.position() == before);
        }
    }

    TEST_CASE("model_tab - visible dirty tabs rotate and leave a live frame and a thirtieth between turns") {
        model_turns turns = {};
        std::vector<usize> frames = {};
        bool dirty = true;
        const auto submit = [&](usize index) {
            if (index == 1 || !dirty) {
                return false;
            }
            frames.push_back(index);
            return true;
        };
        REQUIRE(turns.choose(3, picture_claim::SHARE, 0, submit));
        CHECK_FALSE(turns.choose(3, picture_claim::SHARE, 0.1, submit));
        REQUIRE(turns.choose(3, picture_claim::SHARE, 0.2, submit));
        CHECK_FALSE(turns.choose(3, picture_claim::SHARE, 0.21, submit));
        CHECK_FALSE(turns.choose(3, picture_claim::SHARE, 0.22, submit));
        REQUIRE(turns.choose(3, picture_claim::SHARE, 0.234, submit));
        REQUIRE(turns.choose(3, picture_claim::NONE, 0.235, submit));
        REQUIRE(turns.choose(3, picture_claim::NONE, 0.236, submit));
        CHECK_FALSE(turns.choose(0, picture_claim::NONE, 0.24, submit));
        dirty = false;
        CHECK_FALSE(turns.choose(3, picture_claim::NONE, 0.25, submit));
        const std::vector<usize> expected = {0, 2, 0, 2, 0};
        CHECK(frames == expected);
    }

    TEST_CASE("model_tab - a prefab owns its first picture then shares turns only with a changed model") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Lamp");
        const auto made = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "Lamp"}}));
        auto &context = editor.context();
        CONJURE_REQUIRE_OK(context.open_prefab(core::uuid::parse(made.root()["uuid"].as_string()).value()));
        imgui_frame_scope scope(math::vec2(1280, 960));
        editor_test::ui_kit uiKit;
        prefab_screen screen;
        kit::panel_chrome chrome("Scene", "viewport");
        const auto frame = [&](bool visible) {
            scope.begin_frame();
            {
                const editor_test::kit_frame controls(context);
                (void) screen.begin(context);
                if (visible) {
                    kit::panel_shell shell(chrome);
                    shell.set_window({800, 640});
                    shell.set_flush(true);
                    if (shell.begin()) {
                        screen.draw(context, "viewport", shell);
                    }
                }
                screen.finish(context);
            }
            scope.end_frame();
        };
        const auto claim = [&] { return screen.claim_picture(context, false); };
        CHECK(claim() == picture_claim::RESERVE);
        frame(false);
        CHECK(claim() == picture_claim::RESERVE);
        frame(true);
        frame(true);
        REQUIRE(claim() == picture_claim::SHARE);
        model_turns turns = {};
        usize attempts = 0;
        const auto choose = [&](f64 time, bool dirty) {
            return turns.choose(1, claim(), time, [&](usize) {
                ++attempts;
                return dirty;
            });
        };
        CHECK_FALSE(choose(0.0, false));
        CHECK(choose(0.001, true));
        CHECK_FALSE(choose(0.01, true));
        CHECK_FALSE(choose(0.02, true));
        CHECK(choose(0.04, true));
        CHECK(attempts == 3);

        context.set_value_drag(true);
        CHECK(claim() == picture_claim::RESERVE);
        CHECK_FALSE(choose(0.1, true));
        CHECK_FALSE(choose(0.2, true));
        context.set_value_drag(false);
        context.set_scene_flying(true);
        CHECK(claim() == picture_claim::RESERVE);
        CHECK_FALSE(choose(0.3, true));
        context.set_scene_flying(false);
        CHECK(attempts == 3);
        CHECK(choose(0.301, true));
        frame(false);
        CHECK(claim() == picture_claim::NONE);
        CHECK(choose(0.302, true));

        // A general drag still owns the pointer away from the viewport. The
        // model's own orbit gesture must not block the updates it requested.
        scope.set_mouse({10, 10}, true);
        frame(false);
        scope.set_mouse({90, 10}, true);
        frame(false);
        CHECK(claim() == picture_claim::RESERVE);
        CHECK(screen.claim_picture(context, true) == picture_claim::NONE);
        scope.set_mouse({90, 10}, false);
        frame(false);
        CHECK(claim() == picture_claim::NONE);
    }

    TEST_CASE("model_tab - the grid changes the shadow receiver without covering the model") {
        const math::aabb box = {{100, 2, 3}, {102, 4, 5}};
        const auto plain = model_ground(box, false);
        const auto marked = model_ground(box, true);
        REQUIRE(plain.has_value());
        REQUIRE(marked.has_value());
        CHECK(marked->triangle_count() > plain->triangle_count());
        CHECK(marked->bounds().max.y < box.min.y);
        CHECK(marked->bounds().max.y > plain->bounds().max.y);
        CHECK(marked->bounds().min.x < box.min.x);
        CHECK(marked->bounds().max.x > box.max.x);
    }

    TEST_CASE("model_tab - the ground and its lines are lost in the dark away from the model") {
        const math::aabb box = {{100, 2, 3}, {102, 4, 5}};
        const auto ground = model_ground(box, true);
        REQUIRE(ground.has_value());
        const auto &data = ground->streams();
        const f32 top = ground->bounds().max.y;
        // The lightest line and the lightest ground at a distance, in the model's largest measure.
        const auto lightest = [&](f32 from, f32 to, bool line) {
            u32 found = 0;
            for (usize index = 0; index < data.positions.size(); ++index) {
                const math::vec3 way = (data.positions[index] - box.center()) / 2.0f;
                const f32 away = std::hypot(way.x, way.z);
                if (away >= from && away <= to && (data.positions[index].y == top) == line) {
                    found = std::max(found, (data.attributes[index].colour >> 8u) & 0xFFu);
                }
            }
            return found;
        };
        CHECK(lightest(0.0f, 1.0f, true) > lightest(0.0f, 1.0f, false) + 40u);
        CHECK(lightest(2.61f, 9.0f, false) * 2 < lightest(0.0f, 1.0f, false));
        CHECK(lightest(2.55f, 9.0f, true) <= lightest(2.55f, 9.0f, false) + 2u);
    }

    TEST_CASE("model_tab - the picture has its own exposure and background, whatever the project's are") {
        const model_camera whole = {};
        const auto view = model_view(whole.camera);
        // A project with a fixed exposure for a bright sun would show its models black.
        CHECK(has_flag(view.settingsOverride, renderer::view_settings_override_flags::POST_PROCESS));
        CHECK(has_flag(view.settingsOverride, renderer::view_settings_override_flags::SSAO));
        // And a picture drawn once must not wait for the eye to adapt.
        CHECK(view.postProcess.exposure == renderer::exposure_mode::MANUAL);
        CHECK(view.ssao == renderer::ssao_settings{});
        // The ground ends in the picture's own background, not in the panel's.
        CHECK_FALSE(has_flag(view.flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
        CHECK(has_flag(view.flags, renderer::view_flags::ISOLATED_SHADOWS));
        CHECK(view.cameraPosition == whole.camera.position());
    }

    TEST_CASE("model_tab - Fit goes as near as the model's own points allow") {
        // A flat diamond: its box has four corners where the model has nothing.
        renderer::mesh_geometry shape = {};
        shape.positions = {{-10, 0, 0}, {0, 0, 10}, {10, 0, 0}, {0, 0, -10}};
        shape.normals.assign(4, math::vec3(0, 1, 0));
        shape.indices = {0, 1, 2, 0, 2, 3};
        auto mesh = renderer::mesh_asset::from_geometry(shape, "Diamond");
        CONJURE_REQUIRE_OK(mesh);
        assets::asset_slot slot = {};
        slot.id = core::uuid(1, 1);
        slot.object.store(&mesh.value());
        slot.version.fetch_add(1);
        slot.state.store(assets::asset_state::LOADED);
        std::vector<model_instance> parts(1);
        parts.front().matrix = glm::translate(math::mat4(1.0f), math::vec3(5, 0, 0));
        parts.front().surface.mesh = assets::asset_ref<renderer::mesh_asset>(slot.id, &slot);
        REQUIRE(parts.front().surface.mesh.get() != nullptr);
        const math::aabb box = {{-5, 0, -10}, {15, 0, 10}};
        for (const f32 aspect : {0.65f, 1.7f}) {
            model_camera whole = {};
            whole.fit(box, aspect);
            model_camera close = {};
            close.fit(box, aspect, parts);
            CHECK(close.camera.target() == box.center());
            CHECK(glm::distance(close.camera.position(), box.center()) <
              0.95f * glm::distance(whole.camera.position(), box.center()));
            const auto clip = close.camera.projection_matrix(aspect) * close.camera.view_matrix();
            f32 furthest = 0.0f;
            for (const auto &point : shape.positions) {
                const auto p = clip * parts.front().matrix * math::vec4(point, 1);
                furthest = std::max({furthest, std::abs(p.x / p.w), std::abs(p.y / p.w)});
            }
            CHECK(furthest < 1.0f);
            CHECK(furthest > 0.85f);
        }
    }

    TEST_CASE("model_tab - two instances share the imported mesh and paint in an independent lit world") {
        imported_pair file;
        const auto before = file.context.world().entity_count();
        const auto primary = file.load(file.id);
        const auto &model = CONJURE_REQUIRE_NOT_NULL(primary.get<renderer::model_asset>());
        model_preview stage(file.context);
        REQUIRE(stage.build(file.context, model, "assets://pair.gltf", "none"));
        CHECK_FALSE(stage.changed());
        CHECK(file.context.world().entity_count() == before);
        CHECK_FALSE(file.context.filesystem().exists("assets://pair.prefab.json"));
        CHECK(stage.world.entity_count() == 5);
        const ecs::world &world = stage.world;
        usize suns = 0;
        usize fills = 0;
        std::vector<f32> positions = {};
        usize floors = 0;
        for (const auto *block : world.archetypes()) {
            for (u32 chunk = 0; chunk < block->chunk_count(); ++chunk) {
                for (const auto entity : block->chunk_entities(chunk)) {
                    const auto &pose = CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(entity));
                    if (const auto *lamp = world.get<renderer::light_component>(entity)) {
                        const auto &light = lamp->lightData;
                        CHECK(light.type == renderer::light_type::DIRECTIONAL);
                        // The approved drawing: the sun comes from the left and throws the shadows to the right; what
                        // it does not reach is lit weakly and in blue, without a shadow of its own.
                        ++(light.castsShadows ? suns : fills);
                        CHECK((light.direction.x > 0.5f) == light.castsShadows);
                        CHECK((light.colour == math::vec3(1.0f)) == light.castsShadows);
                        CHECK((light.intensity > 3.0f) == light.castsShadows);
                        continue;
                    }
                    const auto &draw = CONJURE_REQUIRE_NOT_NULL(world.get<renderer::mesh_renderer_component>(entity));
                    if (draw.mesh.id() == model.meshes()[0]) {
                        positions.push_back(pose.matrix[3].x);
                    } else {
                        CHECK_FALSE(draw.castsShadows);
                        CHECK(draw.receivesShadows);
                        const auto &box = CONJURE_REQUIRE_NOT_NULL(world.get<scene::local_bounds>(entity));
                        CHECK(box.box.min.x < stage.bounds.min.x);
                        CHECK(box.box.max.x > stage.bounds.max.x);
                        ++floors;
                    }
                }
            }
        }
        CHECK(suns == 1);
        CHECK(fills == 1);
        std::ranges::sort(positions);
        REQUIRE(positions.size() == 2);
        CHECK(positions[0] == 3.0f);
        CHECK(positions[1] == 7.0f);
        CHECK(floors == 1);
        REQUIRE(stage.instances.size() == 2);
        CHECK(stage.triangles == 24);
        CHECK(stage.materials == 1);
        CHECK(stage.bounds.min == math::vec3(2, -0.5f, -0.5f));
        CHECK(stage.bounds.max == math::vec3(8, 0.5f, 0.5f));
        const auto material = file.database.find_by_path("assets://pair.gltf#material/0");
        REQUIRE(material.has_value());
        for (const auto &item : stage.instances) {
            CHECK(item.surface.mesh.id() == model.meshes()[0]);
            CHECK(item.surface.materials[0].id() == *material);
            CHECK(item.surface.materials[0].get() != nullptr);
        }
        std::vector<model_line> lines = {};
        REQUIRE(stage.edges(false, lines));
        REQUIRE(lines.size() == 72);
        CHECK(std::ranges::any_of(lines, [](const model_line &edge) { return edge.a.x == 8; }));
        CHECK_FALSE(stage.has_collision());
        REQUIRE(stage.edges(true, lines));
        CHECK(lines.empty());

        const auto first = stage.instances.front();
        stage.instances.resize(500, first);
        CHECK_FALSE(stage.edges(false, lines));
        CHECK(lines.size() == MAX_OVERLAY_LINES);

        file.manager.reload(*material);
        REQUIRE(editor_test::pump_until(file.editor, [&] { return stage.changed(); }));
        CHECK(stage.changed());
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("model_tab - collision follows the cooked triangle or hull and ignores an old removed shape") {
        imported_pair file("exact");
        const auto shape = file.database.find_by_path("assets://pair.gltf#collision/0");
        REQUIRE(shape.has_value());
        const auto keep = file.load(*shape);
        const auto primary = file.load(file.id);
        const auto &model = CONJURE_REQUIRE_NOT_NULL(primary.get<renderer::model_asset>());
        std::vector<model_line> lines = {};
        model_preview exact(file.context);
        REQUIRE(exact.build(file.context, model, "assets://pair.gltf", "exact"));
        CHECK(exact.has_collision());
        REQUIRE(exact.edges(true, lines));
        CHECK(lines.size() == 72);
        model_preview hull(file.context);
        REQUIRE(hull.build(file.context, model, "assets://pair.gltf", "simplified"));
        REQUIRE(hull.edges(true, lines));
        CHECK(lines.size() == 24);
        model_preview removed(file.context);
        REQUIRE(removed.build(file.context, model, "assets://pair.gltf", "none"));
        CHECK_FALSE(removed.has_collision());
        REQUIRE(removed.edges(true, lines));
        CHECK(lines.empty());
        CHECK(keep.is_bound());
    }
#endif

    TEST_CASE("model_tab - a node tree with no meshes explains the empty canvas without creating a prefab") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        const auto model = core::uuid::parse(editor_ui_test::register_elm(editor));
        REQUIRE(model.has_value());
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        asset_properties_panel properties;
        asset_properties_panel tab(properties, *model, asset_properties_panel::preview_kind::MODEL);
        const auto &record = uiKit.kit().record();
        const auto step = [&] {
            editor.pump();
            editor_ui_test::draw_kit_panel(editor, tab, scope);
        };
        REQUIRE(editor_test::step_until(step, [&] {
            const auto *canvas = record.find("model_canvas");
            return canvas && record.text_of(*canvas).find("This model has no mesh to show.") != std::string_view::npos;
        }));
        CHECK_FALSE(editor.context().filesystem().exists("assets://elm.prefab.json"));
        CHECK(tab.stage(editor.context(), "scale", core::json::init_value(2.0).to_document()));
    }

    TEST_CASE("model_tab - headless canvas keeps counts settings and local controls then releases the source") {
        imported_pair file;
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        asset_properties_panel properties;
        asset_properties_panel tab(properties, file.id, asset_properties_panel::preview_kind::MODEL);
        const auto &record = uiKit.kit().record();
        const auto step = [&] {
            file.editor.pump();
            editor_ui_test::draw_kit_panel(file.editor, tab, scope);
        };
        const auto text = [&] {
            const auto *item = record.find("model_canvas");
            return item ? record.text_of(*item) : std::string_view{};
        };
        REQUIRE(editor_test::step_until(step, [&] {
            return text().find("24 triangles") != std::string_view::npos;
        }));
        CHECK(text().find("No renderer is available to draw this model.") != std::string_view::npos);
        CHECK(text().find("6 × 1 × 1 m") != std::string_view::npos);
        CHECK(text().find("1 material") != std::string_view::npos);
        CHECK(tab.chrome().decoration().icon == "tile.model");
        CHECK(tab.chrome().decoration().iconColour == kit::colour_token::BAND_MODEL);
        CHECK(record.find("model_fit") != nullptr);
        CHECK(CONJURE_REQUIRE_NOT_NULL(record.find("model.collision")).has(kit::item_state_flags::DISABLED));
        const auto toggle = [&](std::string_view key, bool on) {
            const auto &item = CONJURE_REQUIRE_NOT_NULL(record.find(key));
            CHECK((item.fill != kit::colour_token::CLEAR) == on);
            editor_ui_test::draw_kit_panel(file.editor, tab, scope, item.id);
            step();
            CHECK((CONJURE_REQUIRE_NOT_NULL(record.find(key)).fill != kit::colour_token::CLEAR) != on);
        };
        toggle("model.grid", true);
        toggle("model.wireframe", false);
        properties.show(file.id, true);
        REQUIRE(tab.stage(file.context, "scale", core::json::init_value(2.0).to_document()));
        CHECK(properties.can_undo_waiting(file.context));
        CHECK(properties.undo_focused(file.context, true));
        CHECK_FALSE(tab.can_undo_waiting(file.context));
        file.import_pair("none", 2.0f);
        REQUIRE(editor_test::step_until(step, [&] {
            return text().find("12 × 2 × 2 m") != std::string_view::npos;
        }));
        const auto &slot = CONJURE_REQUIRE_NOT_NULL(file.manager.find_slot(file.id));
        CHECK(slot.strongRefs.load() > 0);
        tab.set_open(false);
        tab.update(file.context);
        CHECK(slot.strongRefs.load() == 0);
    }

    TEST_CASE("model_tab - a narrow picture shortens its figures, hover shows them whole, and Fit is centred") {
        // The editor's own fonts: what fits a button is a matter of their widths. Found first, by an editor of its own.
        const std::array<std::filesystem::path, 1> fonts = {editor_test::bundled_font_folder()};
        imported_pair file;
        imgui_frame_scope scope(editor_ui_test::display_size());
        editor_test::ui_kit uiKit;
        const auto theme = uiKit.kit().applied_theme();
        REQUIRE(theme.has_value());
        CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(*theme, uiKit.kit().ui_scale(), fonts));
        uiKit.kit().set_metrics(nullptr);
        asset_properties_panel properties;
        asset_properties_panel tab(properties, file.id, asset_properties_panel::preview_kind::MODEL);
        const auto &record = uiKit.kit().record();
        const auto step = [&] {
            file.editor.pump();
            editor_ui_test::draw_kit_panel(file.editor, tab, scope);
        };
        const std::string figures = "6 × 1 × 1 m  |  24 triangles  |  1 material";
        REQUIRE(editor_test::step_until(step, [&] {
            const auto *item = record.find("model_canvas");
            return item && record.text_of(*item).find(figures) != std::string_view::npos;
        }));
        const auto &tokens = uiKit.kit().tokens();
        // The bounds of everything painted in one colour within an area, in the last frame.
        const auto ink = [&](kit::colour_token token, const kit::rect &area) {
            const auto colour = tokens.colour(token);
            const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
            std::optional<kit::rect> found;
            for (const ImDrawList *list : CONJURE_REQUIRE_NOT_NULL(ImGui::GetDrawData()).CmdLists) {
                for (const auto &vertex : list->VtxBuffer) {
                    const math::vec2 at(vertex.pos.x, vertex.pos.y);
                    if (vertex.col != packed || !area.contains(at)) {
                        continue;
                    }
                    kit::rect &all = found ? *found : found.emplace(kit::rect{at, at});
                    all.min = {std::min(all.min.x, at.x), std::min(all.min.y, at.y)};
                    all.max = {std::max(all.max.x, at.x), std::max(all.max.y, at.y)};
                }
            }
            REQUIRE(found.has_value());
            return *found;
        };
        const auto canvas = CONJURE_REQUIRE_NOT_NULL(record.find("model_canvas")).bounds;
        // Looked for in the window's whole row: the figures used to run on below the settings beside the picture.
        const math::vec2 corner(canvas.min.x, canvas.max.y - 40.0f * tokens.scale);
        const kit::rect row = {corner, {canvas.max.x + 400.0f, canvas.max.y}};
        const auto badge = ink(kit::colour_token::OVERLAY, row);
        const f32 wanted = uiKit.kit().metrics().measure(kit::type_role::MONO_SMALL, figures).x + 16.0f * tokens.scale;
        REQUIRE(wanted > canvas.width() - 20.0f * tokens.scale);
        CHECK(badge.max.x <= canvas.max.x - 10.0f * tokens.scale + 1.0f);
        CHECK(badge.width() > 100.0f);

        const auto whole = [&] {
            return std::ranges::any_of(record.items(), [&](const auto &item) {
                return item.kind == kit::widget_kind::LABEL && record.text_of(item) == figures;
            });
        };
        CHECK_FALSE(whole());
        scope.set_mouse(badge.centre(), false);
        for (i32 frame = 0; frame < 40; ++frame) {
            step();
        }
        CHECK(whole());
        scope.set_mouse({badge.centre().x, badge.min.y - 60.0f}, false);
        for (i32 frame = 0; frame < 40; ++frame) {
            step();
        }
        CHECK_FALSE(whole());

        const auto &fit = CONJURE_REQUIRE_NOT_NULL(record.find("model_fit"));
        const auto letters = ink(fit.text, fit.bounds.inset(4.0f * tokens.scale, 4.0f * tokens.scale));
        CHECK(std::abs(letters.centre().x - fit.bounds.centre().x) <= 1.5f);
    }
}

#endif
