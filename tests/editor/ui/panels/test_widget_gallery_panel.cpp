#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/kit/catalogue.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/ui/editor_layer.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/widget_gallery_panel.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// widget_gallery_panel.h (docs/design/04b_editor_widget_kit.md 3.16.11, the owner checkpoints of phases 1 to 3): the
// Widget gallery shows every kit widget in every derived state with the kit alone (zero canary vertices, zero stock
// items, in every built-in theme at 100 and 150 %; its Disabled column's swatches dimmed with the rest), the data
// views, the sample inspector with its overlays and picture, switches the theme through editor.theme.set, and its
// fields edit its samples. Its sections are drawn from the widget catalogue (3.16.9): each shows the catalogued widgets
// it names, every one in exactly one section but the frames it is drawn in, with their summaries in its title's
// tooltip.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    // Tall and wide enough for the whole gallery at 150 %, so the sweeps draw every section.
    constexpr ImVec2 GALLERY_SIZE = ImVec2(1800.0f, 8400.0f);

    /// <summary>
    /// The gallery drawn on its own: a headless editor for its context, an ImGui frame scope, and a current kit
    /// context with the canary on and fixed text metrics (the test frame has no fonts, and a text without a size is
    /// neither drawn nor recorded).
    /// </summary>
    struct gallery_bench {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{math::vec2(GALLERY_SIZE.x + 100.0f, GALLERY_SIZE.y + 100.0f)};
        kit::fixed_text_metrics metrics{};
        kit::kit_context kit = {};
        widget_gallery_panel panel = {};
        kit::canary_report canary = {};

        gallery_bench() {
            kit.set_metrics(&metrics);
            kit.set_canary_enabled(true);
            kit.apply_theme(kit_test::builtin("Midnight"));
            panel.set_open(true);
            // As the editor's renderer sets it (imgui_renderer): the whole gallery in one window has more vertices
            // than 16-bit indices reach without it.
            ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        }

        void draw() {
            const kit::current_kit_scope current(kit);
            panel.update(editor.context());
            scope.begin_frame();
            kit.begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(GALLERY_SIZE, ImGuiCond_Always);
            panel.draw(editor.context());
            canary = kit.end_frame();
            scope.end_frame();
        }
    };

    /// <summary>
    /// The ImGui id of a widget the gallery draws in a state row's column: the section's key, the row's key, the
    /// column's index, the widget's key.
    /// </summary>
    [[nodiscard]] ImGuiID cell_id(
      std::string_view window,
      std::string_view section,
      std::string_view row,
      u64 column,
      const char *key
    ) {
        const ImGuiWindow *found = ImGui::FindWindowByName(std::string(window).c_str());
        REQUIRE(found != nullptr);
        ImGuiID seed = ImHashStr(section.data(), section.size(), found->ID);
        seed = ImHashStr(row.data(), row.size(), seed);
        seed = ImHashData(&column, sizeof(column), seed);
        return ImHashStr(key, 0, seed);
    }

    /// <summary>
    /// The last frame's first record item of a kind with this text; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *find_text(
      const kit::frame_record &record,
      kit::widget_kind kind,
      std::string_view text
    ) {
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind && record.text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The vertices of the last frame's draw lists in exactly this colour that lie inside 'area'.
    /// </summary>
    [[nodiscard]] usize vertices_in(const kit::rect &area, const theme_colour &colour) {
        const ImDrawData *data = ImGui::GetDrawData();
        REQUIRE(data != nullptr);
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawList *list : data->CmdLists) {
            for (const ImDrawVert &vertex : list->VtxBuffer) {
                if (vertex.col == packed && area.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                    ++count;
                }
            }
        }
        return count;
    }

    /// <summary>
    /// The last frame's record items of a kind, enabled or disabled.
    /// </summary>
    [[nodiscard]] std::vector<const kit::record_item *> items_of(
      const kit::frame_record &record,
      kit::widget_kind kind,
      bool disabled
    ) {
        std::vector<const kit::record_item *> found = {};
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind && item.has(kit::item_state_flags::DISABLED) == disabled) {
                found.push_back(&item);
            }
        }
        return found;
    }

    /// <summary>
    /// The pairs of the last frame's record items that share an ImGui id, as "kind 'key' and kind 'key'; " each; ""
    /// when every id is unique. 'identified' receives how many items have an id.
    /// </summary>
    [[nodiscard]] std::string shared_ids(const kit::frame_record &record, usize &identified) {
        std::vector<const kit::record_item *> items = {};
        for (const kit::record_item &item : record.items()) {
            if (item.id != 0) {
                items.push_back(&item);
            }
        }
        identified = items.size();
        const auto byId = [](const kit::record_item *left, const kit::record_item *right) {
            return left->id < right->id;
        };
        std::sort(items.begin(), items.end(), byId);
        std::string shared = {};
        for (usize index = 1; index < items.size(); ++index) {
            const kit::record_item &item = *items[index];
            const kit::record_item &previous = *items[index - 1];
            if (item.id == previous.id) {
                shared += std::format(
                  "{} '{}' and {} '{}'; ",
                  kit::to_string(previous.kind),
                  record.key_of(previous),
                  kit::to_string(item.kind),
                  record.key_of(item)
                );
            }
        }
        return shared;
    }

    /// <summary>
    /// How many of the last frame's labels hold 'part' in their text.
    /// </summary>
    [[nodiscard]] usize count_text_part(const kit::frame_record &record, std::string_view part) {
        usize count = 0;
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::LABEL && record.text_of(item).find(part) != std::string_view::npos) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// How a section shows a catalogued widget it names: RECORDED, by a record item of its kind under its key (any key
    /// when empty) or in the sample row of its title; HOVER, as a tooltip with a text holding 'row' while the pointer
    /// rests on the item of its kind and key; JOINED, a toolbar group, by the controls it joins.
    /// </summary>
    enum class drawn_as : u8 {
        RECORDED = 0,
        HOVER,
        JOINED
    };

    struct gallery_drawing {
        std::string_view widget = {};
        kit::widget_kind kind = kit::widget_kind::CUSTOM;
        std::string_view key = {};
        std::string_view row = {};
        drawn_as how = drawn_as::RECORDED;
    };

    /// <summary>
    /// Where the gallery draws each widget its sections name (the menus' and popups' widgets aside, which exist only
    /// while open: the popups' own case opens them). A text-edited field records its hidden label ("##<key>"). A
    /// property grid records nothing of its own and is shown by its sections, which exist only in a grid.
    /// </summary>
    constexpr std::array<gallery_drawing, 46> GALLERY_DRAWINGS = {{
        {"button", kit::widget_kind::BUTTON, "button"},
        {"icon_button", kit::widget_kind::ICON_BUTTON, "button"},
        {"toggle", kit::widget_kind::TOGGLE, "toggle"},
        {"pin_toggle", kit::widget_kind::PIN_TOGGLE, "pin"},
        {"checkbox", kit::widget_kind::CHECKBOX, "checkbox"},
        {"nav_row", kit::widget_kind::NAV_ROW, "page"},
        {"choice_card", kit::widget_kind::CHOICE_CARD, "card_chosen"},
        {"dropdown", kit::widget_kind::DROPDOWN, "dropdown"},
        {"text_field", kit::widget_kind::TEXT_FIELD, "##name"},
        {"search_field", kit::widget_kind::SEARCH_FIELD, "##search"},
        {"number_field", kit::widget_kind::NUMBER_FIELD, "##number"},
        {"vector_field", kit::widget_kind::VECTOR_FIELD, "position"},
        {"angle_field", kit::widget_kind::VECTOR_FIELD, "rotation"},
        {"enum_field", kit::widget_kind::DROPDOWN, "space"},
        {"reference_field", kit::widget_kind::TEXT_FIELD, "##target"},
        {"colour_swatch", kit::widget_kind::COLOUR_SWATCH, "colour"},
        {"colour_field", kit::widget_kind::VECTOR_FIELD, "tint"},
        {"asset_slot", kit::widget_kind::ASSET_SLOT, "texture"},
        {"path_field", kit::widget_kind::TEXT_FIELD, "##path"},
        {"label", kit::widget_kind::LABEL, "", "Type roles"},
        {"badge", kit::widget_kind::BADGE, "", "Badges"},
        {"dot", kit::widget_kind::DOT, "", "Dots"},
        {"segmented", kit::widget_kind::SEGMENTED, "tools"},
        {"separator", kit::widget_kind::SEPARATOR, "", "Separators"},
        {"progress", kit::widget_kind::PROGRESS, "", "Progress"},
        {"toolbar_strip", kit::widget_kind::CONTAINER, "toolbar"},
        // editor UX round 2, item 4: the toolbar's play group leads with the Play/Pause toggle.
        {"toolbar_group", kit::widget_kind::TOGGLE, "play", "", drawn_as::JOINED},
        {"status_strip", kit::widget_kind::CONTAINER, "status"},
        {"tree_view", kit::widget_kind::CONTAINER, "tree"},
        {"table_view", kit::widget_kind::CONTAINER, "pins"},
        {"table_row", kit::widget_kind::TABLE_ROW, ""},
        {"list_view", kit::widget_kind::CONTAINER, "log"},
        {"grid_view", kit::widget_kind::CONTAINER, "assets"},
        {"empty_state", kit::widget_kind::EMPTY_STATE, "empty"},
        {"sparkline", kit::widget_kind::SPARKLINE, "frames"},
        {"show_tooltip", kit::widget_kind::SPARKLINE, "frames", " ms", drawn_as::HOVER},
        {"colour_picker", kit::widget_kind::COLOUR_PICKER, "picked"},
        {"gradient_stops", kit::widget_kind::GRADIENT, "gradient"},
        {"property_grid", kit::widget_kind::SECTION, "transform"},
        {"property_section", kit::widget_kind::SECTION, "sprite"},
        {"property_row", kit::widget_kind::PROPERTY_ROW, "position"},
        {"property_group", kit::widget_kind::PROPERTY_GROUP, "material"},
        {"tooltip", kit::widget_kind::BUTTON, "reveal", "Opens Sprite, scrolls to its Colour row", drawn_as::HOVER},
        {"banner", kit::widget_kind::OVERLAY, "prefab"},
        {"picture", kit::widget_kind::PICTURE, "scene"},
        {"overlay_card", kit::widget_kind::OVERLAY, "stats"},
    }};

    /// <summary>
    /// The last frame's first record item of a kind with this key; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *find_key(
      const kit::frame_record &record,
      kit::widget_kind kind,
      std::string_view key
    ) {
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind && record.key_of(item) == key) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The last frame's record items of a kind, in submission order.
    /// </summary>
    [[nodiscard]] std::vector<const kit::record_item *> every_item(
      const kit::frame_record &record,
      kit::widget_kind kind
    ) {
        std::vector<const kit::record_item *> found = {};
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind) {
                found.push_back(&item);
            }
        }
        return found;
    }

    /// <summary>
    /// The last frame's first record item of a kind whose text starts with 'start'; nullptr when none.
    /// </summary>
    [[nodiscard]] const kit::record_item *find_start(
      const kit::frame_record &record,
      kit::widget_kind kind,
      std::string_view start
    ) {
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kind && record.text_of(item).starts_with(start)) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// A left click at 'at' over three frames (the pointer there, the button down, the button up), then the pointer
    /// moved off every widget, below the gallery's content, so what was clicked is drawn without its hover.
    /// </summary>
    void click_at(gallery_bench &bench, const math::vec2 &at) {
        bench.scope.set_mouse(at, false);
        bench.draw();
        bench.scope.set_mouse(at, true);
        bench.draw();
        bench.scope.set_mouse(at, false);
        bench.draw();
        bench.scope.set_mouse(math::vec2(5.0f, GALLERY_SIZE.y - 5.0f), false);
    }

    // The kinds the phase 3 samples draw: the data views, the property containers, the overlays and the picture.
    constexpr std::array<kit::widget_kind, 11> PHASE_3_KINDS = {
        kit::widget_kind::TREE_ROW, kit::widget_kind::TABLE_HEADER, kit::widget_kind::TABLE_ROW,
        kit::widget_kind::LOG_ROW, kit::widget_kind::HISTORY_ROW, kit::widget_kind::EMPTY_STATE,
        kit::widget_kind::SECTION, kit::widget_kind::PROPERTY_ROW, kit::widget_kind::PROPERTY_GROUP,
        kit::widget_kind::OVERLAY, kit::widget_kind::PICTURE,
    };

    // The kinds the phase 4 samples draw: the asset grid, progress bars, the sparkline, the pickers with their area and
    // strips, and the gradient stop editor with its handles.
    constexpr std::array<kit::widget_kind, 7> PHASE_4_KINDS = {
        kit::widget_kind::GRID_TILE, kit::widget_kind::PROGRESS, kit::widget_kind::SPARKLINE,
        kit::widget_kind::COLOUR_PICKER, kit::widget_kind::COLOUR_SLIDER, kit::widget_kind::GRADIENT,
        kit::widget_kind::GRADIENT_STOP,
    };

    /// <summary>
    /// True when the last frame drew a visible item of every kind of 'kinds'; the missing ones are named in 'missing'.
    /// </summary>
    [[nodiscard]] bool draws_kinds(
      const kit::frame_record &record,
      std::span<const kit::widget_kind> kinds,
      std::string &missing
    ) {
        missing.clear();
        for (const kit::widget_kind kind : kinds) {
            bool shown = false;
            for (const kit::record_item &item : record.items()) {
                shown = shown || (item.kind == kind && item.has(kit::item_state_flags::VISIBLE));
            }
            if (!shown) {
                missing += std::string(kit::to_string(kind)) + " ";
            }
        }
        return missing.empty();
    }

    void draw_frame(editor_test::headless_editor &editor, editor_layer &layer, imgui_frame_scope &scope) {
        scope.begin_frame();
        layer.on_update(editor.context().engine_context());
        layer.on_imgui(editor.context().engine_context());
        scope.end_frame();
        layer.on_frame_end(editor.context().engine_context());
    }
}

TEST_SUITE("editor/ui/panels/widget_gallery_panel") {
    TEST_CASE("widget_gallery_panel - constructs closed, titled Widget gallery, the Window menu lists it closed") {
        const widget_gallery_panel panel = {};
        CHECK(panel.title() == "Widget gallery");
        CHECK_FALSE(panel.is_open());
        CHECK(panel.message().empty());
        CHECK(widget_gallery_panel::STATES.size() == 5);
        CHECK(widget_gallery_panel::STATES.front() == "Rest");
        CHECK(widget_gallery_panel::STATES.back() == "Disabled");

        editor_test::headless_editor editor = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(editor.context());
        const panel_descriptor *descriptor = workspace.panels().find(widget_gallery_panel::REGISTRY_NAME);
        REQUIRE(descriptor != nullptr);
        CHECK(descriptor->title == "Widget gallery");
        CHECK_FALSE(descriptor->openByDefault);
        CHECK(workspace.find_panel(widget_gallery_panel::REGISTRY_NAME) == nullptr);
        REQUIRE(workspace.open_panel(widget_gallery_panel::REGISTRY_NAME));
        const editor_panel *opened = workspace.find_panel(widget_gallery_panel::REGISTRY_NAME);
        REQUIRE(opened != nullptr);
        CHECK(opened->window_name() == "Widget gallery###widget_gallery");
    }

    TEST_CASE("widget_gallery_panel - draws every kind of kit widget, each state row in its five states") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        for (const kit::widget_kind kind : {
          kit::widget_kind::BUTTON, kit::widget_kind::ICON_BUTTON, kit::widget_kind::TOGGLE,
          kit::widget_kind::SEGMENTED, kit::widget_kind::CHECKBOX, kit::widget_kind::PIN_TOGGLE,
          kit::widget_kind::BADGE, kit::widget_kind::DOT, kit::widget_kind::LABEL, kit::widget_kind::SEPARATOR,
          kit::widget_kind::DROPDOWN, kit::widget_kind::TEXT_FIELD, kit::widget_kind::SEARCH_FIELD,
          kit::widget_kind::NUMBER_FIELD, kit::widget_kind::VECTOR_FIELD, kit::widget_kind::COLOUR_SWATCH,
          kit::widget_kind::ASSET_SLOT, kit::widget_kind::CONTAINER,
        }) {
            CAPTURE(kit::to_string(kind));
            CHECK(record.count(kind) > 0);
        }
        std::string missing = {};
        CHECK_MESSAGE(draws_kinds(record, PHASE_3_KINDS, missing), missing);
        CHECK_MESSAGE(draws_kinds(record, PHASE_4_KINDS, missing), missing);
        std::vector<const kit::record_item *> red = {};
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::BUTTON && record.text_of(item) == "Permanently Delete") {
                red.push_back(&item);
            }
        }
        REQUIRE(red.size() == 5);
        CHECK(red[0]->fill == kit::colour_token::ERROR_SOFT);
        CHECK(red[1]->fill == kit::colour_token::ERROR_HOVERED);
        CHECK(red[2]->fill == kit::colour_token::ERROR_HELD);
        CHECK(red[3]->fill == kit::colour_token::ERROR_SOFT);
        CHECK(red[4]->has(kit::item_state_flags::DISABLED));
        CHECK(red[4]->text == kit::colour_token::DISABLED_TEXT);
        // The framed value button's row: rest, hovered, held, focused (the rest fill and a ring), disabled.
        std::vector<const kit::record_item *> pivots = {};
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::BUTTON && record.text_of(item) == "Pivot Local") {
                pivots.push_back(&item);
            }
        }
        // The five state cells alone.
        // editor UX round 2, item 2: the toolbar specimen's Pivot button became the space toggle (an icon button), so
        // only the Buttons section's Framed row reads "Pivot Local".
        REQUIRE(pivots.size() == 5);
        CHECK(pivots[0]->fill == kit::colour_token::CONTROL);
        CHECK(pivots[1]->fill == kit::colour_token::CONTROL_HOVERED);
        CHECK(pivots[2]->fill == kit::colour_token::CONTROL_HELD);
        CHECK(pivots[3]->fill == kit::colour_token::CONTROL);
        CHECK(pivots[4]->has(kit::item_state_flags::DISABLED));
        CHECK(pivots[4]->text == kit::colour_token::DISABLED_TEXT);
        // Every built-in icon is shown, check.tick, the one glyph the mockup does not draw, among them.
        CHECK(record.find("check.tick") != nullptr);
        for (const std::string_view name : kit::builtin_icon_names()) {
            CAPTURE(name);
            CHECK(record.find(name) != nullptr);
        }
    }

    TEST_CASE("widget_gallery_panel - the Disabled column's colour swatch and asset thumbnail dim in "
      "every built-in theme") {
        // The owner checkpoint showed them at full strength beside the dimmed rest of the column (3.16.12): now the
        // sample is moved DISABLED_SWATCH_MIX towards panel, inside the disabled edge.
        constexpr theme_colour COLOUR = {0xff, 0xe2, 0xb8, 0xff};         // the gallery's colour sample
        constexpr theme_colour THUMBNAIL = {0xd6, 0xdb, 0xe3, 0xff};      // its asset slot's preview
        gallery_bench bench;
        bench.draw();
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            bench.kit.apply_theme(kit_test::builtin(name));
            bench.draw();
            bench.draw();
            const kit::frame_record &record = bench.kit.record();
            const theme_colour panel = bench.kit.tokens().colour(kit::colour_token::PANEL);
            for (const auto &[kind, sample] : {
              std::pair{kit::widget_kind::COLOUR_SWATCH, COLOUR}, std::pair{kit::widget_kind::ASSET_SLOT, THUMBNAIL},
            }) {
                CAPTURE(kit::to_string(kind));
                const theme_colour dimmed = mix_theme_colours(sample, panel, kit::DISABLED_SWATCH_MIX);
                // The live cells (the Fields section's other four states, the Field marks section's swatches and the
                // sample inspector's) show the sample itself; a mixed swatch is a sunken box with the mixed mark.
                std::vector<const kit::record_item *> live = items_of(record, kind, false);
                const std::vector<const kit::record_item *> disabled = items_of(record, kind, true);
                // The gradient editor's swatch shows its selected stop's colour, no sample.
                const kit::record_item *gradient = record.find("gradient");
                REQUIRE(gradient != nullptr);
                std::erase_if(live, [&](const kit::record_item *item) {
                    return gradient->bounds.contains(item->bounds.centre());
                });
                REQUIRE(live.size() >= 4);
                // The Fields section's Disabled column: the swatch over a theme colour and the one over floats.
                REQUIRE(disabled.size() == 2);
                for (const kit::record_item *item : live) {
                    if (item->fill == kit::colour_token::SUNKEN) {
                        continue;
                    }
                    CHECK(vertices_in(item->bounds, sample) > 0);
                    CHECK(vertices_in(item->bounds, dimmed) == 0);
                }
                for (const kit::record_item *item : disabled) {
                    CHECK(vertices_in(item->bounds, sample) == 0);
                    CHECK(vertices_in(item->bounds, dimmed) > 0);
                    CHECK(item->line == kit::colour_token::DISABLED_LINE);
                }
            }
        }
    }

    TEST_CASE("widget_gallery_panel - #487 preview samples have one Clear across assigned, empty, and locked") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const auto &record = bench.kit.record();
        usize previews = 0;
        usize locked = 0;
        usize clear = 0;
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::ASSET_SLOT && item.bounds.height() == 44.0f) {
                ++previews;
                if (item.line == kit::colour_token::DISABLED_LINE) {
                    ++locked;
                }
            }
            if (item.kind == kit::widget_kind::ICON_BUTTON && record.text_of(item) == "Clear") {
                ++clear;
            }
        }
        CHECK(previews == 3);
        CHECK(locked == 1);
        CHECK(clear == 1);
    }

    TEST_CASE("widget_gallery_panel - the toolbar and status strip previews follow the editor's bars") {
        // The owner's rulings of 2026-11-18: no state text beside the lit play group, no Undo, Redo or separator
        // before Layout. Editor UX round 2: the transform tools are Select, Move, Rotate and Scale (item 1), the space
        // is an icon button in its own group (item 2), Snap is an icon button joined to its step (item 3), the play
        // group is the Play/Pause toggle, Stop and Step (item 4), no Persist pill (item 5); the status strip leads
        // with the AI port and its dot, with no AI state, scene or pins text (item 17).
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *strip = record.find("toolbar");
        const kit::record_item *space = find_key(record, kit::widget_kind::ICON_BUTTON, "space");
        const kit::record_item *snap = find_key(record, kit::widget_kind::BUTTON, "snap");
        const kit::record_item *snapStep = record.find("##snap_step");
        const kit::record_item *play = find_key(record, kit::widget_kind::TOGGLE, "play");
        const kit::record_item *stop = find_key(record, kit::widget_kind::ICON_BUTTON, "stop");
        const kit::record_item *stepButton = find_key(record, kit::widget_kind::ICON_BUTTON, "step");
        const kit::record_item *layout = record.find("layout");
        REQUIRE(strip != nullptr);
        REQUIRE(space != nullptr);
        REQUIRE(snap != nullptr);
        REQUIRE(snapStep != nullptr);
        REQUIRE(play != nullptr);
        REQUIRE(stop != nullptr);
        REQUIRE(stepButton != nullptr);
        REQUIRE(layout != nullptr);
        CHECK(record.find("undo") == nullptr);
        CHECK(record.find("redo") == nullptr);
        CHECK(find_text(record, kit::widget_kind::LABEL, "Playing") == nullptr);
        CHECK(find_text(record, kit::widget_kind::LABEL, "Playing, paused") == nullptr);
        usize labels = 0;
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::SEPARATOR) {
                CHECK_FALSE(strip->bounds.contains(item.bounds.centre()));
            }
            labels += item.kind == kit::widget_kind::LABEL && strip->bounds.contains(item.bounds.centre()) ? 1u : 0u;
        }
        CHECK(labels == 0);

        // Item 1: four tool toggles in the strip, Move on; no Rect tool there (its icon stays in the icon grid).
        constexpr std::array<std::string_view, 4> TOOLS = {"tool.select", "tool.move", "tool.rotate", "tool.scale"};
        const kit::record_item *last = nullptr;
        for (const std::string_view key : TOOLS) {
            CAPTURE(key);
            const kit::record_item *tool = find_key(record, kit::widget_kind::TOGGLE, key);
            REQUIRE(tool != nullptr);
            CHECK(strip->bounds.contains(tool->bounds.centre()));
            CHECK((tool->fill == kit::colour_token::ACCENT_SOFT) == (key == "tool.move"));
            if (last != nullptr) {
                CHECK(tool->bounds.min.x > last->bounds.max.x);
            }
            last = tool;
        }
        CHECK(find_key(record, kit::widget_kind::TOGGLE, "tool.rect") == nullptr);
        CHECK(find_key(record, kit::widget_kind::ICON_BUTTON, "tool.rect") != nullptr);
        // Item 2: the space toggle after the tools, in its own group, named by its space; no Pivot button.
        CHECK(record.find("pivot") == nullptr);
        CHECK(record.text_of(*space) == "Global space");
        CHECK(space->bounds.min.x > last->bounds.max.x);
        CHECK(space->fill != kit::colour_token::ACCENT_SOFT);
        // Item 3: Snap after the space toggle, named and no wider than its icon's square, lit while on, its step field
        // joined to it by one shared edge.
        CHECK(record.text_of(*snap) == "Snap");
        CHECK(snap->bounds.min.x > space->bounds.max.x);
        CHECK(snap->bounds.width() == doctest::Approx(10.0f + 16.0f + 10.0f));      // its icon and padding, no label
        CHECK(snap->fill == kit::colour_token::ACCENT_SOFT);
        CHECK(snapStep->bounds.min.x == doctest::Approx(snap->bounds.max.x - 1.0f));
        CHECK(record.text_of(*snapStep) == "0.5");
        // Item 4: Play/Pause (shown paused: lit), then Stop, then Step, joined; no separate Pause toggle.
        CHECK(find_key(record, kit::widget_kind::TOGGLE, "pause") == nullptr);
        CHECK(play->fill == kit::colour_token::PLAY_SOFT);
        CHECK(stop->bounds.min.x > play->bounds.max.x);
        CHECK(stepButton->bounds.min.x > stop->bounds.max.x);
        // Item 5: no Persist pill; the play group is the only cluster between the two spacers, centred, and Layout
        // ends the strip.
        CHECK(record.find("persist") == nullptr);
        const f32 before = play->bounds.min.x - snapStep->bounds.max.x;
        const f32 after = layout->bounds.min.x - stepButton->bounds.max.x;
        CHECK(std::abs(before - after) <= 1.0f);
        CHECK(layout->bounds.max.x == doctest::Approx(strip->bounds.max.x - 10.0f));

        // Item 17: the AI port leads, at the strip's padding, with its dot; the build and the frame rate trail.
        const kit::record_item *status = record.find("status");
        const kit::record_item *port = find_text(record, kit::widget_kind::LABEL, "AI port 47820, 1 client");
        const kit::record_item *build = find_start(record, kit::widget_kind::LABEL, "Development");
        REQUIRE(status != nullptr);
        REQUIRE(port != nullptr);
        REQUIRE(build != nullptr);
        CHECK(status->bounds.contains(port->bounds.centre()));
        CHECK(port->bounds.max.x < status->bounds.centre().x);
        CHECK(build->bounds.min.x > status->bounds.centre().x);
        // The online dot between the strip's padding and the port's text, and nowhere after it.
        const theme_colour online = bench.kit.tokens().colour(kit::colour_token::ONLINE);
        const kit::rect lead{
          math::vec2(status->bounds.min.x + 10.0f - 0.5f, status->bounds.min.y),
          math::vec2(port->bounds.min.x, status->bounds.max.y),
        };
        CHECK(port->bounds.min.x > status->bounds.min.x + 10.0f);
        CHECK(vertices_in(lead, online) > 0);
        const kit::rect rest{math::vec2(port->bounds.min.x, status->bounds.min.y), status->bounds.max};
        CHECK(vertices_in(rest, online) == 0);
        for (const std::string_view gone : {"Connected", "Ready", "grid_sweeper.scene, unsaved changes"}) {
            CAPTURE(gone);
            CHECK(find_text(record, kit::widget_kind::LABEL, gone) == nullptr);
        }
        CHECK(find_start(record, kit::widget_kind::LABEL, "4 changes persist") == nullptr);

        // Item 2: a click on the space toggle switches it to the local space, its name following.
        ImGui::ActivateItemByID(space->id);
        bench.draw();
        bench.draw();
        const kit::record_item *local = find_key(record, kit::widget_kind::ICON_BUTTON, "space");
        REQUIRE(local != nullptr);
        CHECK(record.text_of(*local) == "Local space");
        // Item 3: a click on Snap turns snapping off: the button unlit, its step field disabled.
        const kit::record_item *snapOn = find_key(record, kit::widget_kind::BUTTON, "snap");
        REQUIRE(snapOn != nullptr);
        ImGui::ActivateItemByID(snapOn->id);
        bench.draw();
        bench.draw();
        const kit::record_item *snapOff = find_key(record, kit::widget_kind::BUTTON, "snap");
        const kit::record_item *stepOff = record.find("##snap_step");
        REQUIRE(snapOff != nullptr);
        REQUIRE(stepOff != nullptr);
        CHECK(snapOff->fill != kit::colour_token::ACCENT_SOFT);
        CHECK(stepOff->has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("widget_gallery_panel - the view-options strip shows the Scene view's icon controls, no text") {
        // Editor UX round 2, item 7: 2D and Orthographic toggles, the Shading button with its chevron, then Grid,
        // Bounds, Physics, Gizmos and Info toggles, a separator and Focus, all at the SMALL size, named in tooltips.
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *strip = record.find("view_options");
        REQUIRE(strip != nullptr);
        const auto in_strip = [&](kit::widget_kind kind, std::string_view key) {
            for (const kit::record_item &item : record.items()) {
                if (item.kind == kind && record.key_of(item) == key && strip->bounds.contains(item.bounds.centre())) {
                    return &item;
                }
            }
            return static_cast<const kit::record_item *>(nullptr);
        };
        constexpr std::array<std::pair<std::string_view, std::string_view>, 7> TOGGLES = {{
            {"2d", "3D"}, {"orthographic", "Orthographic"}, {"grid", "Grid"}, {"bounds", "Bounds"},
            {"physics", "Physics"}, {"gizmos", "Gizmos"}, {"info", "Info"},
        }};
        f32 previous = strip->bounds.min.x;
        for (const auto &[key, name] : TOGGLES) {
            CAPTURE(key);
            const kit::record_item *toggle = in_strip(kit::widget_kind::TOGGLE, key);
            REQUIRE(toggle != nullptr);
            CHECK(record.text_of(*toggle) == name);
            CHECK(toggle->bounds.height() == doctest::Approx(24.0f));
            CHECK(toggle->bounds.min.x > previous);
            previous = toggle->bounds.max.x;
            CHECK((toggle->fill == kit::colour_token::ACCENT_SOFT) == (key == "grid" || key == "gizmos"));
            if (key == "orthographic") {
                const kit::record_item *shaded = in_strip(kit::widget_kind::BUTTON, "shaded");
                REQUIRE(shaded != nullptr);
                CHECK(record.text_of(*shaded) == "Shading: Lit");
                CHECK(shaded->bounds.min.x > toggle->bounds.max.x);
                // Item 7: the Shading button has its dropdown chevron, the room beside its icon.
                const kit::kit_context &kit = bench.kit;
                kit::button_props button = {
                  .icon = "view.shading",
                  .name = "Shading: Lit",
                  .height = kit::control_height::SMALL,
                  .dropdown = true,
                };
                CHECK(shaded->bounds.width() == doctest::Approx(kit::measure(button, kit.metrics(), kit.tokens()).x));
                button.dropdown = false;
                CHECK(shaded->bounds.width() > kit::measure(button, kit.metrics(), kit.tokens()).x);
                previous = shaded->bounds.max.x;
            }
        }
        const kit::record_item *focus = in_strip(kit::widget_kind::ICON_BUTTON, "focus");
        REQUIRE(focus != nullptr);
        CHECK(record.text_of(*focus) == "Focus (F)");
        CHECK(focus->bounds.min.x > previous);
        // Item 7: a separator between Info and Focus.
        bool separated = false;
        for (const kit::record_item &item : record.items()) {
            separated = separated || (item.kind == kit::widget_kind::SEPARATOR &&
                                      strip->bounds.contains(item.bounds.centre()) &&
                                      item.bounds.min.x >= previous && item.bounds.max.x <= focus->bounds.min.x);
        }
        CHECK(separated);
        // No checkbox and no text in the strip.
        for (const kit::record_item &item : record.items()) {
            if (!strip->bounds.contains(item.bounds.centre())) {
                continue;
            }
            CAPTURE(record.key_of(item));
            CHECK(item.kind != kit::widget_kind::CHECKBOX);
            CHECK(item.kind != kit::widget_kind::LABEL);
        }
    }

    TEST_CASE("widget_gallery_panel - zero canary vertices and zero stock items in every built-in theme, at 100 and "
      "150 % [kit_conformance]") {
        gallery_bench bench;
        bench.draw();
        kit_test::kit_probe_scope probe;
        for (const f32 scale : {1.0f, 1.5f}) {
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                CAPTURE(name);
                CAPTURE(scale);
                bench.kit.apply_theme(kit_test::builtin(name), scale);
                bench.draw();
                probe.reset();
                bench.draw();
                CHECK(bench.canary.vertices == 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 100);
                // The sweep reaches the phase 3 and phase 4 samples at both scales: each kind drawn and visible.
                std::string missing = {};
                CHECK_MESSAGE(draws_kinds(bench.kit.record(), PHASE_3_KINDS, missing), missing);
                CHECK_MESSAGE(draws_kinds(bench.kit.record(), PHASE_4_KINDS, missing), missing);
            }
        }
        CHECK(bench.kit.canary_warnings() == 0);
    }

    TEST_CASE("widget_gallery_panel - its menu, lists and dialog open from their buttons, with the kit alone") {
        gallery_bench bench;
        // Escape closes them, as the engine's ImGui layer sets it up.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bench.draw();
        bench.draw();
        const auto press = [&](u64 column, const char *key) {
            ImGui::ActivateItemByID(cell_id("Widget gallery", "popups", "openers", column, key));
            // The press opens the popup, which sizes itself hidden for a frame.
            bench.draw();
            bench.draw();
            bench.draw();
            REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        };
        const auto close = [&] {
            kit_test::key(ImGuiKey_Escape, true);
            bench.draw();
            kit_test::key(ImGuiKey_Escape, false);
            bench.draw();
            REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        };
        // Each popup open: zero canary vertices and stock items in every theme and scale, and no id shared with the
        // gallery's own widgets or another popup's rows.
        const auto sweep = [&] {
            kit_test::kit_probe_scope probe;
            for (const f32 scale : {1.0f, 1.5f}) {
                for (const std::string_view name : kit_test::builtin_theme_names()) {
                    CAPTURE(name);
                    CAPTURE(scale);
                    bench.kit.apply_theme(kit_test::builtin(name), scale);
                    bench.draw();
                    probe.reset();
                    bench.draw();
                    CHECK(bench.canary.vertices == 0);
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.kit_items() > 0);
                }
            }
            bench.kit.apply_theme(kit_test::builtin("Midnight"));
            bench.draw();
            usize identified = 0;
            const std::string shared = shared_ids(bench.kit.record(), identified);
            CHECK(identified > 300);
            CHECK_MESSAGE(shared.empty(), shared);
        };

        // The menu: a row in every state a menu row has, the separator and a submenu.
        press(0, "menu_open");
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *dropdown = record.find("menu_open");
        REQUIRE(dropdown != nullptr);
        CHECK(dropdown->line == kit::colour_token::FOCUS_RING);
        const auto row = [&](std::string_view key) -> const kit::record_item & {
            const kit::record_item *found = record.find(key);
            REQUIRE(found != nullptr);
            return *found;
        };
        CHECK(row("menu_rest").fill == kit::colour_token::CLEAR);
        CHECK(row("menu_hovered").fill == kit::colour_token::GHOST_HOVERED);
        CHECK(row("menu_held").fill == kit::colour_token::GHOST_HELD);
        // A focused row takes the hovered fill (3.16.12).
        CHECK(row("menu_focused").fill == kit::colour_token::GHOST_HOVERED);
        CHECK(row("menu_disabled").has(kit::item_state_flags::DISABLED));
        CHECK(row("menu_disabled").text == kit::colour_token::DISABLED_TEXT);
        CHECK(row("menu_error").text == kit::colour_token::ERR);
        CHECK(record.text_of(row("menu_checked")) == "Checked");
        CHECK(record.text_of(row("menu_icon")) == "With an icon");
        CHECK(record.text_of(row("menu_submenu")) == "Submenu");
        CHECK(row("menu_rest").kind == kit::widget_kind::MENU_ITEM);
        CHECK(row("menu_submenu").kind == kit::widget_kind::MENU);
        CHECK(record.count(kit::widget_kind::SEPARATOR) > 0);
        sweep();
        // Its submenu open beside it.
        ImGui::ActivateItemByID(row("menu_submenu").id);
        bench.draw();
        bench.draw();
        bench.draw();
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 2);
        CHECK(record.text_of(row("menu_first")) == "First");
        sweep();
        kit_test::key(ImGuiKey_Escape, true);
        bench.draw();
        kit_test::key(ImGuiKey_Escape, false);
        bench.draw();
        close();

        // The pinned list's rows, then the list without rows and its one line.
        press(1, "pins_open");
        // A row records its text and then its detail.
        const auto row_reading = [&](std::string_view start) {
            for (const kit::record_item &item : record.items()) {
                if (item.kind == kit::widget_kind::LIST_ROW && record.text_of(item).starts_with(start)) {
                    return std::string(record.text_of(item));
                }
            }
            return std::string();
        };
        CHECK(row_reading("Player > Transform > position").find("(1.00, 2.00, 0.00)") != std::string::npos);
        CHECK(row_reading("7f3c2a10 > Sprite > colour").find("destroyed in play") != std::string::npos);
        sweep();
        close();
        press(2, "empty_open");
        // editor UX round 2, item 14: a field is pinned with Alt+click, so the empty list names it (an unpinned row
        // shows no pin).
        constexpr std::string_view EMPTY = "No pins: Alt+click a field in the Inspector to pin it.";
        CHECK(find_text(record, kit::widget_kind::LABEL, EMPTY) != nullptr);
        sweep();
        close();

        // The dialog, which Escape cancels.
        press(3, "dialog_open");
        CHECK(find_text(record, kit::widget_kind::DIALOG, "Unsaved Changes") != nullptr);
        CHECK(find_text(record, kit::widget_kind::LABEL, "Save your changes to grid_sweeper?") != nullptr);
        CHECK(record.text_of(row("confirm")) == "Save");
        CHECK(record.text_of(row("alternative")) == "Don't Save");
        CHECK(record.text_of(row("cancel")) == "Cancel");
        sweep();
        close();

        // The enum field's list with a name disabled, as the Project Settings MSAA row on a GPU without 8x.
        ImGui::ActivateItemByID(cell_id("Widget gallery", "popups", "choices", 0, "msaa"));
        bench.draw();
        bench.draw();
        bench.draw();
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        for (const std::string_view name : {"Off", "2x", "4x", "8x"}) {
            CAPTURE(name);
            const kit::record_item *choice = find_text(record, kit::widget_kind::LIST_ROW, name);
            REQUIRE(choice != nullptr);
            CHECK(choice->has(kit::item_state_flags::DISABLED) == (name == "8x"));
            CHECK((choice->text == kit::colour_token::DISABLED_TEXT) == (name == "8x"));
        }
        sweep();
        close();

        // The context menu: a left click on its button opens nothing, a right click opens it at the pointer.
        const kit::record_item *opener = record.find("context_open");
        REQUIRE(opener != nullptr);
        const math::vec2 at = opener->bounds.centre();
        bench.scope.set_mouse(at, false);
        bench.draw();
        bench.scope.set_mouse(at, true);
        bench.draw();
        bench.scope.set_mouse(at, false);
        bench.draw();
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        const auto right_click = [&](const math::vec2 &point) {
            bench.scope.set_mouse(point, false);
            bench.draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            bench.draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            bench.draw();
            bench.draw();
        };
        // A right click beside it, on the section's background, opens nothing: the menu is the button's.
        right_click(math::vec2(GALLERY_SIZE.x - 10.0f, at.y));
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        right_click(at);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        for (const std::string_view key : {"context_close", "context_undock", "context_reset"}) {
            CAPTURE(key);
            CHECK(row(key).kind == kit::widget_kind::MENU_ITEM);
            CHECK_FALSE(row(key).has(kit::item_state_flags::DISABLED));
        }
        CHECK(row("context_others").has(kit::item_state_flags::DISABLED));
        // At the pointer: the menu's first row is right of and below it.
        CHECK(row("context_close").bounds.min.x > at.x);
        CHECK(row("context_close").bounds.min.y > at.y);
        sweep();
        close();
    }

    TEST_CASE("widget_gallery_panel - no two widgets of the window share an ImGui id") {
        // Keys hash in the current id stack, so the rows of two sections with one key ("play" in Buttons and in Icon
        // buttons, "number" in Fields and in Field marks) still need ids of their own: a shared id hovers, holds and
        // drags both cells at once, and ImGui draws its own id-conflict warning over the gallery.
        gallery_bench bench;
        bench.draw();
        bench.draw();
        usize identified = 0;
        const std::string shared = shared_ids(bench.kit.record(), identified);
        REQUIRE(identified > 300);
        CHECK_MESSAGE(shared.empty(), shared);
    }

    TEST_CASE("widget_gallery_panel - the pointer on a cell hovers one widget, without ImGui's id-conflict warning") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        // The Rest cells of Buttons > Play tone and of Fields > Number: rows whose keys other sections use too.
        const kit::record_item *button = find_text(bench.kit.record(), kit::widget_kind::BUTTON, "Playing");
        const kit::record_item *number = bench.kit.record().find("##number");
        REQUIRE(button != nullptr);
        REQUIRE(number != nullptr);
        kit_test::kit_probe_scope probe;
        for (const kit::record_item target : {*button, *number}) {
            CAPTURE(kit::to_string(target.kind));
            bench.scope.set_mouse(target.bounds.centre(), false);
            bench.draw();
            bench.draw();
            probe.reset();
            bench.draw();
            const ImGuiContext &imgui = *ImGui::GetCurrentContext();
            CHECK(imgui.HoveredId == target.id);
            // One item answered to the hovered id: ImGui counts every item with it, and draws its warning for two.
            CHECK(imgui.HoveredIdPreviousFrameItemCount == 1);
            CHECK(probe.stock_items() == 0);
            CHECK(kit_test::canary_vertices() == 0);
        }
    }

    TEST_CASE("widget_gallery_panel - the fields edit the gallery's samples") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const ImGuiID number = cell_id("Widget gallery", "fields", "number", 0, "##number");
        ImGui::ActivateItemByID(number);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        bench.draw();
        bench.draw();
        kit_test::type_text("2.5");
        bench.draw();
        kit_test::key(ImGuiKey_Enter, true);
        bench.draw();
        kit_test::key(ImGuiKey_Enter, false);
        bench.draw();
        // Every column shows the new value, and so do the marks section's five number fields (a mixed one records
        // the value it does not draw).
        usize shown = 0;
        for (const kit::record_item &item : bench.kit.record().items()) {
            if (item.kind == kit::widget_kind::NUMBER_FIELD && bench.kit.record().text_of(item) == "2.5") {
                ++shown;
            }
        }
        CHECK(shown == widget_gallery_panel::STATES.size() + 5);
    }

    TEST_CASE("widget_gallery_panel - the data views: the hierarchy's tree, the sorted Persist table, logs, history") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *tree = find_key(record, kit::widget_kind::CONTAINER, "tree");
        REQUIRE(tree != nullptr);
        // The tree: the mockup's hierarchy at the column's 262 px, depths, pins, a count, change dots, a dimmed row.
        CHECK(tree->bounds.width() == doctest::Approx(262.0f));
        const kit::record_item *root = find_start(record, kit::widget_kind::TREE_ROW, "grid_sweeper");
        const kit::record_item *camera = find_start(record, kit::widget_kind::TREE_ROW, "Camera");
        const kit::record_item *board = find_start(record, kit::widget_kind::TREE_ROW, "Board");
        const kit::record_item *selected = find_start(record, kit::widget_kind::TREE_ROW, "Cell (19)");
        const kit::record_item *dimmed = find_start(record, kit::widget_kind::TREE_ROW, "Lights");
        const kit::record_item *cellOne = find_start(record, kit::widget_kind::TREE_ROW, "Cell (1)");
        REQUIRE(root != nullptr);
        REQUIRE(camera != nullptr);
        REQUIRE(board != nullptr);
        REQUIRE(selected != nullptr);
        REQUIRE(dimmed != nullptr);
        REQUIRE(cellOne != nullptr);
        CHECK(root->role == kit::type_role::HEADING);
        // editor UX round 2, item 15: pinned rows show the pin in its own column, no "entity" or "2 pinned" badge,
        // so a row reads as its name (and its child count) alone.
        CHECK(record.text_of(*camera) == "Camera");
        CHECK(record.text_of(*board) == "Board 64");
        CHECK(record.text_of(*selected) == "Cell (19)");
        CHECK(selected->fill == kit::colour_token::ACCENT_SOFT);
        for (const kit::record_item *row : every_item(record, kit::widget_kind::TREE_ROW)) {
            CHECK(record.text_of(*row).find("pinned") == std::string_view::npos);
        }
        // The pin in the persist colour on the pinned row (Camera; Cell (19)'s is in the selected ink), none on a
        // row that is not pinned (Cell (1), Board).
        const theme_colour persist = bench.kit.tokens().colour(kit::colour_token::PERSIST);
        CHECK(vertices_in(camera->bounds, persist) > 0);
        CHECK(vertices_in(cellOne->bounds, persist) == 0);
        CHECK(vertices_in(board->bounds, persist) == 0);
        // Item 15b: the change dot on a row with a change no pin covers (Cell (1)), none on Camera, whose every change
        // is pinned.
        const theme_colour play = bench.kit.tokens().colour(kit::colour_token::PLAY);
        CHECK(vertices_in(cellOne->bounds, play) > 0);
        CHECK(vertices_in(camera->bounds, play) == 0);
        CHECK(dimmed->text == kit::colour_token::DIMMED_TEXT);
        // Cell (20) is being renamed: a text field over its row holds the name, and no row draws it.
        const kit::record_item *rename = find_text(record, kit::widget_kind::TEXT_FIELD, "Cell (20)");
        REQUIRE(rename != nullptr);
        CHECK(tree->bounds.contains(rename->bounds.centre()));
        CHECK(find_start(record, kit::widget_kind::TREE_ROW, "Cell (20)") == nullptr);
        // The drop line after Cell (1): 2 px of accent along its bottom, at its depth (the row's indent, 6 + 16 x 2).
        const theme_colour accent = bench.kit.tokens().colour(kit::colour_token::ACCENT);
        const kit::rect line{
          math::vec2(tree->bounds.min.x + 4.0f + 6.0f + 32.0f - 0.5f, cellOne->bounds.max.y - 1.5f),
          math::vec2(tree->bounds.max.x, cellOne->bounds.max.y + 1.5f),
        };
        CHECK(vertices_in(line, accent) > 0);
        const kit::rect beforeIndent{
          math::vec2(tree->bounds.min.x, cellOne->bounds.max.y - 1.5f),
          math::vec2(tree->bounds.min.x + 4.0f + 6.0f + 32.0f - 1.0f, cellOne->bounds.max.y + 1.5f),
        };
        CHECK(vertices_in(beforeIndent, accent) == 0);

        // The table: the Persist columns, sorted by entity from the start.
        for (const std::string_view header : {"Entity", "Value", "Edit, before to now"}) {
            CAPTURE(header);
            CHECK(find_text(record, kit::widget_kind::TABLE_HEADER, header) != nullptr);
        }
        std::vector<const kit::record_item *> rows = every_item(record, kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 4);
        CHECK(record.text_of(*rows[0]).starts_with("Camera whole entity"));
        CHECK(record.text_of(*rows[1]).starts_with("Cell (19) transform.position"));
        CHECK(record.text_of(*rows[2]).starts_with("Cell (19) sprite.colour"));
        CHECK(record.text_of(*rows[3]).starts_with("GameState script.mines"));
        // The first sample, Cell (19)'s position, is selected wherever the order puts it; the unpin button in its last
        // cell draws in the selected family's ink, the other rows' in the text colour.
        CHECK(rows[1]->fill == kit::colour_token::ACCENT_SOFT);
        CHECK(rows[0]->fill != kit::colour_token::ACCENT_SOFT);
        const theme_colour selectedInk = bench.kit.tokens().colour(kit::colour_token::ACCENT_TEXT);
        const theme_colour text = bench.kit.tokens().colour(kit::colour_token::BODY_TEXT);
        REQUIRE(selectedInk != text);
        const auto last_cell = [](const kit::record_item &row) {
            return kit::rect{math::vec2(row.bounds.max.x - 40.0f, row.bounds.min.y), row.bounds.max};
        };
        CHECK(vertices_in(last_cell(*rows[1]), selectedInk) > 0);
        CHECK(vertices_in(last_cell(*rows[1]), text) == 0);
        CHECK(vertices_in(last_cell(*rows[0]), text) > 0);

        // The log lines, one in every level, each message in its level's colour.
        const std::vector<const kit::record_item *> lines = every_item(record, kit::widget_kind::LOG_ROW);
        REQUIRE(lines.size() == 6);
        const std::array<kit::colour_token, 6> messages = {
            kit::colour_token::BODY_TEXT, kit::colour_token::MUTED, kit::colour_token::MUTED,
            kit::colour_token::PLAY_TEXT, kit::colour_token::ERR, kit::colour_token::ERR,
        };
        const std::array<std::string_view, 6> levels = {"INFO", "DEBUG", "TRACE", "WARN", "ERROR", "FATAL"};
        for (usize index = 0; index < lines.size(); ++index) {
            CAPTURE(index);
            CHECK(lines[index]->text == messages[index]);
            CHECK(record.text_of(*lines[index]).find(levels[index]) != std::string_view::npos);
        }
        // The history: the current entry selected, the undone ones after it dimmed.
        const std::vector<const kit::record_item *> entries = every_item(record, kit::widget_kind::HISTORY_ROW);
        REQUIRE(entries.size() == 5);
        CHECK(record.text_of(*entries[2]) == "Set Sprite > Colour inspector");
        CHECK(entries[2]->fill == kit::colour_token::ACCENT_SOFT);
        CHECK(entries[1]->text == kit::colour_token::BODY_TEXT);
        CHECK(entries[3]->text == kit::colour_token::DIMMED_TEXT);
        CHECK(entries[4]->text == kit::colour_token::DIMMED_TEXT);
        // The empty state, its line and action.
        const kit::record_item *empty = find_key(record, kit::widget_kind::EMPTY_STATE, "empty");
        REQUIRE(empty != nullptr);
        CHECK(record.text_of(*empty) == "No entities match the filter");
        CHECK(find_text(record, kit::widget_kind::BUTTON, "Clear filter") != nullptr);
    }

    TEST_CASE("widget_gallery_panel - the data views act on the gallery's samples: select, collapse, sort, undo") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const auto row_named = [&](std::string_view name) {
            const kit::record_item *found = find_start(record, kit::widget_kind::TREE_ROW, name);
            REQUIRE(found != nullptr);
            return *found;
        };
        // A click on Camera selects it, and Cell (19) is no longer selected.
        click_at(bench, row_named("Camera").bounds.centre());
        bench.draw();
        CHECK(row_named("Camera").fill == kit::colour_token::ACCENT_SOFT);
        CHECK(row_named("Cell (19)").fill != kit::colour_token::ACCENT_SOFT);
        // editor UX round 2, item 15: unselected, Cell (19)'s pin shows in the persist colour.
        const theme_colour persist = bench.kit.tokens().colour(kit::colour_token::PERSIST);
        CHECK(vertices_in(row_named("Cell (19)").bounds, persist) > 0);
        // A click on Board's chevron collapses it: its cells go, the rename and the drop line with them.
        const kit::rect board = row_named("Board").bounds;
        click_at(bench, math::vec2(board.min.x + 4.0f + 6.0f + 16.0f + 5.0f, board.centre().y));
        bench.draw();
        CHECK(every_item(record, kit::widget_kind::TREE_ROW).size() == 5);
        CHECK(find_start(record, kit::widget_kind::TREE_ROW, "Cell") == nullptr);
        CHECK(find_text(record, kit::widget_kind::TEXT_FIELD, "Cell (20)") == nullptr);
        // Open again.
        click_at(bench, math::vec2(board.min.x + 4.0f + 6.0f + 16.0f + 5.0f, board.centre().y));
        bench.draw();
        // Ten rows again, the renamed one among them (a TREE_ROW without its name).
        CHECK(every_item(record, kit::widget_kind::TREE_ROW).size() == 10);

        // A click on the Value header sorts by value, from the next frame.
        const kit::record_item *value = find_text(record, kit::widget_kind::TABLE_HEADER, "Value");
        REQUIRE(value != nullptr);
        click_at(bench, value->bounds.centre());
        bench.draw();
        std::vector<const kit::record_item *> rows = every_item(record, kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 4);
        CHECK(record.text_of(*rows[0]).starts_with("GameState script.mines"));
        CHECK(record.text_of(*rows[1]).starts_with("Cell (19) sprite.colour"));
        CHECK(record.text_of(*rows[2]).starts_with("Cell (19) transform.position"));
        CHECK(record.text_of(*rows[3]).starts_with("Camera whole entity"));
        // A row pressed is selected.
        click_at(bench, rows[3]->bounds.centre());
        bench.draw();
        rows = every_item(record, kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 4);
        CHECK(rows[3]->fill == kit::colour_token::ACCENT_SOFT);
        CHECK(rows[2]->fill != kit::colour_token::ACCENT_SOFT);

        // A history entry pressed becomes the current one; those after it are undone.
        std::vector<const kit::record_item *> entries = every_item(record, kit::widget_kind::HISTORY_ROW);
        REQUIRE(entries.size() == 5);
        click_at(bench, entries[0]->bounds.centre());
        bench.draw();
        entries = every_item(record, kit::widget_kind::HISTORY_ROW);
        REQUIRE(entries.size() == 5);
        CHECK(entries[0]->fill == kit::colour_token::ACCENT_SOFT);
        CHECK(entries[1]->text == kit::colour_token::DIMMED_TEXT);

        // The empty state's action clears the gallery's filter, which the Fields section's filter shows.
        const ImGuiID filter = cell_id("Widget gallery", "fields", "filter", 0, "##filter");
        ImGui::ActivateItemByID(filter);
        bench.draw();
        bench.draw();
        kit_test::type_text("cell");
        bench.draw();
        kit_test::key(ImGuiKey_Enter, true);
        bench.draw();
        kit_test::key(ImGuiKey_Enter, false);
        bench.draw();
        REQUIRE(find_text(record, kit::widget_kind::SEARCH_FIELD, "cell") != nullptr);
        const kit::record_item *action = find_text(record, kit::widget_kind::BUTTON, "Clear filter");
        REQUIRE(action != nullptr);
        click_at(bench, action->bounds.centre());
        bench.draw();
        CHECK(find_text(record, kit::widget_kind::SEARCH_FIELD, "cell") == nullptr);
    }

    TEST_CASE("widget_gallery_panel - the sample inspector: 340 px, an open and a collapsed section, every field") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *transform = find_key(record, kit::widget_kind::SECTION, "transform");
        const kit::record_item *sprite = find_key(record, kit::widget_kind::SECTION, "sprite");
        const kit::record_item *behaviour = find_key(record, kit::widget_kind::SECTION, "behaviour");
        REQUIRE(transform != nullptr);
        REQUIRE(sprite != nullptr);
        REQUIRE(behaviour != nullptr);
        // At the inspector's width, whatever the gallery's.
        CHECK(transform->bounds.width() == doctest::Approx(340.0f));
        CHECK(record.text_of(*behaviour) == "CellBehaviour");
        CHECK(find_text(record, kit::widget_kind::LABEL, "Game") != nullptr);
        // Transform and Sprite are open, CellBehaviour collapsed: none of its rows.
        for (const std::string_view key : {"position", "rotation", "scale", "texture", "colour", "size", "space",
               "emission", "flip", "tint", "layer", "uv", "material.target", "material.order"}) {
            CAPTURE(key);
            CHECK(find_key(record, kit::widget_kind::PROPERTY_ROW, key) != nullptr);
        }
        for (const std::string_view key : {"mine", "adjacent", "seed", "speed", "view"}) {
            CAPTURE(key);
            CHECK(find_key(record, kit::widget_kind::PROPERTY_ROW, key) == nullptr);
        }
        CHECK(find_key(record, kit::widget_kind::PROPERTY_GROUP, "material") != nullptr);
        CHECK(find_text(record, kit::widget_kind::LABEL, "Local to its parent, Board") != nullptr);
        // The row marks: the pins in their four states among the grid's rows, group and headers (named for them).
        const kit::rect column{transform->bounds.min, math::vec2(transform->bounds.max.x, GALLERY_SIZE.y)};
        usize pinned = 0;
        usize covered = 0;
        usize partial = 0;
        usize off = 0;
        usize rowsOff = 0;
        for (const kit::record_item *pin : every_item(record, kit::widget_kind::PIN_TOGGLE)) {
            if (!column.contains(pin->bounds.centre())) {
                continue;
            }
            const std::string_view name = record.text_of(*pin);
            pinned += name == "Persist Position" || name == "Persist Colour" || name == "Persist Target" ? 1u : 0u;
            covered += name == "Persisted with its entity" ? 1u : 0u;
            partial += name == "Persist the whole transform" || name == "Persist the whole material" ? 1u : 0u;
            off += name == "Persist the whole sprite" ? 1u : 0u;
            rowsOff += name == "Persist Rotation" || name == "Persist Texture" || name == "Persist Order" ? 1u : 0u;
        }
        CHECK(pinned == 3);
        CHECK(covered == 2);
        CHECK(partial == 2);
        // editor UX round 2, item 14: rows have no trailing pin slot; an unpinned row shows nothing in its status
        // column (Alt+click pins it), and the off pin shows on a section header alone.
        CHECK(off == 1);
        CHECK(rowsOff == 0);
        // Every field kind of the inspector lies in the grid's column.
        for (const kit::widget_kind kind : {
          kit::widget_kind::VECTOR_FIELD, kit::widget_kind::NUMBER_FIELD, kit::widget_kind::COLOUR_SWATCH,
          kit::widget_kind::ASSET_SLOT, kit::widget_kind::DROPDOWN, kit::widget_kind::TEXT_FIELD,
          kit::widget_kind::CHECKBOX,
        }) {
            CAPTURE(kit::to_string(kind));
            usize inside = 0;
            for (const kit::record_item *item : every_item(record, kind)) {
                inside += column.contains(item->bounds.centre()) ? 1u : 0u;
            }
            CHECK(inside > 0);
        }
        // The status column leading each row (11 px): the change dot in play beside a row play changed and nothing
        // pinned (Scale), the pin in persist beside a pinned one (Position, Colour), nothing beside Rotation.
        // editor UX round 2, item 14: a pinned row's status column shows its pin, not the change dot.
        const theme_colour play = bench.kit.tokens().colour(kit::colour_token::PLAY);
        const theme_colour persist = bench.kit.tokens().colour(kit::colour_token::PERSIST);
        const auto status_of = [&](std::string_view key) {
            const kit::record_item *row = find_key(record, kit::widget_kind::PROPERTY_ROW, key);
            REQUIRE(row != nullptr);
            return kit::rect{row->bounds.min, math::vec2(row->bounds.min.x + 12.0f, row->bounds.max.y)};
        };
        CHECK(vertices_in(status_of("scale"), play) > 0);
        CHECK(vertices_in(status_of("scale"), persist) == 0);
        for (const std::string_view key : {"position", "colour"}) {
            CAPTURE(key);
            CHECK(vertices_in(status_of(key), persist) > 0);
            CHECK(vertices_in(status_of(key), play) == 0);
        }
        CHECK(vertices_in(status_of("rotation"), play) == 0);
        CHECK(vertices_in(status_of("rotation"), persist) == 0);

        // The collapsed section opens on a click of its header.
        click_at(bench, behaviour->bounds.centre());
        bench.draw();
        for (const std::string_view key : {"mine", "adjacent", "seed", "speed", "view"}) {
            CAPTURE(key);
            CHECK(find_key(record, kit::widget_kind::PROPERTY_ROW, key) != nullptr);
        }
        CHECK(find_text(record, kit::widget_kind::LABEL, "changed by play") != nullptr);
    }

    TEST_CASE("widget_gallery_panel - its button reveals the pinned Colour row: opened, lit in persistSoft, fading") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const theme_colour band = bench.kit.tokens().colour(kit::colour_token::PERSIST_SOFT);
        // The band shows in the row's label slot, where nothing else is persistSoft (its pin is, in the pin slot).
        const auto lit = [&] {
            const kit::record_item *row = find_key(record, kit::widget_kind::PROPERTY_ROW, "colour");
            REQUIRE(row != nullptr);
            const kit::rect label{row->bounds.min - math::vec2(4.0f, 2.0f), row->bounds.min + math::vec2(90.0f, 0.0f)};
            return vertices_in(kit::rect{label.min, math::vec2(label.max.x, row->bounds.max.y)}, band) > 0;
        };
        CHECK_FALSE(lit());
        // Sprite collapsed first: the reveal opens it on the way.
        const kit::record_item *sprite = find_key(record, kit::widget_kind::SECTION, "sprite");
        REQUIRE(sprite != nullptr);
        // On its title: the switch before it only turns the component off.
        click_at(bench, math::vec2(sprite->bounds.min.x + 90.0f, sprite->bounds.centre().y));
        bench.draw();
        CHECK(find_key(record, kit::widget_kind::PROPERTY_ROW, "colour") == nullptr);
        const kit::record_item *reveal = find_text(record, kit::widget_kind::BUTTON, "Go to the pinned colour");
        REQUIRE(reveal != nullptr);
        click_at(bench, reveal->bounds.centre());
        bench.draw();
        CHECK(lit());
        // Gone once the highlight has faded (1.6 s of frames at 1/60 s).
        for (i32 frame = 0; frame < 110; ++frame) {
            bench.draw();
        }
        CHECK_FALSE(lit());
    }

    TEST_CASE("widget_gallery_panel - the picture with the Scene view's overlay cards and no play banner, the prefab "
      "banner") {
        // editor UX round 2, item 11: the Scene view draws no play banner, so the picture shows none (this case
        // showed it before); the prefab banner stays as the banner's specimen.
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *scene = find_key(record, kit::widget_kind::PICTURE, "scene");
        REQUIRE(scene != nullptr);
        CHECK(scene->bounds.width() == doctest::Approx(640.0f));
        CHECK(scene->bounds.height() == doctest::Approx(300.0f));
        // Beside the inspector, 16 px from its edge.
        const kit::record_item *transform = find_key(record, kit::widget_kind::SECTION, "transform");
        REQUIRE(transform != nullptr);
        CHECK(scene->bounds.min.x == doctest::Approx(transform->bounds.max.x + 16.0f));
        CHECK(scene->bounds.min.y == doctest::Approx(transform->bounds.min.y - 1.0f));
        // The stats card at the top left, the cursor chip at the bottom left; no play banner (item 11).
        const kit::record_item *stats = find_key(record, kit::widget_kind::OVERLAY, "stats");
        const kit::record_item *cursor = find_key(record, kit::widget_kind::OVERLAY, "cursor");
        const kit::record_item *prefab = find_key(record, kit::widget_kind::OVERLAY, "prefab");
        REQUIRE(stats != nullptr);
        REQUIRE(cursor != nullptr);
        REQUIRE(prefab != nullptr);
        CHECK(stats->bounds.min == scene->bounds.min + math::vec2(12.0f, 12.0f));
        CHECK(cursor->bounds.min.x == scene->bounds.min.x + 12.0f);
        CHECK(cursor->bounds.max.y == scene->bounds.max.y - 10.0f);
        CHECK(stats->fill == kit::colour_token::OVERLAY);
        CHECK(prefab->fill == kit::colour_token::PREFAB_SOFT);
        CHECK(prefab->bounds.min.y > scene->bounds.max.y);
        CHECK(find_text(record, kit::widget_kind::LABEL, "entities 67") != nullptr);
        // editor UX round 2, item 11: no overlay in the play tone and no banner text over the picture.
        CHECK(find_key(record, kit::widget_kind::OVERLAY, "play") == nullptr);
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::OVERLAY && scene->bounds.contains(item.bounds.centre())) {
                CAPTURE(record.key_of(item));
                CHECK(item.fill != kit::colour_token::PLAY_SOFT);
            }
        }
        CHECK(find_text(record, kit::widget_kind::LABEL, "4 persisted") == nullptr);
        CHECK(find_start(record, kit::widget_kind::LABEL, "Play mode") == nullptr);
        // The cursor chip as the 2D Scene view's: the point, then its zoom in muted inside the chip (3.16.12, 4b), a
        // space before its unit, as every number's (the v11 images).
        const kit::record_item *point = find_text(record, kit::widget_kind::LABEL, "cursor -1.25, 0.75");
        const kit::record_item *zoom = find_text(record, kit::widget_kind::LABEL, "zoom 100 %");
        REQUIRE(point != nullptr);
        REQUIRE(zoom != nullptr);
        CHECK(zoom->text == kit::colour_token::MUTED);
        CHECK(zoom->bounds.min.x > point->bounds.max.x);
        CHECK(zoom->bounds.max.x <= cursor->bounds.max.x);
        // The play border inside the picture.
        const theme_colour border = bench.kit.tokens().colour(kit::colour_token::PLAY);
        CHECK(vertices_in(scene->bounds, border) > 0);
    }

    TEST_CASE("widget_gallery_panel - show_theme needs the windowed UI and a known theme, and says why it failed") {
        gallery_bench bench;
        editor_context &context = bench.editor.context();
        CONJURE_CHECK_ERROR(bench.panel.show_theme(context, "Autumn"), protocol_error_code::NOT_AVAILABLE);
        CHECK_FALSE(bench.panel.message().empty());
    }

    TEST_CASE("widget_gallery_panel - the theme row sets the active theme through editor.theme.set") {
        editor_test::headless_editor editor = {};
        imgui_frame_scope scope{};
        editor_layer layer(editor.context());
        CONJURE_REQUIRE_OK(layer.on_attach(editor.context().engine_context()));
        REQUIRE(layer.workspace() != nullptr);
        REQUIRE(layer.workspace()->open_panel(widget_gallery_panel::REGISTRY_NAME));
        auto *panel = dynamic_cast<widget_gallery_panel *>(
          layer.workspace()->find_panel(widget_gallery_panel::REGISTRY_NAME)
        );
        REQUIRE(panel != nullptr);
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        CHECK(editor.context().themes().active().name == "Midnight");

        // editor UX round 2, owner addendum (about fifteen built-in themes, more than a segmented row holds): the theme
        // row is a dropdown whose menu has a row per built-in theme, the shown one checked; a row sets it.
        const kit::frame_record &record = layer.kit().record();
        const auto open_menu = [&] {
            const ImGuiID opener = editor_ui_test::item_id("Widget gallery###widget_gallery", {}, "theme");
            REQUIRE(record.find_id(opener) != nullptr);
            ImGui::ActivateItemByID(opener);
            // The press opens the menu, which sizes itself hidden for a frame.
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
            draw_frame(editor, layer, scope);
        };
        open_menu();
        const std::span<const theme> themes = builtin_themes();
        REQUIRE(themes.size() > 1);
        usize rows = 0;
        for (const kit::record_item &item : record.items()) {
            rows += item.kind == kit::widget_kind::MENU_ITEM ? 1u : 0u;
        }
        CHECK(rows == themes.size());
        for (const theme &each : themes) {
            CAPTURE(each.name);
            CHECK(find_text(record, kit::widget_kind::MENU_ITEM, each.name) != nullptr);
        }
        const kit::record_item *autumn = find_text(record, kit::widget_kind::MENU_ITEM, "Autumn");
        REQUIRE(autumn != nullptr);
        ImGui::ActivateItemByID(autumn->id);
        draw_frame(editor, layer, scope);
        draw_frame(editor, layer, scope);
        CHECK(editor.context().themes().active().name == "Autumn");
        CHECK(panel->message().empty());
        draw_frame(editor, layer, scope);
        REQUIRE(layer.kit().applied_theme().has_value());
        CHECK(layer.kit().applied_theme()->name == "Autumn");
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);

        // An unknown theme is refused, and the gallery says why.
        CONJURE_CHECK_ERROR(panel->show_theme(editor.context(), "No such theme"), protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(panel->message().empty());
        CONJURE_REQUIRE_OK(panel->show_theme(editor.context(), "Midnight"));
        CHECK(panel->message().empty());
        layer.on_detach(editor.context().engine_context());
    }
}

TEST_SUITE("editor/ui/panels/widget_gallery_panel") {
    TEST_CASE("widget_gallery_panel - the phase 4 widgets: tiles, progress, a sparkline, pickers and gradient stops") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        // The asset grid: every sample tile, the selected one in the selected family, the type icons without a
        // thumbnail source.
        CHECK(record.count(kit::widget_kind::GRID_TILE) == 9);
        const kit::record_item *cell = find_text(record, kit::widget_kind::GRID_TILE, "cell");
        REQUIRE(cell != nullptr);
        CHECK(cell->fill == kit::colour_token::ACCENT_SOFT);
        // Progress, determinate and indeterminate, in the Passive section's five columns each.
        CHECK(record.count(kit::widget_kind::PROGRESS) == 10);
        CHECK(find_text(record, kit::widget_kind::PROGRESS, "42 %") != nullptr);
        CHECK(find_text(record, kit::widget_kind::SPARKLINE, "frame ms") != nullptr);
        // Three pickers open in place (the 8-bit one with its before chip; a float colour held to 0 to 1, with its
        // hex; an HDR one without) and the gradient editor with its stops.
        CHECK(record.count(kit::widget_kind::COLOUR_PICKER) == 3);
        CHECK(record.find("before") != nullptr);
        usize hexes = 0;
        for (const kit::record_item &item : record.items()) {
            hexes += record.key_of(item) == "##hex" ? 1u : 0u;
        }
        CHECK(hexes == 2);
        CHECK(record.count(kit::widget_kind::GRADIENT) == 1);
        CHECK(record.count(kit::widget_kind::GRADIENT_STOP) == 3);
        // The rect field's tags and the code field.
        CHECK(find_text(record, kit::widget_kind::VECTOR_FIELD, "X Y W H") != nullptr);
        CHECK(find_text(record, kit::widget_kind::TEXT_FIELD, "a != b -> c") != nullptr);
        // Still the kit alone.
        CHECK(bench.canary.vertices == 0);
    }

    TEST_CASE("regression - phase5 integration the sample grid's two tile rows fit its view, which does not scroll") {
        // The grid's rows took GAP_ROW below the last (phase 5 polish, the v11 images) while the sample kept the height
        // of two rows without it, so it scrolled by 6 px and showed a scrollbar beside the tiles.
        gallery_bench bench;
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            bench.kit.apply_theme(kit_test::builtin("Midnight"), scale);
            bench.draw();
            bench.draw();
            const kit::record_item *grid = find_key(bench.kit.record(), kit::widget_kind::CONTAINER, "assets");
            REQUIRE(grid != nullptr);
            const ImGuiWindow *view = nullptr;
            for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                if (window->ChildId == grid->id && (window->Flags & ImGuiWindowFlags_ChildWindow) != 0) {
                    view = window;
                }
            }
            REQUIRE(view != nullptr);
            CHECK(view->ScrollMax.y == 0.0f);
            CHECK_FALSE(view->ScrollbarY);
            // Both rows show whole inside it.
            usize tiles = 0;
            for (const kit::record_item &item : bench.kit.record().items()) {
                if (item.kind == kit::widget_kind::GRID_TILE) {
                    ++tiles;
                    CHECK(item.bounds.max.y <= view->Pos.y + view->Size.y);
                }
            }
            CHECK(tiles == 9);
        }
    }

    TEST_CASE("widget_gallery_panel - its sections name every catalogued widget once, but the frames it is drawn in") {
        // Both ways: every name a section or the frame list gives is a catalogued widget, and every catalogued widget
        // is named once, so a widget added to the catalogue fails here until the gallery shows it.
        std::set<std::string_view> named = {};
        std::set<std::string_view> keys = {};
        for (const widget_gallery_panel::section_desc &section : widget_gallery_panel::sections()) {
            CAPTURE(section.key);
            CHECK_FALSE(section.title.empty());
            CHECK(keys.insert(section.key).second);
            for (const std::string_view name : section.widgets) {
                CAPTURE(name);
                CHECK(kit::find_widget_desc(name) != nullptr);
                CHECK(named.insert(name).second);
            }
        }
        for (const std::string_view name : widget_gallery_panel::FRAME_WIDGETS) {
            CAPTURE(name);
            CHECK(kit::find_widget_desc(name) != nullptr);
            CHECK(named.insert(name).second);
        }
        for (const kit::widget_desc &widget : kit::widget_catalogue()) {
            CAPTURE(widget.name);
            CHECK(named.contains(widget.name));
        }
        CHECK(named.size() == kit::widget_catalogue().size());
        CHECK(widget_gallery_panel::sections().size() == 12);

        // A section's hint: a line per widget, its catalogue name and summary, in the section's order.
        const widget_gallery_panel::section_desc &toggles = widget_gallery_panel::sections()[1];
        REQUIRE(toggles.key == "toggles");
        const kit::widget_desc *iconButton = kit::find_widget_desc("icon_button");
        const kit::widget_desc *checkbox = kit::find_widget_desc("checkbox");
        const kit::widget_desc *choiceCard = kit::find_widget_desc("choice_card");
        REQUIRE(iconButton != nullptr);
        REQUIRE(checkbox != nullptr);
        REQUIRE(choiceCard != nullptr);
        const std::string hint = widget_gallery_panel::section_hint(toggles);
        CHECK(hint.starts_with(std::format("icon_button: {}\ntoggle: ", iconButton->summary)));
        // The page of a list and the choice card (#492) come after the checkbox.
        CHECK(hint.find(std::format("\ncheckbox: {}\nnav_row: ", checkbox->summary)) != std::string::npos);
        CHECK(hint.ends_with(std::format("\nchoice_card: {}", choiceCard->summary)));
        CHECK(std::count(hint.begin(), hint.end(), '\n') == 5);
        // A section of variants names none, and a name the catalogue lacks is left out.
        CHECK(widget_gallery_panel::section_hint(widget_gallery_panel::sections()[4]).empty());
        constexpr std::array<std::string_view, 2> UNKNOWN = {"not_a_widget", "dot"};
        const kit::widget_desc *dot = kit::find_widget_desc("dot");
        REQUIRE(dot != nullptr);
        CHECK(widget_gallery_panel::section_hint({"x", "X", UNKNOWN}) == std::format("dot: {}", dot->summary));
    }

    TEST_CASE("widget_gallery_panel - every type role has a specimen, in its own font") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        const kit::record_item *title = find_text(record, kit::widget_kind::LABEL, "Type roles");
        const kit::record_item *next = find_text(record, kit::widget_kind::LABEL, "Progress");
        REQUIRE(title != nullptr);
        REQUIRE(next != nullptr);
        std::vector<kit::type_role> roles = {};
        for (const kit::record_item &item : record.items()) {
            const bool inRows = item.bounds.min.y >= title->bounds.min.y && item.bounds.max.y <= next->bounds.min.y;
            if (item.kind == kit::widget_kind::LABEL && inRows && item.text == kit::colour_token::BODY_TEXT) {
                CHECK_FALSE(record.text_of(item).empty());
                roles.push_back(item.role);
            }
        }
        std::vector<kit::type_role> expected = {};
        for (usize index = 0; index < kit::TYPE_ROLE_COUNT; ++index) {
            expected.push_back(static_cast<kit::type_role>(index));
        }
        CHECK(roles == expected);
    }

    TEST_CASE("widget_gallery_panel - each section draws the catalogued widgets it names, under its own header") {
        // Each named widget found by its own record item (its kind and the key the gallery draws it under, or the
        // sample row it is drawn in), not by any item of its kind: a section draws labels, vector fields and sections
        // of other widgets too. A frame that records nothing of its own is found by what only it holds, a tooltip by
        // resting the pointer on its widget.
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        // The sections' headers, in drawing order: a section runs from its header to the next one's.
        std::vector<f32> tops = {};
        for (const kit::record_item &item : record.items()) {
            if (item.kind == kit::widget_kind::CONTAINER && record.key_of(item) == "header") {
                tops.push_back(item.bounds.min.y);
            }
        }
        const std::span<const widget_gallery_panel::section_desc> sections = widget_gallery_panel::sections();
        REQUIRE(tops.size() == sections.size());
        CHECK(std::is_sorted(tops.begin(), tops.end()));
        for (usize index = 0; index < sections.size(); ++index) {
            const widget_gallery_panel::section_desc &section = sections[index];
            CAPTURE(section.key);
            // Each title reads as its section's.
            CHECK(find_text(record, kit::widget_kind::LABEL, section.title) != nullptr);
            // The popups' widgets exist only while open: their own case opens each from its button.
            if (section.key == "popups") {
                continue;
            }
            const f32 top = tops[index];
            const f32 bottom = index + 1 < tops.size() ? tops[index + 1] : std::numeric_limits<f32>::infinity();
            const auto in_section = [&](const kit::record_item &item) {
                return item.bounds.min.y >= top && item.bounds.min.y < bottom;
            };
            for (const std::string_view name : section.widgets) {
                CAPTURE(name);
                const auto names_it = [&](const gallery_drawing &entry) {
                    return entry.widget == name;
                };
                const auto drawn = std::find_if(GALLERY_DRAWINGS.begin(), GALLERY_DRAWINGS.end(), names_it);
                REQUIRE_MESSAGE(drawn != GALLERY_DRAWINGS.end(), "no drawing of the widget is known to this case");
                if (drawn->how == drawn_as::HOVER) {
                    // Checked by resting the pointer, below.
                    continue;
                }
                if (drawn->how == drawn_as::JOINED) {
                    // A toolbar group joins its controls GAP_SEGMENT apart on its track; a strip spaces them out.
                    // editor UX round 2, item 4: the play group is the Play/Pause toggle, then Stop and Step.
                    const kit::record_item *first = find_key(record, kit::widget_kind::TOGGLE, "play");
                    const kit::record_item *second = find_key(record, kit::widget_kind::ICON_BUTTON, "stop");
                    REQUIRE(first != nullptr);
                    REQUIRE(second != nullptr);
                    CHECK(in_section(*first));
                    CHECK(second->bounds.min.x - first->bounds.max.x ==
                      doctest::Approx(bench.kit.tokens().px(kit::metric::GAP_SEGMENT)));
                    continue;
                }
                // The row's title, when the widget is found in a sample row.
                const kit::record_item *title = drawn->row.empty() ? nullptr :
                  find_text(record, kit::widget_kind::LABEL, drawn->row);
                CHECK((drawn->row.empty() || title != nullptr));
                bool found = false;
                for (const kit::record_item &item : record.items()) {
                    if (item.kind != drawn->kind || !in_section(item)) {
                        continue;
                    }
                    if (!drawn->key.empty() && record.key_of(item) != drawn->key) {
                        continue;
                    }
                    if (title != nullptr && (item.bounds.max.y <= title->bounds.min.y ||
                                             item.bounds.min.y >= title->bounds.max.y + 12.0f ||
                                             item.bounds.min.x < title->bounds.max.x)) {
                        continue;
                    }
                    found = true;
                }
                CHECK(found);
            }
        }
        // Every drawing this case knows is of a widget a section names.
        for (const gallery_drawing &entry : GALLERY_DRAWINGS) {
            CAPTURE(entry.widget);
            bool named = false;
            for (const widget_gallery_panel::section_desc &section : sections) {
                named = named || std::find(section.widgets.begin(), section.widgets.end(), entry.widget) !=
                  section.widgets.end();
            }
            CHECK(named);
        }
    }

    TEST_CASE("widget_gallery_panel - the tooltip widgets a section names show when the pointer rests on theirs") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        for (const gallery_drawing &entry : GALLERY_DRAWINGS) {
            if (entry.how != drawn_as::HOVER) {
                continue;
            }
            CAPTURE(entry.widget);
            bench.scope.set_mouse(math::vec2(-FLT_MAX, -FLT_MAX), false);
            bench.draw();
            const kit::record_item *owner = find_key(record, entry.kind, entry.key);
            REQUIRE(owner != nullptr);
            const math::vec2 at = owner->bounds.centre();
            const usize before = count_text_part(record, entry.row);
            bench.scope.set_mouse(at, false);
            bool shown = false;
            // ImGui's tooltip delay: the pointer rests for a while.
            for (i32 rest = 0; rest < 60 && !shown; ++rest) {
                bench.draw();
                shown = count_text_part(record, entry.row) > before;
            }
            CHECK(shown);
        }
    }

    TEST_CASE("widget_gallery_panel - a section's title shows its widgets' catalogue summaries in a tooltip") {
        gallery_bench bench;
        bench.draw();
        bench.draw();
        const kit::frame_record &record = bench.kit.record();
        for (const usize index : {usize{0}, usize{9}}) {
            const widget_gallery_panel::section_desc &section = widget_gallery_panel::sections()[index];
            CAPTURE(section.key);
            const std::string hint = widget_gallery_panel::section_hint(section);
            REQUIRE_FALSE(hint.empty());
            const kit::record_item *title = find_text(record, kit::widget_kind::LABEL, section.title);
            REQUIRE(title != nullptr);
            const math::vec2 at = title->bounds.centre();
            bench.scope.set_mouse(at, false);
            bool shown = false;
            // ImGui's tooltip delay: the pointer rests on the title for a while.
            for (i32 rest = 0; rest < 60 && !shown; ++rest) {
                bench.draw();
                shown = find_text(record, kit::widget_kind::LABEL, hint) != nullptr;
            }
            CHECK(shown);
            // Off the title it goes.
            bench.scope.set_mouse(math::vec2(5.0f, GALLERY_SIZE.y - 5.0f), false);
            bench.draw();
            bench.draw();
            CHECK(find_text(record, kit::widget_kind::LABEL, hint) == nullptr);
        }
        // A section that names no widget shows none.
        const kit::record_item *marks = find_text(record, kit::widget_kind::LABEL, "Field marks");
        REQUIRE(marks != nullptr);
        bench.scope.set_mouse(marks->bounds.centre(), false);
        for (i32 rest = 0; rest < 60; ++rest) {
            bench.draw();
        }
        bool tooltip = false;
        for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            tooltip = tooltip || ((window->Flags & ImGuiWindowFlags_Tooltip) != 0 && window->Active);
        }
        CHECK_FALSE(tooltip);
        CHECK(bench.canary.vertices == 0);
    }
}
