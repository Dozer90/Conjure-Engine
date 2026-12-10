#include "conjure/testing/doctest.h"

#include "kit/golden/grid_sweeper_layout.h"

#include "editor/kit/view_frame.h"
#include "kit/golden/kit_golden.h"
#include "ui/draw_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/play_controller.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cfloat>
#include <cmath>
#include <sstream>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace kit_test {

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /*===========================================================================*/
    /*===========================================================================*/
    // The fixture

    grid_sweeper build_grid_sweeper(editor_test::headless_editor &editor) {
        core::result<std::vector<protocol_request>> requests = headless_runner::load_command_file(
          editor_test::fixture_directory() / "build_grid_sweeper.json"
        );
        REQUIRE(requests.has_value());
        std::ostringstream sink = {};
        headless_runner runner = {};
        const exec_summary summary = runner.run_requests(editor.application(), requests.value(), sink, false);
        REQUIRE_MESSAGE(summary.failed == 0, sink.str());
        grid_sweeper sweeper = {};
        const core::json::document board = editor.ok(
          "entity.get",
          core::json::object({{"entity", GRID_SWEEPER_BOARD}})
        );
        usize index = 0;
        for (const core::json::value child : board.root()["children"]) {
            const std::string guid(child.as_string());
            if (index == 19) {
                sweeper.cell19 = guid;
            } else if (index == 7) {
                sweeper.cell7 = guid;
            } else if (index == 5) {
                sweeper.cell5 = guid;
            }
            ++index;
        }
        REQUIRE_FALSE(sweeper.cell19.empty());
        REQUIRE_FALSE(sweeper.cell7.empty());
        REQUIRE_FALSE(sweeper.cell5.empty());
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", sweeper.cell5}, {"enabled", false}}));
        (void) editor.ok("play.start");
        (void) editor.ok(
          "play.persist",
          core::json::object({{"entity", sweeper.cell19}, {"path", "transform.position"}})
        );
        (void) editor.ok("play.persist", core::json::object({{"entity", sweeper.cell19}, {"component", "sprite"}}));
        (void) editor.ok("play.persist", core::json::object({{"entity", GRID_SWEEPER_CAMERA}}));
        (void) editor.ok(
          "play.persist",
          core::json::object({{"entity", sweeper.cell7}, {"path", "script.scripts[0].fields.revealed"}})
        );
        (void) editor.ok("entity.destroy", core::json::object({{"entity", sweeper.cell7}}));
        REQUIRE(editor.context().play().persisted().size() == 4);
        (void) editor.ok(
          "component.set",
          core::json::object({
            {"entity", sweeper.cell19},
            {"path", "transform.position"},
            {"value", core::json::array({-1.25f, -0.5f, 0.0f})},
          })
        );
        (void) editor.ok(
          "component.set",
          core::json::object({
            {"entity", sweeper.cell19},
            {"path", "transform.scale"},
            {"value", core::json::array({1.25f, 1.25f, 1.0f})},
          })
        );
        (void) editor.ok("play.pause");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({sweeper.cell19})}}));
        editor.pump(3);
        // The console holds the fixture's lines alone: what the run logged depends on the build (with the .NET
        // runtime, play.start warns that the board's script classes are not in the loaded assembly).
        console_buffer &console = editor.context().console();
        console.clear();
        for (const console_line &line : GRID_SWEEPER_CONSOLE) {
            console.push(line.level, line.category, line.text);
        }
        return sweeper;
    }
#endif


    /*===========================================================================*/
    /*===========================================================================*/
    // grid_sweeper_layout

    grid_sweeper_layout::grid_sweeper_layout(
      editor_test::headless_editor &editor,
      editor_workspace &workspace,
      imgui_frame_scope &scope,
      kit::kit_context &kit,
      std::filesystem::path fonts
    ) :
        mEditor(editor),
        mWorkspace(workspace),
        mScope(scope),
        mKit(kit),
        mFonts(std::move(fonts)) {}

    grid_sweeper_layout::~grid_sweeper_layout() = default;

    void grid_sweeper_layout::frame() {
        mWorkspace.update(mEditor.context());
        mScope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(mEditor.context());
            mWorkspace.draw(mEditor.context());
        }
        mScope.end_frame();
    }

    void grid_sweeper_layout::frames(int count) {
        for (int index = 0; index < count; ++index) {
            frame();
        }
    }

    void grid_sweeper_layout::away() {
        mScope.set_mouse(math::vec2(-FLT_MAX, -FLT_MAX), false);
        frame();
    }

    void grid_sweeper_layout::show(std::string_view theme) {
        bake(theme);
        away();
        frames(4);
    }

    void grid_sweeper_layout::show(std::string_view theme, f32 scale) {
        mScale = scale;
        show(theme);
    }

    void grid_sweeper_layout::arrange_golden(std::string_view theme, f32 scale) {
        mScale = scale;
        // The client area at the scale, in whole pixels (1300.5 at 150 % becomes 1300, as a window would be).
        mScope.set_display_size(math::vec2(
          std::floor(GRID_SWEEPER_WIDTH * scale),
          std::floor(GRID_SWEEPER_HEIGHT * scale)
        ));
        bake(theme);
        if (mWorkspace.instance_count() == 0) {
            mWorkspace.set_layout_file(std::string(LAYOUT_FILE));
            mWorkspace.create_default_panels(mEditor.context());
        } else {
            mWorkspace.request_layout_reset();
        }
        frames(3);
        for (const std::string_view panel : MOCKUP_TABS) {
            REQUIRE(mWorkspace.open_panel(panel));
            frames(2);
        }
        for (const std::string_view panel : MOCKUP_PANELS) {
            REQUIRE(mWorkspace.show_panel(panel));
            frames(2);
        }
        away();
        // The tree opens scrolled to the selection (Cell (19), below the fold); the mockup draws the tree's top.
        ImGuiWindow *tree = hierarchy_tree();
        REQUIRE(tree != nullptr);
        ImGui::SetScrollY(tree, 0.0f);
        frames(2);
        // The scroll shows the tree's overlay scrollbar; the mockup draws the views at rest, where it is hidden, so it
        // lingers and fades out first.
        const f64 rest = kit::detail::OVERLAY_SCROLLBAR_LINGER + kit::detail::OVERLAY_SCROLLBAR_FADE;
        frames(static_cast<int>(std::ceil(rest / static_cast<f64>(ImGui::GetIO().DeltaTime))) + 2);
        CHECK(kit::detail::overlay_scrollbar_opacity(*tree) == 0.0f);
    }

    const kit::record_item *grid_sweeper_layout::find(kit::widget_kind kind, std::string_view key) const {
        const kit::frame_record &record = mKit.record();
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind && record.key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    usize grid_sweeper_layout::count(kit::widget_kind kind) const {
        return mKit.record().count(kind);
    }

    ImGuiWindow *grid_sweeper_layout::hierarchy_tree() const {
        const kit::record_item *tree = find(kit::widget_kind::CONTAINER, "entities");
        if (tree == nullptr) {
            return nullptr;
        }
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window->ChildId == tree->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                return window;
            }
        }
        return nullptr;
    }

    void grid_sweeper_layout::bake(std::string_view theme) {
        show_builtin_theme(mEditor, mKit, theme, mScale, mFonts);
    }
}
