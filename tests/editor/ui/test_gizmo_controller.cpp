#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "editor_test_support.h"

#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"

#include "editor/kit/typography.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/undo_stack.h"

#include <ImGuizmo.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// gizmo_controller.h (docs/design/04_editor.md 3.9): ImGuizmo over the selection, edits through component.set_many;
// its axes in the kit's axis tokens and, in an edit, a hovered or dragged axis handle in that axis's own hover colour
// (04b 3.16.2, 3.16.12). The rings of Rotate and Universal are the editor's own (rotate_rings.h).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

TEST_SUITE("editor/ui/gizmo_controller") {

    namespace {
        struct drag_scene {
            editor_test::headless_editor editor = {};
            const std::string guid = editor.create_entity("Handle");
            gizmo_controller gizmo = {};
            imgui_frame_scope scope{math::vec2(960.0f, 480.0f)};
            const math::vec2 centre = math::vec2(320.0f, 240.0f);

            drag_scene() {
                (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
                (void) editor.ok("view.set_camera", core::json::object({
                  {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})}
                }));
            }

            math::transform local(const std::string &id) {
                return *editor.scene().local_transform_of(editor.scene().find_guid(*core::uuid::parse(id)));
            }

            void frame(math::vec2 mouse, bool down) {
                scope.set_mouse(mouse, down);
                scope.begin_frame();
                ImGui::SetNextWindowPos(ImVec2(640.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(320.0f, 480.0f));
                ImGui::Begin("Inspector");
                ImGui::End();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
                ImGui::Begin("Scene");
                (void) gizmo.draw(editor.context(), math::vec2(0.0f), 2.0f * centre);
                ImGui::End();
                scope.end_frame();
            }

            void hover(math::vec2 mouse) {
                frame(mouse, false);
                frame(mouse, false);
            }
        };

        /// <summary>
        /// The handle of a scale that is held or under the pointer: the Scale tool's, or ImGuizmo's in Universal.
        /// </summary>
        std::optional<scale_handle> scale_handle_at(const gizmo_controller &gizmo) {
            if (gizmo.active_operation() == gizmo_operation::SCALE) {
                return gizmo.lit_scale();
            }
            const ImGuizmo::MOVETYPE type =
              gizmo.is_dragging() ? ImGuizmo::GetActiveHandleType() : ImGuizmo::GetHoveredHandleType();
            if (type < ImGuizmo::MT_SCALE_X || type > ImGuizmo::MT_SCALE_Z) {
                return std::nullopt;
            }
            return static_cast<scale_handle>(type - ImGuizmo::MT_SCALE_X);
        }
    }

    TEST_CASE("gizmo_controller - releasing Scale or Rotate over the Inspector frees the next edit") {
        drag_scene view = {};
        auto press = view.centre;
        SUBCASE("Scale") {
            view.gizmo.set_operation(gizmo_operation::SCALE);
            view.hover(press);
        }
        SUBCASE("Rotate") {
            view.gizmo.set_operation(gizmo_operation::ROTATE);
            for (f32 offset = 24.0f; offset < 150.0f; offset += 2.0f) {
                press = view.centre + math::vec2(offset, -offset);
                view.hover(press);
                if (view.gizmo.is_over()) {
                    break;
                }
            }
        }
        REQUIRE(view.gizmo.is_over());
        view.frame(press, true);
        view.frame(press + math::vec2(22.0f, 0.0f), true);
        REQUIRE(view.gizmo.is_dragging());
        REQUIRE(view.editor.context().undo().has_transaction(0));
        view.frame(math::vec2(800.0f, 160.0f), false);
        CHECK_FALSE(view.gizmo.is_dragging());
        CHECK_FALSE(view.editor.context().undo().has_transaction(0));
        CHECK_FALSE(ImGuizmo::IsUsing());
        const auto changes = view.gizmo.manipulation_count();
        view.frame(view.centre, false);
        CHECK(view.gizmo.manipulation_count() == changes);
    }

    TEST_CASE("gizmo_controller - a Scale drag ends on release after leaving a stationary Scene window") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        auto &context = view.editor.context();
        // An empty window can follow its initial press and stay hovered throughout the drag.
        // Keep the Scene in place like a docked panel and check which window actually gets the release.
        const auto draw = [&](math::vec2 mouse, bool down) {
            view.scope.set_mouse(mouse, down);
            view.scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(640.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(320.0f, 480.0f));
            ImGui::Begin("Inspector");
            ImGui::End();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
            ImGui::Begin("Scene", nullptr, ImGuiWindowFlags_NoMove);
            (void) view.gizmo.draw(context, math::vec2(0.0f), 2.0f * view.centre);
            ImGui::End();
            view.scope.end_frame();
        };
        draw(view.centre, false);
        draw(view.centre, false);
        REQUIRE(view.gizmo.is_over());
        draw(view.centre, true);
        draw(view.centre + math::vec2(22.0f, 0.0f), true);
        const math::vec2 outside(800.0f, 160.0f);
        draw(outside, true);
        REQUIRE(ImGui::GetCurrentContext()->HoveredWindow == ImGui::FindWindowByName("Inspector"));
        REQUIRE(view.gizmo.is_dragging());
        REQUIRE(context.undo().has_transaction(0));
        draw(outside, false);
        CHECK(ImGui::GetCurrentContext()->HoveredWindow == ImGui::FindWindowByName("Inspector"));
        CHECK_FALSE(view.gizmo.is_dragging());
        CHECK_FALSE(context.undo().has_transaction(0));
        CHECK_FALSE(ImGuizmo::IsUsing());
    }

    TEST_CASE("gizmo_controller - a collapsed Scene picture finishes a held drag once") {
        drag_scene view = {};
        auto &context = view.editor.context();
        const usize before = context.undo().size();
        view.hover(view.centre);
        view.frame(view.centre, true);
        const auto point = view.centre + math::vec2(30.0f, 0.0f);
        view.frame(point, true);
        REQUIRE(view.gizmo.is_dragging());
        REQUIRE(context.undo().has_transaction(0));
        view.scope.set_mouse(point, true);
        view.scope.begin_frame();
        ImGui::Begin("Scene");
        (void) view.gizmo.draw(context, math::vec2(0.0f), math::vec2(0.0f));
        ImGui::End();
        view.scope.end_frame();
        CHECK_FALSE(view.gizmo.is_dragging());
        CHECK_FALSE(context.undo().has_transaction(0));
        CHECK(context.undo().size() == before + 1);
        view.frame(point, false);
        CHECK(context.undo().size() == before + 1);
    }

    TEST_CASE("gizmo_controller - Escape and Play transitions end a held drag before another delta") {
        drag_scene view = {};
        bool stop = false;
        bool start = false;
        SUBCASE("Stop") {
            (void) view.editor.ok("play.start");
            stop = true;
        }
        SUBCASE("Play") {
            start = true;
        }
        SUBCASE("Escape") {
        }
        view.hover(view.centre);
        view.frame(view.centre, true);
        view.frame(view.centre + math::vec2(30.0f, 0.0f), true);
        REQUIRE(view.gizmo.is_dragging());
        REQUIRE(view.local(view.guid).position.x > 0.0f);
        if (stop || start) {
            (void) view.editor.ok(stop ? "play.stop" : "play.start");
        } else {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        }
        const auto expected = view.local(view.guid).position;
        if (stop) {
            CHECK(expected == math::vec3(0.0f));
        }
        view.frame(view.centre + math::vec2(60.0f, 0.0f), true);
        CHECK_FALSE(view.gizmo.is_dragging());
        CHECK_FALSE(view.editor.context().undo().has_transaction(0));
        view.frame(view.centre + math::vec2(90.0f, 0.0f), false);
        CHECK(view.local(view.guid).position == expected);
    }

    TEST_CASE("gizmo_controller - the Universal centre still snaps in world space") {
        drag_scene view = {};
        (void) view.editor.ok("entity.set_transform", core::json::object({
          {"entity", view.guid}, {"rotation", core::json::array({0.0f, 0.0f, 0.38268343f, 0.92387953f})}
        }));
        view.editor.pump(1);
        view.gizmo.set_operation(gizmo_operation::UNIVERSAL);
        view.gizmo.set_snap(true, 0.5f, 15.0f, 0.1f);
        view.hover(view.centre);
        view.frame(view.centre, true);
        const auto end = view.centre + math::vec2(40.0f, 0.0f);
        view.frame(end, true);
        view.frame(end, false);
        const auto position = view.local(view.guid).position;
        CHECK(position.x > 0.0f);
        CHECK(position.x == doctest::Approx(std::round(position.x * 2.0f) * 0.5f));
        CHECK(position.y == doctest::Approx(0.0f));
    }

    TEST_CASE("gizmo_controller - Global scale follows a turned axis") {
        drag_scene view = {};
        (void) view.editor.ok("entity.set_transform", core::json::object({
          {"entity", view.guid}, {"rotation", core::json::array({0.0f, 0.0f, 0.38268343f, 0.92387953f})}
        }));
        view.editor.pump(1);
        view.gizmo.set_operation(gizmo_operation::UNIVERSAL);
        SUBCASE("Scale") {
            view.gizmo.set_operation(gizmo_operation::SCALE);
        }
        SUBCASE("Universal") {
        }
        // Local Y points up and left. Locate the actual handle at this zoom.
        const math::vec2 axis(-1.0f, -1.0f);
        auto press = view.centre;
        for (f32 offset = 18.0f; offset < 140.0f; offset += 2.0f) {
            press = view.centre + offset * axis;
            view.hover(press);
            if (scale_handle_at(view.gizmo) == scale_handle::Y) {
                break;
            }
        }
        REQUIRE(scale_handle_at(view.gizmo) == scale_handle::Y);
        view.frame(press, true);
        REQUIRE(scale_handle_at(view.gizmo) == scale_handle::Y);
        view.frame(press + 20.0f * axis, true);
        view.frame(press + 20.0f * axis, false);
        const auto scale = view.local(view.guid).scale;
        CHECK(scale.y > 1.1f);
        CHECK(scale.x == 1.0f);
        CHECK(scale.z == 1.0f);
    }

    TEST_CASE("regression - a rotation ring seen from its edge answers beside its line, and the nearest ring wins") {
        // The maintainer's report: a ring seen from its edge lit up only on the exact pixel of its line.
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::ROTATE);
        math::vec2 along(0.0f, -20.0f);
        SUBCASE("perspective") {
        }
        SUBCASE("orthographic") {
            (void) view.editor.ok("view.set_camera", core::json::object({
              {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
              {"orthographic", true}, {"orthographicHeight", 10}
            }));
        }
        SUBCASE("Universal, on the side without an arrow") {
            view.gizmo.set_operation(gizmo_operation::UNIVERSAL);
            // Outside the circle that scales every axis. Y's arrow is as long up as down here, so rounding decides
            // where ImGuizmo draws it.
            along.y = -26.0f;
            view.hover(view.centre + along);
            if (ImGuizmo::GetHoveredHandleType() != ImGuizmo::MT_NONE) {
                along.y = -along.y;
            }
            view.hover(view.centre + math::vec2(200.0f, 200.0f));
            REQUIRE_FALSE(view.gizmo.is_over());
        }
        // Looking down Z, X's ring is a vertical line through the centre and Y's a horizontal one.
        for (const f32 beside : {-7.0f, -4.0f, -1.0f, 0.0f, 1.0f, 4.0f, 7.0f}) {
            CAPTURE(beside);
            view.hover(view.centre + along + math::vec2(beside, 0.0f));
            CHECK(view.gizmo.is_over());
            CHECK(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
        }
        for (const f32 beside : {-12.0f, 12.0f}) {
            CAPTURE(beside);
            view.hover(view.centre + along + math::vec2(beside, 0.0f));
            CHECK_FALSE(view.gizmo.is_over());
        }
        if (view.gizmo.operation() == gizmo_operation::ROTATE) {
            view.hover(view.centre + math::vec2(-20.0f, 7.0f));
            CHECK(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::Y));
            view.hover(view.centre + math::vec2(4.0f, 6.0f));
            CHECK(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
            view.hover(view.centre + math::vec2(6.0f, 4.0f));
            CHECK(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::Y));
        }
    }

    TEST_CASE("gizmo_controller - the readout beside a drag grows with the UI scale") {
        const std::array<std::filesystem::path, 1> fonts = {editor_test::bundled_font_folder()};
        // How high the readout's letters stand at a UI scale, told by their shadow's colour.
        const auto letters = [&](gizmo_operation operation, f32 scale) {
            drag_scene view = {};
            editor_test::ui_kit uiKit;
            const auto theme = uiKit.kit().applied_theme();
            REQUIRE(theme.has_value());
            CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(*theme, scale, fonts));
            view.gizmo.set_operation(operation);
            const bool turns = operation == gizmo_operation::ROTATE;
            const math::vec2 press = view.centre + (turns ? math::vec2(3.0f, 10.0f) : math::vec2(0.0f));
            view.hover(press);
            view.frame(press, true);
            REQUIRE(view.gizmo.is_dragging());
            view.frame(press + math::vec2(12.0f, -20.0f), true);
            view.frame(press + math::vec2(14.0f, -24.0f), true);
            const ImU32 shadow = ImGui::ColorConvertFloat4ToU32(ImGuizmo::GetStyle().Colors[ImGuizmo::TEXT_SHADOW]);
            const ImVec2 white = ImGui::GetIO().Fonts->TexUvWhitePixel;
            f32 top = 480.0f;
            f32 bottom = 0.0f;
            for (const ImDrawList *list : CONJURE_REQUIRE_NOT_NULL(ImGui::GetDrawData()).CmdLists) {
                for (const ImDrawVert &vertex : list->VtxBuffer) {
                    // Inside the window's border, which is as dark.
                    const bool glyph = vertex.pos.x > 10.0f && vertex.pos.x < 630.0f &&
                      (vertex.uv.x != white.x || vertex.uv.y != white.y);
                    if (glyph && vertex.col == shadow && std::string_view(list->_OwnerName) == "Scene") {
                        top = std::min(top, vertex.pos.y);
                        bottom = std::max(bottom, vertex.pos.y);
                    }
                }
            }
            REQUIRE(bottom > top);
            return bottom - top;
        };
        for (const auto operation : {gizmo_operation::ROTATE, gizmo_operation::TRANSLATE, gizmo_operation::SCALE}) {
            CAPTURE(static_cast<i32>(operation));
            const f32 small = letters(operation, 1.0f);
            const f32 large = letters(operation, 2.0f);
            CHECK(small > 6.0f);
            CHECK(small < 16.0f);
            CHECK(large > small * 1.7f);
            CHECK(large < small * 2.3f);
        }
    }

    TEST_CASE("regression - a ring seen from its edge turns with the pointer's way along it, without jumps") {
        const auto turn = [](f32 wobble, bool snap) {
            drag_scene view = {};
            view.gizmo.set_operation(gizmo_operation::ROTATE);
            view.gizmo.set_snap(snap, 0.5f, 15.0f, 0.1f);
            const usize undoBefore = view.editor.context().undo().size();
            const math::vec2 press = view.centre + math::vec2(3.0f, 10.0f);
            view.hover(press);
            REQUIRE(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
            view.frame(press, true);
            REQUIRE(view.gizmo.is_dragging());
            CHECK(view.local(view.guid).rotation.w == doctest::Approx(1.0f));
            std::vector<f32> angles = {};
            for (i32 step = 1; step <= 10; ++step) {
                const f32 across = step % 2 == 0 ? wobble : -wobble;
                view.frame(press + math::vec2(across, -4.0f * static_cast<f32>(step)), true);
                CHECK(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
                const math::quat turned = view.local(view.guid).rotation;
                // About X alone. The side that faces the camera follows the pointer up, which is a turn below zero.
                CHECK(std::abs(turned.y) < 1.0e-4f);
                CHECK(std::abs(turned.z) < 1.0e-4f);
                angles.push_back(-glm::degrees(2.0f * std::atan2(turned.x, turned.w)));
            }
            view.frame(press + math::vec2(0.0f, -40.0f), false);
            CHECK_FALSE(view.gizmo.is_dragging());
            CHECK(view.editor.context().undo().size() == undoBefore + 1);
            (void) view.editor.ok("history.undo");
            CHECK(view.local(view.guid).rotation.w == doctest::Approx(1.0f));
            return angles;
        };
        const std::vector<f32> straight = turn(0.0f, false);
        const std::vector<f32> wobbling = turn(5.0f, false);
        const std::vector<f32> snapped = turn(5.0f, true);
        REQUIRE(straight.size() == 10);
        // The ring spans 38 pixels from its centre, so 40 pixels along it are about a radian.
        CHECK(straight.back() > 50.0f);
        CHECK(straight.back() < 75.0f);
        for (usize index = 0; index < straight.size(); ++index) {
            CAPTURE(index);
            const f32 before = index == 0 ? 0.0f : straight[index - 1];
            CHECK(straight[index] - before == doctest::Approx(straight.back() / 10.0f).epsilon(0.02));
            CHECK(wobbling[index] == doctest::Approx(straight[index]).epsilon(0.02));
            CHECK(snapped[index] == doctest::Approx(15.0f * std::round(straight[index] / 15.0f)).epsilon(0.001));
        }
    }

    TEST_CASE("gizmo_controller - a ring seen at ten degrees to its edge turns with the way along it too") {
        // On the ring's own plane a pixel across it would be six along the eye's way, and the object would jump.
        const auto turn = [](f32 wobble) {
            drag_scene view = {};
            const f32 half = glm::radians(5.0f);
            (void) view.editor.ok("entity.set_transform", core::json::object({
              {"entity", view.guid}, {"rotation", core::json::array({0.0f, std::sin(half), 0.0f, std::cos(half)})}
            }));
            view.editor.pump(1);
            view.gizmo.set_operation(gizmo_operation::ROTATE);
            view.gizmo.set_space(gizmo_space::LOCAL);
            const math::quat before = view.local(view.guid).rotation;
            math::vec2 press = view.centre;
            for (f32 offset = -12.0f; offset <= 12.0f; offset += 1.0f) {
                press = view.centre + math::vec2(offset, 10.0f);
                view.hover(press);
                if (view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X)) {
                    break;
                }
            }
            REQUIRE(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
            view.frame(press, true);
            REQUIRE(view.gizmo.is_dragging());
            std::vector<f32> angles = {};
            for (i32 step = 1; step <= 10; ++step) {
                const f32 across = step % 2 == 0 ? wobble : -wobble;
                view.frame(press + math::vec2(across, -4.0f * static_cast<f32>(step)), true);
                const math::quat turned = glm::inverse(before) * view.local(view.guid).rotation;
                CHECK(std::abs(turned.y) < 1.0e-3f);
                CHECK(std::abs(turned.z) < 1.0e-3f);
                angles.push_back(-glm::degrees(2.0f * std::atan2(turned.x, turned.w)));
            }
            return angles;
        };
        const std::vector<f32> straight = turn(0.0f);
        const std::vector<f32> wobbling = turn(5.0f);
        CHECK(straight.back() > 50.0f);
        CHECK(straight.back() < 75.0f);
        for (usize index = 0; index < straight.size(); ++index) {
            CAPTURE(index);
            const f32 even = straight.back() * static_cast<f32>(index + 1) / 10.0f;
            CHECK(straight[index] == doctest::Approx(even).epsilon(0.02));
            CHECK(std::abs(wobbling[index] - straight[index]) < 1.5f);
        }
    }

    TEST_CASE("gizmo_controller - a ring that faces the eye follows the pointer round it") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::ROTATE);
        // The outer ring, which turns about the view. Looking down Z that is a turn about Z.
        f32 radius = 0.0f;
        for (f32 offset = 24.0f; offset < 80.0f && radius == 0.0f; offset += 1.0f) {
            view.hover(view.centre + offset * math::vec2(0.7071f, -0.7071f));
            if (view.gizmo.is_over()) {
                radius = offset + 7.0f;
            }
        }
        REQUIRE(radius > 0.0f);
        // The pointer stands on whole pixels, so what it turned is asked of the pixel it reached.
        const auto at = [&](f32 degrees) {
            const f32 angle = glm::radians(degrees);
            return view.centre + glm::round(radius * math::vec2(std::cos(angle), -std::sin(angle)));
        };
        const auto angle_of = [&](const math::vec2 &pointer) {
            const math::vec2 way = pointer - view.centre;
            return std::atan2(-way.y, way.x);
        };
        view.hover(at(45.0f));
        REQUIRE(view.gizmo.is_over());
        CHECK_FALSE(view.gizmo.lit_axis().has_value());
        view.frame(at(45.0f), true);
        REQUIRE(view.gizmo.is_dragging());
        f32 snap = 0.0f;
        SUBCASE("freely") {}
        // Steps that do not divide a whole turn, so an angle that starts again at the half turn lands elsewhere.
        SUBCASE("in steps of 50 degrees") {
            snap = 50.0f;
            view.gizmo.set_snap(true, 0.5f, snap, 0.1f);
        }
        // Three quarters round, past the half turn where an angle changes its sign.
        for (f32 turned = 30.0f; turned <= 270.0f; turned += 30.0f) {
            CAPTURE(turned);
            view.frame(at(45.0f + turned), true);
            const f32 reached = angle_of(at(45.0f + turned)) - angle_of(at(45.0f));
            REQUIRE(std::abs(std::remainder(reached - glm::radians(turned), glm::two_pi<f32>())) < 0.03f);
            const f32 expected = snap > 0.0f ? glm::radians(snap * std::round(turned / snap)) : reached;
            const math::vec3 side = view.local(view.guid).rotation * math::vec3(1.0f, 0.0f, 0.0f);
            CHECK(side.x == doctest::Approx(std::cos(expected)).epsilon(0.002));
            CHECK(side.y == doctest::Approx(std::sin(expected)).epsilon(0.002));
            CHECK(std::abs(side.z) < 1.0e-3f);
        }
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        view.frame(at(0.0f), true);
        CHECK_FALSE(view.gizmo.is_dragging());
        view.frame(at(0.0f), false);
        CHECK_FALSE(view.editor.context().undo().has_transaction(0));
        // Nothing is held any more: the pointer moves on without turning the object.
        const math::quat left = view.local(view.guid).rotation;
        const usize steps = view.editor.context().undo().size();
        view.hover(at(80.0f));
        view.hover(at(120.0f));
        CHECK_FALSE(view.gizmo.is_dragging());
        CHECK(view.local(view.guid).rotation == left);
        CHECK(view.editor.context().undo().size() == steps);
    }

    TEST_CASE("gizmo_controller - a ring of a turned object turns about the object's own axis in Local") {
        drag_scene view = {};
        // Turned 60 degrees about Y: its X ring, seen from its edge in Global, now faces the eye by 60 degrees.
        (void) view.editor.ok("entity.set_transform", core::json::object({
          {"entity", view.guid}, {"rotation", core::json::array({0.0f, 0.5f, 0.0f, 0.8660254f})}
        }));
        view.editor.pump(1);
        view.gizmo.set_operation(gizmo_operation::ROTATE);
        view.gizmo.set_space(gizmo_space::LOCAL);
        const math::quat before = view.local(view.guid).rotation;
        const math::vec3 axis = before * math::vec3(1.0f, 0.0f, 0.0f);
        math::vec2 press = view.centre;
        for (f32 offset = -36.0f; offset <= 36.0f; offset += 1.0f) {
            press = view.centre + math::vec2(offset, -8.0f);
            view.hover(press);
            if (view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X)) {
                break;
            }
        }
        REQUIRE(view.gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
        view.frame(press, true);
        view.frame(press + math::vec2(0.0f, -6.0f), true);
        view.frame(press + math::vec2(2.0f, -14.0f), true);
        view.frame(press + math::vec2(2.0f, -14.0f), false);
        const math::quat after = view.local(view.guid).rotation;
        CHECK(std::abs(glm::dot(before, after)) < 0.999f);
        CHECK(glm::length(after * math::vec3(1.0f, 0.0f, 0.0f) - axis) < 1.0e-3f);
    }

    TEST_CASE("gizmo_controller - a scale handle seen straight on answers where it is drawn and nowhere else") {
        // Seen along an axis, its line is hidden and the two others lie flat in the picture, at any distance.
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        math::vec3 place(0.0f);
        SUBCASE("at the origin") {
        }
        SUBCASE("far from the origin, where positions round coarsely") {
            place = math::vec3(20000.0f, 0.0f, 0.0f);
            (void) view.editor.ok("entity.set_transform", core::json::object({
              {"entity", view.guid}, {"position", core::json::array({place.x, 0, 0})}
            }));
            view.editor.pump(1);
        }
        for (const f32 distance : {3.0f, 6.0f, 10.0f, 17.3f}) {
            CAPTURE(distance);
            view.editor.context().camera().set_look_at(place + math::vec3(0.0f, 0.0f, distance), place);
            view.hover(view.centre);
            CHECK(scale_handle_at(view.gizmo) == scale_handle::ALL);
            for (f32 offset = 16.0f; offset < 40.0f; offset += 6.0f) {
                CAPTURE(offset);
                view.hover(view.centre + math::vec2(offset, 0.0f));
                CHECK(scale_handle_at(view.gizmo) == scale_handle::X);
                view.hover(view.centre - math::vec2(offset, 0.0f));
                CHECK(scale_handle_at(view.gizmo) == std::nullopt);
                view.hover(view.centre - math::vec2(0.0f, offset));
                CHECK(scale_handle_at(view.gizmo) == scale_handle::Y);
                view.hover(view.centre + math::vec2(0.0f, offset));
                CHECK(scale_handle_at(view.gizmo) == std::nullopt);
            }
        }
    }

    TEST_CASE("gizmo_controller - a scale drag follows the pointer along its handle and ignores it across") {
        // Universal's handles are ImGuizmo's, which follows each in the plane across the next axis. These views see
        // that plane from its edge, where a pixel across the handle once halved the scale or took it to nothing.
        drag_scene view = {};
        math::vec3 eye(0.0f, 0.0f, 10.0f);
        math::vec3 target(0.0f);
        scale_handle handle = scale_handle::X;
        math::vec2 along(1.0f, 0.0f);
        SUBCASE("X from the front") {
        }
        SUBCASE("X from the object's own height") {
            eye.x = 3.0f;
        }
        SUBCASE("X from almost the front") {
            eye = math::vec3(0.2f, 0.2f, 10.0f);
        }
        SUBCASE("X from the object's own height without perspective") {
            // The object lies high in the picture: the view's direction counts here, not the way to the eye.
            eye = math::vec3(10.0f, -8.0f, 10.0f);
            target.y = -8.0f;
            view.editor.context().camera().set_orthographic(true);
            view.editor.context().camera().set_orthographic_height(24.0f);
        }
        SUBCASE("Y from the side") {
            eye = math::vec3(10.0f, 0.0f, 0.0f);
            handle = scale_handle::Y;
            along = math::vec2(0.0f, -1.0f);
        }
        SUBCASE("Z from above") {
            eye = math::vec3(0.0f, 10.0f, 0.0f);
            handle = scale_handle::Z;
            along = math::vec2(0.0f, 1.0f);
        }
        const auto axis = static_cast<glm::length_t>(handle);
        const math::vec2 across(-along.y, along.x);
        for (const gizmo_operation tool : {gizmo_operation::SCALE, gizmo_operation::UNIVERSAL}) {
            CAPTURE(to_string(tool));
            view.gizmo.set_operation(tool);
            auto &camera = view.editor.context().camera();
            camera.set_look_at(eye, target);
            const math::vec4 clip =
              camera.projection_matrix(view.centre.x / view.centre.y) * camera.view_matrix() * math::vec4(0, 0, 0, 1);
            const math::vec2 centre = view.centre + math::vec2(clip.x, -clip.y) / clip.w * view.centre;
            f32 offset = 16.0f;
            for (; offset < 140.0f; offset += 1.0f) {
                view.hover(centre + offset * along + across);
                if (scale_handle_at(view.gizmo) == handle) {
                    break;
                }
            }
            REQUIRE(scale_handle_at(view.gizmo) == handle);
            const math::vec2 press = centre + offset * along + across;
            for (const f32 drift : {0.0f, 1.0f, 3.0f, -1.0f, -8.0f}) {
                CAPTURE(drift);
                view.hover(press);
                view.frame(press, true);
                REQUIRE(scale_handle_at(view.gizmo) == handle);
                view.frame(press, true);
                CHECK(view.local(view.guid).scale == math::vec3(1.0f));
                const math::vec2 end = press + 20.0f * along + drift * across;
                view.frame(0.5f * (press + end), true);
                view.frame(end, true);
                view.frame(end, false);
                math::vec3 scale = view.local(view.guid).scale;
                CHECK(scale[axis] == doctest::Approx((offset + 20.0f) / offset).epsilon(0.03));
                scale[axis] = 1.0f;
                CHECK(scale == math::vec3(1.0f));
                (void) view.editor.ok("history.undo");
                REQUIRE(view.local(view.guid).scale == math::vec3(1.0f));
            }
        }
    }

    TEST_CASE("gizmo_controller - a press beside the centre takes the scale handle that was lit") {
        // Another axis's line, hidden here, ends at this place.
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        view.editor.context().camera().set_look_at(math::vec3(10.0f, 1.0f, 1.0f), math::vec3(0.0f));
        usize lit = 0;
        for (const f32 side : {-9.0f, -7.0f, 7.0f, 9.0f}) {
            CAPTURE(side);
            const math::vec2 press = view.centre + math::vec2(side, -11.0f);
            view.hover(press);
            if (scale_handle_at(view.gizmo) != scale_handle::Y) {
                continue;
            }
            ++lit;
            view.frame(press, true);
            CHECK(scale_handle_at(view.gizmo) == scale_handle::Y);
            view.frame(press, false);
        }
        CHECK(lit > 0);
    }

    TEST_CASE("gizmo_controller - a scale drag back to its start ends at the scale it started with") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        usize drags = 0;
        for (i32 turn = 0; turn < 200; ++turn) {
            CAPTURE(turn);
            const math::quat rotation = math::quat(math::vec3(0.4f, 0.7f, 0.31f) * static_cast<f32>(turn + 1));
            (void) view.editor.ok("entity.set_transform", core::json::object({
              {"entity", view.guid}, {"scale", core::json::array({1, 1, 1})},
              {"rotation", core::json::array({rotation.x, rotation.y, rotation.z, rotation.w})}
            }));
            view.editor.pump(1);
            view.editor.context().camera().set_look_at(
              rotation * math::vec3(0.0f, 3.0f, 7.0f),
              math::vec3(0.0f)
            );
            const math::mat4 toScreen = view.editor.context().camera().projection_matrix(4.0f / 3.0f) *
              view.editor.context().camera().view_matrix();
            const math::vec4 tip = toScreen * math::vec4(rotation * math::vec3(0.1f, 0.0f, 0.0f), 1.0f);
            const math::vec2 along = glm::normalize(math::vec2(tip.x * view.centre.x, -tip.y * view.centre.y));
            const math::vec2 press = view.centre + 30.0f * along;
            view.hover(press);
            if (scale_handle_at(view.gizmo) != scale_handle::X) {
                continue;
            }
            ++drags;
            view.frame(press, true);
            view.frame(press + 15.0f * along, true);
            CHECK(view.local(view.guid).scale.x == doctest::Approx(1.5f).epsilon(0.02));
            view.frame(press, true);
            CHECK(view.local(view.guid).scale.x == doctest::Approx(1.0f).epsilon(0.0005));
            view.frame(press, false);
        }
        CHECK(drags == 200);
    }

    TEST_CASE("gizmo_controller - a scale snaps in steps from where it was, and leaves the two other axes alone") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        view.gizmo.set_snap(true, 0.5f, 15.0f, 0.3f);
        const math::vec2 press = view.centre + math::vec2(30.0f, 0.0f);
        view.hover(press);
        view.frame(press, true);
        REQUIRE(scale_handle_at(view.gizmo) == scale_handle::X);
        view.frame(press + math::vec2(15.0f, 0.0f), true);
        view.frame(press + math::vec2(15.0f, 0.0f), false);
        const math::vec3 scale = view.local(view.guid).scale;
        // Half as much again lies between 1.3 and 1.6.
        CHECK(scale.x == doctest::Approx(1.6f));
        CHECK(scale.y == 1.0f);
        CHECK(scale.z == 1.0f);
    }

    TEST_CASE("gizmo_controller - a square scales its two axes alike (#553)") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        // The handle and the axis across it, from two corners: a square stands on the side that faces the eye.
        scale_handle square = scale_handle::YZ;
        glm::length_t across = 0;
        SUBCASE("across X") {
        }
        SUBCASE("across Y") {
            square = scale_handle::ZX;
            across = 1;
        }
        SUBCASE("across Z") {
            square = scale_handle::XY;
            across = 2;
        }
        for (const math::vec3 &eye : {math::vec3(6.0f, 6.0f, 6.0f), math::vec3(-6.0f, 5.0f, -7.0f)}) {
            CAPTURE(eye.x);
            auto &camera = view.editor.context().camera();
            camera.set_look_at(eye, math::vec3(0.0f));
            const math::mat4 toScreen = camera.projection_matrix(view.centre.x / view.centre.y) * camera.view_matrix();
            math::vec3 corner = 0.01f * glm::sign(eye);
            corner[across] = 0.0f;
            const math::vec4 clip = toScreen * math::vec4(corner, 1.0f);
            const math::vec2 along = glm::normalize(math::vec2(clip.x * view.centre.x, -clip.y * view.centre.y));
            math::vec2 press = view.centre;
            for (f32 offset = 14.0f; offset < 60.0f && view.gizmo.lit_scale() != square; offset += 1.0f) {
                press = glm::round(view.centre + offset * along);      // ImGui has whole pixels
                view.hover(press);
            }
            REQUIRE(view.gizmo.lit_scale() == square);
            CHECK(view.gizmo.lit_axis() == static_cast<gizmo_axis>(across));
            const math::vec2 end = glm::round(view.centre + 1.5f * (press - view.centre));
            const f32 ratio = glm::length(end - view.centre) / glm::length(press - view.centre);
            view.frame(press, true);
            view.frame(end, true);
            view.frame(end, false);
            const math::vec3 scale = view.local(view.guid).scale;
            CHECK(scale[across] == 1.0f);
            CHECK(scale[(across + 1) % 3] == doctest::Approx(ratio).epsilon(0.01));
            CHECK(scale[(across + 1) % 3] == scale[(across + 2) % 3]);
            (void) view.editor.ok("history.undo");
            REQUIRE(view.local(view.guid).scale == math::vec3(1.0f));
            view.hover(view.centre + math::vec2(300.0f, 200.0f));
            REQUIRE_FALSE(view.gizmo.lit_scale().has_value());
        }
    }

    TEST_CASE("gizmo_controller - locked axes have one line, which scales all three (#553)") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        (void) view.editor.ok("entity.set_transform", core::json::object({
          {"entity", view.guid}, {"scale", core::json::array({2.0f, 3.0f, 0.0f})}
        }));
        view.editor.pump(1);
        bool alt = false;
        SUBCASE("by the setting") {
            view.editor.context().user_settings().scaleLock = true;
        }
        SUBCASE("for as long as Alt is held") {
            alt = true;
        }
        const auto frame = [&](const math::vec2 &mouse, bool down) {
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, alt);
            view.frame(mouse, down);
        };
        const math::vec2 diagonal = glm::normalize(math::vec2(1.0f, -1.0f));
        // Neither a line of one axis nor a square answers where it stood.
        for (const math::vec2 &place : {math::vec2(28.0f, 0.0f), math::vec2(0.0f, -28.0f)}) {
            frame(view.centre + place, false);
            frame(view.centre + place, false);
            CHECK_FALSE(view.gizmo.lit_scale().has_value());
        }
        const math::vec2 press = view.centre + 28.0f * diagonal;
        frame(press, false);
        frame(press, false);
        REQUIRE(view.gizmo.lit_scale() == scale_handle::ALL);
        CHECK_FALSE(view.gizmo.lit_axis().has_value());
        frame(press, true);
        frame(press + 14.0f * diagonal, true);
        // Without one axis to fall back to, the drag keeps its line whatever Alt does.
        const i32 drawn = ImGui::GetDrawData()->TotalVtxCount;
        alt = !alt;
        frame(press + 14.0f * diagonal, true);
        CHECK(ImGui::GetDrawData()->TotalVtxCount == drawn);
        frame(press + 14.0f * diagonal, false);
        const math::vec3 scale = view.local(view.guid).scale;
        CHECK(scale.x == doctest::Approx(3.0f).epsilon(0.01));
        CHECK(scale.y == doctest::Approx(4.5f).epsilon(0.01));
        CHECK(scale.z == 0.0f);
        (void) view.editor.ok("history.undo");
        CHECK(view.local(view.guid).scale == math::vec3(2.0f, 3.0f, 0.0f));
    }

    TEST_CASE("gizmo_controller - Alt turns the lock round in the middle of a scale drag (#553)") {
        drag_scene view = {};
        view.gizmo.set_operation(gizmo_operation::SCALE);
        const auto frame = [&](const math::vec2 &mouse, bool alt) {
            ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, alt);
            view.frame(mouse, true);
        };
        const math::vec2 press = view.centre + math::vec2(28.0f, 0.0f);
        const math::vec2 end = press + math::vec2(14.0f, 0.0f);
        view.hover(press);
        REQUIRE(view.gizmo.lit_scale() == scale_handle::X);
        frame(press, false);
        frame(end, false);
        const f32 ratio = view.local(view.guid).scale.x;
        CHECK(ratio == doctest::Approx(1.5f).epsilon(0.01));
        CHECK(view.local(view.guid).scale == math::vec3(ratio, 1.0f, 1.0f));
        frame(end, true);
        CHECK(view.local(view.guid).scale == math::vec3(ratio));
        frame(end, false);
        CHECK(view.local(view.guid).scale == math::vec3(ratio, 1.0f, 1.0f));
        frame(end, true);
        view.frame(end, false);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, false);
        CHECK(view.local(view.guid).scale == math::vec3(ratio));
        (void) view.editor.ok("history.undo");
        CHECK(view.local(view.guid).scale == math::vec3(1.0f));
    }

    TEST_CASE("gizmo_controller - locked axes scale several objects and the way between them (#553)") {
        drag_scene view = {};
        const std::string other = view.editor.create_entity("Other");
        for (const auto &[guid, x, size] : {std::tuple(view.guid, -1.0f, 1.0f), std::tuple(other, 1.0f, 2.0f)}) {
            (void) view.editor.ok("entity.set_transform", core::json::object({
              {"entity", guid}, {"position", core::json::array({x, x, 0.0f})},
              {"scale", core::json::array({size, 1.0f, 1.0f})}
            }));
        }
        (void) view.editor.ok("selection.set", core::json::object({
          {"entities", core::json::array({view.guid, other})}
        }));
        view.editor.pump(1);
        view.editor.context().user_settings().scaleLock = true;
        view.gizmo.set_operation(gizmo_operation::SCALE);
        view.hover(view.centre);
        REQUIRE(view.gizmo.lit_scale() == scale_handle::ALL);
        view.frame(view.centre, true);
        view.frame(view.centre + math::vec2(12.0f, -12.0f), true);
        view.frame(view.centre + math::vec2(12.0f, -12.0f), false);
        const math::transform first = view.local(view.guid);
        const math::transform second = view.local(other);
        CHECK(first.scale.x == doctest::Approx(1.53f).epsilon(0.02));       // 17 of the 32 pixels a handle is long
        CHECK(first.scale == math::vec3(first.scale.x));
        CHECK(second.scale.x == doctest::Approx(2.0f * first.scale.x));
        CHECK(second.scale.y == first.scale.x);
        CHECK(first.position.x == doctest::Approx(-first.scale.x));
        CHECK(second.position.y == doctest::Approx(first.scale.x));
    }

    TEST_CASE("gizmo_controller - Ctrl turns snapping round for as long as it is held, in every tool (#547)") {
        drag_scene view = {};
        // What the drag changed since it began, and the step it has with snapping.
        std::function<f32()> changed = {};
        f32 step = 0.0f;
        math::vec2 press = view.centre;
        math::vec2 way = math::vec2(1.0f, 0.0f);
        const auto find_handle = [&](const math::vec2 &direction, bool (*wanted)(const gizmo_controller &)) {
            for (f32 offset = 18.0f; offset < 120.0f; offset += 1.0f) {
                press = glm::round(view.centre + offset * direction);
                view.hover(press);
                if (view.gizmo.is_over() && wanted(view.gizmo)) {
                    return true;
                }
            }
            return false;
        };
        const auto on_x = [](const gizmo_controller &gizmo) { return gizmo.lit_axis() == gizmo_axis::X; };
        view.gizmo.set_snap(false, 0.5f, 20.0f, 0.25f);
        SUBCASE("Move, from a place between two steps") {
            (void) view.editor.ok("entity.set_transform", core::json::object({
              {"entity", view.guid}, {"position", core::json::array({0.2, 0.0, 0.0})}
            }));
            view.editor.pump(1);
            view.gizmo.set_operation(gizmo_operation::TRANSLATE);
            REQUIRE(find_handle(way, on_x));
            step = 0.5f;
            changed = [&] { return view.local(view.guid).position.x - 0.2f; };
        }
        SUBCASE("Scale") {
            view.gizmo.set_operation(gizmo_operation::SCALE);
            REQUIRE(find_handle(way, on_x));
            step = 0.25f;
            changed = [&] { return view.local(view.guid).scale.x - 1.0f; };
        }
        SUBCASE("Rotate") {
            view.gizmo.set_operation(gizmo_operation::ROTATE);
            way = math::vec2(-0.7071f, -0.7071f);
            REQUIRE(find_handle(math::vec2(0.7071f, -0.7071f), [](const gizmo_controller &) { return true; }));
            step = glm::radians(20.0f);
            changed = [&] {
                const math::vec3 side = view.local(view.guid).rotation * math::vec3(1.0f, 0.0f, 0.0f);
                return std::atan2(side.y, side.x);
            };
        }
        const auto hold_ctrl = [](bool held) { ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, held); };
        const auto in_steps = [&] {
            const f32 steps = changed() / step;
            return steps > 0.5f && std::abs(steps - std::round(steps)) < 2.0e-3f;
        };
        for (const bool setting : {false, true}) {
            CAPTURE(setting);
            view.gizmo.set_snap(setting, 0.5f, 20.0f, 0.25f);
            // Ctrl goes down before the press, and the press still takes the handle.
            view.hover(press);
            hold_ctrl(true);
            view.frame(press, false);
            view.frame(press, true);
            REQUIRE(view.gizmo.is_dragging());
            // A way that ends between two steps.
            math::vec2 end = press;
            hold_ctrl(setting);
            for (f32 pixels = 30.0f; pixels < 60.0f; pixels += 1.0f) {
                end = glm::round(press + pixels * way);
                view.frame(end, true);
                const f32 steps = changed() / step;
                if (steps > 0.5f && std::abs(steps - std::round(steps)) > 0.2f) {
                    break;
                }
            }
            const f32 freely = changed();
            REQUIRE_FALSE(in_steps());
            // From here on the pointer rests: only Ctrl changes what the drag does, there and back.
            hold_ctrl(!setting);
            view.frame(end, true);
            CHECK(in_steps());
            CHECK(changed() == doctest::Approx(step * std::round(freely / step)).epsilon(1.0e-3));
            hold_ctrl(setting);
            view.frame(end, true);
            CHECK(changed() == doctest::Approx(freely).epsilon(1.0e-3));
            hold_ctrl(!setting);
            view.frame(end, true);
            CHECK(in_steps());
            view.frame(end, false);
            CHECK_FALSE(view.gizmo.is_dragging());
            CHECK(in_steps());
            // The setting is as it was, and one Undo takes the whole drag back.
            CHECK(view.gizmo.snap_enabled() == setting);
            hold_ctrl(false);
            view.frame(end, false);
            (void) view.editor.ok("history.undo", core::json::document::object());
            view.editor.pump(1);
            CHECK(changed() == doctest::Approx(0.0f));
        }
    }

    TEST_CASE("gizmo_controller - Undo and Redo include later members and small final movements") {
        drag_scene view = {};
        auto &editor = view.editor;
        const std::string farId = editor.create_entity("Other");
        bool scaling = false;
        SUBCASE("two nearby props far from the origin") {
            scaling = true;
            view.gizmo.set_operation(gizmo_operation::SCALE);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", view.guid}, {"position", core::json::array({200, 0, 0})}
            }));
        }
        SUBCASE("a move with one distant prop") {
        }
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", farId}, {"position", core::json::array({scaling ? 200.2f : 1000.0f, 0, 0})}
        }));
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({view.guid, farId})}}));
        editor.pump(1);
        view.frame(view.centre, false);
        const auto first = view.local(view.guid);
        const auto other = view.local(farId);
        const usize before = editor.context().undo().size();
        CONJURE_REQUIRE_OK(editor.context().undo().begin_transaction("Drag", 0));
        const auto step = [&](f32 amount) {
            const auto delta = scaling ? glm::scale(math::mat4(1.0f), math::vec3(1.0f + amount, 1.0f, 1.0f)) :
              glm::translate(math::mat4(1.0f), math::vec3(amount, 0.0f, 0.0f));
            view.gizmo.apply_delta(editor.context(), delta);
        };
        step(scaling ? 0.016f : 0.005f);
        CHECK(view.local(farId).position == other.position);
        step(scaling ? 1.0f : 0.1f);
        const auto middle = view.local(farId);
        REQUIRE(middle.position.x > other.position.x);
        step(0.005f);
        CONJURE_REQUIRE_OK(editor.context().end_transaction(0));
        REQUIRE(editor.context().undo().size() == before + 1);
        const auto after = view.local(farId);
        CHECK(after.position.x > middle.position.x);
        (void) editor.ok("history.undo");
        CHECK(view.local(view.guid).position == first.position);
        CHECK(view.local(farId).position == other.position);
        CHECK(view.local(farId).scale == other.scale);
        (void) editor.ok("history.redo");
        CHECK(view.local(farId).position == after.position);
        CHECK(view.local(farId).scale == after.scale);
    }

    TEST_CASE("gizmo_controller - slow scale steps accumulate on a millimetre model") {
        drag_scene view = {};
        (void) view.editor.ok("entity.set_transform", core::json::object({
          {"entity", view.guid}, {"scale", core::json::array({0.001f, 0.001f, 0.001f})}
        }));
        view.editor.pump(1);
        view.gizmo.set_operation(gizmo_operation::SCALE);
        view.frame(view.centre, false);
        for (int i = 0; i < 10; ++i) {
            view.gizmo.apply_delta(view.editor.context(), glm::scale(math::mat4(1.0f), math::vec3(1.005f)));
        }
        CHECK(view.local(view.guid).scale.x == doctest::Approx(0.001f * std::pow(1.005f, 10.0f)));
    }

    TEST_CASE("gizmo_operation - names and settings") {
        CHECK(to_string(gizmo_operation::TRANSLATE) == "translate");
        CHECK(to_string(gizmo_operation::ROTATE) == "rotate");
        CHECK(to_string(gizmo_operation::SCALE) == "scale");
        CHECK(to_string(gizmo_operation::UNIVERSAL) == "universal");
        // editor UX round 2, item 1: the Select tool, which has no handles.
        CHECK(to_string(gizmo_operation::SELECT) == "select");
        gizmo_controller gizmo = {};
        CHECK(gizmo.operation() == gizmo_operation::TRANSLATE);
        CHECK(gizmo.space() == gizmo_space::WORLD);
        gizmo.set_operation(gizmo_operation::SCALE);
        gizmo.set_space(gizmo_space::LOCAL);
        gizmo.set_snap(true, 0.5f, 15.0f, 0.1f);
        CHECK(gizmo.operation() == gizmo_operation::SCALE);
        // Without a drag the gizmo works with the tool chosen.
        CHECK(gizmo.active_operation() == gizmo_operation::SCALE);
        CHECK(gizmo.space() == gizmo_space::LOCAL);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK(gizmo.manipulation_count() == 0);
    }

    TEST_CASE("gizmo_controller - draws nothing without a selection and draws the gizmo for a selected entity") {
        editor_test::headless_editor editor = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        scope.begin_frame();
        ImGui::Begin("viewport");
        CHECK_FALSE(gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f)));
        ImGui::End();
        scope.end_frame();
        const std::string guid = editor.create_entity("Moved");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        scope.begin_frame();
        ImGui::Begin("viewport");
        const bool manipulated = gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
        ImGui::End();
        scope.end_frame();
        CHECK_FALSE(manipulated);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(0.0f)));
    }

    TEST_CASE("gizmo_controller - apply_delta moves the selection through component.set_many in local space") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", parent}, {"position", core::json::array({10.0f, 0.0f, 0.0f})}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", core::json::array({1.0f, 0.0f, 0.0f})}})
        );
        editor.pump(1);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({child})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        scope.begin_frame();
        ImGui::Begin("viewport");
        (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
        ImGui::End();
        scope.end_frame();
        const usize undoBefore = editor.context().undo().size();
        // Simulate a drag: the draw above cached the selection's world matrices; begin a transaction (what the
        // first manipulated frame does), apply two world deltas and end it.
        command_request begin = {};
        begin.name = "editor.begin_transaction";
        begin.args = core::json::object({{"label", "translate"}});
        CONJURE_REQUIRE_OK(editor.context().dispatcher().execute(begin));
        gizmo.apply_delta(editor.context(), glm::translate(math::mat4(1.0f), math::vec3(0.0f, 2.0f, 0.0f)));
        gizmo.apply_delta(editor.context(), glm::translate(math::mat4(1.0f), math::vec3(0.0f, 3.0f, 0.0f)));
        command_request end = {};
        end.name = "editor.end_transaction";
        CONJURE_REQUIRE_OK(editor.context().dispatcher().execute(end));
        CHECK(gizmo.manipulation_count() == 2);
        // One undo entry for the whole drag.
        CHECK(editor.context().undo().size() == undoBefore + 1);
        const ecs::entity childEntity = editor.scene().find_guid(*core::uuid::parse(child));
        // The world delta became a local translation under the parent at x = 10.
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(childEntity)->position, math::vec3(1.0f, 5.0f, 0.0f));
        (void) editor.ok("history.undo");
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(childEntity)->position, math::vec3(1.0f, 0.0f, 0.0f));
        gizmo.end_drag(editor.context());
        CHECK_FALSE(gizmo.is_dragging());
    }

    TEST_CASE("gizmo_controller - a bare scale keeps local axes and scales only offsets from the centre") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Base");
        const std::string first = editor.create_entity("First", parent);
        const std::string child = editor.create_entity("Child", first);
        const std::string second = editor.create_entity("Second");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent}, {"position", core::json::array({2, 0, 0})}, {"scale", core::json::array({2, 1, 1})}
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", first}, {"position", core::json::array({4, 0, 0})},
          {"rotation", core::json::array({0.0f, 0.0f, 0.38268343f, 0.92387953f})}
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", second}, {"position", core::json::array({14, 0, 0})}
        }));
        editor.pump(1);
        const auto local = [&](const std::string &id) {
            return *editor.scene().local_transform_of(editor.scene().find_guid(*core::uuid::parse(id)));
        };
        const auto original = local(first);
        bool group = false;
        gizmo_controller gizmo = {};
        SUBCASE("one rotated object under a stretched parent") {
            gizmo.set_operation(gizmo_operation::SCALE);
        }
        SUBCASE("Universal across two roots and an already selected descendant") {
            gizmo.set_operation(gizmo_operation::UNIVERSAL);
            group = true;
        }
        auto selection = core::json::array({first});
        if (group) {
            selection.push_back(second);
            selection.push_back(child);
        }
        (void) editor.ok("selection.set", core::json::object({{"entities", selection}}));
        imgui_frame_scope scope{};
        scope.begin_frame();
        ImGui::Begin("viewport");
        (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
        ImGui::End();
        scope.end_frame();
        const usize before = editor.context().undo().size();
        CONJURE_REQUIRE_OK(editor.context().undo().begin_transaction("Scale", 0));
        gizmo.apply_delta(editor.context(), glm::scale(math::mat4(1.0f), math::vec3(2.0f, 1.0f, 1.0f)));
        gizmo.apply_delta(editor.context(), glm::scale(math::mat4(1.0f), math::vec3(1.5f, 1.0f, 1.0f)));
        CONJURE_REQUIRE_OK(editor.context().end_transaction(0));
        REQUIRE(editor.context().undo().size() == before + 1);
        CHECK(local(first).rotation == original.rotation);
        CONJURE_CHECK_APPROX(local(first).scale, math::vec3(3.0f, 1.0f, 1.0f));
        CONJURE_CHECK_APPROX(local(first).position, math::vec3(group ? 2.0f : 4.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(local(second).position, math::vec3(group ? 18.0f : 14.0f, 0.0f, 0.0f));
        CONJURE_CHECK_APPROX(local(second).scale, math::vec3(group ? 3.0f : 1.0f, 1.0f, 1.0f));
        CONJURE_CHECK_APPROX(local(child).scale, math::vec3(1.0f));
        (void) editor.ok("history.undo");
        CONJURE_CHECK_APPROX(local(first).position, original.position);
        CONJURE_CHECK_APPROX(local(first).scale, original.scale);
        (void) editor.ok("history.redo");
        CONJURE_CHECK_APPROX(local(first).scale, math::vec3(3.0f, 1.0f, 1.0f));
    }

    TEST_CASE("regression - a rotate or scale drag in play marks only the member it changed") {
        // Editor UX round 2, item 22: a rotate or scale drag sent position, rotation and scale together, so the play
        // edit log held all three as changed and pinning the rotation alone left the entity's dot lit.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Spun");
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", guid}, {"position", core::json::array({4.0f, -2.0f, 1.0f})}})
        );
        editor.pump(1);
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        (void) editor.ok("play.start");
        const auto transform_places = [&editor]() {
            std::vector<std::string> pointers = {};
            for (const play_edit &edit : editor.context().play().edits().edits()) {
                if (edit.component == "conjure.scene.local_transform") {
                    pointers.push_back(edit.pointer);
                }
            }
            return pointers;
        };
        // A delta about the entity's own origin, as ImGuizmo hands over for a single selected entity.
        const math::vec3 origin(4.0f, -2.0f, 1.0f);
        const auto about_origin = [&origin](const math::mat4 &change) {
            return glm::translate(math::mat4(1.0f), origin) * change * glm::translate(math::mat4(1.0f), -origin);
        };
        const auto drag = [&editor](gizmo_operation operation, const math::mat4 &delta) {
            gizmo_controller gizmo = {};
            gizmo.set_operation(operation);
            imgui_frame_scope scope{};
            scope.begin_frame();
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
            for (int step = 0; step < 3; ++step) {
                gizmo.apply_delta(editor.context(), delta);
            }
            gizmo.end_drag(editor.context());
        };

        drag(gizmo_operation::ROTATE, about_origin(glm::rotate(math::mat4(1.0f), 0.3f, math::vec3(0.2f, 1.0f, 0.4f))));
        CHECK(transform_places() == std::vector<std::string>{"/rotation"});
        // ImGuizmo scales along the entity's own axes: the scale in its rotated frame.
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const math::mat4 turn = glm::mat4_cast(editor.scene().local_transform_of(entity)->rotation);
        const math::mat4 stretch = glm::scale(math::mat4(1.0f), math::vec3(1.5f, 1.0f, 0.5f));
        drag(gizmo_operation::SCALE, about_origin(turn * stretch * glm::inverse(turn)));
        CHECK(transform_places() == std::vector<std::string>{"/rotation", "/scale"});
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(entity)->position, origin);
    }

    TEST_CASE("regression - a selected child of a selected parent moves once with its parent") {
        editor_test::headless_editor editor = {};
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", parent}, {"position", core::json::array({10.0f, 0.0f, 0.0f})}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({{"entity", child}, {"position", core::json::array({1.0f, 0.0f, 0.0f})}})
        );
        editor.pump(1);
        // The child first: the order of the selection must not matter.
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({child, parent})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        scope.begin_frame();
        ImGui::Begin("viewport");
        (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
        ImGui::End();
        scope.end_frame();
        command_request begin = {};
        begin.name = "editor.begin_transaction";
        begin.args = core::json::object({{"label", "translate"}});
        CONJURE_REQUIRE_OK(editor.context().dispatcher().execute(begin));
        gizmo.apply_delta(editor.context(), glm::translate(math::mat4(1.0f), math::vec3(0.0f, 2.0f, 0.0f)));
        command_request end = {};
        end.name = "editor.end_transaction";
        CONJURE_REQUIRE_OK(editor.context().dispatcher().execute(end));
        const ecs::entity parentEntity = editor.scene().find_guid(*core::uuid::parse(parent));
        const ecs::entity childEntity = editor.scene().find_guid(*core::uuid::parse(child));
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(parentEntity)->position, math::vec3(10.0f, 2.0f, 0.0f));
        CONJURE_CHECK_APPROX(editor.scene().local_transform_of(childEntity)->position, math::vec3(1.0f, 0.0f, 0.0f));
    }

    TEST_CASE("gizmo_controller - snapping defaults to 0.5 units, 15 degrees and 0.1 and set_snap round-trips") {
        gizmo_controller gizmo = {};
        CHECK_FALSE(gizmo.snap_enabled());
        CHECK(gizmo.snap_translate() == doctest::Approx(0.5f));
        CHECK(gizmo.snap_rotate_degrees() == doctest::Approx(15.0f));
        CHECK(gizmo.snap_scale() == doctest::Approx(0.1f));
        gizmo.set_snap(true, 0.25f, 45.0f, 0.5f);
        CHECK(gizmo.snap_enabled());
        CHECK(gizmo.snap_translate() == doctest::Approx(0.25f));
        CHECK(gizmo.snap_rotate_degrees() == doctest::Approx(45.0f));
        CHECK(gizmo.snap_scale() == doctest::Approx(0.5f));
        gizmo.set_snap(false, 0.25f, 45.0f, 0.5f);
        CHECK_FALSE(gizmo.snap_enabled());
    }

    TEST_CASE("gizmo_controller - is_over is cleared on a frame with nothing selected") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        // The default editor camera looks at the origin, which projects to the centre of the rectangle; the
        // translate gizmo's screen-move handle sits there.
        const math::vec2 centre = math::vec2(320.0f, 240.0f);
        for (int frame = 0; frame < 3; ++frame) {
            scope.set_mouse(centre, false);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        }
        REQUIRE(gizmo.is_over());
        (void) editor.ok("selection.clear");
        scope.set_mouse(centre, false);
        scope.begin_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
        ImGui::Begin("viewport");
        CHECK_FALSE(gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f)));
        ImGui::End();
        scope.end_frame();
        CHECK_FALSE(gizmo.is_over());
    }

    TEST_CASE("regression - a gizmo drag cut short with the button down does not restart until it is released") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        const math::vec2 centre = math::vec2(320.0f, 240.0f);
        const auto frame = [&](const math::vec2 &mouse, bool down) {
            scope.set_mouse(mouse, down);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        };
        for (int index = 0; index < 3; ++index) {
            frame(centre, false);
        }
        REQUIRE(gizmo.is_over());
        frame(centre, true);
        frame(centre + math::vec2(30.0f, 0.0f), true);
        REQUIRE(gizmo.is_dragging());
        REQUIRE(editor.context().undo().has_transaction(0));
        const usize undoBefore = editor.context().undo().size();

        // Cut short (the viewport was hidden) while the button is still down.
        gizmo.end_drag(editor.context());
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        // Still held: no gizmo, no second drag from the same press.
        frame(centre + math::vec2(60.0f, 0.0f), true);
        frame(centre + math::vec2(90.0f, 0.0f), true);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(gizmo.is_over());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(gizmo.manipulation_count() == 1);
        // Released: the gizmo is back, and a new press drags again (the entity back at the centre first: the cut
        // drag moved it, in one undo entry).
        frame(centre + math::vec2(90.0f, 0.0f), false);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK(editor.context().undo().size() == undoBefore + 1);
        (void) editor.ok("history.undo");
        for (int index = 0; index < 3; ++index) {
            frame(centre, false);
        }
        CHECK(gizmo.is_over());
        frame(centre, true);
        frame(centre + math::vec2(30.0f, 0.0f), true);
        CHECK(gizmo.is_dragging());
        frame(centre + math::vec2(30.0f, 0.0f), false);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("gizmo_controller - a drag during Play marks every moved entity once") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, second})}}));
        (void) editor.ok("play.start");
        const play_controller &play = editor.context().play();
        const u64 version = play.marker_version();
        const usize undoBefore = editor.context().undo().size();
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        const auto frame = [&](f32 x, bool down) {
            scope.set_mouse(math::vec2(x, 240.0f), down);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        };
        for (int index = 0; index < 3; ++index) {
            frame(320.0f, false);
        }
        REQUIRE(gizmo.is_over());
        frame(320.0f, true);
        frame(350.0f, true);
        REQUIRE(gizmo.is_dragging());
        const u64 marked = play.marker_version();
        CHECK(marked > version);
        frame(380.0f, true);
        frame(380.0f, false);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK(play.marker_version() == marked);
        CHECK(play.touched_entities().size() == 2);
        for (const std::string &guid : {first, second}) {
            const core::uuid id = core::uuid::parse(guid).value();
            const ecs::entity entity = editor.scene().find_guid(id);
            const std::optional<math::transform> local = editor.scene().local_transform_of(entity);
            REQUIRE(local.has_value());
            CHECK(local->position.x > 0.1f);
            CHECK(play.touched_in_play(id));
        }
        CHECK(editor.context().undo().size() == undoBefore);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - a tool chosen during a gizmo drag applies once the drag is released") {
        // ImGuizmo ends a drag only in the handler of the drag's operation: a switch mid-drag left the drag, and its
        // undo transaction, open after the release.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        const math::vec2 centre = math::vec2(320.0f, 240.0f);
        const auto frame = [&](const math::vec2 &mouse, bool down) {
            scope.set_mouse(mouse, down);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        };
        for (int index = 0; index < 3; ++index) {
            frame(centre, false);
        }
        REQUIRE(gizmo.is_over());
        const usize undoBefore = editor.context().undo().size();
        frame(centre, true);
        frame(centre + math::vec2(30.0f, 0.0f), true);
        REQUIRE(gizmo.is_dragging());

        gizmo.set_operation(gizmo_operation::ROTATE);
        CHECK(gizmo.operation() == gizmo_operation::ROTATE);
        CHECK(gizmo.active_operation() == gizmo_operation::TRANSLATE);
        frame(centre + math::vec2(60.0f, 0.0f), true);
        CHECK(gizmo.is_dragging());
        frame(centre + math::vec2(60.0f, 0.0f), false);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        CHECK(gizmo.active_operation() == gizmo_operation::ROTATE);
        // The drag translated: no rotation was written.
        const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
        const std::optional<math::transform> local = editor.scene().local_transform_of(entity);
        REQUIRE(local.has_value());
        CHECK(local->position.x > 0.1f);
        CONJURE_CHECK_APPROX(local->rotation, math::quat(1.0f, 0.0f, 0.0f, 0.0f));
    }

    TEST_CASE("gizmo_controller - Select draws no handles and starts no drag") {
        // editor UX round 2, item 1: the Select tool shows no gizmo, so nothing under the pointer is a handle and a
        // press drags nothing (the Scene view picks by click instead); a drag begun with Move before Select was chosen
        // finishes as a move.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        const math::vec2 centre = math::vec2(320.0f, 240.0f);
        // One frame; the vertices the gizmo drew into the viewport window.
        const auto frame = [&](const math::vec2 &mouse, bool down) {
            scope.set_mouse(mouse, down);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            const int before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
            const bool moved = gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            const int drawn = ImGui::GetWindowDrawList()->VtxBuffer.Size - before;
            ImGui::End();
            scope.end_frame();
            // Nothing drawn, nothing moved.
            if (drawn == 0) {
                CHECK_FALSE(moved);
            }
            return drawn;
        };
        const auto position_x = [&] {
            const ecs::entity entity = editor.scene().find_guid(*core::uuid::parse(guid));
            const std::optional<math::transform> local = editor.scene().local_transform_of(entity);
            REQUIRE(local.has_value());
            return local->position.x;
        };

        // Move draws its handles, and the pointer at the centre is over one.
        for (int index = 0; index < 3; ++index) {
            CHECK(frame(centre, false) > 0);
        }
        REQUIRE(gizmo.is_over());

        // Select: nothing drawn, nothing hovered, no axis lit.
        gizmo.set_operation(gizmo_operation::SELECT);
        CHECK(gizmo.active_operation() == gizmo_operation::SELECT);
        for (int index = 0; index < 3; ++index) {
            CHECK(frame(centre, false) == 0);
            CHECK_FALSE(gizmo.is_over());
            CHECK_FALSE(gizmo.lit_axis().has_value());
        }
        // A press and a drag where the handle was: no drag, no transaction, no command, the entity where it was.
        const usize undoBefore = editor.context().undo().size();
        const f32 before = position_x();
        CHECK(frame(centre, true) == 0);
        CHECK(frame(centre + math::vec2(30.0f, 0.0f), true) == 0);
        CHECK(frame(centre + math::vec2(60.0f, 0.0f), true) == 0);
        CHECK(frame(centre + math::vec2(60.0f, 0.0f), false) == 0);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore);
        CHECK(gizmo.manipulation_count() == 0);
        CHECK(position_x() == before);

        // A drag begun with Move keeps moving when Select is chosen during it, and ends as one move on the release.
        gizmo.set_operation(gizmo_operation::TRANSLATE);
        for (int index = 0; index < 3; ++index) {
            (void) frame(centre, false);
        }
        REQUIRE(gizmo.is_over());
        (void) frame(centre, true);
        (void) frame(centre + math::vec2(30.0f, 0.0f), true);
        REQUIRE(gizmo.is_dragging());
        gizmo.set_operation(gizmo_operation::SELECT);
        CHECK(gizmo.active_operation() == gizmo_operation::TRANSLATE);
        CHECK(frame(centre + math::vec2(60.0f, 0.0f), true) > 0);
        CHECK(gizmo.is_dragging());
        (void) frame(centre + math::vec2(60.0f, 0.0f), false);
        CHECK_FALSE(gizmo.is_dragging());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        CHECK(editor.context().undo().size() == undoBefore + 1);
        CHECK(position_x() > before + 0.1f);
        // Released, Select applies: no handles again.
        CHECK(gizmo.active_operation() == gizmo_operation::SELECT);
        CHECK(frame(centre, false) == 0);
        CHECK_FALSE(gizmo.is_over());
    }

    TEST_CASE("gizmo_controller - end_drag with the button up leaves the gizmo usable at once") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        // No drag open: nothing to end, no transaction.
        gizmo.end_drag(editor.context());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
        for (int index = 0; index < 3; ++index) {
            scope.set_mouse(math::vec2(320.0f, 240.0f), false);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        }
        CHECK(gizmo.is_over());
    }
    TEST_CASE("regression - a drag ImGuizmo began in one ImGui context does not carry over into the next one") {
        // ImGuizmo keeps one state per process: a drag still held when a context went away (a project.open restart,
        // a test's frame scope) made the first Manipulate of the next context report a manipulation, which failed
        // this suite when every editor/ui case ran in one process.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        const math::vec2 centre = math::vec2(320.0f, 240.0f);
        const auto frame = [&](gizmo_controller &gizmo, imgui_frame_scope &scope, const math::vec2 &mouse, bool down) {
            scope.set_mouse(mouse, down);
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            const bool manipulated = gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
            return manipulated;
        };
        {
            gizmo_controller first = {};
            imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
            for (int index = 0; index < 3; ++index) {
                (void) frame(first, scope, centre, false);
            }
            REQUIRE(first.is_over());
            (void) frame(first, scope, centre, true);
            (void) frame(first, scope, centre + math::vec2(30.0f, 0.0f), true);
            REQUIRE(first.is_dragging());
            REQUIRE(ImGuizmo::IsUsingAny());
            first.end_drag(editor.context());
        }
        // The first context is gone with the button still down in it; the next one starts clean.
        gizmo_controller second = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        CHECK_FALSE(frame(second, scope, math::vec2(10.0f, 10.0f), false));
        CHECK_FALSE(second.is_dragging());
        CHECK_FALSE(ImGuizmo::IsUsingAny());
        CHECK_FALSE(editor.context().undo().has_transaction(0));
    }

    TEST_CASE("gizmo_controller - highlights in accent while editing, play while playing, persist when pinned whole") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        const theme_colours &roles = editor.context().themes().active().colours;
        const auto draw = [&]() {
            scope.begin_frame();
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        };
        const auto selection_colour = []() {
            return ImGuizmo::GetStyle().Colors[ImGuizmo::SELECTION];
        };
        const auto same = [](const ImVec4 &left, const ImVec4 &right) {
            return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
        };
        CHECK(gizmo.highlight(editor.context()) == gizmo_highlight::ACCENT);
        draw();
        CHECK(same(selection_colour(), editor_test::style_colour_of(roles.accent)));
        (void) editor.ok("play.start");
        draw();
        CHECK(gizmo.highlight(editor.context()) == gizmo_highlight::PLAY);
        CHECK(same(selection_colour(), editor_test::style_colour_of(roles.play)));
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}}));
        draw();
        CHECK(gizmo.highlight(editor.context()) == gizmo_highlight::PERSIST);
        CHECK(same(selection_colour(), editor_test::style_colour_of(roles.persist)));
        // Only an entity pin of its own turns the gizmo persist: with a field pin (which keeps the position at Stop)
        // it is play again.
        (void) editor.ok("play.unpersist", core::json::object({{"entity", guid}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        draw();
        CHECK(gizmo.highlight(editor.context()) == gizmo_highlight::PLAY);
        (void) editor.ok("play.stop");
        draw();
        CHECK(gizmo.highlight(editor.context()) == gizmo_highlight::ACCENT);
    }
    TEST_CASE("gizmo_axis - names, the kit's axis tokens and a hover colour of each axis's own") {
        CHECK(to_string(gizmo_axis::X) == "x");
        CHECK(to_string(gizmo_axis::Y) == "y");
        CHECK(to_string(gizmo_axis::Z) == "z");
        CHECK(to_string(static_cast<gizmo_axis>(9)).empty());
        // Without a kit context the kit's fixed constants, with one its tokens: the same in every theme.
        REQUIRE(kit::current() == nullptr);
        CHECK(gizmo_axis_colour(gizmo_axis::X) == kit::AXIS_X_COLOUR);
        CHECK(gizmo_axis_colour(gizmo_axis::Y) == kit::AXIS_Y_COLOUR);
        CHECK(gizmo_axis_colour(gizmo_axis::Z) == kit::AXIS_Z_COLOUR);
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        CHECK(gizmo_axis_colour(gizmo_axis::X) == tokens.colour(kit::colour_token::AXIS_X));
        CHECK(gizmo_axis_colour(gizmo_axis::Y) == tokens.colour(kit::colour_token::AXIS_Y));
        CHECK(gizmo_axis_colour(gizmo_axis::Z) == tokens.colour(kit::colour_token::AXIS_Z));
        // Why each axis has a hover of its own: Midnight's accent, the one hover colour before, is Z's blue.
        REQUIRE(find_builtin_theme("Midnight") != nullptr);
        CHECK(find_builtin_theme("Midnight")->colours.accent == kit::AXIS_Z_COLOUR);
        constexpr theme_colour WHITE = {255, 255, 255, 255};
        const std::array<gizmo_axis, 3> axes = {gizmo_axis::X, gizmo_axis::Y, gizmo_axis::Z};
        for (const gizmo_axis axis : axes) {
            CAPTURE(to_string(axis));
            const theme_colour hover = gizmo_hover_colour(axis);
            CHECK(hover == mix_theme_colours(gizmo_axis_colour(axis), WHITE, GIZMO_HOVER_MIX));
            CHECK(hover.a == 255);
            // A visible step from the axis at rest, and from white, the colour of the centre handle at rest.
            CHECK(theme_colour_difference(hover, gizmo_axis_colour(axis)) >= 2.0 * kit::MIN_STATE_STEP);
            CHECK(theme_colour_difference(hover, WHITE) >= 2.0 * kit::MIN_STATE_STEP);
            // Never another axis's colour, at rest or hovered: a hovered X never reads as Z.
            for (const gizmo_axis other : axes) {
                if (other == axis) {
                    continue;
                }
                CHECK(theme_colour_difference(hover, gizmo_axis_colour(other)) >= 4.0 * kit::MIN_STATE_STEP);
                CHECK(theme_colour_difference(hover, gizmo_hover_colour(other)) >= 4.0 * kit::MIN_STATE_STEP);
            }
        }
    }

    TEST_CASE("gizmo_controller - a hovered or dragged axis handle lights in its own colour in an edit, not in play") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        const theme_colours &roles = editor.context().themes().active().colours;
        const auto draw = [&]() {
            scope.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
            ImGui::Begin("viewport");
            (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
            ImGui::End();
            scope.end_frame();
        };
        const auto selection_colour = []() {
            const ImVec4 &colour = ImGuizmo::GetStyle().Colors[ImGuizmo::SELECTION];
            return theme_colour{
              static_cast<u8>(std::lround(colour.x * 255.0f)),
              static_cast<u8>(std::lround(colour.y * 255.0f)),
              static_cast<u8>(std::lround(colour.z * 255.0f)),
              static_cast<u8>(std::lround(colour.w * 255.0f)),
            };
        };
        // The axes in the kit's colours.
        draw();
        const ImVec4 &x = ImGuizmo::GetStyle().Colors[ImGuizmo::DIRECTION_X];
        CHECK(std::lround(x.x * 255.0f) == kit::AXIS_X_COLOUR.r);
        CHECK(std::lround(x.y * 255.0f) == kit::AXIS_X_COLOUR.g);
        CHECK(std::lround(x.z * 255.0f) == kit::AXIS_X_COLOUR.b);
        CHECK_FALSE(gizmo.lit_axis().has_value());
        CHECK(selection_colour() == roles.accent);

        // Along +x from the centre the pointer meets the X arrow: two frames there (ImGuizmo reports the handle under
        // the pointer in the frame after) light it in X's hover colour.
        const math::vec2 centre(320.0f, 240.0f);
        std::optional<math::vec2> onArrow = std::nullopt;
        for (f32 offset = 20.0f; offset <= 160.0f && !onArrow.has_value(); offset += 4.0f) {
            scope.set_mouse(centre + math::vec2(offset, 0.0f), false);
            draw();
            draw();
            if (gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X)) {
                onArrow = centre + math::vec2(offset, 0.0f);
            }
        }
        REQUIRE(onArrow.has_value());
        CHECK(selection_colour() == gizmo_hover_colour(gizmo_axis::X));
        // The centre handle belongs to no axis: the highlight's role.
        scope.set_mouse(centre, false);
        draw();
        draw();
        CHECK(gizmo.is_over());
        CHECK_FALSE(gizmo.lit_axis().has_value());
        CHECK(selection_colour() == roles.accent);
        // Dragged, the arrow keeps X's hover colour for the whole drag.
        scope.set_mouse(*onArrow, false);
        draw();
        draw();
        scope.set_mouse(*onArrow, true);
        draw();
        scope.set_mouse(*onArrow + math::vec2(30.0f, 0.0f), true);
        draw();
        REQUIRE(gizmo.is_dragging());
        draw();
        CHECK(gizmo.lit_axis() == std::optional<gizmo_axis>(gizmo_axis::X));
        CHECK(selection_colour() == gizmo_hover_colour(gizmo_axis::X));
        scope.set_mouse(*onArrow + math::vec2(30.0f, 0.0f), false);
        draw();
        CHECK_FALSE(gizmo.is_dragging());
        (void) editor.ok("history.undo");

        // During play the hovered handle keeps the highlight's role, which says whether Stop keeps the drag.
        (void) editor.ok("play.start");
        scope.set_mouse(*onArrow, false);
        draw();
        draw();
        CHECK(gizmo.is_over());
        CHECK_FALSE(gizmo.lit_axis().has_value());
        CHECK(selection_colour() == roles.play);
        (void) editor.ok("play.stop");
        // A frame without the gizmo forgets the handle: nothing is lit then.
        (void) editor.ok("selection.clear");
        draw();
        CHECK_FALSE(gizmo.lit_axis().has_value());
    }
    TEST_CASE("regression - phase3b a drag that moves as a drag cut short in another context moved still moves") {
        // ImGuizmo reports a change against the last delta of any drag, never reset between drags or contexts: a
        // drag cut short (the panel hidden, the button still down) left its delta, and the first drag of the next
        // ImGui context that moved by just as much in its first frame moved nothing.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Centre");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        const auto position_x = [&]() {
            const std::optional<math::transform> local =
              editor.scene().local_transform_of(editor.scene().find_guid(*parsed));
            REQUIRE(local.has_value());
            return local->position.x;
        };
        const math::vec2 centre(320.0f, 240.0f);
        // Presses the screen-move handle at the centre and moves 40 px right in one frame.
        const auto press_and_move = [&](gizmo_controller &gizmo, imgui_frame_scope &scope) {
            const auto draw = [&]() {
                scope.begin_frame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f), ImGuiCond_Always);
                ImGui::Begin("viewport");
                (void) gizmo.draw(editor.context(), math::vec2(0.0f), math::vec2(640.0f, 480.0f));
                ImGui::End();
                scope.end_frame();
            };
            for (int frame = 0; frame < 3; ++frame) {
                scope.set_mouse(centre, false);
                draw();
            }
            REQUIRE(gizmo.is_over());
            scope.set_mouse(centre, true);
            draw();
            scope.set_mouse(centre + math::vec2(40.0f, 0.0f), true);
            draw();
            REQUIRE(gizmo.is_dragging());
        };
        f32 moved = 0.0f;
        {
            imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
            gizmo_controller gizmo = {};
            press_and_move(gizmo, scope);
            moved = position_x();
            REQUIRE(moved > 0.1f);
            // Cut short with the button down, as a hidden panel ends it; then the context goes.
            gizmo.end_drag(editor.context());
        }
        (void) editor.ok("history.undo");
        REQUIRE(position_x() == doctest::Approx(0.0f));
        imgui_frame_scope scope(math::vec2(640.0f, 480.0f));
        gizmo_controller gizmo = {};
        press_and_move(gizmo, scope);
        CHECK(position_x() == doctest::Approx(moved));
        CHECK(gizmo.manipulation_count() == 1);
        gizmo.end_drag(editor.context());
    }
}
