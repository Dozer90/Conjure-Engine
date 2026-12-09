#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/soft_raster.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/core/image.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_ui_host.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/gizmo_controller.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/toolbar_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/scene.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// toolbar_panel.h: the fixed strip under the menu bar, drawn with the widget kit (04b 3.16.3 E3 to E9): the tools, the
// space toggle and Snap with its step (Snap drawing the edge they share), the centred play group and Layout; every
// behaviour, the composition after the owner's rulings of 2026-11-18 (no step count, no Undo and Redo, no state text)
// and of editor UX round 2 (no All tool, no Persist pill: the Persist panel lists and goes to the pins,
// test_persist_panel.cpp), and the enforcement sweep (zero canary, zero stock items).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// The names of every built-in theme in builtin_themes()' order: the sweeps run the nine added themes as they do
    /// the six originals (editor UX round 2, OWNER ADDENDUM: more built-in themes).
    /// </summary>
    [[nodiscard]] auto theme_names() {
        return conjure::editor::builtin_themes() |
          std::views::transform([](const conjure::editor::theme &entry) { return std::string_view(entry.name); });
    }

    /// <summary>
    /// One frame with the main menu bar above the strip, as the workspace draws them, in a kit frame.
    /// </summary>
    void draw_strip(
      editor_test::headless_editor &editor,
      toolbar_panel &toolbar,
      gizmo_controller *gizmo,
      imgui_frame_scope &scope
    ) {
        scope.begin_frame();
        {
            const editor_test::kit_frame frame(editor.context());
            if (kit::current() != nullptr) {
                // The kit's menu bar, as the workspace draws it: a stock one shows the canary, now the global style.
                const kit::menu_bar bar;
            }
            toolbar.draw(editor.context(), gizmo);
        }
        scope.end_frame();
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The last frame's record item of a key (a field's key is its hidden label, "##snap.step").
    /// </summary>
    [[nodiscard]] const kit::record_item &recorded(std::string_view key) {
        const kit::record_item *item = record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    [[nodiscard]] std::string field_key(std::string_view key) {
        return "##" + std::string(key);
    }

    /// <summary>
    /// The last frame's first record item of a kind with this text; nullptr when none.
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
    /// Clicks a control of the strip the way keyboard navigation does: activated now, pressed in the next frame.
    /// </summary>
    void click(
      editor_test::headless_editor &editor,
      toolbar_panel &toolbar,
      gizmo_controller *gizmo,
      imgui_frame_scope &scope,
      std::string_view key
    ) {
        ImGui::ActivateItemByID(recorded(key).id);
        draw_strip(editor, toolbar, gizmo, scope);
        draw_strip(editor, toolbar, gizmo, scope);
    }

    /// <summary>
    /// Types a value into one of the strip's number fields as Enter on the focused field does, and commits it.
    /// </summary>
    void type_into(
      editor_test::headless_editor &editor,
      toolbar_panel &toolbar,
      gizmo_controller *gizmo,
      imgui_frame_scope &scope,
      std::string_view key,
      const char *text
    ) {
        ImGui::ActivateItemByID(recorded(field_key(key)).id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw_strip(editor, toolbar, gizmo, scope);
        draw_strip(editor, toolbar, gizmo, scope);
        kit_test::type_text(text);
        draw_strip(editor, toolbar, gizmo, scope);
        kit_test::key(ImGuiKey_Enter, true);
        draw_strip(editor, toolbar, gizmo, scope);
        kit_test::key(ImGuiKey_Enter, false);
        draw_strip(editor, toolbar, gizmo, scope);
    }

    [[nodiscard]] std::vector<core::uuid> guids_of(const std::string &guid) {
        const std::optional<core::uuid> parsed = core::uuid::parse(guid);
        REQUIRE(parsed.has_value());
        return {*parsed};
    }

    [[nodiscard]] core::json::document args(std::initializer_list<core::json::init_member> members) {
        return core::json::object(members);
    }

    /// <summary>
    /// Pins what play.persist's arguments name, as the Inspector's pins do (play.persist from a client).
    /// </summary>
    void pin_value(editor_test::headless_editor &editor, core::json::document pinArgs) {
        (void) editor.ok("play.persist", std::move(pinArgs));
    }


    /// <summary>
    /// The last frame's draw data rasterised over opaque black (soft_raster, as the renderer's ImGui backend draws it,
    /// clip rectangles included), with ImGui's font atlas registered for its anti-aliased lines.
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
    /// The joined Snap and step control's edges, one pixel each half way down (or across) a straight run: Snap's left
    /// side, the column the two share, and the step field's right, top and bottom sides.
    /// </summary>
    struct snap_edges {
        core::rgba8 snapLeft = {};
        core::rgba8 shared = {};
        core::rgba8 stepRight = {};
        core::rgba8 stepTop = {};
        core::rgba8 stepBottom = {};
    };

    /// <summary>
    /// Reads the joined Snap control's edges from the last frame, at the painter's snapped rectangles; the step field
    /// overlaps Snap by its 1 px edge.
    /// </summary>
    [[nodiscard]] snap_edges read_snap_edges(const imgui_frame_scope &scope) {
        const kit::rect snap = kit::snap(recorded(toolbar_panel::SNAP_KEY).bounds);
        const kit::rect step = kit::snap(recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).bounds);
        REQUIRE(step.min.x == snap.max.x - 1.0f);
        const testing::soft_raster raster = rasterise_last_frame(scope);
        const u32 middle = static_cast<u32>(std::floor(snap.min.y + snap.height() * 0.5f));
        const u32 across = static_cast<u32>(std::floor(step.min.x + step.width() * 0.5f));
        snap_edges edges = {};
        edges.snapLeft = raster.pixel(static_cast<u32>(snap.min.x), middle);
        edges.shared = raster.pixel(static_cast<u32>(step.min.x), middle);
        edges.stepRight = raster.pixel(static_cast<u32>(step.max.x) - 1, middle);
        edges.stepTop = raster.pixel(across, static_cast<u32>(step.min.y));
        edges.stepBottom = raster.pixel(across, static_cast<u32>(step.max.y) - 1);
        return edges;
    }

    /// <summary>
    /// True when a pixel shows a colour, within two levels per channel (the rasteriser's fixed-point sampling may put
    /// a fully covered texel one level off).
    /// </summary>
    [[nodiscard]] bool shows(const core::rgba8 &pixel, const theme_colour &colour) noexcept {
        constexpr int SLACK = 2;
        return std::abs(pixel.r - colour.r) <= SLACK && std::abs(pixel.g - colour.g) <= SLACK &&
          std::abs(pixel.b - colour.b) <= SLACK && std::abs(pixel.a - colour.a) <= SLACK;
    }

    [[nodiscard]] ImGuiWindow *strip_window() {
        ImGuiWindow *window = ImGui::FindWindowByName(toolbar_panel::WINDOW_NAME);
        REQUIRE(window != nullptr);
        return window;
    }

    /// <summary>
    /// True while a popup opened from the strip's window is on ImGui's popup stack.
    /// </summary>
    [[nodiscard]] bool strip_popup_open() {
        const ImGuiContext &imgui = *ImGui::GetCurrentContext();
        const ImGuiWindow *strip = strip_window();
        for (const ImGuiPopupData &popup : imgui.OpenPopupStack) {
            if (popup.Window != nullptr && popup.Window->ParentWindow == strip) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// Subscribes the test client to command.executed (off by default) and forgets the events so far, so executed()
    /// lists the commands sent from here on.
    /// </summary>
    void watch_commands(editor_test::headless_editor &editor) {
        editor.context().events().set_subscriptions(
          editor.client_id(),
          default_subscriptions() | event_bit(editor_event::COMMAND_EXECUTED)
        );
        editor.clear_events();
    }

    /// <summary>
    /// The commands executed since watch_commands() or the last clear_events(), in order, by name.
    /// </summary>
    [[nodiscard]] std::vector<std::string> executed(const editor_test::headless_editor &editor) {
        std::vector<std::string> commands = {};
        for (const protocol_event &event : editor.events()) {
            if (event.name == "command.executed") {
                commands.emplace_back(event.data.root()["cmd"].as_string());
            }
        }
        return commands;
    }

    /// <summary>
    /// The UI host editor.layout.reset reaches: it counts the requests.
    /// </summary>
    class counting_host final : public editor_ui_host {
        public:
            u32 resets = 0;

        public:
            void request_layout_reset() override {
                ++resets;
            }

            void request_theme_refresh() override {}
    };
}

TEST_SUITE("editor/ui/panels/toolbar_panel") {

    TEST_CASE("toolbar_panel - is the MAIN strip and its line: no height without a kit context, 41 then 62 px") {
        CHECK(toolbar_panel::height() == 0.0f);
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        CHECK(toolbar_panel::height() == 41.0f);
        const theme *midnight = find_builtin_theme("Midnight");
        REQUIRE(midnight != nullptr);
        // 60 and a 2 px line: lines scale too, rounded to whole pixels.
        uiKit.kit().apply_theme(*midnight, 1.5f);
        CHECK(toolbar_panel::height() == 62.0f);
    }

    TEST_CASE("toolbar_panel - has no step count, Undo, Redo, separator or state text in any play state") {
        // The owner's rulings of 2026-11-18: every control earns its space. The lit play controls show the play
        // state, Undo and Redo are the Edit menu's and Ctrl+Z / Ctrl+Y, and Step steps one update.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Selected");
        editor.context().selection().set(guids_of(guid));
        // Something to undo: Undo would be live if the toolbar still had it.
        REQUIRE(editor.context().undo().can_undo());
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        for (const char *command : {"", "play.start", "play.pause"}) {
            CAPTURE(command);
            if (std::string_view(command).size() > 0) {
                (void) editor.ok(command);
            }
            draw_strip(editor, toolbar, &gizmo, scope);
            // The strip draws in full: every remaining control is in the record.
            // editor UX round 2, items 2 and 4: SPACE_KEY replaces Pivot, and Pause is the Play toggle (no PAUSE_KEY).
            // editor UX round 2, item 5: no Persist pill (PERSIST_KEY is gone).
            for (const std::string_view key : {
              toolbar_panel::TOOL_KEYS[0], toolbar_panel::SPACE_KEY, toolbar_panel::SNAP_KEY, toolbar_panel::PLAY_KEY,
              toolbar_panel::STEP_KEY, toolbar_panel::STOP_KEY, toolbar_panel::LAYOUT_KEY,
            }) {
                CAPTURE(key);
                CHECK(record().find(key) != nullptr);
            }
            CHECK(record().find("##play.steps") == nullptr);
            CHECK(record().find("history.undo") == nullptr);
            CHECK(record().find("history.redo") == nullptr);
            CHECK(record().count(kit::widget_kind::SEPARATOR) == 0);
            // One number field (Snap's step), and no label: no text says the play state.
            CHECK(record().count(kit::widget_kind::NUMBER_FIELD) == 1);
            CHECK(record().count(kit::widget_kind::LABEL) == 0);
            for (const std::string_view text : {"Editing", "Playing", "Playing, paused", "Paused"}) {
                CHECK(find_text(kit::widget_kind::LABEL, text) == nullptr);
            }
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("toolbar_panel - is a fixed strip under the menu bar across the whole viewport") {
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        // Without a kit context there is nothing to draw with: no strip.
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(ImGui::FindWindowByName(toolbar_panel::WINDOW_NAME) == nullptr);

        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        const ImGuiWindow *window = strip_window();
        const f32 menuHeight = kit::menu_bar_height(uiKit.kit().tokens());
        CHECK(window->Pos.x == doctest::Approx(0.0f));
        CHECK(window->Pos.y == doctest::Approx(menuHeight));
        CHECK(window->Size.x == doctest::Approx(1024.0f));
        CHECK(window->Size.y == doctest::Approx(41.0f));
        // Not a dock node: it can neither be docked nor moved, and it reserves its strip of the work area.
        CHECK((window->Flags & ImGuiWindowFlags_NoDocking) != 0);
        CHECK((window->Flags & ImGuiWindowFlags_NoMove) != 0);
        CHECK(window->DockNode == nullptr);
        CHECK(ImGui::GetMainViewport()->WorkPos.y == doctest::Approx(menuHeight + 41.0f));
        // The kit strip spans it: 40 tall and its line2 below.
        const kit::record_item &strip = recorded(toolbar_panel::STRIP_KEY);
        CHECK(strip.kind == kit::widget_kind::CONTAINER);
        const kit::rect expected{math::vec2(0.0f, menuHeight), math::vec2(1024.0f, menuHeight + 41.0f)};
        CHECK(kit_test::near(strip.bounds, expected));
        // Without an ImGui frame nothing is drawn.
        toolbar.draw(editor.context(), &gizmo);
    }

    TEST_CASE("toolbar_panel - the theme's toolbar chrome fills the strip under the groups") {
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1024.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        const theme_fill &fill = editor.context().themes().active().chrome.toolbar;
        REQUIRE(fill.kind == theme_fill_kind::FLAT);
        CHECK(editor_test::count_vertices(strip_window(), fill.colour) >= 4);
        // A gradient top to bottom (Deep Ocean): the top edge in the first stop, the bottom edge in the last.
        editor.context().user_settings().activeTheme = "Deep Ocean";
        editor.context().sync_themes();
        draw_strip(editor, toolbar, &gizmo, scope);
        const theme_fill &ocean = editor.context().themes().active().chrome.toolbar;
        REQUIRE(ocean.kind == theme_fill_kind::LINEAR);
        CHECK(editor_test::count_vertices(strip_window(), ocean.stops.front().colour) >= 2);
        CHECK(editor_test::count_vertices(strip_window(), ocean.stops.back().colour) >= 2);
    }

    TEST_CASE("toolbar_panel - the mockup's composition: groups, controls, the joined Snap step, the centred cluster") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        const kit::rect strip = recorded(toolbar_panel::STRIP_KEY).bounds;
        const f32 top = strip.min.y;

        // Left to right, each a gap of 10 after the one before (a group counts as one item with its 2 px padding).
        const kit::rect select = recorded(toolbar_panel::TOOL_KEYS[0]).bounds;
        const kit::rect scale = recorded(toolbar_panel::TOOL_KEYS[3]).bounds;
        const kit::rect space = recorded(toolbar_panel::SPACE_KEY).bounds;
        const kit::rect snap = recorded(toolbar_panel::SNAP_KEY).bounds;
        const kit::rect step = recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).bounds;
        const kit::rect play = recorded(toolbar_panel::PLAY_KEY).bounds;
        const kit::rect stop = recorded(toolbar_panel::STOP_KEY).bounds;
        const kit::rect stepOnce = recorded(toolbar_panel::STEP_KEY).bounds;
        const kit::rect layout = recorded(toolbar_panel::LAYOUT_KEY).bounds;
        CHECK(select.min.x == doctest::Approx(10.0f + 2.0f));
        CHECK(select.size() == math::vec2(28.0f, 26.0f));
        CHECK(select.min.y == doctest::Approx(top + 7.0f));
        // editor UX round 2, items 1 and 2: the space toggle is a 28 x 26 icon button in its own group after the
        // tools (Scale is the last tool now that All is gone), so its 2 px track padding is on both sides.
        CHECK(space.min.x == doctest::Approx(scale.max.x + 2.0f + 10.0f + 2.0f));
        CHECK(space.size() == math::vec2(28.0f, 26.0f));
        // editor UX round 2, items 2 and 3: Snap follows the space group's track.
        CHECK(snap.min.x == doctest::Approx(space.max.x + 2.0f + 10.0f));
        // Snap and its step are one control: the field overlaps the button by its 1 px edge.
        CHECK(step.min.x == doctest::Approx(snap.max.x - 1.0f));
        CHECK(step.height() == doctest::Approx(26.0f));
        CHECK(step.min.y == doctest::Approx(snap.min.y));
        // editor UX round 2, item 4: the play group is Play/Pause, Stop, Step: three 34 x 26 buttons on a 110 x 30
        // track, Step last.
        CHECK(play.size() == math::vec2(34.0f, 26.0f));
        CHECK(stop.min.x > play.max.x);
        CHECK(stepOnce.min.x > stop.max.x);
        CHECK(stepOnce.max.x - play.min.x + 4.0f == doctest::Approx(110.0f));
        // Layout, the last control, ends at the padding.
        CHECK(layout.max.x == doctest::Approx(1600.0f - 10.0f));
        CHECK(layout.height() == doctest::Approx(26.0f));
        // editor UX round 2, item 5: the Persist pill is gone, so the play group (its track, 2 px padding either side)
        // is the only centred cluster: the two spacers either side of it are equal.
        const f32 groupStart = play.min.x - 2.0f;
        const f32 groupEnd = stepOnce.max.x + 2.0f;
        const f32 before = groupStart - step.max.x;
        const f32 after = layout.min.x - groupEnd;
        CHECK(before == doctest::Approx(after).epsilon(0.002));
        CHECK(before > 10.0f);
        const f32 centre = (groupStart + groupEnd) * 0.5f;
        CHECK(centre == doctest::Approx((step.max.x + layout.min.x) * 0.5f).epsilon(0.002));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("toolbar_panel - the active tool is on: accentText on accentSoft, the others ghosts") {
        // High contrast's accentSoft is yellow (the on look must keep its black text there); Midnight's is blue.
        for (const std::string_view name : {"High contrast", "Midnight"}) {
            CAPTURE(name);
            editor_test::headless_editor editor = {};
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            const theme_colours &roles = editor.context().themes().active().colours;
            toolbar_panel toolbar = {};
            gizmo_controller gizmo = {};
            imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
            editor_test::ui_kit uiKit;
            draw_strip(editor, toolbar, &gizmo, scope);
            const auto check_on = [&](usize on) {
                for (usize index = 0; index < toolbar_panel::TOOL_KEYS.size(); ++index) {
                    CAPTURE(index);
                    const kit::record_item &tool = recorded(toolbar_panel::TOOL_KEYS[index]);
                    CHECK(tool.kind == kit::widget_kind::TOGGLE);
                    CHECK(tool.fill == (index == on ? kit::colour_token::ACCENT_SOFT : kit::colour_token::CLEAR));
                    CHECK(tool.text == (index == on ? kit::colour_token::ACCENT_TEXT : kit::colour_token::BODY_TEXT));
                }
            };
            // editor UX round 2, item 1: the tools are Select, Move, Rotate, Scale; Move (index 1) is the default.
            check_on(1);
            CHECK(editor_test::count_vertices(strip_window(), roles.accentSoft) >= 4);
            gizmo.set_operation(gizmo_operation::SCALE);
            draw_strip(editor, toolbar, &gizmo, scope);
            check_on(3);
            gizmo.set_operation(gizmo_operation::SELECT);
            draw_strip(editor, toolbar, &gizmo, scope);
            check_on(0);
            // editor UX round 2, item 1: no text in the tool group: every tool is an icon, 28 x 26 (a drawn label
            // would widen it), and the texts recorded are the accessible names.
            for (usize index = 0; index < toolbar_panel::TOOL_KEYS.size(); ++index) {
                CAPTURE(index);
                CHECK(recorded(toolbar_panel::TOOL_KEYS[index]).bounds.size() == math::vec2(28.0f, 26.0f));
            }
            CHECK(record().text_of(recorded(toolbar_panel::TOOL_KEYS[0])) == "Select (Q)");
            CHECK(record().text_of(recorded(toolbar_panel::TOOL_KEYS[1])) == "Move (W)");
        }
    }

    TEST_CASE("toolbar_panel - draws in every play state without changing it, the lit controls showing it in place") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("x");
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // The strip's first frame hides what follows its first spacer (04b 3.16.5): the second shows it.
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(editor.context().play().state() == play_state::EDITING);
        // editor UX round 2, item 4: Play/Pause is one toggle (no Pause button) and Step is live in Play mode.
        // Editing: Play is live in the play colour, Stop and Step faint.
        CHECK_FALSE(recorded(toolbar_panel::PLAY_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(toolbar_panel::PLAY_KEY).kind == kit::widget_kind::TOGGLE);
        CHECK(recorded(toolbar_panel::PLAY_KEY).text == kit::colour_token::PLAY);
        CHECK(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(toolbar_panel::STOP_KEY).has(kit::item_state_flags::DISABLED));
        const kit::rect playEditing = recorded(toolbar_panel::PLAY_KEY).bounds;
        // editor UX round 2, item 5: the cluster's last control is Step now that the Persist pill is gone.
        const kit::rect stepEditing = recorded(toolbar_panel::STEP_KEY).bounds;
        (void) editor.ok("play.start");
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        // Playing: the toggle shows Pause, off, in the body text; Stop and Step are live.
        CHECK_FALSE(recorded(toolbar_panel::PLAY_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(toolbar_panel::PLAY_KEY).fill == kit::colour_token::CLEAR);
        CHECK(recorded(toolbar_panel::PLAY_KEY).text == kit::colour_token::BODY_TEXT);
        CHECK_FALSE(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(recorded(toolbar_panel::STOP_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(toolbar_panel::PLAY_KEY).bounds.min.x == doctest::Approx(playEditing.min.x));
        (void) editor.ok("play.pause");
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(editor.context().play().state() == play_state::PAUSED);
        // Paused: the toggle is lit (playSoft), and Step and Stop are live.
        CHECK(recorded(toolbar_panel::PLAY_KEY).fill == kit::colour_token::PLAY_SOFT);
        CHECK_FALSE(recorded(toolbar_panel::PLAY_KEY).has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(recorded(toolbar_panel::STOP_KEY).has(kit::item_state_flags::DISABLED));
        // The cluster does not move under the pointer when the state changes.
        CHECK(recorded(toolbar_panel::PLAY_KEY).bounds.min.x == doctest::Approx(playEditing.min.x));
        CHECK(recorded(toolbar_panel::STEP_KEY).bounds.min.x == doctest::Approx(stepEditing.min.x));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("toolbar_panel - draws without a scene and without a Scene panel, the gizmo's controls disabled") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        toolbar_panel toolbar = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, nullptr, scope);
        // editor UX round 2, items 2 and 4: SPACE_KEY replaces Pivot; no PAUSE_KEY. Item 5: no Persist pill to be
        // disabled (PERSIST_KEY is gone).
        for (const std::string_view key : {
          toolbar_panel::TOOL_KEYS[0], toolbar_panel::TOOL_KEYS[1], toolbar_panel::SPACE_KEY, toolbar_panel::SNAP_KEY,
          toolbar_panel::PLAY_KEY, toolbar_panel::STEP_KEY, toolbar_panel::STOP_KEY,
        }) {
            CAPTURE(key);
            CHECK(recorded(key).has(kit::item_state_flags::DISABLED));
        }
        CHECK_FALSE(recorded(toolbar_panel::LAYOUT_KEY).has(kit::item_state_flags::DISABLED));
        // The gizmo's defaults: Move on (a disabled toggle keeps its on state as the control fill), Select off
        // (editor UX round 2, item 1: Move is TOOL_KEYS[1] now that Select leads).
        CHECK(recorded(toolbar_panel::TOOL_KEYS[1]).fill == kit::colour_token::CONTROL);
        CHECK(recorded(toolbar_panel::TOOL_KEYS[0]).fill == kit::colour_token::CLEAR);
        // Activating a disabled control does nothing and breaks nothing: the defaults keep Move.
        click(editor, toolbar, nullptr, scope, toolbar_panel::TOOL_KEYS[0]);
        CHECK(recorded(toolbar_panel::TOOL_KEYS[1]).fill == kit::colour_token::CONTROL);
        CHECK(recorded(toolbar_panel::TOOL_KEYS[0]).fill == kit::colour_token::CLEAR);
        // editor UX round 2, item 2: the space toggle keeps the globe and its accessible name, "Global space".
        click(editor, toolbar, nullptr, scope, toolbar_panel::SPACE_KEY);
        CHECK(record().text_of(recorded(toolbar_panel::SPACE_KEY)) == "Global space");
        click(editor, toolbar, nullptr, scope, toolbar_panel::PLAY_KEY);
        CHECK_FALSE(editor.context().has_scene());
        CHECK(editor.context().play().state() == play_state::EDITING);
    }

    TEST_CASE("toolbar_panel - the tools, the space toggle and Snap drive the Scene panel's gizmo") {
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(gizmo.operation() == gizmo_operation::TRANSLATE);
        // editor UX round 2, item 1: Select, Move, Rotate, Scale (All is gone).
        const std::array<std::pair<usize, gizmo_operation>, 4> tools = {
            std::pair{usize{2}, gizmo_operation::ROTATE},
            std::pair{usize{3}, gizmo_operation::SCALE},
            std::pair{usize{0}, gizmo_operation::SELECT},
            std::pair{usize{1}, gizmo_operation::TRANSLATE},
        };
        for (const auto &[index, operation] : tools) {
            CAPTURE(index);
            click(editor, toolbar, &gizmo, scope, toolbar_panel::TOOL_KEYS[index]);
            CHECK(gizmo.operation() == operation);
        }
        // The space toggle shows the space and switches it (editor UX round 2, item 2: its accessible name, not
        // "Pivot World" / "Pivot Local").
        CHECK(gizmo.space() == gizmo_space::WORLD);
        CHECK(record().text_of(recorded(toolbar_panel::SPACE_KEY)) == "Global space");
        click(editor, toolbar, &gizmo, scope, toolbar_panel::SPACE_KEY);
        CHECK(gizmo.space() == gizmo_space::LOCAL);
        CHECK(record().text_of(recorded(toolbar_panel::SPACE_KEY)) == "Local space");
        click(editor, toolbar, &gizmo, scope, toolbar_panel::SPACE_KEY);
        CHECK(gizmo.space() == gizmo_space::WORLD);
        // Snap turns snapping on (the accent look) and off; its step field is disabled while it is off. editor UX
        // round 2, item 3: Snap is the magnet icon alone, named "Snap" for accessibility.
        CHECK(record().text_of(recorded(toolbar_panel::SNAP_KEY)) == "Snap");
        CHECK_FALSE(gizmo.snap_enabled());
        CHECK(recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(toolbar_panel::SNAP_KEY).fill == kit::colour_token::CONTROL);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::SNAP_KEY);
        CHECK(gizmo.snap_enabled());
        CHECK(recorded(toolbar_panel::SNAP_KEY).fill == kit::colour_token::ACCENT_SOFT);
        CHECK_FALSE(recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).has(kit::item_state_flags::DISABLED));
        // The steps are kept as they were.
        CHECK(gizmo.snap_translate() == doctest::Approx(0.5f));
        CHECK(gizmo.snap_rotate_degrees() == doctest::Approx(15.0f));
        click(editor, toolbar, &gizmo, scope, toolbar_panel::SNAP_KEY);
        CHECK_FALSE(gizmo.snap_enabled());
    }

    TEST_CASE("toolbar_panel - Snap draws the edge it shares with its step, never the disabled step's, in all themes") {
        // 3.16.12: the shared edge is in the enabled half's colour, and the step's own three other sides dim while it
        // is disabled. The checkpoint showed High contrast's live Snap with a grey (disabled) right side. Read from the
        // rasterised frame, so a draw-order or clip mistake shows as it would on screen.
        for (const std::string_view name : theme_names()) {
            CAPTURE(name);
            editor_test::headless_editor editor = {};
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            toolbar_panel toolbar = {};
            gizmo_controller gizmo = {};
            imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
            editor_test::ui_kit uiKit;
            draw_strip(editor, toolbar, &gizmo, scope);
            draw_strip(editor, toolbar, &gizmo, scope);
            const kit::token_set &tokens = uiKit.kit().tokens();
            const theme_colour edge = tokens.colour(kit::colour_token::CONTROL_LINE);
            const theme_colour dimmed = tokens.colour(kit::colour_token::DISABLED_LINE);
            const theme_colour lit = tokens.colour(kit::colour_token::ACCENT);
            REQUIRE(theme_colour_difference(edge, dimmed) >= kit::MIN_STATE_STEP);
            REQUIRE(theme_colour_difference(lit, edge) >= kit::MIN_STATE_STEP);

            // Snapping off: Snap is live, its step disabled. The shared column is Snap's edge, the step's own sides
            // are dimmed.
            REQUIRE_FALSE(gizmo.snap_enabled());
            REQUIRE(recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).has(kit::item_state_flags::DISABLED));
            const snap_edges off = read_snap_edges(scope);
            CHECK(shows(off.snapLeft, edge));
            CHECK(shows(off.shared, edge));
            CHECK(shows(off.stepRight, dimmed));
            CHECK(shows(off.stepTop, dimmed));
            CHECK(shows(off.stepBottom, dimmed));

            // Snapping on: both live. Snap is lit, its accent edge whole; the step keeps its own edge on its sides.
            gizmo.set_snap(true, gizmo.snap_translate(), gizmo.snap_rotate_degrees(), gizmo.snap_scale());
            draw_strip(editor, toolbar, &gizmo, scope);
            REQUIRE_FALSE(recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).has(kit::item_state_flags::DISABLED));
            const snap_edges on = read_snap_edges(scope);
            CHECK(shows(on.snapLeft, lit));
            CHECK(shows(on.shared, lit));
            CHECK(shows(on.stepRight, edge));
            CHECK(shows(on.stepTop, edge));
            CHECK(shows(on.stepBottom, edge));

            // Without the Scene panel's gizmo both halves are disabled: every edge dimmed, the shared one too.
            draw_strip(editor, toolbar, nullptr, scope);
            const snap_edges none = read_snap_edges(scope);
            CHECK(shows(none.snapLeft, dimmed));
            CHECK(shows(none.shared, dimmed));
            CHECK(shows(none.stepRight, dimmed));
        }
    }

    TEST_CASE("toolbar_panel - the snap step field edits the step of the gizmo's current tool") {
        // One field, for the operation the gizmo shows; universal snaps with the translate step, and so does Select
        // (editor UX round 2, item 1).
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        for (const gizmo_operation operation : {
          gizmo_operation::TRANSLATE, gizmo_operation::ROTATE, gizmo_operation::SCALE, gizmo_operation::UNIVERSAL,
          gizmo_operation::SELECT,
        }) {
            CAPTURE(to_string(operation));
            gizmo.set_operation(operation);
            gizmo.set_snap(true, 0.5f, 15.0f, 0.1f);
            draw_strip(editor, toolbar, &gizmo, scope);
            type_into(editor, toolbar, &gizmo, scope, toolbar_panel::SNAP_STEP_KEY, "7");
            if (operation == gizmo_operation::ROTATE) {
                CHECK(gizmo.snap_rotate_degrees() == doctest::Approx(7.0f));
                CHECK(gizmo.snap_translate() == doctest::Approx(0.5f));
            } else if (operation == gizmo_operation::SCALE) {
                CHECK(gizmo.snap_scale() == doctest::Approx(7.0f));
            } else {
                CHECK(gizmo.snap_translate() == doctest::Approx(7.0f));
            }
            CHECK(gizmo.snap_enabled());
        }
        // The field keeps to the tool's range: a rotation step of 500 degrees is held at 180.
        gizmo.set_operation(gizmo_operation::ROTATE);
        draw_strip(editor, toolbar, &gizmo, scope);
        type_into(editor, toolbar, &gizmo, scope, toolbar_panel::SNAP_STEP_KEY, "500");
        CHECK(gizmo.snap_rotate_degrees() == doctest::Approx(180.0f));
    }

    TEST_CASE("toolbar_panel - Play/Pause, Step and Stop send the play commands, the toggle also resumes") {
        // editor UX round 2, item 4: Play and Pause are one toggle (PLAY_KEY); Step works from playing too.
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        // The strip's first frame hides what follows its first spacer (04b 3.16.5): the second shows it (editor UX
        // round 2, item 4: the Play colour check below now comes before the first click, so it needs that frame).
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        // The Play icon is in the play colour (the mockup's); editor UX round 2, item 4: checked in Edit mode, before
        // the click, since the one toggle shows Pause while playing.
        CHECK(recorded(toolbar_panel::PLAY_KEY).text == kit::colour_token::PLAY);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::PLAY_KEY);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        // The toggle is in the play tone, on while paused; the same control pauses and resumes.
        CHECK(recorded(toolbar_panel::PLAY_KEY).fill == kit::colour_token::CLEAR);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::PLAY_KEY);
        CHECK(editor.context().play().state() == play_state::PAUSED);
        CHECK(recorded(toolbar_panel::PLAY_KEY).fill == kit::colour_token::PLAY_SOFT);
        CHECK(recorded(toolbar_panel::PLAY_KEY).text == kit::colour_token::PLAY_TEXT);
        // Paused, the game advances only by what Step asks for: one fixed update per click (play.step without a
        // count; the field that set more is gone), and the pump runs nothing else while paused.
        u64 before = editor.context().engine().time().fixedStepIndex;
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STEP_KEY);
        CHECK(editor.context().play().has_pending_step());
        editor.pump(2);
        CHECK_FALSE(editor.context().play().has_pending_step());
        CHECK(editor.context().engine().time().fixedStepIndex == before + 1);
        before = editor.context().engine().time().fixedStepIndex;
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STEP_KEY);
        editor.pump(2);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STEP_KEY);
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == before + 2);
        // The lit toggle resumes a paused game, and pauses it again.
        click(editor, toolbar, &gizmo, scope, toolbar_panel::PLAY_KEY);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::PLAY_KEY);
        CHECK(editor.context().play().state() == play_state::PAUSED);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::PLAY_KEY);
        CHECK(editor.context().play().state() == play_state::PLAYING);
        // Playing, the toggle is live (it pauses) and so is Step.
        CHECK_FALSE(recorded(toolbar_panel::PLAY_KEY).has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STOP_KEY);
        CHECK(editor.context().play().state() == play_state::EDITING);
        CHECK(recorded(toolbar_panel::STOP_KEY).has(kit::item_state_flags::DISABLED));
        CHECK(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("toolbar_panel - Play/Pause is one toggle: Play in Edit mode, Pause while playing, lit while paused, "
      "each firing its command") {
        // editor UX round 2, item 4.
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        const auto hover_tip = [&](std::string_view tip) {
            scope.set_mouse(recorded(toolbar_panel::PLAY_KEY).bounds.centre(), false);
            for (i32 frame = 0; frame < 41; ++frame) {
                draw_strip(editor, toolbar, &gizmo, scope);
            }
            CHECK(find_text(kit::widget_kind::LABEL, tip) != nullptr);
            scope.set_mouse(math::vec2(800.0f, 400.0f), false);
            draw_strip(editor, toolbar, &gizmo, scope);
        };
        struct expected_state {
            play_state state = play_state::EDITING;
            std::string_view text = {};
            std::string_view tip = {};
            kit::colour_token fill = kit::colour_token::CLEAR;
            kit::colour_token ink = kit::colour_token::CLEAR;
            std::string_view command = {};
            play_state next = play_state::EDITING;
        };
        const std::array<expected_state, 3> states = {{
            {play_state::EDITING, "Play (F5)", "Play the scene (F5)", kit::colour_token::CLEAR,
             kit::colour_token::PLAY, "play.start", play_state::PLAYING},
            {play_state::PLAYING, "Pause", "Pause the game", kit::colour_token::CLEAR, kit::colour_token::BODY_TEXT,
             "play.pause", play_state::PAUSED},
            {play_state::PAUSED, "Pause", "Resume the game (F5)", kit::colour_token::PLAY_SOFT,
             kit::colour_token::PLAY_TEXT, "play.resume", play_state::PLAYING},
        }};
        for (const expected_state &expected : states) {
            CAPTURE(to_string(expected.state));
            REQUIRE(editor.context().play().state() == expected.state);
            const kit::record_item &toggle = recorded(toolbar_panel::PLAY_KEY);
            CHECK(toggle.kind == kit::widget_kind::TOGGLE);
            CHECK_FALSE(toggle.has(kit::item_state_flags::DISABLED));
            CHECK(record().text_of(toggle) == expected.text);
            CHECK(toggle.fill == expected.fill);
            CHECK(toggle.text == expected.ink);
            hover_tip(expected.tip);
            watch_commands(editor);
            click(editor, toolbar, &gizmo, scope, toolbar_panel::PLAY_KEY);
            CHECK(executed(editor) == std::vector<std::string>{std::string(expected.command)});
            CHECK(editor.context().play().state() == expected.next);
        }
        // Without a scene there is nothing to play: "toolbar_panel - draws without a scene and without a Scene
        // panel" checks the toggle is disabled then.
        (void) editor.ok("play.stop");
    }

    TEST_CASE("toolbar_panel - Step is disabled in Edit mode and steps once from playing or paused") {
        // editor UX round 2, item 4: Step works in Play mode; while playing it pauses, then steps once.
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
        watch_commands(editor);
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STEP_KEY);
        CHECK(executed(editor).empty());
        CHECK(editor.context().play().state() == play_state::EDITING);

        (void) editor.ok("play.start");
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK_FALSE(recorded(toolbar_panel::STEP_KEY).has(kit::item_state_flags::DISABLED));
        // From playing: pause, then one fixed update.
        editor.pump(2);
        u64 before = editor.context().engine().time().fixedStepIndex;
        editor.clear_events();
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STEP_KEY);
        // Two commands, two command.executed events (DESIGN 9, item 11).
        CHECK(executed(editor) == std::vector<std::string>{"play.pause", "play.step"});
        CHECK(editor.context().play().state() == play_state::PAUSED);
        CHECK(editor.context().play().has_pending_step());
        editor.pump(2);
        CHECK_FALSE(editor.context().play().has_pending_step());
        CHECK(editor.context().engine().time().fixedStepIndex == before + 1);
        // From paused: one fixed update, no second pause.
        before = editor.context().engine().time().fixedStepIndex;
        editor.clear_events();
        click(editor, toolbar, &gizmo, scope, toolbar_panel::STEP_KEY);
        CHECK(executed(editor) == std::vector<std::string>{"play.step"});
        editor.pump(2);
        CHECK(editor.context().engine().time().fixedStepIndex == before + 1);
        CHECK(editor.context().play().state() == play_state::PAUSED);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("toolbar_panel - no Persist pill and no All tool in any state (items 1, 5)") {
        // editor UX round 2, item 1: All left the toolbar; item 5: so did the Persist pill and its pinned list (the
        // Persist panel lists the pins and goes to them). Their old keys, "tool.all", "persist" (PERSIST_KEY) and
        // "pinned" (PINNED_LIST_KEY), are never recorded, no popup list opens from the strip, and the tool group holds
        // exactly the four tools: in edit, playing and paused, each without pins and with two.
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        const auto check_absent = [&](std::string_view state, usize pins) {
            CAPTURE(state);
            CAPTURE(pins);
            REQUIRE(editor.context().play().persisted().size() == (state == "edit" ? 0 : pins));
            draw_strip(editor, toolbar, &gizmo, scope);
            draw_strip(editor, toolbar, &gizmo, scope);
            for (const std::string_view key : {"tool.all", "persist", "pinned"}) {
                CAPTURE(key);
                CHECK(record().find(key) == nullptr);
            }
            CHECK(find_text(kit::widget_kind::TOGGLE, "All") == nullptr);
            CHECK(record().count(kit::widget_kind::LIST_ROW) == 0);
            CHECK_FALSE(strip_popup_open());
            for (const kit::record_item &item : record().items()) {
                CHECK(record().text_of(item).find("Persist") == std::string_view::npos);
            }
            usize tools = 0;
            for (const kit::record_item &item : record().items()) {
                if (record().key_of(item).starts_with("tool.")) {
                    ++tools;
                    const auto found = std::find(
                      toolbar_panel::TOOL_KEYS.begin(), toolbar_panel::TOOL_KEYS.end(), record().key_of(item)
                    );
                    CHECK(found != toolbar_panel::TOOL_KEYS.end());
                }
            }
            CHECK(tools == 4);
            for (const std::string_view key : toolbar_panel::TOOL_KEYS) {
                CAPTURE(key);
                CHECK(recorded(key).kind == kit::widget_kind::TOGGLE);
            }
        };
        // Edit mode before any play: no pins.
        check_absent("edit", 0);
        // Playing and paused without pins, then with two (a value pin and an entity pin).
        (void) editor.ok("play.start");
        check_absent("playing", 0);
        (void) editor.ok("play.pause");
        check_absent("paused", 0);
        pin_value(editor, args({{"entity", first}, {"path", "transform.position"}}));
        pin_value(editor, args({{"entity", second}}));
        check_absent("paused", 2);
        (void) editor.ok("play.resume");
        check_absent("playing", 2);
        // Edit mode after a session with two pins (play.stop applied them; no pin exists while editing).
        (void) editor.ok("play.stop");
        REQUIRE(editor.context().play().last_persist_report().applied == 2);
        check_absent("edit", 2);
    }

    TEST_CASE("toolbar_panel - the space toggle shows the globe in global space and the cube in local space, its "
      "tooltip naming the mode") {
        // editor UX round 2, item 2: an icon button, never lit, alone in its group; its icon is the space.
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        const auto hover_tip = [&](std::string_view tip) {
            scope.set_mouse(recorded(toolbar_panel::SPACE_KEY).bounds.centre(), false);
            for (i32 frame = 0; frame < 41; ++frame) {
                draw_strip(editor, toolbar, &gizmo, scope);
            }
            CHECK(find_text(kit::widget_kind::LABEL, tip) != nullptr);
            scope.set_mouse(math::vec2(800.0f, 400.0f), false);
            draw_strip(editor, toolbar, &gizmo, scope);
        };
        for (const gizmo_space space : {gizmo_space::WORLD, gizmo_space::LOCAL}) {
            const bool world = space == gizmo_space::WORLD;
            CAPTURE(world);
            gizmo.set_space(space);
            // The globe or the cube: with that icon unregistered, the strip asks for it by name (one WARN naming
            // it) and never for the other space's.
            const std::string_view icon = world ? "space.global" : "space.local";
            const std::string_view other = world ? "space.local" : "space.global";
            REQUIRE(uiKit.kit().icons().remove(icon));
            {
                const testing::log_capture logs;
                draw_strip(editor, toolbar, &gizmo, scope);
                CHECK(logs.contains(core::log_level::WARN, std::format("the icon '{}' is not registered", icon)));
                CHECK_FALSE(logs.contains(other));
            }
            const kit::record_item &toggle = recorded(toolbar_panel::SPACE_KEY);
            CHECK(toggle.kind == kit::widget_kind::ICON_BUTTON);
            CHECK(toggle.bounds.size() == math::vec2(28.0f, 26.0f));
            // Never lit: neither space is an "on" state.
            CHECK(toggle.fill == kit::colour_token::CLEAR);
            CHECK(record().text_of(toggle) == (world ? "Global space" : "Local space"));
            hover_tip(
              world ? "Global space: the gizmo follows the world axes (click for local)"
                    : "Local space: the gizmo follows the entity's axes (click for global)"
            );
        }
    }

    TEST_CASE("toolbar_panel - Snap is an icon with its step field, lit while on, tooltip Snap on/off") {
        // editor UX round 2, item 3: the magnet icon alone (no label), joined to the step field; the accent while
        // snapping is on.
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        const auto hover_tip = [&](std::string_view tip) {
            scope.set_mouse(recorded(toolbar_panel::SNAP_KEY).bounds.centre(), false);
            for (i32 frame = 0; frame < 41; ++frame) {
                draw_strip(editor, toolbar, &gizmo, scope);
            }
            CHECK(find_text(kit::widget_kind::LABEL, tip) != nullptr);
            scope.set_mouse(math::vec2(800.0f, 400.0f), false);
            draw_strip(editor, toolbar, &gizmo, scope);
        };
        const kit::token_set &tokens = uiKit.kit().tokens();
        // Icon-only: as wide as the magnet (16) with the button's padding on both sides, no label.
        const kit::button_props iconOnly = {
          .icon = "snap.magnet", .name = "Snap", .iconSize = kit::metric::ICON_LARGE,
        };
        const f32 width = kit::measure(iconOnly, uiKit.kit().metrics(), tokens).x;
        // The magnet, not the grid: with it unregistered the strip asks for it by name.
        REQUIRE(uiKit.kit().icons().remove("snap.magnet"));
        {
            const testing::log_capture logs;
            draw_strip(editor, toolbar, &gizmo, scope);
            CHECK(logs.contains(core::log_level::WARN, "the icon 'snap.magnet' is not registered"));
        }
        for (const bool on : {false, true}) {
            CAPTURE(on);
            gizmo.set_snap(on, gizmo.snap_translate(), gizmo.snap_rotate_degrees(), gizmo.snap_scale());
            draw_strip(editor, toolbar, &gizmo, scope);
            const kit::record_item &snap = recorded(toolbar_panel::SNAP_KEY);
            CHECK(snap.kind == kit::widget_kind::BUTTON);
            CHECK(record().text_of(snap) == "Snap");
            CHECK(snap.bounds.width() == doctest::Approx(width));
            CHECK(snap.fill == (on ? kit::colour_token::ACCENT_SOFT : kit::colour_token::CONTROL));
            CHECK(recorded(field_key(toolbar_panel::SNAP_STEP_KEY)).has(kit::item_state_flags::DISABLED) == !on);
            hover_tip(on ? "Snap on" : "Snap off");
        }
    }

    TEST_CASE("regression - phase5 images v12-2 Layout opens its menu, and a reset takes two deliberate clicks") {
        // The v12 images: Layout drew a chevron but never opened; one click ran editor.layout.reset, with no menu, no
        // confirmation and no undo, so a misclick discarded the user's arrangement. It opens the layouts menu now, and
        // Reset layout there resets.
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope{};
        // The keyboard as the editor has it, so Escape closes a menu.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        editor_test::ui_kit uiKit;
        counting_host host = {};
        editor.context().set_ui_host(&host);
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(record().text_of(recorded(toolbar_panel::LAYOUT_KEY)) == "Layout Default");
        CHECK(recorded(toolbar_panel::LAYOUT_KEY).kind == kit::widget_kind::DROPDOWN);
        CHECK(record().find(toolbar_panel::LAYOUT_RESET_ITEM) == nullptr);
        // Open while the last frame drew its rows (the strip's only popup).
        const auto menu_open = [] {
            const ImGuiContext &imgui = *ImGui::GetCurrentContext();
            const bool popup = imgui.OpenPopupStack.Size == 1 && imgui.OpenPopupStack[0].Window != nullptr &&
              imgui.OpenPopupStack[0].Window->ParentWindow == strip_window();
            return popup && record().find(toolbar_panel::LAYOUT_RESET_ITEM) != nullptr;
        };
        const auto open_menu = [&] {
            click(editor, toolbar, &gizmo, scope, toolbar_panel::LAYOUT_KEY);
            draw_strip(editor, toolbar, &gizmo, scope);
        };

        // One click opens the menu and resets nothing; the dropdown is drawn open (S2: the accent edge).
        editor.log().clear();
        open_menu();
        CHECK(host.resets == 0);
        CHECK_FALSE(editor.log().contains("editor.layout.reset"));
        REQUIRE(menu_open());
        CHECK(recorded(toolbar_panel::LAYOUT_KEY).line == kit::colour_token::FOCUS_RING);
        // Reset layout alone (the review, kit-2: a checked "Default" row did nothing when chosen and repeated the
        // dropdown's value): no other row, no separator.
        CHECK(record().count(kit::widget_kind::MENU_ITEM) == 1);
        CHECK(record().count(kit::widget_kind::SEPARATOR) == 0);
        CHECK(record().find("layout.current") == nullptr);
        const kit::record_item &reset = recorded(toolbar_panel::LAYOUT_RESET_ITEM);
        CHECK(reset.kind == kit::widget_kind::MENU_ITEM);
        CHECK(record().text_of(reset) == "Reset layout");
        CHECK_FALSE(reset.has(kit::item_state_flags::DISABLED));
        // Under the dropdown.
        CHECK(reset.bounds.min.y >= recorded(toolbar_panel::LAYOUT_KEY).bounds.max.y);
        {
            // Open, it is the kit's alone: zero canary and zero stock items in every built-in theme at 100 and 150 %.
            kit_test::kit_probe_scope probe;
            for (const std::string_view name : theme_names()) {
                editor.context().user_settings().activeTheme = std::string(name);
                editor.context().sync_themes();
                for (const f32 scale : {1.0f, 1.5f}) {
                    CAPTURE(name);
                    CAPTURE(scale);
                    uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                    draw_strip(editor, toolbar, &gizmo, scope);
                    probe.reset();
                    draw_strip(editor, toolbar, &gizmo, scope);
                    REQUIRE(menu_open());
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.kit_items() > 0);
                    CHECK(uiKit.kit().canary_warnings() == 0);
                }
            }
            editor.context().user_settings().activeTheme = "Midnight";
            editor.context().sync_themes();
            uiKit.kit().apply_theme(editor.context().themes().active(), 1.0f);
            draw_strip(editor, toolbar, &gizmo, scope);
        }

        // Escape closes it, and resets nothing.
        open_menu();
        REQUIRE(menu_open());
        kit_test::key(ImGuiKey_Escape, true);
        draw_strip(editor, toolbar, &gizmo, scope);
        kit_test::key(ImGuiKey_Escape, false);
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK_FALSE(menu_open());
        CHECK(host.resets == 0);

        // The second deliberate click, Reset layout, resets through the UI host, once, and closes the menu.
        open_menu();
        REQUIRE(menu_open());
        click(editor, toolbar, &gizmo, scope, toolbar_panel::LAYOUT_RESET_ITEM);
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(host.resets == 1);
        CHECK_FALSE(menu_open());
        CHECK(recorded(toolbar_panel::LAYOUT_KEY).line != kit::colour_token::FOCUS_RING);

        // Headless without a UI host, editor.layout.reset is not available: the dispatcher's failure is logged, and
        // nothing breaks.
        editor.context().set_ui_host(nullptr);
        editor.log().clear();
        open_menu();
        click(editor, toolbar, &gizmo, scope, toolbar_panel::LAYOUT_RESET_ITEM);
        CHECK(editor.log().contains("editor.layout.reset"));
        CHECK(host.resets == 1);
    }

    TEST_CASE("toolbar_panel - a control's tooltip shows once the pointer rests on it, also when it is disabled") {
        editor_test::headless_editor editor = {};
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        draw_strip(editor, toolbar, &gizmo, scope);
        // Stop is disabled while editing (nothing to stop): its tooltip still says what it does.
        constexpr std::string_view STOP_TIP = "Stop and return to the edited scene; pinned values are kept (Shift+F5)";
        const kit::rect stop = recorded(toolbar_panel::STOP_KEY).bounds;
        REQUIRE(recorded(toolbar_panel::STOP_KEY).has(kit::item_state_flags::DISABLED));
        scope.set_mouse(stop.centre(), false);
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(find_text(kit::widget_kind::LABEL, STOP_TIP) == nullptr);
        for (i32 frame = 0; frame < 40; ++frame) {
            draw_strip(editor, toolbar, &gizmo, scope);
        }
        CHECK(find_text(kit::widget_kind::LABEL, STOP_TIP) != nullptr);
        // Away from it, the tooltip goes.
        scope.set_mouse(math::vec2(800.0f, 400.0f), false);
        draw_strip(editor, toolbar, &gizmo, scope);
        CHECK(find_text(kit::widget_kind::LABEL, STOP_TIP) == nullptr);
        // Step's tooltip says what one click does now that no field sets a count (editor UX round 2, item 4: the
        // board's name, for playing and paused alike).
        scope.set_mouse(recorded(toolbar_panel::STEP_KEY).bounds.centre(), false);
        for (i32 frame = 0; frame < 41; ++frame) {
            draw_strip(editor, toolbar, &gizmo, scope);
        }
        CHECK(find_text(kit::widget_kind::LABEL, "Step one fixed update") != nullptr);
    }

    TEST_CASE("toolbar_panel - steady frames allocate nothing") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        (void) editor.ok("play.pause");
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        // With the Scene panel's gizmo, and without that panel (the toolbar's own disabled defaults).
        for (gizmo_controller *target : {&gizmo, static_cast<gizmo_controller *>(nullptr)}) {
            CAPTURE(target != nullptr);
            for (i32 frame = 0; frame < 4; ++frame) {
                draw_strip(editor, toolbar, target, scope);
            }
            CONJURE_CHECK_NO_ALLOCATIONS(draw_strip(editor, toolbar, target, scope));
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("toolbar_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Selected");
        toolbar_panel toolbar = {};
        gizmo_controller gizmo = {};
        imgui_frame_scope scope(math::vec2(1600.0f, 720.0f));
        editor_test::ui_kit uiKit;
        draw_strip(editor, toolbar, &gizmo, scope);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                // Each play state, with and without the Scene panel's gizmo (disabled controls included).
                for (const char *command : {"", "play.start", "play.pause"}) {
                    if (std::string_view(command).size() > 0) {
                        (void) editor.ok(command);
                    }
                    editor.context().selection().set(guids_of(guid));
                    for (gizmo_controller *target : {&gizmo, static_cast<gizmo_controller *>(nullptr)}) {
                        CAPTURE(name);
                        CAPTURE(scale);
                        CAPTURE(command);
                        draw_strip(editor, toolbar, target, scope);
                        probe.reset();
                        draw_strip(editor, toolbar, target, scope);
                        CHECK(kit_test::canary_vertices() == 0);
                        CHECK(probe.stock_items() == 0);
                        CHECK(probe.kit_items() > 0);
                        CHECK(uiKit.kit().canary_warnings() == 0);
                    }
                }
                (void) editor.ok("play.stop");
                CHECK(toolbar_panel::height() == doctest::Approx(scale == 1.0f ? 41.0f : 62.0f));
            }
        }
    }
}
