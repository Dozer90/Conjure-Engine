#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/soft_raster.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "box_test_support.h"
    #include "gltf_test_builder.h"
    #include "kit/golden/kit_golden.h"
    #include "kit/text/bundled_font_support.h"
#endif

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"
#include "ui/picture_test_support.h"

#include "editor/core/object_shapes.h"
#include "editor/core/overlay_shapes.h"
#include "editor/core/scene_view.h"
#include "editor/core/scene_view_items.h"
#include "editor/ui/display_text.h"
#include "editor/ui/scene_overlays.h"
#include "editor/ui/ui_common.h"

#include "conjure/core/image.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/views.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/screenshot_service.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_layer.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/ui/theme_applier.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_time.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/assets/asset_types.h"
    #include "conjure/physics/components.h"
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/assets/asset_database.h"
    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_ref.h"
    #include "conjure/core/vfs/file_system.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/light.h"
    #include "conjure/renderer/mesh_asset.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/sprite_batch.h"
    #include "conjure/renderer/texture_asset.h"
    #include "conjure/rhi/device.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// viewport_panel.h, the Scene panel, drawn with the widget kit (04b 3.16.3, "View-options strip" and "Scene overlays"):
// the options strip of icon toggles and buttons and its commands, the editor camera's picture with the input surface
// over it (picking, camera input, the gizmo and its Q / W / E / R shortcuts), the overlays over the picture at the
// mockup's places (with Info on: the stats card and the cursor chip with the 2D view's zoom), the Gizmos flag hiding
// the gizmo and the camera's frame, the play outline drawn last, the drag that ends when the panel is hidden or the
// gizmos are, a drag pinned during play that Stop keeps, and the sweep (no canary vertex and no stock item in every
// built-in theme at 100 and 150 %). The gizmo's tools (operation, space, snapping) are the workspace toolbar's:
// test_toolbar_panel.cpp. The overlays' geometry without a frame: test_scene_overlays.cpp.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// One frame of the panel in a window pinned to (0, 0) and 'size', inside a kit frame of the test's ui_kit, as the
    /// workspace draws it: every panel's update first.
    /// </summary>
    void draw_at(
      editor_test::headless_editor &editor,
      viewport_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &size
    ) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(size.x, size.y), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// One frame of the panel in a window pinned to the whole 800x600 display.
    /// </summary>
    void draw_pinned(editor_test::headless_editor &editor, viewport_panel &panel, imgui_frame_scope &scope) {
        draw_at(editor, panel, scope, math::vec2(800.0f, 600.0f));
    }

    /// <summary>
    /// One frame in which the panel's window is not drawn, as for a docked tab behind another one: the workspace
    /// still runs its update().
    /// </summary>
    void hidden_frame(editor_test::headless_editor &editor, viewport_panel &panel, imgui_frame_scope &scope) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
        }
        scope.end_frame();
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The last frame's record item of a key.
    /// </summary>
    [[nodiscard]] const kit::record_item &recorded(std::string_view key) {
        const kit::record_item *item = record().find(key);
        REQUIRE_MESSAGE(item != nullptr, key);
        return *item;
    }

    [[nodiscard]] bool has_recorded(std::string_view key) {
        return record().find(key) != nullptr;
    }

    [[nodiscard]] std::string recorded_text(std::string_view key) {
        return std::string(record().text_of(recorded(key)));
    }

    /// <summary>
    /// The last frame's first record item of this kind with exactly this text (a tooltip's label), or null.
    /// </summary>
    [[nodiscard]] const kit::record_item *find_text(kit::widget_kind kind, std::string_view text) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind && record().text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// What an overlay card, chip or banner says: the texts of the labels recorded inside its bounds (one per span),
    /// in their order, a space between them.
    /// </summary>
    [[nodiscard]] std::string overlay_text(std::string_view key) {
        const kit::rect area = recorded(key).bounds;
        std::string joined = {};
        for (const kit::record_item &item : record().items()) {
            const bool inside = item.bounds.min.x >= area.min.x && item.bounds.min.y >= area.min.y &&
              item.bounds.max.x <= area.max.x && item.bounds.max.y <= area.max.y;
            if (item.kind != kit::widget_kind::LABEL || !inside) {
                continue;
            }
            if (!joined.empty()) {
                joined += ' ';
            }
            joined += record().text_of(item);
        }
        return joined;
    }

    /// <summary>
    /// Activates a control of the panel the way keyboard navigation does: pressed in the next frame.
    /// </summary>
    void click(
      editor_test::headless_editor &editor,
      viewport_panel &panel,
      imgui_frame_scope &scope,
      std::string_view key
    ) {
        ImGui::ActivateItemByID(recorded(key).id);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
    }

    [[nodiscard]] const ImGuiWindow *panel_window(const viewport_panel &panel) {
        return ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
    }

    [[nodiscard]] kit::rect picture_of(const viewport_panel &panel) {
        return kit::rect::at(panel.rect_min(), panel.rect_size());
    }

    /// <summary>
    /// The vertices of the panel window's draw list in exactly this colour inside 'area'.
    /// </summary>
    [[nodiscard]] usize vertices_in(const viewport_panel &panel, const theme_colour &colour, const kit::rect &area) {
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
              vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col == packed && inside) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// The bounding rectangle of the panel window's vertices in exactly this colour inside 'area' (empty when none).
    /// </summary>
    [[nodiscard]] kit::rect bounds_in(const viewport_panel &panel, const theme_colour &colour, const kit::rect &area) {
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        kit::rect found{math::vec2(1.0e9f), math::vec2(-1.0e9f)};
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
              vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (vertex.col != packed || !inside) {
                continue;
            }
            found.min = glm::min(found.min, math::vec2(vertex.pos.x, vertex.pos.y));
            found.max = glm::max(found.max, math::vec2(vertex.pos.x, vertex.pos.y));
        }
        return found;
    }

    [[nodiscard]] const theme_colour &token(kit::colour_token colour) {
        return kit::current()->tokens().colour(colour);
    }

    /// <summary>
    /// Presses the left button on the gizmo's screen-move handle at the centre and drags it 40 pixels right: the
    /// gizmo is then dragging, inside an undo transaction of the UI client.
    /// </summary>
    void start_gizmo_drag(editor_test::headless_editor &editor, viewport_panel &panel, imgui_frame_scope &scope) {
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        REQUIRE(panel.gizmo().is_over());
        scope.set_mouse(centre, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), true);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.gizmo().is_dragging());
        REQUIRE(editor.context().undo().has_transaction(0));
    }

    [[nodiscard]] f32 position_x(editor_test::headless_editor &editor, const std::string &guid) {
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        const ecs::entity entity = editor.scene().find_guid(*parsed);
        const std::optional<math::transform> local = editor.scene().local_transform_of(entity);
        REQUIRE(local.has_value());
        return local->position.x;
    }

    /// <summary>
    /// A 4x4 sprite at the origin under an editor camera looking at it from +z: the centre of the viewport
    /// picks it.
    /// </summary>
    [[nodiscard]] std::string add_centred_sprite(editor_test::headless_editor &editor) {
        const std::string guid = editor.create_entity("Target");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", guid},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({4.0f, 4.0f})}})},
          })
        );
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        editor.pump(2);
        return guid;
    }

    /// <summary>
    /// The 3D view with the editor camera level on the z axis, 10 units out, looking at the origin.
    /// </summary>
    void place_level_camera(editor_test::headless_editor &editor) {
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
    }

    /// <summary>
    /// A right-button drag from the centre of the viewport by 'offset' screen pixels (y down), one frame each to
    /// rest the cursor, press, move and release: the whole offset is one frame's mouse delta. The panel must have
    /// been drawn once so its rectangle is known.
    /// </summary>
    void right_drag_from_centre(
      editor_test::headless_editor &editor,
      viewport_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &offset
    ) {
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + offset, false);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw_pinned(editor, panel, scope);
    }

    [[nodiscard]] std::vector<core::uuid> guids_of(std::string_view guid) {
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        return {*parsed};
    }

    /// <summary>
    /// 'colour' as strong as the shape of a light or a camera that is not selected.
    /// </summary>
    [[nodiscard]] theme_colour weaker(theme_colour colour) {
        colour.a = static_cast<u8>(std::lround(static_cast<f32>(colour.a) * 0.45f));
        return colour;
    }

    /// <summary>
    /// A root to place with a non-default transform and no geometry for the ray to hit.
    /// </summary>
    [[nodiscard]] std::string placement_prefab(editor_test::headless_editor &editor) {
        const std::string root = editor.create_entity("Beacon");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", root},
            {"position", core::json::array({17.0f, -11.0f, 3.25f})},
            {"rotation", core::json::array({0.0f, 180.0f, 0.0f})},
            {"scale", core::json::array({2.0f, 3.0f, 4.0f})},
          })
        );
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "beacon"}}));
        editor.context().selection().set(guids_of(root));
        return std::string(created.root()["uuid"].as_string());
    }

    void check_scene_drop(
      editor_test::headless_editor &editor,
      viewport_panel &panel,
      imgui_frame_scope &scope,
      std::string_view prefab,
      const math::vec2 &point,
      const math::vec3 &expected
    ) {
        auto &scene = editor.scene();
        auto &context = editor.context();
        const usize roots = scene.roots().size();
        const usize steps = context.undo().size();
        editor_ui_test::drop_asset(editor, panel, scope, prefab, point);
        CHECK(panel.pick_count() == 0);
        REQUIRE(scene.roots().size() == roots + 1);
        CHECK(context.undo().size() == steps + 1);
        CHECK(context.selection().size() == 1);
        CHECK(context.selection().contains(scene.roots().back().entity));
        const core::uuid selected = context.selection().primary();
        const auto check_instance = [&] {
            const ecs::entity placed = scene.find_guid(selected);
            REQUIRE_FALSE(placed.is_null());
            CHECK(placed == scene.roots().back().entity);
            CHECK(scene.world().has_raw(placed, scene.ids().prefabInstance));
            const auto local = scene.local_transform_of(placed);
            REQUIRE(local.has_value());
            CHECK(testing::approx_equal(local->position, expected, 1.0e-4f));
            CONJURE_CHECK_APPROX(local->rotation, math::quat(0.0f, 0.0f, 1.0f, 0.0f));
            CONJURE_CHECK_APPROX(local->scale, math::vec3(2.0f, 3.0f, 4.0f));
        };
        check_instance();
        (void) editor.ok("history.undo");
        CHECK(scene.roots().size() == roots);
        CHECK(scene.find_guid(selected).is_null());
        (void) editor.ok("history.redo");
        REQUIRE(scene.roots().size() == roots + 1);
        check_instance();
    }

    void use_theme(editor_test::headless_editor &editor, std::string_view name) {
        editor.context().user_settings().activeTheme = std::string(name);
        editor.context().sync_themes();
        REQUIRE(editor.context().themes().active().name == name);
    }

    /// <summary>
    /// A 2 x 2 x 2 box collider (a trigger or not) on a new entity at 'position'; its guid.
    /// </summary>
    [[nodiscard]] std::string add_box_collider(
      editor_test::headless_editor &editor,
      std::string_view name,
      const math::vec3 &position,
      bool trigger
    ) {
        const std::string guid = editor.create_entity(name);
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", guid},
            {"type", "box_collider"},
            {"value", core::json::object({
              {"halfExtents", core::json::array({1.0f, 1.0f, 1.0f})},
              {"isTrigger", trigger},
            })},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", guid}, {"position", core::json::array({position.x, position.y, position.z})}})
        );
        return guid;
    }

    /// <summary>
    /// The game's camera: "Main", orthographic and 10 units high at (0, 0, 10), looking down -z as the 2D view does.
    /// </summary>
    void add_game_camera(editor_test::headless_editor &editor) {
        const std::string camera = editor.create_entity("Main");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", camera},
            {"type", "camera"},
            {"value", core::json::object({
              {"cameraData", core::json::object({{"projection", "ORTHOGRAPHIC"}, {"orthographicHeight", 10.0f}})},
            })},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", camera}, {"position", core::json::array({0.0f, 0.0f, 10.0f})}})
        );
        editor.pump(2);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // Use the actual pointer targets, including in a narrow window where the popup can move away from its anchor.
    struct view_options_frame {
        editor_test::headless_editor &editor;
        viewport_panel panel = {};
        imgui_frame_scope scope{math::vec2(800.0f, 600.0f)};
        editor_test::ui_kit uiKit = {};

        void draw(i32 frames = 1) {
            for (i32 frame = 0; frame < frames; ++frame) {
                draw_at(editor, panel, scope, scope.display_size());
            }
        }

        void press(std::string_view key) {
            const auto at = recorded(key).bounds.centre();
            scope.set_mouse(at, false);
            draw(2);
            scope.set_mouse(at, true);
            draw();
            scope.set_mouse(at, false);
            draw(3);
        }

        void open() {
            scope.set_mouse(math::vec2(-1000.0f), false);
            draw(3);
            press("axis.options");
            scope.set_mouse(math::vec2(-1000.0f), false);
            draw(4);
            for (const auto key : {"camera_to_view", "play_from_here"}) {
                CAPTURE(key);
                const auto &item = recorded(key);
                CHECK(item.kind == kit::widget_kind::MENU_ITEM);
                CHECK(item.has(kit::item_state_flags::VISIBLE));
                CHECK(item.bounds.min.x >= 0.0f);
                CHECK(item.bounds.min.y >= 0.0f);
                CHECK(item.bounds.max.x <= scope.display_size().x);
                CHECK(item.bounds.max.y <= scope.display_size().y);
            }
            CHECK(recorded_text("camera_to_view") == "Set Game Camera to This View");
            CHECK(recorded_text("play_from_here") == "Play from Here");
            const auto camera = recorded("camera_to_view").bounds;
            const auto play = recorded("play_from_here").bounds;
            CHECK(recorded("##axis.fov").bounds.max.y <= camera.min.y);
            CHECK(camera.max.y <= play.min.y);
            const auto *icons = find_text(kit::widget_kind::LABEL, "Icons");
            REQUIRE(icons != nullptr);
            CHECK(play.max.y <= icons->bounds.min.y);
        }

        void hover(std::string_view key, std::string_view explanation) {
            scope.set_mouse(recorded(key).bounds.centre(), false);
            draw(41);
            REQUIRE_MESSAGE(find_text(kit::widget_kind::LABEL, explanation) != nullptr, explanation);
        }
    };

    struct view_options_picture {
        std::string_view name = {};
        bool camera = true;
        bool twoD = false;
        bool narrow = false;
        std::string_view hover = {};
        std::string_view explanation = {};
    };

    void compare_view_options(const view_options_picture &picture) {
        // bundled_font_folder opens an editor of its own. Each scale needs a fresh popup and hover timer.
        const auto fonts = editor_test::bundled_font_folder();
        for (const f32 scale : kit_test::GOLDEN_SCALES) {
            CAPTURE(scale);
            editor_test::headless_editor editor = {};
            if (picture.camera) {
                add_game_camera(editor);
            }
            if (picture.twoD) {
                (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            }
            view_options_frame menu{editor};
            menu.scope.set_display_size(math::vec2(picture.narrow ? 360.0f : 800.0f, 600.0f) * scale);
            kit_test::show_builtin_theme(editor, menu.uiKit.kit(), "Midnight", scale, fonts);
            menu.open();
            for (const auto key : {"camera_to_view", "play_from_here"}) {
                CHECK(recorded(key).has(kit::item_state_flags::DISABLED) == !picture.camera);
            }
            if (!picture.hover.empty()) {
                menu.hover(picture.hover, picture.explanation);
            }
            // Keep the whole window. Cropping to the popup would miss a clipped tooltip or an unreachable corner.
            const auto capture = kit_test::capture_frame(token(kit::colour_token::PANEL));
            CHECK(capture.stats.unknownTextures == 0);
            CHECK(capture.stats.outOfRangeTriangles == 0);
            CHECK(capture.stats.callbacksSkipped == 0);
            const auto variant = kit_test::golden_variant("midnight", scale);
            const auto result = kit_test::check_golden(picture.name, variant, capture.image);
            CHECK_MESSAGE(result.passed, result.message);
        }
    }
#endif

    /// <summary>
    /// The last frame's draw data rasterised over opaque black (soft_raster, as the renderer's ImGui backend draws it,
    /// clip rectangles included), with ImGui's font atlas registered for its glyphs and anti-aliased lines.
    /// </summary>
    [[nodiscard]] testing::soft_raster rasterise_last_frame(const imgui_frame_scope &scope) {
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
        const math::vec2 display = scope.display_size();
        testing::soft_raster raster(static_cast<u32>(display.x), static_cast<u32>(display.y));
        raster.add_texture(testing::raster_texture{
          static_cast<u64>(atlas.TexID),
          static_cast<u32>(width),
          static_cast<u32>(height),
          pixels
        });
        raster.clear(core::rgba8{0, 0, 0, 255});
        const ImDrawData *drawData = ImGui::GetDrawData();
        REQUIRE(drawData != nullptr);
        (void) raster.draw(*drawData);
        return raster;
    }

    /// <summary>
    /// An FNV-1a hash of the last frame's pixels inside the panel's picture, the stats chip left out (its CPU time is
    /// the measured frames').
    /// </summary>
    [[nodiscard]] u64 picture_hash(const viewport_panel &panel, const imgui_frame_scope &scope) {
        const testing::soft_raster raster = rasterise_last_frame(scope);
        const kit::rect picture = kit::rect::at(panel.rect_min(), panel.rect_size());
        const kit::rect stats = has_recorded(viewport_panel::STATS_KEY) ? recorded(viewport_panel::STATS_KEY).bounds :
          kit::rect{};
        u64 hash = 14695981039346656037ull;
        for (u32 y = static_cast<u32>(picture.min.y); y < static_cast<u32>(picture.max.y); ++y) {
            for (u32 x = static_cast<u32>(picture.min.x); x < static_cast<u32>(picture.max.x); ++x) {
                const math::vec2 centre(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
                if (stats.contains(centre)) {
                    continue;
                }
                const core::rgba8 pixel = raster.pixel(x, y);
                for (const u8 channel : {pixel.r, pixel.g, pixel.b, pixel.a}) {
                    hash = (hash ^ channel) * 1099511628211ull;
                }
            }
        }
        return hash;
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    /// <summary>
    /// The load state of the collision mesh that the entity's convex or mesh collider names; UNLOADED for an entity
    /// with neither. Read through the const world, so the read marks no component changed.
    /// </summary>
    [[nodiscard]] assets::asset_state collision_mesh_state(const scene::scene &scene, ecs::entity entity) {
        const ecs::world &world = scene.world();
        const physics::convex_collider *convex = world.get<physics::convex_collider>(entity);
        if (convex != nullptr) {
            return convex->mesh.state();
        }
        const physics::mesh_collider *mesh = world.get<physics::mesh_collider>(entity);
        return mesh != nullptr ? mesh->mesh.state() : assets::asset_state::UNLOADED;
    }

    /// <summary>
    /// Pumps frames until the collision mesh of the convex or mesh collider of each entity with one of the guids has
    /// loaded or failed, then fails the case unless every one loaded. A collision mesh loads on the jobs with the scene
    /// that names it (the scene_manager's batch), which a loaded machine may take many frames over, so the wait is
    /// paced and bounded by time, never by a frame count (code sweep FT2).
    /// </summary>
    void wait_for_collision_meshes(editor_test::headless_editor &editor, std::span<const std::string> guids) {
        // The entities, found once before the wait: its frames load assets and neither create nor destroy an entity.
        const scene::scene &scene = editor.scene();
        std::vector<ecs::entity> entities = {};
        for (const std::string &guid : guids) {
            CAPTURE(guid);
            const std::optional<core::uuid> parsed = core::uuid::parse(guid);
            REQUIRE(parsed.has_value());
            const ecs::entity entity = scene.find_guid(*parsed);
            REQUIRE_FALSE(entity.is_null());
            entities.push_back(entity);
        }
        const auto settled = [&scene, &entities]() {
            return std::all_of(entities.begin(), entities.end(), [&scene](ecs::entity entity) {
                return assets::is_terminal(collision_mesh_state(scene, entity));
            });
        };
        const bool settledInTime = editor_test::pump_until(editor, settled);
        CHECK_MESSAGE(
          settledInTime,
          "a collision mesh had neither loaded nor failed when the paced wait ran out of time"
        );
        for (usize index = 0; index < entities.size(); ++index) {
            CAPTURE(guids[index]);
            REQUIRE(collision_mesh_state(scene, entities[index]) == assets::asset_state::LOADED);
        }
    }
#endif

    /// <summary>
    /// Three sprites a unit wide in a row, a at -2, b at 0 and c at 2, seen in 2D by a panel with the Select tool, and
    /// the pointer over it at places of the world.
    /// </summary>
    struct box_scene {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope;
        editor_test::ui_kit uiKit;
        std::string a = {};
        std::string b = {};
        std::string c = {};

        box_scene(const math::vec2 &display = math::vec2(800.0f, 600.0f)) : scope(display) {
            a = add("A", -2.0f);
            b = add("B", 0.0f);
            c = add("C", 2.0f);
            panel.gizmo().set_operation(gizmo_operation::SELECT);
            view("2d");
        }

        [[nodiscard]] std::string add(std::string_view name, f32 x) {
            const std::string guid = editor.create_entity(name);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid},
              {"position", core::json::array({x, 0.0f, 0.0f})},
            }));
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid},
              {"type", "sprite"},
              {"value", core::json::object({{"size", core::json::array({1.0f, 1.0f})}})},
            }));
            return guid;
        }

        void view(std::string_view mode) {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
            (void) editor.ok("view.set_camera", core::json::object({
              {"position", core::json::array({0.0f, 0.0f, 10.0f})},
              {"target", core::json::array({0.0f, 0.0f, 0.0f})},
            }));
            editor.pump(2);
            draw();
            draw();
        }

        // Where the world point (x, y, 0) lies on the screen.
        [[nodiscard]] math::vec2 at(f32 x, f32 y) {
            const math::vec2 size = panel.rect_size();
            const editor_camera &camera = editor.context().camera();
            const math::vec4 clip =
              camera.projection_matrix(size.x / size.y) * camera.view_matrix() * math::vec4(x, y, 0.0f, 1.0f);
            const math::vec2 seen(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
            return panel.rect_min() + seen * size;
        }

        void draw() {
            draw_pinned(editor, panel, scope);
        }

        void draw_after_update() {
            auto &context = editor.context();
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f), ImGuiCond_Always);
                panel.draw(context);
            }
            scope.end_frame();
        }

        void press(f32 x, f32 y) {
            pointer = at(x, y);
            scope.set_mouse(pointer, false);
            draw();
            scope.set_mouse(pointer, true);
            draw();
        }

        void move(f32 x, f32 y) {
            pointer = at(x, y);
            scope.set_mouse(pointer, true);
            draw();
        }

        void release() {
            scope.set_mouse(pointer, false);
            draw();
            draw();
        }

        void drag(f32 fromX, f32 fromY, f32 toX, f32 toY, ImGuiKey modifier = ImGuiKey_None) {
            if (modifier != ImGuiKey_None) {
                ImGui::GetIO().AddKeyEvent(modifier, true);
            }
            press(fromX, fromY);
            move((fromX + toX) * 0.5f, (fromY + toY) * 0.5f);
            move(toX, toY);
            release();
            if (modifier != ImGuiKey_None) {
                ImGui::GetIO().AddKeyEvent(modifier, false);
                draw();
            }
        }

        // The selected ones, by their letters.
        [[nodiscard]] std::string selected() {
            const selection_set &selection = editor.context().selection();
            std::string letters = {};
            for (const auto &[guid, letter] : {std::pair(&a, "a"), std::pair(&b, "b"), std::pair(&c, "c")}) {
                const std::optional<core::uuid> id = core::uuid::parse(*guid);
                letters += id.has_value() && selection.contains(*id) ? letter : "";
            }
            return letters;
        }

        math::vec2 pointer = math::vec2(0.0f);
    };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The two pictures side by side on the null device. The first frame gives the Scene panel its rectangle.
    struct selection_pictures {
        editor_test::picture_editor editor;
        imgui_frame_scope scope{math::vec2(1000.0f, 600.0f)};
        editor_test::ui_kit uiKit;
        viewport_panel panel = {};
        game_panel game = {};
        std::string camera = {};

        selection_pictures() : selection_pictures(std::filesystem::path{}) {}

        explicit selection_pictures(const std::filesystem::path &project) : editor(project) {
            editor.use_window_renderer(true);
            // Keep the game camera's own pick box well outside the selection drag.
            camera = editor.add_camera("Main", core::json::document::object(), math::vec3(50.0f, 0.0f, 10.0f));
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            (void) editor.ok("view.set_camera", core::json::object({
              {"position", core::json::array({0.0f, 0.0f, 10.0f})},
              {"target", core::json::array({0.0f, 0.0f, 0.0f})},
            }));
            panel.gizmo().set_operation(gizmo_operation::SELECT);
            editor.context().debug_draw().gizmos = false;
            frame();
        }

        [[nodiscard]] std::string add(std::string_view name, std::string_view type, std::string_view parent = {}) {
            const auto made = editor.ok("entity.create", core::json::object({{"name", name}}));
            const std::string guid(made.root()["guid"].as_string());
            if (!type.empty()) {
                (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", type}}));
            }
            if (!parent.empty()) {
                (void) editor.ok("entity.set_parent", core::json::object({{"entity", guid}, {"parent", parent}}));
            }
            return guid;
        }

        [[nodiscard]] ecs::entity entity_of(std::string_view guid) {
            const ecs::entity entity = editor.context().scene().find_guid(guids_of(guid).front());
            REQUIRE_FALSE(entity.is_null());
            return entity;
        }

        void draw(std::string_view payload = {}) {
            editor_context &context = editor.context();
            // The application begins ImGui's frame before updating the panels. The Select tool already has
            // this frame's pointer when the Scene panel queues the view.
            scope.begin_frame();
            if (!payload.empty()) {
                REQUIRE(ImGui::BeginDragDropSource(
                  ImGuiDragDropFlags_SourceExtern | ImGuiDragDropFlags_SourceNoPreviewTooltip
                ));
                (void) ImGui::SetDragDropPayload(kit::GRID_DRAG_PAYLOAD.data(), payload.data(), payload.size());
                ImGui::EndDragDropSource();
            }
            panel.update(context);
            game.update(context);
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(500.0f, 600.0f), ImGuiCond_Always);
                panel.draw(context);
                ImGui::SetNextWindowPos(ImVec2(500.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(500.0f, 600.0f), ImGuiCond_Always);
                game.draw(context);
            }
            scope.end_frame();
        }

        void frame() {
            draw();
            editor.end_frame();
        }

        [[nodiscard]] std::shared_ptr<const renderer::selection_outline> request() {
            const auto *scene = editor.last_window_scene();
            REQUIRE(scene != nullptr);
            REQUIRE(scene->views.size() == 2);
            REQUIRE(has_flag(scene->views[0].flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
            CHECK(scene->views[1].outline == nullptr);
            return scene->views[0].outline;
        }
    };
#endif
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
namespace {
    struct light_dot {
        math::vec2 centre = {};
        f32 width = 0.0f;
    };

    // Each handle paints a dark rim followed immediately by the lamp's red disc. Ignore the
    // transparent edge vertices' alpha, so this counts discs independently of tessellation.
    [[nodiscard]] std::vector<light_dot> lamp_dots(const viewport_panel &panel) {
        const auto *window = panel_window(panel);
        REQUIRE(window != nullptr);
        const auto &vertices = window->DrawList->VtxBuffer;
        const auto rgb = [&](int i) { return vertices[i].col & IM_COL32(255, 255, 255, 0); };
        std::vector<light_dot> dots = {};
        for (int index = 0; index < vertices.Size;) {
            if (rgb(index) != IM_COL32(16, 16, 16, 0)) {
                ++index;
                continue;
            }
            math::vec2 low(vertices[index].pos.x, vertices[index].pos.y);
            auto high = low;
            while (index < vertices.Size && rgb(index) == IM_COL32(16, 16, 16, 0)) {
                const auto &point = vertices[index++].pos;
                const math::vec2 p(point.x, point.y);
                low = glm::min(low, p);
                high = glm::max(high, p);
            }
            if (index < vertices.Size && rgb(index) == IM_COL32(255, 0, 0, 0)) {
                dots.push_back({(low + high) * 0.5f, high.x - low.x});
            }
        }
        return dots;
    }

    struct light_view {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const math::vec2 size = math::vec2(1280.0f, 720.0f);
        imgui_frame_scope input{size};
        editor_test::ui_kit widgets = {};
        viewport_panel panel = {};
        const math::vec3 out = glm::normalize(math::vec3(1.0f, 1.0f, 0.0f));
        const math::vec3 in = glm::normalize(math::vec3(-1.0f, 1.0f, 0.0f));
        core::uuid lamp = {};

        explicit light_view(renderer::light_type type = renderer::light_type::POINT) {
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            context.debug_draw().icons = true;
            context.debug_draw().gizmos = true;
            context.debug_draw().grid = false;
            panel.gizmo().set_operation(gizmo_operation::SELECT);
            lamp = add("Lamp", type);
            editor.pump(2);
            context.camera().set_vertical_fov(math::radians(60.0f));
            context.camera().set_look_at(math::vec3(0.0f, 0.0f, 9.0f), math::vec3(0.0f));
            select({lamp});
        }

        [[nodiscard]] core::uuid add(std::string_view name, renderer::light_type type) {
            const auto id = core::uuid::parse(editor.create_entity(name));
            REQUIRE(id.has_value());
            renderer::light_component component = {};
            auto &data = component.lightData;
            data.type = type;
            data.direction = math::vec3(0.0f, -1.0f, 0.0f);
            data.colour = math::vec3(1.0f, 0.0f, 0.0f);
            data.range = 2.0f;
            data.innerRange = 0.0f;
            data.innerConeRadians = 0.3f;
            data.outerConeRadians = 0.6f;
            CONJURE_REQUIRE_OK(context.world().add<renderer::light_component>(
              editor.scene().find_guid(*id), component
            ));
            return *id;
        }

        [[nodiscard]] renderer::light &light() {
            return CONJURE_REQUIRE_NOT_NULL(
              context.world().get<renderer::light_component>(editor.scene().find_guid(lamp))
            ).lightData;
        }

        [[nodiscard]] f32 x() {
            return CONJURE_REQUIRE_NOT_NULL(
              context.world().get<scene::local_transform>(editor.scene().find_guid(lamp))
            ).position.x;
        }

        void draw(int count = 1, bool visible = true) {
            for (int frame = 0; frame < count; ++frame) {
                if (visible) {
                    draw_at(editor, panel, input, size);
                } else {
                    hidden_frame(editor, panel, input);
                }
            }
        }

        void select(std::initializer_list<core::uuid> ids) {
            context.selection().set(std::span(ids.begin(), ids.size()));
            mouse(math::vec2(-40.0f), false, 4);
        }

        /// As the person at the editor, whom a drag of their own never refuses. editor.ok() is a client's.
        void act(std::string_view command, core::json::document args = core::json::document::object()) {
            protocol_request request = {};
            request.command = std::string(command);
            request.args = std::move(args);
            const auto response = context.dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            REQUIRE_MESSAGE(response->ok, response->errorMessage);
        }

        /// A client's edit waits for the end of the person's drag (#105) and changes nothing.
        void refuse(std::string_view command, core::json::document args = core::json::document::object()) {
            const auto before = editor.world_hash();
            CHECK(editor.fail(command, std::move(args)) == protocol_error_code::BUSY);
            CHECK(editor.world_hash() == before);
        }

        void roll(f32 degrees) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", lamp.to_string()}, {"rotation", core::json::array({0.0f, 0.0f, degrees})}
            }));
            editor.pump(1);
            draw(2);
        }

        [[nodiscard]] math::vec2 at(const math::vec3 &point) {
            const auto picture = picture_of(panel);
            auto &camera = context.camera();
            const auto clip = camera.projection_matrix(picture.width() / picture.height()) * camera.view_matrix();
            const auto projected = project_to_picture(clip, point, picture);
            REQUIRE(projected.has_value());
            return *projected;
        }

        [[nodiscard]] math::vec2 rim(f32 angle, f32 side) {
            return at(math::vec3(side * std::sin(angle), -std::cos(angle), 0.0f) * light().range);
        }

        [[nodiscard]] light_dot dot_at(const math::vec2 &point) const {
            const auto dots = lamp_dots(panel);
            const auto found = std::find_if(dots.begin(), dots.end(), [&](const light_dot &dot) {
                return glm::distance(dot.centre, point) < 1.5f;
            });
            REQUIRE(found != dots.end());
            return *found;
        }

        void mouse(const math::vec2 &point, bool down, int frames = 1) {
            input.set_mouse(point, down);
            draw(frames);
        }

        void press(const math::vec2 &from) {
            mouse(from, false, 3);
            mouse(from, true);
        }

        void drag(const math::vec2 &from, const math::vec2 &to, bool release = true) {
            press(from);
            for (int step = 1; step <= 4; ++step) {
                mouse(glm::mix(from, to, static_cast<f32>(step) / 4.0f), true);
            }
            if (release) {
                mouse(to, false, 2);
            }
        }

        void escape(const math::vec2 &point) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
            draw();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
            mouse(point, false, 2);
        }

        void save() {
            (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/handles"}}));
            REQUIRE_FALSE(context.scene_dirty());
        }

        [[nodiscard]] math::vec2 arrow() {
            panel.gizmo().set_operation(gizmo_operation::TRANSLATE);
            panel.gizmo().set_space(gizmo_space::WORLD);
            const auto centre = at(math::vec3(0.0f));
            // Use a real lit shaft outside the 18 px pivot exclusion, independent of the gizmo's size.
            for (int offset = 36; offset <= 84; offset += 3) {
                const auto point = centre + math::vec2(static_cast<f32>(offset), 0.0f);
                mouse(point, false, 3);
                if (panel.gizmo().is_over() && panel.gizmo().lit_axis() == gizmo_axis::X) {
                    return point;
                }
            }
            FAIL("no exposed X arrow under the pointer");
            return centre;
        }
    };
}

TEST_SUITE("editor/ui/light_handles") {
    TEST_CASE("light_handles - only the primary point or spot shows dots in the 3D Scene") {
        light_view view;
        const auto spot = view.add("Spot", renderer::light_type::SPOT);
        const auto sun = view.add("Sun", renderer::light_type::DIRECTIONAL);
        view.editor.pump(1);
        view.select({spot, view.lamp});
        CHECK(lamp_dots(view.panel).size() == 2);
        view.select({view.lamp, spot});
        CHECK(lamp_dots(view.panel).size() == 3);
        view.select({spot, sun});
        CHECK(lamp_dots(view.panel).empty());
        view.select({});
        CHECK(lamp_dots(view.panel).empty());
        view.select({view.lamp});
        view.context.set_view_mode(editor_context::view_mode::TWO_D);
        view.draw(2);
        CHECK(lamp_dots(view.panel).empty());
    }

    TEST_CASE("light_handles - point handles follow the rolled local frame and grow under the pointer") {
        light_view view;
        view.roll(90.0f);
        const auto from = view.at(view.in * 2.0f);
        const auto to = view.at(view.in * 3.0f);
        const auto normal = view.dot_at(from);
        view.mouse(from, false, 2);
        CHECK(view.dot_at(from).width > normal.width + 2.0f);
        view.drag(from, to);
        CHECK(view.light().range == doctest::Approx(3.0f).epsilon(0.01));
        CHECK(view.light().innerRange == 0.0f);
    }

    TEST_CASE("light_handles - a zero inner range grabs at 24 pixels and starts at zero") {
        light_view view;
        const auto centre = view.at(math::vec3(0.0f));
        const auto metre = view.at(view.in) - centre;
        const auto from = centre + glm::normalize(metre) * 24.0f;
        (void) view.dot_at(from);
        view.press(from);
        view.draw(2);
        CHECK(view.light().innerRange == 0.0f);
        CHECK_FALSE(view.context.undo().has_transaction(0));
        view.mouse(from + metre, true);
        view.mouse(from + metre, false);
        CHECK(view.light().innerRange == doctest::Approx(1.0f).epsilon(0.03));
        CHECK(view.light().range == 2.0f);
    }

    TEST_CASE("light_handles - dragging each cone rim measures its angle and the tip changes only range") {
        light_view view(renderer::light_type::SPOT);
        view.drag(view.rim(0.6f, 1.0f), view.rim(0.95f, 1.0f));
        CHECK(view.light().outerConeRadians == doctest::Approx(0.95f).epsilon(0.02));
        CHECK(view.light().innerConeRadians == 0.3f);
        const f32 outer = view.light().outerConeRadians;
        view.drag(view.rim(0.3f, -1.0f), view.rim(0.5f, -1.0f));
        CHECK(view.light().innerConeRadians == doctest::Approx(0.5f).epsilon(0.04));
        CHECK(view.light().outerConeRadians == outer);
        const f32 inner = view.light().innerConeRadians;
        const math::vec3 down(0.0f, -1.0f, 0.0f);
        view.drag(view.at(down * 2.0f), view.at(down * 3.0f));
        CHECK(view.light().range == doctest::Approx(3.0f).epsilon(0.01));
        CHECK(view.light().innerConeRadians == inner);
        CHECK(view.light().outerConeRadians == outer);
    }

    TEST_CASE("light_handles - touching limits stop independently and the range stays positive") {
        SUBCASE("point") {
            light_view view;
            view.light().innerRange = 1.0f;
            view.drag(view.at(view.in), view.at(view.in * 3.0f));
            CHECK(view.light().innerRange == 2.0f);
            CHECK(view.light().range == 2.0f);
            view.drag(view.at(view.out * 2.0f), view.at(view.out * 0.5f));
            CHECK(view.light().range == 2.0f);
            CHECK(view.light().innerRange == 2.0f);
        }
        SUBCASE("positive floor") {
            light_view view;
            view.drag(view.at(view.out * 2.0f), view.at(-view.out));
            CHECK(view.light().range == doctest::Approx(0.001f));
            CHECK(view.light().innerRange == 0.0f);
        }
        SUBCASE("spot") {
            light_view view(renderer::light_type::SPOT);
            view.drag(view.rim(0.3f, -1.0f), view.rim(0.9f, -1.0f));
            CHECK(view.light().innerConeRadians == 0.6f);
            CHECK(view.light().outerConeRadians == 0.6f);
            view.drag(view.rim(0.6f, 1.0f), view.rim(0.1f, 1.0f));
            CHECK(view.light().outerConeRadians == 0.6f);
            CHECK(view.light().innerConeRadians == 0.6f);
        }
    }

    TEST_CASE("light_handles - Ctrl uses the Move step in metres and the Rotate step in degrees") {
        SUBCASE("point") {
            light_view view;
            view.panel.gizmo().set_snap(false, 0.75f, 10.0f, 0.1f);
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
            view.drag(view.at(view.out * 2.0f), view.at(view.out * 2.4f));
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
            view.draw();
            CHECK(view.light().range == doctest::Approx(2.25f));
        }
        SUBCASE("spot") {
            light_view view(renderer::light_type::SPOT);
            view.panel.gizmo().set_snap(false, 0.75f, 10.0f, 0.1f);
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
            view.drag(view.rim(0.6f, 1.0f), view.rim(math::radians(42.0f), 1.0f));
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
            view.draw();
            CHECK(math::degrees(view.light().outerConeRadians) == doctest::Approx(40.0f));
        }
    }

    TEST_CASE("light_handles - the exposed arrow beside a dot moves the light and bypasses picking") {
        light_view view;
        const auto from = view.arrow();
        const auto to = from + math::vec2(32.0f, 0.0f);
        view.drag(from, to, false);
        CHECK(view.panel.gizmo().is_dragging());
        view.mouse(to, false);
        CHECK(view.x() > 0.1f);
        CHECK(view.light().range == 2.0f);
        CHECK(view.light().innerRange == 0.0f);
        CHECK(view.panel.pick_count() == 0);
    }


    TEST_CASE("light_handles - two rapid drags have separate Undo and Redo steps") {
        light_view view;
        auto &history = view.context.undo();
        const usize start = history.size();
        view.drag(view.at(view.out * 2.0f), view.at(view.out * 3.0f));
        const f32 first = view.light().range;
        REQUIRE(first == doctest::Approx(3.0f).epsilon(0.01));
        view.drag(view.at(view.out * first), view.at(view.out * 2.5f));
        const f32 second = view.light().range;
        REQUIRE(second == doctest::Approx(2.5f).epsilon(0.01));
        REQUIRE(history.size() == start + 2);
        const auto entries = history.entries();
        for (usize index = start; index < entries.size(); ++index) {
            CHECK(entries[index]->label == "Range");
            REQUIRE(entries[index]->undo.size() == 1);
            REQUIRE(entries[index]->redo.size() == 1);
            CHECK(entries[index]->redo.front().name == "component.set");
            CHECK(entries[index]->redo.front().coalesceKey != 0);
        }
        CHECK(entries[start]->redo.front().coalesceKey != entries[start + 1]->redo.front().coalesceKey);
        (void) view.editor.ok("history.undo");
        CHECK(view.light().range == first);
        (void) view.editor.ok("history.undo");
        CHECK(view.light().range == 2.0f);
        (void) view.editor.ok("history.redo");
        CHECK(view.light().range == first);
        (void) view.editor.ok("history.redo");
        CHECK(view.light().range == second);
    }

    TEST_CASE("light_handles - Escape restores a dirty scene without taking back earlier edits") {
        light_view view;
        REQUIRE(view.context.scene_dirty());
        const auto before = view.context.undo().size();
        const auto edits = view.context.scene_edits();
        const auto to = view.at(view.out * 3.0f);
        view.drag(view.at(view.out * 2.0f), to, false);
        REQUIRE(view.light().range > 2.5f);
        REQUIRE(view.context.undo().has_transaction(0));
        const auto held = view.context.scene_edits();
        CHECK(held > edits);
        view.escape(to);
        CHECK(view.light().range == 2.0f);
        CHECK(view.context.scene_edits() > held);
        CHECK(view.context.scene_dirty());
        CHECK_FALSE(view.context.undo().has_transaction(0));
        CHECK(view.context.undo().size() == before);
    }

    TEST_CASE("light_handles - returning to the press before release leaves no step") {
        light_view view;
        view.save();
        auto &history = view.context.undo();
        const auto revision = history.revision();
        const auto from = view.at(view.out * 2.0f);
        view.drag(from, view.at(view.out * 3.0f), false);
        REQUIRE(view.context.scene_dirty());
        REQUIRE(view.light().range > 2.5f);
        view.mouse(from, true);
        view.mouse(from, false);
        CHECK(view.light().range == 2.0f);
        CHECK_FALSE(view.context.scene_dirty());
        CHECK_FALSE(history.has_transaction(0));
        CHECK(history.revision() == revision);
    }

    TEST_CASE("light_handles - cancelling at the saved mark preserves Redo and both history budgets") {
        light_view view;
        auto &history = view.context.undo();
        const auto from = view.at(view.out * 2.0f);
        view.drag(from, view.at(view.out * 3.0f));
        const f32 later = view.light().range;
        REQUIRE(later > 2.5f);
        (void) view.editor.ok("history.undo");
        view.save();
        REQUIRE(history.can_redo());
        const auto cursor = history.cursor();
        const auto size = history.size();
        const auto bytes = history.byte_size();
        const auto disk = history.disk_size();
        const auto revision = view.context.revision();
        const auto to = view.at(view.out * 1.5f);
        view.drag(from, to, false);
        REQUIRE(view.light().range < 1.8f);
        view.escape(to);
        CHECK(view.context.revision() > revision);
        CHECK_FALSE(view.context.scene_dirty());
        CHECK(history.cursor() == cursor);
        CHECK(history.size() == size);
        CHECK(history.byte_size() == bytes);
        CHECK(history.disk_size() == disk);
        REQUIRE(history.can_redo());
        (void) view.editor.ok("history.redo");
        CHECK(view.light().range == later);
    }

    TEST_CASE("light_handles - a save or an unrelated edit during the drag prevents a false clean mark") {
        light_view view;
        view.save();
        const auto to = view.at(view.out * 3.0f);
        view.drag(view.at(view.out * 2.0f), to, false);
        REQUIRE(view.light().range > 2.5f);
        SUBCASE("the file now holds the intermediate range") {
            view.refuse("scene.save");
            REQUIRE(view.context.scene_dirty());
            view.act("scene.save");
            REQUIRE_FALSE(view.context.scene_dirty());
        }
        SUBCASE("the person edited a different field") {
            const auto edit = [&](f32 inner) {
                return core::json::object({
                  {"entity", view.lamp.to_string()}, {"path", "light.lightData.innerRange"}, {"value", inner}
                });
            };
            view.refuse("component.set", edit(0.4f));
            view.act("component.set", edit(0.8f));
            REQUIRE(view.light().innerRange == 0.8f);
        }
        view.escape(to);
        CHECK(view.light().range == 2.0f);
        CHECK(view.context.scene_dirty());
        CHECK_FALSE(view.context.undo().has_transaction(0));
    }

    TEST_CASE("light_handles - Play attributes a pinned range to Gizmo and Stop records it once") {
        light_view view;
        auto &history = view.context.undo();
        const auto start = history.size();
        (void) view.editor.ok("play.start");
        (void) view.editor.ok("play.persist", core::json::object({
          {"entity", view.lamp.to_string()}, {"path", "conjure.renderer.light.lightData.range"}
        }));
        view.select({view.lamp});
        view.drag(view.at(view.out * 2.0f), view.at(view.out * 3.0f));
        const f32 moved = view.light().range;
        REQUIRE(moved > 2.5f);
        CHECK(history.size() == start);
        CHECK_FALSE(history.has_transaction(0));
        auto &play = view.context.play();
        REQUIRE(play.persisted().size() == 1);
        CHECK(play.changed_by(play.persisted().entries()[0]) == edit_origin::GIZMO);
        CHECK(play.ui_origin() == edit_origin::EDITOR);
        (void) view.editor.ok("play.stop");
        REQUIRE(history.size() == start + 1);
        CHECK(view.light().range == moved);
        (void) view.editor.ok("history.undo");
        CHECK(view.light().range == 2.0f);
    }


    TEST_CASE("light_handles - a lost target, focus, scene, or Play session ends the drag") {
        light_view view;
        const auto from = view.at(view.out * 2.0f);
        const auto to = view.at(view.out * 3.0f);
        SUBCASE("the target disappears after a live edit") {
            view.drag(from, to, false);
            REQUIRE(view.context.undo().has_transaction(0));
            SUBCASE("selection") {
                view.context.selection().clear();
            }
            SUBCASE("deletion") {
                const auto lamp = [&]() { return core::json::object({{"entity", view.lamp.to_string()}}); };
                view.refuse("entity.destroy", lamp());
                view.act("entity.destroy", lamp());
            }
            SUBCASE("another tool changed this value") {
                const auto edit = [&](f32 range) {
                    return core::json::object({
                      {"entity", view.lamp.to_string()}, {"path", "light.lightData.range"}, {"value", range}
                    });
                };
                view.refuse("component.set", edit(5.0f));
                view.act("component.set", edit(4.0f));
                view.escape(to);
                CHECK(view.light().range == 4.0f);
            }
            SUBCASE("focus") {
                ImGui::GetIO().AddFocusEvent(false);
                view.draw();
                ImGui::GetIO().AddFocusEvent(true);
            }
            view.draw(2);
        }
        SUBCASE("close before the first movement") {
            view.press(from);
            (void) view.editor.ok("scene.close", core::json::object({{"discard", true}}));
            view.mouse(to, true);
            CHECK_FALSE(view.context.has_scene());
        }
        SUBCASE("press in Edit and move in Play") {
            view.press(from);
            (void) view.editor.ok("play.start");
            view.mouse(to, true, 2);
            CHECK(view.light().range == 2.0f);
            view.mouse(to, false);
            (void) view.editor.ok("play.stop");
        }
        SUBCASE("stop before releasing") {
            (void) view.editor.ok("play.start");
            view.select({view.lamp});
            view.drag(from, to, false);
            REQUIRE(view.light().range > 2.5f);
            (void) view.editor.ok("play.stop");
            view.mouse(view.at(view.out * 4.0f), true, 2);
            CHECK(view.light().range == 2.0f);
        }
        CHECK_FALSE(view.context.undo().has_transaction(0));
        view.mouse(to, false);
    }

    TEST_CASE("light_handles - a hidden tab or hidden controls release the transaction until a new press") {
        light_view view;
        const auto before = view.context.undo().size();
        const auto to = view.at(view.out * 3.0f);
        view.drag(view.at(view.out * 2.0f), to, false);
        REQUIRE(view.context.undo().has_transaction(0));
        const f32 live = view.light().range;
        SUBCASE("hidden tab") {
            view.draw(2, false);
            CHECK_FALSE(view.panel.is_shown());
        }
        SUBCASE("Icons off") {
            view.context.debug_draw().icons = false;
            view.draw();
            CHECK(lamp_dots(view.panel).empty());
        }
        SUBCASE("Gizmos off") {
            view.context.debug_draw().gizmos = false;
            view.draw();
            CHECK(lamp_dots(view.panel).empty());
        }
        CHECK_FALSE(view.context.undo().has_transaction(0));
        CHECK(view.context.undo().size() == before + 1);
        view.context.debug_draw().icons = true;
        view.context.debug_draw().gizmos = true;
        const auto further = view.at(view.out * 4.0f);
        view.mouse(further, true, 2);
        CHECK(view.light().range == live);
        view.mouse(further, false);
        view.drag(view.at(view.out * live), further);
        CHECK(view.light().range == doctest::Approx(4.0f).epsilon(0.01));
    }

    TEST_CASE("light_handles - a steady Scene frame allocates nothing with or without a selected lamp") {
        light_view view;
        REQUIRE(lamp_dots(view.panel).size() == 2);
        view.draw(2);
        CONJURE_CHECK_NO_ALLOCATIONS(view.draw());
        view.select({});
        REQUIRE(lamp_dots(view.panel).empty());
        CONJURE_CHECK_NO_ALLOCATIONS(view.draw());
    }

    TEST_CASE("light_handles - exactly one dot per value from 48 camera sides") {
        light_view view;
        const auto spot = view.add("Spot", renderer::light_type::SPOT);
        view.editor.pump(1);
        for (i32 side = 0; side < 48; ++side) {
            CAPTURE(side);
            const f32 azimuth = static_cast<f32>(side) * math::TWO_PI / 48.0f;
            const f32 elevation = std::sin(static_cast<f32>(side) * 0.71f) * 1.3f;
            const math::vec3 eye(
              std::sin(azimuth) * std::cos(elevation),
              std::sin(elevation),
              std::cos(azimuth) * std::cos(elevation)
            );
            view.context.camera().set_look_at(eye * 12.0f, math::vec3(0.0f));
            view.select({view.lamp});
            const auto dots = lamp_dots(view.panel);
            REQUIRE(dots.size() == 2);
            const auto centre = view.at(math::vec3(0.0f));
            CHECK(glm::distance(centre, dots[0].centre) > 32.0f);
            CHECK(std::abs(glm::distance(centre, dots[1].centre) - 24.0f) < 1.5f);
            view.select({spot});
            REQUIRE(lamp_dots(view.panel).size() == 3);
            (void) view.dot_at(view.at(math::vec3(0.0f, -2.0f, 0.0f)));
        }
    }

    TEST_CASE("light_handles - when the first line points at the eye the next sideways line works") {
        light_view view;
        view.context.camera().set_look_at(view.out * 9.0f, math::vec3(0.0f));
        view.draw(2);
        const auto from = view.at(view.in * 2.0f);
        (void) view.dot_at(from);
        view.drag(from, view.at(view.in * 3.0f));
        CHECK(view.light().range == doctest::Approx(3.0f).epsilon(0.01));
        CHECK(view.light().innerRange == 0.0f);
    }

    TEST_CASE("light_handles - equal inner and outer values have separate draggable dots") {
        SUBCASE("point") {
            light_view view;
            view.light().innerRange = 2.0f;
            view.draw();
            const auto inner = view.at(view.in * 2.0f);
            const auto outer = view.at(view.out * 2.0f);
            (void) view.dot_at(inner);
            (void) view.dot_at(outer);
            view.drag(inner, view.at(view.in));
            CHECK(view.light().innerRange == doctest::Approx(1.0f).epsilon(0.03));
            CHECK(view.light().range == 2.0f);
            view.drag(outer, view.at(view.out * 3.0f));
            CHECK(view.light().range == doctest::Approx(3.0f).epsilon(0.01));
        }
        SUBCASE("spot") {
            light_view view(renderer::light_type::SPOT);
            view.light().innerConeRadians = 0.6f;
            view.draw();
            (void) view.dot_at(view.rim(0.6f, 1.0f));
            const auto inner = view.rim(0.6f, -1.0f);
            (void) view.dot_at(inner);
            view.drag(inner, view.rim(0.3f, -1.0f));
            CHECK(view.light().innerConeRadians == doctest::Approx(0.3f).epsilon(0.06));
            CHECK(view.light().outerConeRadians == 0.6f);
        }
    }

    TEST_CASE("light_handles - no inner dot when the projected range is under 24 pixels") {
        light_view view;
        const auto centre = view.at(math::vec3(0.0f));
        const f32 metre = glm::distance(centre, view.at(view.out));
        view.light().range = 20.0f / metre;
        view.draw();
        REQUIRE(lamp_dots(view.panel).size() == 1);
        (void) view.dot_at(view.at(view.out * view.light().range));
        view.light().range = 26.0f / metre;
        view.draw();
        REQUIRE(lamp_dots(view.panel).size() == 2);
        (void) view.dot_at(centre + glm::normalize(view.at(view.in) - centre) * 24.0f);
    }

    TEST_CASE("light_handles - a dot over a Move arrow wins the press") {
        light_view view;
        view.roll(-45.0f);
        const auto from = view.arrow();
        const auto centre = view.at(math::vec3(0.0f));
        const f32 metre = glm::distance(centre, view.at(math::vec3(1.0f, 0.0f, 0.0f)));
        const f32 start = (from.x - centre.x) / metre;
        view.light().range = start;
        view.mouse(from, false, 3);
        (void) view.dot_at(from);
        REQUIRE_FALSE(view.panel.gizmo().is_over());
        const auto to = from + math::vec2(metre, 0.0f);
        view.drag(from, to, false);
        CHECK_FALSE(view.panel.gizmo().is_dragging());
        view.mouse(to, false);
        CHECK(view.light().range == doctest::Approx(start + 1.0f).epsilon(0.02));
        CHECK(view.x() == 0.0f);
        CHECK(view.panel.pick_count() == 0);
    }

    TEST_CASE("light_handles - the dots stay in every tool") {
        light_view view;
        for (const auto tool : {gizmo_operation::TRANSLATE, gizmo_operation::ROTATE, gizmo_operation::SCALE}) {
            CAPTURE(static_cast<u32>(tool));
            view.panel.gizmo().set_operation(tool);
            view.draw(2);
            (void) view.dot_at(view.at(view.out * 2.0f));
            CHECK(lamp_dots(view.panel).size() == 2);
        }
    }
}

namespace {
    // Midnight's accent, more saturated and at 42 percent brightness: only a volume's handles use it.
    constexpr theme_colour PIN_BORDER{17, 50, 107, 255};

    // In front, to the right, and above: the camera sees the right, the upper, and the front side of a volume.
    const math::vec3 VOLUME_EYE(7.5f, 5.0f, 10.0f);

    constexpr std::string_view VOLUME_TYPE = "conjure.renderer.post_process_volume";

    using volume_data = renderer::post_process_volume_component;

    /// <summary>
    /// A box of 4 by 2 by 3 metres that fades over one.
    /// </summary>
    [[nodiscard]] volume_data box_volume() {
        volume_data data = {};
        data.size = math::vec3(4.0f, 2.0f, 3.0f);
        data.fadeDistance = 1.0f;
        return data;
    }

    [[nodiscard]] volume_data ball_volume() {
        volume_data data = {};
        data.shape = renderer::volume_shape::SPHERE;
        data.radius = 1.5f;
        data.fadeDistance = 1.0f;
        return data;
    }

    // A handle's place on the line it is dragged along: 'along' metres from 'origin'.
    struct volume_grip {
        math::vec3 origin = {};
        math::vec3 line = {};
        f32 along = 0.0f;
    };

    // The Scene view of a light's tests with a volume in the lamp's place.
    struct volume_view {
        light_view view{renderer::light_type::POINT};
        editor_context &context = view.context;
        core::uuid cave = {};

        explicit volume_view(const volume_data &data = box_volume()) {
            (void) view.editor.ok("entity.destroy", core::json::object({{"entity", view.lamp.to_string()}}));
            cave = add("Cave", data);
            view.context.camera().set_look_at(VOLUME_EYE, math::vec3(0.0f));
            view.select({cave});
        }

        [[nodiscard]] core::uuid add(std::string_view name, const volume_data &data) {
            const auto id = core::uuid::parse(view.editor.create_entity(name));
            REQUIRE(id.has_value());
            CONJURE_REQUIRE_OK(context.world().add<volume_data>(view.editor.scene().find_guid(*id), data));
            view.editor.pump(1);
            return *id;
        }

        [[nodiscard]] ecs::entity entity() {
            return view.editor.scene().find_guid(cave);
        }

        [[nodiscard]] volume_data data() {
            const ecs::world &world = context.world();
            return CONJURE_REQUIRE_NOT_NULL(world.get<volume_data>(entity()));
        }

        // The shape its effects have, not the one that is drawn.
        [[nodiscard]] renderer::post_process_shape shape() {
            const auto pose = view.editor.scene().world_transform_of(entity());
            REQUIRE(pose.has_value());
            return renderer::make_post_process_shape(data(), *pose);
        }

        void place(core::json::document pose) {
            pose.set("entity", cave.to_string());
            (void) view.editor.ok("entity.set_transform", std::move(pose));
            view.editor.pump(1);
            view.draw(2);
        }

        void look(const math::vec3 &eye) {
            context.camera().set_look_at(eye, math::vec3(0.0f));
            view.draw(2);
        }

        void look_flat() {
            (void) view.editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            look(math::vec3(0.0f, 0.0f, 10.0f));
        }

        [[nodiscard]] math::vec2 at(const volume_grip &grip, f32 further = 0.0f) {
            return view.at(grip.origin + grip.line * (grip.along + further));
        }

        // A pin stands 26 pixels out from its foot.
        [[nodiscard]] volume_grip pulled_out(volume_grip foot) {
            const auto from = at(foot);
            f32 low = 0.0f;
            f32 high = 3.0f;
            for (u32 step = 0; step < 40; ++step) {
                const f32 middle = (low + high) * 0.5f;
                (glm::distance(at(foot, middle), from) < 26.0f ? low : high) = middle;
            }
            foot.along += low;
            return foot;
        }

        // The pin of the side that faces the camera across one of the box's own axes.
        [[nodiscard]] volume_grip side(glm::length_t axis) {
            const auto placed = shape();
            const auto &camera = context.camera();
            const auto eye = camera.is_orthographic() ? -camera.forward() : camera.position() - placed.centre;
            const auto normal = glm::transpose(placed.worldToBox)[axis];
            const auto line = glm::dot(normal, eye) < 0.0f ? -normal : normal;
            return pulled_out({placed.centre, line, placed.halfSize[axis]});
        }

        // The pin at the right of a sphere, where a line from the eye touches it.
        [[nodiscard]] volume_grip radius() {
            const auto placed = shape();
            const auto &camera = context.camera();
            const auto eye = camera.position() - placed.centre;
            const auto right = glm::normalize(glm::cross(camera.forward(), math::vec3(0.0f, 1.0f, 0.0f)));
            const f32 sine = placed.radius / glm::length(eye);
            const auto line = right * std::sqrt(1.0f - sine * sine) + glm::normalize(eye) * sine;
            return pulled_out({placed.centre, line, placed.radius});
        }

        // The fade dot of an upright box beside one of its edges, where a line from the eye touches the fade's end.
        // 'edge' names the two sides that meet there: from VOLUME_EYE the left and the front one.
        [[nodiscard]] volume_grip fade(const math::vec3 &edge = math::vec3(-1.0f, 0.0f, 1.0f)) {
            const auto placed = shape();
            const auto middle = placed.centre + edge * placed.halfSize;
            const auto eye = (context.camera().position() - middle) * glm::abs(edge);
            const auto towards = glm::normalize(eye);
            const auto away = glm::normalize(edge - towards * glm::dot(edge, towards));
            const f32 sine = placed.fadeDistance / glm::length(eye);
            return {middle, towards * sine + away * std::sqrt(1.0f - sine * sine), placed.fadeDistance};
        }

        [[nodiscard]] bool shows(const volume_grip &grip) {
            const auto around = kit::rect::at(at(grip) - 7.0f, math::vec2(14.0f));
            return vertices_in(view.panel, PIN_BORDER, around) >= 8;
        }

        [[nodiscard]] bool has_handles() const {
            return vertices_in(view.panel, PIN_BORDER, picture_of(view.panel)) > 0;
        }

        // The lines of the outline at one strength. Each has two opaque vertices at either end.
        [[nodiscard]] usize lines(u8 alpha) const {
            theme_colour ink = token(kit::colour_token::ACCENT);
            ink.a = alpha;
            return vertices_in(view.panel, ink, picture_of(view.panel)) / 4;
        }

        void drag(const volume_grip &grip, f32 further, bool release = true) {
            view.drag(at(grip), at(grip, further), release);
        }

        // What one more frame writes, the pointer as it is. The kit hands every text to ImGui's log once it has fonts.
        [[nodiscard]] std::string texts() {
            std::string logged = {};
            view.panel.update(context);
            view.input.begin_frame();
            {
                const editor_test::kit_frame frame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(view.size.x, view.size.y), ImGuiCond_Always);
                ImGui::LogToBuffer();
                view.panel.draw(context);
                logged = ImGui::GetCurrentContext()->LogBuffer.c_str();
                ImGui::LogFinish();
            }
            view.input.end_frame();
            return logged;
        }
    };

    // The pointer lies on whole pixels, so a drag ends within a few hundredths of a metre of the place it aims at.
    [[nodiscard]] bool about(f32 value, f32 expected) {
        return std::abs(value - expected) < 0.15f;
    }
}

TEST_SUITE("editor/ui/volume_handles") {
    TEST_CASE("volume_handles - only the Select tool has handles, and every tool keeps the outline") {
        volume_view cave;
        for (const auto tool : {gizmo_operation::SELECT, gizmo_operation::TRANSLATE, gizmo_operation::ROTATE,
          gizmo_operation::SCALE, gizmo_operation::SELECT}) {
            CAPTURE(static_cast<u32>(tool));
            cave.view.panel.gizmo().set_operation(tool);
            cave.view.draw(2);
            const bool select = tool == gizmo_operation::SELECT;
            CHECK(cave.has_handles() == select);
            for (glm::length_t axis = 0; axis < 3; ++axis) {
                CHECK(cave.shows(cave.side(axis)) == select);
            }
            CHECK(cave.shows(cave.fade()) == select);

            // Move's blue XY plane uses the same ink. Count the actual rear edges at their
            // projected endpoints. Each has two opaque vertices at each end of its stroke.
            const auto box = cave.shape();
            const auto back = box.centre - box.halfSize;
            auto ink = token(kit::colour_token::ACCENT);
            ink.a = 97;
            const auto at_corner = [&](const math::vec3 &corner) {
                const auto point = cave.view.at(corner);
                return vertices_in(cave.view.panel, ink, kit::rect::at(point - 2.0f, math::vec2(4.0f)));
            };
            CHECK(at_corner(back) == 6);
            usize rearEdges = 0;
            for (glm::length_t axis = 0; axis < 3; ++axis) {
                auto end = back;
                end[axis] += 2.0f * box.halfSize[axis];
                if (at_corner(end) == 2) {
                    ++rearEdges;
                }
            }
            CHECK(rearEdges == 3);
        }
    }

    TEST_CASE("volume_handles - a volume that is not selected shows a faint outline and no handles") {
        volume_view cave;
        cave.view.select({});
        CHECK_FALSE(cave.has_handles());
        CHECK(cave.lines(89) == 9);
        CHECK(cave.lines(34) == 3);
        CHECK(cave.lines(97) == 0);
        cave.view.select({cave.cave});
        CHECK(cave.has_handles());
        CHECK(cave.lines(89) == 0);
        CHECK(cave.lines(97) == 3);
    }

    TEST_CASE("volume_handles - pointing at a handle names it and its value before the press") {
        testing::temp_directory folder = {};
        std::vector<std::string_view> labels = {};
        const auto check = [&](volume_view &cave, std::span<const volume_grip> grips) {
            cave.view.widgets.load_fonts(folder.path() / "fonts");
            cave.view.draw(2);
            theme_colour glow = token(kit::colour_token::ACCENT);
            glow.a = 45;
            const auto lit = [&] {
                return vertices_in(cave.view.panel, glow, picture_of(cave.view.panel)) > 0;
            };
            const auto before = cave.data();
            const auto expect = [&](std::string_view shown) {
                const auto text = cave.texts();
                for (const auto label : labels) {
                    CAPTURE(label);
                    CHECK((text.find(label) != std::string::npos) == (label == shown));
                }
                CHECK(lit() == shown.starts_with("Size"));
            };
            expect("");
            REQUIRE(grips.size() == labels.size());
            for (usize index = 0; index < grips.size(); ++index) {
                cave.view.mouse(cave.at(grips[index]), false, 2);
                expect(labels[index]);
                cave.view.mouse(cave.at(grips[index]) + math::vec2(0.0f, 10.0f), false, 2);
                expect("");
            }
            CHECK(cave.data() == before);
            CHECK_FALSE(cave.context.undo().has_transaction(0));
        };
        SUBCASE("a box") {
            auto data = box_volume();
            data.size = math::vec3(6.0f, 3.2f, 5.0f);
            data.fadeDistance = 1.4f;
            volume_view cave(data);
            labels = {"Size X: 6", "Size Y: 3.2", "Size Z: 5", "Fade: 1.4"};
            check(cave, std::array{cave.side(0), cave.side(1), cave.side(2), cave.fade()});
        }
        SUBCASE("a sphere") {
            volume_view cave(ball_volume());
            labels = {"Radius: 1.5"};
            check(cave, std::array{cave.radius()});
        }
    }

    TEST_CASE("volume_handles - dragging a pin moves its side alone, never the opposite one or the object") {
        auto data = box_volume();
        auto pose = core::json::document::object();
        SUBCASE("a plain box") {
        }
        SUBCASE("a turned box with an offset") {
            data.offset = math::vec3(0.5f, 0.25f, -0.5f);
            pose.set("rotation", core::json::array({0.0f, 30.0f, 0.0f}));
        }
        SUBCASE("uneven scale") {
            pose.set("scale", core::json::array({0.5f, 2.0f, 1.5f}));
        }
        SUBCASE("a mirrored box with an offset") {
            data.offset = math::vec3(0.5f, 0.25f, -0.5f);
            pose.set("scale", core::json::array({-2.0f, 1.0f, 1.0f}));
        }
        volume_view cave(data);
        cave.place(std::move(pose));
        auto &scene = cave.view.editor.scene();
        const auto child = core::uuid::parse(cave.view.editor.create_entity("Crystal", cave.cave.to_string()));
        REQUIRE(child.has_value());
        cave.view.editor.pump(1);
        const auto poses = [&] {
            std::vector<math::mat4> found = {};
            for (const auto &guid : {cave.cave, *child}) {
                const auto world = scene.world_transform_of(scene.find_guid(guid));
                REQUIRE(world.has_value());
                found.push_back(world->to_matrix());
            }
            return found;
        };
        const auto start = poses();
        const auto steps = cave.context.undo().size();
        for (const f32 around : {1.0f, -1.0f}) {
            CAPTURE(around);
            // From the other side of the volume each axis has its opposite side in view.
            cave.look(VOLUME_EYE * around);
            for (glm::length_t axis = 0; axis < 3; ++axis) {
                CAPTURE(axis);
                const auto before = cave.data();
                const auto placed = cave.shape();
                const auto grip = cave.side(axis);
                REQUIRE(cave.shows(grip));
                cave.drag(grip, 0.5f);
                const auto after = cave.data();
                const auto now = cave.shape();
                const f32 moved = (now.halfSize[axis] - placed.halfSize[axis]) * 2.0f;
                CHECK(about(moved, 0.5f));
                const auto far_side = [&](const renderer::post_process_shape &shape) {
                    return shape.centre - grip.line * shape.halfSize[axis];
                };
                CHECK(testing::approx_equal(far_side(now), far_side(placed), 1.0e-4f));
                auto expected = before;
                expected.size[axis] = after.size[axis];
                expected.offset[axis] = after.offset[axis];
                CHECK(after == expected);
            }
        }
        CHECK(cave.context.undo().size() == steps + 6);
        CHECK(poses() == start);
        CHECK(cave.view.panel.pick_count() == 0);
    }

    TEST_CASE("volume_handles - the pins work in 2D, where lights have no dots") {
        volume_view cave;
        cave.look_flat();
        CHECK_FALSE(cave.shows({math::vec3(0.0f), math::vec3(0.0f, 0.0f, 1.0f), 1.5f}));
        for (glm::length_t axis = 0; axis < 2; ++axis) {
            CAPTURE(axis);
            const auto before = cave.data();
            const auto grip = cave.side(axis);
            REQUIRE(cave.shows(grip));
            cave.drag(grip, 0.5f);
            const auto after = cave.data();
            CHECK(about(after.size[axis], before.size[axis] + 0.5f));
            CONJURE_CHECK_APPROX(after.offset[axis], (after.size[axis] - before.size[axis]) * 0.5f);
        }
        CHECK(cave.data().size.z == 3.0f);
        CHECK(cave.data().offset.z == 0.0f);
    }

    TEST_CASE("volume_handles - the radius and the fade change their own number alone") {
        SUBCASE("the radius of a scaled sphere") {
            volume_view cave(ball_volume());
            // The largest scale counts, so a metre in the view is half a metre of radius.
            cave.place(core::json::object({{"scale", core::json::array({1.0f, 2.0f, 0.5f})}}));
            const auto grip = cave.radius();
            REQUIRE(cave.shows(grip));
            cave.drag(grip, 1.0f);
            auto expected = ball_volume();
            expected.radius = cave.data().radius;
            CHECK(about(expected.radius, 2.0f));
            CHECK(cave.data() == expected);
            CHECK(cave.context.undo().entries().back()->label == "Radius");
        }
        SUBCASE("the fade of a box") {
            volume_view cave;
            const auto grip = cave.fade();
            REQUIRE(cave.shows(grip));
            cave.drag(grip, 0.75f);
            auto expected = box_volume();
            expected.fadeDistance = cave.data().fadeDistance;
            CHECK(about(expected.fadeDistance, 1.75f));
            CHECK(cave.data() == expected);
            CHECK(cave.context.undo().entries().back()->label == "Fade");
        }
    }

    TEST_CASE("volume_handles - dragging the sphere fade dot changes the fade alone") {
        volume_view cave(ball_volume());
        cave.look(math::vec3(0.0f, 0.0f, 10.0f));
        const auto before = cave.data();
        const auto steps = cave.context.undo().size();

        // The upper left dot sits on the apparent rim of the outer sphere. At the tangent point
        // the radius points towards the eye by the sine of the angle the rim makes there.
        const auto diagonal = glm::normalize(math::vec3(-1.0f, 1.0f, 0.0f));
        const f32 outer = before.radius + before.fadeDistance;
        const f32 sine = outer / 10.0f;
        const auto normal = diagonal * std::sqrt(1.0f - sine * sine) + math::vec3(0.0f, 0.0f, sine);
        const volume_grip dot{math::vec3(0.0f), normal, outer};
        REQUIRE(cave.shows(dot));
        cave.drag(dot, 0.75f);

        auto expected = before;
        expected.fadeDistance = cave.data().fadeDistance;
        CHECK(about(expected.fadeDistance, before.fadeDistance + 0.75f));
        CHECK(cave.data() == expected);
        REQUIRE(cave.context.undo().size() == steps + 1);
        CHECK(cave.context.undo().entries().back()->label == "Fade");
        (void) cave.view.editor.ok("history.undo");
        CHECK(cave.data() == before);
    }

    TEST_CASE("volume_handles - only the nearer of a light dot and a volume pin moves") {
        light_view view;
        const auto lamp = view.editor.scene().find_guid(view.lamp);
        const auto tip = view.out * view.light().range;
        const auto dot = view.at(tip);
        const f32 metre = glm::distance(view.at(math::vec3(1.0f, 0.0f, 0.0f)), view.at(math::vec3(0.0f)));

        // Put the right face 30 pixels to the left of the range dot on the same object. Its pin
        // extends 26 pixels, so either centre lies within both seven-pixel hit circles.
        auto box = box_volume();
        box.offset = tip;
        box.offset.x -= box.size.x * 0.5f + 30.0f / metre;
        CONJURE_REQUIRE_OK(view.context.world().add<volume_data>(lamp, box));
        view.editor.pump(1);
        view.select({view.lamp});
        const auto pin = dot - math::vec2(4.0f, 0.0f);
        REQUIRE(vertices_in(view.panel, PIN_BORDER, kit::rect::at(pin - 7.0f, math::vec2(14.0f))) >= 8);
        const auto width = view.dot_at(dot).width;
        const auto steps = view.context.undo().size();
        const auto volume = [&]() {
            const ecs::world &world = view.context.world();
            return CONJURE_REQUIRE_NOT_NULL(world.get<volume_data>(lamp));
        };

        SUBCASE("the pointer is nearer the range dot") {
            view.mouse(dot, false, 2);
            CHECK(view.dot_at(dot).width > width + 2.0f);
            view.drag(dot, view.at(view.out * 2.5f));
            CHECK(about(view.light().range, 2.5f));
            CHECK(volume() == box);
        }
        SUBCASE("the pointer is nearer the side pin") {
            view.mouse(pin, false, 2);
            CHECK(view.dot_at(dot).width == width);
            view.drag(pin, pin + math::vec2(0.5f * metre, 0.0f));
            CHECK(view.light().range == 2.0f);
            auto expected = box;
            expected.size.x = volume().size.x;
            expected.offset.x = volume().offset.x;
            CHECK(about(expected.size.x, box.size.x + 0.5f));
            CHECK(about(expected.offset.x, box.offset.x + 0.25f));
            CHECK(volume() == expected);
        }
        CHECK(view.light().innerRange == 0.0f);
        REQUIRE(view.context.undo().size() == steps + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.light().range == 2.0f);
        CHECK(volume() == box);
    }

    TEST_CASE("volume_handles - Ctrl snaps the size to the Move step and the label follows") {
        testing::temp_directory folder = {};
        volume_view cave;
        cave.view.widgets.load_fonts(folder.path() / "fonts");
        cave.view.panel.gizmo().set_snap(false, 0.75f, 10.0f, 0.1f);
        cave.view.draw(2);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
        cave.drag(cave.side(0), 0.4f, false);
        CHECK(cave.data().size.x == doctest::Approx(4.5f));
        CHECK(cave.data().offset.x == doctest::Approx(0.25f));
        CHECK(cave.texts().find("Size X: 4.5") != std::string::npos);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
        cave.view.mouse(math::vec2(-40.0f), false, 2);
    }

    TEST_CASE("volume_handles - a size stops at a centimetre and a fade at zero") {
        SUBCASE("a side") {
            volume_view cave;
            const auto far_side = cave.shape().centre.x - cave.shape().halfSize.x;
            cave.drag(cave.side(0), -5.0f);
            CHECK(cave.data().size.x == doctest::Approx(0.01f));
            CHECK(cave.shape().centre.x - cave.shape().halfSize.x == doctest::Approx(far_side));
        }
        SUBCASE("the radius") {
            volume_view cave(ball_volume());
            cave.drag(cave.radius(), -3.0f);
            CHECK(cave.data().radius == doctest::Approx(0.01f));
        }
        SUBCASE("the fade, which can be drawn out again") {
            volume_view cave;
            cave.drag(cave.fade(), -2.0f);
            CHECK(cave.data().fadeDistance == 0.0f);
            // Without a fade the edge farthest from the pins is the upper left one.
            const auto grip = cave.fade(math::vec3(-1.0f, 1.0f, 0.0f));
            REQUIRE(cave.shows(grip));
            cave.drag(grip, 0.5f);
            CHECK(about(cave.data().fadeDistance, 0.5f));
        }
    }

    TEST_CASE("volume_handles - a drag goes on when the volume gets too small for handles") {
        volume_view cave(ball_volume());
        const auto grip = cave.radius();
        cave.drag(grip, -1.2f, false);
        REQUIRE(cave.data().radius < 0.5f);
        // A frame draws the volume before the pointer changes it.
        cave.view.draw();
        CHECK_FALSE(cave.has_handles());
        CHECK(cave.context.undo().has_transaction(0));
        cave.view.mouse(cave.at(grip, 0.5f), true, 2);
        cave.view.mouse(cave.at(grip, 0.5f), false, 2);
        CHECK(about(cave.data().radius, 2.0f));
        CHECK(cave.has_handles());
    }

    TEST_CASE("volume_handles - each drag is one Undo and one Redo step") {
        volume_view cave;
        auto &history = cave.context.undo();
        const auto start = history.size();
        const auto before = cave.data();
        cave.drag(cave.side(0), 0.5f);
        const auto first = cave.data();
        REQUIRE(first.size.x > 4.2f);
        cave.drag(cave.side(1), 0.5f);
        const auto second = cave.data();
        REQUIRE(second.size.y > 2.2f);
        REQUIRE(history.size() == start + 2);
        CHECK(history.entries()[start]->label == "Size X");
        CHECK(history.entries()[start + 1]->label == "Size Y");
        (void) cave.view.editor.ok("history.undo");
        CHECK(cave.data() == first);
        (void) cave.view.editor.ok("history.undo");
        CHECK(cave.data() == before);
        (void) cave.view.editor.ok("history.redo");
        CHECK(cave.data() == first);
        (void) cave.view.editor.ok("history.redo");
        CHECK(cave.data() == second);
    }

    TEST_CASE("volume_handles - Escape puts a side back and keeps Redo and the saved mark") {
        volume_view cave;
        auto &history = cave.context.undo();
        const auto before = cave.data();
        cave.drag(cave.side(0), 0.5f);
        const auto later = cave.data();
        REQUIRE(later.size.x > 4.2f);
        (void) cave.view.editor.ok("history.undo");
        cave.view.save();
        REQUIRE(history.can_redo());
        const auto cursor = history.cursor();
        const auto size = history.size();
        const auto grip = cave.side(0);
        cave.drag(grip, 1.0f, false);
        REQUIRE(cave.data().size.x > 4.7f);
        REQUIRE(cave.data().offset.x > 0.3f);
        REQUIRE(cave.context.scene_dirty());
        SUBCASE("Escape") {
            cave.view.escape(cave.at(grip, 1.0f));
        }
        SUBCASE("back at the press") {
            cave.view.mouse(cave.at(grip), true);
            cave.view.mouse(cave.at(grip), false);
        }
        CHECK(cave.data() == before);
        CHECK_FALSE(cave.context.scene_dirty());
        CHECK_FALSE(history.has_transaction(0));
        CHECK(history.cursor() == cursor);
        CHECK(history.size() == size);
        REQUIRE(history.can_redo());
        (void) cave.view.editor.ok("history.redo");
        CHECK(cave.data() == later);
    }

    TEST_CASE("volume_handles - a held side stays the one that moves while the camera goes around") {
        volume_view cave;
        const auto grip = cave.side(0);
        REQUIRE(grip.line.x == 1.0f);
        cave.drag(grip, 0.5f, false);
        cave.context.camera().set_look_at(math::vec3(-VOLUME_EYE.x, VOLUME_EYE.y, VOLUME_EYE.z), math::vec3(0.0f));
        cave.view.mouse(cave.at(grip, 1.0f), true, 2);
        CHECK(about(cave.data().size.x, 5.0f));
        CHECK(cave.data().offset.x == doctest::Approx((cave.data().size.x - 4.0f) * 0.5f));
        cave.view.mouse(cave.at(grip, 1.0f), false, 2);
        // Let go, the side that faces the camera now has the pin.
        const auto now = cave.side(0);
        CHECK(now.line.x == -1.0f);
        CHECK(cave.shows(now));
    }

    TEST_CASE("volume_handles - losing the volume, the tool, or the value ends the drag") {
        volume_view cave;
        const auto grip = cave.side(0);
        const auto to = cave.at(grip, 0.5f);
        cave.drag(grip, 0.5f, false);
        REQUIRE(cave.data().size.x > 4.2f);
        REQUIRE(cave.context.undo().has_transaction(0));
        const auto edit = [&](std::string_view field, core::json::document value) {
            cave.view.act("component.set", core::json::object({
              {"entity", cave.cave.to_string()}, {"path", std::string(VOLUME_TYPE) + "." + std::string(field)},
              {"value", std::move(value)},
            }));
        };
        bool alive = true;
        SUBCASE("another selection") {
            cave.context.selection().clear();
        }
        SUBCASE("deletion") {
            cave.view.act("entity.destroy", core::json::object({{"entity", cave.cave.to_string()}}));
            alive = false;
        }
        SUBCASE("another tool") {
            cave.view.panel.gizmo().set_operation(gizmo_operation::TRANSLATE);
        }
        SUBCASE("Icons off") {
            cave.context.debug_draw().icons = false;
        }
        SUBCASE("Gizmos off") {
            cave.context.debug_draw().gizmos = false;
        }
        SUBCASE("a size from elsewhere, which Escape leaves alone") {
            edit("size", core::json::array({9.0f, 2.0f, 3.0f}));
            cave.view.escape(to);
            CHECK(cave.data().size.x == 9.0f);
        }
        SUBCASE("an offset from elsewhere, which Escape leaves alone") {
            edit("offset", core::json::array({3.0f, 0.0f, 0.0f}));
            cave.view.escape(to);
            CHECK(cave.data().offset.x == 3.0f);
        }
        SUBCASE("another scale") {
            cave.view.act("entity.set_transform", core::json::object({
              {"entity", cave.cave.to_string()}, {"scale", core::json::array({2.0f, 1.0f, 1.0f})},
            }));
            cave.view.editor.pump(1);
        }
        cave.view.draw(2);
        CHECK_FALSE(cave.context.undo().has_transaction(0));
        if (!cave.context.debug_draw().icons || !cave.context.debug_draw().gizmos) {
            CHECK_FALSE(cave.has_handles());
        }
        if (alive) {
            const auto kept = cave.data();
            cave.view.mouse(to + math::vec2(40.0f, 10.0f), true, 2);
            CHECK(cave.data() == kept);
        }
        cave.view.mouse(math::vec2(-40.0f), false, 2);
    }

    TEST_CASE("volume_handles - Play attributes a pinned size and offset to Gizmo and Stop records them once") {
        volume_view cave;
        auto &history = cave.context.undo();
        const auto start = history.size();
        const auto before = cave.data();
        (void) cave.view.editor.ok("play.start");
        for (const std::string_view field : {"size", "offset"}) {
            (void) cave.view.editor.ok("play.persist", core::json::object({
              {"entity", cave.cave.to_string()}, {"path", std::string(VOLUME_TYPE) + "." + std::string(field)},
            }));
        }
        cave.view.select({cave.cave});
        cave.drag(cave.side(0), 0.5f);
        const auto moved = cave.data();
        REQUIRE(moved.size.x > 4.2f);
        CHECK(history.size() == start);
        CHECK_FALSE(history.has_transaction(0));
        auto &play = cave.context.play();
        REQUIRE(play.persisted().size() == 2);
        for (const auto &entry : play.persisted().entries()) {
            CHECK(play.changed_by(entry) == edit_origin::GIZMO);
        }
        CHECK(play.ui_origin() == edit_origin::EDITOR);
        (void) cave.view.editor.ok("play.stop");
        REQUIRE(history.size() == start + 1);
        CHECK(cave.data() == moved);
        (void) cave.view.editor.ok("history.undo");
        CHECK(cave.data() == before);
    }

    TEST_CASE("volume_handles - a prefab instance keeps its new size as an override") {
        volume_view cave;
        const auto original = cave.cave;
        cave.place(core::json::object({{"position", core::json::array({40.0f, 0.0f, 0.0f})}}));
        const auto prefab = cave.view.editor.ok("prefab.create", core::json::object({
          {"entity", original.to_string()}, {"path", "cave"},
        }));
        const auto placed = cave.view.editor.ok("prefab.instantiate", core::json::object({
          {"prefab", prefab.root()["uuid"].as_string()}, {"name", "Copy"},
          {"transform", core::json::object({{"position", core::json::array({0.0f, 0.0f, 0.0f})}})},
        }));
        const auto copy = core::uuid::parse(placed.root()["guids"][0].as_string());
        REQUIRE(copy.has_value());
        cave.view.editor.pump(1);
        cave.cave = *copy;
        cave.view.select({*copy});
        const auto before = cave.data();
        REQUIRE(before == box_volume());
        cave.drag(cave.side(0), 0.5f);
        const auto after = cave.data();
        CHECK(about(after.size.x, 4.5f));
        CHECK(after.offset.x > 0.1f);
        const auto target = core::json::object({{"entity", copy->to_string()}});
        CHECK(cave.view.editor.ok("prefab.revert", target).root()["overrides"].as_i64() > 0);
        CHECK(cave.data() == before);
        (void) cave.view.editor.ok("history.undo");
        CHECK(cave.data() == after);
        cave.cave = original;
        CHECK(cave.data() == before);
    }

    TEST_CASE("volume_handles - a steady Scene frame with a selected volume allocates nothing") {
        volume_view cave;
        (void) cave.add("Hall", ball_volume());
        cave.view.draw(3);
        REQUIRE(cave.has_handles());
        CONJURE_CHECK_NO_ALLOCATIONS(cave.view.draw());
    }

    TEST_CASE("volume_handles - Icons off hides a volume's outline and tint, Gizmos off its dots alone") {
        selection_pictures test = {};
        auto &context = test.editor.context();
        context.debug_draw().gizmos = true;
        const auto cave = test.add("Cave", VOLUME_TYPE);
        const auto lines = [&](u8 alpha) {
            theme_colour ink = token(kit::colour_token::ACCENT);
            ink.a = alpha;
            return vertices_in(test.panel, ink, picture_of(test.panel)) / 4;
        };
        // The edges behind the box have a strength of their own, a third of it when the volume is not selected.
        context.selection().set(guids_of(cave));
        test.frame();
        test.frame();
        REQUIRE(lines(97) > 0);
        REQUIRE(test.request() != nullptr);
        context.debug_draw().gizmos = false;
        test.frame();
        CHECK(lines(97) > 0);
        CHECK(test.request() != nullptr);
        context.debug_draw().icons = false;
        test.frame();
        CHECK(lines(97) == 0);
        CHECK(test.request() == nullptr);
        context.selection().clear();
        test.frame();
        CHECK(lines(34) == 0);
        context.debug_draw().icons = true;
        test.frame();
        CHECK(lines(34) > 0);
    }

    TEST_CASE("volume_handles - a selection box previews the volume outline before committing pins and tint") {
        selection_pictures test = {};
        auto &context = test.editor.context();
        context.debug_draw().gizmos = true;
        const auto cave = test.add("Cave", VOLUME_TYPE);
        context.selection().clear();
        test.frame();
        test.frame();
        const auto picture = picture_of(test.panel);
        const auto start = picture.centre() - math::vec2(100.0f);
        const auto end = picture.centre() + math::vec2(100.0f);
        const auto edges = [&](u8 alpha) {
            theme_colour ink = token(kit::colour_token::ACCENT);
            ink.a = alpha;
            return vertices_in(test.panel, ink, picture);
        };
        REQUIRE(edges(34) > 0);
        REQUIRE(edges(97) == 0);
        test.scope.set_mouse(start, false);
        test.frame();
        test.scope.set_mouse(start, true);
        test.frame();

        // Grow, shrink and grow the same rectangle. Only the preview should follow it.
        const auto preview = [&](const math::vec2 &to, bool includesCave) {
            test.scope.set_mouse(to, true);
            test.frame();
            REQUIRE(test.panel.is_drawing_box());
            CHECK(context.selection().empty());
            CHECK((edges(97) > 0) == includesCave);
            CHECK((edges(34) > 0) != includesCave);
            CHECK(vertices_in(test.panel, PIN_BORDER, picture) == 0);
            CHECK(test.request() == nullptr);
        };
        preview(end, true);
        preview(start + math::vec2(25.0f), false);
        preview(end, true);
        test.scope.set_mouse(end, false);
        test.frame();
        test.frame();
        CHECK_FALSE(test.panel.is_drawing_box());
        REQUIRE(context.selection().size() == 1);
        CHECK(context.selection().primary().to_string() == cave);
        CHECK(edges(97) > 0);
        CHECK(vertices_in(test.panel, PIN_BORDER, picture) > 0);
        const auto outline = test.request();
        REQUIRE(outline != nullptr);
        CHECK(outline->volumes.size() == 1);
    }

    TEST_CASE("volume_handles - the 2D Scene view asks for the tint around its own camera") {
        selection_pictures test = {};
        auto &context = test.editor.context();
        (void) test.editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        context.selection().set(guids_of(test.add("Cave", VOLUME_TYPE)));
        test.frame();
        REQUIRE(test.request() != nullptr);
        CHECK_FALSE(test.request()->tintFromInside);
        (void) test.editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        test.frame();
        REQUIRE(test.request() != nullptr);
        CHECK(test.request()->tintFromInside);
    }

    TEST_CASE("volume_handles - the Scene view alone tints the selected volumes, whatever the tool") {
        selection_pictures test = {};
        auto &context = test.editor.context();
        context.debug_draw().gizmos = true;
        const auto cave = test.add("Cave", VOLUME_TYPE);
        const auto hall = test.add("Hall", VOLUME_TYPE);
        const auto shape_of = [&](std::string_view guid) {
            const auto entity = test.entity_of(guid);
            const auto pose = context.scene().world_transform_of(entity);
            REQUIRE(pose.has_value());
            const ecs::world &world = context.world();
            return renderer::make_post_process_shape(
              CONJURE_REQUIRE_NOT_NULL(world.get<volume_data>(entity)), *pose
            );
        };
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", hall}, {"position", core::json::array({2.0f, 1.0f, 0.0f})},
        }));
        context.selection().clear();
        test.frame();
        CHECK(test.request() == nullptr);

        context.selection().set(guids_of(hall));
        for (const auto tool : {gizmo_operation::SELECT, gizmo_operation::TRANSLATE, gizmo_operation::ROTATE,
          gizmo_operation::SCALE}) {
            CAPTURE(static_cast<u32>(tool));
            test.panel.gizmo().set_operation(tool);
            test.frame();
            // request() also makes sure that the Game view's picture has none.
            const auto outline = test.request();
            REQUIRE(outline != nullptr);
            CHECK(outline->members.empty());
            REQUIRE(outline->volumes.size() == 1);
            CHECK(outline->volumes.front() == shape_of(hall));
            for (const std::string &camera : {std::string("editor"), std::string("game"), test.camera}) {
                screenshot_request capture = {};
                capture.camera = camera;
                const auto view = screenshot_view(context, capture, {});
                CONJURE_REQUIRE_OK(view);
                CHECK(view.value().outline == nullptr);
            }
        }
        (void) test.editor.ok("selection.set", core::json::object({{"entities", core::json::array({cave, hall})}}));
        test.frame();
        REQUIRE(test.request() != nullptr);
        CHECK(test.request()->volumes.size() == 2);

        // One without any width covers nothing.
        (void) test.editor.ok("component.set", core::json::object({
          {"entity", cave}, {"path", std::string(VOLUME_TYPE) + ".size"},
          {"value", core::json::array({0.0f, 2.0f, 2.0f})},
        }));
        test.frame();
        REQUIRE(test.request() != nullptr);
        CHECK(test.request()->volumes.size() == 1);
        context.selection().clear();
        test.frame();
        CHECK(test.request() == nullptr);
    }
}
#endif

TEST_SUITE("editor/ui/panels/viewport_panel") {

    TEST_CASE("viewport_panel - automatic reach follows parented bounds and contracts after deletion") {
        editor_test::headless_editor editor = {};
        auto &scene = editor.scene();
        const auto root = scene.create_entity(core::string_id("Root"));
        CONJURE_REQUIRE_OK(root);
        const auto child = scene.create_entity(core::string_id("Tip"), root.value());
        CONJURE_REQUIRE_OK(child);
        math::transform pose = {};
        pose.position.z = -1800.0f;
        pose.rotation = glm::angleAxis(math::radians(90.0f), math::vec3(0.0f, 1.0f, 0.0f));
        CONJURE_REQUIRE_OK(scene.set_local_transform(root.value(), pose));
        math::transform tip = {};
        tip.position.x = 500.0f;
        CONJURE_REQUIRE_OK(scene.set_local_transform(child.value(), tip));
        scene::local_bounds bounds = {};
        bounds.box = math::aabb::from_center_extents(math::vec3(0.0f), math::vec3(250.0f, 2.0f, 1.0f));
        CONJURE_REQUIRE_OK(scene.world().add<scene::local_bounds>(child.value(), bounds));
        place_level_camera(editor);
        auto &context = editor.context();
        viewport_panel panel = {};
        panel.update(context);
        CHECK(context.camera().far_plane() > 2560.0f);
        CHECK(context.camera().far_plane() < 2700.0f);
        CHECK(editor.ok("view.get_camera").root()["far"].as_f32() == 1000.0f);
        context.camera().set_orthographic(true);
        panel.update(context);
        CHECK(context.camera().far_plane() > 2560.0f);
        SUBCASE("position with no box") {
            CONJURE_REQUIRE_OK(scene.destroy_now(child.value()));
            panel.update(context);
            CHECK(context.camera().far_plane() > 1810.0f);
            CHECK(context.camera().far_plane() < 1900.0f);
            CONJURE_REQUIRE_OK(scene.destroy_now(root.value()));
            panel.update(context);
            CHECK(context.camera().far_plane() == 1000.0f);
        }
        SUBCASE("the explicit default also turns fitting off") {
            (void) editor.ok("view.set_camera", core::json::object({{"far", 1000.0f}}));
            panel.update(context);
            CHECK(context.camera().far_plane() == 1000.0f);
        }
        SUBCASE("2D stays fixed") {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            panel.update(context);
            CHECK(context.camera().far_plane() == 1000.0f);
        }
    }

    TEST_CASE("viewport_panel - constructs titled Scene with a translate gizmo") {
        viewport_panel panel = {};
        CHECK(panel.title() == "Scene");
        CHECK(panel.is_open());
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        CHECK(panel.pick_count() == 0);
        CHECK(panel.rect_size().x == doctest::Approx(1.0f));
        CHECK(panel.views_submitted() == 0);
        CHECK_FALSE(panel.is_shown());
        CHECK(panel.outline_count() == 0);
        CHECK_FALSE(panel.cursor_point().has_value());
        CHECK_FALSE(panel.camera_frame_drawn());
    }

    TEST_CASE("viewport_panel - the window is known by its registry name whatever its title") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        // The workspace names it "viewport", the layout key a saved layout has used since it was titled Viewport.
        panel.set_registry_name("viewport");
        CHECK(panel.window_name() == "Scene###viewport");
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        ImGuiWindow *window = ImGui::FindWindowByName("###viewport");
        REQUIRE(window != nullptr);
        CHECK(window == ImGui::FindWindowByName("Scene###viewport"));
        CHECK(window == ImGui::FindWindowByName("Viewport###viewport"));
        CHECK(std::string(window->Name) == "Scene###viewport");
        CHECK(ImGui::FindWindowByName("Scene") == nullptr);
    }

    TEST_CASE("viewport_panel - draws and records the rectangle, the picture under the options strip") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Thing");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.rect_size().x >= 1.0f);
        CHECK(panel.rect_size().y >= 1.0f);
        CHECK(panel.pick_count() == 0);
        // Headless there is no renderer: the panel is the picture's backdrop and the input surface alone and asks the
        // engine for no view.
        CHECK(panel.pictures_drawn() == 0);
        CHECK(panel.views_submitted() == 0);
        // 3.16.3: the strip is 32 tall with its 1 px line below (recorded together), the picture right under it to
        // the window's bottom.
        const kit::record_item &strip = recorded(viewport_panel::STRIP_KEY);
        CHECK(strip.bounds.height() == 33.0f);
        CHECK(panel.rect_min().y == strip.bounds.max.y);
        CHECK(panel.rect_min().x == strip.bounds.min.x);
        CHECK(panel.rect_size().x == doctest::Approx(strip.bounds.width()));
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        CHECK(panel.rect_min().y + panel.rect_size().y == doctest::Approx(window->ContentRegionRect.Max.y));
        const kit::record_item &picture = recorded(viewport_panel::PICTURE_KEY);
        CHECK(picture.kind == kit::widget_kind::PICTURE);
        CHECK(picture.bounds == picture_of(panel));
        // The surface covers the picture and takes every button, never the keyboard.
        const kit::record_item &surface = recorded(viewport_panel::SURFACE_KEY);
        CHECK(surface.bounds == picture_of(panel));
        CHECK(surface.has(kit::item_state_flags::INTERACTIVE));
        // Nothing past the picture: the window never scrolls, so the wheel is the camera's.
        CHECK(window->ScrollMax.y == 0.0f);
        // Flush and fixed (3.16.3): the strip and the picture fill the window from edge to edge, and the window has
        // neither a scrollbar nor wheel scrolling.
        CHECK(window->WindowPadding.x == 0.0f);
        CHECK(strip.bounds.min.x == window->InnerRect.Min.x);
        CHECK(strip.bounds.max.x == doctest::Approx(window->InnerRect.Max.x));
        CHECK(strip.bounds.min.y == window->InnerRect.Min.y);
        CHECK(panel.rect_min().y + panel.rect_size().y == doctest::Approx(window->InnerRect.Max.y));
        CHECK((window->Flags & ImGuiWindowFlags_NoScrollbar) != 0);
        CHECK((window->Flags & ImGuiWindowFlags_NoScrollWithMouse) != 0);
    }

    TEST_CASE("viewport_panel - pick_at selects the sprite under the centre and clears on a miss") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Target");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", guid},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({4.0f, 4.0f})}})},
          })
        );
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        editor.pump(2);
        viewport_panel panel = {};
        panel.pick_at(editor.context(), math::vec2(0.5f, 0.5f), false);
        CHECK(panel.pick_count() == 1);
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == guid);
        panel.pick_at(editor.context(), math::vec2(0.5f, 0.5f), true);
        CHECK(editor.context().selection().empty());
        panel.pick_at(editor.context(), math::vec2(0.5f, 0.5f), false);
        CHECK(editor.context().selection().size() == 1);
        panel.pick_at(editor.context(), math::vec2(0.01f, 0.01f), false);
        CHECK(editor.context().selection().empty());
        CHECK(panel.pick_count() == 4);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - dropping on the reflected end places the prefab on that surface") {
        editor_test::headless_editor editor = {};
        const auto prefab = placement_prefab(editor);
        (void) testing::mirrored_strip(editor, 3.25f);
        editor.pump(2);
        place_level_camera(editor);
        auto &camera = editor.context().camera();
        const math::vec3 eye(-0.5f, 1.5f, 10.0f);
        camera.set_look_at(eye, math::vec3(-0.5f, 1.5f, 0.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const auto centre = picture_of(panel).centre();
        const auto point = glm::floor(centre);
        const math::vec2 offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
        const auto surface = eye + math::vec3(offset.x, -offset.y, -10.0f) * (6.75f / 10.0f);
        check_scene_drop(editor, panel, scope, prefab, point, surface);
    }
#endif

    TEST_CASE("viewport_panel - floor drops remove ray noise and keep far and snapped coordinates exact") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        place_level_camera(editor);
        auto &camera = editor.context().camera();
        math::vec3 eye(0.0f, 4.0f, 10.0f);
        math::vec3 target(0.0f, 4.0f, 0.0f);
        bool snap = false;
        bool farAway = false;
        SUBCASE("across the floor") {
            eye = math::vec3(7.0f, 5.25f, -8.0f);
            target = math::vec3(0.0f);
        }
        SUBCASE("steeply down") {
            eye = math::vec3(-2.0f, 12.3f, 3.0f);
            target = math::vec3(0.0f);
        }
        SUBCASE("a shallow angle far from the origin") {
            eye.x = 2048.125f;
            target.x = eye.x;
            farAway = true;
        }
        SUBCASE("a step between tenths of a millimetre and a negative coordinate snapped to zero") {
            eye.z = 110.0f;
            target.z = 100.0f;
            snap = true;
        }
        camera.set_look_at(eye, target);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        constexpr f32 STEP = 100.00003f;
        panel.gizmo().set_snap(snap, STEP, 15.0f, 0.1f);
        const auto point = glm::floor(picture_of(panel).centre() + math::vec2(snap ? -2.0f : 73.0f, 81.0f));
        const auto uv = (point - panel.rect_min()) / panel.rect_size();
        const auto ray = camera.screen_ray(uv, editor.context().viewport_aspect());
        REQUIRE(ray.direction.y < 0.0f);
        const auto ground = ray.at(-ray.origin.y / ray.direction.y);
        const auto rounded = [](f32 value) {
            return static_cast<f32>(std::round(static_cast<f64>(value) * 10000.0) / 10000.0);
        };
        math::vec3 expected(farAway ? ground.x : rounded(ground.x), 0.0f, rounded(ground.z));
        if (snap) {
            REQUIRE(ground.x < 0.0f);
            REQUIRE(ground.x > -0.5f * STEP);
            expected.x = 0.0f;
            expected.z = std::round(ground.z / STEP) * STEP;
            REQUIRE(expected.z != rounded(expected.z));
        }
        check_scene_drop(editor, panel, scope, prefab, point, expected);
        const auto local = editor.scene().local_transform_of(editor.scene().roots().back().entity);
        REQUIRE(local.has_value());
        CHECK(local->position.x == expected.x);
        CHECK(local->position.y == 0.0f);
        CHECK_FALSE(std::signbit(local->position.y));
        CHECK(local->position.z == expected.z);
        if (snap) {
            CHECK_FALSE(std::signbit(local->position.x));
        }
    }

    TEST_CASE("viewport_panel - asset placement in 3D picks a surface, the ground or the orbit plane") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        place_level_camera(editor);
        editor_camera &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        // The level camera looks down -Z. At its target depth the pointer is this many units right and down.
        const math::vec2 centre = picture_of(panel).centre();
        const math::vec2 point = glm::floor(centre + math::vec2(80.0f, 75.0f));
        const math::vec2 offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
        const math::vec3 toOrbitPlane(offset.x, -offset.y, -10.0f);
        SUBCASE("the sprite in front of the grid wins") {
            const std::string sprite = add_centred_sprite(editor);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", sprite}, {"position", core::json::array({0.0f, 4.0f, 3.25f})},
            }));
            editor.pump(2);
            camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
            const math::vec3 surface = camera.position() + toOrbitPlane * (6.75f / 10.0f);
            SUBCASE("at the point on the sprite") {
                check_scene_drop(editor, panel, scope, prefab, point, surface);
            }
            SUBCASE("move snapping rounds x and z and keeps the height of the hit") {
                panel.gizmo().set_snap(true, 1.5f, 15.0f, 0.1f);
                check_scene_drop(editor, panel, scope, prefab, point, math::vec3(1.5f, surface.y, 3.0f));
            }
        }
        SUBCASE("an empty ray meets y zero") {
            const math::vec3 ground = camera.position() + toOrbitPlane * (4.0f / offset.y);
            check_scene_drop(editor, panel, scope, prefab, point, ground);
        }
        SUBCASE("the ground lies beyond the far plane") {
            camera.set_planes(0.1f, 12.0f);
            CHECK(10.0f * 4.0f / offset.y > 12.0f);
            check_scene_drop(editor, panel, scope, prefab, point, camera.position() + toOrbitPlane);
        }
        SUBCASE("Far is the ground's distance, not how deep it lies in the picture") {
            const math::vec3 toGround = toOrbitPlane * (4.0f / offset.y);
            const f32 away = glm::length(toGround);
            REQUIRE(away > -toGround.z + 0.2f);
            SUBCASE("ground past Far, though not as deep") {
                camera.set_planes(0.1f, (away - toGround.z) * 0.5f);
                check_scene_drop(editor, panel, scope, prefab, point, camera.position() + toOrbitPlane);
            }
            SUBCASE("ground just within Far") {
                camera.set_planes(0.1f, away + 0.1f);
                check_scene_drop(editor, panel, scope, prefab, point, camera.position() + toGround);
            }
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - a screen sprite stays under the same pixel when the picture resizes") {
        editor_test::headless_editor editor = {};
        const auto id = add_centred_sprite(editor);
        const auto entity = editor.scene().find_guid(*core::uuid::parse(id));
        auto &sprite = CONJURE_REQUIRE_NOT_NULL(editor.context().world().get<renderer::sprite_component>(entity));
        sprite.space = renderer::sprite_space::SCREEN;
        sprite.size = math::vec2(24);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", id}, {"position", core::json::array({150, 100, 0})},
        }));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100, 750));
        editor_test::ui_kit uiKit;
        math::vec2 previous(0);
        for (const auto size : {math::vec2(800, 600), math::vec2(520, 400)}) {
            draw_at(editor, panel, scope, size);
            draw_at(editor, panel, scope, size);
            const auto uv = math::vec2(150, 100) / panel.rect_size();
            panel.pick_at(editor.context(), previous, false);
            CHECK(editor.context().selection().empty());
            panel.pick_at(editor.context(), uv, false);
            CHECK(editor.context().selection().primary().to_string() == id);
            (void) editor.ok("selection.box", core::json::object({
              {"from", core::json::array({uv.x - 0.01f, uv.y - 0.01f})},
              {"to", core::json::array({uv.x + 0.01f, uv.y + 0.01f})}, {"style", "origin"},
            }));
            CHECK(editor.context().selection().primary().to_string() == id);
            previous = uv;
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("viewport_panel - a script attaches at a Scene hit and ignores empty space") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto hit = add_centred_sprite(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Flight"}}));
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://scripts/Flight.cs");
        REQUIRE(id.has_value());
        context.selection().set(guids_of(hit));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const auto steps = context.undo().size();
        const auto centre = picture_of(panel).centre();
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), centre + math::vec2(310, 180));
        CHECK(context.undo().size() == steps);
        CHECK(context.script_request() == nullptr);
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), centre);
        CHECK(context.undo().size() == steps + 1);
        CHECK(context.selection().primary().to_string() == hit);
        const auto value = editor.ok("component.get", core::json::object({{"entity", hit}, {"path", "script"}}));
        CHECK(value.root()["value"]["scripts"][0]["class"].as_string() == "Game.Flight");
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - a material goes on the part of the model under the pointer (#548)") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto wide = testing::sign_mesh();
        auto narrow = testing::sign_mesh(false);
        assets::asset_slot wideSlot = {};
        assets::asset_slot narrowSlot = {};
        const auto add = [&](const char *name, f32 height, assets::asset_slot &slot, renderer::mesh_asset &mesh) {
            const auto guid = editor.create_entity(name);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({0.0f, height, 0.0f})},
            }));
            testing::show_mesh(editor, guid, slot, mesh);
            return guid;
        };
        const auto sign = add("Sign", 0.0f, wideSlot, wide);
        const auto twin = add("Twin", 30.0f, wideSlot, wide);
        const auto plate = add("Plate", 60.0f, narrowSlot, narrow);
        // A lamp before the sign has a mark and a box to click, and no surface.
        const auto lamp = editor.create_entity("Lamp");
        (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "light"}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", lamp}, {"position", core::json::array({-1.0f, 0.0f, 2.0f})},
        }));
        const auto stone = editor.ok("asset.create_material", core::json::object({{"path", "materials/stone"}}));
        const std::string id(stone.root()["uuid"].as_string());
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
        }));
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        bool together = false;
        SUBCASE("something else is selected") {
            context.selection().set(guids_of(plate));
        }
        SUBCASE("the object is one of the selected ones") {
            together = true;
            (void) editor.ok("selection.set", core::json::object({
              {"entities", core::json::array({plate, sign, twin})},
            }));
        }
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const auto selected = context.selection().primary();
        const auto steps = context.undo().size();
        const auto before = editor_test::capture_snapshot(editor);
        const auto entities = context.world().entity_count();
        const auto centre = picture_of(panel).centre();
        const f32 metre = 1.0f / context.camera().world_units_per_pixel(panel.rect_size().y);
        const auto drop = [&](math::vec2 metres) {
            editor_ui_test::drop_asset(editor, panel, scope, id, centre + metre * math::vec2(metres.x, -metres.y));
        };
        const auto holds = [&](const std::string &guid, u32 slot) {
            return testing::held_by(editor, guid, std::format("mesh_renderer.materials[{}]", slot)) == id;
        };
        const editor_test::info_log_scope lines;
        drop({0.0f, 2.5f});                         // nothing there, and nothing to place
        CHECK(context.undo().size() == steps);
        CHECK(editor.log().count(core::log_level::WARN) == 0);
        drop({-1.0f, 0.0f});                        // the left part, through the lamp's mark
        CHECK(holds(sign, 2));
        CHECK_FALSE(holds(sign, 0));
        CHECK(holds(twin, 2) == together);
        CHECK_FALSE(holds(plate, 0));
        CHECK(context.undo().size() == steps + 1);
        CHECK(editor.log().contains("is on 2 of the 3 selected objects") == together);
        drop({1.0f, 0.0f});
        CHECK(holds(sign, 0));
        CHECK(holds(twin, 0) == together);
        CHECK(holds(plate, 0) == together);
        CHECK(context.undo().size() == steps + 2);
        drop({1.0f, 0.0f});                         // it has it already
        CHECK(context.undo().size() == steps + 2);
        CHECK(context.selection().primary() == selected);
        CHECK(context.world().entity_count() == entities);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
    }
#endif

    TEST_CASE("viewport_panel - a screen sprite is never a surface for a prefab drop") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        const auto id = add_centred_sprite(editor);
        place_level_camera(editor);
        const auto entity = editor.scene().find_guid(*core::uuid::parse(id));
        auto &sprite = CONJURE_REQUIRE_NOT_NULL(editor.context().world().get<renderer::sprite_component>(entity));
        sprite.space = renderer::sprite_space::SCREEN;
        sprite.size = math::vec2(2000);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", id}, {"position", core::json::array({0, 4, 3})},
        }));
        auto &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0, 4, 10), math::vec3(0, 4, 0));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100, 650));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const auto point = glm::floor(picture_of(panel).centre() + math::vec2(80, 75));
        const auto uv = (point - panel.rect_min()) / panel.rect_size();
        const auto ray = camera.screen_ray(uv, editor.context().viewport_aspect());
        check_scene_drop(editor, panel, scope, prefab, point, ray.at(-ray.origin.y / ray.direction.y));
    }

    TEST_CASE("viewport_panel - with a fixed Far a drop lands on an object the picture shows, on all of it") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        const std::string target = add_centred_sprite(editor);
        place_level_camera(editor);
        editor_camera &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        // A ray to the right and up, over the horizon, so it never meets the ground.
        const math::vec2 centre = picture_of(panel).centre();
        const math::vec2 point = glm::floor(centre + math::vec2(250.0f, -150.0f));
        const math::vec2 offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
        const math::vec3 toOrbitPlane(offset.x, -offset.y, -10.0f);
        const auto place = [&](const math::vec3 &position, f32 size) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", target}, {"path", "sprite.size"}, {"value", core::json::array({size, size})},
            }));
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", target}, {"position", core::json::array({position.x, position.y, position.z})},
            }));
            editor.pump(2);
        };
        SUBCASE("an object to the side, nearer than Far straight ahead") {
            // The ray meets the middle of a square of 1, which reaches 0.71 from there.
            const math::vec3 toSquare = toOrbitPlane * 2.0f;
            const f32 away = glm::length(toSquare);
            REQUIRE(away - 1.0f > -toSquare.z);
            place(camera.position() + toSquare, 1.0f);
            SUBCASE("out of range is no surface") {
                camera.set_planes(0.1f, away - 1.0f);
                check_scene_drop(editor, panel, scope, prefab, point, camera.position() + toOrbitPlane);
            }
            SUBCASE("reaching across the limit it is one") {
                camera.set_planes(0.1f, away - 0.5f);
                check_scene_drop(editor, panel, scope, prefab, point, camera.position() + toSquare);
            }
        }
        SUBCASE("an object whose middle and the part under the pointer lie past Far") {
            place(math::vec3(0.0f, 4.0f, -5.0f), 40.0f);
            camera.set_planes(0.1f, 12.0f);
            SUBCASE("is drawn whole in perspective") {
                check_scene_drop(editor, panel, scope, prefab, point, camera.position() + toOrbitPlane * 1.5f);
            }
            SUBCASE("is cut in an orthographic view") {
                camera.set_orthographic(true);
                camera.set_orthographic_height(10.0f);
                const math::vec2 across = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
                const math::vec3 onOrbitPlane(across.x, 4.0f - across.y, 0.0f);
                SUBCASE("past its Far") {
                    check_scene_drop(editor, panel, scope, prefab, point, onOrbitPlane);
                }
                SUBCASE("and there within a further one") {
                    camera.set_planes(0.1f, 16.0f);
                    const math::vec3 onTheObject = onOrbitPlane - math::vec3(0.0f, 0.0f, 5.0f);
                    check_scene_drop(editor, panel, scope, prefab, point, onTheObject);
                }
            }
        }
    }

    TEST_CASE("viewport_panel - with a fixed Far only the icons and Bounds of what the picture shows are drawn") {
        editor_test::headless_editor editor = {};
        const auto add = [&editor](std::string_view name, const math::vec3 &position) {
            const std::string guid = editor.create_entity(name);
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid},
              {"type", "light"},
              {"value", core::json::object({
                {"lightData", core::json::object({{"colour", core::json::array({1.0f, 0.0f, 0.0f})}})},
              })},
            }));
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid},
              {"position", core::json::array({position.x, position.y, position.z})},
            }));
        };
        // From the eye at 10 on the z axis both are 43 deep. One is 52 away and the other 47.
        const math::vec3 aside(30.0f, 0.0f, -33.0f);
        const math::vec3 within(-20.0f, 0.0f, -33.0f);
        add("Aside", aside);
        add("Within", within);
        place_level_camera(editor);
        editor.pump(2);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        context.debug_draw().bounds = true;
        context.selection().clear();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto icon_at = [&](const math::vec3 &position) {
            const editor_camera &camera = context.camera();
            const math::vec2 size = panel.rect_size();
            const math::vec4 clip =
              camera.projection_matrix(size.x / size.y) * camera.view_matrix() * math::vec4(position, 1.0f);
            const math::vec2 seen(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f);
            const math::vec2 middle = panel.rect_min() + seen * size;
            const kit::rect area{middle - math::vec2(20.0f), middle + math::vec2(20.0f)};
            return vertices_in(panel, theme_colour{255, 0, 0, 255}, area) > 0;
        };
        context.camera().set_planes(0.1f, 60.0f);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(icon_at(aside));
        CHECK(icon_at(within));
        CHECK(panel.bounds_drawn() == 2);
        context.camera().set_planes(0.1f, 50.0f);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(icon_at(aside));
        CHECK(icon_at(within));
        CHECK(panel.bounds_drawn() == 1);
    }

    TEST_CASE("viewport_panel - each light kind has one tinted mark even with camera and sprite components") {
        editor_test::headless_editor editor = {};
        const auto guid = add_centred_sprite(editor);
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "light"}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        context.selection().clear();
        const auto entity = editor.scene().find_guid(guids_of(guid).front());
        // Taken anew for each write: a pointer kept from before the last frame doesn't report the change.
        const auto light = [&]() -> renderer::light_component & {
            return CONJURE_REQUIRE_NOT_NULL(context.world().get<renderer::light_component>(entity));
        };
        light().lightData.colour = math::vec3(1.0f, 0.0f, 0.0f);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        scene_view_items items = {};
        for (const auto type : {renderer::light_type::DIRECTIONAL, renderer::light_type::POINT,
          renderer::light_type::SPOT}) {
            light().lightData.type = type;
            const auto name = type == renderer::light_type::DIRECTIONAL ? "entity.light.directional" :
              type == renderer::light_type::POINT ? "entity.light.point" : "entity.light.spot";
            items.collect(context);
            REQUIRE(items.icons().size() == 1);
            CHECK(items.icons().front().name == name);
            draw();
            const auto centre = picture_of(panel).centre();
            const kit::rect area{centre - math::vec2(20.0f), centre + math::vec2(20.0f)};
            CHECK(vertices_in(panel, theme_colour{255, 0, 0, 255}, area) > 0);
        }
        context.selection().set(guids_of(guid));
        draw();
        const auto centre = picture_of(panel).centre();
        const kit::rect area{centre - math::vec2(20.0f), centre + math::vec2(20.0f)};
        // Selected, it keeps the light's colour, on a disc.
        CHECK(vertices_in(panel, theme_colour{255, 0, 0, 255}, area) > 0);
        CHECK(vertices_in(panel, token(kit::colour_token::OVERLAY), area) > 0);
    }

    TEST_CASE("viewport_panel - lights and cameras show their shape with the icons, a light's in its own colour") {
        editor_test::headless_editor editor = {};
        const std::string lamp = editor.create_entity("Lamp");
        const std::string eye = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "light"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", eye}, {"type", "camera"}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        context.selection().clear();
        // Looked up for every edit, as a command does: a frame may move components, and the look-up is what tells the
        // panel that the light has changed.
        editor.pump(1);
        const auto light = [&]() -> renderer::light_component & {
            return CONJURE_REQUIRE_NOT_NULL(
              context.world().get<renderer::light_component>(editor.scene().find_guid(guids_of(lamp).front()))
            );
        };
        light().lightData.type = renderer::light_type::SPOT;
        light().lightData.range = 2.0f;
        light().lightData.innerConeRadians = 0.2f;
        light().lightData.outerConeRadians = 0.5f;
        light().lightData.colour = math::vec3(1.0f, 0.0f, 0.0f);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        CHECK(panel.object_shapes_drawn() == 2);
        // The light shines down the picture. A band across it from 'top' to 'bottom' metres under the light.
        const kit::rect picture = picture_of(panel);
        const f32 metre = 1.0f / context.camera().world_units_per_pixel(picture.height());
        const f32 centre = picture.centre().y;
        const auto below = [&](f32 top, f32 bottom) {
            return kit::rect{
              math::vec2(picture.min.x, centre + top * metre), math::vec2(picture.max.x, centre + bottom * metre)
            };
        };
        const theme_colour strong = theme_colour{255, 0, 0, 255};
        const theme_colour weak = weaker(strong);

        SUBCASE("a spot light that is not selected: weaker than its icon, fading from half a metre to one") {
            CHECK(std::abs(bounds_in(panel, weak, picture).max.y - (centre + 0.5f * metre)) < 0.06f * metre);
            // Past that only the ends of lines and dashes that fade, and nothing past a metre.
            const ImGuiWindow *window = panel_window(panel);
            f32 lowest = centre;
            i32 strongest = 0;
            for (const ImDrawVert &vertex : CONJURE_REQUIRE_NOT_NULL(window).DrawList->VtxBuffer) {
                const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu;
                if ((vertex.col & 0x00FFFFFFu) != IM_COL32(255, 0, 0, 0) || vertex.pos.y < centre) {
                    continue;
                }
                lowest = std::max(lowest, vertex.pos.y);
                if (vertex.pos.y > centre + 0.8f * metre) {
                    strongest = std::max(strongest, static_cast<i32>(alpha));
                }
            }
            CHECK(std::abs(lowest - (centre + metre)) < 0.12f * metre);
            CHECK(strongest > 0);
            CHECK(strongest < weak.a / 2);
        }
        SUBCASE("a selected spot light: as strong as its icon, to its range, the inner cone in dashes") {
            context.selection().set(guids_of(lamp));
            draw();
            CHECK(panel.object_shapes_drawn() == 2);
            CHECK(vertices_in(panel, weak, picture) == 0);
            CHECK(std::abs(bounds_in(panel, strong, picture).max.y - (centre + 2.0f * metre)) < 0.06f * metre);
            // Between the light and the cones' ends only a dash ends.
            CHECK(vertices_in(panel, strong, below(0.6f, 1.2f)) > 8);
        }
        SUBCASE("a point light's sphere shows while it is selected, as wide as its range on either side") {
            light().lightData.type = renderer::light_type::POINT;
            draw();
            CHECK(panel.object_shapes_drawn() == 1);
            CHECK(vertices_in(panel, weak, picture) == 0);
            context.selection().set(guids_of(lamp));
            draw();
            CHECK(panel.object_shapes_drawn() == 2);
            const kit::rect reach = bounds_in(panel, strong, picture);
            CHECK(std::abs(reach.width() - 4.0f * metre) < 0.1f * metre);
            CHECK(std::abs(reach.centre().x - picture.centre().x) < 2.0f);
            CHECK(std::abs(reach.width() - reach.height()) < 2.0f);
            light().lightData.range = 1.0f;
            draw();
            CHECK(std::abs(bounds_in(panel, strong, picture).width() - reach.width() * 0.5f) < 3.0f);
        }
        SUBCASE("a directional light's arrow is as long on the screen from near and from far") {
            light().lightData.type = renderer::light_type::DIRECTIONAL;
            for (const f32 distance : {10.0f, 25.0f}) {
                CAPTURE(distance);
                context.camera().set_look_at(math::vec3(0.0f, 0.0f, distance), math::vec3(0.0f));
                draw();
                const f32 length = LIGHT_ARROW_LENGTH * kit::require_kit().tokens().scale;
                CHECK(std::abs(bounds_in(panel, weak, picture).max.y - (centre + length)) < 2.0f);
            }
        }
        SUBCASE("one that is switched off is half as strong") {
            (void) editor.ok("entity.set_enabled", core::json::object({{"entity", lamp}, {"enabled", false}}));
            draw();
            theme_colour half = strong;
            half.a = static_cast<u8>(half.a / 2);
            CHECK(vertices_in(panel, weak, picture) == 0);
            CHECK(vertices_in(panel, weaker(half), picture) > 0);
        }
        SUBCASE("the Icons switch hides them") {
            context.debug_draw().icons = false;
            draw();
            CHECK(panel.object_shapes_drawn() == 0);
            CHECK(vertices_in(panel, weak, picture) == 0);
        }
        SUBCASE("the Icons button hides them in the very frame it is pressed") {
            ImGui::ActivateItemByID(recorded(viewport_panel::ICONS_KEY).id);
            for (int frame = 0; frame < 3 && context.debug_draw().icons; ++frame) {
                CHECK(panel.object_shapes_drawn() == 2);
                draw();
            }
            REQUIRE_FALSE(context.debug_draw().icons);
            CHECK(panel.object_shapes_drawn() == 0);
        }
        SUBCASE("in 2D an orthographic camera shows its dashed frame alone") {
            auto &camera = CONJURE_REQUIRE_NOT_NULL(
              context.world().get<renderer::camera_component>(editor.scene().find_guid(guids_of(eye).front()))
            );
            camera.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            draw();
            draw();
            CHECK(panel.object_shapes_drawn() == 1);
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
            draw();
            CHECK(panel.object_shapes_drawn() == 2);
        }
        SUBCASE("a frame allocates nothing, with the light selected or not") {
            draw();
            CONJURE_CHECK_NO_ALLOCATIONS(draw_pinned(editor, panel, scope));
            context.selection().set(guids_of(lamp));
            draw();
            draw();
            CONJURE_CHECK_NO_ALLOCATIONS(draw_pinned(editor, panel, scope));
            CHECK(panel.object_shapes_drawn() == 2);
        }
    }

    TEST_CASE("viewport_panel - a selected light's icon lies over the gizmo and never blinks") {
        editor_test::headless_editor editor = {};
        const std::string lamp = editor.create_entity("Lamp");
        (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "light"}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.selection().set(guids_of(lamp));
        editor.pump(1);
        auto &light = CONJURE_REQUIRE_NOT_NULL(
          context.world().get<renderer::light_component>(editor.scene().find_guid(guids_of(lamp).front()))
        );
        light.lightData.type = renderer::light_type::DIRECTIONAL;
        light.lightData.colour = math::vec3(1.0f, 0.0f, 0.0f);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        for (int frame = 0; frame < 3; ++frame) {
            draw();
        }
        const math::vec2 centre = picture_of(panel).centre();
        const f32 half = 12.0f * kit::require_kit().tokens().scale;
        const kit::rect area{centre - math::vec2(half), centre + math::vec2(half)};
        const theme_colour red = theme_colour{255, 0, 0, 255};

        SUBCASE("the gizmo's middle and the start of its axes lie under the icon and its disc") {
            const theme_colour disc = token(kit::colour_token::OVERLAY);
            const ImGuiWindow *window = panel_window(panel);
            const ImVector<ImDrawVert> &vertices = CONJURE_REQUIRE_NOT_NULL(window).DrawList->VtxBuffer;
            i32 gizmo = -1;
            i32 plate = -1;
            i32 icon = -1;
            for (i32 index = 0; index < vertices.Size; ++index) {
                const ImDrawVert &vertex = vertices[index];
                const math::vec2 away = glm::abs(math::vec2(vertex.pos.x, vertex.pos.y) - centre);
                if (std::max(away.x, away.y) > half * 1.5f) {
                    continue;
                }
                if (vertex.col == IM_COL32_WHITE) {
                    gizmo = index;
                } else if (vertex.col == IM_COL32(disc.r, disc.g, disc.b, disc.a)) {
                    plate = index;
                } else if (vertex.col == IM_COL32(255, 0, 0, 255)) {
                    icon = index;
                }
            }
            REQUIRE(gizmo >= 0);
            CHECK(plate > gizmo);
            CHECK(icon > plate);
        }
        SUBCASE("a click beside it that clears the selection leaves it in the picture") {
            panel.gizmo().set_operation(gizmo_operation::SELECT);
            const math::vec2 beside = centre - math::vec2(150.0f, 100.0f);
            scope.set_mouse(beside, false);
            draw();
            scope.set_mouse(beside, true);
            draw();
            scope.set_mouse(beside, false);
            for (int frame = 0; frame < 3; ++frame) {
                CAPTURE(frame);
                draw();
                CHECK(vertices_in(panel, red, area) > 0);
            }
            CHECK(context.selection().empty());
        }
    }

    TEST_CASE("viewport_panel - a crowded view draws the nearest lights' shapes and says that others are left out") {
        editor_test::headless_editor editor = {};
        // Sixteen lines each: more than the walk may draw.
        constexpr usize LIGHTS = 1100;
        std::string farthest = {};
        for (usize index = 0; index < LIGHTS; ++index) {
            const auto made = editor.ok("entity.create", core::json::object({
              {"kind", "spot"},
              {"position", core::json::array({0.0f, 0.0f, static_cast<f32>(index) * 0.02f - 40.0f})},
            }));
            if (index == 0) {
                farthest = std::string(made.root()["guid"].as_string());
            }
        }
        place_level_camera(editor);
        editor.pump(1);
        auto &context = editor.context();
        context.debug_draw().gizmos = false;
        context.selection().clear();
        scene_view_items items = {};
        items.collect(context);
        REQUIRE(items.shapes().size() == LIGHTS);
        // Made from far to near, handed out from near to far.
        CHECK(items.shapes().front().position.z == doctest::Approx(-18.02f));
        CHECK(items.shapes().back().position.z == doctest::Approx(-40.0f));
        CONJURE_REQUIRE_NOT_NULL(
          context.world().get<renderer::light_component>(editor.scene().find_guid(guids_of(farthest).front()))
        ).lightData.colour = math::vec3(1.0f, 0.0f, 0.0f);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        // As the editor's renderer sets it (imgui_renderer): so many shapes have more vertices than 16-bit indices
        // reach without it.
        ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.object_shapes_drawn() > LIGHTS / 2);
        CHECK(panel.object_shapes_drawn() < LIGHTS);
        CHECK(overlay_text(viewport_panel::STATS_KEY) == "some light and camera shapes left out");
        // The farthest is among those left out, until it is selected.
        const kit::rect picture = picture_of(panel);
        const theme_colour red = theme_colour{255, 0, 0, 255};
        CHECK(vertices_in(panel, weaker(red), picture) == 0);
        context.selection().set(guids_of(farthest));
        draw_pinned(editor, panel, scope);
        CHECK(bounds_in(panel, red, picture).height() > 60.0f);
        CHECK(panel.object_shapes_drawn() < LIGHTS);
    }

    TEST_CASE("viewport_panel - a selected camera's view reaches its Far past the Scene view's own") {
        editor_test::headless_editor editor = {};
        const std::string eye = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", eye}, {"type", "camera"}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        editor.pump(1);
        auto &camera = CONJURE_REQUIRE_NOT_NULL(
          context.world().get<renderer::camera_component>(editor.scene().find_guid(guids_of(eye).front()))
        );
        camera.cameraData.verticalFovRadians = 0.5f;
        camera.cameraData.nearPlane = 1.0f;
        camera.cameraData.farPlane = 500.0f;
        context.camera().set_planes(0.1f, 20.0f);
        context.selection().set(guids_of(eye));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        // The middle of the far end's upper edge on the screen: 500 m away along the top of the camera's view.
        const kit::rect picture = picture_of(panel);
        const math::mat4 clip = context.camera().projection_matrix(picture.width() / picture.height()) *
          context.camera().view_matrix();
        const math::vec4 edge = clip * math::vec4(0.0f, 500.0f * std::sin(0.25f), -500.0f * std::cos(0.25f), 1.0f);
        const f32 y = picture.min.y + (0.5f - 0.5f * edge.y / edge.w) * picture.height();
        REQUIRE(y > picture.min.y + 3.0f);
        REQUIRE(y < picture.centre().y - 30.0f);
        const kit::rect band{math::vec2(picture.min.x, y - 2.0f), math::vec2(picture.max.x, y + 2.0f)};
        CHECK(vertices_in(panel, token(kit::colour_token::ACCENT), band) > 0);
        // Its near end alone, when another object is selected.
        context.selection().clear();
        draw_pinned(editor, panel, scope);
        CHECK(vertices_in(panel, weaker(token(kit::colour_token::BODY_TEXT)), band) == 0);
        CHECK(panel.object_shapes_drawn() == 1);
    }

    TEST_CASE("viewport_panel - a camera mark keeps its screen size, dims with a parent and clips behind the eye") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Stand");
        const auto guid = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", guid}, {"parent", parent}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        context.selection().clear();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        for (const auto scale : {1.0f, 1.5f}) {
            uiKit.kit().apply_theme(context.themes().active(), scale);
            for (const f32 distance : {10.0f, 500.0f}) {
                context.camera().set_look_at(math::vec3(0.0f, 0.0f, distance), math::vec3(0.0f));
                draw();
                const auto centre = picture_of(panel).centre();
                const kit::rect area{centre - math::vec2(25.0f), centre + math::vec2(25.0f)};
                const auto drawn = bounds_in(panel, token(kit::colour_token::BODY_TEXT), area);
                CHECK(drawn.width() > 17.0f * scale);
                CHECK(drawn.width() < 25.0f * scale);
            }
        }
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", parent}, {"enabled", false}}));
        draw();
        const auto centre = picture_of(panel).centre();
        const kit::rect area{centre - math::vec2(25.0f), centre + math::vec2(25.0f)};
        theme_colour dim = token(kit::colour_token::BODY_TEXT);
        dim.a = static_cast<u8>(dim.a / 2);
        CHECK(vertices_in(panel, dim, area) > 0);
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, -5.0f), math::vec3(0.0f, 0.0f, -10.0f));
        draw();
        CHECK(vertices_in(panel, dim, area) == 0);
    }

    TEST_CASE("viewport_panel - a light one metre away gets only its ring with Icons off") {
        editor_test::headless_editor editor = {};
        const auto lamp = editor.create_entity("Fill");
        (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "light"}}));
        place_level_camera(editor);
        use_theme(editor, "Autumn");
        auto &context = editor.context();
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, 1.0f), math::vec3(0.0f));
        context.selection().set(guids_of(lamp));
        context.debug_draw().gizmos = false;
        context.debug_draw().grid = false;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        for (const bool show : {true, false}) {
            CAPTURE(show);
            context.debug_draw().icons = show;
            draw_pinned(editor, panel, scope);
            const auto picture = picture_of(panel);
            const auto centre = picture.centre();
            const kit::rect area{centre - math::vec2(16.0f), centre + math::vec2(16.0f)};
            const kit::rect ring{centre - math::vec2(17.0f), centre + math::vec2(17.0f)};
            CHECK(panel.outline_count() == 0);
            const auto mark = bounds_in(panel, token(kit::colour_token::ACCENT), picture.inset(90.0f));
            CHECK(kit_test::near(mark, ring, 1.5f));
            CHECK((vertices_in(panel, token(kit::colour_token::OVERLAY), area) > 0) == show);
        }
    }

    TEST_CASE("viewport_panel - a resized selected icon keeps its smallest ring until clipped") {
        editor_test::headless_editor editor = {};
        const auto lamp = editor.create_entity("Key");
        (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "light"}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.selection().set(guids_of(lamp));
        context.debug_draw().gizmos = false;
        context.user_settings().sceneIconSize = 200;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const auto centre = picture_of(panel).centre();
        const auto accent = token(kit::colour_token::ACCENT);
        const kit::rect area{centre - math::vec2(35.0f), centre + math::vec2(35.0f)};
        const kit::rect ring{centre - math::vec2(32.0f), centre + math::vec2(32.0f)};
        CHECK(kit_test::near(bounds_in(panel, accent, area), ring, 1.5f));
        CHECK(panel.outline_count() == 0);
        context.user_settings().sameSizeIcons = false;
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, 500.0f), math::vec3(0.0f));
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_count() == 0);
        CHECK(vertices_in(panel, token(kit::colour_token::OVERLAY), area) == 0);
        // The 4 px minimum gives a 5 px disc and a 2 px rim. Only the rim is visible.
        const kit::rect minimum{centre - math::vec2(4.5f), centre + math::vec2(4.5f)};
        CHECK(kit_test::near(bounds_in(panel, accent, area), minimum, 1.5f));
        context.debug_draw().icons = false;
        draw_pinned(editor, panel, scope);
        CHECK(kit_test::near(bounds_in(panel, accent, area), minimum, 1.5f));
        context.camera().set_planes(0.1f, 400.0f);
        draw_pinned(editor, panel, scope);
        CHECK(vertices_in(panel, accent, area) == 0);
    }

    TEST_CASE("viewport_panel - the nearest visible mark wins over the picture for selection and context") {
        editor_test::headless_editor editor = {};
        const auto back = add_centred_sprite(editor);
        const auto lamp = editor.create_entity("Light");
        const auto other = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", lamp}, {"type", "light"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", other}, {"type", "camera"}}));
        const auto move = [&](const std::string &guid, f32 z) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({0.0f, 0.0f, z})},
            }));
        };
        move(lamp, -50.0f);
        move(other, -100.0f);
        place_level_camera(editor);
        editor.pump(2);
        editor.context().selection().clear();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const math::vec2 point = picture_of(panel).centre() + math::vec2(8.0f, 0.0f);
        scope.set_mouse(point, false);
        draw();
        auto expected = lamp;
        bool right = false;
        SUBCASE("left") {}
        SUBCASE("right") {
            right = true;
        }
        SUBCASE("same depth uses the smaller guid") {
            move(other, -50.0f);
            expected = std::min(lamp, other);
        }
        SUBCASE("off returns to geometry") {
            editor.context().debug_draw().icons = false;
            expected = back;
        }
        SUBCASE("a handle gets first refusal") {
            editor.context().selection().set(guids_of(back));
            editor.context().selection().rebuild(editor.scene());
            start_gizmo_drag(editor, panel, scope);
            CHECK(panel.pick_count() == 0);
            scope.set_mouse(point, false);
            draw();
            return;
        }
        const auto button = right ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
        ImGui::GetIO().AddMouseButtonEvent(button, true);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(button, false);
        draw();
        draw();
        CHECK(editor.context().selection().primary().to_string() == expected);
        CHECK(panel.pick_count() == 1);
        CHECK(has_recorded("duplicate") == right);
    }

    TEST_CASE("viewport_panel - orthographic 3D clips marks outside the planes before drawing and picking") {
        editor_test::headless_editor editor = {};
        const auto front = editor.create_entity("Visible");
        const auto other = editor.create_entity("Clipped");
        for (const auto &guid : {front, other}) {
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        }
        f32 depth = 15.0f;
        SUBCASE("behind the eye") {}
        SUBCASE("inside the near plane") {
            depth = 9.75f;
        }
        SUBCASE("past the far plane") {
            depth = -15.0f;
        }
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", other}, {"position", core::json::array({0.0f, 0.0f, depth})},
        }));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", other}, {"enabled", false}}));
        place_level_camera(editor);
        (void) editor.ok("view.set_camera", core::json::object({{"orthographic", true}, {"near", 1}, {"far", 20}}));
        editor.pump(2);
        auto &context = editor.context();
        context.selection().clear();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        viewport_panel panel = {};
        panel.gizmo().set_operation(gizmo_operation::SELECT);
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        const auto normal = token(kit::colour_token::BODY_TEXT);
        auto dim = normal;
        dim.a = static_cast<u8>(dim.a / 2);
        const kit::rect area{centre - math::vec2(20.0f), centre + math::vec2(20.0f)};
        CHECK(vertices_in(panel, normal, area) > 0);
        CHECK(vertices_in(panel, dim, area) == 0);
        scope.set_mouse(centre, false);
        draw();
        scope.set_mouse(centre, true);
        draw();
        scope.set_mouse(centre, false);
        draw();
        CHECK(context.selection().primary().to_string() == front);
    }

    TEST_CASE("viewport_panel - the 2D eye still shows and selects a disabled game camera at the same depth") {
        editor_test::headless_editor editor = {};
        add_game_camera(editor);
        REQUIRE(editor.scene().roots().size() == 1);
        const auto guid = editor.scene().guid_of(editor.scene().roots().front().entity);
        REQUIRE(guid.has_value());
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid->to_string()}, {"enabled", false}}));
        place_level_camera(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        auto &context = editor.context();
        REQUIRE(context.camera().position().z == 10.0f);
        context.selection().clear();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        viewport_panel panel = {};
        panel.gizmo().set_operation(gizmo_operation::SELECT);
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        auto dim = token(kit::colour_token::BODY_TEXT);
        dim.a = static_cast<u8>(dim.a / 2);
        const kit::rect area{centre - math::vec2(20.0f), centre + math::vec2(20.0f)};
        CHECK(vertices_in(panel, dim, area) > 0);

        SUBCASE("click") {
            scope.set_mouse(centre, false);
            draw();
            scope.set_mouse(centre, true);
            draw();
            scope.set_mouse(centre, false);
            draw();
            CHECK(panel.pick_count() == 1);
        }
        SUBCASE("context") {
            scope.set_mouse(centre, false);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
            CHECK(has_recorded("duplicate"));
        }
        SUBCASE("box") {
            scope.set_mouse(centre - math::vec2(6.0f), false);
            draw();
            scope.set_mouse(centre - math::vec2(6.0f), true);
            draw();
            scope.set_mouse(centre + math::vec2(6.0f), true);
            draw();
            REQUIRE(panel.is_drawing_box());
            scope.set_mouse(centre + math::vec2(6.0f), false);
            draw();
            CHECK(panel.pick_count() == 0);
        }
        CHECK(context.selection().primary() == *guid);
    }

    TEST_CASE("viewport_panel - a mark beats the sprite fifteen pixels away at 150 percent only") {
        editor_test::headless_editor editor = {};
        const auto back = add_centred_sprite(editor);
        const auto camera = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", camera}, {"position", core::json::array({0.0f, 0.0f, -50.0f})},
        }));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().gizmos = false;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        for (const f32 scale : {1.0f, 1.5f}) {
            context.selection().clear();
            uiKit.kit().apply_theme(context.themes().active(), scale);
            draw();
            const auto click = picture_of(panel).centre() + math::vec2(15.0f, 0.0f);
            scope.set_mouse(click, false);
            draw();
            scope.set_mouse(click, true);
            draw();
            scope.set_mouse(click, false);
            draw();
            CHECK(context.selection().primary().to_string() == (scale == 1.0f ? back : camera));
        }
    }

    TEST_CASE("viewport_panel - an icon centre adds a disabled camera to a tiny 2D box and its preview") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", guid}, {"enabled", false}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        auto &context = editor.context();
        context.selection().clear();
        context.debug_draw().gizmos = false;
        viewport_panel panel = {};
        panel.gizmo().set_operation(gizmo_operation::SELECT);
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        scope.set_mouse(centre - math::vec2(5.0f), false);
        draw();
        scope.set_mouse(centre - math::vec2(5.0f), true);
        draw();
        scope.set_mouse(centre + math::vec2(5.0f), true);
        draw();
        REQUIRE(panel.is_drawing_box());
        CHECK(context.selection().empty());
        auto ink = token(kit::colour_token::ACCENT);
        ink.a = static_cast<u8>(ink.a / 2);
        const kit::rect area{centre - math::vec2(20.0f), centre + math::vec2(20.0f)};
        CHECK(vertices_in(panel, ink, area) > 0);
        scope.set_mouse(centre + math::vec2(5.0f), false);
        draw();
        CHECK(context.selection().primary().to_string() == guid);
    }

    TEST_CASE("viewport_panel - a particle emitter's spray is plain at rest, in accent on a disc when selected, and "
      "half as strong when off") {
        editor_test::headless_editor editor = {};
        const auto parent = editor.create_entity("Fountain");
        const auto guid = editor.create_entity("Sparks");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "particle_emitter"}}));
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", guid}, {"parent", parent}}));
        place_level_camera(editor);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        for (const f32 scale : {1.0f, 1.25f, 1.5f}) {
            CAPTURE(scale);
            uiKit.kit().apply_theme(context.themes().active(), scale);
            const theme_colour plain = token(kit::colour_token::BODY_TEXT);
            const theme_colour accent = token(kit::colour_token::ACCENT);
            const theme_colour plate = token(kit::colour_token::OVERLAY);
            const auto halved = [](theme_colour colour) {
                colour.a = static_cast<u8>(colour.a / 2);
                return colour;
            };
            usize ink = 0;
            for (const f32 distance : {10.0f, 500.0f}) {
                CAPTURE(distance);
                context.selection().clear();
                context.camera().set_look_at(math::vec3(0.0f, 0.0f, distance), math::vec3(0.0f));
                draw();
                const auto centre = picture_of(panel).centre();
                const kit::rect area{centre - math::vec2(16.0f * scale), centre + math::vec2(16.0f * scale)};

                // At rest: the drawing's 21 of 24 units each way, about the emitter, however far away it is.
                const kit::rect drawn = bounds_in(panel, plain, area);
                CHECK(drawn.width() > 19.0f * scale);
                CHECK(drawn.width() < 22.0f * scale);
                CHECK(drawn.height() > 18.5f * scale);
                CHECK(drawn.height() < 22.0f * scale);
                CHECK(std::abs(drawn.centre().x - centre.x) < 1.0f * scale);
                CHECK(std::abs(drawn.centre().y - centre.y) < 1.0f * scale);
                CHECK(vertices_in(panel, plate, area) == 0);
                ink = vertices_in(panel, plain, area);

                // Selected: every shape of it in accent, on a disc of 30 px at 100 %.
                context.selection().set(guids_of(guid));
                draw();
                CHECK(vertices_in(panel, plain, area) == 0);
                CHECK(vertices_in(panel, accent, area) >= ink);
                const kit::rect disc = bounds_in(panel, plate, area);
                CHECK(disc.width() > 28.0f * scale);
                CHECK(disc.width() < 31.0f * scale);
            }

            // Off, by its own switch or its parent's: as strong as half of what it would be, selected or not.
            const auto centre = picture_of(panel).centre();
            const kit::rect area{centre - math::vec2(16.0f * scale), centre + math::vec2(16.0f * scale)};
            const auto check_off = [&] {
                context.selection().set(guids_of(guid));
                draw();
                CHECK(vertices_in(panel, halved(accent), area) >= ink);
                context.selection().clear();
                draw();
                CHECK(vertices_in(panel, halved(plain), area) == ink);
                CHECK(vertices_in(panel, plain, area) == 0);
            };
            const auto enable_emitter = [&](bool on) {
                (void) editor.ok("component.set_enabled", core::json::object({
                  {"entity", guid}, {"type", "particle_emitter"}, {"enabled", on},
                }));
            };
            const auto enable_parent = [&](bool on) {
                (void) editor.ok("entity.set_enabled", core::json::object({{"entity", parent}, {"enabled", on}}));
            };
            enable_emitter(false);
            check_off();
            enable_emitter(true);
            enable_parent(false);
            check_off();
            enable_parent(true);
            draw();
            CHECK(vertices_in(panel, plain, area) == ink);
        }
    }
#endif

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("viewport_panel - #505 a box command and a drag agree on the sound mark at 200 percent") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        CHECK(context.viewport_scale() == 1.0f);
        const auto sound = editor.create_entity("Speaker");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sound}, {"type", "conjure.audio.audio_source"},
        }));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        context.user_settings().sameSizeIcons = false;
        context.user_settings().sceneIconSize = 100;
        context.debug_draw().icons = true;
        viewport_panel panel = {};
        panel.gizmo().set_operation(gizmo_operation::SELECT);
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        uiKit.kit().apply_theme(context.themes().active(), 2.0f);
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        REQUIRE(context.viewport_scale() == doctest::Approx(2.0f));
        // A sound has no other pick box. Its half metre projects below, then above, the eight-pixel cutoff.
        for (const f32 pixels : {5.0f, 10.0f}) {
            CAPTURE(pixels);
            context.camera().set_orthographic_height(panel.rect_size().y * 0.5f / pixels);
            context.selection().clear();
            const auto centre = picture_of(panel).centre();
            const math::vec2 reach = panel.rect_size() * 0.1f;
            scope.set_mouse(centre - reach, false);
            draw();
            scope.set_mouse(centre - reach, true);
            draw();
            scope.set_mouse(centre + reach, true);
            draw();
            REQUIRE(panel.is_drawing_box());
            scope.set_mouse(centre + reach, false);
            draw();
            const bool picked = context.selection().primary().to_string() == sound;
            CHECK(picked == (pixels >= 8.0f));
            context.selection().clear();
            const auto answer = editor.ok("selection.box", core::json::object({
              {"from", core::json::array({0.4, 0.4})}, {"to", core::json::array({0.6, 0.6})},
            }));
            CHECK(answer.root()["count"].as_u64() == (picked ? 1u : 0u));
            CHECK((context.selection().primary().to_string() == sound) == picked);
        }
    }

    TEST_CASE("viewport_panel - a sound source has a selectable mark without renderable geometry") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Speaker");
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "conjure.audio.audio_source"},
        }));
        place_level_camera(editor);
        editor.context().selection().clear();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const auto centre = picture_of(panel).centre();
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
        const kit::rect area{centre - math::vec2(20.0f), centre + math::vec2(20.0f)};
        CHECK(vertices_in(panel, token(kit::colour_token::BODY_TEXT), area) > 0);
        scope.set_mouse(centre, true);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().selection().primary().to_string() == guid);
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
    }
#endif

    TEST_CASE("viewport_panel - asset placement reaches the ground through a light's pick box") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        const std::string light = editor.create_entity("Lamp");
        (void) editor.ok("component.add", core::json::object({{"entity", light}, {"type", "light"}}));
        editor.pump(2);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        editor_camera &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f, 10.0f, 10.0f), math::vec3(0.0f, 3.0f, 3.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const math::vec2 point = glm::floor(picture_of(panel).centre());
        const math::vec2 uv = (point - panel.rect_min()) / panel.rect_size();
        // The same pointer still picks the light above the grid when selecting.
        const auto picked = editor.ok("view.pick", core::json::object({{"x", uv.x}, {"y", uv.y}}));
        CHECK(picked.root()["guid"].as_string() == light);
        CHECK(picked.root()["point"][1].as_f32() > 0.0f);
        const math::ray ray = camera.screen_ray(uv, editor.context().viewport_aspect());
        check_scene_drop(editor, panel, scope, prefab, point, ray.at(-ray.origin.y / ray.direction.y));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - a picture keeps the snapped Scene release through import and Redo") {
        editor_test::headless_editor editor(editor_test::one_worker_options());
        auto &context = editor.context();
        auto &camera = context.camera();
        bool twoD = false;
        SUBCASE("2D uses zero depth even with an offset view plane") {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            camera.set_look_at(math::vec3(0.0f, 0.0f, 13.0f), math::vec3(0.0f, 0.0f, 3.0f));
            twoD = true;
        }
        SUBCASE("3D snaps along the ground") {
            place_level_camera(editor);
            camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        }
        editor_test::put_off_pictures(editor, 1);
        const auto id = CONJURE_REQUIRE_NOT_NULL(context.asset_database()).find_by_path("assets://picture_0.png");
        REQUIRE(id.has_value());
        const usize steps = context.undo().size();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        panel.gizmo().set_snap(true, 2.0f, 15.0f, 0.1f);
        const auto centre = picture_of(panel).centre();
        const auto point = glm::floor(centre + math::vec2(80.0f, 90.0f));
        math::vec3 expected(2.0f, -2.0f, 0.0f);
        if (twoD) {
            REQUIRE(camera.target().z == 3.0f);
        } else {
            const math::vec2 offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
            const auto ground = camera.position() + math::vec3(offset.x, -offset.y, -10.0f) * (4.0f / offset.y);
            // The 2 px picture at 100 px per metre stands on the snapped ground.
            expected = math::vec3(std::round(ground.x / 2.0f) * 2.0f, 0.01f, std::round(ground.z / 2.0f) * 2.0f);
            REQUIRE(expected.z != 0.0f);
        }
        editor_ui_test::drop_asset(editor, panel, scope, id->to_string(), point);
        CHECK(panel.pick_count() == 0);
        REQUIRE(context.imports().has_waiting_action());
        CHECK(editor.scene().roots().empty());
        CHECK(context.undo().size() == steps);
        camera.set_look_at(math::vec3(20.0f, 0.0f, 10.0f), math::vec3(20.0f, 0.0f, 0.0f));
        REQUIRE(editor_test::pump_until(editor, [&] { return !context.imports().has_waiting_action(); }));
        REQUIRE(context.selection().size() == 1);
        const auto selected = context.selection().primary();
        const auto check_sprite = [&]() {
            REQUIRE(editor.scene().roots().size() == 1);
            const auto placed = editor.scene().find_guid(selected);
            REQUIRE(placed == editor.scene().roots().front().entity);
            const auto local = editor.scene().local_transform_of(placed);
            REQUIRE(local.has_value());
            CONJURE_CHECK_APPROX(local->position, expected);
            const auto info = editor.ok("entity.get", core::json::object({{"entity", selected.to_string()}}));
            CHECK(info.root()["components"]["conjure.renderer.sprite"]["texture"].as_string() == id->to_string());
        };
        check_sprite();
        CHECK(context.undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().empty());
        (void) editor.ok("history.redo");
        check_sprite();
    }

    TEST_CASE("viewport_panel - a 2D picture goes above just the layer zero world sprites at its point") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        auto &context = editor.context();
        context.camera().set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets/Badge.png");
        const auto file = editor.ok("asset.import", core::json::object({{"source", "Badge.png"}}));
        const auto sprite = [&](int order, int layer, int x, std::string_view space) {
            const auto guid = editor.create_entity("Prior");
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({x, 0, 0})}
            }));
            const auto value = core::json::object({
              {"size", core::json::array({4, 4})}, {"order", order}, {"layer", layer}, {"space", space}
            });
            (void) editor.ok("component.add", core::json::object({
              {"entity", guid}, {"type", "sprite"}, {"value", value}
            }));
        };
        sprite(40, 1, 0, "WORLD");
        sprite(41, 0, 50, "WORLD");
        sprite(42, 0, 0, "SCREEN");
        int expected = 0;
        SUBCASE("no overlap on this layer") {
        }
        SUBCASE("highest of two overlapping sprites") {
            sprite(8, 0, 0, "WORLD");
            sprite(1, 0, 0, "WORLD");
            expected = 9;
        }
        SUBCASE("behind zero") {
            sprite(-4, 0, 0, "WORLD");
            expected = -3;
        }
        SUBCASE("at the limit") {
            sprite(32767, 0, 0, "WORLD");
            expected = 32767;
        }
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        editor_ui_test::drop_asset(editor, panel, scope, file.root()["uuid"].as_string(), picture_of(panel).centre());
        REQUIRE(context.selection().size() == 1);
        const auto guid = context.selection().primary().to_string();
        const auto info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        const auto placed = info.root()["components"]["conjure.renderer.sprite"];
        CHECK(placed["texture"].as_string() == file.root()["uuid"].as_string());
        CHECK(placed["order"].as_i64(-999) == expected);
    }

    TEST_CASE("viewport_panel - asset placement inside a room hits its floor above the grid") {
        editor_test::headless_editor editor = {};
        const auto prefab = placement_prefab(editor);
        // A single mesh with a floor and a ceiling. The camera is between them, so its ray enters the
        // bounds at zero but reaches the floor several metres later.
        testing::gltf_builder::gltf_test_builder builder = {};
        testing::gltf_builder::mesh_input room = {};
        for (const f32 height : {2.0f, 10.0f}) {
            room.positions.emplace_back(-12.0f, height, -12.0f);
            room.positions.emplace_back(-12.0f, height, 12.0f);
            room.positions.emplace_back(12.0f, height, 12.0f);
            room.positions.emplace_back(12.0f, height, -12.0f);
        }
        room.indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6};
        testing::gltf_builder::node_input node = {};
        node.mesh = builder.add_mesh(std::move(room));
        builder.add_node(node);
        auto &context = editor.context();
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://room.gltf", builder.build_embedded()));
        (void) editor.ok("asset.import", core::json::object({{"source", "room.gltf"}}));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto mesh = database.find_by_path("assets://room.gltf#mesh/0");
        REQUIRE(mesh.has_value());
        const auto entity = editor.create_entity("Room");
        (void) editor.ok("component.add", core::json::object({
          {"entity", entity}, {"type", "mesh_renderer"}, {"value", core::json::object({{"mesh", mesh->to_string()}})},
        }));
        CONJURE_REQUIRE_NOT_NULL(context.assets()).flush();
        editor.pump(2);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        auto &camera = context.camera();
        camera.set_look_at(math::vec3(0.0f, 6.0f, 4.0f), math::vec3(0.0f, 0.0f, -2.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const auto point = glm::floor(picture_of(panel).centre() + math::vec2(40.0f, 0.0f));
        const auto ray = camera.screen_ray((point - panel.rect_min()) / panel.rect_size(), context.viewport_aspect());
        const auto bounds = pick_bounds(editor.scene(), editor.scene().find_guid(*core::uuid::parse(entity)));
        REQUIRE(bounds.has_value());
        REQUIRE(ray.intersect(*bounds) == 0.0f);
        SUBCASE("the ray reaches the exact point on the floor") {
            const auto floor = ray.at((2.0f - ray.origin.y) / ray.direction.y);
            check_scene_drop(editor, panel, scope, prefab, point, floor);
        }
        SUBCASE("a floor past a fixed Far is still drawn, with all of the room") {
            const auto floor = ray.at((2.0f - ray.origin.y) / ray.direction.y);
            camera.set_planes(camera.near_plane(), 3.0f);
            REQUIRE(glm::distance(floor, camera.position()) > 5.0f);
            check_scene_drop(editor, panel, scope, prefab, point, floor);
        }
        SUBCASE("a 1.5 m grid keeps the instance on the 2 m floor") {
            panel.gizmo().set_snap(true, 1.5f, 15.0f, 0.1f);
            check_scene_drop(editor, panel, scope, prefab, point, math::vec3(0.0f, 2.0f, 0.0f));
        }
    }
#endif

    TEST_CASE("viewport_panel - asset placement in orthographic 3D follows the parallel ray to the grid") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        editor_camera &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f, 10.0f, 10.0f), math::vec3(0.0f, 3.0f, 3.0f));
        camera.set_orthographic(true);
        camera.set_orthographic_height(15.0f);
        camera.set_planes(0.1f, 100.0f);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = picture_of(panel).centre();
        const math::vec2 point = glm::floor(centre + math::vec2(-120.0f, 60.0f));
        // At a 45 degree tilt a unit down the picture advances sqrt(2) units along the ground.
        const math::vec2 offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
        const math::vec3 ground(offset.x, 0.0f, offset.y * std::sqrt(2.0f));
        check_scene_drop(editor, panel, scope, prefab, point, ground);
    }

    TEST_CASE("viewport_panel - asset placement in 2D keeps depth even with move snapping and ignores Game") {
        editor_test::headless_editor editor = {};
        const std::string prefab = placement_prefab(editor);
        add_game_camera(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        imgui_frame_scope scope(math::vec2(1100.0f, 650.0f));
        editor_test::ui_kit uiKit;
        game_panel game = {};
        const usize steps = editor.context().undo().size();
        const usize roots = editor.scene().roots().size();
        editor_ui_test::drop_asset(editor, game, scope, prefab, math::vec2(200.0f, 200.0f));
        CHECK(game.status() == game_view_status::CAMERA);
        CHECK(editor.scene().roots().size() == roots);
        CHECK(editor.context().undo().size() == steps);

        viewport_panel panel = {};
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = picture_of(panel).centre();
        const math::vec2 point = glm::floor(centre + math::vec2(80.0f, 90.0f));
        const editor_camera &camera = editor.context().camera();
        const math::vec2 offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
        SUBCASE("the pointer gives x and y") {
            const math::vec3 expected(camera.target().x + offset.x, camera.target().y - offset.y, 3.25f);
            check_scene_drop(editor, panel, scope, prefab, point, expected);
        }
        SUBCASE("the move step applies to x and y alone") {
            panel.gizmo().set_snap(true, 2.0f, 15.0f, 0.1f);
            check_scene_drop(editor, panel, scope, prefab, point, math::vec3(2.0f, -2.0f, 3.25f));
        }
    }

    TEST_CASE("viewport_panel - a click picks, with Ctrl or Shift it adds to the selection and takes away again") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        const auto click_at = [&](const math::vec2 &where, ImGuiKey modifier) {
            scope.set_mouse(where, false);
            draw_pinned(editor, panel, scope);
            if (modifier != ImGuiKey_None) {
                ImGui::GetIO().AddKeyEvent(modifier, true);
                draw_pinned(editor, panel, scope);
            }
            scope.set_mouse(where, true);
            draw_pinned(editor, panel, scope);
            scope.set_mouse(where, false);
            draw_pinned(editor, panel, scope);
            if (modifier != ImGuiKey_None) {
                ImGui::GetIO().AddKeyEvent(modifier, false);
            }
            draw_pinned(editor, panel, scope);
        };
        click_at(centre, ImGuiKey_None);
        CHECK(panel.pick_count() == 1);
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == guid);
        // A click off the sprite (away from the gizmo) clears it; with Ctrl it keeps it.
        const math::vec2 corner = panel.rect_min() + math::vec2(30.0f, panel.rect_size().y - 60.0f);
        click_at(corner, ImGuiMod_Ctrl);
        CHECK(panel.pick_count() == 2);
        CHECK(editor.context().selection().size() == 1);
        click_at(corner, ImGuiKey_None);
        CHECK(panel.pick_count() == 3);
        CHECK(editor.context().selection().empty());
        // With Shift the sprite joins the selection.
        click_at(centre, ImGuiMod_Shift);
        CHECK(panel.pick_count() == 4);
        CHECK(editor.context().selection().size() == 1);
    }

    TEST_CASE("viewport_panel - a click picks again after the selection under the gizmo was cleared") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        // The projected origin: inside the translate gizmo's screen-move handle while the sprite is selected.
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        REQUIRE(panel.gizmo().is_over());
        editor.context().selection().clear();
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_over());
        scope.set_mouse(centre, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
        CHECK(panel.pick_count() == 1);
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == guid);
    }

    TEST_CASE("viewport_panel - Ctrl with a press on a handle drags it and keeps the selection (#547)") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        REQUIRE(panel.gizmo().is_over());
        for (const math::vec2 &along : {math::vec2(0.0f), math::vec2(30.0f, 0.0f)}) {
            scope.set_mouse(centre + along, true);
            draw_pinned(editor, panel, scope);
        }
        CHECK(panel.gizmo().is_dragging());
        scope.set_mouse(centre + math::vec2(30.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
        draw_pinned(editor, panel, scope);
        CHECK(panel.pick_count() == 0);
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == guid);
    }

    TEST_CASE("regression - #437 Scene menu picks like the left button and preserves a selection holding the hit") {
        editor_test::headless_editor editor = {};
        const auto back = add_centred_sprite(editor);
        const auto front = add_centred_sprite(editor);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", front}, {"position", core::json::array({0, 0, 2})},
        }));
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        panel.pick_at(editor.context(), math::vec2(0.5f), false);
        const auto &selection = editor.context().selection();
        REQUIRE(selection.primary().to_string() == front);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({back})}}));
        bool multiple = false;
        bool escape = false;
        SUBCASE("select and duplicate") {
            CHECK(selection.size() == 1);
        }
        SUBCASE("keep the set and dismiss with Escape") {
            multiple = true;
            escape = true;
        }
        SUBCASE("keep the set and dismiss with a click") {
            multiple = true;
        }
        if (multiple) {
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({front, back})}}));
        }
        const u32 count = editor.scene().world().entity_count();
        scope.set_mouse(centre, false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        CHECK_FALSE(has_recorded("duplicate"));
        CHECK(selection.primary().to_string() == back);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        REQUIRE(has_recorded("create"));
        CHECK(has_recorded("rename"));
        CHECK(has_recorded("focus"));
        CHECK(has_recorded("delete"));
        CHECK(recorded("delete").text == kit::colours_of(kit::tone::ERR).text);
        CHECK_FALSE(has_recorded("enabled"));
        REQUIRE(has_recorded("duplicate"));
        CHECK(has_recorded("copy"));
        CHECK(has_recorded("cut"));
        CHECK(has_recorded("paste"));
        CHECK(panel.pick_count() == 2);
        if (multiple) {
            REQUIRE(selection.size() == 2);
            CHECK(selection.primary().to_string() == back);
            if (escape) {
                io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // as the editor has it
                io.AddKeyEvent(ImGuiKey_Escape, true);
                draw();
                io.AddKeyEvent(ImGuiKey_Escape, false);
                draw();
            } else {
                const auto outside = panel.rect_min() + math::vec2(36.0f, 100.0f);
                scope.set_mouse(outside, false);
                draw();
                scope.set_mouse(outside, true);
                draw();
                scope.set_mouse(outside, false);
                draw();
            }
            CHECK_FALSE(has_recorded("duplicate"));
            CHECK(selection.size() == 2);
            CHECK(selection.primary().to_string() == back);
            CHECK(editor.scene().world().entity_count() == count);
            return;
        }
        REQUIRE(selection.size() == 1);
        CHECK(selection.primary().to_string() == front);
        click(editor, panel, scope, "duplicate");
        CHECK(editor.scene().world().entity_count() == count + 1);
        CHECK(selection.primary().to_string() != front);
    }

    TEST_CASE("regression - #437 the Scene menu leaves handles drawn without taking a dismissing press") {
        editor_test::headless_editor editor = {};
        const auto guid = add_centred_sprite(editor);
        use_theme(editor, "Autumn");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        const auto around = kit::rect::at(centre - math::vec2(150.0f), math::vec2(300.0f));
        // Place the menu to the right of the Move handle so a left press can dismiss it there.
        scope.set_mouse(centre + math::vec2(36.0f, 0.0f), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        scope.set_mouse(centre, false);
        draw();
        draw();
        REQUIRE(has_recorded("duplicate"));
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_X), around) > 0);
        const auto count = panel.pick_count();
        scope.set_mouse(centre, true);
        draw();
        CHECK_FALSE(panel.gizmo().is_dragging());
        scope.set_mouse(centre - math::vec2(40.0f, 0.0f), true);
        draw();
        CHECK_FALSE(has_recorded("duplicate"));
        CHECK_FALSE(panel.gizmo().is_dragging());
        scope.set_mouse(centre, false);
        draw();
        CHECK(panel.pick_count() == count);
        CHECK(editor.context().selection().primary().to_string() == guid);
        // The next fresh press still starts a drag.
        draw();
        scope.set_mouse(centre, true);
        draw();
        REQUIRE(panel.gizmo().is_dragging());
        scope.set_mouse(centre, false);
        draw();
    }

    TEST_CASE("regression - #437 the Scene menu that replaces a menu of Assets keeps the keyboard in the Scene") {
        // ImGui gives the keyboard back to the window that had it when the menu opened: closing the Scene's menu must
        // not leave Del with the file selected in Assets.
        editor_test::headless_editor editor = {};
        const auto guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &context = editor.context();
        const auto draw = [&](bool openMenu = false) {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(context);
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f));
                if (openMenu) {
                    ImGui::SetNextWindowFocus();
                }
                ImGui::Begin("Assets");
                if (openMenu) {
                    ImGui::OpenPopup("menu");
                }
                if (ImGui::BeginPopup("menu")) {
                    ImGui::TextUnformatted("Rename");
                    ImGui::EndPopup();
                }
                ImGui::End();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f));
                panel.draw(context);
            }
            scope.end_frame();
        };
        const auto keyboard = [] {
            const ImGuiWindow *window = ImGui::GetCurrentContext()->NavWindow;
            REQUIRE(window != nullptr);
            return std::string(window->RootWindow->Name);
        };
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        draw();
        draw();
        scope.set_mouse(math::vec2(600.0f, 300.0f), false);
        draw(true);
        draw();
        REQUIRE(kit::any_popup_open());
        const math::vec2 centre = picture_of(panel).centre();
        scope.set_mouse(centre, false);
        draw();
        REQUIRE(kit::any_popup_open());
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        draw();
        REQUIRE(has_recorded("duplicate"));
        io.AddKeyEvent(ImGuiKey_Escape, true);
        draw();
        io.AddKeyEvent(ImGuiKey_Escape, false);
        draw();
        draw();
        REQUIRE_FALSE(kit::any_popup_open());
        CHECK(keyboard() != "Assets");
    }

    TEST_CASE("regression - #437 the press dismissing a Scene menu keeps both Move axis colours") {
        editor_test::headless_editor editor = {};
        const auto guid = add_centred_sprite(editor);
        use_theme(editor, "Autumn");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        scope.set_mouse(centre + math::vec2(36.0f, 0.0f), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        scope.set_mouse(centre, false);
        draw();
        draw();
        REQUIRE(has_recorded("duplicate"));
        // The axes disc is outside this box and the menu has its own draw list. Keep the pointer still.
        const auto around = kit::rect::at(centre - math::vec2(150.0f), math::vec2(300.0f));
        const auto axisX = token(kit::colour_token::AXIS_X);
        const auto axisY = token(kit::colour_token::AXIS_Y);
        const auto red = vertices_in(panel, axisX, around);
        const auto green = vertices_in(panel, axisY, around);
        REQUIRE(red > 0);
        REQUIRE(green > 0);
        scope.set_mouse(centre, true);
        draw();
        CHECK(vertices_in(panel, axisX, around) == red);
        CHECK(vertices_in(panel, axisY, around) == green);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK(io.MouseDown[ImGuiMouseButton_Left]);
        scope.set_mouse(centre, false);
        draw();
        CHECK_FALSE(has_recorded("duplicate"));
    }

    TEST_CASE("regression - #437 another right press through a menu retargets or looks around") {
        editor_test::headless_editor editor = {};
        const auto first = add_centred_sprite(editor);
        const auto second = add_centred_sprite(editor);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", second}, {"position", core::json::array({-5, 0, 0})},
        }));
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        const auto &camera = editor.context().camera();
        const auto left = centre - math::vec2(5.0f / camera.world_units_per_pixel(panel.rect_size().y), 0.0f);
        REQUIRE(picture_of(panel).contains(left));
        ImGuiIO &io = ImGui::GetIO();
        const auto press = [&](math::vec2 point) {
            scope.set_mouse(point, false);
            draw();
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw();
        };
        const auto release = [&] {
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
        };
        const auto through_menu = [&] {
            const auto count = panel.pick_count();
            SUBCASE("retarget the second object") {
                press(left);
                release();
                CHECK(editor.context().selection().primary().to_string() == second);
                CHECK(has_recorded("duplicate"));
                CHECK(panel.pick_count() == count + 1);
            }
            SUBCASE("retarget empty space") {
                press(centre + math::vec2(-36.0f, panel.rect_size().y * 0.32f));
                release();
                CHECK(has_recorded("create_empty"));
                CHECK(panel.pick_count() == count + 1);
            }
            SUBCASE("drag instead of opening a menu") {
                const auto eye = camera.position();
                const auto before = camera.target();
                press(left);
                scope.set_mouse(left + math::vec2(43.0f, 0.0f), false);
                draw();
                release();
                CHECK(glm::length(camera.target() - before) > 1.0e-3f);
                CONJURE_CHECK_APPROX(camera.position(), eye);
                CHECK_FALSE(has_recorded("duplicate"));
                CHECK_FALSE(has_recorded("create_empty"));
                CHECK(panel.pick_count() == count);
            }
        };
        SUBCASE("object menu") {
            press(centre);
            release();
            REQUIRE(has_recorded("duplicate"));
            REQUIRE(editor.context().selection().primary().to_string() == first);
            through_menu();
        }
        SUBCASE("shading menu") {
            click(editor, panel, scope, viewport_panel::SHADED_KEY);
            REQUIRE(has_recorded(viewport_panel::LIT_ITEM));
            through_menu();
        }
    }

    TEST_CASE("regression - #437 only a picture press dismissing a menu can start a drag beyond the edge") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        bool cover = false;
        const auto draw = [&] {
            if (!cover) {
                draw_pinned(editor, panel, scope);
                return;
            }
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
                panel.draw(editor.context());
                ImGui::SetNextWindowPos(ImVec2(60.0f, 200.0f));
                ImGui::SetNextWindowSize(ImVec2(160.0f, 200.0f));
                constexpr auto FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoFocusOnAppearing;
                (void) ImGui::Begin("Other panel", nullptr, FLAGS);
                ImGui::End();
            }
            scope.end_frame();
        };
        draw();
        const auto picture = picture_of(panel);
        const auto centre = picture.centre();
        const auto edge = math::vec2(picture.min.x + 18.0f, centre.y);
        const auto press = [&](math::vec2 point) {
            REQUIRE(picture.contains(point));
            scope.set_mouse(point, false);
            draw();
            if (panel.pick_count() != 0) {
                REQUIRE(has_recorded("duplicate"));
                REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
            }
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw();
        };
        const auto release = [&] {
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
        };
        press(centre);
        release();
        draw();
        REQUIRE(has_recorded("duplicate"));
        const auto picks = panel.pick_count();
        const auto &camera = editor.context().camera();
        const auto move_outside = [&](bool turn) {
            const auto eye = camera.position();
            const auto before = camera.target();
            // No intermediate held frame inside the picture to acquire the drag.
            scope.set_mouse(edge - math::vec2(50.0f, 0.0f), false);
            draw();
            const auto first = camera.target();
            scope.set_mouse(edge - math::vec2(90.0f, 0.0f), false);
            draw();
            const auto second = camera.target();
            if (turn) {
                CHECK(glm::length(first - before) > 1.0e-3f);
                CHECK(glm::length(second - first) > 1.0e-3f);
            } else {
                CHECK(glm::length(first - before) < 1.0e-6f);
                CHECK(glm::length(second - first) < 1.0e-6f);
            }
            release();
            scope.set_mouse(edge - math::vec2(130.0f, 0.0f), false);
            draw();
            CHECK(glm::length(camera.target() - second) < 1.0e-6f);
            CONJURE_CHECK_APPROX(camera.position(), eye);
        };
        SUBCASE("first held sample outside and another one farther out") {
            press(edge);
            move_outside(true);
            CHECK_FALSE(has_recorded("duplicate"));
        }
        SUBCASE("the menu row itself") {
            press(recorded("duplicate").bounds.centre());
            const auto *window = ImGui::GetCurrentContext()->HoveredWindow;
            REQUIRE(window != nullptr);
            REQUIRE((window->Flags & ImGuiWindowFlags_Popup) != 0);
            move_outside(false);
        }
        SUBCASE("a floating panel between the picture and the pointer") {
            cover = true;
            draw();
            press(math::vec2(140.0f, 300.0f));
            REQUIRE(ImGui::GetCurrentContext()->HoveredWindow == ImGui::FindWindowByName("Other panel"));
            move_outside(false);
            CHECK_FALSE(has_recorded("duplicate"));
        }
        SUBCASE("a short move over the top edge still needs hover on release") {
            const auto point = math::vec2(centre.x - 100.0f, std::ceil(picture.min.y) + 1.0f);
            const auto above = point - math::vec2(0.0f, 3.0f);
            REQUIRE_FALSE(picture.contains(above));
            REQUIRE(io.MouseDragThreshold > 3.0f);
            press(point);
            scope.set_mouse(above, false);
            draw();
            release();
            CHECK_FALSE(has_recorded("duplicate"));
        }
        SUBCASE("Escape before motion") {
            press(edge);
            draw();
            io.AddKeyEvent(ImGuiKey_Escape, true);
            draw();
            io.AddKeyEvent(ImGuiKey_Escape, false);
            move_outside(false);
        }
        SUBCASE("application focus lost") {
            press(edge);
            io.AddFocusEvent(false);
            draw();
            io.AddFocusEvent(true);
            draw();
            move_outside(false);
        }
        SUBCASE("a different scene before motion") {
            press(edge);
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
            move_outside(false);
        }
        CHECK(panel.pick_count() == picks);
        CHECK_FALSE(has_recorded("create_empty"));
    }

    TEST_CASE("regression - #437 right release on empty space offers a selected root at the drop point") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        auto &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        const auto point = glm::floor(centre + math::vec2(80.0f, 75.0f));
        const auto offset = (point - centre) * camera.world_units_per_pixel(panel.rect_size().y);
        const math::vec3 ray(offset.x, -offset.y, -10.0f);
        auto expected = camera.position() + ray * (4.0f / offset.y);
        SUBCASE("ground") {
            CHECK(std::abs(expected.y) < 1.0e-4f);
        }
        SUBCASE("beyond the far plane") {
            camera.set_planes(0.1f, 12.0f);
            expected = camera.position() + ray;
        }
        const usize roots = editor.scene().roots().size();
        scope.set_mouse(point - math::vec2(1.0f, 0.0f), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        scope.set_mouse(point, false);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        CHECK_FALSE(has_recorded("duplicate"));
        CHECK(editor.scene().roots().size() == roots);
        CHECK(recorded_text("create_empty") == "Create empty");
        click(editor, panel, scope, "create_empty");
        REQUIRE(editor.scene().roots().size() == roots + 1);
        const auto root = editor.scene().roots().back().entity;
        CHECK(editor.context().selection().contains(root));
        const auto pose = editor.scene().local_transform_of(root);
        REQUIRE(pose.has_value());
        CHECK(glm::length(pose->position - expected) < 1.0e-3f);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().size() == roots);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - Scene pastes a pivot on the original surface without a lift") {
        editor_test::headless_editor editor = {};
        const auto sprite = add_centred_sprite(editor);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", sprite}, {"position", core::json::array({0, 0, 2})},
        }));
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::use_panel_clipboard("");
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        editor_ui_test::right_click_row(centre, draw);
        REQUIRE(has_recorded("copy"));
        click(editor, panel, scope, "copy");
        const auto before = editor.context().undo().size();
        editor_ui_test::right_click_row(centre, draw);
        REQUIRE(has_recorded("paste"));
        click(editor, panel, scope, "paste");
        REQUIRE(editor.scene().roots().size() == 2);
        const auto added = editor.scene().roots().back().entity;
        CHECK(editor.context().selection().contains(added));
        const auto pose = editor.scene().local_transform_of(added);
        REQUIRE(pose.has_value());
        CHECK(glm::length(pose->position - math::vec3(0.0f, 0.0f, 2.0f)) < 0.02f);
        CHECK(editor.context().undo().size() == before + 1);
    }

    TEST_CASE("viewport_panel - Scene keyboard paste snaps the first pivot and keeps each depth in 2D") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("House");
        const auto second = editor.create_entity("Tree");
        const auto position = [&](const std::string &guid, i32 x, i32 z) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({x, 0, z})},
            }));
        };
        position(first, 4, 3);
        position(second, 7, 6);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({second, first})}
        }));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        editor_ui_test::use_panel_clipboard("keep");
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        auto &io = ImGui::GetIO();
        const auto chord = [&](ImGuiKey key) {
            const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
            io.AddKeyEvent(control, true);
            draw();
            io.AddKeyEvent(key, true);
            draw();
            io.AddKeyEvent(key, false);
            io.AddKeyEvent(control, false);
            draw();
        };
        scope.set_mouse(centre, false);
        ImGui::SetWindowFocus(nullptr);
        draw();
        chord(ImGuiKey_C);
        CHECK(kit::clipboard_text() == "keep");
        ImGui::SetWindowFocus(std::string(panel.window_name()).c_str());
        draw();
        chord(ImGuiKey_C);
        REQUIRE(kit::clipboard_text().find("conjure.objects") != std::string::npos);
        auto target = editor.context().camera().target();
        SUBCASE("pointer inside the view") {
            const auto step = editor.context().camera().world_units_per_pixel(panel.rect_size().y);
            scope.set_mouse(glm::round(centre + math::vec2(1.2f, -1.6f) / step), false);
            target.x = 2.0f;
            target.y = 2.0f;
        }
        SUBCASE("pointer outside the view uses its centre") {
            scope.set_mouse(math::vec2(-10.0f), false);
            target.x = std::round(target.x / 2.0f) * 2.0f;
            target.y = std::round(target.y / 2.0f) * 2.0f;
        }
        panel.gizmo().set_snap(true, 2.0f, 15.0f, 0.1f);
        chord(ImGuiKey_V);
        const auto roots = editor.scene().roots();
        REQUIRE(roots.size() == 4);
        const auto a = editor.scene().local_transform_of(roots[2].entity);
        const auto b = editor.scene().local_transform_of(roots[3].entity);
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        CHECK(a->position == math::vec3(target.x, target.y, 3.0f));
        CHECK(b->position == math::vec3(target.x + 3.0f, target.y, 6.0f));
        CHECK(editor.context().selection().primary().to_string() != first);
    }

    TEST_CASE("viewport_panel - Create keeps the snapped point in 2D and above the horizon") {
        editor_test::headless_editor editor = {};
        auto &camera = editor.context().camera();
        bool twoD = false;
        SUBCASE("flat view") {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            twoD = true;
        }
        SUBCASE("empty sky") {
            place_level_camera(editor);
            camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        }
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        const auto offset = math::vec2(1.2f, -1.6f);
        scope.set_mouse(glm::round(centre + offset / camera.world_units_per_pixel(panel.rect_size().y)), false);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        panel.gizmo().set_snap(true, 2.0f, 15.0f, 0.1f);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        click(editor, panel, scope, "Sprite");
        REQUIRE(editor.scene().roots().size() == 1);
        const auto pose = editor.scene().local_transform_of(editor.scene().roots().front().entity);
        REQUIRE(pose.has_value());
        const auto expected = twoD ? math::vec3(2.0f, 2.0f, camera.target().z) : math::vec3(2.0f, 5.6f, 0.0f);
        CHECK(glm::length(pose->position - expected) < 0.03f);
    }

    TEST_CASE("viewport_panel - Create lifts a Sprite from the release surface or snapped ground") {
        editor_test::headless_editor editor = {};
        auto &camera = editor.context().camera();
        bool hit = false;
        SUBCASE("over an object") {
            const auto sprite = add_centred_sprite(editor);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", sprite}, {"position", core::json::array({0, 0, 2})},
            }));
            editor.pump(2);
            hit = true;
        }
        SUBCASE("over snapped ground") {
            place_level_camera(editor);
            camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        }
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        auto point = picture_of(panel).centre();
        if (!hit) {
            const auto step = camera.world_units_per_pixel(panel.rect_size().y);
            point = glm::round(point + math::vec2(1.2f, 2.5f) / step);
        }
        const usize before = editor.scene().roots().size();
        scope.set_mouse(point, false);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        panel.gizmo().set_snap(!hit, 2.5f, 15.0f, 0.1f);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        panel.gizmo().set_snap(false, 1.0f, 15.0f, 0.1f);
        draw();
        if (hit) {
            click(editor, panel, scope, "create");
        }
        click(editor, panel, scope, "Sprite");
        REQUIRE(editor.scene().roots().size() == before + 1);
        const auto root = editor.scene().roots().back().entity;
        CHECK(editor.context().selection().contains(root));
        const auto pose = editor.scene().local_transform_of(root);
        REQUIRE(pose.has_value());
        const auto expected = hit ? math::vec3(0.0f, 0.5f, 2.0f) : math::vec3(2.5f, 0.5f, -5.0f);
        CHECK(glm::length(pose->position - expected) < 0.02f);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().size() == before);
    }
#endif

    TEST_CASE("regression - #437 empty creation takes the drop grid in effect at right release") {
        editor_test::headless_editor editor = {};
        auto &camera = editor.context().camera();
        bool twoD = false;
        SUBCASE("snap X and Y in 2D") {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
            twoD = true;
        }
        SUBCASE("snap X and Z on the ground in 3D") {
            place_level_camera(editor);
            camera.set_look_at(math::vec3(0.0f, 4.0f, 10.0f), math::vec3(0.0f, 4.0f, 0.0f));
        }
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        // The 3D ray crosses the orbit plane at (1.2, 1.5, 0), then the ground near (1.92, 0, -6).
        // Both points are well off the grid even after rounding the pointer to a whole pixel.
        const auto offset = math::vec2(1.2f, twoD ? 1.6f : 2.5f);
        const auto point = glm::round(centre + offset / camera.world_units_per_pixel(panel.rect_size().y));
        const auto expected = twoD ? math::vec3(2.0f, -2.0f, camera.target().z) : math::vec3(2.5f, 0.0f, -5.0f);
        const usize roots = editor.scene().roots().size();
        scope.set_mouse(point, false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        panel.gizmo().set_snap(true, twoD ? 2.0f : 2.5f, 15.0f, 0.1f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        panel.gizmo().set_snap(false, 1.0f, 15.0f, 0.1f);
        draw();
        REQUIRE(has_recorded("create_empty"));
        click(editor, panel, scope, "create_empty");
        REQUIRE(editor.scene().roots().size() == roots + 1);
        const auto root = editor.scene().roots().back().entity;
        CHECK(editor.context().selection().contains(root));
        const auto pose = editor.scene().local_transform_of(root);
        REQUIRE(pose.has_value());
        CHECK(glm::length(pose->position - expected) < 1.0e-3f);
    }

    TEST_CASE("regression - #437 a drag or cancelled right press never picks or opens a menu") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        const auto away = centre + math::vec2(50.0f, 0.0f);
        scope.set_mouse(centre, false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        SUBCASE("drag and return") {
            const auto target = editor.context().camera().target();
            scope.set_mouse(away, false);
            draw();
            CHECK(glm::length(editor.context().camera().target() - target) > 1.0e-3f);
            scope.set_mouse(centre, false);
            draw();
        }
        SUBCASE("move and release together") {
            scope.set_mouse(away, false);
        }
        SUBCASE("hidden tab") {
            hidden_frame(editor, panel, scope);
            draw();
        }
        SUBCASE("application lost focus") {
            io.AddFocusEvent(false);
            draw();
        }
        SUBCASE("scene replaced") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        }
        SUBCASE("Play changed") {
            (void) editor.ok("play.start");
        }
        SUBCASE("Escape during the press") {
            io.AddKeyEvent(ImGuiKey_Escape, true);
            draw();
            io.AddKeyEvent(ImGuiKey_Escape, false);
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        CHECK(panel.pick_count() == 0);
        CHECK_FALSE(has_recorded("create_empty"));
        CHECK_FALSE(has_recorded("duplicate"));
    }

    TEST_CASE("regression - #437 a right press of the 2D view ends with its scene, its editing, and Escape") {
        // No flight starts there, so nothing else would drop the press.
        editor_test::headless_editor editor = {};
        editor.context().set_view_mode(editor_context::view_mode::TWO_D);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        REQUIRE_FALSE(editor.context().scene_flying());
        bool opens = false;
        SUBCASE("held still") {
            opens = true;
        }
        SUBCASE("scene replaced") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        }
        SUBCASE("Play started") {
            (void) editor.ok("play.start");
        }
        SUBCASE("Escape during the press") {
            io.AddKeyEvent(ImGuiKey_Escape, true);
            draw();
            io.AddKeyEvent(ImGuiKey_Escape, false);
        }
        REQUIRE(editor.context().current_view_mode() == editor_context::view_mode::TWO_D);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        CHECK(has_recorded("create_empty") == opens);
    }

    TEST_CASE("viewport_panel - no flight starts while the game holds the cursor") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().window);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        bool flies = true;
        SUBCASE("the editor's") {}
        SUBCASE("the game's") {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
            flies = false;
        }
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        CHECK(editor.context().scene_flying() == flies);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
    }

    TEST_CASE("viewport_panel - a Scene right press takes a live text field into a flight or menu") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &context = editor.context();
        ImGuiIO &io = ImGui::GetIO();
        std::array<char, 32> name = {};
        const auto draw = [&](bool edit = false) {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(context);
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f));
                ImGui::Begin("Inspector");
                if (edit) {
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::InputText("Name", name.data(), name.size());
                ImGui::End();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f));
                panel.draw(context);
            }
            scope.end_frame();
        };
        // Let both windows appear before asking the field for the keyboard.
        draw();
        draw(true);
        draw();
        draw();
        io.AddInputCharactersUTF8("A");
        draw();
        REQUIRE(name[0] == 'A');
        const auto down = glm::floor(picture_of(panel).centre());
        scope.set_mouse(down, false);
        draw();
        REQUIRE(io.WantTextInput);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        REQUIRE(context.scene_flying());
        draw();
        REQUIRE(context.scene_flying());
        SUBCASE("turn") {
            const auto forward = context.camera().forward();
            scope.set_mouse(down + math::vec2(50.0f, 20.0f), false);
            draw();
            CHECK(context.camera().forward() != forward);
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
            CHECK_FALSE(has_recorded("create_empty"));
            const auto returned = kit::mouse_position();
            REQUIRE(returned.has_value());
            CONJURE_CHECK_APPROX(*returned, down);
        }
        SUBCASE("click") {
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
            CHECK(has_recorded("create_empty"));
        }
        CHECK_FALSE(context.scene_flying());
        CHECK_FALSE(io.WantTextInput);
    }

    TEST_CASE("viewport_panel - a flight over an idle handle holds the surface from the press") {
        editor_test::headless_editor editor = {};
        const auto guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        draw();
        REQUIRE(panel.gizmo().is_over());
        REQUIRE_FALSE(has_recorded(viewport_panel::SURFACE_KEY));
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        REQUIRE(has_recorded(viewport_panel::SURFACE_KEY));
        REQUIRE(editor.context().scene_flying());
        const auto owner = ImGui::GetActiveID();
        REQUIRE(owner != 0);
        scope.set_mouse(math::vec2(900.0f, 400.0f), false);
        draw();
        CHECK(ImGui::GetActiveID() == owner);
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        CHECK_FALSE(editor.context().scene_flying());
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("viewport_panel - flying forward twenty metres keeps 2D sprites and placement at zero") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        auto &camera = editor.context().camera();
        camera.fly({.axes = math::vec3(0.0f, 0.0f, 1.0f), .seconds = 0.1f, .speed = 200.0f});
        REQUIRE(camera.target().z == doctest::Approx(-20.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        click(editor, panel, scope, viewport_panel::TWO_D_KEY);
        draw();
        REQUIRE(editor.context().current_view_mode() == editor_context::view_mode::TWO_D);
        const auto clip = camera.projection_matrix(editor.context().viewport_aspect()) *
          camera.view_matrix() * math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        CHECK(clip.z > 0.0f);
        CHECK(clip.z < clip.w);
        const auto point = picture_of(panel).centre() + math::vec2(panel.rect_size().x * 0.3f, 0.0f);
        scope.set_mouse(point, false);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        REQUIRE(has_recorded("create_empty"));
        const auto roots = editor.scene().roots().size();
        click(editor, panel, scope, "create_empty");
        REQUIRE(editor.scene().roots().size() == roots + 1);
        const auto pose = editor.scene().local_transform_of(editor.scene().roots().back().entity);
        REQUIRE(pose.has_value());
        CHECK(pose->position.z == doctest::Approx(0.0f));
    }

    TEST_CASE("viewport_panel - flying claims only fresh keys, moves without turning and returns the pointer") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &camera = editor.context().camera();
        auto &window = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().window->as_null());
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const math::vec2 down = glm::floor(picture_of(panel).centre());
        scope.set_mouse(down, false);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiKey_W, true);
        draw();
        panel.gizmo().set_operation(gizmo_operation::SELECT);
        const auto eye = camera.position();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        draw();
        CHECK(camera.position() == eye);
        CHECK(window.current_cursor_mode() == platform::cursor_mode::NORMAL);
        io.AddKeyEvent(ImGuiKey_W, false);
        draw();
        io.AddKeyEvent(ImGuiKey_W, true);
        draw();
        draw();
        CHECK(camera.position().z == doctest::Approx(eye.z - 10.0f / 60.0f));
        CHECK(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        io.AddKeyEvent(ImGuiKey_W, false);
        io.AddKeyEvent(ImGuiKey_E, true);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        draw();
        CHECK(camera.position().y == doctest::Approx(eye.y + 15.0f / 60.0f));
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiKey_E, false);
        io.AddKeyEvent(ImGuiKey_Q, true);
        draw();
        CHECK(camera.position().y == doctest::Approx(eye.y + 10.0f / 60.0f));
        const auto stopped = camera.position();
        const auto control = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        for (const auto modifier : {control, ImGuiMod_Alt}) {
            io.AddKeyEvent(modifier, true);
            draw();
            CHECK(camera.position() == stopped);
            io.AddKeyEvent(modifier, false);
        }
        CHECK(panel.gizmo().operation() == gizmo_operation::SELECT);
        io.AddKeyEvent(ImGuiKey_Q, false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        CHECK(window.current_cursor_mode() == platform::cursor_mode::NORMAL);
        CONJURE_CHECK_APPROX(window.cursor_position(), down);
        CHECK_FALSE(has_recorded("create_empty"));
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("viewport_panel - a cancelled flight releases its own capture and cannot resume on a held key") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        auto &window = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().window->as_null());
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddKeyEvent(ImGuiKey_D, true);
        draw();
        REQUIRE(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        SUBCASE("escape") {
            io.AddKeyEvent(ImGuiKey_Escape, true);
        }
        SUBCASE("focus lost") {
            window.simulate_focus(false);
            io.AddFocusEvent(false);
        }
        SUBCASE("tab hidden") {
            hidden_frame(editor, panel, scope);
        }
        SUBCASE("panel closed") {
            panel.set_open(false);
            panel.update(editor.context());
            panel.set_open(true);
        }
        SUBCASE("scene changed") {
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        }
        SUBCASE("play starts") {
            (void) editor.ok("play.start");
        }
        SUBCASE("2D") {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        }
        const auto stopped = editor.context().camera().position();
        draw();
        draw();
        CHECK(editor.context().camera().position() == stopped);
        CHECK(window.current_cursor_mode() == platform::cursor_mode::NORMAL);
        if (!window.is_focused()) {
            CHECK(window.cursor_position() != picture_of(panel).centre());
        }
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        CHECK(panel.pick_count() == 0);
        CHECK_FALSE(has_recorded("create_empty"));
    }

    TEST_CASE("viewport_panel - Alt and right keeps orbit after Alt release without flight or menu") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        scope.set_mouse(centre, false);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Alt, true);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        CHECK_FALSE(editor.context().scene_flying());
        io.AddKeyEvent(ImGuiMod_Alt, false);
        draw();
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw();
        const auto &camera = editor.context().camera();
        CHECK(camera.position().x < -0.1f);
        CHECK(camera.target() == math::vec3(0.0f));
        CHECK_FALSE(editor.context().scene_flying());
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        CHECK_FALSE(has_recorded("create_empty"));

        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        REQUIRE(editor.context().scene_flying());
        io.AddKeyEvent(ImGuiMod_Alt, true);
        draw();
        CHECK(editor.context().scene_flying());
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        io.AddKeyEvent(ImGuiMod_Alt, false);
        draw();
    }

    TEST_CASE("viewport_panel - view.focus supplies the orbit pivot until the scene changes") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        place_level_camera(editor);
        (void) editor.ok("view.focus");
        auto &camera = editor.context().camera();
        const auto target = camera.target();
        camera.pan({0.05f, 0.0f});
        REQUIRE(camera.orbit_pivot(1.0f) == target);
        (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        CHECK(camera.orbit_pivot(1.0f) == camera.target());
    }

    TEST_CASE("viewport_panel - Alt and left on a Scale handle scales, and orbits beside it (#553)") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        const auto guid = editor.create_entity("Pivot");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        panel.gizmo().set_operation(gizmo_operation::SCALE);
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&](const math::vec2 &mouse, bool down) {
            scope.set_mouse(mouse, down);
            draw_pinned(editor, panel, scope);
        };
        draw({}, false);
        math::vec2 press = picture_of(panel).centre();
        bool scales = true;
        SUBCASE("on the handle") {
        }
        SUBCASE("beside it") {
            press += math::vec2(-120.0f, 60.0f);
            scales = false;
        }
        const auto eye = editor.context().camera().position();
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, true);
        draw(press, false);
        draw(press, false);
        draw(press, true);
        draw(press + math::vec2(20.0f, -20.0f), true);
        CHECK(panel.gizmo().is_dragging() == scales);
        draw(press + math::vec2(20.0f, -20.0f), false);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, false);
        draw(press, false);
        CHECK((editor.context().camera().position() == eye) == scales);
        const auto entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const math::vec3 scale = editor.scene().local_transform_of(entity)->scale;
        CHECK((scale.x > 1.0f) == scales);
        CHECK(scale == math::vec3(scale.x));
    }

    TEST_CASE("viewport_panel - Alt and left orbits about the target even over the selected handle") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        const auto guid = editor.create_entity("Pivot");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        const auto centre = picture_of(panel).centre();
        scope.set_mouse(centre, false);
        draw();
        const auto &camera = editor.context().camera();
        const auto eye = camera.position();
        const auto pivot = camera.target();
        io.AddKeyEvent(ImGuiKey_LeftAlt, true);
        io.AddKeyEvent(ImGuiMod_Alt, true);
        draw();
        REQUIRE(ImGui::GetCurrentContext()->NavWindowingToggleLayer);
        scope.set_mouse(centre, true);
        draw();
        CHECK_FALSE(ImGui::GetCurrentContext()->NavWindowingToggleLayer);
        const auto *focused = ImGui::GetCurrentContext()->NavWindow;
        REQUIRE(focused == ImGui::FindWindowByName(std::string(panel.window_name()).c_str()));
        scope.set_mouse(centre + math::vec2(40.0f, -40.0f), true);
        draw();
        CHECK_FALSE(panel.gizmo().is_dragging());
        scope.set_mouse(centre, false);
        draw();
        io.AddKeyEvent(ImGuiKey_LeftAlt, false);
        io.AddKeyEvent(ImGuiMod_Alt, false);
        draw();
        draw();
        CHECK(ImGui::GetCurrentContext()->NavWindow == focused);
        CHECK(ImGui::GetCurrentContext()->NavLayer == ImGuiNavLayer_Main);
        CHECK(camera.position().x < eye.x - 0.1f);
        CHECK(camera.position().y < eye.y - 0.1f);
        CHECK(camera.target() == pivot);
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("regression - #489 Speed shares its value with flight, the wheel, and the project file") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        constexpr auto FIELD = "##fly.speed";
        CHECK(recorded_text(FIELD) == "5 m/s");
        ImGui::ActivateItemByID(recorded(FIELD).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw();
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddInputCharactersUTF8("10");
        draw();
        io.AddKeyEvent(ImGuiKey_Enter, true);
        draw();
        io.AddKeyEvent(ImGuiKey_Enter, false);
        draw();
        CHECK(recorded_text(FIELD) == "10 m/s");
        viewport_panel reopened = {};
        const auto again = [&] { draw_pinned(editor, reopened, scope); };
        again();
        again();
        REQUIRE(recorded_text(FIELD) == "10 m/s");
        scope.set_mouse(picture_of(reopened).centre(), false);
        again();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        again();
        io.AddMouseWheelEvent(0.0f, 1.0f);
        again();
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == "12 m/s");
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        again();
        CHECK(recorded_text(FIELD) == "12 m/s");
        viewport_panel saved = {};
        draw_pinned(editor, saved, scope);
        draw_pinned(editor, saved, scope);
        CHECK(recorded_text(FIELD) == "12 m/s");
    }

    TEST_CASE("viewport_panel - two fly wheel steps show 7.2 in the chip and Speed after a narrow flight") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto narrow = [&] { draw_at(editor, panel, scope, math::vec2(338.0f, 600.0f)); };
        narrow();
        narrow();
        REQUIRE_FALSE(has_recorded("##fly.speed"));
        scope.set_mouse(picture_of(panel).centre(), false);
        narrow();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        narrow();
        io.AddMouseWheelEvent(0.0f, 1.0f);
        narrow();
        io.AddMouseWheelEvent(0.0f, 1.0f);
        narrow();
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == "7.2 m/s");
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        narrow();
        draw_pinned(editor, panel, scope);
        CHECK(recorded_text("##fly.speed") == "7.2 m/s");
        viewport_panel reopened = {};
        draw_pinned(editor, reopened, scope);
        draw_pinned(editor, reopened, scope);
        CHECK(recorded_text("##fly.speed") == "7.2 m/s");
    }

    TEST_CASE("viewport_panel - the wheel changes only flight speed and reopening the project keeps it") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        const auto eye = editor.context().camera().position();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddMouseWheelEvent(0.0f, 1.0f);
        draw();
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == "6 m/s");
        CHECK(editor.context().camera().position() == eye);
        const auto file = editor.project_directory() / ".conjure" / "editor_camera.json";
        CHECK_FALSE(std::filesystem::exists(file));
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        REQUIRE(std::filesystem::exists(file));
        CHECK(panel.pick_count() == 0);
        for (int index = 0; index < 65; ++index) {
            draw();
        }
        CHECK_FALSE(has_recorded(viewport_panel::CURSOR_KEY));
        const auto original = editor.project_directory();
        const auto other = original / "second";
        editor_test::write_project(other, "second");
        for (const auto &root : {other, original}) {
            editor.trust_project(root);
            (void) editor.ok("project.open", core::json::object({{"path", root.generic_string()}, {"discard", true}}));
            editor.pump(1);
        }
        viewport_panel reopened = {};
        draw_pinned(editor, reopened, scope);
        draw_pinned(editor, reopened, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, reopened, scope);
        io.AddMouseWheelEvent(0.0f, -1.0f);
        draw_pinned(editor, reopened, scope);
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == "5 m/s");
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw_pinned(editor, reopened, scope);
    }

    TEST_CASE("viewport_panel - switching projects during a speed change never saves through the new mount") {
        editor_test::headless_editor editor = {};
        const auto other = editor.project_directory() / "second";
        editor_test::write_project(other, "second");
        editor.trust_project(other);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        ImGuiIO &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddMouseWheelEvent(0.0f, 2.0f);
        draw();
        REQUIRE(overlay_text(viewport_panel::CURSOR_KEY) == "7.2 m/s");
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}, {"discard", true}}));
        editor.pump(1);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        CHECK_FALSE(std::filesystem::exists(other / ".conjure" / "editor_camera.json"));
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddMouseWheelEvent(0.0f, 1.0f);
        draw();
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == "6 m/s");
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
    }

    TEST_CASE("viewport_panel - a cursor mode handoff during flight leaves Game the pointer and position") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &context = editor.context();
        auto &window = CONJURE_REQUIRE_NOT_NULL(context.engine_context().window->as_null());
        (void) editor.ok("play.start");
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(glm::floor(picture_of(panel).centre()), false);
        draw();
        auto &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        REQUIRE(context.scene_flying());
        REQUIRE(window.current_cursor_mode() == platform::cursor_mode::NORMAL);

        auto foreign = platform::cursor_mode::CAPTURED;
        bool released = false;
        SUBCASE("Game captures before the first motion") {
            io.AddKeyEvent(ImGuiKey_W, true);
        }
        SUBCASE("Game locks on a stationary release") {
            foreign = platform::cursor_mode::DISABLED;
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            released = true;
        }
        SUBCASE("Scene loses its lock while moving") {
            io.AddKeyEvent(ImGuiKey_W, true);
            draw();
            REQUIRE(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
            foreign = platform::cursor_mode::NORMAL;
        }
        SUBCASE("Game takes capture from a moving Scene") {
            io.AddKeyEvent(ImGuiKey_W, true);
            draw();
            REQUIRE(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        }
        const auto eye = context.camera().position();
        const auto target = context.camera().target();
        const math::vec2 cursor(19.0f, 23.0f);
        CONJURE_REQUIRE_OK(window.set_cursor_mode(foreign));
        window.set_cursor_position(cursor);
        draw();
        CHECK_FALSE(context.scene_flying());
        if (!released) {
            draw();
            io.AddKeyEvent(ImGuiKey_W, false);
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        }
        draw();
        draw();
        CHECK_FALSE(context.scene_flying());
        CHECK(context.camera().position() == eye);
        CHECK(context.camera().target() == target);
        CHECK(window.current_cursor_mode() == foreign);
        CHECK(window.cursor_position() == cursor);
        CHECK_FALSE(has_recorded("create_empty"));
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("viewport_panel - repeated Normal requests leave the flight lock until Game frees its own lock") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &context = editor.context();
        auto &window = CONJURE_REQUIRE_NOT_NULL(context.engine_context().window);
        auto &app = context.engine();
        (void) editor.ok("play.start");
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        auto &io = ImGui::GetIO();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        io.AddKeyEvent(ImGuiKey_W, true);
        draw();
        REQUIRE(context.scene_flying());
        REQUIRE(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        for (int frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::NORMAL));
            draw();
            CHECK(context.scene_flying());
            CHECK(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        }
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::DISABLED));
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::NORMAL));
        draw();
        CHECK_FALSE(context.scene_flying());
        CHECK(window.current_cursor_mode() == platform::cursor_mode::NORMAL);
        io.AddKeyEvent(ImGuiKey_W, false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
    }

    TEST_CASE("viewport_panel - flight respects Game capture and cancels across pause and resume") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &context = editor.context();
        auto &window = CONJURE_REQUIRE_NOT_NULL(context.engine_context().window);
        (void) editor.ok("play.start");
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        auto &io = ImGui::GetIO();
        const auto move = [&](bool down) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Right, down);
            draw();
            io.AddKeyEvent(ImGuiKey_S, down);
            draw();
        };
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
        const auto eye = context.camera().position();
        move(true);
        move(false);
        CHECK(context.camera().position() == eye);
        CHECK(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
        for (const auto command : {"play.pause", "play.resume"}) {
            const auto before = context.camera().position();
            move(true);
            CHECK(context.camera().position() != before);
            REQUIRE(context.scene_flying());
            (void) editor.ok(command);
            draw();
            CHECK_FALSE(context.scene_flying());
            CHECK(window.current_cursor_mode() == platform::cursor_mode::NORMAL);
            move(false);
        }
    }

    TEST_CASE("regression - F518 viewport_panel a right drag keeps turning after the cursor leaves the panel") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        ImGuiIO &io = ImGui::GetIO();
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        // Off the panel (and off the display) with the right button still held: the drag goes on.
        const math::vec3 before = editor.context().camera().target();
        scope.set_mouse(math::vec2(900.0f, centre.y), false);
        draw_pinned(editor, panel, scope);
        const math::vec3 after = editor.context().camera().target();
        CHECK(glm::length(after - before) > 1.0e-3f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw_pinned(editor, panel, scope);
        // Released outside: further movement there no longer moves the camera.
        const math::vec3 released = editor.context().camera().target();
        scope.set_mouse(math::vec2(950.0f, centre.y + 30.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK(glm::length(editor.context().camera().target() - released) < 1.0e-6f);
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("viewport_panel - a middle drag pans, the wheel zooms, a right drag pans in 2D instead of orbiting") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        ImGuiIO &io = ImGui::GetIO();
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
        // Middle: the camera and its target move together (a pan keeps the view's direction).
        const math::vec3 offset = editor.context().camera().target() - editor.context().camera().position();
        const math::vec3 target = editor.context().camera().target();
        io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(30.0f, 20.0f), false);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
        draw_pinned(editor, panel, scope);
        CHECK(glm::length(editor.context().camera().target() - target) > 1.0e-3f);
        const math::vec3 after = editor.context().camera().target() - editor.context().camera().position();
        CHECK(glm::length(after - offset) < 1.0e-4f);
        // The wheel brings the camera nearer its target.
        const f32 distance = glm::length(after);
        io.AddMouseWheelEvent(0.0f, 2.0f);
        draw_pinned(editor, panel, scope);
        const f32 zoomed = glm::length(editor.context().camera().target() - editor.context().camera().position());
        CHECK(zoomed == doctest::Approx(distance * 0.81f).epsilon(1.0e-4));
        // In 2D the right button pans: the camera keeps looking down -z.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        draw_pinned(editor, panel, scope);
        const math::vec3 flatTarget = editor.context().camera().target();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(-40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().camera().target().x > flatTarget.x);
        CHECK(editor.context().camera().forward().z == doctest::Approx(-1.0f));
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("regression - viewport_panel a vertical right drag in 3D tilts the view the way the mouse moves") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const editor_camera &camera = editor.context().camera();
        const math::vec3 eye = camera.position();
        const f32 distance = glm::length(camera.position() - camera.target());
        const f32 forwardHeightBefore = camera.forward().y;
        const f32 heightBefore = camera.position().y - camera.target().y;
        SUBCASE("dragging up looks up: the eye stays still") {
            right_drag_from_centre(editor, panel, scope, math::vec2(0.0f, -40.0f));
            CHECK(camera.forward().y > forwardHeightBefore + 0.01f);
            CHECK(camera.position().y - camera.target().y < heightBefore - 0.1f);
        }
        SUBCASE("dragging down looks down: the eye stays still") {
            right_drag_from_centre(editor, panel, scope, math::vec2(0.0f, 40.0f));
            CHECK(camera.forward().y < forwardHeightBefore - 0.01f);
            CHECK(camera.position().y - camera.target().y > heightBefore + 0.1f);
        }
        // A vertical drag only tilts: the view turns to neither side and the camera keeps its position and distance.
        CHECK(std::abs(camera.forward().x) < 1.0e-4f);
        CONJURE_CHECK_APPROX(camera.position(), eye);
        CHECK(glm::length(camera.position() - camera.target()) == doctest::Approx(distance));
    }

    TEST_CASE("viewport_panel - a horizontal right drag in 3D turns the view the way the mouse moves") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const editor_camera &camera = editor.context().camera();
        const math::vec3 eye = camera.position();
        const f32 distance = glm::length(camera.position() - camera.target());
        const f32 forwardSideBefore = camera.forward().x;
        const f32 sideBefore = camera.position().x - camera.target().x;
        SUBCASE("dragging right looks right: the eye stays still") {
            right_drag_from_centre(editor, panel, scope, math::vec2(40.0f, 0.0f));
            CHECK(camera.forward().x > forwardSideBefore + 0.01f);
            CHECK(camera.position().x - camera.target().x < sideBefore - 0.1f);
        }
        SUBCASE("dragging left looks left: the eye stays still") {
            right_drag_from_centre(editor, panel, scope, math::vec2(-40.0f, 0.0f));
            CHECK(camera.forward().x < forwardSideBefore - 0.01f);
            CHECK(camera.position().x - camera.target().x > sideBefore + 0.1f);
        }
        // A horizontal drag only turns: the view stays level and the camera keeps its position and distance.
        CHECK(std::abs(camera.forward().y) < 1.0e-4f);
        CONJURE_CHECK_APPROX(camera.position(), eye);
        CHECK(glm::length(camera.position() - camera.target()) == doctest::Approx(distance));
    }

    TEST_CASE("regression - F514 viewport_panel reports its aspect to the context") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const f32 expected = panel.rect_size().x / panel.rect_size().y;
        CHECK(editor.context().viewport_aspect() == doctest::Approx(expected));
        CHECK(editor.context().viewport_aspect() != doctest::Approx(editor_context::DEFAULT_VIEWPORT_ASPECT));
    }

    TEST_CASE("viewport_panel - the options strip puts Speed after Shaded and Info last") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::rect strip = recorded(viewport_panel::STRIP_KEY).bounds;
        constexpr auto FIELD = "##fly.speed";
        const std::array<std::string_view, 10> order = {
            viewport_panel::TWO_D_KEY,
            viewport_panel::ORTHOGRAPHIC_KEY,
            viewport_panel::SHADED_KEY,
            FIELD,
            viewport_panel::GRID_KEY,
            viewport_panel::BOUNDS_KEY,
            viewport_panel::PHYSICS_KEY,
            viewport_panel::ICONS_KEY,
            viewport_panel::GIZMOS_KEY,
            viewport_panel::INFO_KEY,
        };
        // Left to right in the mockup's order, inside the strip, centred on it; 2D first after the 8 px padding.
        f32 previous = strip.min.x;
        for (const std::string_view key : order) {
            CAPTURE(key);
            const kit::record_item &item = recorded(key);
            const kit::rect area = item.bounds;
            CHECK(area.min.x >= previous);
            CHECK(area.min.y >= strip.min.y);
            CHECK(area.max.y <= strip.max.y);
            CHECK(area.centre().y == doctest::Approx(strip.centre().y).epsilon(0.02));
            CHECK(area.height() == (key == FIELD ? 22.0f : 24.0f));
            const kit::widget_kind expected = key == viewport_panel::SHADED_KEY ? kit::widget_kind::BUTTON :
              key == FIELD ? kit::widget_kind::NUMBER_FIELD :
                                                 kit::widget_kind::TOGGLE;
            CHECK(item.kind == expected);
            if (key == FIELD) {
                CHECK(area.width() == 62.0f);
            } else if (key != viewport_panel::SHADED_KEY) {
                CHECK(area.width() == 24.0f);
            }
            previous = area.max.x;
        }
        CHECK(recorded(viewport_panel::TWO_D_KEY).bounds.min.x == strip.min.x + 8.0f);
        CHECK(recorded(viewport_panel::INFO_KEY).bounds.max.x == doctest::Approx(strip.max.x - 8.0f));
        // editor UX round 2, item 7: the recorded texts are the controls' accessible names, never drawn.
        CHECK(recorded_text(viewport_panel::TWO_D_KEY) == "3D");
        CHECK(recorded_text(viewport_panel::ORTHOGRAPHIC_KEY) == "Orthographic");
        CHECK(recorded_text(viewport_panel::SHADED_KEY) == "Shading: Lit");
        CHECK(recorded_text(viewport_panel::GRID_KEY) == "Grid");
        CHECK(recorded_text(viewport_panel::BOUNDS_KEY) == "Bounds");
        CHECK(recorded_text(viewport_panel::PHYSICS_KEY) == "Physics");
        CHECK(recorded_text(viewport_panel::ICONS_KEY) == "Icons");
        CHECK(recorded_text(viewport_panel::GIZMOS_KEY) == "Gizmos");
        CHECK(recorded_text(viewport_panel::INFO_KEY) == "Info");
        CHECK_FALSE(has_recorded("focus"));
        CHECK(recorded_text("fly.icon") == "Fly Speed");
        CHECK(recorded("fly.icon").bounds.max.x < recorded(FIELD).bounds.min.x);
        CHECK(recorded(viewport_panel::GRID_KEY).bounds.min.x - recorded(FIELD).bounds.max.x == 20.0f);
        CHECK(viewport_panel::INFO_KEY == "info");
        const f32 spacer = recorded("fly.icon").bounds.min.x - recorded(viewport_panel::SHADED_KEY).bounds.max.x;
        CHECK(spacer > 100.0f);
        // Gizmos on by default, lit as Grid is (also on by default); Info off by default (item 8), clear.
        CHECK(recorded(viewport_panel::GIZMOS_KEY).fill == recorded(viewport_panel::GRID_KEY).fill);
        CHECK(recorded(viewport_panel::INFO_KEY).fill != recorded(viewport_panel::GRID_KEY).fill);
        CHECK(editor.context().debug_draw().gizmos);
        CHECK_FALSE(editor.context().debug_draw().info);
    }

    TEST_CASE("viewport_panel - narrowing drops the fly icon then its field before crowding any button") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1000.0f, 600.0f));
        editor_test::ui_kit uiKit;
        constexpr auto FIELD = "##fly.speed";
        constexpr std::array<std::string_view, 9> buttons = {
            viewport_panel::TWO_D_KEY, viewport_panel::ORTHOGRAPHIC_KEY, viewport_panel::SHADED_KEY,
            viewport_panel::GRID_KEY, viewport_panel::BOUNDS_KEY, viewport_panel::PHYSICS_KEY,
            viewport_panel::ICONS_KEY, viewport_panel::GIZMOS_KEY, viewport_panel::INFO_KEY,
        };
        for (const f32 scale : {1.0f, 1.5f}) {
            uiKit.kit().apply_theme(editor.context().themes().active(), scale);
            const auto at = [&](f32 width) {
                CAPTURE(width);
                CAPTURE(scale);
                draw_at(editor, panel, scope, math::vec2(width, 600.0f));
                const auto strip = recorded(viewport_panel::STRIP_KEY).bounds;
                f32 right = strip.min.x;
                for (const auto key : buttons) {
                    CAPTURE(key);
                    const auto box = recorded(key).bounds;
                    CHECK(box.width() > 0.0f);
                    CHECK(box.min.x >= right);
                    CHECK(box.max.x <= strip.max.x);
                    right = box.max.x;
                }
                if (has_recorded(FIELD)) {
                    const auto field = recorded(FIELD).bounds;
                    CHECK(field.min.x >= recorded(viewport_panel::SHADED_KEY).bounds.max.x);
                    CHECK(field.max.x <= recorded(viewport_panel::GRID_KEY).bounds.min.x);
                }
            };
            at(1000.0f);
            REQUIRE(has_recorded("fly.icon"));
            // Remove the unused middle space and the icon's width, keeping the field and its gaps.
            const f32 slack = recorded("fly.icon").bounds.min.x - recorded(viewport_panel::SHADED_KEY).bounds.max.x;
            const f32 icon = recorded("fly.icon").bounds.width();
            at(1000.0f - slack - icon + 12.0f * scale);
            CHECK_FALSE(has_recorded("fly.icon"));
            CHECK(has_recorded(FIELD));
            for (const f32 width : {338.0f * scale, 260.0f}) {
                at(width);
                CHECK_FALSE(has_recorded("fly.icon"));
                CHECK_FALSE(has_recorded(FIELD));
            }
            at(1000.0f);
            CHECK(has_recorded(FIELD));
            CHECK(has_recorded("fly.icon"));
        }
    }

    TEST_CASE("viewport_panel - every options-strip icon shows its name in a tooltip") {
        // editor UX round 2, item 7: icons instead of text; each control's tooltip is its name, with its key where it
        // has one.
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        struct strip_control {
            std::string_view key;
            std::string_view icon;
            std::string_view tooltip;
        };
        const std::array<strip_control, 9> controls = {{
            {viewport_panel::ORTHOGRAPHIC_KEY, "view.orthographic", "Orthographic"},
            {viewport_panel::SHADED_KEY, "view.shading", "Shading: Lit"},
            {
                "fly.icon",
                "view.fly_speed",
                "Sets the flying speed of the viewport camera. To fly, hold the right mouse button and move with WASD. "
                "You can set this value by scrolling the mouse wheel during flight.",
            },
            {viewport_panel::GRID_KEY, "view.grid", "Grid"},
            {viewport_panel::BOUNDS_KEY, "view.bounds", "Bounds"},
            {viewport_panel::PHYSICS_KEY, "view.physics", "Physics"},
            {viewport_panel::ICONS_KEY, "view.icons", "Icons"},
            {viewport_panel::GIZMOS_KEY, "view.gizmos", "Gizmos"},
            {viewport_panel::INFO_KEY, "view.info", "Info"},
        }};
        const kit::rect strip = recorded(viewport_panel::STRIP_KEY).bounds;
        // An icon's mesh at a size (the strip's, metric ICON, unless said), drawn alone into a draw list of its own (in
        // body text: the house icons paint in the caller's colour alone, so the mesh is the same in any).
        const auto icon_mesh = [&uiKit](std::string_view icon, kit::metric size = kit::metric::ICON) {
            ImDrawList scratch(ImGui::GetDrawListSharedData());
            scratch._ResetForNewFrame();
            scratch.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(4096.0f, 4096.0f));
            const kit::painter paint(scratch, uiKit.kit());
            const f32 pixels = icon == "view.fly_speed" ? 16.0f * 16.0f / 14.0f : paint.tokens().px(size);
            paint.icon(icon, math::vec2(100.0f), pixels, kit::colour_token::BODY_TEXT);
            return std::pair<usize, kit::rect>(
              kit_test::count_vertices(scratch, token(kit::colour_token::BODY_TEXT)),
              kit_test::vertex_bounds(scratch, token(kit::colour_token::BODY_TEXT))
            );
        };
        const testing::log_capture logs;
        for (const strip_control &control : controls) {
            CAPTURE(control.key);
            draw_pinned(editor, panel, scope);
            const kit::record_item &item = recorded(control.key);
            const kit::rect area = item.bounds;
            // Its icon, in the control's content colour: the same mesh as that icon drawn alone (Shaded's with its
            // dropdown chevron after it), so the right icon shows and no crossed box stands in for a missing one.
            REQUIRE(kit::current()->icons().contains(control.icon));
            const theme_colour &content = token(item.text);
            const std::pair<usize, kit::rect> expected = icon_mesh(control.icon);
            REQUIRE(expected.first > 0);
            if (control.key == viewport_panel::SHADED_KEY) {
                // Its icon and the dropdown's chevron (a closed one, metric ICON_TINY) and nothing else: no text
                // naming the mode beside them.
                const usize chevron = icon_mesh("chevron.down", kit::metric::ICON_TINY).first;
                REQUIRE(chevron > 0);
                CHECK(vertices_in(panel, content, area) == expected.first + chevron);
            } else {
                CHECK(vertices_in(panel, content, area) == expected.first);
                const kit::rect drawn = bounds_in(panel, content, area);
                CHECK(drawn.width() == doctest::Approx(expected.second.width()).epsilon(0.001));
                CHECK(drawn.height() == doctest::Approx(expected.second.height()).epsilon(0.001));
            }
            // The pointer resting on it brings its tooltip; away from it, the tooltip goes.
            scope.set_mouse(area.centre(), false);
            draw_pinned(editor, panel, scope);
            CHECK(find_text(kit::widget_kind::LABEL, control.tooltip) == nullptr);
            for (i32 frame = 0; frame < 40; ++frame) {
                draw_pinned(editor, panel, scope);
            }
            CHECK(find_text(kit::widget_kind::LABEL, control.tooltip) != nullptr);
            scope.set_mouse(math::vec2(400.0f, 400.0f), false);
            draw_pinned(editor, panel, scope);
            CHECK(find_text(kit::widget_kind::LABEL, control.tooltip) == nullptr);
        }
        // No stray kit::label lies in the strip. This guards only against a separate label call: a button's or a
        // toggle's own text is recorded on its BUTTON or TOGGLE item, so the mesh checks above are what show that no
        // control draws text beside its icon.
        for (const kit::record_item &item : record().items()) {
            const bool inStrip = item.bounds.min.y >= strip.min.y && item.bounds.max.y <= strip.max.y;
            CAPTURE(record().text_of(item));
            CHECK_FALSE((item.kind == kit::widget_kind::LABEL && inStrip));
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        // In 2D Orthographic is disabled, always on: its tooltip says so.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        draw_pinned(editor, panel, scope);
        REQUIRE(recorded(viewport_panel::ORTHOGRAPHIC_KEY).has(kit::item_state_flags::DISABLED));
        scope.set_mouse(recorded(viewport_panel::ORTHOGRAPHIC_KEY).bounds.centre(), false);
        for (i32 frame = 0; frame < 41; ++frame) {
            draw_pinned(editor, panel, scope);
        }
        CHECK(find_text(kit::widget_kind::LABEL, "Orthographic (always on in 2D)") != nullptr);
    }

    TEST_CASE("viewport_panel - an on strip toggle takes the accent, an off one is clear") {
        // editor UX round 2, item 7: the flags are icon toggles in the accent tone: on, its soft fill and its text
        // colour on the icon; off, a ghost (clear at rest) with the icon in body text.
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::tone_colours accent = kit::colours_of(kit::tone::ACCENT);
        const auto check_on = [&](std::string_view key, bool on) {
            CAPTURE(key);
            CAPTURE(on);
            const kit::record_item &item = recorded(key);
            CHECK(item.kind == kit::widget_kind::TOGGLE);
            CHECK(item.fill == (on ? accent.fill : kit::colour_token::CLEAR));
            CHECK(item.text == (on ? accent.text : kit::colour_token::BODY_TEXT));
        };
        // The defaults: Grid, Icons and Gizmos on, Bounds, Physics and Info off; 3D, perspective.
        check_on(viewport_panel::TWO_D_KEY, false);
        check_on(viewport_panel::ORTHOGRAPHIC_KEY, false);
        check_on(viewport_panel::GRID_KEY, true);
        check_on(viewport_panel::BOUNDS_KEY, false);
        check_on(viewport_panel::PHYSICS_KEY, false);
        check_on(viewport_panel::ICONS_KEY, true);
        check_on(viewport_panel::GIZMOS_KEY, true);
        check_on(viewport_panel::INFO_KEY, false);
        // Every flag turned over (as view.debug_draw sets them): the toggles follow.
        editor_context::debug_draw_flags &flags = editor.context().debug_draw();
        flags.grid = false;
        flags.bounds = true;
        flags.physics = true;
        flags.icons = false;
        flags.gizmos = false;
        flags.info = true;
        draw_pinned(editor, panel, scope);
        check_on(viewport_panel::GRID_KEY, false);
        check_on(viewport_panel::BOUNDS_KEY, true);
        check_on(viewport_panel::PHYSICS_KEY, true);
        check_on(viewport_panel::ICONS_KEY, false);
        check_on(viewport_panel::GIZMOS_KEY, false);
        check_on(viewport_panel::INFO_KEY, true);
        // 2D names the current mode. Only the locked projection reflects its on state.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        draw_pinned(editor, panel, scope);
        check_on(viewport_panel::TWO_D_KEY, false);
        CHECK_FALSE(has_recorded("##fly.speed"));
        CHECK(recorded(viewport_panel::ORTHOGRAPHIC_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(viewport_panel::ORTHOGRAPHIC_KEY).fill != accent.fill);
    }

    TEST_CASE("regression - #435 Shaded changes only the user's exposure preference") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("scene.save");
        auto &context = editor.context();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const usize entries = context.undo().size();
        const auto toggle = [&] {
            click(editor, panel, scope, viewport_panel::SHADED_KEY);
            CHECK(recorded_text("match_exposure") == "Match game exposure");
            click(editor, panel, scope, "match_exposure");
        };
        REQUIRE(context.user_settings().matchGameExposure);
        SUBCASE("save on change and preserve another editor's setting") {
            context.set_keeps_column_widths(true);
            const auto &folder = context.user_config_directory();
            CONJURE_REQUIRE_OK(update_user_settings(folder, [](editor_user_settings &settings) {
                settings.boxSelection = box_selection::ORIGIN;
            }));
            toggle();
            CHECK_FALSE(context.user_settings().matchGameExposure);
            const auto saved = load_user_settings(folder).settings;
            CHECK_FALSE(saved.matchGameExposure);
            CHECK(saved.boxSelection == box_selection::ORIGIN);
            toggle();
            CHECK(load_user_settings(folder).settings.matchGameExposure);
        }
        SUBCASE("a session without persistence") {
            toggle();
            CHECK_FALSE(context.user_settings().matchGameExposure);
            CHECK(load_user_settings(context.user_config_directory()).settings.matchGameExposure);
        }
        SUBCASE("an unreadable settings file leaves a working session switch and one warning") {
            const testing::temp_directory directory = {};
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME), error));
            context.set_user_config_directory(directory.path());
            context.set_keeps_column_widths(true);
            const testing::log_capture logs;
            toggle();
            CHECK_FALSE(context.user_settings().matchGameExposure);
            toggle();
            CHECK(context.user_settings().matchGameExposure);
            CHECK(logs.contains(core::log_level::WARN, "exposure"));
            CHECK(logs.contains(core::log_level::WARN, "Couldn't save the Scene exposure. "));
            CHECK(logs.contains(core::log_level::WARN, "This choice lasts for this session."));
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(std::filesystem::is_directory(directory.file(USER_SETTINGS_FILE_NAME)));
        }
        CHECK(context.current_shading_mode() == editor_context::shading_mode::LIT);
        CHECK_FALSE(context.scene_dirty());
        CHECK(context.undo().size() == entries);
    }

    TEST_CASE("viewport_panel - the Shaded menu sits after Orthographic, shows the mode and its two entries send "
      "view.set_debug_view") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const auto menu_open = [] {
            return has_recorded(viewport_panel::LIT_ITEM) && has_recorded(viewport_panel::AMBIENT_OCCLUSION_ITEM);
        };
        const auto debug_view = [&editor] {
            return std::string(editor.ok("view.debug_view").root()["mode"].as_string());
        };

        // The mockup's small value button with its chevron, right after Orthographic, named after the mode it draws in
        // (the lit scene to begin with), in the control tone; nothing is open and nothing was sent.
        const kit::record_item &shaded = recorded(viewport_panel::SHADED_KEY);
        CHECK(shaded.kind == kit::widget_kind::BUTTON);
        // editor UX round 2, item 7: an icon with its chevron; the mode is its accessible name, never drawn.
        CHECK(recorded_text(viewport_panel::SHADED_KEY) == "Shading: Lit");
        CHECK(shaded.fill == kit::colour_token::CONTROL);
        CHECK(shaded.bounds.min.x >= recorded(viewport_panel::ORTHOGRAPHIC_KEY).bounds.max.x);
        CHECK(shaded.bounds.max.x < recorded(viewport_panel::GRID_KEY).bounds.min.x);
        CHECK_FALSE(shaded.has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(menu_open());
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::LIT);

        // A press opens the menu under it with the two modes, and sends nothing yet.
        click(editor, panel, scope, viewport_panel::SHADED_KEY);
        REQUIRE(menu_open());
        CHECK(recorded(viewport_panel::LIT_ITEM).kind == kit::widget_kind::MENU_ITEM);
        CHECK(recorded(viewport_panel::AMBIENT_OCCLUSION_ITEM).kind == kit::widget_kind::MENU_ITEM);
        CHECK(recorded_text(viewport_panel::LIT_ITEM) == "Lit");
        CHECK(recorded_text(viewport_panel::AMBIENT_OCCLUSION_ITEM) == "Ambient occlusion");
        CHECK(
          recorded(viewport_panel::LIT_ITEM).bounds.min.y >= recorded(viewport_panel::SHADED_KEY).bounds.max.y
        );
        CHECK(
          recorded(viewport_panel::AMBIENT_OCCLUSION_ITEM).bounds.min.y >=
          recorded(viewport_panel::LIT_ITEM).bounds.max.y
        );
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::LIT);

        // Ambient occlusion: view.set_debug_view sets the mode, the menu closes and the button names the mode.
        click(editor, panel, scope, viewport_panel::AMBIENT_OCCLUSION_ITEM);
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
        CHECK(debug_view() == "ambient_occlusion");
        CHECK_FALSE(menu_open());
        // editor UX round 2, item 7: the accessible name follows the mode.
        CHECK(recorded_text(viewport_panel::SHADED_KEY) == "Shading: Ambient occlusion");
        // The 800 px strip holds the button in either mode: once the spacer has the frame's width (it uses the
        // previous frame's total), Shaded still ends before Grid and Focus still ends 8 px in.
        draw_pinned(editor, panel, scope);
        {
            // The owner's review note on item 12: the mode's own icon, view.shading.occlusion, beside the chevron. Its
            // count of vertices in the content colour tells it from view.shading (#350: the two are as tall).
            const auto mesh_of = [&uiKit](std::string_view icon, kit::metric size) {
                ImDrawList scratch(ImGui::GetDrawListSharedData());
                scratch._ResetForNewFrame();
                scratch.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(4096.0f, 4096.0f));
                const kit::painter paint(scratch, uiKit.kit());
                paint.icon(icon, math::vec2(100.0f), paint.tokens().px(size), kit::colour_token::BODY_TEXT);
                return kit_test::count_vertices(scratch, token(kit::colour_token::BODY_TEXT));
            };
            const kit::record_item &button = recorded(viewport_panel::SHADED_KEY);
            const usize occlusion = mesh_of("view.shading.occlusion", kit::metric::ICON);
            const usize lit = mesh_of("view.shading", kit::metric::ICON);
            const usize chevron = mesh_of("chevron.down", kit::metric::ICON_TINY);
            REQUIRE(occlusion != lit);
            CHECK(vertices_in(panel, token(button.text), button.bounds) == occlusion + chevron);
        }
        CHECK(recorded(viewport_panel::SHADED_KEY).bounds.max.x < recorded(viewport_panel::GRID_KEY).bounds.min.x);
        CHECK(
          recorded(viewport_panel::INFO_KEY).bounds.max.x ==
          doctest::Approx(recorded(viewport_panel::STRIP_KEY).bounds.max.x - 8.0f)
        );

        // In 2D the menu stays enabled: the mode applies there too.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(recorded(viewport_panel::SHADED_KEY).has(kit::item_state_flags::DISABLED));

        // Lit again from the menu, and choosing the mode in effect keeps it.
        click(editor, panel, scope, viewport_panel::SHADED_KEY);
        REQUIRE(menu_open());
        click(editor, panel, scope, viewport_panel::LIT_ITEM);
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::LIT);
        CHECK(debug_view() == "lit");
        // editor UX round 2, item 7: the accessible name, not a drawn label.
        CHECK(recorded_text(viewport_panel::SHADED_KEY) == "Shading: Lit");
        click(editor, panel, scope, viewport_panel::SHADED_KEY);
        REQUIRE(menu_open());
        click(editor, panel, scope, viewport_panel::LIT_ITEM);
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::LIT);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("viewport_panel - each overlay click reports one debug command without an Undo step") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        editor.context().events().set_subscriptions(
          editor.client_id(), default_subscriptions() | event_bit(editor_event::COMMAND_EXECUTED)
        );
        const usize before = editor.context().undo().size();
        for (const auto key : {
          viewport_panel::GRID_KEY, viewport_panel::BOUNDS_KEY, viewport_panel::PHYSICS_KEY,
          viewport_panel::ICONS_KEY, viewport_panel::GIZMOS_KEY, viewport_panel::INFO_KEY,
        }) {
            CAPTURE(key);
            editor.clear_events();
            click(editor, panel, scope, key);
            usize commands = 0;
            for (const auto &event : editor.events()) {
                if (event.name == "command.executed" && event.data.root()["cmd"].as_string() == "view.debug_draw") {
                    CHECK(event.data.root()["ok"].as_bool());
                    ++commands;
                }
            }
            CHECK(commands == 1);
            CHECK(editor.context().undo().size() == before);
        }
    }

    TEST_CASE("viewport_panel - the options strip's controls send their commands and show their state") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);

        // The debug-draw flags flip one by one, as view.debug_draw reports them.
        const editor_context::debug_draw_flags before = editor.context().debug_draw();
        // editor UX round 2, item 8: Info flips its flag as the others do.
        const std::array<std::string_view, 6> flagKeys = {
            viewport_panel::GRID_KEY,
            viewport_panel::BOUNDS_KEY,
            viewport_panel::PHYSICS_KEY,
            viewport_panel::ICONS_KEY,
            viewport_panel::GIZMOS_KEY,
            viewport_panel::INFO_KEY,
        };
        for (const std::string_view key : flagKeys) {
            CAPTURE(key);
            click(editor, panel, scope, key);
        }
        CHECK(editor.context().debug_draw().grid != before.grid);
        CHECK(editor.context().debug_draw().bounds != before.bounds);
        CHECK(editor.context().debug_draw().physics != before.physics);
        CHECK(editor.context().debug_draw().icons != before.icons);
        CHECK(editor.context().debug_draw().gizmos != before.gizmos);
        CHECK(editor.context().debug_draw().info != before.info);
        // editor UX round 2, item 7: each toggle shows its flag: Gizmos clear once off, as Grid is, Bounds lit.
        CHECK(recorded(viewport_panel::GIZMOS_KEY).fill == recorded(viewport_panel::GRID_KEY).fill);
        CHECK(recorded(viewport_panel::GIZMOS_KEY).fill != recorded(viewport_panel::BOUNDS_KEY).fill);
        click(editor, panel, scope, viewport_panel::GRID_KEY);
        CHECK(editor.context().debug_draw().grid == before.grid);
        click(editor, panel, scope, viewport_panel::GIZMOS_KEY);
        CHECK(editor.context().debug_draw().gizmos == before.gizmos);
        click(editor, panel, scope, viewport_panel::INFO_KEY);
        CHECK(editor.context().debug_draw().info == before.info);

        // 2D: off in 3D, lit while the view is 2D (view.set_mode), and back.
        CHECK(editor.context().current_view_mode() == editor_context::view_mode::THREE_D);
        // editor UX round 2, item 7: an off toggle is a ghost, clear at rest (the old value button was framed).
        CHECK(recorded(viewport_panel::TWO_D_KEY).fill == kit::colour_token::CLEAR);
        click(editor, panel, scope, viewport_panel::TWO_D_KEY);
        CHECK(editor.context().current_view_mode() == editor_context::view_mode::TWO_D);
        CHECK(editor.context().camera().is_orthographic());
        CHECK(recorded(viewport_panel::TWO_D_KEY).fill == kit::colour_token::CLEAR);
        // The 2D view is always orthographic: the toggle shows it, disabled, and its press does nothing.
        CHECK(recorded(viewport_panel::ORTHOGRAPHIC_KEY).has(kit::item_state_flags::DISABLED));
        click(editor, panel, scope, viewport_panel::ORTHOGRAPHIC_KEY);
        CHECK(editor.context().camera().is_orthographic());
        click(editor, panel, scope, viewport_panel::TWO_D_KEY);
        CHECK(editor.context().current_view_mode() == editor_context::view_mode::THREE_D);
        CHECK_FALSE(editor.context().camera().is_orthographic());

        // Orthographic in 3D: the camera's projection through view.set_camera, lit while on.
        CHECK_FALSE(recorded(viewport_panel::ORTHOGRAPHIC_KEY).has(kit::item_state_flags::DISABLED));
        // editor UX round 2, item 7: off, a ghost toggle, clear at rest.
        CHECK(recorded(viewport_panel::ORTHOGRAPHIC_KEY).fill == kit::colour_token::CLEAR);
        click(editor, panel, scope, viewport_panel::ORTHOGRAPHIC_KEY);
        CHECK(editor.context().camera().is_orthographic());
        CHECK(editor.context().current_view_mode() == editor_context::view_mode::THREE_D);
        CHECK(recorded(viewport_panel::ORTHOGRAPHIC_KEY).fill == kit::colour_token::ACCENT_SOFT);
        click(editor, panel, scope, viewport_panel::ORTHOGRAPHIC_KEY);
        CHECK_FALSE(editor.context().camera().is_orthographic());

        // Focus frames the scene (view.focus): the camera comes to the sprite from far away.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({40.0f, 30.0f, 50.0f})},
            {"target", core::json::array({40.0f, 30.0f, 0.0f})},
          })
        );
        scope.set_mouse(picture_of(panel).centre(), false);
        draw_pinned(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_F, true);
        draw_pinned(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_F, false);
        draw_pinned(editor, panel, scope);
        CHECK(glm::length(editor.context().camera().target()) < 1.0f);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("viewport_panel - without a scene F sends nothing and the picture says why") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(has_recorded("focus"));
        const math::vec3 camera = editor.context().camera().position();
        scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
        draw_pinned(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_F, true);
        draw_pinned(editor, panel, scope);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_F, false);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().camera().position() == camera);
        CHECK(logs.count(core::log_level::WARN) == 0);
        // The empty state in the picture's middle, muted, where the scene would be; no scene, no counts in the stats.
        const kit::record_item &empty = recorded(viewport_panel::NO_SCENE_KEY);
        CHECK(empty.kind == kit::widget_kind::EMPTY_STATE);
        CHECK(recorded_text(viewport_panel::NO_SCENE_KEY) == "No scene is open");
        CHECK(empty.text == kit::colour_token::MUTED);
        CHECK(empty.bounds == picture_of(panel));
        if (has_recorded(viewport_panel::STATS_KEY)) {
            CHECK(overlay_text(viewport_panel::STATS_KEY).find("entities") == std::string::npos);
        }
        CHECK(panel.outline_count() == 0);
    }

    TEST_CASE("viewport_panel - W, E and R pick the gizmo operation while the panel is focused or under the cursor") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        // The panel on the left half, another window on the right half that takes the focus when asked to.
        bool focusOther = true;
        const auto frame = [&]() {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
                panel.draw(editor.context());
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
                if (focusOther) {
                    ImGui::SetNextWindowFocus();
                }
                ImGui::Begin("Other");
                ImGui::End();
            }
            scope.end_frame();
        };
        const auto press = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true);
            frame();
            io.AddKeyEvent(key, false);
            frame();
        };
        // Off the panel and without its focus, the keys belong to someone else.
        scope.set_mouse(math::vec2(600.0f, 300.0f), false);
        frame();
        press(ImGuiKey_E);
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        // Under the cursor, another window keeping the focus.
        scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
        frame();
        press(ImGuiKey_E);
        CHECK(panel.gizmo().operation() == gizmo_operation::ROTATE);
        // Focused, the cursor elsewhere.
        focusOther = false;
        ImGui::SetWindowFocus(std::string(panel.window_name()).c_str());
        scope.set_mouse(math::vec2(600.0f, 300.0f), false);
        frame();
        press(ImGuiKey_W);
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        press(ImGuiKey_E);
        CHECK(panel.gizmo().operation() == gizmo_operation::ROTATE);
        press(ImGuiKey_R);
        CHECK(panel.gizmo().operation() == gizmo_operation::SCALE);
        press(ImGuiKey_W);
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        // With a modifier the key is someone else's shortcut.
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        press(ImGuiKey_E);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
    }

    TEST_CASE("viewport_panel - Q chooses Select, as W, E and R choose their tools") {
        // editor UX round 2, item 1: Q picks the Select tool under the rule of W, E and R (the panel focused or under
        // the cursor, no text field with the keyboard, no modifier).
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        const auto press = [&](ImGuiKey key) {
            io.AddKeyEvent(key, true);
            draw_pinned(editor, panel, scope);
            io.AddKeyEvent(key, false);
            draw_pinned(editor, panel, scope);
        };
        // Under the cursor.
        scope.set_mouse(math::vec2(400.0f, 300.0f), false);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        press(ImGuiKey_Q);
        CHECK(panel.gizmo().operation() == gizmo_operation::SELECT);
        press(ImGuiKey_W);
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        press(ImGuiKey_Q);
        CHECK(panel.gizmo().operation() == gizmo_operation::SELECT);
        press(ImGuiKey_E);
        CHECK(panel.gizmo().operation() == gizmo_operation::ROTATE);
        press(ImGuiKey_R);
        CHECK(panel.gizmo().operation() == gizmo_operation::SCALE);
        // With a modifier Q is someone else's shortcut.
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        press(ImGuiKey_Q);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        draw_pinned(editor, panel, scope);
        CHECK(panel.gizmo().operation() == gizmo_operation::SCALE);
        // Off the panel and without its focus, Q belongs to someone else too.
        ImGui::SetWindowFocus(nullptr);
        scope.set_mouse(math::vec2(900.0f, 700.0f), false);
        draw_pinned(editor, panel, scope);
        press(ImGuiKey_Q);
        CHECK(panel.gizmo().operation() == gizmo_operation::SCALE);
    }

    TEST_CASE("viewport_panel - with Select chosen a click picks an entity and no gizmo is drawn") {
        // editor UX round 2, item 1: the Select tool draws no handles, so a click over the selection's centre (inside
        // Move's screen-move handle) picks instead of starting a drag.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        const std::string other = editor.create_entity("Other");
        // Autumn: its accent (the outline) is no axis colour.
        use_theme(editor, "Autumn");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        const kit::rect around = kit::rect::at(centre - math::vec2(150.0f), math::vec2(300.0f));
        // Move first: its handles are drawn and the pointer at the centre is over one.
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        REQUIRE(panel.gizmo().is_over());
        REQUIRE(vertices_in(panel, token(kit::colour_token::AXIS_X), around) > 0);
        // Select: no handle is drawn or hovered; the outline still marks the selection.
        panel.gizmo().set_operation(gizmo_operation::SELECT);
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        CHECK_FALSE(panel.gizmo().is_over());
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_X), around) == 0);
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_Y), around) == 0);
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_Z), around) == 0);
        CHECK(panel.outline_count() == 1);
        // Another entity selected, then a click at the centre: the sprite is picked on letting go, nothing moves.
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other})}}));
        draw_pinned(editor, panel, scope);
        const u32 picks = panel.pick_count();
        const usize undoBefore = editor.context().undo().size();
        scope.set_mouse(centre, true);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.pick_count() == picks);
        CHECK(editor.context().selection().primary().to_string() == other);
        scope.set_mouse(centre + math::vec2(2.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK(panel.pick_count() == picks + 1);
        CHECK_FALSE(panel.gizmo().is_dragging());
        REQUIRE(editor.context().selection().size() == 1);
        CHECK(editor.context().selection().primary().to_string() == guid);
        CHECK(position_x(editor, guid) == doctest::Approx(0.0f));
        CHECK(editor.context().undo().size() == undoBefore);
    }

    /*-------------------------------------------------------------------*/
    // The selection box (#381)

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - precise preview release and command take the same camera mark") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        context.debug_draw().icons = true;
        const auto guid = test.editor.create_entity("Camera");
        (void) test.editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"position", core::json::array({0, 2, 0})},
        }));
        context.selection().clear();
        test.press(-0.25f, 2.25f);
        test.move(0.25f, 1.75f);
        REQUIRE(test.panel.is_drawing_box());
        CHECK(context.selection().empty());
        CHECK(test.panel.outline_count() == 0);
        const auto centre = test.at(0.0f, 2.0f);
        CHECK(vertices_in(test.panel, token(kit::colour_token::OVERLAY),
          {centre - math::vec2(16.0f), centre + math::vec2(16.0f)}) > 0);
        const auto start = (test.at(-0.25f, 2.25f) - test.panel.rect_min()) / test.panel.rect_size();
        const auto end = (test.pointer - test.panel.rect_min()) / test.panel.rect_size();
        test.release();
        CHECK(context.selection().primary().to_string() == guid);
        context.selection().clear();
        const auto answer = test.editor.ok("selection.box", core::json::object({
          {"from", core::json::array({start.x, start.y})}, {"to", core::json::array({end.x, end.y})},
        }));
        CHECK(answer.root()["primary"].as_string() == guid);
        CHECK(answer.root()["count"].as_u64() == 1);
    }

    TEST_CASE("viewport_panel - a precise drag reads the cutout by id on both preview and release") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        const auto card = testing::import_box_card(test.editor);
        test.editor.pump(2);
        // Cross each edge above the three sprites. The left half is clear.
        test.press(-3.0f, 1.6f);
        test.move(-1.0f, 0.8f);
        REQUIRE(test.panel.is_drawing_box());
        CHECK(test.panel.outline_count() == 0);
        test.release();
        CHECK(context.selection().empty());

        test.press(3.0f, 1.6f);
        test.move(1.0f, 0.8f);
        REQUIRE(test.panel.is_drawing_box());
        CHECK(test.panel.outline_count() == 1);
        test.release();
        REQUIRE(context.selection().size() == 1);
        CHECK(context.selection().primary().to_string() == card.guid);
    }

    TEST_CASE("viewport_panel - an ordinary release refreshes icons after a late move") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = false;
        context.debug_draw().icons = true;
        const auto leaving = test.editor.create_entity("Leaving");
        const auto entering = test.editor.create_entity("Entering");
        for (const auto &guid : {leaving, entering}) {
            (void) test.editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}}));
        }
        const auto move = [&](const std::string &guid, f32 x) {
            (void) test.editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({x, 2, 0})},
            }));
        };
        move(leaving, 0.0f);
        move(entering, 3.0f);
        context.selection().clear();
        // Strictly inside the fixed box, only the mark can count.
        test.press(-0.25f, 2.25f);
        test.move(0.25f, 1.75f);
        REQUIRE(test.panel.is_drawing_box());
        REQUIRE(test.panel.outline_count() == 0);
        const auto centre = test.at(0.0f, 2.0f);
        CHECK(vertices_in(test.panel, token(kit::colour_token::OVERLAY),
          {centre - math::vec2(16.0f), centre + math::vec2(16.0f)}) > 0);
        test.scope.set_mouse(test.pointer, false);
        test.panel.update(context);
        move(leaving, 3.0f);
        move(entering, 0.0f);
        test.draw_after_update();
        CHECK_FALSE(test.panel.is_drawing_box());
        REQUIRE(context.selection().size() == 1);
        CHECK(context.selection().primary().to_string() == entering);
    }

    TEST_CASE("viewport_panel - a precise release sees a move after update and before drawing") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        test.press(-1.0f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.outline_count() == 1);
        test.scope.set_mouse(test.pointer, false);
        test.panel.update(context);
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", test.b}, {"position", core::json::array({5, 0, 0})},
        }));
        test.draw_after_update();
        CHECK_FALSE(test.panel.is_drawing_box());
        CHECK(context.selection().empty());
    }

    TEST_CASE("viewport_panel - a still precise drag reuses its preview until switched to ordinary") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        (void) test.editor.ok("component.set", core::json::object({
          {"entity", test.b}, {"path", "sprite.colour"}, {"value", core::json::array({1, 1, 1, 0})},
        }));
        test.press(-0.2f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.is_drawing_box());
        CHECK(test.panel.outline_count() == 0);
        const auto first = test.panel.box_gathers();
        test.draw();
        test.draw();
        CHECK(test.panel.box_gathers() == first);
        context.user_settings().preciseIntersect = false;
        test.draw();
        CHECK(test.panel.box_gathers() == first + 1);
        CHECK(test.panel.outline_count() == 1);
        test.release();
        CHECK(test.selected() == "b");
    }

    TEST_CASE("viewport_panel - precise SCREEN selection uses the last picture height and reports it") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        const auto size = test.panel.rect_size();
        const auto start = math::vec2(0.23f);
        const auto end = math::vec2(0.27f);
        const auto height = context.viewport_height();
        REQUIRE(height <= 600);
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", test.b}, {"position", core::json::array({size.x * 0.25f, size.y * 0.25f, 0})},
        }));
        (void) test.editor.ok("component.set", core::json::object({
          {"entity", test.b}, {"path", "sprite.space"}, {"value", "SCREEN"},
        }));
        auto args = core::json::object({
          {"from", core::json::array({start.x, start.y})}, {"to", core::json::array({end.x, end.y})},
        });
        const auto matched = test.editor.ok("selection.box", args);
        CHECK(matched.root()["viewportHeight"].as_u64() == height);
        CHECK(test.selected() == "b");
        args.set("viewportHeight", 720);
        const auto other = test.editor.ok("selection.box", args);
        CHECK(other.root()["viewportHeight"].as_u64() == 720);
        CHECK(test.selected().empty());
        args.set("precise", false);
        CHECK_FALSE(test.editor.ok("selection.box", args).root().contains("viewportHeight"));
        context.selection().clear();
        test.scope.set_mouse(test.panel.rect_min() + start * size, false);
        test.draw();
        test.scope.set_mouse(test.panel.rect_min() + start * size, true);
        test.draw();
        test.pointer = test.panel.rect_min() + end * size;
        test.scope.set_mouse(test.pointer, true);
        test.draw();
        REQUIRE(test.panel.is_drawing_box());
        test.release();
        CHECK(test.selected() == "b");
    }

    TEST_CASE("viewport_panel - a still precise preview catches a late move after a paused step") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        (void) test.editor.ok("play.start");
        (void) test.editor.ok("play.pause");
        test.press(-1.0f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.is_drawing_box());
        REQUIRE(test.panel.outline_count() == 1);
        test.draw();
        (void) test.editor.ok("play.step");
        test.panel.update(context);
        // LateUpdate moves B after the panel collected it, without an editor revision.
        const auto entity = context.scene().find_guid(*core::uuid::parse(test.b));
        CONJURE_REQUIRE_NOT_NULL(context.world().get<scene::local_transform>(entity)).position.x = 5.0f;
        test.draw_after_update();
        const auto stepped = test.panel.box_gathers();
        test.draw();
        CHECK(test.panel.outline_count() == 0);
        CHECK(test.panel.box_gathers() == stepped + 1);
        test.draw();
        CHECK(test.panel.box_gathers() == stepped + 1);
        test.release();
        CHECK(context.selection().empty());
        (void) test.editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - a still precise preview refreshes every frame in Play") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        (void) test.editor.ok("play.start");
        test.press(-0.2f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.is_drawing_box());
        const auto before = test.panel.box_gathers();
        test.draw();
        test.draw();
        CHECK(test.panel.box_gathers() == before + 2);
        test.release();
        CHECK(test.selected() == "b");
        (void) test.editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - precise preview reads a still sprite again and release uses the latest tint") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        const auto entity = context.scene().find_guid(*core::uuid::parse(test.b));
        const auto tint = [&](f32 alpha) {
            const auto ids = overlay_pick_components(context.scene());
            auto *picture = static_cast<renderer::sprite_component *>(
              context.world().get_raw(entity, ids.sprite, true)
            );
            REQUIRE(picture != nullptr);
            (void) test.editor.ok("component.set", core::json::object({
              {"entity", test.b}, {"path", "sprite.colour"}, {"value", core::json::array({1, 1, 1, alpha})},
            }));
        };
        test.press(-0.2f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.is_drawing_box());
        CHECK(test.panel.outline_count() == 1);
        tint(0.0f);
        test.draw();
        CHECK(test.panel.outline_count() == 0);
        tint(1.0f);
        test.draw();
        CHECK(test.panel.outline_count() == 1);
        tint(0.0f);
        test.release();
        CHECK(test.selected().empty());
        CHECK(test.panel.pick_count() == 0);
        context.user_settings().preciseIntersect = false;
        test.drag(-0.2f, 1.0f, 1.0f, -1.0f);
        CHECK(test.selected() == "b");
    }

    TEST_CASE("viewport_panel - precise drag and command agree on the primary after rejecting the nearest") {
        box_scene test = {};
        auto &context = test.editor.context();
        const auto entity = context.scene().find_guid(*core::uuid::parse(test.a));
        const auto ids = overlay_pick_components(context.scene());
        auto *picture = static_cast<renderer::sprite_component *>(context.world().get_raw(entity, ids.sprite, true));
        REQUIRE(picture != nullptr);
        picture->colour.a = 0.0f;
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        CHECK(context.viewport_height() == static_cast<u32>(std::lround(test.panel.rect_size().y)));
        const auto start = (test.at(-2.0f, 1.0f) - test.panel.rect_min()) / test.panel.rect_size();
        const auto end = (test.at(3.0f, -1.0f) - test.panel.rect_min()) / test.panel.rect_size();
        const auto args = core::json::object({
          {"from", core::json::array({start.x, start.y})}, {"to", core::json::array({end.x, end.y})},
        });
        context.selection().clear();
        const auto result = test.editor.ok("selection.box", args);
        CHECK(result.root()["primary"].as_string() == test.b);
        REQUIRE(test.selected() == "bc");
        context.selection().clear();
        test.drag(-2.0f, 1.0f, 3.0f, -1.0f);
        CHECK(test.selected() == "bc");
        CHECK(context.selection().primary().to_string() == test.b);
        test.drag(-2.0f, 1.0f, 1.0f, -1.0f, ImGuiMod_Ctrl);
        CHECK(test.selected() == "c");
        test.drag(-2.0f, 1.0f, 1.0f, -1.0f, ImGuiMod_Shift);
        CHECK(test.selected() == "bc");
    }

    TEST_CASE("viewport_panel - Escape cancels a precise box in Play") {
        box_scene test = {};
        auto &context = test.editor.context();
        context.user_settings().boxSelection = box_selection::INTERSECT;
        context.user_settings().preciseIntersect = true;
        (void) test.editor.ok("play.start");
        test.drag(1.0f, 1.0f, 3.0f, -1.0f);
        REQUIRE(test.selected() == "c");
        test.press(-3.0f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.is_drawing_box());
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        test.draw();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        test.release();
        CHECK_FALSE(test.panel.is_drawing_box());
        CHECK(test.selected() == "c");
        (void) test.editor.ok("play.stop");
    }
#endif

    TEST_CASE("viewport_panel - a drag with Select draws a box and selects what it takes on letting go") {
        box_scene test = {};
        test.press(-3.0f, 1.0f);
        test.move(-3.0f, 1.0f);
        CHECK_FALSE(test.panel.is_drawing_box());
        CHECK_FALSE(has_recorded(viewport_panel::SELECTION_BOX_KEY));
        test.move(1.0f, -1.0f);
        CHECK(test.panel.is_drawing_box());
        CHECK(test.selected().empty());
        // The box from the press to the pointer, and the outlines of what it would select.
        const kit::rect box = recorded(viewport_panel::SELECTION_BOX_KEY).bounds;
        // ImGui keeps the pointer on whole pixels, rounded down.
        CHECK(glm::length(box.min - glm::floor(test.at(-3.0f, 1.0f))) < 0.01f);
        CHECK(glm::length(box.max - glm::floor(test.at(1.0f, -1.0f))) < 0.01f);
        test.move(1.0f, -1.0f);
        CHECK(test.panel.outline_count() == 2);
        test.release();
        CHECK_FALSE(test.panel.is_drawing_box());
        CHECK_FALSE(has_recorded(viewport_panel::SELECTION_BOX_KEY));
        CHECK(test.selected() == "ab");
        // The box began by a.
        CHECK(test.editor.context().selection().primary().to_string() == test.a);
        CHECK(test.panel.pick_count() == 0);
        // A box over nothing clears the selection, drawn from any corner.
        test.drag(3.5f, -3.0f, 3.0f, -2.0f);
        CHECK(test.selected().empty());
        test.drag(1.0f, -1.0f, -1.0f, 1.0f);
        CHECK(test.selected() == "b");
    }

    TEST_CASE("viewport_panel - a box may begin over an object: nothing is picked or moved, and no undo step is made") {
        box_scene test = {};
        test.drag(-3.0f, 1.0f, -1.0f, -1.0f);
        REQUIRE(test.selected() == "a");
        const usize history = test.editor.context().undo().size();
        test.press(0.0f, 0.0f);
        test.move(1.0f, -0.5f);
        test.move(3.0f, -1.0f);
        CHECK(test.panel.is_drawing_box());
        CHECK(test.selected() == "a");
        CHECK(test.panel.pick_count() == 0);
        test.release();
        CHECK(test.selected().empty());         // of b and c the box holds the lower right quarters alone
        test.editor.context().user_settings().boxSelection = box_selection::INTERSECT;
        test.drag(0.0f, 0.0f, 3.0f, -1.0f);
        CHECK(test.selected() == "bc");
        CHECK(test.panel.pick_count() == 0);
        CHECK(position_x(test.editor, test.b) == doctest::Approx(0.0f));
        CHECK(test.editor.context().undo().size() == history);
    }

    TEST_CASE("viewport_panel - a drag that moves and lets go in one frame is a box, not a click") {
        box_scene test = {};
        test.press(-3.0f, 1.0f);
        test.pointer = test.at(1.0f, -1.0f);
        test.release();
        CHECK(test.panel.pick_count() == 0);
        CHECK(test.selected() == "ab");
    }

    TEST_CASE("viewport_panel - while paused a box walks the scene once, and after a step or a stop again") {
        box_scene test = {};
        (void) test.editor.ok("play.start");
        (void) test.editor.ok("play.pause");
        test.draw();
        test.press(-3.0f, 1.0f);
        test.move(1.0f, -1.0f);
        const u64 begun = test.panel.box_gathers();
        for (u32 frame = 0; frame < 5; ++frame) {
            test.draw();
        }
        CHECK(test.panel.box_gathers() == begun);
        (void) test.editor.ok("play.step");
        test.draw();
        test.draw();
        const u64 stepped = test.panel.box_gathers();
        CHECK(stepped > begun);
        (void) test.editor.ok("play.stop");
        test.draw();
        CHECK(test.panel.box_gathers() == stepped + 1);
        // The preview follows the style and the selection too, with the pointer at rest.
        REQUIRE(test.panel.outline_count() == 2);
        test.editor.context().user_settings().boxSelection = box_selection::ORIGIN;
        test.draw();
        CHECK(test.panel.outline_count() == 2);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true);
        test.draw();
        (void) test.editor.ok("selection.set", core::json::object({{"entities", core::json::array({test.c})}}));
        test.draw();
        CHECK(test.panel.outline_count() == 3);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
        test.release();
        CHECK(test.selected() == "ab");
    }

    TEST_CASE("viewport_panel - the box follows the user's style, in 2D and in 3D") {
        box_scene test = {};
        for (const std::string_view mode : {"2d", "3d"}) {
            CAPTURE(mode);
            test.view(mode);
            // b whole; of c, a unit wide at 2, the left quarter.
            for (const auto &[style, taken] : {
                   std::pair(box_selection::ENCOMPASS, "b"),
                   std::pair(box_selection::ORIGIN, "b"),
                   std::pair(box_selection::INTERSECT, "bc"),
                 }) {
                CAPTURE(taken);
                test.editor.context().user_settings().boxSelection = style;
                test.drag(-1.0f, 1.0f, 1.75f, -1.0f);
                CHECK(test.selected() == taken);
            }
        }
    }

    TEST_CASE("viewport_panel - with a fixed Far the box takes and outlines what the perspective picture shows") {
        box_scene test = {};
        test.view("3d");
        test.editor.context().user_settings().boxSelection = box_selection::ENCOMPASS;
        // All three are 10 deep. b is 10 away and reaches 0.71 across Far, a and c are 10.2 away and do not.
        test.editor.context().camera().set_planes(0.1f, 9.4f);
        test.press(-3.0f, 1.0f);
        test.move(0.0f, 0.0f);
        test.move(3.0f, -1.0f);
        test.draw();
        CHECK(test.panel.outline_count() == 1);
        test.release();
        CHECK(test.selected() == "b");
        test.editor.context().camera().set_planes(0.1f, 9.6f);
        test.drag(-3.0f, 1.0f, 3.0f, -1.0f);
        CHECK(test.selected() == "abc");
    }

    TEST_CASE("viewport_panel - Shift adds what the box takes, Ctrl switches it, as held on letting go") {
        box_scene test = {};
        test.drag(-3.0f, 1.0f, 1.0f, -1.0f);
        REQUIRE(test.selected() == "ab");
        test.drag(1.0f, 1.0f, 3.0f, -1.0f, ImGuiMod_Shift);
        CHECK(test.selected() == "abc");
        test.drag(-1.0f, 1.0f, 3.0f, -1.0f, ImGuiMod_Ctrl);
        CHECK(test.selected() == "a");
        test.drag(-1.0f, 1.0f, 3.0f, -1.0f, ImGuiMod_Ctrl);
        CHECK(test.selected() == "abc");
        // An empty box with a modifier leaves the selection.
        test.drag(3.5f, -3.0f, 3.0f, -2.0f, ImGuiMod_Shift);
        CHECK(test.selected() == "abc");
        // While the box is drawn the outlines show what would be: without b and c.
        test.press(-1.0f, 1.0f);
        test.move(3.0f, -1.0f);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
        test.move(3.0f, -1.0f);
        CHECK(test.panel.outline_count() == 1);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
        test.move(3.0f, -1.0f);
        CHECK(test.panel.outline_count() == 2);
        test.release();
        CHECK(test.selected() == "bc");
    }

    TEST_CASE("viewport_panel - Escape, a lost keyboard, another scene and a hidden panel give the box up") {
        box_scene test = {};
        test.drag(1.0f, 1.0f, 3.0f, -1.0f);
        REQUIRE(test.selected() == "c");
        test.press(-3.0f, 1.0f);
        test.move(1.0f, -1.0f);
        REQUIRE(test.panel.is_drawing_box());
        std::string kept = "c";
        // Reach every sibling SUBCASE so doctest can schedule it, even when this path has its own checks.
        bool releaseAfterMove = true;
        SUBCASE("Escape") {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
            test.move(1.0f, -1.0f);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        }
        SUBCASE("another application") {
            ImGui::GetIO().AddFocusEvent(false);
            test.draw();
            // The button is let go over there: here it counts as up from then on.
            CHECK_FALSE(test.panel.is_drawing_box());
            test.release();
            CHECK(test.selected() == kept);
            CHECK(test.panel.pick_count() == 0);
            releaseAfterMove = false;
        }
        SUBCASE("another scene") {
            (void) test.editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
            kept.clear();
            test.draw();
        }
        SUBCASE("hidden") {
            hidden_frame(test.editor, test.panel, test.scope);
            hidden_frame(test.editor, test.panel, test.scope);
        }
        if (!releaseAfterMove) {
            return;
        }
        CHECK_FALSE(test.panel.is_drawing_box());
        test.move(1.5f, -1.0f);
        CHECK_FALSE(test.panel.is_drawing_box());
        test.release();
        CHECK(test.selected() == kept);
        CHECK(test.panel.pick_count() == 0);
    }

    TEST_CASE("viewport_panel - the box goes on outside the panel and stops at the picture's edge") {
        box_scene test = {};
        test.press(-3.0f, 1.0f);
        test.move(0.0f, 0.0f);
        test.scope.set_mouse(math::vec2(900.0f, 700.0f), true);
        test.draw();
        CHECK(test.panel.is_drawing_box());
        const kit::rect box = recorded(viewport_panel::SELECTION_BOX_KEY).bounds;
        const kit::rect picture = picture_of(test.panel);
        CHECK(glm::length(box.max - picture.max) < 1.0f);
        test.scope.set_mouse(math::vec2(900.0f, 700.0f), false);
        test.draw();
        CHECK(test.selected() == "abc");
    }

    TEST_CASE("viewport_panel - only Select draws a box: another tool picks on the press, as it did") {
        box_scene test = {};
        test.panel.gizmo().set_operation(gizmo_operation::TRANSLATE);
        test.press(-2.0f, 0.0f);
        CHECK(test.panel.pick_count() == 1);
        CHECK(test.selected() == "a");
        test.move(1.0f, -1.0f);
        CHECK_FALSE(test.panel.is_drawing_box());
        test.release();
        // A tool key pressed while a box is drawn is a slip.
        test.panel.gizmo().set_operation(gizmo_operation::SELECT);
        test.press(-3.0f, 1.0f);
        test.move(1.0f, -1.0f);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
        test.move(1.0f, -1.0f);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
        CHECK(test.panel.gizmo().operation() == gizmo_operation::SELECT);
        test.release();
        CHECK(test.selected() == "ab");
    }

    TEST_CASE("viewport_panel - a box walks the scene when it begins and when it is let go, not for every frame") {
        box_scene test = {};
        const u64 before = test.panel.box_gathers();
        test.press(-3.0f, 1.0f);
        test.draw();
        CHECK(test.panel.box_gathers() == before);
        for (u32 frame = 0; frame < 20; ++frame) {
            test.move(-2.0f + static_cast<f32>(frame) * 0.2f, -1.0f);
        }
        CHECK(test.panel.box_gathers() == before + 1);
        // A change of the scene is seen: b leaves the box.
        CHECK(test.panel.outline_count() == 2);
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", test.b},
          {"position", core::json::array({0.0f, 4.0f, 0.0f})},
        }));
        test.draw();
        test.draw();
        CHECK(test.panel.box_gathers() == before + 2);
        CHECK(test.panel.outline_count() == 1);
        test.release();
        CHECK(test.panel.box_gathers() == before + 3);
        CHECK(test.selected() == "a");
    }

    TEST_CASE("viewport_panel - with Select an asset dragged in from Assets is placed, never a box") {
        // Room for the tile the drag starts on, right of the panel.
        box_scene test = box_scene(math::vec2(1100.0f, 650.0f));
        const std::string prefab = placement_prefab(test.editor);
        test.drag(1.0f, 1.0f, 3.0f, -1.0f);
        REQUIRE(test.selected() == "c");
        const u64 walked = test.panel.box_gathers();
        scene::scene &scene = test.editor.scene();
        const usize roots = scene.roots().size();
        // Let go over b, which a click there would pick.
        editor_ui_test::drop_asset(test.editor, test.panel, test.scope, prefab, test.at(0.0f, 0.0f));
        CHECK(test.panel.box_gathers() == walked);
        CHECK(test.panel.pick_count() == 0);
        CHECK_FALSE(test.panel.is_drawing_box());
        REQUIRE(scene.roots().size() == roots + 1);
        CHECK(test.editor.context().selection().size() == 1);
        CHECK(test.editor.context().selection().contains(scene.roots().back().entity));
    }

    TEST_CASE("viewport_panel - a box is judged in the Scene view's own picture, not in the game's frame") {
        box_scene test = {};
        const core::json::document ratio = core::json::object({{"aspect_ratio", "9:16"}});
        (void) test.editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"window", ratio}})}})
        );
        test.draw();
        test.drag(-3.0f, 1.0f, 1.0f, -1.0f);
        CHECK(test.selected() == "ab");
        test.drag(-1.0f, 1.0f, 3.0f, -1.0f);
        CHECK(test.selected() == "bc");
    }

    TEST_CASE("viewport_panel - Q, W, E and R are typed, not tools, while a text field has the keyboard") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        // The panel on the left half with a field of its own (as an overlay could have), an inspector with a name
        // field on the right half; 'focus' gives one of them the keyboard on the next frame.
        std::array<char, 32> name = {};
        std::array<char, 32> filter = {};
        std::string focus = {};
        const auto frame = [&]() {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
                panel.draw(editor.context());
                ImGui::Begin(std::string(panel.window_name()).c_str());
                ImGui::SetCursorScreenPos(ImVec2(20.0f, 500.0f));
                if (focus == "filter") {
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::SetNextItemWidth(120.0f);
                ImGui::InputText("##filter", filter.data(), filter.size());
                ImGui::End();
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
                ImGui::Begin("Inspector");
                if (focus == "name") {
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::InputText("Name", name.data(), name.size());
                ImGui::End();
            }
            scope.end_frame();
            focus.clear();
        };
        // SetKeyboardFocusHere moves the focus in one frame and activates the field in the next; WantTextInput
        // follows a frame later.
        const auto give_keyboard_to = [&](std::string_view field) {
            focus = std::string(field);
            for (int index = 0; index < 4; ++index) {
                frame();
            }
        };
        const auto type = [&](ImGuiKey key, char character) {
            io.AddKeyEvent(key, true);
            io.AddInputCharacter(static_cast<unsigned int>(character));
            frame();
            io.AddKeyEvent(key, false);
            frame();
        };
        frame();
        scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
        frame();

        // The inspector's field has the keyboard, the cursor rests over the panel.
        give_keyboard_to("name");
        REQUIRE(io.WantTextInput);
        type(ImGuiKey_E, 'e');
        type(ImGuiKey_R, 'r');
        // Q follows the W, E and R rule exactly (editor UX round 2, item 1): typed, never Select, while a field
        // has the keyboard.
        type(ImGuiKey_Q, 'q');
        CHECK(std::string(name.data()) == "erq");
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);

        // A field inside the panel's own window: the panel is focused, and only the text field guard holds.
        give_keyboard_to("filter");
        REQUIRE(io.WantTextInput);
        const ImGuiWindow *panelWindow = panel_window(panel);
        REQUIRE(ImGui::GetCurrentContext()->NavWindow == panelWindow);
        type(ImGuiKey_E, 'e');
        type(ImGuiKey_Q, 'q');
        CHECK(std::string(filter.data()) == "eq");
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);

        // The field lets go of the keyboard: the keys are tools again.
        ImGui::ClearActiveID();
        frame();
        frame();
        REQUIRE_FALSE(io.WantTextInput);
        type(ImGuiKey_E, 'e');
        CHECK(panel.gizmo().operation() == gizmo_operation::ROTATE);
    }

    TEST_CASE("regression - viewport_panel F is typed, not a focus, while a text field has the keyboard") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        std::array<char, 32> name = {};
        bool focusName = false;
        const auto frame = [&]() {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
                panel.draw(editor.context());
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 600.0f), ImGuiCond_Always);
                ImGui::Begin("Inspector");
                if (focusName) {
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::InputText("Name", name.data(), name.size());
                ImGui::End();
            }
            scope.end_frame();
            focusName = false;
        };
        const auto type_f = [&]() {
            io.AddKeyEvent(ImGuiKey_F, true);
            io.AddInputCharacter(static_cast<unsigned int>('f'));
            frame();
            io.AddKeyEvent(ImGuiKey_F, false);
            frame();
        };
        // The camera far off to the side: view.focus would bring it to the sprite.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({40.0f, 30.0f, 50.0f})},
            {"target", core::json::array({40.0f, 30.0f, 0.0f})},
          })
        );
        const math::vec3 away = editor.context().camera().position();
        frame();
        scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
        frame();
        focusName = true;
        for (int index = 0; index < 4; ++index) {
            frame();
        }
        REQUIRE(io.WantTextInput);
        type_f();
        CHECK(std::string(name.data()) == "f");
        CHECK(editor.context().camera().position() == away);
        // The field lets go of the keyboard: F frames the scene again.
        ImGui::ClearActiveID();
        frame();
        frame();
        REQUIRE_FALSE(io.WantTextInput);
        type_f();
        CHECK(editor.context().camera().position() != away);
    }

    TEST_CASE("viewport_panel - the theme's viewport backdrop fills the picture's rectangle under the scene") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        const theme_fill &flat = editor.context().themes().active().chrome.viewportBackdrop;
        REQUIRE(flat.kind == theme_fill_kind::FLAT);
        CHECK(editor_test::count_vertices(window, flat.colour) == 4);
        CHECK(bounds_in(panel, flat.colour, picture_of(panel)) == picture_of(panel));
        // A radial backdrop (Deep Ocean): a fan from its centre, its rings clipped to the picture.
        use_theme(editor, "Deep Ocean");
        draw_pinned(editor, panel, scope);
        const theme_fill &glow = editor.context().themes().active().chrome.viewportBackdrop;
        REQUIRE(glow.kind == theme_fill_kind::RADIAL);
        CHECK(editor_test::count_vertices(window, glow.stops.front().colour) >= 1);
        CHECK(editor_test::count_vertices(window, glow.stops.back().colour) >= kit::RADIAL_FILL_SEGMENTS);
    }

    TEST_CASE("viewport_panel - the play-mode border frames the picture while playing or paused") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const theme_colour &play = editor.context().themes().active().colours.play;
        const auto border_vertices = [&]() {
            draw_pinned(editor, panel, scope);
            return editor_test::count_vertices(panel_window(panel), play);
        };
        CHECK(border_vertices() == 0);
        (void) editor.ok("play.start");
        CHECK(border_vertices() > 0);
        // 2 px of play just inside the picture's edge (3.16.3): its centre line 1 px in, which ImGui's anti-aliased
        // line draws as a quad 2 px either side of it, so its vertices reach a pixel past the edge.
        const kit::rect picture = picture_of(panel);
        const kit::rect border = bounds_in(panel, play, picture.inset(-4.0f));
        CHECK(kit_test::near(border, picture.inset(-1.0f), 0.01f));
        CHECK(vertices_in(panel, play, picture.inset(4.0f)) == 0);
        CHECK(recorded(viewport_panel::PICTURE_KEY).line == kit::colour_token::PLAY);
        (void) editor.ok("play.pause");
        CHECK(border_vertices() > 0);
        (void) editor.ok("play.stop");
        CHECK(border_vertices() == 0);
        CHECK(recorded(viewport_panel::PICTURE_KEY).line == kit::colour_token::CLEAR);
    }

    TEST_CASE("viewport_panel - the stats chip at the top left: the session's frame and time, cpu, sprites, entities") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        // editor UX round 2, item 8: the stats card and the cursor chip show with Info on (off by default).
        editor.context().debug_draw().info = true;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::record_item &stats = recorded(viewport_panel::STATS_KEY);
        CHECK(stats.kind == kit::widget_kind::OVERLAY);
        CHECK(stats.fill == kit::colour_token::OVERLAY);
        CHECK(stats.bounds.min == panel.rect_min() + math::vec2(12.0f, 12.0f));
        // While editing there is no session: no frame or time line; the scene's counts are its own.
        const std::string editing = overlay_text(viewport_panel::STATS_KEY);
        CAPTURE(editing);
        CHECK(editing.find("frame") == std::string::npos);
        const usize entities = editor.scene().guids().size();
        CHECK(editing.find("entities " + std::to_string(entities)) != std::string::npos);
        // The scene's entities, as the Hierarchy's footer counts them: a raw entity of the world (a script's, made in
        // play) has no guid, is in no scene and is not counted.
        REQUIRE(editor.context().world().create_entity().has_value());
        draw_pinned(editor, panel, scope);
        REQUIRE(editor.context().world().entity_count() != editor.scene().guids().size());
        const std::string withRaw = overlay_text(viewport_panel::STATS_KEY);
        CHECK(withRaw.find("entities " + std::to_string(entities)) != std::string::npos);
        CHECK(editing.find("sprites 1") != std::string::npos);
        // Headless there is no renderer: nothing timed the GPU or counted draw calls, so neither is shown.
        CHECK(editing.find("gpu") == std::string::npos);
        CHECK(editing.find("draw calls") == std::string::npos);
        // Engine frames measured: the CPU's share of them.
        editor.pump(3);
        draw_pinned(editor, panel, scope);
        CHECK(overlay_text(viewport_panel::STATS_KEY).find("cpu ") != std::string::npos);
        CHECK(overlay_text(viewport_panel::STATS_KEY).find(" ms") != std::string::npos);
        // Playing: the session's simulation frame and time first.
        (void) editor.ok("play.start");
        editor.pump(2);
        draw_pinned(editor, panel, scope);
        const std::string playing = overlay_text(viewport_panel::STATS_KEY);
        CAPTURE(playing);
        const play_controller &play = editor.context().play();
        CHECK(playing.find("frame " + std::to_string(play.simulation_frame()) + " sim ") == 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - the cursor chip at the bottom left names the world point under the pointer") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        // editor UX round 2, item 8: the stats card and the cursor chip show with Info on (off by default).
        editor.context().debug_draw().info = true;
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        // Off the picture: no point, no chip.
        scope.set_mouse(math::vec2(5.0f, 5.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.cursor_point().has_value());
        CHECK_FALSE(has_recorded(viewport_panel::CURSOR_KEY));
        // At the picture's centre the 2D camera's target; 50 px right, 50 px of the camera's units further.
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre + math::vec2(50.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.cursor_point().has_value());
        const f32 unitsPerPixel = editor.context().camera().world_units_per_pixel(panel.rect_size().y);
        CHECK(panel.cursor_point()->x == doctest::Approx(50.0f * unitsPerPixel).epsilon(1.0e-3));
        CHECK(panel.cursor_point()->y == doctest::Approx(0.0f).epsilon(1.0e-3));
        std::array<char, OVERLAY_TEXT_CAPACITY> buffer = {};
        const std::string point(format_cursor(buffer, *panel.cursor_point(), true));
        // In 2D the view's zoom follows the point, as the mockup's "cursor -1.25, 0.75 zoom 100%" with the house
        // style's space before the unit: 100 % at the height view.set_mode 2d sets.
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == point + " zoom 100 %");
        const kit::record_item &chip = recorded(viewport_panel::CURSOR_KEY);
        CHECK(chip.kind == kit::widget_kind::OVERLAY);
        CHECK(chip.bounds.min.x == panel.rect_min().x + 12.0f);
        CHECK(chip.bounds.max.y == panel.rect_min().y + panel.rect_size().y - 10.0f);
        // The zoom is muted after the point's text, in the chip's code font, inside the chip.
        const kit::record_item *zoom = nullptr;
        const kit::record_item *coordinates = nullptr;
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == "zoom 100 %") {
                zoom = &item;
            }
            if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == point) {
                coordinates = &item;
            }
        }
        REQUIRE(zoom != nullptr);
        REQUIRE(coordinates != nullptr);
        CHECK(zoom->text == kit::colour_token::MUTED);
        CHECK(zoom->role == kit::type_role::MONO_SMALL);
        CHECK(coordinates->text == kit::colour_token::BODY_TEXT);
        CHECK(zoom->bounds.min.x > coordinates->bounds.max.x);
        CHECK(zoom->bounds.max.x <= chip.bounds.max.x);
        // The wheel zooms in: the figure follows the camera's height.
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().camera().orthographic_zoom() == doctest::Approx(1.0f / 0.9f));
        CHECK(overlay_text(viewport_panel::CURSOR_KEY).ends_with(" zoom 111 %"));
        // In 3D the point on the ground (y = 0), three coordinates.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 10.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        scope.set_mouse(centre, false);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.cursor_point().has_value());
        CHECK(glm::length(*panel.cursor_point()) < 1.0e-3f);
        // 3D has no zoom level: the point alone.
        CHECK(overlay_text(viewport_panel::CURSOR_KEY) == "cursor 0.00, 0.00, 0.00");
        // Looking up at the sky the pointer meets no ground: no chip.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 1.0f, 0.0f})},
            {"target", core::json::array({0.0f, 5.0f, 10.0f})},
          })
        );
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.cursor_point().has_value());
        CHECK_FALSE(has_recorded(viewport_panel::CURSOR_KEY));
    }

    TEST_CASE("viewport_panel - Info is off by default: no stats card and no cursor chip") {
        // editor UX round 2, item 8: the stats overlay and the cursor/zoom readout are hidden until Info is on.
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        // 2D, so the pointer at the picture's centre would name a point.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        CHECK_FALSE(editor.context().debug_draw().info);
        CHECK_FALSE(editor_context::debug_draw_flags{}.info);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        for (const char *command : {"", "play.start", "play.pause"}) {
            CAPTURE(command);
            if (std::string_view(command).size() > 0) {
                (void) editor.ok(command);
            }
            editor.pump(2);
            scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            CHECK_FALSE(has_recorded(viewport_panel::STATS_KEY));
            CHECK_FALSE(has_recorded(viewport_panel::CURSOR_KEY));
            CHECK_FALSE(panel.cursor_point().has_value());
            // The view-axes disc is no info readout: it stays.
            CHECK(has_recorded(viewport_panel::VIEW_AXES_KEY));
            // The Info toggle is there, off.
            CHECK(recorded(viewport_panel::INFO_KEY).fill == kit::colour_token::CLEAR);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - no play banner while playing or paused, pins or not") {
        // editor UX round 2, item 11: the banner ("Play mode: changes are discarded on Stop, except N persisted") is
        // removed; the play outline and the Persist panel carry it. No overlay in the play tone, no banner text, in
        // edit, playing, paused, with pins and without, Info on or off.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto check_no_banner = [&]() {
            for (const bool info : {false, true}) {
                CAPTURE(info);
                editor.context().debug_draw().info = info;
                draw_pinned(editor, panel, scope);
                draw_pinned(editor, panel, scope);
                for (const kit::record_item &item : record().items()) {
                    const std::string_view text = record().text_of(item);
                    CAPTURE(text);
                    CHECK(text.find("Play mode") == std::string_view::npos);
                    CHECK(text.find("persisted") == std::string_view::npos);
                    CHECK(record().key_of(item) != "play");
                    CHECK_FALSE((item.kind == kit::widget_kind::OVERLAY && item.fill == kit::colour_token::PLAY_SOFT));
                }
                const kit::rect bottomRight = kit::rect::at(
                  panel.rect_min() + panel.rect_size() - math::vec2(300.0f, 60.0f),
                  math::vec2(300.0f, 60.0f)
                ).inset(4.0f);
                CHECK(vertices_in(panel, token(kit::colour_token::PLAY_SOFT), bottomRight) == 0);
                CHECK(vertices_in(panel, token(kit::colour_token::PERSIST), bottomRight) == 0);
            }
        };
        check_no_banner();
        (void) editor.ok("play.start");
        check_no_banner();
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.scale"}}));
        REQUIRE(editor.context().play().persisted().size() == 2);
        check_no_banner();
        (void) editor.ok("play.pause");
        check_no_banner();
        (void) editor.ok("play.stop");
        check_no_banner();
    }

    TEST_CASE("viewport_panel - the overlay cards keep apart from an empty backdrop: a line edge in "
      "every built-in theme") {
        // The v8 images: the stats and cursor cards' translucent fill lay 0 to 2.7 in CIEDE2000 from some backdrops
        // (High contrast's black on black), so on an empty picture they vanished. The card's line edge shows on all.
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        // editor UX round 2, item 8: the stats card and the cursor chip show with Info on (off by default).
        editor.context().debug_draw().info = true;
        // 2D, so the pointer at the picture's centre names a point and the cursor chip shows.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("play.start");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            use_theme(editor, name);
            scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            for (const std::string_view key : {viewport_panel::STATS_KEY, viewport_panel::CURSOR_KEY}) {
                CAPTURE(key);
                const kit::record_item &card = recorded(key);
                CHECK(card.fill == kit::colour_token::OVERLAY);
                CHECK(card.line == kit::colour_token::LINE);
                CHECK(vertices_in(panel, token(kit::colour_token::LINE), card.bounds) > 0);
            }
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - the selection outline: 2 px of accent, 4 px outside each selected entity's bounds") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        // Autumn: its accent is no axis colour (Midnight's is the Z axis's blue, which the gizmo also draws).
        use_theme(editor, "Autumn");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_count() == 0);
        editor.context().selection().set(guids_of(guid));
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_count() == 1);
        // Where the sprite's bounds land in the picture, through the editor camera: the bounds a click picks with.
        const editor_camera &camera = editor.context().camera();
        const kit::rect picture = picture_of(panel);
        const math::mat4 clipFromWorld = camera.projection_matrix(picture.width() / picture.height()) *
          camera.view_matrix();
        std::optional<math::aabb> bounds = std::nullopt;
        for (const pick_candidate &candidate : gather_pick_candidates(editor.scene())) {
            if (candidate.guid == guids_of(guid).front()) {
                bounds = candidate.worldBounds;
            }
        }
        REQUIRE(bounds.has_value());
        const std::optional<kit::rect> covered = screen_bounds(*bounds, clipFromWorld, picture);
        REQUIRE(covered.has_value());
        const selection_outline outline = outline_around(*covered, kit::current()->tokens());
        CHECK(outline.area.min == glm::floor(covered->min - math::vec2(4.0f)));
        CHECK(outline.thickness == 2.0f);
        CHECK(outline.radius == doctest::Approx(7.0f));
        // The 2 px stroke centres 1 px inside. Its textured quad reaches 2 px either side of that line. Even
        // the outer vertices carry the accent colour, as the line texture supplies the transparent fringe.
        // near adds EDGE_ROUNDING for the approximate normals at the rounded corners. No other slack is needed.
        const kit::rect drawn = bounds_in(panel, token(kit::colour_token::ACCENT), outline.area.inset(-6.0f));
        CHECK(kit_test::near(drawn, outline.area.inset(-1.0f), 0.0f));
        // Every selected entity with bounds gets one; one without bounds (an empty entity) none.
        const std::string bare = editor.create_entity("Bare");
        editor.context().selection().set(std::vector<core::uuid>{guids_of(guid).front(), guids_of(bare).front()});
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_count() == 1);
        editor.context().selection().clear();
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_count() == 0);
    }

    TEST_CASE("viewport_panel - the outline looks at no more than MAX_SELECTION_VISITS selected entities a frame") {
        // Groups and empties have no bounds, so they draw no outline: a selection of thousands of them must still
        // cost a bounded frame.
        editor_test::headless_editor editor = {};
        const u32 count = static_cast<u32>(MAX_SELECTION_VISITS) + 76;
        const core::json::document made = editor.ok("entity.create_many", core::json::object({{"count", count}}));
        std::vector<core::uuid> guids = {};
        for (const core::json::value guid : made.root()["guids"]) {
            guids.push_back(core::uuid::parse(guid.as_string()).value());
        }
        REQUIRE(guids.size() == count);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        editor.context().selection().set(std::span<const core::uuid>(guids.data(), 10));
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_visits() == 10);
        CHECK(panel.outline_count() == 0);
        editor.context().selection().set(guids);
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_visits() == MAX_SELECTION_VISITS);
        CHECK(panel.outline_count() == 0);
        editor.context().selection().clear();
        draw_pinned(editor, panel, scope);
        CHECK(panel.outline_visits() == 0);
    }

    TEST_CASE("viewport_panel - the view-axes disc: 64 px, 12 px in at the top right, X right and Y up in 2D") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const kit::rect picture = picture_of(panel);
        const kit::record_item &disc = recorded(viewport_panel::VIEW_AXES_KEY);
        CHECK(disc.kind == kit::widget_kind::OVERLAY);
        CHECK(disc.fill == kit::colour_token::OVERLAY);
        CHECK(disc.line == kit::colour_token::LINE);
        const math::vec2 corner(picture.max.x - 12.0f - 64.0f, picture.min.y + 12.0f);
        CHECK(disc.bounds == kit::rect::at(corner, math::vec2(64.0f)));
        // The balls in the axis colours, X to the right of the centre and Y above it; Z a dot at the centre.
        const math::vec2 centre = disc.bounds.centre();
        const kit::rect xBall = bounds_in(panel, token(kit::colour_token::AXIS_X), disc.bounds);
        const kit::rect yBall = bounds_in(panel, token(kit::colour_token::AXIS_Y), disc.bounds);
        const kit::rect zDot = bounds_in(panel, token(kit::colour_token::AXIS_Z), disc.bounds);
        CHECK(xBall.max.x == doctest::Approx(centre.x + 20.0f + 7.0f).epsilon(0.02));
        CHECK(yBall.min.y == doctest::Approx(centre.y - 20.0f - 7.0f).epsilon(0.02));
        CHECK(zDot.width() <= 8.5f);
        CHECK(kit_test::near(kit::rect{zDot.centre(), zDot.centre()}, kit::rect{centre, centre}, 1.0f));
        // Its edge in line keeps it apart from an empty backdrop of its own colour.
        CHECK(vertices_in(panel, token(kit::colour_token::LINE), disc.bounds.inset(-1.0f)) > 0);
        // The 2D camera only looks down Z: the balls take no click.
        CHECK_FALSE(has_recorded("axis.x"));
        CHECK_FALSE(has_recorded("axis.y"));
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("viewport_panel - the selected camera matches the rendered view under mirrored uneven ancestors") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto root = editor.create_entity("Rig");
        const auto pivot = editor.create_entity("Pivot", root);
        const auto lens = editor.create_entity("Lens", pivot);
        const auto entity = [&](const std::string &guid) { return editor.scene().find_guid(*core::uuid::parse(guid)); };
        (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", lens}, {"type", "camera"}, {"enabled", false},
        }));
        add_game_camera(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({lens, root})}}));
        math::transform rig = {};
        rig.position = math::vec3(1.0f, -2.0f, 5.0f);
        rig.rotation = glm::angleAxis(0.6f, math::vec3(0.0f, 1.0f, 0.0f));
        rig.scale = math::vec3(-2.0f, 1.5f, 0.75f);
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity(root), rig));
        math::transform joint = {};
        joint.rotation = glm::angleAxis(-0.5f, math::vec3(1.0f, 0.0f, 0.0f));
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity(pivot), joint));
        math::transform original = {};
        original.scale = math::vec3(1.0f, -1.0f, -2.0f);
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(entity(lens), original));
        auto &view = context.camera();
        view.set_look_at(math::vec3(-3.0f, 4.0f, 9.0f), math::vec3(2.0f, 1.0f, 0.0f));
        view.set_vertical_fov(0.71f);
        const auto firstView = view.view_matrix();
        const auto before = resolve_camera(context, lens, {});
        CONJURE_REQUIRE_OK(before);
        const auto prior = before->view.cameraData;
        const auto history = context.undo().size();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const auto place = [&] {
            click(editor, panel, scope, "axis.options");
            click(editor, panel, scope, "camera_to_view");
            editor.pump(2);
        };
        place();
        REQUIRE(context.undo().size() == history + 1);
        const auto first = resolve_camera(context, lens, {});
        CONJURE_REQUIRE_OK(first);
        const auto &picture = first->view;
        CHECK(glm::length(picture.cameraPosition - view.position()) < 1.0e-4f);
        for (int column = 0; column < 4; ++column) {
            CHECK(glm::length(picture.viewFromWorld[column] - firstView[column]) < 1.0e-4f);
        }
        CHECK(picture.cameraData.verticalFovRadians == 0.71f);
        CHECK(picture.cameraData.nearPlane == prior.nearPlane);
        CHECK(picture.cameraData.farPlane == prior.farPlane);
        CHECK(picture.cameraData.orthographicHeight == prior.orthographicHeight);
        CHECK(editor.scene().local_transform_of(entity(lens))->scale == original.scale);
        const auto camera = editor.ok("component.get", core::json::object({{"entity", lens}, {"path", "camera"}}));
        CHECK_FALSE(camera.root()["enabled"].as_bool(true));
        CHECK(context.selection().size() == 2);
        const auto game = game_camera(context, {});
        REQUIRE(game.has_value());
        CHECK(game->view.cameraPosition == math::vec3(0.0f, 0.0f, 10.0f));
        place();
        CHECK(context.undo().size() == history + 1);
        const auto previous = editor.scene().local_transform_of(entity(lens));
        view.set_look_at(math::vec3(7.0f, 4.0f, -1.0f), math::vec3(0.0f));
        view.set_orthographic(true);
        view.set_orthographic_height(13.0f);
        place();
        REQUIRE(context.undo().size() == history + 2);
        const auto second = editor.scene().local_transform_of(entity(lens));
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity(lens)) == previous);
        const auto restored = resolve_camera(context, lens, {});
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored->view.cameraData == picture.cameraData);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().local_transform_of(entity(lens)) == original);
        const auto initial = resolve_camera(context, lens, {});
        CONJURE_REQUIRE_OK(initial);
        CHECK(initial->view.cameraData == prior);
        view.set_look_at(math::vec3(12.0f), math::vec3(0.0f));
        (void) editor.ok("history.redo");
        CHECK(editor.scene().local_transform_of(entity(lens)) == previous);
        (void) editor.ok("history.redo");
        CHECK(editor.scene().local_transform_of(entity(lens)) == second);
        const auto redone = resolve_camera(context, lens, {});
        CONJURE_REQUIRE_OK(redone);
        CHECK(redone->view.cameraData.projection == renderer::projection_type::ORTHOGRAPHIC);
        CHECK(redone->view.cameraData.orthographicHeight == 13.0f);
        CHECK(redone->view.cameraData.verticalFovRadians == 0.71f);
    }

    TEST_CASE("viewport_panel - View Options puts both actions in reach in 3D and 2D [kit_visual]") {
        SUBCASE("Scene View") {
            compare_view_options({.name = "menus/view_options"});
        }
        SUBCASE("narrow window") {
            compare_view_options({.name = "menus/view_options_narrow", .narrow = true});
        }
        SUBCASE("2D locks the lens controls above them") {
            compare_view_options({.name = "menus/view_options_2d", .twoD = true});
        }
    }

    TEST_CASE("viewport_panel - View Options names the object under each action on hover [kit_visual]") {
        SUBCASE("align") {
            compare_view_options({
              .name = "menus/view_options_move", .hover = "camera_to_view", .explanation = "Moves Main",
            });
        }
        SUBCASE("Play") {
            compare_view_options({
              .name = "menus/view_options_play", .hover = "play_from_here",
              .explanation = "Places Main for this Play. Scripts can move it.",
            });
        }
    }

    TEST_CASE("viewport_panel - View Options dims unavailable actions and gives each reason [kit_visual]") {
        SUBCASE("align") {
            compare_view_options({
              .name = "menus/view_options_no_camera", .camera = false, .hover = "camera_to_view",
              .explanation = "Select a camera or enable one.",
            });
        }
        SUBCASE("Play") {
            compare_view_options({
              .name = "menus/view_options_no_start", .camera = false, .hover = "play_from_here",
              .explanation = "Enable a Character Controller or a game camera, or select a player with a Rigid Body.",
            });
        }
    }

    TEST_CASE("viewport_panel - pointer clicks reach the two distinct View Options actions in narrow 2D") {
        editor_test::headless_editor editor = {};
        add_game_camera(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        auto &context = editor.context();
        context.camera().set_look_at(math::vec3(3.0f, 4.0f, 15.0f), math::vec3(3.0f, 4.0f, 0.0f));
        const auto position = [&] {
            const auto pose = editor.scene().local_transform_of(editor.scene().find_path("Main"));
            REQUIRE(pose.has_value());
            return pose->position;
        };
        const auto before = position();
        const auto depth = context.undo().cursor();
        view_options_frame menu{editor};
        menu.scope.set_display_size(math::vec2(360.0f, 600.0f));
        menu.open();
        CHECK(recorded("##axis.fov").has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(recorded("camera_to_view").has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(recorded("play_from_here").has(kit::item_state_flags::DISABLED));
        SUBCASE("align makes a single undoable edit") {
            menu.press("camera_to_view");
            CHECK(context.play().is_editing());
            CHECK(position() == math::vec3(3.0f, 4.0f, before.z));
            CHECK(context.undo().cursor() == depth + 1);
            (void) editor.ok("history.undo");
            CHECK(position() == before);
        }
        SUBCASE("Play uses that view only for the session") {
            menu.press("play_from_here");
            REQUIRE(context.play().state() == play_state::PLAYING);
            CHECK(position() == math::vec3(3.0f, 4.0f, before.z));
            (void) editor.ok("play.stop");
            CHECK(position() == before);
        }
        CHECK(menu.panel.pick_count() == 0);
        CHECK(context.undo().cursor() == depth);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("viewport_panel - View Options names the selected Rigid Body or explains its missing solid") {
        editor_test::headless_editor editor = {};
        add_game_camera(editor);
        const auto player = editor.create_entity("Marble");
        (void) editor.ok("component.add", core::json::object({{"entity", player}, {"type", "rigid_body"}}));
        bool solid = false;
        SUBCASE("solid") {
            solid = true;
            (void) editor.ok("component.add", core::json::object({{"entity", player}, {"type", "sphere_collider"}}));
        }
        SUBCASE("no collider") {}
        editor.context().selection().set(guids_of(player));
        view_options_frame menu{editor};
        menu.open();
        CHECK(recorded("play_from_here").has(kit::item_state_flags::DISABLED) == !solid);
        menu.hover("play_from_here", solid ? "Places Marble for this Play. Scripts can move it." :
          "Add an enabled solid collider to the selected Rigid Body to play from here.");
    }

    TEST_CASE("viewport_panel - View Options distinguishes the camera from a character start") {
        editor_test::headless_editor editor = {};
        add_game_camera(editor);
        const auto player = editor.create_entity("Scout");
        const auto other = editor.create_entity("Guard");
        for (const auto &id : {player, other}) {
            (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "character_controller"}}));
        }
        bool selected = false;
        SUBCASE("one selected") {
            selected = true;
            editor.context().selection().set(guids_of(player));
        }
        SUBCASE("ambiguous") {
            editor.context().selection().clear();
        }
        view_options_frame menu{editor};
        menu.open();
        CHECK_FALSE(recorded("camera_to_view").has(kit::item_state_flags::DISABLED));
        menu.hover("camera_to_view", "Moves Main");
        CHECK(recorded("play_from_here").has(kit::item_state_flags::DISABLED) == !selected);
        menu.hover("play_from_here", selected ? "Places Scout for this Play. Scripts can move it." :
          "Select one character with an enabled Character Controller to play from here.");
    }
#endif

    TEST_CASE("viewport_panel - each locked View Options action explains itself without acting") {
        editor_test::headless_editor_options options = {};
        bool playing = false;
        bool pause = false;
        std::string_view moveHint = "Select a camera or enable one.";
        std::string_view playHint =
          "Enable a Character Controller or a game camera, or select a player with a Rigid Body.";
        SUBCASE("no camera or controller") {}
        SUBCASE("Safe Mode") {
            options.safeMode = true;
            moveHint = "Leave Safe Mode to move a camera.";
            playHint = "Leave Safe Mode to play.";
        }
        SUBCASE("in a Play session") {
            playing = true;
            moveHint = "Stop Play to move a camera.";
            playHint = "Stop Play first.";
            SUBCASE("running") {}
            SUBCASE("paused") {
                pause = true;
            }
        }
        editor_test::headless_editor editor(options);
        auto &context = editor.context();
        if (options.safeMode || playing) {
            add_game_camera(editor);
        }
        if (playing) {
            (void) editor.ok("play.start");
            if (pause) {
                (void) editor.ok("play.pause");
            }
        }
        const auto state = context.play().state();
        const auto depth = context.undo().cursor();
        const auto before = editor.serialised_scene();
        view_options_frame menu{editor};
        menu.open();
        const auto refuse = [&](std::string_view key, std::string_view reason) {
            CAPTURE(key);
            CHECK(recorded(key).has(kit::item_state_flags::DISABLED));
            CHECK(recorded(key).text == kit::colour_token::DISABLED_TEXT);
            menu.hover(key, reason);
            menu.press(key);
            CHECK(context.play().state() == state);
            CHECK(context.undo().cursor() == depth);
            CHECK(editor.serialised_scene() == before);
        };
        refuse("camera_to_view", moveHint);
        refuse("play_from_here", playHint);
        if (playing) {
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("viewport_panel - two selected cameras use the Play winner and keep its 2D depth") {
        editor_test::headless_editor editor = {};
        const auto other = editor.create_entity("Other");
        (void) editor.ok("component.add", core::json::object({{"entity", other}, {"type", "camera"}}));
        const auto main = editor.create_entity("Winner");
        (void) editor.ok("component.add", core::json::object({
          {"entity", main}, {"type", "camera"}, {"value", core::json::object({{"isMain", true}, {"priority", 9}})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", main}, {"position", core::json::array({1, 2, 42})},
        }));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other, main})}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        auto &view = editor.context().camera();
        view.set_look_at(math::vec3(3.0f, 4.0f, 10.0f), math::vec3(3.0f, 4.0f, 0.0f));
        view.set_orthographic_height(27.0f);
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        click(editor, panel, scope, "axis.options");
        click(editor, panel, scope, "camera_to_view");
        editor.pump(2);
        const auto chosen = game_camera(editor.context(), {});
        REQUIRE(chosen.has_value());
        CHECK(chosen->entity == editor.scene().find_guid(*core::uuid::parse(main)));
        CHECK(chosen->view.cameraPosition == math::vec3(3.0f, 4.0f, 42.0f));
        CHECK(chosen->view.cameraData.projection == renderer::projection_type::ORTHOGRAPHIC);
        CHECK(chosen->view.cameraData.orthographicHeight == 27.0f);
        CHECK(position_x(editor, other) == 0.0f);
    }

    TEST_CASE("viewport_panel - camera menus name and move their own target among selected cameras") {
        editor_test::headless_editor editor = {};
        const auto lens = editor.create_entity("Lens");
        const auto main = editor.create_entity("Winner");
        (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
        (void) editor.ok("component.add", core::json::object({
          {"entity", main}, {"type", "camera"}, {"value", core::json::object({{"isMain", true}, {"priority", 9}})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", main}, {"position", core::json::array({25, 0, 0})},
        }));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({lens, main})}}));
        place_level_camera(editor);
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        bool options = false;
        SUBCASE("View Options uses the Play camera") {
            options = true;
            click(editor, panel, scope, "axis.options");
        }
        SUBCASE("the Scene menu uses the picked camera") {
            scope.set_mouse(picture_of(panel).centre(), false);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
        }
        REQUIRE(editor.context().selection().size() == 2);
        scope.set_mouse(recorded("camera_to_view").bounds.centre(), false);
        for (i32 frame = 0; frame < 41; ++frame) {
            draw();
        }
        CHECK(find_text(kit::widget_kind::LABEL, options ? "Moves Winner" : "Moves Lens") != nullptr);
        click(editor, panel, scope, "camera_to_view");
        const auto pose = editor.scene().local_transform_of(editor.scene().find_guid(*core::uuid::parse(lens)));
        REQUIRE(pose.has_value());
        CHECK(pose->position.z == (options ? 0.0f : 10.0f));
        CHECK(position_x(editor, main) == (options ? 0.0f : 25.0f));
        CHECK(editor.context().selection().size() == 2);
    }

    TEST_CASE("play.start - a waiting Play from Here cannot move a new target or leak into ordinary Play") {
        const editor_test::busy_clock busy = {};
        editor_test::headless_editor editor(editor_test::one_worker_options());
        const auto lens = editor.create_entity("Lens");
        (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
        auto &context = editor.context();
        auto &imports = context.imports();
        imports.set_clock(&busy);
        editor_test::put_off_pictures(editor, 4);
        REQUIRE(imports.running());
        CHECK(editor.fail("play.start", core::json::object({{"fromHere", true}})) == protocol_error_code::BUSY);
        editor::ui::support::start_play_from_here(context);
        REQUIRE(imports.has_waiting_action());
        bool valid = false;
        SUBCASE("unchanged") {
            valid = true;
        }
        SUBCASE("aim changed") {
            context.camera().set_look_at(math::vec3(9.0f, 2.0f, 3.0f), math::vec3(0.0f));
        }
        SUBCASE("new main camera") {
            const auto other = editor.create_entity("New");
            (void) editor.ok("component.add", core::json::object({
              {"entity", other}, {"type", "camera"}, {"value", core::json::object({{"isMain", true}, {"priority", 7}})},
            }));
        }
        SUBCASE("cancel") {
            imports.cancel_wait();
        }
        REQUIRE(editor_test::pump_until(editor, [&] { return !imports.running() && !imports.has_waiting_action(); }));
        imports.set_clock(nullptr);
        if (valid) {
            REQUIRE(context.play().state() == play_state::PLAYING);
            const auto placed = editor.scene().find_guid(core::uuid::parse(lens).value());
            CHECK(editor.scene().local_transform_of(placed)->position == context.camera().position());
            (void) editor.ok("play.stop");
        }
        REQUIRE(context.play().is_editing());
        editor::ui::support::start_play(context);
        CHECK(context.play().state() == play_state::PLAYING);
        const auto entity = editor.scene().find_guid(core::uuid::parse(lens).value());
        CHECK(editor.scene().local_transform_of(entity)->position == math::vec3(0.0f));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - Play from Here identifies its camera and refuses a stale menu") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        add_game_camera(editor);
        context.camera().set_look_at(math::vec3(4.0f, 1.0f, 5.0f), math::vec3(0.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        click(editor, panel, scope, "axis.options");
        REQUIRE_FALSE(recorded("play_from_here").has(kit::item_state_flags::DISABLED));
        scope.set_mouse(recorded("play_from_here").bounds.centre(), false);
        for (i32 frame = 0; frame < 41; ++frame) {
            draw_pinned(editor, panel, scope);
        }
        const auto &items = record();
        CHECK(std::ranges::any_of(items.items(), [&](const auto &item) {
            return item.kind == kit::widget_kind::LABEL && items.text_of(item).starts_with("Places Main");
        }));
        SUBCASE("click and stop") {
            click(editor, panel, scope, "play_from_here");
            REQUIRE(context.play().state() == play_state::PLAYING);
            const auto lens = editor.scene().find_path("Main");
            CHECK(editor.scene().local_transform_of(lens)->position == math::vec3(4, 1, 5));
            (void) editor.ok("play.stop");
            const auto restored = editor.scene().find_path("Main");
            CHECK(editor.scene().local_transform_of(restored)->position == math::vec3(0, 0, 10));
        }
        SUBCASE("another camera wins before the click") {
            const auto other = editor.create_entity("New");
            (void) editor.ok("component.add", core::json::object({
              {"entity", other}, {"type", "camera"}, {"value", core::json::object({{"isMain", true}, {"priority", 9}})},
            }));
            draw_pinned(editor, panel, scope);
            CHECK(recorded("play_from_here").has(kit::item_state_flags::DISABLED));
            click(editor, panel, scope, "play_from_here");
            CHECK(context.play().is_editing());
            CHECK(position_x(editor, other) == 0.0f);
        }
    }

    TEST_CASE("viewport_panel - a Scene right click aligns the camera that was picked") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Lens");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        place_level_camera(editor);
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        scope.set_mouse(picture_of(panel).centre(), false);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        REQUIRE(editor.context().selection().primary().to_string() == camera);
        click(editor, panel, scope, "camera_to_view");
        const auto pose = editor.scene().local_transform_of(editor.scene().find_guid(*core::uuid::parse(camera)));
        REQUIRE(pose.has_value());
        CHECK(pose->position == math::vec3(0.0f, 0.0f, 10.0f));
    }

    TEST_CASE("viewport_panel - camera alignment refuses a missing or stale target, locked edit or collapsed rig") {
        editor_test::headless_editor_options options = {};
        bool missing = false;
        bool singular = false;
        bool playing = false;
        bool paused = false;
        bool stale = false;
        bool oversized = false;
        SUBCASE("Safe Mode") {
            options.safeMode = true;
        }
        SUBCASE("no camera") {
            missing = true;
        }
        SUBCASE("singular parent") {
            singular = true;
        }
        SUBCASE("Play") {
            playing = true;
        }
        SUBCASE("paused") {
            paused = true;
        }
        SUBCASE("selection changed") {
            stale = true;
        }
        SUBCASE("too large for Undo even with warnings off") {
            oversized = true;
        }
        editor_test::headless_editor editor(options);
        auto &context = editor.context();
        const auto rig = editor.create_entity("Rig");
        const auto lens = editor.create_entity("Lens", rig);
        if (!missing) {
            (void) editor.ok("component.add", core::json::object({{"entity", lens}, {"type", "camera"}}));
        }
        if (singular) {
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", rig}, {"scale", core::json::array({1, 0, 1})},
            }));
        }
        if (stale) {
            add_game_camera(editor);
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({lens})}}));
        }
        if (playing || paused) {
            (void) editor.ok("play.start");
            if (paused) {
                (void) editor.ok("play.pause");
            }
        }
        if (oversized) {
            context.set_unrecorded_prompt_enabled(true);
            context.user_settings().warnUnrecorded = false;
            context.undo().set_size_limit(64);
        }
        context.camera().set_look_at(math::vec3(5.0f, 0.0f, 4.0f), math::vec3(0.0f));
        editor.pump(2);
        const usize history = context.undo().size();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        click(editor, panel, scope, "axis.options");
        if (stale) {
            (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({"Main"})}}));
            draw_pinned(editor, panel, scope);
        }
        CHECK(recorded("camera_to_view").has(kit::item_state_flags::DISABLED) == !oversized);
        click(editor, panel, scope, "camera_to_view");
        CHECK(position_x(editor, lens) == 0.0f);
        CHECK(context.undo().size() == history);
        if (stale) {
            CHECK(position_x(editor, editor.context().selection().primary().to_string()) == 0.0f);
        }
        if (playing || paused) {
            (void) editor.ok("play.stop");
        }
    }
#endif

    TEST_CASE("viewport_panel - View Options changes only the chosen setting across two editors") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.set_keeps_column_widths(true);
        const auto &folder = context.user_config_directory();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const usize history = context.undo().size();
        const auto open = [&] {
            const auto target = recorded("axis.options").bounds;
            CHECK(recorded_text("axis.options") == "View Options");
            CHECK(target.width() >= 16.0f);
            CHECK(target.height() >= 16.0f);
            scope.set_mouse(target.centre(), false);
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            scope.set_mouse(target.centre(), true);
            draw_pinned(editor, panel, scope);
            scope.set_mouse(target.centre(), false);
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            REQUIRE(has_recorded("axis.smooth"));
            CHECK(panel.pick_count() == 0);
        };
        open();
        CONJURE_REQUIRE_OK(update_user_settings(folder, [](editor_user_settings &settings) {
            settings.matchGameExposure = false;
        }));
        click(editor, panel, scope, "axis.smooth");
        CHECK_FALSE(context.user_settings().smoothViewChange);
        open();
        click(editor, panel, scope, "axis.ortho");
        CHECK_FALSE(context.user_settings().orthoOnAxisSelect);
        open();
        click(editor, panel, scope, "axis.fixed");
        CHECK_FALSE(context.user_settings().sameSizeIcons);
        const auto saved = load_user_settings(folder).settings;
        CHECK_FALSE(saved.smoothViewChange);
        CHECK_FALSE(saved.orthoOnAxisSelect);
        CHECK_FALSE(saved.sameSizeIcons);
        CHECK_FALSE(saved.matchGameExposure);
        CHECK(context.undo().size() == history);
    }

    TEST_CASE("viewport_panel - 2D locks the three camera choices and leaves icon sizing active") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        click(editor, panel, scope, "axis.options");
        // These settings belong to the panel, never to one of the scene's cameras.
        CHECK(find_text(kit::widget_kind::LABEL, "Scene View") != nullptr);
        CHECK(find_text(kit::widget_kind::LABEL, "Camera") == nullptr);
        for (const auto key : {"axis.smooth", "axis.ortho", "##axis.fov"}) {
            CAPTURE(key);
            CHECK(recorded(key).has(kit::item_state_flags::DISABLED));
        }
        for (const auto key : {"axis.fixed", "axis.slider", "##axis.size"}) {
            CAPTURE(key);
            CHECK_FALSE(recorded(key).has(kit::item_state_flags::DISABLED));
        }
        click(editor, panel, scope, "axis.smooth");
        CHECK(editor.context().user_settings().smoothViewChange);
        click(editor, panel, scope, "axis.fixed");
        CHECK_FALSE(editor.context().user_settings().sameSizeIcons);
    }

    TEST_CASE("viewport_panel - View Options edits the Scene angle and limits the percent drag") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        context.set_keeps_column_widths(true);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        click(editor, panel, scope, "axis.options");
        draw();
        const auto enter = [&](std::string_view key, const char *value) {
            ImGui::ActivateItemByID(recorded(key).id);
            ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
            draw();
            draw();
            ImGuiIO &io = ImGui::GetIO();
            io.AddInputCharactersUTF8(value);
            draw();
            io.AddKeyEvent(ImGuiKey_Enter, true);
            draw();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            draw();
        };
        enter("##axis.fov", "84");
        CHECK(math::degrees(context.camera().vertical_fov()) == doctest::Approx(84.0f));
        enter("##axis.size", "125");
        CHECK(context.user_settings().sceneIconSize == 125);
        const auto track = recorded("axis.slider").bounds;
        const auto move = [&](f32 x, bool held) {
            scope.set_mouse(math::vec2(x, track.centre().y), held);
            draw();
        };
        move(track.centre().x, false);
        move(track.centre().x, true);
        move(track.min.x - 1.0f, true);
        CHECK(context.user_settings().sceneIconSize == 25);
        move(track.max.x + 1.0f, true);
        CHECK(context.user_settings().sceneIconSize == 300);
        const auto &folder = context.user_config_directory();
        CHECK(load_user_settings(folder).settings.sceneIconSize == 125);
        move(track.max.x + 1.0f, false);
        CHECK(load_user_settings(folder).settings.sceneIconSize == 300);
    }

    TEST_CASE("viewport_panel - the centre dot flips the axis immediately when smoothing is off") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        editor.context().user_settings().smoothViewChange = false;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto draw = [&] { draw_pinned(editor, panel, scope); };
        draw();
        draw();
        const auto centre = recorded("axis.flip").bounds.centre();
        for (const f32 z : {-10.0f, 10.0f}) {
            scope.set_mouse(centre, false);
            draw();
            draw();
            scope.set_mouse(centre, true);
            draw();
            scope.set_mouse(centre, false);
            draw();
            CHECK(editor.context().camera().position().z == doctest::Approx(z));
            CHECK(editor.context().camera().is_orthographic());
            CHECK(panel.pick_count() == 0);
        }
    }

    TEST_CASE("viewport_panel - a click on a ball of the view-axes disc turns the 3D camera to look along its axis") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        // The editor camera's default place, every axis across the view.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({6.0f, 6.0f, 6.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::record_item &ball = recorded("axis.y");
        CHECK(ball.kind == kit::widget_kind::BUTTON);
        CHECK(recorded_text("axis.y") == "Look along the Y axis");
        CHECK(ball.fill == kit::colour_token::AXIS_Y);
        const math::vec2 at = ball.bounds.centre();
        const f32 distance = glm::length(editor.context().camera().position());
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(at, false);
            draw_pinned(editor, panel, scope);
        }
        // Hovered: a ring in strong around it; the surface under it no longer hovered, so no pick follows the click.
        CHECK(recorded("axis.y").has(kit::item_state_flags::HOVERED));
        CHECK(vertices_in(panel, token(kit::colour_token::STRONG), ball.bounds.inset(-1.0f)) > 0);
        scope.set_mouse(at, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(at, false);
        draw_pinned(editor, panel, scope);
        for (int frame = 0; frame < 24; ++frame) {
            draw_pinned(editor, panel, scope);
        }
        const math::vec3 position = editor.context().camera().position();
        CHECK(position.x == doctest::Approx(0.0f).epsilon(1.0e-4));
        CHECK(position.y == doctest::Approx(distance).epsilon(1.0e-4));
        CHECK(position.z == doctest::Approx(0.0f).epsilon(1.0e-4));
        CHECK(glm::length(editor.context().camera().target()) < 1.0e-4f);
        CHECK(panel.pick_count() == 0);
        // Seen from +Y the Y letter gives way to the opposite-side button.
        CHECK_FALSE(has_recorded("axis.y"));
        CHECK(has_recorded("axis.flip"));
        CHECK(has_recorded("axis.x"));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - a ball of the view-axes disc shows the hand, and nothing under a window over it") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({6.0f, 6.0f, 6.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        // The panel pinned to the display, then, when 'cover' is given, a window over that rectangle: a floating
        // panel or a popup over the Scene view.
        const auto draw = [&](const std::optional<kit::rect> &cover) {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame frame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f), ImGuiCond_Always);
                panel.draw(editor.context());
                if (cover.has_value()) {
                    ImGui::SetNextWindowPos(ImVec2(cover->min.x, cover->min.y), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(cover->width(), cover->height()), ImGuiCond_Always);
                    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
                    (void) ImGui::Begin("Over the Scene view", nullptr, flags);
                    ImGui::End();
                }
            }
            scope.end_frame();
        };
        draw(std::nullopt);
        draw(std::nullopt);
        const kit::rect ball = recorded("axis.y").bounds;
        scope.set_mouse(ball.centre(), false);
        for (int frame = 0; frame < 3; ++frame) {
            draw(std::nullopt);
        }
        CHECK(recorded("axis.y").has(kit::item_state_flags::HOVERED));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        const kit::rect over = ball.inset(-20.0f);
        for (int frame = 0; frame < 3; ++frame) {
            draw(over);
        }
        CHECK_FALSE(recorded("axis.y").has(kit::item_state_flags::HOVERED));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        // Away from the disc, over the picture: the arrow, the camera's.
        scope.set_mouse(math::vec2(200.0f, 300.0f), false);
        for (int frame = 0; frame < 2; ++frame) {
            draw(std::nullopt);
        }
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("viewport_panel - where two balls of the view-axes disc overlap, the one drawn on top takes the click") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const testing::log_capture logs;
        // Yaw near 135 degrees, low pitch: X points away from the viewer, Z towards it, their tips 6.5 px apart.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({-6.0f, 2.0f, 6.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const view_axes_layout layout =
          arrange_view_axes(editor.context().camera().view_matrix(), picture_of(panel), kit::current()->tokens());
        const view_axis &xAxis = layout.axes[static_cast<usize>(gizmo_axis::X)];
        const view_axis &zAxis = layout.axes[static_cast<usize>(gizmo_axis::Z)];
        REQUIRE(zAxis.towardViewer > xAxis.towardViewer);
        // Z is drawn after X, so on top; the centre of the Z ball lies inside the X ball's square.
        const auto drawn_at = [&layout](gizmo_axis axis) {
            return std::find(layout.drawOrder.begin(), layout.drawOrder.end(), static_cast<u8>(axis)) -
              layout.drawOrder.begin();
        };
        REQUIRE(drawn_at(gizmo_axis::Z) > drawn_at(gizmo_axis::X));
        const math::vec2 at = recorded("axis.z").bounds.centre();
        REQUIRE(recorded("axis.x").bounds.contains(at));
        const f32 distance = glm::length(editor.context().camera().position());
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(at, false);
            draw_pinned(editor, panel, scope);
        }
        CHECK(recorded("axis.z").has(kit::item_state_flags::HOVERED));
        CHECK_FALSE(recorded("axis.x").has(kit::item_state_flags::HOVERED));
        scope.set_mouse(at, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(at, false);
        draw_pinned(editor, panel, scope);
        for (int frame = 0; frame < 24; ++frame) {
            draw_pinned(editor, panel, scope);
        }
        // Looking along Z, from its positive side.
        const math::vec3 position = editor.context().camera().position();
        CHECK(std::abs(position.x) < 1.0e-3f);
        CHECK(std::abs(position.y) < 1.0e-3f);
        CHECK(position.z == doctest::Approx(distance).epsilon(1.0e-4));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("viewport_panel - a camera whose planes make no box draws no frame and never asserts") {
        // far at or before near: reflection bounds each plane alone, so the Inspector, an agent or a script can set it.
        // renderer::clip_from_view asserts on such a camera; the Scene view must not hand it one.
        editor_test::headless_editor editor = {};
        const std::string camera = editor.create_entity("Main");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", camera},
            {"type", "camera"},
            {"value", core::json::object({
              {"cameraData", core::json::object({
                {"projection", "ORTHOGRAPHIC"},
                {"orthographicHeight", 10.0f},
                {"nearPlane", 2000.0f},
                {"farPlane", 1000.0f},
              })},
            })},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", camera}, {"position", core::json::array({0.0f, 0.0f, 10.0f})}})
        );
        editor.pump(2);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        {
            testing::expect_assert guard = {};
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            CHECK(guard.count() == 0);
        }
        CHECK_FALSE(panel.camera_frame_drawn());
        CHECK_FALSE(has_recorded(viewport_panel::CAMERA_FRAME_KEY));
        // Far just short of near, and equal to it: no box either.
        for (const f32 far : {0.05f, 0.1f}) {
            CAPTURE(far);
            (void) editor.ok(
              "component.set",
              core::json::object({
                {"entity", camera},
                {"path", "camera.cameraData"},
                {"value", core::json::object({
                  {"projection", "ORTHOGRAPHIC"},
                  {"orthographicHeight", 10.0f},
                  {"nearPlane", 0.1f},
                  {"farPlane", far},
                })},
              })
            );
            editor.pump(1);
            testing::expect_assert guard = {};
            draw_pinned(editor, panel, scope);
            CHECK(guard.count() == 0);
            CHECK_FALSE(panel.camera_frame_drawn());
        }
        // Made valid again, its frame is back.
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", camera}, {"path", "camera.cameraData.farPlane"}, {"value", 1000.0f}})
        );
        editor.pump(1);
        draw_pinned(editor, panel, scope);
        CHECK(panel.camera_frame_drawn());
    }

    TEST_CASE("viewport_panel - a camera frame the 3D view turns is labelled at its own top left corner") {
        editor_test::headless_editor editor = {};
        const std::string camera = editor.create_entity("Main");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", camera},
            {"type", "camera"},
            {"value", core::json::object({
              {"cameraData", core::json::object({{"projection", "ORTHOGRAPHIC"}, {"orthographicHeight", 10.0f}})},
            })},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", camera}, {"position", core::json::array({0.0f, 0.0f, 10.0f})}})
        );
        editor.pump(2);
        // A perspective editor camera to the side of the game camera: the frame shows as a turned quadrilateral.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({24.0f, -16.0f, 32.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.camera_frame_drawn());
        const kit::rect picture = picture_of(panel);
        const kit::rect dashes = bounds_in(panel, token(kit::colour_token::FRAME), picture);
        REQUIRE_FALSE(dashes.empty());
        // Named as an upright frame is, above its own top left corner. From down here on the right its top rises to the
        // right, so the rectangle around it starts far above that corner.
        REQUIRE(has_recorded(viewport_panel::CAMERA_FRAME_KEY));
        // editor UX round 2, item 9: the camera's name alone.
        CHECK(recorded_text(viewport_panel::CAMERA_FRAME_KEY) == "Main");
        const kit::record_item &label = recorded(viewport_panel::CAMERA_FRAME_KEY);
        CHECK(label.role == kit::type_role::CAPTION);
        CHECK(label.text == kit::colour_token::FRAME);
        const f32 reach = 40.0f;
        const kit::rect corner = bounds_in(
          panel,
          token(kit::colour_token::FRAME),
          kit::rect{math::vec2(dashes.min.x, dashes.min.y), math::vec2(dashes.min.x + reach, dashes.max.y)}
        );
        REQUIRE_FALSE(corner.empty());
        CHECK(corner.min.y > dashes.min.y + reach);
        CHECK(label.bounds.max.y <= corner.min.y + reach);
        CHECK(label.bounds.max.y >= corner.min.y - reach);
        CHECK(label.bounds.min.y > dashes.min.y);
        CHECK(std::abs(label.bounds.max.x - dashes.min.x) <= reach);
    }

    TEST_CASE("viewport_panel - the game camera's frame, dashed in frame, with its label, for an orthographic camera") {
        editor_test::headless_editor editor = {};
        const std::string camera = editor.create_entity("Main");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", camera},
            {"type", "camera"},
            {"value", core::json::object({
              {"cameraData", core::json::object({{"projection", "ORTHOGRAPHIC"}, {"orthographicHeight", 10.0f}})},
            })},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", camera}, {"position", core::json::array({0.0f, 0.0f, 10.0f})}})
        );
        editor.pump(2);
        // The editor's 2D view shows 20 units of height: the game's 10 are half the picture.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
            {"orthographicHeight", 20.0f},
          })
        );
        f32 aspect = 1600.0f / 900.0f;
        SUBCASE("a picture that fills the window") {}
        SUBCASE("a portrait picture") {
            const core::json::document ratio = core::json::object({{"aspect_ratio", "9:16"}});
            (void) editor.ok(
              "project.set_settings",
              core::json::object({{"settings", core::json::object({{"window", ratio}})}})
            );
            aspect = 9.0f / 16.0f;
        }
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.camera_frame_drawn());
        const kit::rect picture = picture_of(panel);
        // The game's window shape is the project's (1600 x 900 by default), or its aspect ratio.
        const f32 height = picture.height() * 0.5f;
        const f32 width = height * aspect;
        const math::vec2 frameSize(width, height);
        const kit::rect expected = kit::rect::at(picture.centre() - frameSize * 0.5f, frameSize);
        const kit::rect dashes = bounds_in(panel, token(kit::colour_token::FRAME), picture);
        CHECK(std::abs(dashes.min.x - expected.min.x) <= 1.0f);
        CHECK(std::abs(dashes.min.y - expected.min.y) <= 1.0f);
        // The last dash of an edge may stop up to a dash and a gap (3 + 3 px) short of the corner.
        CHECK(dashes.max.x >= expected.max.x - 7.0f);
        CHECK(dashes.max.x <= expected.max.x + 1.0f);
        CHECK(dashes.max.y >= expected.max.y - 7.0f);
        CHECK(vertices_in(panel, token(kit::colour_token::FRAME), picture) > 40);
        // Its label above the frame's top-left corner in CAPTION, frame's colour, naming the camera's entity (editor
        // UX round 2, item 9: its name alone, no projection or height).
        const kit::record_item &label = recorded(viewport_panel::CAMERA_FRAME_KEY);
        CHECK(recorded_text(viewport_panel::CAMERA_FRAME_KEY) == "Main");
        CHECK(label.role == kit::type_role::CAPTION);
        CHECK(label.text == kit::colour_token::FRAME);
        CHECK(label.bounds.min.x == doctest::Approx(expected.min.x).epsilon(0.01));
        CHECK(label.bounds.max.y <= expected.min.y);
        // Renamed, the label follows; without a name it reads as the entity's short guid, as the Hierarchy's row.
        (void) editor.ok("entity.rename", core::json::object({{"entity", camera}, {"name", "Overhead"}}));
        draw_pinned(editor, panel, scope);
        // editor UX round 2, item 9: the name alone.
        CHECK(recorded_text(viewport_panel::CAMERA_FRAME_KEY) == "Overhead");
        const std::optional<core::uuid> cameraGuid = core::uuid::parse(camera);
        REQUIRE(cameraGuid.has_value());
        CONJURE_REQUIRE_OK(editor.scene().set_name(editor.scene().find_guid(*cameraGuid), core::string_id()));
        draw_pinned(editor, panel, scope);
        // editor UX round 2, item 9: an unnamed camera reads exactly as its short guid (display::short_guid).
        std::array<char, display::SHORT_GUID_TEXT> guidText = {};
        CHECK(recorded_text(viewport_panel::CAMERA_FRAME_KEY) == display::short_guid(guidText, *cameraGuid));
        CHECK(recorded_text(viewport_panel::CAMERA_FRAME_KEY) == camera.substr(0, 8) + "\xE2\x80\xA6");
        // The frame is a gizmo: with Gizmos off it is not drawn, its label neither; on again, it is back.
        editor.context().debug_draw().gizmos = false;
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.camera_frame_drawn());
        CHECK_FALSE(has_recorded(viewport_panel::CAMERA_FRAME_KEY));
        CHECK(vertices_in(panel, token(kit::colour_token::FRAME), picture) == 0);
        editor.context().debug_draw().gizmos = true;
        draw_pinned(editor, panel, scope);
        CHECK(panel.camera_frame_drawn());
        // A perspective camera's view is a frustum, which no frame stands for.
        (void) editor.ok(
          "component.set",
          core::json::object({{"entity", camera}, {"path", "camera.cameraData.projection"}, {"value", "PERSPECTIVE"}})
        );
        editor.pump(1);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.camera_frame_drawn());
        CHECK_FALSE(has_recorded(viewport_panel::CAMERA_FRAME_KEY));
    }

#endif

    TEST_CASE("viewport_panel - an overlay that does not fit the picture is left out, so the window never scrolls") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        // editor UX round 2, item 8: Info on, so the stats card and the cursor chip want their room too.
        editor.context().debug_draw().info = true;
        (void) editor.ok("play.start");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        // A panel only a little taller than its strip: the picture is too short for any overlay.
        const math::vec2 tiny(260.0f, 120.0f);
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(math::vec2(100.0f, 110.0f), false);
            draw_at(editor, panel, scope, tiny);
        }
        const kit::rect picture = picture_of(panel);
        CHECK(picture.height() < 80.0f);
        for (const std::string_view key : {
               viewport_panel::STATS_KEY,
               viewport_panel::VIEW_AXES_KEY,
               viewport_panel::CURSOR_KEY,
               // editor UX round 2, item 11: no play banner any more (its key "play" is gone).
             }) {
            CAPTURE(key);
            if (has_recorded(key)) {
                const kit::rect area = recorded(key).bounds;
                CHECK(area.min.x >= picture.min.x);
                CHECK(area.min.y >= picture.min.y);
                CHECK(area.max.x <= picture.max.x);
                CHECK(area.max.y <= picture.max.y);
            }
        }
        CHECK_FALSE(has_recorded(viewport_panel::STATS_KEY));
        CHECK_FALSE(has_recorded(viewport_panel::VIEW_AXES_KEY));
        CHECK(panel_window(panel)->ScrollMax.y == 0.0f);
        // The wheel zooms and never scrolls the window.
        const f32 distance = glm::length(editor.context().camera().position() - editor.context().camera().target());
        ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
        draw_at(editor, panel, scope, tiny);
        CHECK(glm::length(editor.context().camera().position() - editor.context().camera().target()) < distance);
        CHECK(panel_window(panel)->Scroll.y == 0.0f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - viewport_panel a tool chosen during a gizmo drag waits for the drag to end") {
        // ImGuizmo ends a drag only in the handler of the drag's operation: switching to rotate mid-drag left the
        // drag and its undo transaction open, and the entity jumped when the tool came back.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        const usize undoBefore = editor.context().undo().size();
        start_gizmo_drag(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;

        // E with the button still down is ignored: the drag keeps translating.
        io.AddKeyEvent(ImGuiKey_E, true);
        draw_pinned(editor, panel, scope);
        io.AddKeyEvent(ImGuiKey_E, false);
        scope.set_mouse(centre + math::vec2(60.0f, 0.0f), true);
        draw_pinned(editor, panel, scope);
        CHECK(panel.gizmo().is_dragging());
        CHECK(panel.gizmo().operation() == gizmo_operation::TRANSLATE);
        scope.set_mouse(centre + math::vec2(60.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        const f32 moved = position_x(editor, guid);
        CHECK(moved > 0.1f);
        (void) editor.ok("history.undo");

        // The toolbar choosing a tool mid-drag: the drag ends with the tool it began with, the new one follows.
        start_gizmo_drag(editor, panel, scope);
        panel.gizmo().set_operation(gizmo_operation::ROTATE);
        scope.set_mouse(centre + math::vec2(60.0f, 0.0f), true);
        draw_pinned(editor, panel, scope);
        CHECK(panel.gizmo().is_dragging());
        CHECK(panel.gizmo().active_operation() == gizmo_operation::TRANSLATE);
        scope.set_mouse(centre + math::vec2(60.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(panel.gizmo().active_operation() == gizmo_operation::ROTATE);
        const f32 released = position_x(editor, guid);
        CHECK(released == doctest::Approx(moved));
        // Nothing moves once the drag is over, whichever tool is chosen.
        scope.set_mouse(centre + math::vec2(150.0f, 40.0f), false);
        draw_pinned(editor, panel, scope);
        panel.gizmo().set_operation(gizmo_operation::TRANSLATE);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(position_x(editor, guid) == doctest::Approx(released));
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("regression - viewport_panel the wheel and camera drags work over a gizmo handle") {
        // Over a handle the panel submits no input surface, so the gizmo can take the left button; the wheel, F and
        // right or middle drags used to be lost there too.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGuiIO &io = ImGui::GetIO();
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        REQUIRE(panel.gizmo().is_over());
        // No surface while the gizmo has the pointer.
        CHECK_FALSE(has_recorded(viewport_panel::SURFACE_KEY));

        const math::vec3 before = editor.context().camera().position();
        io.AddMouseWheelEvent(0.0f, 1.0f);
        draw_pinned(editor, panel, scope);
        const math::vec3 zoomed = editor.context().camera().position();
        CHECK(glm::length(zoomed - before) > 1.0e-3f);

        // A right drag that starts on the handle turns in place, across the handles and past the panel's edge.
        const math::vec3 oldTarget = editor.context().camera().target();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        const math::vec3 turned = editor.context().camera().target();
        CHECK(glm::length(turned - oldTarget) > 1.0e-3f);
        scope.set_mouse(math::vec2(900.0f, centre.y), false);
        draw_pinned(editor, panel, scope);
        CHECK(glm::length(editor.context().camera().target() - turned) > 1.0e-3f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw_pinned(editor, panel, scope);
        const math::vec3 released = editor.context().camera().target();
        scope.set_mouse(math::vec2(950.0f, centre.y + 30.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK(glm::length(editor.context().camera().target() - released) < 1.0e-6f);
        CONJURE_CHECK_APPROX(editor.context().camera().position(), zoomed);
        // Neither the wheel nor the right button picked or dragged the gizmo.
        CHECK(panel.pick_count() == 0);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("regression - viewport_panel a gizmo handle under the input surface can be dragged") {
        // ImGuizmo starts a drag only on a frame in which no ImGui item is hovered; the surface covering the
        // picture used to be hovered on every frame, so no drag ever started from the mouse.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const usize undoBefore = editor.context().undo().size();
        start_gizmo_drag(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        CHECK(position_x(editor, guid) > 0.1f);
        // The press went to the gizmo, not to picking.
        CHECK(panel.pick_count() == 0);
    }

    TEST_CASE("viewport_panel - with Gizmos off no gizmo shows or takes the pointer, and the outline stays") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        // Autumn: its accent (the outline) is no axis colour (Midnight's is the Z axis's blue, which the gizmo draws).
        use_theme(editor, "Autumn");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        // The gizmo's handles around the selection, away from the view-axes disc (whose balls share the axis colours).
        const kit::rect around = kit::rect::at(centre - math::vec2(150.0f), math::vec2(300.0f));
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        REQUIRE(panel.gizmo().is_over());
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_X), around) > 0);
        CHECK(panel.outline_count() == 1);

        // Off (the strip's Gizmos): the gizmo is gone, so the pointer over the selection's centre is the picture's.
        click(editor, panel, scope, viewport_panel::GIZMOS_KEY);
        REQUIRE_FALSE(editor.context().debug_draw().gizmos);
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        CHECK_FALSE(panel.gizmo().is_over());
        CHECK_FALSE(panel.gizmo().lit_axis().has_value());
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_X), around) == 0);
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_Y), around) == 0);
        // The selection outline is no gizmo: it stays.
        CHECK(panel.outline_count() == 1);
        CHECK(vertices_in(panel, token(kit::colour_token::ACCENT), around) > 0);
        // A press at the centre picks (the sprite under it) instead of starting a drag; nothing moves.
        const u32 picks = panel.pick_count();
        const usize undoBefore = editor.context().undo().size();
        scope.set_mouse(centre, true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), true);
        draw_pinned(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK(panel.pick_count() == picks + 1);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK(position_x(editor, guid) == doctest::Approx(0.0f));
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK(editor.context().selection().contains(guids_of(guid).front()));

        // On again: the gizmo is back under the pointer.
        click(editor, panel, scope, viewport_panel::GIZMOS_KEY);
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            draw_pinned(editor, panel, scope);
        }
        CHECK(panel.gizmo().is_over());
        CHECK(vertices_in(panel, token(kit::colour_token::AXIS_X), around) > 0);
    }

    TEST_CASE("viewport_panel - turning the gizmos off ends a gizmo drag with its transaction") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const usize undoBefore = editor.context().undo().size();
        start_gizmo_drag(editor, panel, scope);
        const f32 moved = position_x(editor, guid);
        CHECK(moved > 0.1f);
        // An agent turns the gizmos off mid-drag (view.debug_draw), the button still down.
        editor.context().debug_draw().gizmos = false;
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre + math::vec2(80.0f, 0.0f), true);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        CHECK(position_x(editor, guid) == doctest::Approx(moved));
        // On again while the button is still held: the press that belonged to the ended drag starts nothing.
        editor.context().debug_draw().gizmos = true;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK(position_x(editor, guid) == doctest::Approx(moved));
        scope.set_mouse(centre + math::vec2(80.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("regression - viewport_panel a gizmo drag ends with its transaction when the panel is hidden") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const usize undoBefore = editor.context().undo().size();
        start_gizmo_drag(editor, panel, scope);
        const f32 moved = position_x(editor, guid);
        CHECK(moved > 0.1f);

        // The tab is switched away with the button still down: draw_contents no longer runs, update() still does,
        // and the next one sees that the window was not drawn.
        hidden_frame(editor, panel, scope);
        hidden_frame(editor, panel, scope);
        CHECK_FALSE(panel.is_shown());
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);

        // Back in front with the button still held: the press that belonged to the ended drag starts nothing.
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre + math::vec2(80.0f, 0.0f), true);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.is_shown());
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(position_x(editor, guid) == doctest::Approx(moved));
        scope.set_mouse(centre + math::vec2(80.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().undo().size() == undoBefore + 1);
        // The undo entry holds the whole drag.
        (void) editor.ok("history.undo");
        CHECK(position_x(editor, guid) == doctest::Approx(0.0f));

        // A new press on the handle drags again.
        start_gizmo_drag(editor, panel, scope);
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("viewport_panel - without a kit context it draws nothing and counts as hidden, so a drag still ends") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        {
            editor_test::ui_kit uiKit;
            start_gizmo_drag(editor, panel, scope);
        }
        REQUIRE(kit::current() == nullptr);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.is_shown());
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("viewport_panel - a gizmo drag pinned during play is in the scene after stop as one undo entry") {
        // The section 10 run of 04_editor.md through the Scene panel's input headless: the gizmo's own transaction
        // and transform commands during play, not protocol stand-ins.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const usize undoBefore = editor.context().undo().size();
        (void) editor.ok("play.start");
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        start_gizmo_drag(editor, panel, scope);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        scope.set_mouse(centre + math::vec2(40.0f, 0.0f), false);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        const f32 moved = position_x(editor, guid);
        CHECK(moved > 0.1f);
        // Play records nothing: the drag's transaction ended empty.
        CHECK(editor.context().undo().size() == undoBefore);
        // The drag's edits are the gizmo's: the Persist panel says so (play_edit_log.h), and the UI's origin is the
        // editor's again after the gizmo drew.
        REQUIRE(editor.context().play().persisted().size() == 1);
        CHECK(editor.context().play().changed_by(editor.context().play().persisted().entries()[0]) ==
          edit_origin::GIZMO);
        CHECK(editor.context().play().ui_origin() == edit_origin::EDITOR);

        const core::json::document stopped = editor.ok("play.stop");
        CHECK(stopped.root()["applied"].as_u64() == 1);
        CHECK(stopped.root()["undoLabel"].as_string() == "Persist from play (1)");
        CHECK(position_x(editor, guid) == doctest::Approx(moved));
        const std::vector<const undo_entry *> history = editor.context().undo().entries();
        REQUIRE(history.size() == undoBefore + 1);
        CHECK(history.back()->label == "Persist from play (1)");
        const auto persistEntries = std::count_if(history.begin(), history.end(), [](const undo_entry *entry) {
            return entry->label == "Persist from play (1)";
        });
        CHECK(persistEntries == 1);
        (void) editor.ok("history.undo");
        CHECK(position_x(editor, guid) == doctest::Approx(0.0f));
        (void) editor.ok("history.redo");
        CHECK(position_x(editor, guid) == doctest::Approx(moved));
    }

    TEST_CASE("viewport_panel - a closed panel ends its drag too") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        start_gizmo_drag(editor, panel, scope);
        panel.set_open(false);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK_FALSE(panel.gizmo().is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("viewport_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1000.0f, 700.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 size(1000.0f, 700.0f);
        draw_at(editor, panel, scope, size);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            use_theme(editor, name);
            for (const f32 scale : {1.0f, 1.5f}) {
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                // Each play state; the selection outlined, the pointer over the picture (the cursor chip), the strip's
                // toggles both ways; Info off and on (editor UX round 2, item 8: the stats card and the cursor chip
                // show only with it on).
                for (const char *command : {"", "play.start", "play.pause"}) {
                    if (std::string_view(command).size() > 0) {
                        (void) editor.ok(command);
                    }
                    editor.context().selection().set(guids_of(guid));
                    for (const char *mode : {"3d", "2d"}) {
                        for (const bool info : {false, true}) {
                            CAPTURE(name);
                            CAPTURE(scale);
                            CAPTURE(command);
                            CAPTURE(mode);
                            CAPTURE(info);
                            editor.context().debug_draw().info = info;
                            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
                            if (std::string_view(mode) == "3d") {
                                (void) editor.ok(
                                  "view.set_camera",
                                  core::json::object({
                                    {"position", core::json::array({0.0f, 6.0f, 10.0f})},
                                    {"target", core::json::array({0.0f, 0.0f, 0.0f})},
                                  })
                                );
                            }
                            scope.set_mouse(panel.rect_min() + math::vec2(60.0f, panel.rect_size().y * 0.5f), false);
                            draw_at(editor, panel, scope, size);
                            probe.reset();
                            draw_at(editor, panel, scope, size);
                            CHECK(kit_test::canary_vertices() == 0);
                            CHECK(probe.stock_items() == 0);
                            CHECK(probe.kit_items() > 10);
                            CHECK(uiKit.kit().canary_warnings() == 0);
                            CHECK(has_recorded(viewport_panel::STATS_KEY) == info);
                            CHECK(has_recorded(viewport_panel::VIEW_AXES_KEY));
                            CHECK(has_recorded(viewport_panel::CURSOR_KEY) == info);
                            // editor UX round 2, item 11: no play banner is ever recorded (its key was "play").
                            CHECK_FALSE(has_recorded("play"));
                            CHECK(panel.outline_count() == 1);
                        }
                    }
                }
                (void) editor.ok("play.stop");
            }
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("viewport_panel - a script outlines the hit shape or every selected shape until release") {
        testing::temp_directory directory("script_shapes");
        editor_test::write_project(directory.path(), "Shapes");
        CONJURE_REQUIRE_OK(directory.write_text("assets/Flight.cs", "class Flight : Conjure.ScriptBehaviour {}"));
        selection_pictures test(directory.path());
        auto &context = test.editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        CONJURE_REQUIRE_OK(database.scan());
        const auto id = database.find_by_path("assets://Flight.cs");
        REQUIRE(id.has_value());
        const auto target = test.add("Target", "sprite");
        const auto other = test.add("Other", "sprite");
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", other}, {"position", core::json::array({2.0f, 0.0f, 0.0f})},
        }));
        context.selection().set(guids_of(other));
        test.frame();
        test.frame();
        const auto centre = picture_of(test.panel).centre();
        const auto hover = [&](math::vec2 point) {
            test.scope.set_mouse(point, true);
            test.draw(id->to_string());
            test.editor.end_frame();
        };
        const auto colour = [](kit::colour_token key) {
            const auto &tone = token(key);
            return core::rgba8{tone.r, tone.g, tone.b, 255};
        };
        // As with a drag from Assets, the press starts outside Scene and cannot start a selection box.
        hover(math::vec2(700.0f, 200.0f));
        hover(centre);
        const auto single = test.request();
        REQUIRE(single != nullptr);
        REQUIRE(single->members.size() == 1);
        CHECK(single->members.front().entityId == test.entity_of(target).index);
        CHECK(single->colour == colour(kit::colour_token::DROP_LINE));
        CHECK(test.panel.outline_count() == 0);
        CHECK(context.selection().primary().to_string() == other);
        hover(math::vec2(700.0f, 200.0f));
        const auto away = test.request();
        REQUIRE(away != nullptr);
        REQUIRE(away->members.size() == 1);
        CHECK(away->members.front().entityId == test.entity_of(other).index);
        CHECK(away->colour == colour(kit::colour_token::ACCENT));
        (void) test.editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({target, other})},
        }));
        hover(centre);
        const auto together = test.request();
        REQUIRE(together != nullptr);
        CHECK(together->members.size() == 2);
        CHECK(together->colour == colour(kit::colour_token::DROP_LINE));
        CHECK(test.panel.outline_count() == 0);

        // A missing mesh mirror cannot contribute to the mask. Only that member gets a box.
        const auto cube = test.add("Crate", "mesh_renderer");
        const auto ids = overlay_pick_components(context.scene());
        auto *mesh = static_cast<renderer::mesh_renderer_component *>(
          context.world().get_raw(test.entity_of(cube), ids.mesh, true)
        );
        REQUIRE(mesh != nullptr);
        mesh->mesh = assets::asset_ref<renderer::mesh_asset>(core::uuid::generate());
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", cube}, {"position", core::json::array({-2.0f, 0.0f, 0.0f})},
        }));
        (void) test.editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({target, other, cube})},
        }));
        hover(centre);
        REQUIRE(test.request() != nullptr);
        CHECK(test.request()->members.size() == 2);
        CHECK(test.panel.outline_count() == 1);
        test.scope.set_mouse(centre, false);
        test.frame();
        const auto released = test.request();
        REQUIRE(released != nullptr);
        CHECK(released->members.size() == 2);
        CHECK(released->colour == colour(kit::colour_token::ACCENT));
    }

    TEST_CASE("viewport_panel - only the Scene picture outlines selected subtrees and keeps undrawn boxes") {
        selection_pictures test = {};
        const std::string parent = test.add("Rig", "light");
        const std::string child = test.add("Body", "sprite", parent);
        const std::string leaf = test.add("Wheel", "sprite", child);
        const std::string other = test.add("Other", "sprite");
        const std::string lamp = test.add("Lamp", "light");
        editor_context &context = test.editor.context();
        context.selection().clear();
        test.frame();
        CHECK(test.request() == nullptr);

        // The leaf joins the rig without being selected. Selecting the body too cannot split the rig.
        (void) test.editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({child, parent, lamp, other})},
        }));
        test.frame();
        const auto outline = test.request();
        REQUIRE(outline != nullptr);
        REQUIRE(outline->members.size() == 3);
        CHECK(std::ranges::is_sorted(outline->members, {}, &renderer::outline_member::entityId));
        const auto group_of = [&](std::string_view guid) {
            const ecs::entity entity = test.entity_of(guid);
            const auto item = std::ranges::find(outline->members, entity.index, &renderer::outline_member::entityId);
            REQUIRE(item != outline->members.end());
            CHECK(item->entityGeneration == entity.generation);
            return item->group;
        };
        const u32 rig = group_of(child);
        const u32 separate = group_of(other);
        CHECK(group_of(leaf) == rig);
        CHECK(std::min(rig, separate) == 1);
        CHECK(std::max(rig, separate) == 2);
        CHECK(test.panel.outline_count() == 0);      // both lights have icon rings
        CHECK(outline->width == doctest::Approx(2.0f));
        const theme_colour &tone = token(kit::colour_token::ACCENT);
        const core::rgba8 expected{tone.r, tone.g, tone.b, 255};
        CHECK(outline->colour == expected);

        // Rendering from the very same camera as the Scene panel, the game camera, or an entity by guid
        // must not carry the selection into a capture.
        for (const std::string &camera : {std::string("editor"), std::string("game"), test.camera}) {
            screenshot_request capture = {};
            capture.camera = camera;
            const auto view = screenshot_view(context, capture, {});
            CONJURE_REQUIRE_OK(view);
            CHECK(view.value().outline == nullptr);
        }
        // A live hierarchy edit changes the next request and leaves the previous picture untouched.
        (void) test.editor.ok("entity.set_enabled", core::json::object({{"entity", child}, {"enabled", false}}));
        test.frame();
        const auto changed = test.request();
        REQUIRE(changed != nullptr);
        REQUIRE(changed->members.size() == 1);
        CHECK(changed->members.front().entityId == test.entity_of(other).index);
        CHECK(changed->members.front().group == 1);
        CHECK(outline->members.size() == 3);
        CHECK(test.panel.outline_count() == 0);      // the rig keeps its ring without drawn children
        context.debug_draw().icons = false;
        test.frame();
        CHECK(test.panel.outline_count() == 0);
        context.debug_draw().icons = true;
        context.selection().set(guids_of(parent));
        test.frame();
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 0);
        context.debug_draw().icons = false;
        test.frame();
        CHECK(test.panel.outline_count() == 0);
    }

    TEST_CASE("viewport_panel - the silhouette reaches past the box visit limit for a parent and individual picks") {
        selection_pictures test = {};
        const std::string root = test.add("Group", {});
        constexpr u32 COUNT = static_cast<u32>(MAX_SELECTION_VISITS) + 1;
        const auto made = test.editor.ok("entity.create_many", core::json::object({
          {"count", COUNT},
          {"parent", root},
          {"components", core::json::object({{"sprite", core::json::document::object()}})},
        }));
        selection_set &selection = test.editor.context().selection();
        selection.set(guids_of(root));
        test.frame();
        const auto together = test.request();
        REQUIRE(together != nullptr);
        REQUIRE(together->members.size() == COUNT);
        CHECK(std::ranges::all_of(together->members, [](const renderer::outline_member &member) {
            return member.group == 1;
        }));

        std::vector<core::uuid> children = {};
        for (const core::json::value guid : made.root()["guids"]) {
            children.push_back(core::uuid::parse(guid.as_string()).value());
        }
        selection.set(children);
        test.frame();
        const auto separate = test.request();
        REQUIRE(separate != nullptr);
        REQUIRE(separate->members.size() == COUNT);
        std::vector<u32> groups = {};
        for (const auto &member : separate->members) {
            groups.push_back(member.group);
        }
        std::ranges::sort(groups);
        CHECK(groups.front() == 1);
        CHECK(groups.back() == COUNT);
        CHECK(std::ranges::adjacent_find(groups) == groups.end());
    }

    TEST_CASE("viewport_panel - the mesh silhouette replaces the pick box only while its mirror exists") {
        selection_pictures test = {};
        const std::string cube = test.add("Cube", "mesh_renderer");
        const ecs::entity entity = test.entity_of(cube);
        editor_context &context = test.editor.context();
        const pick_components ids = overlay_pick_components(context.scene());
        const core::uuid asset = core::uuid::parse("d719b988-808b-4e8a-93f0-e83117475653").value();
        auto *mesh = static_cast<renderer::mesh_renderer_component *>(context.world().get_raw(entity, ids.mesh, true));
        REQUIRE(mesh != nullptr);
        mesh->mesh = assets::asset_ref<renderer::mesh_asset>(asset);
        context.selection().set(guids_of(cube));
        test.frame();
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 1);

        renderer::renderer &instance = test.editor.window_renderer();
        const renderer::gpu_mesh_id mirror = instance.upload_mesh(asset, renderer::mesh_asset::unit_cube());
        REQUIRE(mirror.is_valid());
        test.frame();
        const auto outline = test.request();
        REQUIRE(outline != nullptr);
        REQUIRE(outline->members.size() == 1);
        CHECK(outline->members.front().entityId == entity.index);
        CHECK(test.panel.outline_count() == 0);
        instance.release_mesh(mirror);
        test.frame();
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 1);
    }

    TEST_CASE("viewport_panel - a Select click on a sprite never flashes its pick box") {
        selection_pictures test = {};
        const std::string sprite = test.add("Decal", "sprite");
        selection_set &selection = test.editor.context().selection();
        selection.clear();
        const math::vec2 centre = picture_of(test.panel).centre();
        test.scope.set_mouse(centre, false);
        test.frame();
        test.scope.set_mouse(centre, true);
        test.frame();
        REQUIRE(selection.empty());
        test.scope.set_mouse(centre, false);
        test.frame();
        REQUIRE(selection.primary().to_string() == sprite);
        CHECK(test.panel.pick_count() == 1);
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 0);
        test.frame();
        const auto outline = test.request();
        REQUIRE(outline != nullptr);
        REQUIRE(outline->members.size() == 1);
        CHECK(outline->members.front().entityId == test.entity_of(sprite).index);
        CHECK(test.panel.outline_count() == 0);
    }

    TEST_CASE("viewport_panel - a selected sprite has a silhouette and a light a ring in the same accent") {
        selection_pictures test = {};
        const std::string sprite = test.add("Decal", "sprite");
        const std::string lamp = test.add("Lamp", "light");
        (void) test.editor.ok("entity.set_transform", core::json::object({
          {"entity", sprite},
          {"position", core::json::array({-2.0f, 0.0f, 0.0f})},
        }));
        editor_context &context = test.editor.context();
        context.selection().set(guids_of(sprite));
        test.frame();
        REQUIRE(test.request() != nullptr);
        CHECK(test.panel.outline_count() == 0);

        context.user_settings().activeTheme = "Autumn";
        context.sync_themes();
        REQUIRE(context.themes().active().name == "Autumn");
        test.frame();
        test.frame();
        const theme_colour &accent = context.themes().active().colours.accent;
        const core::rgba8 expected{accent.r, accent.g, accent.b, 255};
        const auto recoloured = test.request();
        REQUIRE(recoloured != nullptr);
        CHECK(recoloured->colour == expected);
        CHECK(test.panel.outline_count() == 0);

        (void) test.editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({sprite, lamp})},
        }));
        const auto checkMixed = [&](theme_colour shown) {
            const auto outline = test.request();
            REQUIRE(outline != nullptr);
            REQUIRE(outline->members.size() == 1);
            CHECK(outline->members.front().entityId == test.entity_of(sprite).index);
            const core::rgba8 opaque{shown.r, shown.g, shown.b, 255};
            CHECK(outline->colour == opaque);

            CHECK(test.panel.outline_count() == 0);
            const auto bounds = pick_bounds(context.scene(), test.entity_of(lamp));
            REQUIRE(bounds.has_value());
            const kit::rect picture = picture_of(test.panel);
            const editor_camera &camera = context.camera();
            const math::mat4 clip = camera.projection_matrix(picture.width() / picture.height()) * camera.view_matrix();
            const auto covered = screen_bounds(*bounds, clip, picture);
            REQUIRE(covered.has_value());
            const auto centre = covered->centre();
            const kit::rect ring{centre - math::vec2(17.0f), centre + math::vec2(17.0f)};
            CHECK(kit_test::near(bounds_in(test.panel, shown, covered->inset(-20.0f)), ring, 1.5f));
        };
        test.frame();
        checkMixed(accent);

        // Both marks must change on the first picture, even with an unchanged selection.
        const theme autumn = context.themes().active();
        context.user_settings().activeTheme = "Midnight";
        context.sync_themes();
        REQUIRE(context.themes().active().name == "Midnight");
        test.frame();
        checkMixed(context.themes().active().colours.accent);
        CHECK(recoloured->colour == expected);

        // Register only the preview host. The fixture's kit_frame applies its shown theme.
        editor_layer layer(context);
        layer.themes().set_preview(autumn);
        context.set_ui_host(&layer);
        test.frame();
        REQUIRE(context.themes().active().name == "Midnight");
        checkMixed(autumn.colours.accent);
        layer.themes().clear_preview();
        test.frame();
        context.set_ui_host(nullptr);
        checkMixed(context.themes().active().colours.accent);

        context.user_settings().activeTheme = "Autumn";
        context.sync_themes();
        REQUIRE(context.themes().active().name == "Autumn");
        test.frame();
        checkMixed(autumn.colours.accent);
        context.debug_draw().icons = false;
        test.frame();
        checkMixed(autumn.colours.accent);
        context.debug_draw().icons = true;
        context.selection().set(guids_of(lamp));
        test.frame();
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 0);
        context.debug_draw().icons = false;
        test.frame();
        CHECK(test.panel.outline_count() == 0);
    }

    TEST_CASE("viewport_panel - a sprite whose packed alpha is zero keeps its pick box") {
        selection_pictures test = {};
        const std::string sprite = test.add("Decal", "sprite");
        editor_context &context = test.editor.context();
        const ecs::entity entity = test.entity_of(sprite);
        const pick_components ids = overlay_pick_components(context.scene());
        context.selection().set(guids_of(sprite));
        const auto setAlpha = [&](f32 alpha) {
            auto *value = static_cast<renderer::sprite_component *>(context.world().get_raw(entity, ids.sprite, true));
            REQUIRE(value != nullptr);
            value->colour.w = alpha;
            test.frame();
        };
        setAlpha(0.0f);
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 1);
        setAlpha(0.49f / 255.0f);
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 1);
        setAlpha(0.5f / 255.0f);
        CHECK(test.request() != nullptr);
        CHECK(test.panel.outline_count() == 0);
    }

    TEST_CASE("viewport_panel - refused selection pipelines keep the box and retry the silhouette") {
        selection_pictures test = {};
        // Create the Scene target and its blit pipeline before injecting the one-shot selection fault.
        test.frame();
        REQUIRE(test.panel.pictures_drawn() > 0);
        const std::string sprite = test.add("Decal", "sprite");
        test.editor.context().selection().set(guids_of(sprite));
        testing::log_capture &logs = test.editor.log();
        logs.allow_errors();
        test.editor.window_renderer().desc().device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE);
        test.frame();
        REQUIRE(logs.contains(core::log_level::ERR, "null_fault::GRAPHICS_PIPELINE"));
        REQUIRE(logs.contains(core::log_level::WARN, "selection outline unavailable"));
        // Drawing the next picture retries the refused request. Until that succeeds the box is the mark.
        test.frame();
        CHECK(test.request() != nullptr);
        CHECK(test.panel.outline_count() == 1);
        test.frame();
        CHECK(test.request() != nullptr);
        CHECK(test.panel.outline_count() == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.count(core::log_level::FATAL) == 0);
    }

    TEST_CASE("viewport_panel - the first successful selection retry draws only the box until the next picture") {
        selection_pictures test = {};
        // Create the Scene target and its blit pipeline before injecting the one-shot selection fault.
        test.frame();
        REQUIRE(test.panel.pictures_drawn() > 0);
        const std::string sprite = test.add("Decal", "sprite");
        const ecs::entity entity = test.entity_of(sprite);
        test.editor.context().selection().set(guids_of(sprite));
        renderer::renderer &instance = test.editor.window_renderer();
        test.editor.log().allow_errors();
        instance.desc().device->inject_null_fault(rhi::null_fault::GRAPHICS_PIPELINE);
        test.frame();
        REQUIRE(instance.selection_unavailable());
        const auto refused = test.request();
        REQUIRE(refused != nullptr);
        REQUIRE(refused->width == doctest::Approx(2.0f));

        // The fixture normally submits just the views. Supply the matching sprite so that a missing
        // selection pass proves something, then render the panel's actual request on the null device.
        const auto drawSprite = [&]() {
            test.draw();
            renderer::render_scene &scene = instance.begin_extract();
            renderer::sprite &item = scene.sprites.emplace_back();
            item.entityId = entity.index;
            item.entityGeneration = entity.generation;
            instance.end_extract();
            CONJURE_REQUIRE_OK(instance.render_frame());
            REQUIRE(scene.views.size() == 2);
            REQUIRE(scene.views.front().outline != nullptr);
            return scene.views.front().outline;
        };
        const auto retry = drawSprite();
        CHECK_FALSE(instance.selection_unavailable());
        CHECK(retry->members == refused->members);
        CHECK(retry->width == 0.0f);
        CHECK(refused->width == doctest::Approx(2.0f));
        CHECK(test.panel.outline_count() == 1);
        CHECK(instance.stats().count("selection_mask") == 0);
        CHECK(instance.stats().count("selection_edge") == 0);

        const auto restored = drawSprite();
        CHECK(restored->width == doctest::Approx(2.0f));
        CHECK(retry->width == 0.0f);
        CHECK(test.panel.outline_count() == 0);
        CHECK(instance.stats().count("selection_mask") == 1);
        CHECK(instance.stats().count("selection_edge") == 1);
        const auto steady = drawSprite();
        CHECK(steady == restored);
        CHECK(test.editor.log().count(core::log_level::ERR) == 1);
    }

    TEST_CASE("viewport_panel - consecutive meshes share only their own mirror for the current picture") {
        selection_pictures test = {};
        const std::string root = test.add("Group", {});
        editor_context &context = test.editor.context();
        const pick_components ids = overlay_pick_components(context.scene());
        const core::uuid first = core::uuid::parse("d719b988-808b-4e8a-93f0-e83117475653").value();
        const core::uuid second = core::uuid::parse("c1ef8500-95b0-486e-a2f7-d41985a62952").value();
        const auto addMesh = [&](std::string_view name, const core::uuid &asset) {
            const ecs::entity entity = test.entity_of(test.add(name, "mesh_renderer", root));
            void *raw = context.world().get_raw(entity, ids.mesh, true);
            auto *mesh = static_cast<renderer::mesh_renderer_component *>(raw);
            REQUIRE(mesh != nullptr);
            mesh->mesh = assets::asset_ref<renderer::mesh_asset>(asset);
            return entity.index;
        };
        const u32 a = addMesh("A", first);
        const u32 b = addMesh("B", first);
        const u32 c = addMesh("C", second);
        const u32 d = addMesh("D", second);
        const u32 e = addMesh("E", first);
        context.selection().set(guids_of(root));
        renderer::renderer &instance = test.editor.window_renderer();
        const renderer::gpu_mesh_id mirror = instance.upload_mesh(first, renderer::mesh_asset::unit_cube());
        REQUIRE(mirror.is_valid());
        const auto expectMembers = [&](std::vector<u32> expected) {
            test.frame();
            const auto request = test.request();
            REQUIRE(request != nullptr);
            std::ranges::sort(expected);
            CHECK(std::ranges::equal(request->members, expected, {}, &renderer::outline_member::entityId));
        };
        expectMembers({a, b, e});
        instance.release_mesh(mirror);
        const renderer::gpu_mesh_id other = instance.upload_mesh(second, renderer::mesh_asset::unit_cube());
        REQUIRE(other.is_valid());
        expectMembers({c, d});
        instance.release_mesh(other);
    }

    TEST_CASE("viewport_panel - the silhouette scales with the editor and framebuffer and yields to the box preview") {
        selection_pictures test = {};
        const std::string sprite = test.add("Decal", "sprite");
        editor_context &context = test.editor.context();
        context.selection().set(guids_of(sprite));
        test.uiKit.kit().apply_theme(context.themes().active(), 1.5f);
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(2.0f, 2.0f);
        test.frame();
        test.frame();
        const auto outline = test.request();
        REQUIRE(outline != nullptr);
        CHECK(outline->width == doctest::Approx(6.0f));
        CHECK(test.panel.outline_count() == 0);

        const math::vec2 centre = picture_of(test.panel).centre();
        const math::vec2 start = centre - math::vec2(65.0f);
        const math::vec2 end = centre + math::vec2(65.0f);
        test.scope.set_mouse(start, false);
        test.frame();
        test.scope.set_mouse(start, true);
        test.frame();
        CHECK(test.request() != nullptr);
        test.scope.set_mouse(end, true);
        test.frame();
        REQUIRE(test.panel.is_drawing_box());
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 1);
        test.scope.set_mouse(end, false);
        test.frame();
        CHECK(test.request() == nullptr);
        CHECK(test.panel.outline_count() == 1);
        test.frame();
        CHECK_FALSE(test.panel.is_drawing_box());
        CHECK(test.request() != nullptr);
        CHECK(test.panel.outline_count() == 0);
        context.selection().clear();
        test.frame();
        CHECK(test.request() == nullptr);
    }

    TEST_CASE("viewport_panel - a textured burst repeats and restarts after a hidden or closed panel") {
        selection_pictures test = {};
        const std::string owner = test.add("Parent", "");
        const std::string spray = test.add("Sparks", "particle_emitter", owner);
        auto &context = test.editor.context();
        context.selection().set(guids_of(spray));
        const core::uuid id(4, 37);
        const auto texture = test.editor.window_renderer().upload_texture(
          id, renderer::texture_asset::checker(core::rgba8{}, core::rgba8{255, 255, 255, 255}, 8, 2)
        );
        REQUIRE(texture.is_valid());
        auto &effect = CONJURE_REQUIRE_NOT_NULL(
          context.world().get<renderer::particle_emitter_component>(test.entity_of(spray))
        );
        effect.texture = assets::asset_ref<renderer::texture_asset>(id);
        effect.burstCount = 2;
        effect.rate = 0.0f;
        effect.speedVariation = 0.0f;
        effect.lifetimeVariation = 0.0f;
        effect.spreadRadians = 0.0f;
        effect.gravity = math::vec3(0.0f);
        const auto preview = [&] {
            test.frame();
            const auto *scene = test.editor.last_window_scene();
            REQUIRE(scene != nullptr);
            REQUIRE(scene->views.size() == 2);
            CHECK(scene->views[1].particlePreview == nullptr);
            return scene->views[0].particlePreview;
        };
        const auto initial = preview();
        REQUIRE(initial != nullptr);
        REQUIRE(initial->size() == 2);
        CHECK(initial->front().texture == texture);
        CHECK(initial->front().textureKey != 0);
        const auto &bounds = test.editor.last_window_scene()->views[0].particlePreviewBounds;
        CHECK(bounds.is_valid());
        CHECK(bounds.extents().x >= effect.startSize * 0.707f);
        const auto moving = preview();
        REQUIRE(moving != nullptr);
        REQUIRE(moving->size() == 2);
        CHECK(moving->front().position.y > 0.0f);
        SUBCASE("repeat after an idle second") {
            int frames = 0;
            int empty = 0;
            for (; frames < 130; ++frames) {
                const auto picture = preview();
                REQUIRE(picture != nullptr);
                if (picture->empty()) {
                    ++empty;
                } else if (empty > 0) {
                    CHECK(*picture == *initial);
                    break;
                }
            }
            CHECK(frames < 130);
            CHECK(empty == 60);
        }
        SUBCASE("hidden") {
            auto hide = [&] {
                test.panel.update(context);
                test.scope.begin_frame();
                {
                    const editor_test::kit_frame frame(context);
                }
                test.scope.end_frame();
                test.editor.end_frame();
            };
            hide();
            hide();
            // The frame that shows the panel again queued its view before the panel drew, so the spray starts anew in
            // the next one.
            CHECK(preview() == nullptr);
            const auto picture = preview();
            REQUIRE(picture != nullptr);
            CHECK(*picture == *initial);
        }
        SUBCASE("closed") {
            test.panel.set_open(false);
            test.panel.update(context);
            test.panel.set_open(true);
            CHECK(preview() == nullptr);
            const auto picture = preview();
            REQUIRE(picture != nullptr);
            CHECK(*picture == *initial);
        }
        SUBCASE("component off") {
            (void) test.editor.ok("component.set_enabled", core::json::object({
              {"entity", spray}, {"type", "particle_emitter"}, {"enabled", false},
            }));
            CHECK(preview() == nullptr);
        }
        SUBCASE("object or parent off") {
            std::string target = spray;
            SUBCASE("parent") {
                target = owner;
            }
            SUBCASE("object") {
                target = spray;
            }
            (void) test.editor.ok("entity.set_enabled", core::json::object({{"entity", target}, {"enabled", false}}));
            CHECK(preview() == nullptr);
        }
        SUBCASE("at most eight ticks of catch up") {
            auto &engine = context.engine_context();
            const auto *clock = engine.time;
            REQUIRE(clock != nullptr);
            auto late = *clock;
            late.unscaledDeltaTime = 20.0f * late.fixedDeltaTime;
            engine.time = &late;
            test.draw();
            engine.time = clock;
            test.editor.end_frame();
            const auto *scene = test.editor.last_window_scene();
            REQUIRE(scene != nullptr);
            REQUIRE(scene->views.size() == 2);
            const auto picture = scene->views[0].particlePreview;
            REQUIRE(picture != nullptr);
            REQUIRE(picture->size() == 2);
            CHECK(picture->front().position.y == doctest::Approx(9.0f * moving->front().position.y));
        }
    }

    TEST_CASE("viewport_panel - repeating a one-shot preview never repeats the limit warning") {
        selection_pictures test = {};
        const std::string spray = test.add("Sparks", "particle_emitter");
        auto &context = test.editor.context();
        context.selection().set(guids_of(spray));
        auto &effect = CONJURE_REQUIRE_NOT_NULL(
          context.world().get<renderer::particle_emitter_component>(test.entity_of(spray))
        );
        effect.burstCount = 3;
        effect.maxParticles = 2;
        effect.rate = 0.0f;
        effect.lifetime = 0.125f;
        effect.lifetimeVariation = 0.0f;
        int bursts = 0;
        bool empty = true;
        for (int frame = 0; frame < 160; ++frame) {
            test.frame();
            const auto *scene = test.editor.last_window_scene();
            REQUIRE(scene != nullptr);
            REQUIRE_FALSE(scene->views.empty());
            const auto picture = scene->views[0].particlePreview;
            REQUIRE(picture != nullptr);
            if (empty && !picture->empty()) {
                ++bursts;
                CHECK(picture->size() == 2);
            }
            empty = picture->empty();
        }
        REQUIRE(bursts >= 3);
        const auto warnings = test.editor.log().messages(core::log_level::WARN);
        CHECK(std::ranges::count_if(warnings, [](const auto &line) {
            return line.find("Sparks reached the emitter limit") != std::string::npos;
        }) == 1);
    }

    TEST_CASE("viewport_panel - particle preview survives live edits and never reaches Game") {
        selection_pictures test = {};
        const std::string spray = test.add("Spray", "particle_emitter");
        editor_context &context = test.editor.context();
        context.selection().set(guids_of(spray));
        const auto set = [&](std::string_view key, auto value) {
            (void) test.editor.ok("component.set", core::json::object({
              {"entity", spray}, {"path", std::string("particle_emitter.") + std::string(key)}, {"value", value},
            }));
        };
        set("rate", 0.0);
        set("burstCount", 2);
        set("spreadRadians", 0.0);
        set("speedVariation", 0.0);
        const auto preview = [&] {
            test.frame();
            const auto *scene = test.editor.last_window_scene();
            REQUIRE(scene != nullptr);
            REQUIRE(scene->views.size() == 2);
            CHECK(scene->views[1].particlePreview == nullptr);
            return scene->views[0].particlePreview;
        };
        const auto initial = preview();
        REQUIRE(initial != nullptr);
        REQUIRE(initial->size() == 2);
        const auto moved = preview();
        REQUIRE(moved != nullptr);
        REQUIRE(moved->size() == 2);
        CHECK(moved->front().position.y > 0.0f);
        set("speed", 0.0);
        set("speedVariation", 0.75);
        set("lifetimeVariation", 0.5);
        set("startSize", 4.0);
        const auto changed = preview();
        REQUIRE(changed != nullptr);
        REQUIRE(changed->size() == 2);
        CHECK(changed->front().position.y > moved->front().position.y);
        CHECK(changed->front().size > 3.0f);
        CHECK(initial->front().position.y == 0.0f);
        set("seed", 5);
        const auto reseeded = preview();
        REQUIRE(reseeded != nullptr);
        REQUIRE(reseeded->size() == 2);
        CHECK(reseeded->front().position.y == 0.0f);
        set("burstCount", 5);
        const auto burst = preview();
        REQUIRE(burst != nullptr);
        REQUIRE(burst->size() == 5);
        CHECK(burst->front().position.y == 0.0f);
        context.selection().set(guids_of(test.camera));
        CHECK(preview() == nullptr);
        context.selection().set(guids_of(spray));
        const auto again = preview();
        REQUIRE(again != nullptr);
        CHECK(*again == *burst);
        (void) test.editor.ok("play.start");
        CHECK(preview() == nullptr);
    }

    TEST_CASE("regression - #435 the submitted Scene view follows an exposure edit on the very next frame") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        auto &context = fixture.context();
        const auto camera = fixture.add_camera("Game", core::json::object({{"isMain", true}}), math::vec3(0.0f));
        (void) fixture.ok("component.add", core::json::object({
          {"entity", camera}, {"type", "post_process"},
          {"value", core::json::object({
             {"overridePostProcess", true},
             {"postProcess", core::json::object({{"exposure", "MANUAL"}, {"manualEv100", 8.0}})},
           })},
        }));
        (void) fixture.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel panel = {};
        const auto draw = [&] {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
                panel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame();
        };
        const auto submitted = [&] {
            REQUIRE(fixture.last_window_scene() != nullptr);
            REQUIRE(fixture.last_window_scene()->views.size() == 1);
            return fixture.last_window_scene()->views.front();
        };
        draw();
        draw();
        draw();
        CHECK(submitted().postProcess.manualEv100 == 8.0f);
        (void) fixture.ok("component.set", core::json::object({
          {"entity", camera}, {"path", "post_process.postProcess.manualEv100"}, {"value", 6.5},
        }));
        draw();
        const auto view = submitted();
        CHECK(view.postProcess.manualEv100 == 6.5f);
        CHECK(view.settingsOverride == renderer::view_settings_override_flags::POST_PROCESS);
        CHECK(has_flag(view.flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
        screenshot_request request = {};
        request.camera = "editor";
        const auto capture = screenshot_view(context, request, {});
        CONJURE_REQUIRE_OK(capture);
        CHECK(capture.value().postProcess == view.postProcess);
        context.user_settings().matchGameExposure = false;
        draw();
        CHECK(submitted().settingsOverride == renderer::view_settings_override_flags::NONE);
    }

    TEST_CASE("viewport_panel - the Shaded button takes the accent while ambient occlusion is on, and the submitted "
      "view carries debugMode") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel panel = {};
        const auto frame = [&] {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
                panel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame();
        };
        // The view the window renderer drew last: the Scene panel's, its only one.
        const auto drawn_view = [&fixture]() -> const renderer::render_view & {
            REQUIRE(fixture.last_window_scene() != nullptr);
            REQUIRE(fixture.last_window_scene()->views.size() == 1);
            return fixture.last_window_scene()->views[0];
        };
        frame();
        frame();
        frame();
        // Lit: no debug mode, the view's shadows its own to render, the button in the control tone.
        CHECK(drawn_view().debugMode == renderer::view_debug_mode::NONE);
        CHECK_FALSE(has_flag(drawn_view().flags, renderer::view_flags::SKIP_SHADOWS));
        CHECK(recorded(viewport_panel::SHADED_KEY).fill == kit::colour_token::CONTROL);
        CHECK(recorded_text(viewport_panel::SHADED_KEY) == "Shading: Lit");

        // 3D and 2D alike.
        for (const bool twoD : {false, true}) {
            CAPTURE(twoD);
            (void) fixture.ok("view.set_mode", core::json::object({{"mode", twoD ? "2d" : "3d"}}));
            (void) fixture.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
            frame();
            frame();
            // The ambient-occlusion term alone, without shadows (apply_debug_view), and the button lit in the accent.
            CHECK(drawn_view().debugMode == renderer::view_debug_mode::AMBIENT_OCCLUSION);
            CHECK(has_flag(drawn_view().flags, renderer::view_flags::SKIP_SHADOWS));
            CHECK(has_flag(drawn_view().flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
            CHECK(recorded(viewport_panel::SHADED_KEY).fill == kit::colour_token::ACCENT_SOFT);
            CHECK(recorded(viewport_panel::SHADED_KEY).line == kit::colour_token::ACCENT);
            // editor UX round 2, item 7: the accessible name names the mode.
            CHECK(recorded_text(viewport_panel::SHADED_KEY) == "Shading: Ambient occlusion");

            // Back to lit: the next view is the lit scene again.
            (void) fixture.ok("view.set_debug_view", core::json::object({{"mode", "lit"}}));
            frame();
            frame();
            CHECK(drawn_view().debugMode == renderer::view_debug_mode::NONE);
            CHECK_FALSE(has_flag(drawn_view().flags, renderer::view_flags::SKIP_SHADOWS));
            CHECK(recorded(viewport_panel::SHADED_KEY).fill == kit::colour_token::CONTROL);
        }
    }

    TEST_CASE("viewport_panel - the Info toggle and view.debug_draw {info:true} show the stats card and the cursor "
      "chip") {
        // editor UX round 2, item 8: Info is a strip toggle, stored with the other view flags and set by agents
        // through view.debug_draw (the fixture is an --offscreen session, which has a viewport).
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel panel = {};
        const auto frame = [&] {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
                panel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame();
        };
        const auto shows = [&](bool expected) {
            scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
            frame();
            frame();
            CHECK(has_recorded(viewport_panel::STATS_KEY) == expected);
            CHECK(has_recorded(viewport_panel::CURSOR_KEY) == expected);
            CHECK(panel.cursor_point().has_value() == expected);
        };
        frame();
        shows(false);
        // The strip's toggle turns it on and off again.
        ImGui::ActivateItemByID(recorded(viewport_panel::INFO_KEY).id);
        frame();
        frame();
        CHECK(context.debug_draw().info);
        shows(true);
        CHECK(overlay_text(viewport_panel::STATS_KEY).find("draw calls") != std::string::npos);
        CHECK(overlay_text(viewport_panel::CURSOR_KEY).starts_with("cursor "));
        CHECK(recorded(viewport_panel::INFO_KEY).fill == kit::colour_token::ACCENT_SOFT);
        ImGui::ActivateItemByID(recorded(viewport_panel::INFO_KEY).id);
        frame();
        frame();
        CHECK_FALSE(context.debug_draw().info);
        shows(false);
        // An agent: view.debug_draw {info: true} sets it and returns it; {info: false} clears it.
        const core::json::document on = fixture.ok("view.debug_draw", core::json::object({{"info", true}}));
        CHECK(on.root()["info"].as_bool());
        CHECK(context.debug_draw().info);
        shows(true);
        const core::json::document off = fixture.ok("view.debug_draw", core::json::object({{"info", false}}));
        CHECK_FALSE(off.root()["info"].as_bool(true));
        shows(false);
    }

    TEST_CASE("viewport_panel - the editor camera is drawn every frame the panel is open and shown when visible") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        // editor UX round 2, item 8: the stats card shows with Info on (off by default).
        context.debug_draw().info = true;
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel panel = {};
        const auto frame = [&](bool visible) {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
                if (visible) {
                    panel.draw(context);
                }
            }
            scope.end_frame();
            fixture.end_frame();
        };
        // A command of the panel's window drawing the picture's own texture (scene_picture::shown_texture), whose
        // vertices span exactly the picture's rectangle: what kit::picture draws there.
        const auto draws_picture = [&]() {
            const ImGuiWindow *window = panel_window(panel);
            const u64 texture = panel.shown_texture();
            if (window == nullptr || texture == 0) {
                return false;
            }
            const kit::rect expected = picture_of(panel);
            for (const ImDrawCmd &command : window->DrawList->CmdBuffer) {
                if (command.ElemCount == 0 || static_cast<u64>(command.GetTexID()) != texture) {
                    continue;
                }
                kit::rect covered{math::vec2(1.0e9f), math::vec2(-1.0e9f)};
                for (u32 element = 0; element < command.ElemCount; ++element) {
                    const ImDrawIdx index = window->DrawList->IdxBuffer[static_cast<int>(command.IdxOffset + element)];
                    const ImDrawVert &vertex = window->DrawList->VtxBuffer[static_cast<int>(command.VtxOffset + index)];
                    covered.min = glm::min(covered.min, math::vec2(vertex.pos.x, vertex.pos.y));
                    covered.max = glm::max(covered.max, math::vec2(vertex.pos.x, vertex.pos.y));
                }
                if (kit_test::near(covered, expected, 0.5f)) {
                    return true;
                }
            }
            return false;
        };
        // The first frame lays the panel out; its picture follows from the next one.
        frame(true);
        CHECK(panel.views_submitted() == 0);
        CHECK(panel.pictures_drawn() == 0);
        for (int index = 0; index < 3; ++index) {
            frame(true);
        }
        CHECK(panel.views_submitted() == 3);
        CHECK(panel.pictures_drawn() == 3);
        REQUIRE(fixture.last_window_scene() != nullptr);
        REQUIRE(fixture.last_window_scene()->views.size() == 1);
        const renderer::render_view &view = fixture.last_window_scene()->views[0];
        CHECK(has_flag(view.flags, renderer::view_flags::DRAW_DEBUG));
        // Transparent where the scene draws nothing, so the backdrop and the grid painted under it show there (3.15),
        // where an "editor" screenshot shows the Scene view's grey.
        CHECK(has_flag(view.flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
        const renderer::render_target *target = fixture.window_renderer().get_render_target(view.target);
        REQUIRE(target != nullptr);
        CHECK(target->size().x == static_cast<u32>(std::lround(panel.rect_size().x)));
        CHECK(target->size().y == static_cast<u32>(std::lround(panel.rect_size().y)));
        // Drawn by kit::picture over the picture's rectangle.
        CHECK(draws_picture());
        CHECK(recorded(viewport_panel::PICTURE_KEY).bounds == picture_of(panel));
        // The stats chip counts the draw calls the renderer recorded for this view, its own, never the frame's; the
        // null device's timer queries read 0, so no GPU time is shown.
        const renderer::view_stats *rendered = fixture.window_renderer().stats().view_of(view.target);
        REQUIRE(rendered != nullptr);
        CHECK(rendered->drawCalls > 0);
        const std::string stats = overlay_text(viewport_panel::STATS_KEY);
        CAPTURE(stats);
        CHECK(stats.find("draw calls " + std::to_string(rendered->drawCalls)) != std::string::npos);
        CHECK(stats.find("gpu") == std::string::npos);
        CHECK_FALSE(fixture.window_renderer().stats().gpuTimed);
        // Hidden behind another tab it is still drawn (it keeps its place before the Game panel's view), and
        // shown again at once when the tab comes back.
        frame(false);
        CHECK(panel.views_submitted() == 4);
        CHECK(panel.pictures_drawn() == 3);
        frame(true);
        CHECK(panel.pictures_drawn() == 4);
        // A closed panel draws nothing.
        panel.set_open(false);
        frame(false);
        CHECK(panel.views_submitted() == 5);
        CHECK(fixture.last_window_scene()->views.empty());
    }

    TEST_CASE("viewport_panel - the null device's resolved timings are no GPU time, for the chip and the profiler") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        // editor UX round 2, item 8: the stats card shows with Info on (off by default).
        context.debug_draw().info = true;
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel panel = {};
        // Enough frames for the first frame's timer queries to resolve (they are read MAX_FRAMES_IN_FLIGHT, four,
        // frames late).
        for (int index = 0; index < 8; ++index) {
            panel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
                panel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame();
        }
        const renderer::render_stats &rendered = fixture.window_renderer().stats();
        CHECK_FALSE(rendered.gpuTimed);
        const std::string stats = overlay_text(viewport_panel::STATS_KEY);
        CAPTURE(stats);
        CHECK(stats.find("gpu") == std::string::npos);
        CHECK(stats.find("draw calls") != std::string::npos);
        // profiler.frame_stats agrees: a frame of timings that read 0 has no gpuMs, while its draw calls count.
        const core::json::document profiled = fixture.ok("profiler.frame_stats");
        CHECK(profiled.root()["gpuMs"].is_null());
        CHECK(profiled.root()["drawCalls"].as_u64() > 0);
        // The timings were there to sum: a Debug or Development build times every pass, the null device included.
        CHECK_FALSE(rendered.passTimings.empty());
    }

#endif

    /*===========================================================================*/
    /*===========================================================================*/
    // The editor's overlays (04b 3.16.12: Grid, Bounds and Physics; code sweep F519)

    TEST_CASE("viewport_panel - Grid draws the theme's lines behind the scene: a unit apart at 100 %, axes in major") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        // A quarter unit up, so no line lies on the picture's top or bottom edge.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.25f, 10.0f})},
            {"target", core::json::array({0.0f, 0.25f, 0.0f})},
          })
        );
        (void) editor.ok("play.start");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        // On by default, as the mockup's ticked Grid.
        REQUIRE(editor.context().debug_draw().grid);
        CHECK(panel.grid_lines_drawn() > 10);
        const kit::rect picture = picture_of(panel);
        const theme &shown = editor.context().themes().active();
        const theme_colour &minor = shown.chrome.grid;
        const theme_colour &major = shown.chrome.gridMajor;
        // Lines of whole pixels, every unit (the picture's height is 10 units at 100 %) in grid, the axes through the
        // origin in gridMajor.
        const f32 unit = picture.height() / 10.0f;
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        std::vector<f32> columns = {};
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            if (vertex.col == IM_COL32(minor.r, minor.g, minor.b, minor.a)) {
                CHECK(vertex.pos.x == std::floor(vertex.pos.x));
                CHECK(vertex.pos.y >= picture.min.y - 0.01f);
                CHECK(vertex.pos.y <= picture.max.y + 0.01f);
                if (std::abs(vertex.pos.y - picture.min.y) < 0.5f) {
                    columns.push_back(vertex.pos.x);
                }
            }
        }
        std::sort(columns.begin(), columns.end());
        columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
        // Each vertical line is a pixel wide (its two left and right edges); the left edges lie a unit apart, the one
        // at the origin left to gridMajor.
        std::vector<f32> lefts = {};
        for (usize index = 0; index < columns.size(); index += 2) {
            lefts.push_back(columns[index]);
        }
        REQUIRE(lefts.size() >= 10);
        for (usize index = 1; index < lefts.size(); ++index) {
            CAPTURE(index);
            const f32 gap = lefts[index] - lefts[index - 1];
            const bool oneUnit = std::abs(gap - unit) <= 1.0f;
            const bool overTheAxis = std::abs(gap - 2.0f * unit) <= 1.0f;
            CHECK((oneUnit || overTheAxis));
        }
        const kit::rect axes = bounds_in(panel, major, picture);
        REQUIRE_FALSE(axes.empty());
        CHECK(std::abs(axes.min.x - picture.min.x) <= 0.5f);
        CHECK(std::abs(axes.max.x - picture.max.x) <= 0.5f);
        CHECK(std::abs(axes.min.y - picture.min.y) <= 0.5f);
        CHECK(std::abs(axes.max.y - picture.max.y) <= 0.5f);
        // The two axes, a rectangle each.
        CHECK(vertices_in(panel, major, picture.inset(-1.0f)) == 8);
        // Behind the scene: painted after the backdrop and before the picture's play border, never over it.
        const theme_colour backdrop = shown.chrome.viewportBackdrop.colour;
        const theme_colour &play = shown.colours.play;
        int lastBackdrop = -1;
        int firstGrid = -1;
        int lastGrid = -1;
        int firstBorder = -1;
        for (int index = 0; index < window->DrawList->VtxBuffer.Size; ++index) {
            const ImU32 colour = window->DrawList->VtxBuffer[index].col;
            if (colour == IM_COL32(backdrop.r, backdrop.g, backdrop.b, backdrop.a)) {
                lastBackdrop = index;
            }
            const bool grid = colour == IM_COL32(minor.r, minor.g, minor.b, minor.a) ||
              colour == IM_COL32(major.r, major.g, major.b, major.a);
            if (grid) {
                firstGrid = firstGrid < 0 ? index : firstGrid;
                lastGrid = index;
            }
            if (colour == IM_COL32(play.r, play.g, play.b, play.a) && firstBorder < 0) {
                firstBorder = index;
            }
        }
        CHECK(lastBackdrop >= 0);
        CHECK(firstGrid > lastBackdrop);
        CHECK(firstBorder > lastGrid);
        // The shown theme's colours: Autumn's.
        use_theme(editor, "Autumn");
        uiKit.kit().apply_theme(editor.context().themes().active());
        draw_pinned(editor, panel, scope);
        CHECK(vertices_in(panel, editor.context().themes().active().chrome.grid, picture) > 0);
        // Off: none.
        editor.context().debug_draw().grid = false;
        draw_pinned(editor, panel, scope);
        CHECK(panel.grid_lines_drawn() == 0);
        CHECK(vertices_in(panel, editor.context().themes().active().chrome.grid, picture) == 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - no grid where no scene is open: the picture says so alone") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(editor.context().debug_draw().grid);
        CHECK(panel.grid_lines_drawn() == 0);
        CHECK(vertices_in(panel, editor.context().themes().active().chrome.grid, picture_of(panel)) == 0);
        CHECK(has_recorded(viewport_panel::NO_SCENE_KEY));
    }

    TEST_CASE("viewport_panel - the 3D grid lies on the ground and fades with the distance from the eye") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        // Looking down at the ground from 6 up and 10 back: the top of the picture shows the ground far away.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 6.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        CHECK(panel.grid_lines_drawn() > 10);
        const kit::rect picture = picture_of(panel);
        const theme_colour &minor = editor.context().themes().active().chrome.grid;
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        // The lines' vertices in the grid's colour at any opacity: whole near the eye (the bottom of the picture),
        // fading towards the top, where the ground lies farthest.
        u32 nearest = 0;
        u32 farthest = 0;
        usize fading = 0;
        usize whole = 0;
        for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
            const u32 alpha = (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu;
            if ((vertex.col & ~IM_COL32_A_MASK) != (IM_COL32(minor.r, minor.g, minor.b, 0)) || alpha == 0) {
                continue;
            }
            CHECK(picture.inset(-2.0f).contains(math::vec2(vertex.pos.x, vertex.pos.y)));
            whole += alpha == minor.a ? 1 : 0;
            fading += alpha < minor.a ? 1 : 0;
            if (vertex.pos.y > picture.min.y + picture.height() * 0.75f) {
                nearest = std::max(nearest, alpha);
            }
            if (vertex.pos.y < picture.min.y + picture.height() * 0.1f) {
                farthest = std::max(farthest, alpha);
            }
        }
        CHECK(whole > 0);
        CHECK(fading > 0);
        CHECK(nearest == minor.a);
        CHECK(farthest < nearest);
        // Seen from below the ground lies behind the camera's view: nothing of it is drawn past the horizon.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 6.0f, 10.0f})},
            {"target", core::json::array({0.0f, 12.0f, 0.0f})},
          })
        );
        draw_pinned(editor, panel, scope);
        CHECK(panel.grid_lines_drawn() == 0);
    }

    TEST_CASE("regression - prelanding scene-1 the 3D view's grid shows at any orthographic zoom") {
        // The review: an orthographic 3D camera's grid took its reach from its eye's distance, which the wheel never
        // changes: zoomed in (a height of 0.1) the grid was not drawn at all, zoomed out (400) it was the two axes in a
        // patch. At every height the picture shows lines across its middle now.
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const theme &shown = editor.context().themes().active();
        for (const f32 height : {0.1f, 3.0f, 400.0f}) {
            CAPTURE(height);
            (void) editor.ok(
              "view.set_camera",
              core::json::object({
                {"position", core::json::array({10.0f, 10.0f, 10.0f})},
                {"target", core::json::array({0.0f, 0.0f, 0.0f})},
                {"orthographic", true},
                {"orthographicHeight", height},
              })
            );
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            CHECK(panel.grid_lines_drawn() > 10);
            // Lines in the middle half of the picture, at full strength somewhere (the target's ground shows whole).
            const kit::rect picture = picture_of(panel);
            const kit::rect middle{picture.min + picture.size() * 0.25f, picture.max - picture.size() * 0.25f};
            const ImGuiWindow *window = panel_window(panel);
            REQUIRE(window != nullptr);
            usize inMiddle = 0;
            for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
                const u32 rgb = vertex.col & ~IM_COL32_A_MASK;
                const theme_colour &minor = shown.chrome.grid;
                const theme_colour &major = shown.chrome.gridMajor;
                const bool grid = rgb == (IM_COL32(minor.r, minor.g, minor.b, 0)) ||
                  rgb == (IM_COL32(major.r, major.g, major.b, 0));
                const bool alpha = ((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) > 0;
                if (grid && alpha && middle.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                    ++inMiddle;
                }
            }
            CHECK(inMiddle > 8);
        }
    }

    TEST_CASE("regression - prelanding scene-9 the 2D grid's finer lines fade in at the level's opacity") {
        // The review: no test saw the panel paint the 2D grid's minor lines at their level's opacity (every 2D test
        // ran at full strength or accepted either colour), so a panel that drew them whole would have passed. At a
        // height where the finer cells are 24 px across, half way between GRID_MIN_CELL and GRID_FULL_CELL, they show
        // at half their colour's alpha; the major lines whole.
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        const kit::rect picture = picture_of(panel);
        // A unit is 24 px: the step stays 1 and its opacity is (24 - 12) / (36 - 12).
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", picture.height() / 24.0f}}));
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const std::optional<grid_layout> layout =
          arrange_grid(editor.context().camera(), true, picture, kit::current()->tokens());
        REQUIRE(layout.has_value());
        REQUIRE(layout->minor.step == doctest::Approx(1.0f));
        REQUIRE(layout->minor.opacity == doctest::Approx(0.5f).epsilon(0.02));
        const theme &shown = editor.context().themes().active();
        const theme_colour minor = shown.chrome.grid;
        REQUIRE(minor.a == 255);
        theme_colour faded = minor;
        faded.a = static_cast<u8>(std::lround(static_cast<f32>(minor.a) * layout->minor.opacity));
        // Every minor line at the faded alpha, none whole; the major lines whole.
        CHECK(vertices_in(panel, faded, picture) > 40);
        CHECK(vertices_in(panel, minor, picture) == 0);
        CHECK(vertices_in(panel, shown.chrome.gridMajor, picture) > 0);
    }

    TEST_CASE("viewport_panel - the 3D grid ends at Far as a distance, where a drop on the ground ends too") {
        editor_test::headless_editor editor = {};
        place_level_camera(editor);
        editor_camera &camera = editor.context().camera();
        // 10 over the ground and looking half down: the nearest ground in the picture is 9 deep and over 10 away.
        camera.set_look_at(math::vec3(0.0f, 10.0f, 10.0f), math::vec3(0.0f, 0.0f, 0.0f));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        camera.set_planes(0.1f, 12.0f);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const u32 close = panel.grid_lines_drawn();
        CHECK(close > 0);
        camera.set_planes(0.1f, 9.7f);
        draw_pinned(editor, panel, scope);
        CHECK(panel.grid_lines_drawn() == 0);
        camera.set_planes(0.1f, 1000.0f);
        draw_pinned(editor, panel, scope);
        CHECK(panel.grid_lines_drawn() > close);
    }

    TEST_CASE("viewport_panel - Bounds draws each entity's world bounds muted, a selected one's in the accent") {
        editor_test::headless_editor editor = {};
        const std::string centre = add_centred_sprite(editor);
        const std::string other = editor.create_entity("Other");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", other},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({1.0f, 1.0f})}})},
          })
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", other}, {"position", core::json::array({5.0f, 2.0f, 0.0f})}})
        );
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 16.0f}}));
        editor.pump(1);
        // Autumn: its accent is no axis colour, and its muted is no other mark's.
        use_theme(editor, "Autumn");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        uiKit.kit().apply_theme(editor.context().themes().active());
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::rect picture = picture_of(panel);
        CHECK(panel.bounds_drawn() == 0);
        CHECK(vertices_in(panel, token(kit::colour_token::MUTED), picture) == 0);
        editor.context().debug_draw().bounds = true;
        draw_pinned(editor, panel, scope);
        CHECK(panel.bounds_drawn() == 2);
        // The centred 4 x 4 sprite: its quad on screen, a unit being the picture's height over 16.
        const f32 unit = picture.height() / 16.0f;
        const kit::rect expected = kit::rect::at(picture.centre() - math::vec2(2.0f * unit), math::vec2(4.0f * unit));
        const kit::rect muted = bounds_in(panel, token(kit::colour_token::MUTED), expected.inset(-3.0f));
        CHECK(kit_test::near(muted, expected, 1.5f));
        // Both are muted while nothing is selected; the selected one turns to the accent, the other stays muted.
        const usize mutedBefore = vertices_in(panel, token(kit::colour_token::MUTED), picture);
        const usize accentBefore = vertices_in(panel, token(kit::colour_token::ACCENT), picture);
        editor.context().selection().set(guids_of(centre));
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const usize mutedSelected = vertices_in(panel, token(kit::colour_token::MUTED), picture);
        CHECK(mutedSelected > 0);
        CHECK(mutedSelected < mutedBefore);
        editor.context().debug_draw().bounds = false;
        draw_pinned(editor, panel, scope);
        const usize accentOutlineOnly = vertices_in(panel, token(kit::colour_token::ACCENT), picture);
        editor.context().debug_draw().bounds = true;
        draw_pinned(editor, panel, scope);
        CHECK(vertices_in(panel, token(kit::colour_token::ACCENT), picture) > accentOutlineOnly);
        CHECK(accentBefore == 0);
        // A disabled entity has none.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", other}, {"enabled", false}}));
        editor.pump(1);
        draw_pinned(editor, panel, scope);
        CHECK(panel.bounds_drawn() == 1);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS

    TEST_CASE("viewport_panel - a joint and its camera's Bounds share the Scene view's fitted depth") {
        editor_test::headless_editor editor = {};
        const auto holder = add_box_collider(editor, "Camera Rig", math::vec3(0.0f, 0.0f, -1800.0f), false);
        for (const auto *type : {"camera", "rigid_body", "joint"}) {
            (void) editor.ok("component.add", core::json::object({{"entity", holder}, {"type", type}}));
        }
        place_level_camera(editor);
        editor.pump(1);
        auto &context = editor.context();
        context.camera().set_orthographic(true);
        context.camera().set_orthographic_height(10.0f);
        auto &flags = context.debug_draw();
        flags.grid = false;
        flags.gizmos = false;
        flags.bounds = true;
        flags.physics = true;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        REQUIRE(context.camera().far_plane() > 1810.0f);
        CHECK(panel.bounds_drawn() == 1);
        CHECK(panel.colliders_drawn() == 2);
        const auto centre = picture_of(panel).centre();
        const auto pivot = kit::rect::at(centre - math::vec2(20.0f), math::vec2(40.0f));
        const auto &warning = token(kit::colour_token::WARNING);
        CHECK(vertices_in(panel, warning, pivot) == 0);
        CHECK(vertices_in(panel, token(kit::colour_token::SCRIPT), pivot) > 0);

        // A missing partner changes the joint mark alone. Bounds and Physics toggle independently.
        (void) editor.ok("component.set", core::json::object({
          {"entity", holder}, {"path", "joint.toWorld"}, {"value", false},
        }));
        flags.bounds = false;
        draw_pinned(editor, panel, scope);
        CHECK(panel.bounds_drawn() == 0);
        CHECK(panel.colliders_drawn() == 2);
        CHECK(vertices_in(panel, warning, pivot) > 0);
        flags.bounds = true;
        flags.physics = false;
        draw_pinned(editor, panel, scope);
        CHECK(panel.bounds_drawn() == 1);
        CHECK(panel.colliders_drawn() == 0);
        CHECK(vertices_in(panel, warning, pivot) == 0);

        // An explicit far plane clips both marks on that same frame.
        flags.physics = true;
        context.camera().set_planes(context.camera().near_plane(), 1000.0f);
        draw_pinned(editor, panel, scope);
        CHECK(panel.bounds_drawn() == 0);
        CHECK(panel.colliders_drawn() == 0);
        CHECK(vertices_in(panel, warning, pivot) == 0);
    }

    TEST_CASE("viewport_panel - with a fixed Far a collider in range is drawn whole, one to the side beyond it not") {
        editor_test::headless_editor editor = {};
        // From the eye at 10 on the z axis: the first is 43 deep and 52 away, the second reaches from 49.5 to 51.5.
        (void) add_box_collider(editor, "Aside", math::vec3(30.0f, 0.0f, -33.0f), false);
        (void) add_box_collider(editor, "Across", math::vec3(0.0f, 0.0f, -40.5f), false);
        place_level_camera(editor);
        editor.pump(1);
        auto &context = editor.context();
        context.debug_draw().grid = false;
        context.debug_draw().gizmos = false;
        context.debug_draw().physics = true;
        context.selection().clear();
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        context.camera().set_planes(0.1f, 60.0f);
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.colliders_drawn() == 2);
        const math::vec2 centre = picture_of(panel).centre();
        const kit::rect middle{centre - math::vec2(30.0f), centre + math::vec2(30.0f)};
        const theme_colour &script = token(kit::colour_token::SCRIPT);
        const usize whole = vertices_in(panel, script, middle);
        REQUIRE(whole > 0);
        context.camera().set_planes(0.1f, 50.0f);
        draw_pinned(editor, panel, scope);
        CHECK(panel.colliders_drawn() == 1);
        CHECK(vertices_in(panel, script, middle) == whole);
    }

    TEST_CASE("viewport_panel - Physics draws each collider's shape in script, a trigger's dashed") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        const std::string solid = add_box_collider(editor, "Solid", math::vec3(-4.0f, 0.0f, 0.0f), false);
        const std::string trigger = add_box_collider(editor, "Trigger", math::vec3(4.0f, 0.0f, 0.0f), true);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 16.0f}}));
        editor.pump(1);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::rect picture = picture_of(panel);
        const theme_colour &script = token(kit::colour_token::SCRIPT);
        CHECK(panel.colliders_drawn() == 0);
        CHECK(vertices_in(panel, script, picture) == 0);
        editor.context().debug_draw().physics = true;
        draw_pinned(editor, panel, scope);
        CHECK(panel.colliders_drawn() == 2);
        // Each 2 x 2 box where it lies: a unit is the picture's height over 16.
        const f32 unit = picture.height() / 16.0f;
        const auto box_at = [&](f32 x) {
            const math::vec2 centre = picture.centre() + math::vec2(x * unit, 0.0f);
            return kit::rect::at(centre - math::vec2(unit), math::vec2(2.0f * unit));
        };
        const kit::rect solidArea = box_at(-4.0f);
        const kit::rect triggerArea = box_at(4.0f);
        CHECK(kit_test::near(bounds_in(panel, script, solidArea.inset(-3.0f)), solidArea, 1.5f));
        // A dashed edge may end a dash and a gap (3 + 3 px) short of its corner.
        CHECK(kit_test::near(bounds_in(panel, script, triggerArea.inset(-3.0f)), triggerArea, 6.5f));
        // The solid box's edges are rectangles, its front and back faces' on one another (32 vertices; the edges
        // along its depth, seen end on, draw nothing); the trigger's are dashed, many short pieces.
        const usize solidVertices = vertices_in(panel, script, solidArea.inset(-3.0f));
        const usize triggerVertices = vertices_in(panel, script, triggerArea.inset(-3.0f));
        CHECK(solidVertices == 32);
        CHECK(triggerVertices > 4 * solidVertices);
        // Off again: none.
        editor.context().debug_draw().physics = false;
        draw_pinned(editor, panel, scope);
        CHECK(panel.colliders_drawn() == 0);
        CHECK(vertices_in(panel, script, picture) == 0);
        (void) solid;
        (void) trigger;
    }

    TEST_CASE("viewport_panel - Physics draws convex colliders' hulls, a few built a frame, then none") {
        // Five convex colliders, each of its own collision mesh (a cube about its place): the hulls are built at most
        // MAX_HULL_BUILDS_PER_FRAME a frame, so the frames after the first draw the rest, and a steady frame builds
        // and allocates nothing.
        editor_test::headless_editor editor = {};
        const std::filesystem::path models = editor.project_directory() / "assets" / "models";
        std::filesystem::create_directories(models);
        constexpr usize ROCKS = MAX_HULL_BUILDS_PER_FRAME + 1;
        std::vector<std::string> rockGuids = {};
        for (usize index = 0; index < ROCKS; ++index) {
            const std::string file = "rock" + std::to_string(index) + ".obj";
            {
                std::ofstream obj(models / file);
                const f32 x = static_cast<f32>(index) * 2.0f - 4.0f;
                for (u32 corner = 0; corner < 8; ++corner) {
                    obj << "v " << x + ((corner & 1u) != 0 ? 0.5f : -0.5f) << " " << ((corner & 2u) != 0 ? 0.5f : -0.5f)
                        << " " << ((corner & 4u) != 0 ? 0.5f : -0.5f) << "\n";
                }
                obj << "f 1 3 2\nf 2 3 4\nf 5 6 7\nf 6 8 7\nf 1 2 6\nf 1 6 5\n"
                    << "f 3 7 8\nf 3 8 4\nf 1 5 7\nf 1 7 3\nf 2 4 8\nf 2 8 6\n";
            }
            const core::json::document imported =
              editor.ok("asset.import", core::json::object({{"source", "models/" + file}}));
            const std::string rock = editor.create_entity("Rock " + std::to_string(index));
            (void) editor.ok(
              "component.add",
              core::json::object({
                {"entity", rock},
                {"type", "convex_collider"},
                {"value", core::json::object({{"mesh", std::string(imported.root()["uuid"].as_string())}})},
              })
            );
            rockGuids.push_back(rock);
        }
        // A collision mesh loads with the scene that names it, on the jobs: every rock's is loaded before the first
        // frame, so the frames below count only hull builds.
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", std::string(editor_test::TEST_SCENE)}}));
        wait_for_collision_meshes(editor, rockGuids);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().debug_draw().grid = false;
        editor.context().debug_draw().physics = true;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        CHECK(panel.colliders_drawn() == MAX_HULL_BUILDS_PER_FRAME);
        draw_pinned(editor, panel, scope);
        CHECK(panel.colliders_drawn() == ROCKS);
        // Each cube's hull: its front face's outline over its back face's, in script, about its place.
        const kit::rect picture = picture_of(panel);
        const f32 unit = picture.height() / 10.0f;
        const theme_colour &script = token(kit::colour_token::SCRIPT);
        for (usize index = 0; index < ROCKS; ++index) {
            CAPTURE(index);
            const f32 x = static_cast<f32>(index) * 2.0f - 4.0f;
            const kit::rect expected =
              kit::rect::at(picture.centre() + math::vec2((x - 0.5f) * unit, -0.5f * unit), math::vec2(unit));
            CHECK(kit_test::near(bounds_in(panel, script, expected.inset(-3.0f)), expected, 1.5f));
        }
        CONJURE_CHECK_NO_ALLOCATIONS(draw_pinned(editor, panel, scope));
        CHECK(panel.colliders_drawn() == ROCKS);
    }

    TEST_CASE("viewport_panel - each of Grid, Bounds and Physics changes the picture alone, and off it is as before") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        (void) add_box_collider(editor, "Solid", math::vec3(-4.0f, 1.0f, 0.0f), false);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 16.0f}}));
        editor.pump(1);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        editor_context::debug_draw_flags &flags = editor.context().debug_draw();
        const theme &shown = editor.context().themes().active();
        const auto set_flags = [&](bool grid, bool bounds, bool physics) {
            flags.grid = grid;
            flags.bounds = bounds;
            flags.physics = physics;
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
        };
        // Which marks the frame drew, by their colours inside the picture.
        struct marks {
            bool grid = false;
            bool bounds = false;
            bool colliders = false;
            u64 picture = 0;
        };
        const auto drawn = [&]() {
            const kit::rect picture = picture_of(panel);
            marks found = {};
            found.grid = vertices_in(panel, shown.chrome.grid, picture) > 0 ||
              vertices_in(panel, shown.chrome.gridMajor, picture) > 0;
            found.bounds = vertices_in(panel, token(kit::colour_token::MUTED), picture) > 0;
            found.colliders = vertices_in(panel, token(kit::colour_token::SCRIPT), picture) > 0;
            found.picture = picture_hash(panel, scope);
            return found;
        };
        set_flags(false, false, false);
        const marks none = drawn();
        CHECK_FALSE(none.grid);
        CHECK_FALSE(none.bounds);
        CHECK_FALSE(none.colliders);
        set_flags(true, false, false);
        const marks grid = drawn();
        CHECK(grid.grid);
        CHECK_FALSE(grid.bounds);
        CHECK_FALSE(grid.colliders);
        set_flags(false, true, false);
        const marks bounds = drawn();
        CHECK_FALSE(bounds.grid);
        CHECK(bounds.bounds);
        CHECK_FALSE(bounds.colliders);
        set_flags(false, false, true);
        const marks colliders = drawn();
        CHECK_FALSE(colliders.grid);
        CHECK_FALSE(colliders.bounds);
        CHECK(colliders.colliders);
        // Each changes the picture, each in its own way, and all three off give the picture as it was.
        CHECK(grid.picture != none.picture);
        CHECK(bounds.picture != none.picture);
        CHECK(colliders.picture != none.picture);
        CHECK(grid.picture != bounds.picture);
        CHECK(bounds.picture != colliders.picture);
        CHECK(grid.picture != colliders.picture);
        set_flags(false, false, false);
        CHECK(drawn().picture == none.picture);
        // All three together draw all three.
        set_flags(true, true, true);
        const marks all = drawn();
        CHECK(all.grid);
        CHECK(all.bounds);
        CHECK(all.colliders);
    }

    TEST_CASE("regression - prelanding scene-6 a small trigger reads dashed: its dashes run on around its circle") {
        // The review: each of a circle's 32 segments started its own dash, clamped to the segment, so a trigger sphere
        // whose segments are shorter than a dash (3 px) drew a solid circle, the same as a solid collider. Its dashes
        // run on from one segment to the next now: about half of its circle is gaps.
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        const auto add_ball = [&](std::string_view name, f32 x, bool trigger) {
            const std::string ball = editor.create_entity(name);
            (void) editor.ok(
              "entity.set_transform",
              core::json::object({{"entity", ball}, {"position", core::json::array({x, 3.0f, 0.0f})}})
            );
            (void) editor.ok(
              "component.add",
              core::json::object({
                {"entity", ball},
                {"type", "sphere_collider"},
                {"value", core::json::object({{"radius", 0.25f}, {"isTrigger", trigger}})},
              })
            );
        };
        add_ball("Solid", -3.0f, false);
        add_ball("Trigger", 3.0f, true);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(1);
        editor.context().debug_draw().grid = false;
        editor.context().debug_draw().physics = true;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        REQUIRE(panel.colliders_drawn() == 2);
        // At 100 % a unit is the picture's height over 10: the circles' segments are under 3 px.
        const kit::rect picture = picture_of(panel);
        const f32 unit = picture.height() / 10.0f;
        REQUIRE(2.0f * 3.14159f * 0.25f * unit / 32.0f < 3.0f);
        // The pixels each ball's lines cover on the backdrop, in a square about it.
        const testing::soft_raster raster = rasterise_last_frame(scope);
        const auto covered = [&](f32 x) {
            const math::vec2 centre = picture.centre() + math::vec2(x * unit, -3.0f * unit);
            const f32 half = 0.5f * unit;
            const core::rgba8 backdrop = raster.pixel(
              static_cast<u32>(centre.x - half - 2.0f),
              static_cast<u32>(centre.y - half - 2.0f)
            );
            usize count = 0;
            for (u32 y = static_cast<u32>(centre.y - half); y < static_cast<u32>(centre.y + half); ++y) {
                for (u32 x2 = static_cast<u32>(centre.x - half); x2 < static_cast<u32>(centre.x + half); ++x2) {
                    const core::rgba8 pixel = raster.pixel(x2, y);
                    const bool differs = pixel.r != backdrop.r || pixel.g != backdrop.g || pixel.b != backdrop.b;
                    count += differs ? 1 : 0;
                }
            }
            return count;
        };
        const usize solid = covered(-3.0f);
        const usize dashed = covered(3.0f);
        CAPTURE(solid);
        CAPTURE(dashed);
        REQUIRE(solid > 40);
        CHECK(dashed > solid / 4);
        CHECK(dashed * 4 < solid * 3);
    }

    TEST_CASE("regression - prelanding scene-2 lines out of view count, and the chip says what is left out") {
        // The review: the line budget counted only the lines the view kept, so a big collision mesh mostly out of view
        // was walked whole every frame; and a walk cut short left shapes out silently. Every line handed over counts
        // now, and while Bounds or Physics leaves shapes out the stats chip says so. editor UX round 2, item 8: Info
        // stays off here (its default), so the card holds that line alone: a cut-short walk is never silent.
        editor_test::headless_editor editor = {};
        const std::string first = add_centred_sprite(editor);
        const std::filesystem::path models = editor.project_directory() / "assets" / "models";
        std::filesystem::create_directories(models);
        {
            // A strip of 6000 triangles along x from the origin: 18000 edges, more than MAX_OVERLAY_LINES, though the
            // view shows a few of them.
            std::ofstream obj(models / "strip.obj");
            for (u32 index = 0; index <= 3000; ++index) {
                obj << "v " << index << " 0 0\nv " << index << " 1 0\n";
            }
            for (u32 index = 0; index < 3000; ++index) {
                const u32 a = index * 2 + 1;
                obj << "f " << a << " " << a + 2 << " " << a + 1 << "\nf " << a + 1 << " " << a + 2 << " " << a + 3
                    << "\n";
            }
        }
        const core::json::document imported =
          editor.ok("asset.import", core::json::object({{"source", "models/strip.obj"}}));
        const std::string ground = editor.create_entity("Ground");
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", ground},
            {"type", "mesh_collider"},
            {"value", core::json::object({{"mesh", std::string(imported.root()["uuid"].as_string())}})},
          })
        );
        // A collision mesh loads with the scene that names it, on the jobs: the strip's is loaded before the first
        // frame, so the frames below see its edges at once.
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", std::string(editor_test::TEST_SCENE)}}));
        wait_for_collision_meshes(editor, std::array{ground});
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().debug_draw().grid = false;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        // editor UX round 2, item 8: with Info off the card shows only while something is left out; empty otherwise.
        REQUIRE_FALSE(editor.context().debug_draw().info);
        const auto chip = [&]() {
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            return has_recorded(viewport_panel::STATS_KEY) ? overlay_text(viewport_panel::STATS_KEY) : std::string();
        };
        // Nothing on: no such line (and no card at all).
        CHECK(chip().empty());
        // Physics: the strip's edges run past the budget, so the walk is cut short and the chip says so, alone.
        editor.context().debug_draw().physics = true;
        const std::string physics = chip();
        CAPTURE(physics);
        CHECK(physics == "some colliders left out");
        CHECK(panel.colliders_drawn() == 0);
        // Bounds of a few sprites: whole, no line.
        editor.context().debug_draw().physics = false;
        editor.context().debug_draw().bounds = true;
        CHECK(chip().empty());
        CHECK(panel.bounds_drawn() == 1);
        // 1400 sprites in view: 16800 edges, past the budget.
        (void) editor.ok("entity.duplicate", core::json::object({{"entity", first}, {"count", 1400}}));
        editor.pump(1);
        CHECK(chip() == "some bounds left out");
        CHECK(panel.bounds_drawn() < 1400);
        // Both.
        editor.context().debug_draw().physics = true;
        CHECK(chip() == "some bounds and colliders left out");
    }

    TEST_CASE("viewport_panel - with Info off a cut-short Physics draw still shows the partial line") {
        // editor UX round 2, item 8 (decided with it): the stats card is an Info readout, but the line that says the
        // Physics overlay left shapes out shows with Info off too, alone on the card, so a missing collider is never
        // silent (04b 2386).
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        const std::string box = add_box_collider(editor, "Box", math::vec3(0.0f), false);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().debug_draw().grid = false;
        editor.context().debug_draw().physics = true;
        REQUIRE_FALSE(editor.context().debug_draw().info);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto card = [&]() {
            scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            return has_recorded(viewport_panel::STATS_KEY) ? overlay_text(viewport_panel::STATS_KEY) : std::string();
        };
        // One box: drawn whole, nothing left out, so with Info off no card.
        CHECK(card().empty());
        CHECK(panel.colliders_drawn() == 1);
        // 1400 more boxes in view: 1401 x 12 edges, past MAX_OVERLAY_LINES, so the walk is cut short.
        (void) editor.ok("entity.duplicate", core::json::object({{"entity", box}, {"count", 1400}}));
        editor.pump(1);
        CHECK(card() == "some colliders left out");
        CHECK(panel.colliders_drawn() < 1401);
        // Still no cursor chip: Info is off.
        CHECK_FALSE(has_recorded(viewport_panel::CURSOR_KEY));
        CHECK_FALSE(panel.cursor_point().has_value());
        // Info on: the card holds the readouts and the partial line after them.
        editor.context().debug_draw().info = true;
        const std::string withInfo = card();
        CAPTURE(withInfo);
        CHECK(withInfo.find("entities ") != std::string::npos);
        CHECK(withInfo.ends_with("some colliders left out"));
        CHECK(has_recorded(viewport_panel::CURSOR_KEY));
    }

    TEST_CASE("viewport_panel - steady frames with Grid, Bounds and Physics on allocate nothing, in 2D and 3D") {
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        (void) add_box_collider(editor, "Solid", math::vec3(-4.0f, 1.0f, 0.0f), false);
        (void) add_box_collider(editor, "Trigger", math::vec3(4.0f, 1.0f, 0.0f), true);
        editor.context().selection().set(guids_of(guid));
        editor_context::debug_draw_flags &flags = editor.context().debug_draw();
        flags.grid = true;
        flags.bounds = true;
        flags.physics = true;
        // editor UX round 2, item 8: Info on, so the steady frame still writes the stats card and the cursor chip.
        flags.info = true;
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        for (const char *mode : {"2d", "3d"}) {
            CAPTURE(mode);
            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
            if (std::string_view(mode) == "3d") {
                (void) editor.ok(
                  "view.set_camera",
                  core::json::object({
                    {"position", core::json::array({0.0f, 6.0f, 10.0f})},
                    {"target", core::json::array({0.0f, 0.0f, 0.0f})},
                  })
                );
            }
            for (int frame = 0; frame < 4; ++frame) {
                draw_pinned(editor, panel, scope);
            }
            CONJURE_CHECK_NO_ALLOCATIONS(draw_pinned(editor, panel, scope));
            CHECK(panel.grid_lines_drawn() > 0);
            CHECK(panel.bounds_drawn() == 1);
            CHECK(panel.colliders_drawn() == 2);
        }
    }

    TEST_CASE("regression - real-window v13-2: where a collider meets its entity's bounds, the collider shows") {
        // The real window: a flat box collider as large as its sprite was hidden under the Bounds overlay's muted
        // outline. The overlays stack in the options strip's order, the bounds under the colliders.
        editor_test::headless_editor editor = {};
        const std::string cell = add_box_collider(editor, "Cell", math::vec3(0.0f), false);
        (void) editor.ok(
          "component.add",
          core::json::object({
            {"entity", cell},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({2.0f, 2.0f})}})},
          })
        );
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 16.0f}}));
        editor.pump(2);
        // Autumn: its muted and its script are no other mark's.
        use_theme(editor, "Autumn");
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        uiKit.kit().apply_theme(editor.context().themes().active());
        draw_pinned(editor, panel, scope);
        draw_pinned(editor, panel, scope);
        const kit::rect picture = picture_of(panel);
        // The sprite's 2 x 2 quad and the box's faces seen end on: one square, a unit being the picture's height / 16.
        const f32 unit = picture.height() / 16.0f;
        const kit::rect square = kit::rect::at(picture.centre() - math::vec2(unit), math::vec2(2.0f * unit));
        const kit::rect around = square.inset(-3.0f);
        const theme_colour &muted = token(kit::colour_token::MUTED);
        const theme_colour &script = token(kit::colour_token::SCRIPT);
        REQUIRE(vertices_in(panel, muted, around) == 0);
        REQUIRE(vertices_in(panel, script, around) == 0);
        editor.context().debug_draw().bounds = true;
        editor.context().debug_draw().physics = true;
        draw_pinned(editor, panel, scope);
        CHECK(panel.bounds_drawn() == 1);
        CHECK(panel.colliders_drawn() == 1);
        CHECK(kit_test::near(bounds_in(panel, muted, around), square, 1.5f));
        CHECK(kit_test::near(bounds_in(panel, script, around), square, 1.5f));
        // The order ImGui draws the window's triangles in (its commands' indices): the first and last of a colour.
        struct drawn_span {
            usize first = 0;
            usize last = 0;
        };
        const auto drawn = [&panel, &around](const theme_colour &colour) {
            const ImGuiWindow *window = panel_window(panel);
            REQUIRE(window != nullptr);
            const ImDrawList &list = *window->DrawList;
            const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
            std::optional<drawn_span> span = std::nullopt;
            usize order = 0;
            for (const ImDrawCmd &command : list.CmdBuffer) {
                for (u32 element = 0; element < command.ElemCount; ++element) {
                    const u32 index = command.VtxOffset + list.IdxBuffer[static_cast<int>(command.IdxOffset + element)];
                    const ImDrawVert &vertex = list.VtxBuffer[static_cast<int>(index)];
                    const bool inside = vertex.pos.x >= around.min.x && vertex.pos.x <= around.max.x &&
                      vertex.pos.y >= around.min.y && vertex.pos.y <= around.max.y;
                    if (vertex.col == packed && inside) {
                        span = drawn_span{.first = span.has_value() ? span->first : order, .last = order};
                    }
                    ++order;
                }
            }
            return span;
        };
        const std::optional<drawn_span> boundsDrawn = drawn(muted);
        const std::optional<drawn_span> collidersDrawn = drawn(script);
        REQUIRE(boundsDrawn.has_value());
        REQUIRE(collidersDrawn.has_value());
        // Every collider line after every bounds line: where they meet, the collider's shows.
        CHECK(collidersDrawn->first > boundsDrawn->last);
    }

#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("viewport_panel - the camera frame's label keeps clear of the stats chip and the disc at any width") {
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        add_game_camera(editor);
        // editor UX round 2, item 8: the stats card shows with Info on (off by default).
        editor.context().debug_draw().info = true;
        // The editor's 2D view at 100 % on the game camera's spot: the game's 10 units are the picture's whole height.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 900.0f));
        editor_test::ui_kit uiKit;
        usize labelled = 0;
        for (f32 width = 260.0f; width <= 1600.0f; width += 37.0f) {
            CAPTURE(width);
            const math::vec2 size(width, 640.0f);
            draw_at(editor, panel, scope, size);
            draw_at(editor, panel, scope, size);
            REQUIRE(panel.camera_frame_drawn());
            if (!has_recorded(viewport_panel::CAMERA_FRAME_KEY)) {
                continue;
            }
            ++labelled;
            const kit::rect label = recorded(viewport_panel::CAMERA_FRAME_KEY).bounds;
            const kit::rect picture = picture_of(panel);
            CHECK(label.min.x >= picture.min.x);
            CHECK(label.min.y >= picture.min.y);
            CHECK(label.max.x <= picture.max.x);
            CHECK(label.max.y <= picture.max.y);
            for (const std::string_view key : {viewport_panel::STATS_KEY, viewport_panel::VIEW_AXES_KEY}) {
                CAPTURE(key);
                if (!has_recorded(key)) {
                    continue;
                }
                const kit::rect overlay = recorded(key).bounds;
                const bool meets = label.min.x < overlay.max.x && overlay.min.x < label.max.x &&
                  label.min.y < overlay.max.y && overlay.min.y < label.max.y;
                CHECK_FALSE(meets);
            }
        }
        CHECK(labelled > 25);
    }

    TEST_CASE("viewport_panel - the play outline is drawn last, closed on all four sides") {
        // editor UX round 2, item 10: the 2 px play outline is stroked again after the marks, the gizmo and every
        // overlay, so nothing breaks it: here the Move gizmo at the picture's left edge, Info on (the stats card and
        // the cursor chip), and the game camera's frame on the picture's top and bottom edges.
        editor_test::headless_editor editor = {};
        const std::string guid = add_centred_sprite(editor);
        add_game_camera(editor);
        editor.context().debug_draw().info = true;
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 900.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 size(996.0f, 509.0f);
        draw_at(editor, panel, scope, size);
        // The sprite moved so its centre (the gizmo's) lies 6 px inside the picture's left edge, and selected.
        const f32 unitsPerPixel = editor.context().camera().world_units_per_pixel(panel.rect_size().y);
        const f32 edgeX = -(panel.rect_size().x * 0.5f - 6.0f) * unitsPerPixel;
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", guid}, {"position", core::json::array({edgeX, 0.0f, 0.0f})}})
        );
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        (void) editor.ok("play.start");
        editor.pump(2);
        scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
        draw_at(editor, panel, scope, size);
        draw_at(editor, panel, scope, size);
        const kit::rect picture = picture_of(panel);
        REQUIRE(panel.camera_frame_drawn());
        REQUIRE(has_recorded(viewport_panel::STATS_KEY));
        REQUIRE(has_recorded(viewport_panel::CURSOR_KEY));
        // The gizmo's handles reach across the left edge.
        const kit::rect leftEdge{
          picture.min - math::vec2(40.0f, 0.0f),
          math::vec2(picture.min.x + 40.0f, picture.max.y),
        };
        REQUIRE(vertices_in(panel, token(kit::colour_token::AXIS_X), leftEdge) +
                  vertices_in(panel, token(kit::colour_token::AXIS_Y), leftEdge) >
                0);

        // The window's triangles over the picture in the order ImGui draws them (its commands' indices): the last ones
        // are the outline's, in play, and no other vertex comes after them.
        const theme_colour &play = token(kit::colour_token::PLAY);
        const ImU32 packed = IM_COL32(play.r, play.g, play.b, play.a);
        const kit::rect around = picture.inset(-3.0f);
        const ImGuiWindow *window = panel_window(panel);
        REQUIRE(window != nullptr);
        const ImDrawList &list = *window->DrawList;
        std::vector<ImDrawVert> drawn = {};
        for (const ImDrawCmd &command : list.CmdBuffer) {
            for (u32 element = 0; element < command.ElemCount; ++element) {
                const u32 index = command.VtxOffset + list.IdxBuffer[static_cast<int>(command.IdxOffset + element)];
                const ImDrawVert &vertex = list.VtxBuffer[static_cast<int>(index)];
                const bool inside = vertex.pos.x >= around.min.x && vertex.pos.x <= around.max.x &&
                  vertex.pos.y >= around.min.y && vertex.pos.y <= around.max.y;
                if (inside) {
                    drawn.push_back(vertex);
                }
            }
        }
        REQUIRE_FALSE(drawn.empty());
        usize firstOfLast = drawn.size();
        while (firstOfLast > 0 && drawn[firstOfLast - 1].col == packed) {
            --firstOfLast;
        }
        REQUIRE(firstOfLast < drawn.size());
        kit::rect last{math::vec2(1.0e9f), math::vec2(-1.0e9f)};
        std::array<bool, 4> edges = {};
        for (usize index = firstOfLast; index < drawn.size(); ++index) {
            const math::vec2 at(drawn[index].pos.x, drawn[index].pos.y);
            last.min = glm::min(last.min, at);
            last.max = glm::max(last.max, at);
            edges[0] = edges[0] || std::abs(at.x - picture.min.x) <= 1.5f;
            edges[1] = edges[1] || std::abs(at.x - picture.max.x) <= 1.5f;
            edges[2] = edges[2] || std::abs(at.y - picture.min.y) <= 1.5f;
            edges[3] = edges[3] || std::abs(at.y - picture.max.y) <= 1.5f;
        }
        // The last run is the whole outline: 2 px just inside the picture's edge on all four sides (the anti-aliased
        // quad reaching a pixel past it, as the picture's own border).
        CHECK(kit_test::near(last, picture.inset(-1.0f), 0.01f));
        CHECK(edges == std::array<bool, 4>{true, true, true, true});
        // Edit mode: no outline at all.
        (void) editor.ok("play.stop");
        draw_at(editor, panel, scope, size);
        CHECK(editor_test::count_vertices(panel_window(panel), play) == 0);
    }

    TEST_CASE("regression - prelanding the camera frame's label at 100 % lies inside the frame, right of the chip") {
        // The fixture's 2D view at 100 %: the game camera's frame is the picture's whole height, its top on the
        // picture's, so no label fits above it. The label goes inside the frame, right of the stats chip, which in the
        // real window grew over it (a wider second line with its GPU time).
        editor_test::headless_editor editor = {};
        (void) add_centred_sprite(editor);
        add_game_camera(editor);
        // editor UX round 2, item 8: the stats card shows with Info on (off by default).
        editor.context().debug_draw().info = true;
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("play.start");
        editor.pump(2);
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 900.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 size(996.0f, 509.0f);
        draw_at(editor, panel, scope, size);
        draw_at(editor, panel, scope, size);
        REQUIRE(panel.camera_frame_drawn());
        REQUIRE(has_recorded(viewport_panel::CAMERA_FRAME_KEY));
        REQUIRE(has_recorded(viewport_panel::STATS_KEY));
        const kit::rect picture = picture_of(panel);
        const kit::rect label = recorded(viewport_panel::CAMERA_FRAME_KEY).bounds;
        const kit::rect stats = recorded(viewport_panel::STATS_KEY).bounds;
        const kit::rect dashes = bounds_in(panel, token(kit::colour_token::FRAME), picture.inset(-1.0f));
        // editor UX round 2, item 9: the name alone.
        CHECK(recorded_text(viewport_panel::CAMERA_FRAME_KEY) == "Main");
        CHECK(std::abs(dashes.min.y - picture.min.y) <= 3.0f);
        CHECK(label.min.x >= stats.max.x);
        CHECK(label.min.y >= picture.min.y);
        CHECK(label.min.y < stats.max.y);
        CHECK(label.min.x > dashes.min.x);
        // The frame's top and bottom edges lie under the play border, which shows whole over them: the marks end at
        // its inner edge while it frames the picture. The border's two rows at the top and its inner row at the bottom
        // (this test's floating window clips its last row of pixels, its own border).
        const theme_colour &play = editor.context().themes().active().colours.play;
        const testing::soft_raster raster = rasterise_last_frame(scope);
        const u32 top = static_cast<u32>(picture.min.y);
        const u32 bottom = static_cast<u32>(picture.max.y) - 2;
        usize covered = 0;
        for (u32 x = static_cast<u32>(dashes.min.x) + 1; x < static_cast<u32>(dashes.max.x); ++x) {
            for (const u32 y : {top, top + 1, bottom}) {
                const core::rgba8 pixel = raster.pixel(x, y);
                covered += pixel.r == play.r && pixel.g == play.g && pixel.b == play.b ? 0 : 1;
            }
        }
        CHECK(covered == 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("viewport_panel - the Game view and the renderer's debug draw never show Grid, Bounds or Physics") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 10.0f));
        const core::json::document box = fixture.ok("entity.create", core::json::object({{"name", "Box"}}));
        const std::string guid(box.root()["guid"].as_string());
        (void) fixture.ok(
          "component.add",
          core::json::object({
            {"entity", guid},
            {"type", "sprite"},
            {"value", core::json::object({{"size", core::json::array({2.0f, 2.0f})}})},
          })
        );
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        (void) fixture.ok("component.add", core::json::object({{"entity", guid}, {"type", "box_collider"}}));
#endif
        // view.debug_draw turns the three on (the fixture is an --offscreen session, which has a viewport).
        const core::json::document flags = fixture.ok(
          "view.debug_draw",
          core::json::object({{"grid", true}, {"bounds", true}, {"physics", true}})
        );
        CHECK(flags.root()["grid"].as_bool());
        CHECK(flags.root()["bounds"].as_bool());
        CHECK(flags.root()["physics"].as_bool());
        (void) fixture.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 4.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel scenePanel = {};
        game_panel gamePanel = {};
        const auto frame = [&]() {
            scenePanel.update(context);
            gamePanel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 400.0f), ImGuiCond_Always);
                scenePanel.draw(context);
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 400.0f), ImGuiCond_Always);
                gamePanel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame();
        };
        for (int index = 0; index < 4; ++index) {
            frame();
        }
        // The Scene view draws them, over its own picture.
        CHECK(scenePanel.grid_lines_drawn() > 0);
        CHECK(scenePanel.bounds_drawn() >= 1);
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        CHECK(scenePanel.colliders_drawn() == 1);
#endif
        // The Game view draws none of their colours.
        const theme &shown = context.themes().active();
        const ImGuiWindow *game = ImGui::FindWindowByName(std::string(gamePanel.window_name()).c_str());
        REQUIRE(game != nullptr);
        for (const theme_colour &colour : {
               shown.chrome.grid,
               shown.chrome.gridMajor,
               token(kit::colour_token::MUTED),
               token(kit::colour_token::SCRIPT),
             }) {
            CAPTURE(to_string(colour));
            CHECK(editor_test::count_vertices(game, colour) == 0);
        }
        // Nothing went through the renderer's debug draw, which every camera view draws (a scene camera's screenshot
        // and an exported game too): no debug line was submitted or drawn.
        REQUIRE(fixture.last_window_scene() != nullptr);
        CHECK(fixture.last_window_scene()->debugDraw.empty());
        CHECK(fixture.window_renderer().stats().debugVerticesDrawn == 0);
        CHECK(fixture.engine_renderer().stats().debugVerticesDrawn == 0);
        // view.debug_draw turns them off again, as the strip's checkboxes do.
        (void) fixture.ok(
          "view.debug_draw",
          core::json::object({{"grid", false}, {"bounds", false}, {"physics", false}})
        );
        frame();
        CHECK(scenePanel.grid_lines_drawn() == 0);
        CHECK(scenePanel.bounds_drawn() == 0);
        CHECK(scenePanel.colliders_drawn() == 0);
    }

#endif

    TEST_CASE("viewport_panel - the 2D button names the mode at icon size and stays unlit") {
        editor_test::headless_editor editor = {};
        viewport_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        for (const bool twoD : {false, true, false}) {
            CAPTURE(twoD);
            const std::string_view mode = twoD ? "2d" : "3d";
            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
            scope.set_mouse(math::vec2(400.0f, 400.0f), false);
            draw_pinned(editor, panel, scope);
            draw_pinned(editor, panel, scope);
            const kit::record_item &button = recorded(viewport_panel::TWO_D_KEY);
            CHECK(recorded_text(viewport_panel::TWO_D_KEY) == (twoD ? "2D" : "3D"));
            CHECK(button.bounds.width() == 24.0f);
            CHECK(button.bounds.height() == 24.0f);
            CHECK(button.fill == kit::colour_token::CLEAR);
            CHECK(has_recorded("##fly.speed") == !twoD);
            // The text is drawn, inside the button.
            const kit::rect drawn = bounds_in(panel, token(button.text), button.bounds);
            CHECK(vertices_in(panel, token(button.text), button.bounds) > 0);
            CHECK(button.bounds.contains(drawn.min));
            CHECK(button.bounds.contains(drawn.max));
            scope.set_mouse(button.bounds.centre(), false);
            for (i32 frame = 0; frame < 41; ++frame) {
                draw_pinned(editor, panel, scope);
            }
            CHECK(find_text(kit::widget_kind::LABEL, twoD ? "2D view" : "3D view") != nullptr);
        }
    }

    TEST_CASE("viewport_panel - its tab shows its title alone, no icon") {
        const viewport_panel panel = {};
        CHECK(panel.icon().empty());
    }
}
