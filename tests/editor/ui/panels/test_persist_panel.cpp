#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/reflect/reflect.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/persist_panel.h"
#include "conjure/engine/engine_context.h"
#include "conjure/scene/scene.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// persist_panel.h: the pins of the play session in a kit table, their unpins and Unpin all, and the report of the last
// stop with the skipped pins (04_editor.md D16, 3.13; 04b 3.16.3, 3.16.11 phase 3), with the names and short values of
// a pin (worded by editor/ui/display_text.h, test_display_text.cpp), and the enforcement sweep.

namespace persist_panel_test {

    /// <summary>
    /// A component with numbers of both widths, for the value summaries.
    /// </summary>
    struct gauge {
        conjure::f64 level = 0.0;
        conjure::f32 gain = 0.0f;
        std::array<conjure::f32, 2> pair = {};
    };
}

CONJURE_REFLECT_STRUCT(persist_panel_test::gauge, "test.persist_gauge",
    CONJURE_FIELD(level),
    CONJURE_FIELD(gain),
    CONJURE_FIELD(pair));
CONJURE_COMPONENT(persist_panel_test::gauge, "test.persist_gauge");

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr std::array<std::string_view, 6> THEMES = {
        "Midnight", "Autumn", "Deep Ocean", "Aurora", "Synthwave", "High contrast",
    };

    /// <summary>
    /// One kit frame of the panel in a window pinned at the origin, 946 x 400 (the bottom dock's left half).
    /// </summary>
    void draw_panel(editor_test::headless_editor &editor, persist_panel &panel, imgui_frame_scope &scope) {
        panel.update(editor.context());
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(editor.context());
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(946.0f, 400.0f), ImGuiCond_Always);
            panel.draw(editor.context());
        }
        scope.end_frame();
    }

    /// <summary>
    /// How far the Persist panel's body begins from its window's inner edge: 0 without window padding
    /// (kit::panel_shell::set_flush).
    /// </summary>
    [[nodiscard]] f32 body_inset() {
        const ImGuiWindow *content = editor_test::find_window_containing("Persist/##panel_content");
        REQUIRE(content != nullptr);
        REQUIRE(content->ParentWindow != nullptr);
        return content->Pos.x - content->ParentWindow->InnerRect.Min.x;
    }

    [[nodiscard]] const kit::frame_record &record() {
        REQUIRE(kit::current() != nullptr);
        return kit::current()->record();
    }

    /// <summary>
    /// Every text two frames of the panel recorded, one item's a line (the second frame's, the strip's spacers
    /// settled).
    /// </summary>
    [[nodiscard]] std::string shown_text(
      editor_test::headless_editor &editor,
      persist_panel &panel,
      imgui_frame_scope &scope
    ) {
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        std::string text = {};
        for (const kit::record_item &item : record().items()) {
            text += record().text_of(item);
            text += '\n';
        }
        return text;
    }

    /// <summary>
    /// Presses a recorded control by id (keyboard navigation's way): activated now, pressed in the next frame.
    /// </summary>
    void activate(editor_test::headless_editor &editor, persist_panel &panel, imgui_frame_scope &scope, u32 id) {
        ImGui::ActivateItemByID(id);
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
    }

    /// <summary>
    /// The ids of the rows' unpins, in row order.
    /// </summary>
    [[nodiscard]] std::vector<u32> unpin_ids() {
        std::vector<u32> ids = {};
        for (const kit::record_item &item : record().items()) {
            if (record().key_of(item) == persist_panel::UNPIN_KEY) {
                ids.push_back(item.id);
            }
        }
        return ids;
    }

    [[nodiscard]] std::vector<kit::record_item> items_of(kit::widget_kind kind) {
        std::vector<kit::record_item> found = {};
        for (const kit::record_item &item : record().items()) {
            if (item.kind == kind) {
                found.push_back(item);
            }
        }
        return found;
    }

    [[nodiscard]] core::json::document args(std::initializer_list<core::json::init_member> members) {
        return core::json::object(members);
    }

    [[nodiscard]] std::span<const persist_entry> pins(editor_test::headless_editor &editor) {
        return editor.context().play().persisted().entries();
    }

    void pin(editor_test::headless_editor &editor, core::json::document pinArgs) {
        (void) editor.ok("play.persist", std::move(pinArgs));
    }

    void move_to(editor_test::headless_editor &editor, const std::string &guid, f32 x) {
        (void) editor.ok(
          "entity.set_transform",
          args({{"entity", guid}, {"position", core::json::array({x, 0.0f, 0.0f})}})
        );
    }

    /// <summary>
    /// How many pins the play session holds, read from the persist list (editor UX round 2, item 17: the status bar's
    /// pins segment that counted them is gone).
    /// </summary>
    [[nodiscard]] usize pin_count(editor_test::headless_editor &editor) {
        return editor.context().play().persisted().size();
    }

    [[nodiscard]] bool contains(const std::string &text, std::string_view part) {
        return text.find(part) != std::string::npos;
    }

    /// <summary>
    /// The arrow between a value before play and now (U+2192).
    /// </summary>
    constexpr std::string_view ARROW = "\xE2\x86\x92";

    /// <summary>
    /// True when 'parts' appear in 'text' in their order, each after the one before.
    /// </summary>
    [[nodiscard]] bool in_order(const std::string &text, std::initializer_list<std::string_view> parts) {
        usize from = 0;
        for (const std::string_view part : parts) {
            const usize found = text.find(part, from);
            if (found == std::string::npos) {
                return false;
            }
            from = found + part.size();
        }
        return true;
    }

    /// <summary>
    /// The f64 that 0.2f widens to: what JSON holds for an f32 of 0.2.
    /// </summary>
    constexpr f64 WIDENED = static_cast<f64>(0.2f);

    /// <summary>
    /// The summary of the pin at 'index', long enough for every value of these tests.
    /// </summary>
    [[nodiscard]] std::string summary_of(editor_test::headless_editor &editor, usize index) {
        REQUIRE(index < pins(editor).size());
        return persist_panel::value_summary(editor.context(), pins(editor)[index], 200);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// Makes a script class known to the runtime, so play mode runs live instances of it.
    /// </summary>
    void register_script_class(
      editor_test::headless_editor &editor,
      std::string_view name,
      std::initializer_list<std::pair<std::string_view, scripting::script_field_kind>> fields
    ) {
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        scripting::script_class_info type = {};
        type.fullName = std::string(name);
        type.hash = scripting::script_name_hash(name);
        for (const auto &[field, kind] : fields) {
            scripting::script_field_info info = {};
            info.name = std::string(field);
            info.hash = scripting::script_name_hash(field);
            info.kind = kind;
            info.defaultValue = core::json::document::parse("0").value();
            type.fields.push_back(std::move(info));
        }
        type.sort_fields();
        scripting::script_class_registry &classes = runtime->classes_mutable();
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();
    }
#endif
}

TEST_SUITE("editor/ui/panels/persist_panel") {

    TEST_CASE("persist_panel - constructs open and titled Persist") {
        persist_panel panel = {};
        CHECK(panel.title() == "Persist");
        CHECK(panel.is_open());
        CHECK(panel.rows_drawn() == 0);
        CHECK(panel.skips_drawn() == 0);
    }

    TEST_CASE("persist_panel - a number held in an f32 shows in its shortest form, an f64 as JSON holds it") {
        editor_test::headless_editor editor = {};
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<persist_panel_test::gauge>());
        const std::string painted = editor.create_entity("Painted");
        const std::string gauged = editor.create_entity("Gauged");
        (void) editor.ok("component.add", args({{"entity", painted}, {"type", "sprite"}}));
        (void) editor.ok("component.add", args({{"entity", painted}, {"type", "test.persist_gauge"}}));
        (void) editor.ok("component.add", args({{"entity", gauged}, {"type", "test.persist_gauge"}}));
        (void) editor.ok("play.start");
        (void) editor.ok("component.set", args({
          {"entity", painted},
          {"path", "sprite.colour"},
          {"value", core::json::array({0.2f, 0.7f, 0.4f, 1.0f})},
        }));
        (void) editor.ok("component.set", args({
          {"entity", painted},
          {"path", "test.persist_gauge"},
          {"value", args({{"level", WIDENED}, {"gain", 0.2f}, {"pair", core::json::array({0.7f, 0.4f})}})},
        }));
        (void) editor.ok("component.set", args({
          {"entity", gauged},
          {"path", "test.persist_gauge.pair"},
          {"value", core::json::array({0.7f, 0.4f})},
        }));
        pin(editor, args({{"entity", painted}, {"path", "sprite.colour"}}));
        pin(editor, args({{"entity", painted}, {"component", "test.persist_gauge"}}));
        // One element of a list of f32.
        pin(editor, args({{"entity", gauged}, {"path", "test.persist_gauge.pair[1]"}}));
        REQUIRE(pins(editor).size() == 3);

        // The JSON of the colour carries each channel as the f64 it widens to; the summary shows the colour (its name
        // says so) as the swatch's value: 0.7f is 178.49999 of 255, so b2.
        const core::json::document colour =
          editor.ok("component.get", args({{"entity", painted}, {"path", "sprite.colour"}}));
        REQUIRE(colour.root()["value"][0].as_f64() == WIDENED);
        CHECK(summary_of(editor, 0) == "#33b266");
        // A whole component has no short form: no JSON.
        CHECK(summary_of(editor, 1).empty());
        // One element of a list of f32 is an f32.
        CHECK(summary_of(editor, 2) == "0.4");
        // The row shows it so; the component pin shows no value.
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const std::string shown = shown_text(editor, panel, scope);
        CAPTURE(shown);
        CHECK(contains(shown, "#33b266"));
        CHECK(contains(shown, "0.4"));
        CHECK_FALSE(contains(shown, "{"));
        CHECK_FALSE(contains(shown, "level"));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - a pin's f64 field keeps its number in full where an f32 field is shortest") {
        editor_test::headless_editor editor = {};
        ecs::component_registry *components = editor.context().engine_context().components;
        REQUIRE(components != nullptr);
        CONJURE_REQUIRE_OK(components->register_component<persist_panel_test::gauge>());
        const std::string gauged = editor.create_entity("Gauged");
        (void) editor.ok("component.add", args({{"entity", gauged}, {"type", "test.persist_gauge"}}));
        (void) editor.ok("play.start");
        (void) editor.ok("component.set", args({
          {"entity", gauged},
          {"path", "test.persist_gauge"},
          {"value", args({{"level", WIDENED}, {"gain", 0.2f}, {"pair", core::json::array({0.7f, 0.4f})}})},
        }));
        pin(editor, args({{"entity", gauged}, {"path", "test.persist_gauge.level"}}));
        pin(editor, args({{"entity", gauged}, {"path", "test.persist_gauge.gain"}}));
        pin(editor, args({{"entity", gauged}, {"path", "test.persist_gauge.pair"}}));
        REQUIRE(pins(editor).size() == 3);
        // By the field, not the number: the f64 field keeps the same number in full.
        CHECK(summary_of(editor, 0) == "0.20000000298023224");
        CHECK(summary_of(editor, 1) == "0.2");
        CHECK(summary_of(editor, 2) == "(0.7, 0.4)");
        // Cut to the length asked for, at a character boundary, ending in the ellipsis.
        const std::string cut = persist_panel::value_summary(editor.context(), pins(editor)[0], 8);
        CHECK(cut == "0.200\xE2\x80\xA6");
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_panel - a script's f32 fields show in their shortest form, by its class or as the inspector") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Tint", {
          {"alpha", scripting::script_field_kind::FLOAT},
          {"weight", scripting::script_field_kind::DOUBLE},
          {"tint", scripting::script_field_kind::COLOR},
          {"count", scripting::script_field_kind::INT32},
        });
        const std::string tinted = editor.create_entity("Tinted");
        (void) editor.ok("script.attach", args({{"entity", tinted}, {"className", "Game.Tint"}}));
        // A class the runtime does not know: its fields are JSON without a description.
        const std::string unknown = editor.create_entity("Unknown");
        (void) editor.ok("script.attach", args({
          {"entity", unknown},
          {"className", "Game.Unknown"},
          {"fields", args({{"aim", core::json::array({0.2f, 0.7f})}, {"scale", 0.2f}})},
        }));
        (void) editor.ok("play.start");
        editor.pump(2);
        (void) editor.ok("component.set", args({
          {"entity", tinted},
          {"path", "script.scripts[0].fields"},
          {"value", args({
            {"alpha", 0.2f},
            {"weight", WIDENED},
            {"tint", core::json::array({0.2f, 0.7f, 0.4f, 1.0f})},
            {"count", 3},
          })},
        }));
        editor.pump(1);
        pin(editor, args({{"entity", tinted}, {"path", "script.scripts[0].fields.alpha"}}));
        pin(editor, args({{"entity", tinted}, {"path", "script.scripts[0].fields.weight"}}));
        pin(editor, args({{"entity", tinted}, {"path", "script.scripts[0].fields.tint"}}));
        pin(editor, args({{"entity", tinted}, {"path", "script.scripts[0].fields.count"}}));
        pin(editor, args({{"entity", unknown}, {"path", "script.scripts[0].fields.aim"}}));
        pin(editor, args({{"entity", unknown}, {"path", "script.scripts[0].fields.scale"}}));
        REQUIRE(pins(editor).size() == 6);
        CHECK(summary_of(editor, 0) == "0.2");
        CHECK(summary_of(editor, 1) == "0.20000000298023224");
        // A COLOR field shows as a colour.
        CHECK(summary_of(editor, 2) == "#33b266");
        CHECK(summary_of(editor, 3) == "3");
        // Without a class, a list of two to four numbers is a vector of f32 and a lone number an f64, as the
        // inspector draws them.
        CHECK(summary_of(editor, 4) == "(0.2, 0.7)");
        CHECK(summary_of(editor, 5) == "0.20000000298023224");
        // Named as people see them: a script's field under its class's own name, "Script" for a class the runtime
        // does not know (its JSON names no class).
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[0]) == "Tint > Alpha");
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[2]) == "Tint > Tint");
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[4]) == "Script > Aim");
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("persist_panel - lists every pin with its scope, target, value and state while playing") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string box = editor.create_entity("Box");
        const std::string gone = editor.create_entity("Gone");
        const std::string grown = editor.create_entity("Grown");
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        (void) editor.ok("component.add", args({{"entity", grown}, {"type", "sprite"}}));
        pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
        pin(editor, args({{"entity", box}, {"component", "transform"}}));
        pin(editor, args({{"entity", gone}}));
        pin(editor, args({{"entity", spawned}, {"path", "transform.position"}}));
        pin(editor, args({{"entity", grown}, {"component", "sprite"}}));
        move_to(editor, thing, 3.0f);
        (void) editor.ok("entity.destroy", args({{"entity", gone}}));
        REQUIRE(pins(editor).size() == 5);

        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const u64 revision = editor.context().revision();
        const std::string shown = shown_text(editor, panel, scope);
        CAPTURE(shown);
        CHECK(panel.rows_drawn() == 5);
        CHECK(items_of(kit::widget_kind::TABLE_ROW).size() == 5);
        CHECK(contains(shown, "Thing"));
        // What a pin keeps, in the inspector's names, as the pinned list words it (3.16.12).
        CHECK(contains(shown, "Transform > Position"));
        CHECK_FALSE(contains(shown, "local_transform"));
        CHECK(contains(shown, "(3, 0, 0)"));
        CHECK(persist_panel::value_summary(editor.context(), pins(editor)[0]) == "(3, 0, 0)");
        // An entity pin shows no value, nor does a whole component.
        CHECK(persist_panel::value_summary(editor.context(), pins(editor)[2]).empty());
        CHECK(persist_panel::value_summary(editor.context(), pins(editor)[1]).empty());
        CHECK(contains(shown, "Box"));
        CHECK(persist_panel::target_text(editor.context(), pins(editor)[1]) == "Transform");
        CHECK(persist_panel::target_text(editor.context(), pins(editor)[2]) == persist_panel::WHOLE_ENTITY);
        CHECK(contains(shown, "Whole entity"));
        CHECK(contains(shown, "destroyed in play: skipped at Stop"));
        // A pin play widened: the entity created in play, the component added in play.
        CHECK(contains(shown, "Spawned"));
        CHECK(contains(shown, "created in play: kept whole"));
        CHECK(contains(shown, "added in play: kept whole"));
        // Reading the values is not an edit.
        CHECK(editor.context().revision() == revision);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - a value pin's edit reads its value before play, an arrow, then its value now") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string box = editor.create_entity("Box");
        const std::string crate = editor.create_entity("Crate");
        move_to(editor, thing, 1.25f);
        (void) editor.ok("play.start");
        const std::string spawned = editor.create_entity("Spawned");
        pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
        pin(editor, args({{"entity", box}, {"component", "transform"}}));
        pin(editor, args({{"entity", crate}}));
        pin(editor, args({{"entity", spawned}, {"path", "transform.position"}}));
        move_to(editor, thing, 3.0f);
        REQUIRE(pins(editor).size() == 4);
        // The value when play started, in the short form of the value now.
        CHECK(persist_panel::before_summary(editor.context(), pins(editor)[0]) == "(1.25, 0, 0)");
        CHECK(persist_panel::value_summary(editor.context(), pins(editor)[0]) == "(3, 0, 0)");
        // No short form for a whole component or entity, and no place before play for an entity new in play.
        CHECK(persist_panel::before_summary(editor.context(), pins(editor)[1]).empty());
        CHECK(persist_panel::before_summary(editor.context(), pins(editor)[2]).empty());
        CHECK(persist_panel::before_summary(editor.context(), pins(editor)[3]).empty());
        const persist_entry thingPin = pins(editor)[0];

        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const std::string shown = shown_text(editor, panel, scope);
        CAPTURE(shown);
        CHECK(in_order(shown, {"Thing", "(1.25, 0, 0)", ARROW, "(3, 0, 0)"}));
        // The entity new in play shows its value now with its note, and no arrow.
        CHECK(contains(shown, "created in play: kept whole"));
        CHECK_FALSE(in_order(shown, {"Spawned", ARROW}));
        // Unchanged, the edit still reads before and now: what Stop keeps is what play started with.
        move_to(editor, thing, 1.25f);
        CHECK(in_order(shown_text(editor, panel, scope), {"Thing", "(1.25, 0, 0)", ARROW, "(1.25, 0, 0)"}));
        (void) editor.ok("play.stop");
        // Outside play there is no before.
        CHECK(persist_panel::before_summary(editor.context(), thingPin).empty());
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_panel - a script field left at its class default reads that default before play") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.Counter", {
          {"count", scripting::script_field_kind::INT32},
          {"speed", scripting::script_field_kind::FLOAT},
        });
        const std::string counter = editor.create_entity("Counter");
        // count is set while editing, speed keeps its class default (0): the snapshot holds count only.
        (void) editor.ok("script.attach", args({
          {"entity", counter},
          {"className", "Game.Counter"},
          {"fields", args({{"count", 2}})},
        }));
        (void) editor.ok("play.start");
        editor.pump(2);
        (void) editor.ok("component.set", args({
          {"entity", counter},
          {"path", "script.scripts[0].fields"},
          {"value", args({{"count", 5}, {"speed", 0.5f}})},
        }));
        pin(editor, args({{"entity", counter}, {"path", "script.scripts[0].fields.count"}}));
        pin(editor, args({{"entity", counter}, {"path", "script.scripts[0].fields.speed"}}));
        REQUIRE(pins(editor).size() == 2);
        CHECK(persist_panel::before_summary(editor.context(), pins(editor)[0]) == "2");
        CHECK(persist_panel::before_summary(editor.context(), pins(editor)[1]) == "0");
        CHECK(summary_of(editor, 0) == "5");
        CHECK(summary_of(editor, 1) == "0.5");
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("persist_panel - Changed by names who changed a pinned value last, and nothing while unchanged") {
        CHECK(persist_panel::changed_by_text(edit_origin::NONE).empty());
        CHECK(persist_panel::changed_by_text(edit_origin::EDITOR) == "editor");
        CHECK(persist_panel::changed_by_text(edit_origin::INSPECTOR) == "inspector");
        CHECK(persist_panel::changed_by_text(edit_origin::GIZMO) == "gizmo drag");
        CHECK(persist_panel::changed_by_text(edit_origin::CLIENT) == "AI client");
        CHECK(persist_panel::changed_by_text(edit_origin::GAME) == "game");
        CHECK(persist_panel::changed_by_text(static_cast<edit_origin>(99)).empty());

        editor_test::headless_editor editor = {};
        const std::string byClient = editor.create_entity("ByClient");
        const std::string byInspector = editor.create_entity("ByInspector");
        const std::string byGame = editor.create_entity("ByGame");
        const std::string still = editor.create_entity("Still");
        (void) editor.ok("play.start");
        for (const std::string &guid : {byClient, byInspector, byGame, still}) {
            pin(editor, args({{"entity", guid}, {"path", "transform.position"}}));
        }
        move_to(editor, byClient, 2.0f);
        {
            const edit_origin_scope inspector(editor.context().play(), edit_origin::INSPECTOR);
            command_request request = {};
            request.name = "entity.set_transform";
            request.args = args({{"entity", byInspector}, {"position", core::json::array({4.0f, 0.0f, 0.0f})}});
            REQUIRE(editor.context().dispatcher().execute(request).has_value());
        }
        // The game moves an entity without a command.
        scene::scene &scene = editor.scene();
        const ecs::entity moved = scene.find_guid(core::uuid::parse(byGame).value());
        math::transform transform = scene.local_transform_of(moved).value();
        transform.position.x = 6.0f;
        CONJURE_REQUIRE_OK(scene.set_local_transform(moved, transform));

        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        // Each row's Changed by cell: the row's text in the record lists its cells in order.
        std::vector<std::string> rows = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_ROW)) {
            rows.emplace_back(record().text_of(item));
        }
        REQUIRE(rows.size() == 4);
        CAPTURE(rows[0]);
        CHECK(contains(rows[0], "AI client"));
        CHECK(contains(rows[1], "inspector"));
        CHECK(contains(rows[2], "game"));
        for (const std::string_view who : {"AI client", "inspector", "game", "editor", "gizmo drag"}) {
            CHECK_FALSE(contains(rows[3], who));
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - an entity destroyed in play is named dimmed, in DIMMED_TEXT, never in faint") {
        // 3.16.12's one dim rule: High contrast's faint is too near its text to read as dimmed.
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string gone = editor.create_entity("Gone");
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", thing}}));
        pin(editor, args({{"entity", gone}}));
        (void) editor.ok("entity.destroy", args({{"entity", gone}}));
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        // The bundled fonts: the names' glyphs are drawn in their inks.
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        for (const std::string_view theme : THEMES) {
            CAPTURE(theme);
            editor.context().user_settings().activeTheme = std::string(theme);
            editor.context().sync_themes();
            draw_panel(editor, panel, scope);
            draw_panel(editor, panel, scope);
            const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
            REQUIRE(rows.size() == 2);
            // The Entity column: its first 150 px.
            const auto entity_cell = [](const kit::record_item &row) {
                return kit::rect{row.bounds.min, math::vec2(row.bounds.min.x + 160.0f, row.bounds.max.y)};
            };
            const kit::token_set &tokens = kit::current()->tokens();
            // Every window of the frame: the table draws its rows in a child window of its own.
            const auto count_in = [&](kit::colour_token colour, const kit::rect &area) {
                const theme_colour wanted = tokens.colour(colour);
                usize count = 0;
                for (const ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
                    if (!window->WasActive) {
                        continue;
                    }
                    for (const ImDrawVert &vertex : window->DrawList->VtxBuffer) {
                        const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
                          vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
                        if (inside && vertex.col == IM_COL32(wanted.r, wanted.g, wanted.b, wanted.a)) {
                            ++count;
                        }
                    }
                }
                return count;
            };
            // The live entity in body text, the gone one dimmed.
            CHECK(count_in(kit::colour_token::BODY_TEXT, entity_cell(rows[0])) > 0);
            CHECK(count_in(kit::colour_token::DIMMED_TEXT, entity_cell(rows[1])) > 0);
            if (tokens.colour(kit::colour_token::FAINT) != tokens.colour(kit::colour_token::DIMMED_TEXT)) {
                CHECK(count_in(kit::colour_token::FAINT, entity_cell(rows[1])) == 0);
            }
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - Unpin removes its pin, Unpin all the rest, and the persist list counts the same pins") {
        // editor UX round 2, item 17: renamed from "..., and the status bar counts the same list": no pins segment.
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("First");
        const std::string second = editor.create_entity("Second");
        const std::string third = editor.create_entity("Third");
        (void) editor.ok("selection.set", args({{"entities", core::json::array({first})}}));
        (void) editor.ok("play.start");
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        draw_panel(editor, panel, scope);
        CHECK(panel.rows_drawn() == 0);
        // Nothing pinned (editor UX round 2, item 17: counted from the persist list, not a status bar segment).
        CHECK(pin_count(editor) == 0);

        // A pin made as the inspector makes one (play_controller from the UI client) shows here and in the persist
        // list: one list.
        persist_request entityPin = {};
        entityPin.entity = editor.scene().find_guid(*core::uuid::parse(first));
        REQUIRE(editor.context().play().pin(entityPin).has_value());
        REQUIRE(pins(editor).size() == 1);
        draw_panel(editor, panel, scope);
        CHECK(panel.rows_drawn() == 1);
        // editor UX round 2, item 17: a count from the persist list, not the removed status bar text.
        CHECK(pin_count(editor) == 1);

        pin(editor, args({{"entity", second}, {"path", "transform.position"}}));
        pin(editor, args({{"entity", third}, {"component", "transform"}}));
        draw_panel(editor, panel, scope);
        CHECK(panel.rows_drawn() == 3);
        CHECK(pin_count(editor) == 3); // editor UX round 2, item 17: the count, not the status bar text.
        const u64 revision = editor.context().revision();

        // The row of the field pin (the second).
        draw_panel(editor, panel, scope);
        REQUIRE(unpin_ids().size() == 3);
        activate(editor, panel, scope, unpin_ids()[1]);
        REQUIRE(pins(editor).size() == 2);
        CHECK(pins(editor)[0].scope == persist_scope::ENTITY);
        CHECK(pins(editor)[1].scope == persist_scope::COMPONENT);
        CHECK(panel.rows_drawn() == 2);
        CHECK(pin_count(editor) == 2); // editor UX round 2, item 17: the count, not the status bar text.
        // The row of the component pin, now the second.
        REQUIRE(unpin_ids().size() == 2);
        activate(editor, panel, scope, unpin_ids()[1]);
        REQUIRE(pins(editor).size() == 1);
        CHECK(pins(editor)[0].scope == persist_scope::ENTITY);

        pin(editor, args({{"entity", second}}));
        draw_panel(editor, panel, scope);
        const kit::record_item *all = record().find(persist_panel::UNPIN_ALL_KEY);
        REQUIRE(all != nullptr);
        CHECK(record().text_of(*all) == persist_panel::UNPIN_ALL_LABEL);
        activate(editor, panel, scope, all->id);
        CHECK(pins(editor).empty());
        CHECK(panel.rows_drawn() == 0);
        CHECK(pin_count(editor) == 0); // editor UX round 2, item 17: the count, not the status bar text.
        // Unpinning is UI state, never a scene edit.
        CHECK(editor.context().revision() == revision);
        CHECK(editor.saw_event("persist.changed"));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - while editing it explains pins and shows the last stop's report until the next play") {
        editor_test::headless_editor editor = {};
        const std::string kept = editor.create_entity("Kept");
        const std::string lost = editor.create_entity("Lost");
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        std::string shown = shown_text(editor, panel, scope);
        CHECK(contains(shown, "Pins are chosen while playing"));
        CHECK_FALSE(contains(shown, "toolbar"));
        CHECK_FALSE(contains(shown, "Last stop"));
        CHECK(panel.skips_drawn() == 0);

        (void) editor.ok("play.start");
        pin(editor, args({{"entity", kept}, {"path", "transform.position"}}));
        pin(editor, args({{"entity", lost}}));
        move_to(editor, kept, 2.0f);
        (void) editor.ok("entity.destroy", args({{"entity", lost}}));
        (void) editor.ok("play.stop");
        shown = shown_text(editor, panel, scope);
        CAPTURE(shown);
        CHECK(contains(shown, "Pins are chosen while playing"));
        CHECK(contains(shown, "Last stop: 1 pinned applied (undo: \"Persist from play (1)\")."));
        CHECK(contains(shown, "1 skipped:"));
        CHECK(contains(shown, "Lost"));
        CHECK(contains(shown, "ENTITY_DESTROYED"));
        CHECK(panel.skips_drawn() == 1);
        // The skipped pin is a row of a table of its own: the entity, what it kept, why.
        REQUIRE(record().find(persist_panel::SKIPPED_KEY) != nullptr);
        CHECK(items_of(kit::widget_kind::TABLE_ROW).size() == 1);
        CHECK(panel.rows_drawn() == 0);

        // The next play starts clean: no report while playing, none after a stop without pins.
        (void) editor.ok("play.start");
        shown = shown_text(editor, panel, scope);
        CHECK_FALSE(contains(shown, "Last stop"));
        CHECK(contains(shown, "Nothing pinned."));
        // The toolbar's Persist pill lists the pins and pins nothing (04b 3.16.11): the hint names the Inspector only.
        CHECK_FALSE(contains(shown, "toolbar"));
        (void) editor.ok("play.stop");
        shown = shown_text(editor, panel, scope);
        CHECK_FALSE(contains(shown, "Last stop"));
        CHECK(panel.skips_drawn() == 0);
    }

    TEST_CASE("persist_panel - its tab's badge counts the pins of the play session, none while editing or unpinned") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string box = editor.create_entity("Box");
        persist_panel panel = {};
        const auto badge = [&]() {
            kit::panel_chrome chrome("Persist", "persist");
            kit::panel_shell shell(chrome);
            panel.decorate(editor.context(), shell);
            CHECK(chrome.decoration().badgeTone == kit::tone::PERSIST);
            return chrome.decoration().badge;
        };
        CHECK(badge().empty());
        (void) editor.ok("play.start");
        CHECK(badge().empty());
        pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
        CHECK(badge() == "1");
        pin(editor, args({{"entity", box}}));
        CHECK(badge() == "2");
        CHECK(badge() == std::to_string(editor.context().play().persisted().size()));
        (void) editor.ok("play.stop");
        CHECK(badge().empty());
    }

    TEST_CASE("persist_panel - component_label, field_label and append_entity_label name a pin's pieces") {
        CHECK(persist_panel::component_label("conjure.scene.local_transform") == "local_transform");
        CHECK(persist_panel::component_label("plain") == "plain");
        CHECK(persist_panel::component_label("").empty());
        CHECK(persist_panel::component_label("ends.with.").empty());

        persist_entry field = {};
        field.scope = persist_scope::FIELD;
        field.component = "conjure.scripting.script_component";
        field.path = "conjure.scripting.script_component.scripts[0].fields.x";
        CHECK(persist_panel::field_label(field) == "scripts[0].fields.x");
        field.component = "conjure.scene.local_transform";
        field.path = "conjure.scene.local_transform.position";
        CHECK(persist_panel::field_label(field) == "position");
        persist_entry component = field;
        component.scope = persist_scope::COMPONENT;
        component.path.clear();
        CHECK(persist_panel::field_label(component).empty());
        persist_entry entity = {};
        entity.scope = persist_scope::ENTITY;
        CHECK(persist_panel::field_label(entity).empty());

        editor_test::headless_editor editor = {};
        const std::string named = editor.create_entity("Named");
        const scene::scene &scene = editor.scene();
        // Appended: what the text held stays.
        std::string text = "> ";
        persist_panel::append_entity_label(text, &scene, *core::uuid::parse(named));
        CHECK(text == "> Named");
        // Gone (destroyed in play, or never there) or without a scene: the guid's first group and the ellipsis.
        const core::uuid unknown = core::uuid::generate();
        text.clear();
        persist_panel::append_entity_label(text, &scene, unknown);
        CHECK(text == unknown.to_string().substr(0, 8) + "\xE2\x80\xA6");
        text.clear();
        persist_panel::append_entity_label(text, nullptr, *core::uuid::parse(named));
        CHECK(text == named.substr(0, 8) + "\xE2\x80\xA6");
    }

    TEST_CASE("regression - phase3a polish-5 the Persist panel and the pinned list name a gone entity alike") {
        // One wording: the toolbar's pinned list names a pin's entity through append_entity_label, the Persist
        // panel's own: "992d13ba..." for an entity that is gone, never the full guid in one and the short in the other.
        editor_test::headless_editor editor = {};
        const scene::scene &scene = editor.scene();
        const core::uuid gone = core::uuid::generate();
        std::string label = {};
        persist_panel::append_entity_label(label, &scene, gone);
        CHECK(label.size() == 8 + 3);
        CHECK(label.starts_with(gone.to_string().substr(0, 8)));
        CHECK(label.find(gone.to_string()) == std::string::npos);
    }

    TEST_CASE("persist_panel - target_title names a pin's component and field as the inspector shows them") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("component.add", args({{"entity", thing}, {"type", "sprite"}}));
        (void) editor.ok("component.add", args({{"entity", other}, {"type", "sprite"}}));
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
        pin(editor, args({{"entity", thing}, {"component", "sprite"}}));
        // On another entity: a field pin inside a pinned component is the component's.
        pin(editor, args({{"entity", other}, {"path", "sprite.colour"}}));
        REQUIRE(pins(editor).size() == 3);
        // The inspector's section titles and row labels (04b 3.16.12), never the registered names.
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[0]) == "Transform > Position");
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[1]) == "Sprite");
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[2]) == "Sprite > Colour");
        CHECK(persist_panel::value_summary(editor.context(), pins(editor)[2]) == "#ffffff");
        // An entity pin names no component; once its entity is destroyed, a field pin still names what it kept.
        persist_entry entity = {};
        entity.scope = persist_scope::ENTITY;
        CHECK(persist_panel::target_title(editor.context(), entity).empty());
        (void) editor.ok("entity.destroy", args({{"entity", thing}}));
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[0]) == "Transform > Position");
        CHECK(persist_panel::value_summary(editor.context(), pins(editor)[0]).empty());
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("persist_panel - a destroyed script's field falls back to Script, a malformed path is worded as it is") {
        editor_test::headless_editor editor = {};
        register_script_class(editor, "Game.CellBehaviour", {{"revealed", scripting::script_field_kind::BOOL}});
        const std::string cell = editor.create_entity("Cell");
        (void) editor.ok("script.attach", args({{"entity", cell}, {"className", "Game.CellBehaviour"}}));
        (void) editor.ok("play.start");
        editor.pump(2);
        pin(editor, args({{"entity", cell}, {"path", "script.scripts[0].fields.revealed"}}));
        REQUIRE(pins(editor).size() == 1);
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[0]) == "CellBehaviour > Revealed");
        // Without the entity the class cannot be read: the component's own title.
        (void) editor.ok("entity.destroy", args({{"entity", cell}}));
        CHECK(persist_panel::target_title(editor.context(), pins(editor)[0]) == "Script > Revealed");
        // A path that is not "scripts[<index>].fields.<name>" is worded as any other path.
        persist_entry odd = pins(editor)[0];
        odd.path = "conjure.scripting.script_component.scripts[x].fields.y";
        CHECK(persist_panel::target_title(editor.context(), odd) == "Script > Scripts [x] > Fields > Y");
        odd.path = "conjure.scripting.script_component.scripts";
        CHECK(persist_panel::target_title(editor.context(), odd) == "Script > Scripts");
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("persist_panel - target_text names an entity pin's keep whole, a value or component pin by its title") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string family = editor.create_entity("Family");
        const std::string valued = editor.create_entity("Valued");
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", thing}}));
        pin(editor, args({{"entity", family}, {"children", true}}));
        pin(editor, args({{"entity", valued}, {"path", "transform.position"}}));
        REQUIRE(pins(editor).size() == 3);
        CHECK(persist_panel::target_text(editor.context(), pins(editor)[0]) == "Whole entity");
        CHECK(persist_panel::target_text(editor.context(), pins(editor)[1]) == "Whole entity + children");
        CHECK(persist_panel::target_text(editor.context(), pins(editor)[2]) == "Transform > Position");
        CHECK(persist_panel::target_text(editor.context(), pins(editor)[2]) ==
          persist_panel::target_title(editor.context(), pins(editor)[2]));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - the table follows the mockup's template, the unpin persist-toned") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        // Five headers (3.16.3: 150 170 1fr 150 26): Entity, Value, the edit, Changed by and the unpin's.
        std::vector<kit::record_item> headers = {};
        for (const kit::record_item &item : items_of(kit::widget_kind::TABLE_HEADER)) {
            if (record().key_of(item) == "header") {
                headers.push_back(item);
            }
        }
        REQUIRE(headers.size() == 5);
        CHECK(record().text_of(headers[0]) == "Entity");
        CHECK(record().text_of(headers[1]) == "Value");
        CHECK(record().text_of(headers[2]) == "Edit, before to now");
        CHECK(record().text_of(headers[3]) == "Changed by");
        CHECK(record().text_of(headers[4]).empty());
        CHECK(headers[0].bounds.width() == doctest::Approx(150.0f));
        CHECK(headers[1].bounds.width() == doctest::Approx(170.0f));
        CHECK(headers[3].bounds.width() == doctest::Approx(150.0f));
        CHECK(headers[4].bounds.width() == doctest::Approx(26.0f));
        CHECK(headers[1].bounds.min.x - headers[0].bounds.max.x == doctest::Approx(10.0f));
        CHECK(headers[3].bounds.min.x - headers[2].bounds.max.x == doctest::Approx(10.0f));
        // Not selectable, as in the mockup: a row takes no hover.
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 1);
        CHECK(rows[0].bounds.height() == doctest::Approx(30.0f));
        scope.set_mouse(rows[0].bounds.centre(), false);
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        CHECK(items_of(kit::widget_kind::TABLE_ROW)[0].fill == kit::colour_token::CLEAR);
        // The unpin: the persist tone's pin toggle with the remove icon, named for what it does, in its 26 px column.
        const kit::record_item *unpin = record().find(persist_panel::UNPIN_KEY);
        REQUIRE(unpin != nullptr);
        CHECK(unpin->kind == kit::widget_kind::PIN_TOGGLE);
        CHECK(unpin->fill == kit::colour_token::PERSIST_SOFT);
        CHECK(unpin->text == kit::colour_token::PERSIST);
        CHECK(record().text_of(*unpin) == "Unpin");
        CHECK(unpin->bounds.min.x >= headers[4].bounds.min.x);
        CHECK(unpin->bounds.max.x <= headers[4].bounds.max.x);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - in play the body runs from edge to edge, while editing its sentences keep the padding") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        CHECK(body_inset() > 0.0f);
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        CHECK(body_inset() == doctest::Approx(0.0f));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - Unpin all is disabled without pins, and the empty table says how to pin") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        const std::string shown = shown_text(editor, panel, scope);
        const kit::record_item *all = record().find(persist_panel::UNPIN_ALL_KEY);
        REQUIRE(all != nullptr);
        CHECK(all->has(kit::item_state_flags::DISABLED));
        const kit::record_item *empty = record().find(persist_panel::EMPTY_KEY);
        REQUIRE(empty != nullptr);
        CHECK(empty->kind == kit::widget_kind::EMPTY_STATE);
        CHECK(contains(shown, "Nothing pinned."));
        CHECK(record().find(persist_panel::TABLE_KEY) == nullptr);
        // Pressed while disabled, nothing is asked of the play controller (which would warn without pins).
        const u32 warnings = editor.log().count(core::log_level::WARN);
        activate(editor, panel, scope, all->id);
        CHECK(editor.log().count(core::log_level::WARN) == warnings);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("persist_panel - a skipped pin's message shows whole in a tooltip over its reason") {
        editor_test::headless_editor editor = {};
        const std::string lost = editor.create_entity("Lost");
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", lost}, {"path", "transform.position"}}));
        (void) editor.ok("entity.destroy", args({{"entity", lost}}));
        (void) editor.ok("play.stop");
        const persist_report &report = editor.context().play().last_persist_report();
        REQUIRE(report.skipped.size() == 1);
        REQUIRE_FALSE(report.skipped[0].message.empty());
        draw_panel(editor, panel, scope);
        draw_panel(editor, panel, scope);
        const std::vector<kit::record_item> rows = items_of(kit::widget_kind::TABLE_ROW);
        REQUIRE(rows.size() == 1);
        CHECK(contains(std::string(record().text_of(rows[0])), "Transform > Position"));
        // Over the reason's column, the message whole after ImGui's tooltip delay.
        scope.set_mouse(math::vec2(rows[0].bounds.max.x - 100.0f, rows[0].bounds.centre().y), false);
        for (int frame = 0; frame < 40; ++frame) {
            draw_panel(editor, panel, scope);
        }
        bool shown = false;
        for (const kit::record_item &item : items_of(kit::widget_kind::LABEL)) {
            shown = shown || record().text_of(item) == report.skipped[0].message;
        }
        CHECK(shown);
    }

    TEST_CASE("persist_panel - zero canary vertices and zero stock items in all six themes at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        const std::string thing = editor.create_entity("Thing");
        const std::string lost = editor.create_entity("Lost");
        persist_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        kit_test::kit_probe_scope probe;
        // Editing with a last stop to report (a skipped pin), then playing with pins of every kind.
        (void) editor.ok("play.start");
        pin(editor, args({{"entity", lost}, {"path", "transform.position"}}));
        (void) editor.ok("entity.destroy", args({{"entity", lost}}));
        (void) editor.ok("play.stop");
        for (const bool playing : {false, true}) {
            if (playing) {
                (void) editor.ok("play.start");
                pin(editor, args({{"entity", thing}, {"path", "transform.position"}}));
                pin(editor, args({{"entity", thing}, {"component", "transform"}}));
                pin(editor, args({{"entity", lost}}));
            }
            for (const std::string_view name : THEMES) {
                editor.context().user_settings().activeTheme = std::string(name);
                editor.context().sync_themes();
                REQUIRE(editor.context().themes().active().name == name);
                for (const f32 scale : {1.0f, 1.5f}) {
                    CAPTURE(playing);
                    CAPTURE(name);
                    CAPTURE(scale);
                    uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                    draw_panel(editor, panel, scope);
                    probe.reset();
                    draw_panel(editor, panel, scope);
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.stock_labels().empty());
                    CHECK(probe.kit_items() > 0);
                    CHECK(uiKit.kit().canary_warnings() == 0);
                }
            }
        }
        (void) editor.ok("play.stop");
    }
}
