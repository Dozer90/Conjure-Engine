#include "conjure/testing/doctest.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/ecs/system_phase.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/profiler_panel.h"
#include "conjure/engine/application.h"
#include "conjure/engine/frame_stats.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// profiler_panel.h: the engine's frame timings drawn with the widget kit (04b 3.16.11, phase 4): the frame-time
// sparkline, Pause holding it, every number the stock panel showed as a row of its property grid (its label divider
// dragged), the Scripts section's managed figures in an editor with a script runtime, and the enforcement sweep.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    /// <summary>
    /// update() and one kit frame of the panel in a window pinned at the origin, 600 x 900 (every row shows).
    /// </summary>
    void draw(editor_test::headless_editor &editor, profiler_panel &panel, imgui_frame_scope &scope) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(600.0f, 900.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    void frames(editor_test::headless_editor &editor, profiler_panel &panel, imgui_frame_scope &scope, int count) {
        for (int frame = 0; frame < count; ++frame) {
            draw(editor, panel, scope);
        }
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// The text the row keyed 'key' shows as its value: the first label recorded after the row.
    /// </summary>
    [[nodiscard]] std::string value_of(std::string_view key) {
        const std::span<const kit::record_item> items = record().items();
        for (usize index = 0; index < items.size(); ++index) {
            if (items[index].kind != kit::widget_kind::PROPERTY_ROW || record().key_of(items[index]) != key) {
                continue;
            }
            for (usize next = index + 1; next < items.size(); ++next) {
                if (items[next].kind == kit::widget_kind::LABEL) {
                    return std::string(record().text_of(items[next]));
                }
            }
        }
        return {};
    }

    /// <summary>
    /// The label of the row keyed 'key' (nullopt when no such row was drawn).
    /// </summary>
    [[nodiscard]] std::optional<std::string> label_of(std::string_view key) {
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kit::widget_kind::PROPERTY_ROW && record().key_of(item) == key) {
                return std::string(record().text_of(item));
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// The sections the panel draws: Frame, Phases and World, and Scripts in an editor with a script runtime.
    /// </summary>
    [[nodiscard]] usize expected_sections(editor_test::headless_editor &editor) {
        return editor.context().scripting() != nullptr ? 4 : 3;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// The Scripts section's rows read the latest sample's managed figures, under their labels.
    /// </summary>
    void check_scripts_section(const engine::frame_sample &latest) {
        CHECK(label_of("managed_allocated") == "Allocated");
        CHECK(label_of("managed_heap") == "Heap");
        CHECK(label_of("managed_collections") == "Collections");
        CHECK(value_of("managed_allocated") == std::format("{} B this frame", latest.managedAllocatedBytes));
        CHECK(value_of("managed_heap") == std::format("{} KiB", latest.managedHeapBytes / 1024));
        CHECK(value_of("managed_collections") ==
          std::format("{} this frame ({} full)", latest.managedCollections, latest.managedFullCollections));
    }
#endif
}

TEST_SUITE("editor/ui/panels/profiler_panel") {

    TEST_CASE("profiler_panel - constructs closed by default") {
        profiler_panel panel = {};
        CHECK(panel.title() == "Profiler");
        CHECK_FALSE(panel.is_open());
        CHECK(panel.samples_plotted() == 0);
        CHECK_FALSE(panel.paused());
    }

    TEST_CASE("profiler_panel - plots the frames the engine ran") {
        editor_test::headless_editor editor = {};
        editor.pump(5);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        draw(editor, panel, scope);
        CHECK(panel.samples_plotted() >= 5);
        CHECK(panel.samples_plotted() == editor.context().engine().stats().sample_count());
    }

    TEST_CASE("profiler_panel - the frame times are the kit's sparkline, 80 px tall across the panel") {
        editor_test::headless_editor editor = {};
        editor.pump(5);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *plot = record().find(profiler_panel::FRAME_PLOT_KEY);
        REQUIRE(plot != nullptr);
        CHECK(plot->kind == kit::widget_kind::SPARKLINE);
        CHECK(record().text_of(*plot) == "frame ms");
        CHECK(plot->bounds.height() == doctest::Approx(80.0f));
        // Across the Frame section's body: the panel's width less the body's padding on either side.
        CHECK(plot->bounds.width() > 560.0f);
        CHECK(panel.samples_plotted() >= 5);
    }

    TEST_CASE("profiler_panel - #495 wide frames put six figures beside the graph and split working phases") {
        editor_test::headless_editor editor = {};
        editor.pump(5);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        for (int frame = 0; frame < 3; ++frame) {
            panel.update(editor.context());
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(editor.context());
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(946.0f, 900.0f), ImGuiCond_Always);
                panel.draw(editor.context());
            }
            scope.end_frame();
        }
        const auto &plot = CONJURE_REQUIRE_NOT_NULL(record().find(profiler_panel::FRAME_PLOT_KEY));
        CHECK(plot.bounds.width() == doctest::Approx(560.0f));
        CHECK(plot.bounds.height() == doctest::Approx(78.0f));
        const auto label = [](std::string_view name) {
            for (const auto &item : record().items()) {
                if (item.kind == kit::widget_kind::LABEL && record().text_of(item) == name) {
                    return item.bounds;
                }
            }
            FAIL("Missing " << name);
            return kit::rect{};
        };
        CHECK(label("Time").min.x == plot.bounds.max.x + 20.0f);
        CHECK(label("Fixed steps").min.x == label("Time").min.x);
        CHECK(label("Jobs").min.x == label("Average").min.x);
        CHECK(label("Dropped time").min.x == label("Working").min.x);
        CHECK(label("Dropped time").min.y > label("Working").min.y);
        CHECK(label("Pacer sleep").max.y <= label("Frame begin").min.y);
        CHECK(label("Transform").min.y == label("Frame begin").min.y);
        CHECK(label("Submit").min.x == label("Transform").min.x);
        CHECK(label("Submit").min.x > label("Late update").min.x);
        usize bars = 0;
        for (const auto &item : record().items()) {
            if (item.kind == kit::widget_kind::PROGRESS) {
                CHECK(item.bounds.height() == 8.0f);
                ++bars;
            }
        }
        CHECK(bars == ecs::SYSTEM_PHASE_COUNT + 1);
    }

    TEST_CASE("profiler_panel - #495 both wide phase columns fit slow times with their unit at each scale") {
        editor_test::headless_editor editor = {};
        editor.pump(5);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(2300.0f, 2100.0f));
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        for (const f32 scale : {1.0f, 1.75f, 2.0f, 2.25f}) {
            CAPTURE(scale);
            uiKit.kit().apply_theme(editor.context().themes().active(), scale);
            uiKit.load_fonts(fonts.path());
            for (int frame = 0; frame < 2; ++frame) {
                panel.update(editor.context());
                scope.begin_frame();
                {
                    const editor_test::kit_frame kitFrame(editor.context());
                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(760.0f * scale, 880.0f * scale), ImGuiCond_Always);
                    panel.draw(editor.context());
                }
                scope.end_frame();
            }
            const auto &metrics = uiKit.kit().metrics();
            const auto items = record().items();
            usize checked = 0;
            for (usize index = 1; index < items.size(); ++index) {
                if (items[index - 1].kind == kit::widget_kind::PROGRESS) {
                    REQUIRE(items[index].kind == kit::widget_kind::LABEL);
                    CHECK(items[index - 1].bounds.max.x < items[index].bounds.min.x);
                    CHECK(items[index].bounds.width() >= metrics.measure(kit::type_role::MONO, "1000.000 ms").x);
                    ++checked;
                }
            }
            CHECK(checked == ecs::SYSTEM_PHASE_COUNT + 1);
        }
    }

    TEST_CASE("profiler_panel - Pause holds the plot on its frames while the numbers stay live") {
        editor_test::headless_editor editor = {};
        editor.pump(5);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *pause = record().find(profiler_panel::PAUSE_KEY);
        REQUIRE(pause != nullptr);
        CHECK(pause->kind == kit::widget_kind::CHECKBOX);
        CHECK(record().text_of(*pause) == "Pause");
        const u32 before = panel.samples_plotted();

        ImGui::ActivateItemByID(pause->id);
        frames(editor, panel, scope, 2);
        REQUIRE(panel.paused());
        editor.pump(7);
        frames(editor, panel, scope, 2);
        CHECK(panel.samples_plotted() == before);
        CHECK(editor.context().engine().stats().sample_count() > before);
        // The numbers keep up while the plot holds.
        const engine::frame_sample &latest = editor.context().engine().stats().latest();
        CHECK(value_of("time") == std::format("{:.2f} ms", latest.frameMilliseconds));

        // Pressed again: the plot follows the engine again.
        ImGui::ActivateItemByID(record().find(profiler_panel::PAUSE_KEY)->id);
        frames(editor, panel, scope, 2);
        CHECK_FALSE(panel.paused());
        CHECK(panel.samples_plotted() == editor.context().engine().stats().sample_count());
    }

    TEST_CASE("profiler_panel - every number the stock panel showed is a row: the frame, each phase and the world") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("a");
        (void) editor.create_entity("b");
        editor.pump(70);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const engine::frame_stats &stats = editor.context().engine().stats();
        const engine::frame_sample &latest = stats.latest();

        // Frame: its time, the average over the last 60 frames, its fixed steps and jobs, whether it dropped time.
        CHECK(label_of("time") == "Time");
        CHECK(value_of("time") == std::format("{:.2f} ms", latest.frameMilliseconds));
        CHECK(value_of("average") ==
          std::format("{:.2f} ms over 60 frames", stats.average_frame_milliseconds(profiler_panel::AVERAGE_FRAMES)));
        CHECK(value_of("fixed_steps") == std::to_string(latest.fixedSteps));
        CHECK(value_of("jobs") == std::to_string(latest.jobsExecuted));
        CHECK(value_of("dropped") == (latest.droppedFixedTime ? "Yes" : "No"));

        // Phases: one row per system phase in order, then the submit and the pacer's sleep, in milliseconds.
        for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
            CAPTURE(phase);
            const std::string_view key = ecs::to_string(static_cast<ecs::system_phase>(phase));
            CHECK(label_of(key) == std::string(profiler_panel::phase_label(phase)));
            CHECK(value_of(key) == std::format("{:.3f} ms", latest.phaseMilliseconds[phase]));
        }
        CHECK(value_of("submit") == std::format("{:.3f} ms", latest.submitMilliseconds));
        CHECK(value_of("pacer_sleep") == std::format("{:.3f} ms", latest.pacerSleepMilliseconds));

        // World: the entities and the frame memory's high water.
        CHECK(value_of("entities") == std::to_string(editor.context().world().entity_count()));
        CHECK(value_of("memory") == std::format("{} KiB high water", latest.frameMemoryHighWater / 1024));
        CHECK(record().count(kit::widget_kind::SECTION) == expected_sections(editor));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("profiler_panel - the Scripts section shows the managed figures of the latest frame") {
        editor_test::headless_editor editor = {};
        REQUIRE(editor.context().scripting() != nullptr);
        editor.pump(2);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const kit::record_item *section = record().find("scripts");
        REQUIRE(section != nullptr);
        CHECK(section->kind == kit::widget_kind::SECTION);
        CHECK(record().text_of(*section) == "Scripts");
        CHECK(record().count(kit::widget_kind::SECTION) == 4);
        // The null host of the default headless editor is never ready: the rows read 0, with no placeholder.
        const engine::frame_sample &latest = editor.context().engine().stats().latest();
        CHECK(latest.managedHeapBytes == 0);
        check_scripts_section(latest);
        CHECK(value_of("managed_allocated") == "0 B this frame");
        CHECK(value_of("managed_collections") == "0 this frame (0 full)");
    }

    TEST_CASE("profiler_panel - the Scripts section shows a ready .NET host's heap [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        REQUIRE(editor.context().scripting() != nullptr);
        REQUIRE(editor.context().scripting()->is_assembly_loaded());
        editor.pump(3);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        // Drawing pumps no engine frame: the rows show this sample, whose heap is the loaded assemblies' at least.
        const engine::frame_sample &latest = editor.context().engine().stats().latest();
        REQUIRE(latest.managedHeapBytes >= 1024);
        check_scripts_section(latest);
        CHECK(value_of("managed_heap") != "0 KiB");
    }
#endif

    TEST_CASE("profiler_panel - no Scripts section in an editor without scripting") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().scripting() == nullptr);
        editor.pump(2);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(record().find("scripts") == nullptr);
        CHECK_FALSE(label_of("managed_allocated").has_value());
        CHECK_FALSE(label_of("managed_heap").has_value());
        CHECK_FALSE(label_of("managed_collections").has_value());
        CHECK(record().count(kit::widget_kind::SECTION) == 3);
        // The other sections are whole without it.
        CHECK(label_of("memory") == "Frame memory");
    }

    TEST_CASE("profiler_panel - the average names the frames it ran over, fewer than 60 at first") {
        editor_test::headless_editor editor = {};
        editor.pump(3);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        const engine::frame_stats &stats = editor.context().engine().stats();
        REQUIRE(stats.sample_count() < profiler_panel::AVERAGE_FRAMES);
        CHECK(value_of("average").ends_with(std::format("over {} frames", stats.sample_count())));
    }

    TEST_CASE("regression - phase4b tools-7 every row's label shows whole, at the inspector's width too") {
        // The rows kept the kit's 78 px label slot: "Frame memory" read "Frame mem..." with nothing to read it whole.
        editor_test::headless_editor editor = {};
        editor.pump(2);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const kit::text_metrics &metrics = uiKit.kit().metrics();
        REQUIRE(metrics.measure(kit::type_role::BODY, "Frame memory").x > tokens.px(kit::metric::LABEL_WIDTH));
        for (const f32 width : {600.0f, 340.0f}) {
            CAPTURE(width);
            for (int frame = 0; frame < 2; ++frame) {
                panel.update(editor.context());
                scope.begin_frame();
                {
                    const editor_test::kit_frame kitFrame(editor.context());
                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(width, 900.0f), ImGuiCond_Always);
                    panel.draw(editor.context());
                }
                scope.end_frame();
            }
            // Each row's label slot: from after the change dot and its gap to its value less its gap.
            const std::span<const kit::record_item> items = record().items();
            usize rows = 0;
            for (usize index = 0; index + 1 < items.size(); ++index) {
                if (items[index].kind != kit::widget_kind::PROPERTY_ROW) {
                    continue;
                }
                const kit::record_item &row = items[index];
                usize next = index + 1;
                while (next < items.size() && items[next].kind != kit::widget_kind::LABEL) {
                    ++next;
                }
                REQUIRE(next < items.size());
                const kit::record_item &value = items[next];
                const f32 gap = tokens.px(kit::metric::GAP_ROW);
                // editor UX round 2, item 14: the label follows the 11 px status column (ICON_STATUS), not the dot.
                const f32 status = tokens.px(kit::metric::ICON_STATUS);
                const f32 slot = value.bounds.min.x - kit_test::label_gap(tokens) - (row.bounds.min.x + status + gap);
                CAPTURE(record().text_of(row));
                CHECK(metrics.measure(kit::type_role::BODY, record().text_of(row)).x <= slot);
                // The values keep 190 px.
                CHECK(value.bounds.width() >= kit::PROPERTY_VALUES_WIDTH);
                ++rows;
            }
            // Frame, Phases and World, and the Scripts section's three in an editor with a script runtime.
            const usize scriptRows = editor.context().scripting() != nullptr ? 3 : 0;
            CHECK(rows == 5 + ecs::SYSTEM_PHASE_COUNT + 2 + 2 + scriptRows);
        }
    }

    TEST_CASE("regression - phase4b follow-6 the average over one frame reads 1 frame") {
        // The Average row read "x.xx ms over 1 frames" while the engine had run one frame.
        editor_test::headless_editor editor = {};
        const engine::frame_stats &stats = editor.context().engine().stats();
        for (int frame = 0; frame < 4 && stats.sample_count() == 0; ++frame) {
            editor.pump(1);
        }
        REQUIRE(stats.sample_count() == 1);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        CHECK(value_of("average").ends_with("over 1 frame"));
        editor.pump(1);
        frames(editor, panel, scope, 2);
        CHECK(value_of("average").ends_with("over 2 frames"));
    }

    TEST_CASE("regression - phase5 images J one rule between the tool row and the Frame section, not two") {
        // The v11 images: the tool row's line2 (y 666) and the Frame section's own line2 above its header (y 671) lay
        // 4 px apart in every theme. The tool row's line is the first section's rule now; the sections after it keep
        // theirs.
        editor_test::headless_editor editor = {};
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 3);
        const kit::record_item *strip = record().find("tools");
        const kit::record_item *frame = record().find("frame");
        const kit::record_item *phases = record().find("phases");
        REQUIRE(strip != nullptr);
        REQUIRE(frame != nullptr);
        REQUIRE(phases != nullptr);
        REQUIRE(frame->kind == kit::widget_kind::SECTION);
        const theme_colour line2 = uiKit.kit().tokens().colour(kit::colour_token::LINE2);
        const ImU32 packed = editor_test::packed_colour(line2);
        // The line2 vertices of every window between two heights, across the panel.
        const auto rules_between = [packed](f32 top, f32 bottom) {
            usize count = 0;
            for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                if (window->DrawList == nullptr || !window->Active) {
                    continue;
                }
                for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
                    const bool inside = vertex.pos.y > top && vertex.pos.y < bottom && vertex.pos.x < 600.0f;
                    count += vertex.col == packed && inside ? 1 : 0;
                }
            }
            return count;
        };
        // The strip's own line is its last pixel row; from below it to the Frame header's top, no second rule.
        CHECK(rules_between(strip->bounds.max.y + 0.5f, frame->bounds.min.y - 0.5f) == 0);
        CHECK(frame->bounds.min.y > strip->bounds.max.y);
        CHECK(frame->bounds.min.y - strip->bounds.max.y < 6.0f);
        // The Phases section keeps the rule above its header.
        CHECK(rules_between(phases->bounds.min.y - 1.5f, phases->bounds.min.y + 0.5f) > 0);
        // A grid of the default keeps its first section's rule too.
        CHECK(kit::property_grid_props{}.firstRule);
    }

    TEST_CASE("profiler_panel - a section's divider shows at rest, drags its section's rows and is kept on reopen") {
        // #327, the owner's failed Inspector check (form 17c): Project Settings, Themes, and Profiler resize as the
        // Inspector does, and the divider shows at rest. His round 5 look made the width and the line per section:
        // "I think width should be per component, a single line running from the header bar to the bottom of it's
        // panel, so you can then resize individual components rather than the whole inspector."
        editor_test::headless_editor editor = {};
        editor.pump(2);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        const kit::token_set &tokens = uiKit.kit().tokens();
        const std::function<void()> frame = [&] {
            draw(editor, panel, scope);
        };
        frames(editor, panel, scope, 2);
        // Where the row's values begin: its value label's left edge.
        const auto values_at = [](std::string_view key) {
            const std::span<const kit::record_item> items = record().items();
            for (usize index = 0; index + 1 < items.size(); ++index) {
                if (items[index].kind == kit::widget_kind::PROPERTY_ROW && record().key_of(items[index]) == key) {
                    REQUIRE(items[index + 1].kind == kit::widget_kind::LABEL);
                    return std::make_pair(items[index].bounds, items[index + 1].bounds.min.x);
                }
            }
            FAIL("no row " << key);
            return std::make_pair(kit::rect{}, 0.0f);
        };
        const f32 gap = kit_test::label_gap(tokens);
        const auto [row, start] = values_at("time");
        const kit::rect divider{math::vec2(start - gap, row.min.y), math::vec2(start, row.max.y)};
        // The Frame section's span, from its header's bottom to the next header.
        kit::rect section = {};
        f32 below = FLT_MAX;
        for (const kit::record_item &each : record().items()) {
            if (each.kind != kit::widget_kind::SECTION) {
                continue;
            }
            if (record().key_of(each) == "frame") {
                section = each.bounds;
            } else if (section.height() > 0.0f && each.bounds.min.y > section.max.y) {
                below = std::min(below, each.bounds.min.y);
            }
        }
        REQUIRE(section.height() > 0.0f);
        // One 1 px line2 line down the gap through the Frame section's rows, from its header's bottom (the owner's
        // round 4 look changed this test's per-row rule to one line; his round 5 look made it the section's own, line2
        // under the pointer too: "Keep the line using the dark accent colour, I don't like the changing hovered or
        // clicked.").
        const auto runs = [&tokens, &divider, &section, below](kit::colour_token token) {
            std::vector<kit::rect> found = editor_test::drawn_runs(
              "Profiler/##panel_content",
              tokens.colour(token),
              divider.min.x,
              divider.max.x
            );
            std::erase_if(found, [&section, below](const kit::rect &run) {
                return !(run.max.y > section.min.y && run.min.y < below);
            });
            return found;
        };
        const std::vector<kit::rect> rest = runs(kit::colour_token::LINE2);
        REQUIRE(rest.size() == 1);
        CHECK(rest.front().width() == 1.0f);
        // The frame times' sparkline across the section above the rows covers the line (management's spec 6, as a
        // full-width note's box): it starts below the sparkline, never in the header.
        CHECK(rest.front().min.y > section.max.y);
        CHECK(rest.front().min.y <= row.min.y);
        CHECK(rest.front().max.y >= row.max.y);
        CHECK(rest.front().max.y < below);
        // Under the pointer: the resize arrows, and the line still line2.
        const math::vec2 from(start - gap * 0.5f, row.centre().y);
        scope.set_mouse(from, false);
        frames(editor, panel, scope, 2);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        const std::vector<kit::rect> lit = runs(kit::colour_token::LINE2);
        REQUIRE(lit.size() == 1);
        CHECK(lit.front().min.y == rest.front().min.y);
        CHECK(lit.front().max.y == rest.front().max.y);
        CHECK(runs(kit::colour_token::FAINT).empty());
        CHECK(runs(kit::colour_token::ACCENT).empty());
        // Dragged 20 px left, the Frame section's values begin 20 px sooner; the World section's stay.
        editor_ui_test::drag_with_mouse(from, from - math::vec2(20.0f, 0.0f), frame);
        CHECK(values_at("time").second == start - 20.0f);
        CHECK(values_at("entities").second == start);
        // Closed and opened again, the panel keeps the split.
        panel.set_open(false);
        frames(editor, panel, scope, 1);
        panel.set_open(true);
        frames(editor, panel, scope, 2);
        CHECK(values_at("time").second == start - 20.0f);
        // A double click gives the widest label its slot back.
        editor_ui_test::double_click(from - math::vec2(20.0f, 0.0f), frame);
        CHECK(values_at("time").second == start);
    }

    TEST_CASE("profiler_panel - every system phase has a sentence-case label") {
        for (u32 phase = 0; phase < ecs::SYSTEM_PHASE_COUNT; ++phase) {
            CAPTURE(phase);
            const std::string_view label = profiler_panel::phase_label(phase);
            REQUIRE_FALSE(label.empty());
            CHECK(label.front() >= 'A');
            CHECK(label.front() <= 'Z');
            CHECK(label.find('_') == std::string_view::npos);
        }
        CHECK(profiler_panel::phase_label(static_cast<u32>(ecs::system_phase::FIXED_UPDATE)) == "Fixed update");
        CHECK(profiler_panel::phase_label(ecs::SYSTEM_PHASE_COUNT).empty());
    }

    TEST_CASE("profiler_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        editor.pump(5);
        profiler_panel panel = {};
        panel.set_open(true);
        imgui_frame_scope scope(math::vec2(1280.0f, 1000.0f));
        editor_test::ui_kit uiKit;
        frames(editor, panel, scope, 2);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            editor.context().user_settings().activeTheme = std::string(name);
            editor.context().sync_themes();
            REQUIRE(editor.context().themes().active().name == name);
            for (const f32 scale : {1.0f, 1.5f}) {
                CAPTURE(name);
                CAPTURE(scale);
                uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                draw(editor, panel, scope);
                probe.reset();
                draw(editor, panel, scope);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.stock_labels().empty());
                CHECK(probe.kit_items() > 0);
                CHECK(uiKit.kit().canary_warnings() == 0);
            }
        }
        // Paused, the held plot too.
        ImGui::ActivateItemByID(record().find(profiler_panel::PAUSE_KEY)->id);
        probe.reset();
        frames(editor, panel, scope, 2);
        CHECK(panel.paused());
        CHECK(kit_test::canary_vertices() == 0);
        CHECK(probe.stock_items() == 0);
    }
}
