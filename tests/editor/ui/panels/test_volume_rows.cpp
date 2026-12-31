#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/core/component_access.h"
#include "editor/core/property_help.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/widget_look.h"
#include "editor/ui/copy_name_menu.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/editor/undo_stack.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// editor/ui/volume_rows.h: the Inspector's rows of a Post Process Volume. A setting is a tick and its value in one row,
// for one volume and for several selected together.

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace volume_test {
    using kind = kit::widget_kind;

    constexpr std::string_view TYPE = "conjure.renderer.post_process_volume";

    // Two volumes selected together: the Inspector shows the numbers of the last one.
    constexpr usize OTHER = 0;
    constexpr usize SHOWN = 1;

    struct setting {
        std::string_view value = {};
        std::string_view tick = {};
    };

    constexpr std::array<setting, 16> SETTINGS = {{
        {"exposure", "overrideExposure"},
        {"manualEv100", "overrideManualEv100"},
        {"exposureCompensation", "overrideExposureCompensation"},
        {"minEv100", "overrideMinEv100"},
        {"maxEv100", "overrideMaxEv100"},
        {"adaptationSpeedUp", "overrideAdaptationSpeedUp"},
        {"adaptationSpeedDown", "overrideAdaptationSpeedDown"},
        {"tonemap", "overrideTonemap"},
        {"agxLook", "overrideAgxLook"},
        {"reinhardWhitePoint", "overrideReinhardWhitePoint"},
        {"bloomEnabled", "overrideBloomEnabled"},
        {"bloomIntensity", "overrideBloomIntensity"},
        {"ssaoEnabled", "overrideSsaoEnabled"},
        {"ssaoRadius", "overrideSsaoRadius"},
        {"ssaoIntensity", "overrideSsaoIntensity"},
        {"ssaoThickness", "overrideSsaoThickness"},
    }};

    /// <summary>
    /// The Inspector over new volumes, all of them selected. A row is asked for by its value's field name.
    /// </summary>
    struct inspector {
        editor_test::headless_editor editor = {};
        std::vector<std::string> volumes = {};
        property_drawer_registry drawers = {};
        inspector_panel panel{drawers};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit ui = {};

        inspector() :
            inspector(1) {}

        explicit inspector(usize count) {
            for (usize index = 0; index < count; ++index) {
                volumes.push_back(editor.create_entity(std::format("Cave {}", index + 1)));
                (void) editor.ok("component.add", core::json::object({{"entity", volumes.back()}, {"type", TYPE}}));
            }
            select();
        }

        void select() {
            auto entities = core::json::document::array();
            for (const auto &volume : volumes) {
                entities.push_back(std::string_view(volume));
            }
            (void) editor.ok("selection.set", core::json::object({{"entities", entities}}));
            refresh();
        }

        void draw(u32 activate = 0) {
            editor_ui_test::draw_kit_panel(editor, panel, scope, activate);
        }

        void refresh() {
            draw();
            draw();
        }

        // What the component holds.

        template <typename ValueType>
        void set(std::string_view field, const ValueType &value, usize volume = 0) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", volumes[volume]}, {"path", std::format("{}.{}", TYPE, field)}, {"value", value},
            }));
            refresh();
        }

        [[nodiscard]] core::json::document component(usize volume = 0) {
            const auto got = editor.ok("component.get", core::json::object({
              {"entity", volumes[volume]}, {"path", TYPE},
            }));
            return core::json::document::from_value(got.root()["value"]);
        }

        [[nodiscard]] core::json::document get(std::string_view field, usize volume = 0) {
            return core::json::document::from_value(component(volume).root()[field]);
        }

        [[nodiscard]] f32 number_of(std::string_view field, usize volume = 0) {
            return get(field, volume).root().as_f32();
        }

        [[nodiscard]] bool flag_of(std::string_view field, usize volume = 0) {
            const auto held = get(field, volume);
            REQUIRE(held.root().is_bool());
            return held.root().as_bool();
        }

        [[nodiscard]] std::vector<core::json::document> components() {
            std::vector<core::json::document> all = {};
            for (usize index = 0; index < volumes.size(); ++index) {
                all.push_back(component(index));
            }
            return all;
        }

        // What the last frame drew.

        [[nodiscard]] const kit::frame_record &record() {
            return ui.kit().record();
        }

        [[nodiscard]] std::string text(const kit::record_item &item) {
            return std::string(record().text_of(item));
        }

        [[nodiscard]] std::vector<kit::record_item> section() {
            std::vector<kit::record_item> items = {};
            bool inside = false;
            for (const auto &item : record().items()) {
                if (item.kind == kind::SECTION) {
                    inside = record().key_of(item) == TYPE;
                }
                if (inside) {
                    items.push_back(item);
                }
            }
            return items;
        }

        [[nodiscard]] bool shows(std::string_view field) {
            const auto items = section();
            return std::ranges::any_of(items, [&](const kit::record_item &item) {
                return item.kind == kind::PROPERTY_ROW && record().key_of(item) == std::format("/{}", field);
            });
        }

        [[nodiscard]] kit::record_item row(std::string_view field) {
            CAPTURE(field);
            for (const auto &item : section()) {
                if (item.kind == kind::PROPERTY_ROW && record().key_of(item) == std::format("/{}", field)) {
                    return item;
                }
            }
            FAIL("no such row");
            return {};
        }

        [[nodiscard]] std::vector<kit::record_item> parts(kind type, std::string_view field) {
            const auto area = row(field).bounds;
            std::vector<kit::record_item> found = {};
            for (const auto &item : section()) {
                if (item.kind == type && item.bounds.min.x >= area.min.x - 0.5f &&
                  item.bounds.max.x <= area.max.x + 0.5f && item.bounds.min.y >= area.min.y - 0.5f &&
                  item.bounds.max.y <= area.max.y + 0.5f) {
                    found.push_back(item);
                }
            }
            return found;
        }

        [[nodiscard]] kit::record_item part(kind type, std::string_view field, usize index = 0) {
            const auto found = parts(type, field);
            CAPTURE(field);
            REQUIRE(found.size() > index);
            return found[index];
        }

        [[nodiscard]] kit::record_item tick(std::string_view field) {
            return part(kind::CHECKBOX, field);
        }

        [[nodiscard]] kit::record_item number(std::string_view field, usize axis = 0) {
            return part(kind::NUMBER_FIELD, field, axis);
        }

        [[nodiscard]] kit::record_item choice(std::string_view field) {
            return part(kind::DROPDOWN, field);
        }

        [[nodiscard]] kit::record_item menu_item(std::string_view label) {
            for (const auto &item : record().items()) {
                if (item.kind == kind::MENU_ITEM && record().key_of(item) == label) {
                    return item;
                }
            }
            CAPTURE(label);
            FAIL("no such menu item");
            return {};
        }

        /// <summary>
        /// Every row of the section as "Label /pointer", and the headings between them as "# Heading".
        /// </summary>
        [[nodiscard]] std::vector<std::string> layout() {
            std::vector<std::string> lines = {};
            for (const auto &item : section()) {
                if (item.kind == kind::PROPERTY_ROW) {
                    lines.push_back(std::format("{} {}", record().text_of(item), record().key_of(item)));
                } else if (item.kind == kind::LABEL && item.role == kit::type_role::HEADING) {
                    lines.push_back(std::format("# {}", record().text_of(item)));
                }
            }
            return lines;
        }

        // What a person does.

        [[nodiscard]] math::vec2 label_at(std::string_view field) {
            return row(field).bounds.min + math::vec2(60.0f, 11.0f);
        }

        void press(u32 id) {
            draw(id);
            draw();
        }

        void toggle(std::string_view field) {
            press(tick(field).id);
            draw();
        }

        void enter(u32 id, const char *typed) {
            editor_ui_test::activate_text_field(id);
            refresh();
            kit_test::type_text(typed);
            draw();
            kit_test::key(ImGuiKey_Enter, true);
            draw();
            kit_test::key(ImGuiKey_Enter, false);
            refresh();
        }

        void choose(std::string_view field, std::string_view name) {
            press(choice(field).id);
            u32 chosen = 0;
            for (const auto &item : record().items()) {
                if (item.kind == kind::LIST_ROW && record().text_of(item) == name) {
                    chosen = item.id;
                }
            }
            CAPTURE(name);
            REQUIRE(chosen != 0);
            press(chosen);
            draw();
        }

        void open_menu(std::string_view field) {
            editor_ui_test::right_click_row(label_at(field), [&] { draw(); });
        }

        void close_menu() {
            // Escape closes a popup only with it.
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            kit_test::key(ImGuiKey_Escape, true);
            draw();
            kit_test::key(ImGuiKey_Escape, false);
            draw();
        }

        [[nodiscard]] bool can_choose(std::string_view label) {
            return !menu_item(label).has(kit::item_state_flags::DISABLED);
        }

        void menu(std::string_view field, std::string_view label) {
            open_menu(field);
            REQUIRE(can_choose(label));
            press(menu_item(label).id);
            draw();
        }

        void shift_click(std::string_view field, ImGuiMouseButton button) {
            const auto at = label_at(field);
            ImGuiIO &io = ImGui::GetIO();
            io.AddMousePosEvent(at.x, at.y);
            kit_test::key(ImGuiMod_Shift, true);
            draw();
            io.AddMouseButtonEvent(button, true);
            draw();
            io.AddMouseButtonEvent(button, false);
            draw();
            kit_test::key(ImGuiMod_Shift, false);
            io.AddMousePosEvent(-1000.0f, -1000.0f);
            draw();
        }

        void alt_click(std::string_view field) {
            editor_ui_test::alt_click(label_at(field), [&] { draw(); });
        }

        void mouse(const math::vec2 &at, bool down) {
            scope.set_mouse(at, down);
            draw();
        }

        /// <summary>
        /// Presses a number and drags it 60 px to the right. The button stays down: release() lets it go.
        /// </summary>
        void hold(std::string_view field) {
            const auto from = number(field).bounds.centre();
            mouse(from, false);
            mouse(from, true);
            for (const f32 way : {20.0f, 40.0f, 60.0f}) {
                mouse(from + math::vec2(way, 0.0f), true);
            }
        }

        void release(std::string_view field) {
            mouse(number(field).bounds.centre() + math::vec2(60.0f, 0.0f), false);
            mouse(math::vec2(-1000.0f, -1000.0f), false);
        }

        // Undo and Play.

        [[nodiscard]] usize depth() {
            return editor.context().undo().cursor();
        }

        void undo() {
            (void) editor.ok("history.undo");
            refresh();
        }

        /// <summary>
        /// An action that changes the volumes in one step: Undo takes all of it back, and Redo brings all of it again.
        /// </summary>
        void one_step(const std::function<void()> &act) {
            const auto before = components();
            const auto start = depth();
            act();
            const auto after = components();
            CHECK_FALSE(after == before);
            REQUIRE(depth() == start + 1);
            undo();
            CHECK(components() == before);
            (void) editor.ok("history.redo");
            refresh();
            CHECK(components() == after);
        }

        void play() {
            (void) editor.ok("play.start");
            select();
        }

        void pin(std::string_view path) {
            (void) editor.ok("play.persist", core::json::object({
              {"entity", volumes[0]}, {"path", std::format("{}.{}", TYPE, path)},
            }));
            refresh();
        }

        [[nodiscard]] std::vector<std::string> pins() {
            std::vector<std::string> pointers = {};
            for (const auto &entry : editor.context().play().persisted().entries()) {
                pointers.push_back(entry.scope == persist_scope::COMPONENT ? "component" : entry.pointer);
            }
            std::ranges::sort(pointers);
            return pointers;
        }
    };

    struct comparison : inspector {
        std::string eye = {};

        comparison() {
            const auto components = core::json::object({
              {"camera", core::json::object({{"priority", 50}})},
              {"post_process", core::json::object({{"priority", 10}, {"overridePostProcess", true}})},
            });
            const auto created = editor.ok("entity.create", core::json::object({
              {"name", "Main Camera"}, {"components", components},
            }));
            eye = created.root()["guid"].as_string();
            editor.pump(2);
            select();
            set("priority", 10);
        }

        void camera(std::string_view path, bool enabled) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", eye}, {"path", path}, {"value", enabled},
            }));
            refresh();
        }

        // Reassemble the painted link and the amber words across line breaks.
        [[nodiscard]] std::string note(usize index = 0) {
            const kit::record_item *card = nullptr;
            for (const auto &item : record().items()) {
                if (record().key_of(item) == "priority_note") {
                    if (index == 0) {
                        card = &item;
                        break;
                    }
                    --index;
                }
            }
            if (card == nullptr) {
                return {};
            }
            std::string message = {};
            for (const auto &item : record().items()) {
                if ((item.kind == kind::BUTTON || item.kind == kind::LABEL) &&
                  card->bounds.contains(item.bounds.centre())) {
                    const auto piece = record().text_of(item);
                    if (!piece.empty() && !message.empty() && message.back() != ' ' && piece.front() != ' ') {
                        message += ' ';
                    }
                    message += piece;
                }
            }
            return message;
        }

        [[nodiscard]] bool says(std::string_view label) {
            return std::ranges::any_of(record().items(), [&](const kit::record_item &item) {
                return record().text_of(item) == label;
            });
        }
    };
}

TEST_SUITE("editor/ui/panels/volume_rows") {
    using namespace volume_test;

    TEST_CASE("volume_rows - a tie links to the camera and a stronger volume links back") {
        comparison view = {};
        CHECK(view.note().empty());
        view.set("overrideBloomIntensity", true);
        const auto depth = view.depth();
        CHECK(view.note() == "Main Camera (10) sets Bloom intensity instead of Cave 1 (10). The camera wins a tie.");
        const auto mark = CONJURE_REQUIRE_NOT_NULL(view.record().find("camera_mark"));
        CHECK(mark.bounds.min.x > view.number("bloomIntensity").bounds.max.x);
        view.press(CONJURE_REQUIRE_NOT_NULL(view.record().find("priority_target")).id);
        CHECK(view.editor.context().selection().primary().to_string() == view.eye);
        CHECK(view.depth() == depth);
        CHECK(view.says("Post Process"));
        CHECK(view.says("Ambient Occlusion"));
        CHECK(view.says("Priority"));
        CHECK(view.note() == "Main Camera (10) sets Bloom intensity instead of Cave 1 (10). The camera wins a tie.");
        view.set("priority", 11);
        CHECK(view.note() == "Cave 1 (11) sets Bloom intensity because its priority is higher than Main Camera (10).");
        view.press(CONJURE_REQUIRE_NOT_NULL(view.record().find("priority_target")).id);
        CHECK(view.editor.context().selection().primary().to_string() == view.volumes.front());
        CHECK(view.record().find("camera_mark") == nullptr);
        view.set("priority", 5);
        CHECK(view.note() == "Main Camera (10) sets Bloom intensity because its priority is higher than Cave 1 (5).");
    }

    TEST_CASE("volume_rows - a fade names the blend and a switch joins only at half weight") {
        comparison view = {};
        view.set("priority", 11);
        view.set("fadeDistance", 2.0);
        view.set("overrideBloomIntensity", true);
        view.set("overrideBloomEnabled", true);
        view.set("offset", core::json::array({2.5, 0.0, 0.0}));
        // Three quarters through the fade leaves 15.625% after smoothstep.
        CHECK(view.note() == "Cave 1 (11) blends Bloom intensity at 15.6% in the fade with Main Camera (10).");
        view.set("offset", core::json::array({2.0, 0.0, 0.0}));
        CHECK(view.note() == "Cave 1 (11) sets Bloom enabled because its priority is higher than Main Camera (10).");
        CHECK(view.note(1) == "Cave 1 (11) blends Bloom intensity at 50% in the fade with Main Camera (10).");
        view.set("offset", core::json::array({3.0, 0.0, 0.0}));
        CHECK(view.note().empty());
    }

    TEST_CASE("volume_rows - only enabled groups and participating fields get a note") {
        comparison view = {};
        view.set("overrideSsaoIntensity", true);
        CHECK(view.note().empty());
        view.camera("post_process.overrideSsao", true);
        CHECK(view.note() == "Main Camera (10) sets SSAO intensity instead of Cave 1 (10). The camera wins a tie.");
        view.set("overrideMaxEv100", true);
        view.camera("post_process.overridePostProcess", false);
        CHECK(view.note() == "Main Camera (10) sets SSAO intensity instead of Cave 1 (10). The camera wins a tie.");
        view.camera("camera.postProcess", false);
        CHECK(view.note().empty());
        CHECK(view.says("Post processing is off on the game camera."));
        CHECK(view.record().find("camera_mark") == nullptr);
        (void) view.editor.ok("selection.set", core::json::object({{"entities", core::json::array({view.eye})}}));
        view.refresh();
        CHECK(view.says("Post processing is off on this camera."));
        view.camera("camera.postProcess", true);
        view.select();
        REQUIRE_FALSE(view.note().empty());
        for (const bool enabled : {false, true}) {
            (void) view.editor.ok("component.set_enabled", core::json::object({
              {"entity", view.eye}, {"type", "post_process"}, {"enabled", enabled},
            }));
            view.refresh();
            CHECK(view.note().empty() == !enabled);
        }
        view.set("overrideSsaoIntensity", false);
        CHECK(view.note().empty());
    }

    TEST_CASE("volume_rows - a third stronger source is the actual linked winner until removed") {
        comparison view = {};
        view.set("overrideBloomIntensity", true);
        const auto door = view.editor.create_entity("Door");
        (void) view.editor.ok("component.add", core::json::object({{"entity", door}, {"type", TYPE}}));
        view.volumes.push_back(door);
        view.set("priority", 12, 1);
        view.set("overrideBloomIntensity", true, 1);
        view.volumes.pop_back();
        view.select();
        CHECK(view.note() == "Door (12) sets Bloom intensity because its priority is higher than Cave 1 (10).");
        CHECK(view.record().find("camera_mark") == nullptr);
        (void) view.editor.ok("component.remove", core::json::object({{"entity", door}, {"type", TYPE}}));
        view.refresh();
        CHECK(view.note() == "Main Camera (10) sets Bloom intensity instead of Cave 1 (10). The camera wins a tie.");
    }

    TEST_CASE("volume_rows - changing the game camera updates the link and drops a disabled volume") {
        comparison view = {};
        view.set("overrideBloomIntensity", true);
        const auto components = core::json::object({
          {"camera", core::json::object({{"priority", 49}})},
          {"post_process", core::json::object({{"priority", 12}, {"overridePostProcess", true}})},
        });
        const auto other = view.editor.ok("entity.create", core::json::object({
          {"name", "Rear"}, {"components", components},
        }));
        view.editor.pump(2);
        view.select();
        CHECK(view.note().starts_with("Main Camera (10) sets Bloom intensity"));
        (void) view.editor.ok("component.set", core::json::object({
          {"entity", view.eye}, {"path", "camera.priority"}, {"value", 48},
        }));
        view.refresh();
        CHECK(view.note() == "Rear (12) sets Bloom intensity because its priority is higher than Cave 1 (10).");
        view.press(CONJURE_REQUIRE_NOT_NULL(view.record().find("priority_target")).id);
        CHECK(view.editor.context().selection().primary().to_string() == other.root()["guid"].as_string());
        REQUIRE_FALSE(view.note().empty());
        (void) view.editor.ok("component.set_enabled", core::json::object({
          {"entity", view.volumes.front()}, {"type", TYPE}, {"enabled", false},
        }));
        view.refresh();
        CHECK(view.note().empty());
    }

    /*-----------------------------------------------------------------------*/
    // The table

    TEST_CASE("volume_rows - the rows keep their order under four headings whatever is set") {
        inspector view = {};
        std::vector<std::string> expected = {
            "Shape /shape",
            "Size /size",
            "Offset /offset",
            "Fade /fadeDistance",
            "Priority /priority",
            "# Exposure",
            "Mode /exposure",
            "EV100 /manualEv100",
            "Compensation /exposureCompensation",
            "Minimum /minEv100",
            "Maximum /maxEv100",
            "Speed up /adaptationSpeedUp",
            "Speed down /adaptationSpeedDown",
            "# Tone Mapping",
            "Curve /tonemap",
            "Look /agxLook",
            "White point /reinhardWhitePoint",
            "# Bloom",
            "Enabled /bloomEnabled",
            "Intensity /bloomIntensity",
            "# Ambient Occlusion",
            "Enabled /ssaoEnabled",
            "Radius /ssaoRadius",
            "Intensity /ssaoIntensity",
            "Thickness /ssaoThickness",
        };
        CHECK(view.layout() == expected);
        // Advanced adds nothing, and no value hides another setting's row.
        view.panel.set_advanced(true);
        view.refresh();
        CHECK(view.layout() == expected);
        view.set("overrideTonemap", true);
        view.set("tonemap", "NONE");
        view.set("overrideBloomEnabled", true);
        view.set("bloomEnabled", false);
        CHECK(view.layout() == expected);
        view.set("shape", "SPHERE");
        expected[1] = "Radius /radius";
        CHECK(view.layout() == expected);
    }

    TEST_CASE("volume_rows - each tick sets the flag of its own row and nothing else") {
        inspector view = {};
        for (const auto &setting : SETTINGS) {
            CAPTURE(setting.value);
            auto expected = view.component();
            REQUIRE(expected.set_pointer(std::format("/{}", setting.tick), true));
            view.toggle(setting.value);
            CHECK(same_json_value(view.component().root(), expected.root()));
        }
    }

    TEST_CASE("volume_rows - Offset is edited one axis at a time") {
        inspector view = {};
        CHECK(view.parts(kind::NUMBER_FIELD, "offset").size() == 3);
        CHECK(view.parts(kind::CHECKBOX, "offset").empty());
        view.one_step([&] { view.enter(view.number("offset", 1).id, "4"); });
        const auto offset = view.get("offset");
        CHECK(offset.root()[0].as_f32() == 0.0f);
        CHECK(offset.root()[1].as_f32() == 4.0f);
        CHECK(offset.root()[2].as_f32() == 0.0f);
    }

    TEST_CASE("volume_rows - a row's help is the value's then the tick's and a cut label shows whole") {
        inspector view = {};
        const auto &components = view.editor.context().components();
        const auto id = editor::access::resolve_component_type(components, TYPE);
        REQUIRE(id.has_value());
        const auto *reflection = components.info(id.value()).reflection;
        REQUIRE(reflection != nullptr);
        const auto help_of = [&](std::string_view field) {
            const auto *found = reflection->find_field(field);
            REQUIRE(found != nullptr);
            const auto text = help::field_text(*reflection, *found);
            REQUIRE_FALSE(text.empty());
            return std::string(text);
        };
        const auto shows_over = [&](std::string_view field, std::string_view text) {
            const auto at = view.label_at(field);
            for (int frame = 0; frame < 60; ++frame) {
                view.mouse(at, false);
            }
            return std::ranges::any_of(view.record().items(), [&](const kit::record_item &item) {
                return view.record().text_of(item) == text;
            });
        };
        CHECK(shows_over(
          "exposureCompensation",
          std::format("{} {}", help_of("exposureCompensation"), help_of("overrideExposureCompensation"))
        ));
        const auto *whole = view.record().find(kit::detail::LABEL_REVEAL_KEY);
        REQUIRE(whole != nullptr);
        CHECK(view.text(*whole) == "Compensation");
        // One text for both parts shows once.
        REQUIRE(help_of("exposure") == help_of("overrideExposure"));
        CHECK(shows_over("exposure", help_of("exposure")));
        CHECK(view.record().find(kit::detail::LABEL_REVEAL_KEY) == nullptr);
        CHECK(shows_over("agxLook", help_of("agxLook") + " The look applies only with the AgX curve."));
    }

    /*-----------------------------------------------------------------------*/
    // One volume

    TEST_CASE("volume_rows - an unticked value is grey and keeps its number for the next tick") {
        inspector view = {};
        view.set("exposureCompensation", 2.0f);
        const auto greyed = [&] {
            return view.number("exposureCompensation").has(kit::item_state_flags::DISABLED);
        };
        CHECK(greyed());
        CHECK(view.text(view.number("exposureCompensation")) == "2");
        // Not the default, but the volume does not use it.
        CHECK(view.row("exposureCompensation").text == kit::colour_token::MUTED);
        const auto start = view.depth();
        view.enter(view.number("exposureCompensation").id, "5");
        CHECK(view.number_of("exposureCompensation") == 2.0f);
        CHECK(view.depth() == start);
        view.toggle("exposureCompensation");
        CHECK(view.flag_of("overrideExposureCompensation"));
        CHECK(view.number_of("exposureCompensation") == 2.0f);
        CHECK_FALSE(greyed());
        CHECK(view.row("exposureCompensation").text == kit::colour_token::BODY_TEXT);
        view.enter(view.number("exposureCompensation").id, "5");
        CHECK(view.number_of("exposureCompensation") == 5.0f);
        view.toggle("exposureCompensation");
        CHECK_FALSE(view.flag_of("overrideExposureCompensation"));
        CHECK(view.number_of("exposureCompensation") == 5.0f);
        CHECK(greyed());
    }

    TEST_CASE("volume_rows - a ticked row lights its label even at the default value") {
        inspector view = {};
        CHECK(view.row("bloomIntensity").text == kit::colour_token::MUTED);
        view.toggle("bloomIntensity");
        CHECK(view.row("bloomIntensity").text == kit::colour_token::BODY_TEXT);
        CHECK(view.row("ssaoIntensity").text == kit::colour_token::MUTED);
    }

    TEST_CASE("volume_rows - Look can be set while the scene chooses the curve") {
        inspector view = {};
        view.toggle("agxLook");
        CHECK_FALSE(view.flag_of("overrideTonemap"));
        CHECK(view.choice("tonemap").has(kit::item_state_flags::DISABLED));
        CHECK_FALSE(view.choice("agxLook").has(kit::item_state_flags::DISABLED));
        const auto curve = view.get("tonemap");
        view.one_step([&] { view.choose("agxLook", "Punchy"); });
        CHECK(view.get("agxLook").root().as_string() == "PUNCHY");
        CHECK(view.get("tonemap") == curve);
    }

    TEST_CASE("volume_rows - Off is a value of its own beside the tick") {
        inspector view = {};
        for (const std::string_view field : {"bloomEnabled", "ssaoEnabled"}) {
            CAPTURE(field);
            view.toggle(field);
            CHECK(view.flag_of(field));
            CHECK(view.text(view.choice(field)) == "On");
            view.one_step([&] { view.choose(field, "Off"); });
            CHECK_FALSE(view.flag_of(field));
            CHECK(view.text(view.choice(field)) == "Off");
            CHECK_FALSE(view.choice(field).has(kit::item_state_flags::DISABLED));
            // The choice it has already is no edit.
            const auto start = view.depth();
            view.choose(field, "Off");
            CHECK(view.depth() == start);
            view.choose(field, "On");
            CHECK(view.flag_of(field));
        }
        CHECK(view.flag_of("overrideBloomEnabled"));
        CHECK(view.flag_of("overrideSsaoEnabled"));
    }

    TEST_CASE("volume_rows - a typed number stops at the limits of its setting") {
        struct limit {
            std::string_view field = {};
            const char *typed = "";
            f32 held = 0.0f;
        };
        constexpr std::array<limit, 8> LIMITS = {{
            {"manualEv100", "99", 24.0f},
            {"exposureCompensation", "99", 10.0f},
            {"minEv100", "-99", -16.0f},
            {"adaptationSpeedUp", "999", 100.0f},
            {"reinhardWhitePoint", "0", 1.0f},
            {"bloomIntensity", "5", 1.0f},
            {"ssaoRadius", "0", 0.05f},
            {"ssaoThickness", "2", 1.0f},
        }};
        inspector view = {};
        for (const auto &each : LIMITS) {
            CAPTURE(each.field);
            view.toggle(each.field);
            view.enter(view.number(each.field).id, each.typed);
            CHECK(view.number_of(each.field) == doctest::Approx(each.held));
        }
    }

    TEST_CASE("volume_rows - a tick, a number and a drag are one Undo step each") {
        inspector view = {};
        SUBCASE("a tick") {
            view.one_step([&] { view.toggle("exposureCompensation"); });
            view.one_step([&] { view.toggle("exposureCompensation"); });
            CHECK_FALSE(view.flag_of("overrideExposureCompensation"));
        }
        SUBCASE("a typed number") {
            view.toggle("exposureCompensation");
            view.one_step([&] { view.enter(view.number("exposureCompensation").id, "1.5"); });
            CHECK(view.number_of("exposureCompensation") == 1.5f);
        }
        SUBCASE("a drag") {
            view.toggle("exposureCompensation");
            view.one_step([&] {
                view.hold("exposureCompensation");
                view.release("exposureCompensation");
            });
            CHECK(view.number_of("exposureCompensation") > 0.0f);
        }
        CHECK(view.number_of("bloomIntensity") == doctest::Approx(0.04f));
    }

    TEST_CASE("volume_rows - quick edits one after another stay separate Undo steps") {
        inspector view = {};
        const auto start = view.depth();
        const auto bloom = view.tick("bloomEnabled").id;
        const auto occlusion = view.tick("ssaoEnabled").id;
        view.draw(bloom);
        view.draw(occlusion);
        view.refresh();
        REQUIRE(view.depth() == start + 2);
        view.undo();
        CHECK(view.flag_of("overrideBloomEnabled"));
        CHECK_FALSE(view.flag_of("overrideSsaoEnabled"));
        view.toggle("exposureCompensation");
        view.enter(view.number("exposureCompensation").id, "1");
        view.enter(view.number("exposureCompensation").id, "2");
        view.undo();
        CHECK(view.number_of("exposureCompensation") == 1.0f);
    }

    TEST_CASE("volume_rows - Reset to default clears the tick and the value in one step") {
        inspector view = {};
        view.open_menu("exposureCompensation");
        CHECK_FALSE(view.can_choose(RESET_VALUE_ITEM));
        view.close_menu();
        SUBCASE("both changed") {
            view.set("overrideExposureCompensation", true);
            view.set("exposureCompensation", 2.0f);
        }
        SUBCASE("only the tick") {
            view.set("overrideExposureCompensation", true);
        }
        SUBCASE("only a value that is not used") {
            view.set("exposureCompensation", 2.0f);
        }
        view.set("fadeDistance", 4.0f);
        view.one_step([&] { view.menu("exposureCompensation", RESET_VALUE_ITEM); });
        CHECK_FALSE(view.flag_of("overrideExposureCompensation"));
        CHECK(view.number_of("exposureCompensation") == 0.0f);
        CHECK(view.number_of("fadeDistance") == 4.0f);
    }

    TEST_CASE("volume_rows - Paste takes a plain value and ticks the setting in one step") {
        inspector view = {};
        editor_ui_test::use_panel_clipboard("1.5");
        SUBCASE("from the menu") {
            view.one_step([&] { view.menu("exposureCompensation", PASTE_VALUE_ITEM); });
        }
        SUBCASE("with Shift and a click") {
            view.one_step([&] { view.shift_click("exposureCompensation", ImGuiMouseButton_Left); });
        }
        CHECK(view.flag_of("overrideExposureCompensation"));
        CHECK(view.number_of("exposureCompensation") == 1.5f);
    }

    TEST_CASE("volume_rows - Copy gives the plain value and the name of its field and edits nothing") {
        inspector view = {};
        view.set("exposureCompensation", 2.0f);
        editor_ui_test::use_panel_clipboard("");
        const auto before = view.component();
        const auto start = view.depth();
        const auto copied = [] {
            const auto parsed = core::json::document::parse(ImGui::GetClipboardText());
            CONJURE_REQUIRE_OK(parsed);
            return parsed.value();
        };
        view.menu("exposureCompensation", COPY_VALUE_ITEM);
        CHECK(copied().root().as_f32() == 2.0f);
        editor_ui_test::use_panel_clipboard("");
        view.shift_click("exposureCompensation", ImGuiMouseButton_Right);
        CHECK(copied().root().as_f32() == 2.0f);
        view.menu("exposureCompensation", COPY_FIELD_NAME_ITEM);
        CHECK(std::string_view(ImGui::GetClipboardText()) == "exposureCompensation");
        CHECK(view.component() == before);
        CHECK(view.depth() == start);
    }

    TEST_CASE("volume_rows - a pasted value that does not fit changes neither part") {
        inspector view = {};
        const auto before = view.component();
        const auto start = view.depth();
        const auto refuse = [&](std::string_view field, std::string_view text) {
            CAPTURE(field);
            CAPTURE(text);
            editor_ui_test::use_panel_clipboard(text);
            view.open_menu(field);
            CHECK_FALSE(view.can_choose(PASTE_VALUE_ITEM));
            view.close_menu();
            view.shift_click(field, ImGuiMouseButton_Left);
            CHECK(view.component() == before);
        };
        for (const std::string_view text : {"", "hello", "true", "[1]", R"({"checked":true,"value":2})"}) {
            refuse("exposureCompensation", text);
        }
        refuse("tonemap", R"("NO_SUCH_CURVE")");
        refuse("bloomEnabled", R"("On")");
        CHECK(view.depth() == start);
    }

    /*-----------------------------------------------------------------------*/
    // Prefabs and Play

    TEST_CASE("volume_rows - a prefab compares both parts and Revert puts them back in one step") {
        inspector view = {};
        (void) view.editor.ok("prefab.create", core::json::object({
          {"entity", view.volumes[0]}, {"path", "prefabs/cave"},
        }));
        view.refresh();
        const auto overrides = [&] {
            return std::ranges::any_of(view.record().items(), [&](const kit::record_item &item) {
                return item.kind == kind::LABEL && view.record().text_of(item) == "1 override";
            });
        };
        const auto revert = [&] {
            const auto *button = view.record().find(inspector_panel::REVERT_PREFAB_KEY);
            REQUIRE(button != nullptr);
            return *button;
        };
        CHECK_FALSE(overrides());
        CHECK(revert().has(kit::item_state_flags::DISABLED));
        const auto original = view.component();
        view.toggle("exposureCompensation");
        CHECK(overrides());
        view.enter(view.number("exposureCompensation").id, "2");
        CHECK(overrides());
        view.one_step([&] {
            view.press(revert().id);
            view.refresh();
        });
        CHECK(view.component() == original);
        CHECK_FALSE(overrides());
    }

    TEST_CASE("volume_rows - a half pinned setting says so and a click completes the pair") {
        inspector view = {};
        view.play();
        SUBCASE("the tick") {
            view.pin("overrideExposureCompensation");
        }
        SUBCASE("the value") {
            view.pin("exposureCompensation");
        }
        REQUIRE(view.pins().size() == 1);
        const std::vector<std::string> both = {"/exposureCompensation", "/overrideExposureCompensation"};
        const auto pin = [&] {
            return view.part(kind::PIN_TOGGLE, "exposureCompensation");
        };
        CHECK(view.text(pin()) == "Part of this setting is pinned. Click to keep both the tick and the value.");
        view.press(pin().id);
        view.draw();
        CHECK(view.pins() == both);
        CHECK(view.text(pin()).starts_with("Pinned"));
        view.press(pin().id);
        view.draw();
        CHECK(view.pins().empty());
        CHECK(view.parts(kind::PIN_TOGGLE, "exposureCompensation").empty());
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("volume_rows - Alt and a click or the menu pins the tick with its value") {
        inspector view = {};
        view.play();
        const std::vector<std::string> both = {"/exposureCompensation", "/overrideExposureCompensation"};
        view.alt_click("exposureCompensation");
        CHECK(view.pins() == both);
        CHECK(view.row("exposureCompensation").text == kit::colour_token::PERSIST);
        view.menu("exposureCompensation", UNPIN_VALUE_ITEM);
        CHECK(view.pins().empty());
        view.menu("exposureCompensation", PIN_VALUE_ITEM);
        CHECK(view.pins() == both);
        view.alt_click("exposureCompensation");
        CHECK(view.pins().empty());
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("volume_rows - a pin of the whole component takes over from the pair") {
        inspector view = {};
        view.play();
        view.alt_click("exposureCompensation");
        REQUIRE(view.pins().size() == 2);
        (void) view.editor.ok("play.persist", core::json::object({
          {"entity", view.volumes[0]}, {"component", TYPE},
        }));
        view.refresh();
        const std::vector<std::string> whole = {"component"};
        CHECK(view.pins() == whole);
        for (const std::string_view field : {"exposureCompensation", "bloomIntensity"}) {
            CAPTURE(field);
            const auto pin = view.part(kind::PIN_TOGGLE, field);
            CHECK(view.text(pin).starts_with("Kept when play stops"));
            view.press(pin.id);
            view.alt_click(field);
            CHECK(view.pins() == whole);
        }
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("volume_rows - the Persist panel finds the row from either part") {
        inspector view = {};
        view.play();
        view.pin("overrideSsaoThickness");
        view.pin("ssaoThickness");
        const auto entries = view.editor.context().play().persisted().entries();
        const std::vector<persist_entry> listed(entries.begin(), entries.end());
        REQUIRE(listed.size() == 2);
        for (const auto &entry : listed) {
            CAPTURE(entry.pointer);
            view.panel.reveal_pin(entry);
            REQUIRE(view.panel.reveal().pending());
            CHECK(view.panel.reveal().row() == "/ssaoThickness");
            view.refresh();
            CHECK_FALSE(view.panel.reveal().pending());
            CHECK(view.panel.reveal().highlighted() == view.row("ssaoThickness").id);
        }
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("volume_rows - a change to either part during Play marks the row") {
        inspector view = {};
        view.set("overrideSsaoRadius", true);
        view.play();
        const auto marked = [&](std::string_view field) {
            return !view.parts(kind::DOT, field).empty();
        };
        CHECK_FALSE(marked("exposureCompensation"));
        CHECK_FALSE(marked("ssaoRadius"));
        view.toggle("exposureCompensation");
        view.refresh();
        CHECK(marked("exposureCompensation"));
        CHECK_FALSE(marked("ssaoRadius"));
        view.enter(view.number("ssaoRadius").id, "3");
        view.refresh();
        CHECK(marked("ssaoRadius"));
        CHECK_FALSE(marked("bloomIntensity"));
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("volume_rows - Stop keeps a pinned setting as one step and drops the rest") {
        inspector view = {};
        const auto before = view.component();
        const auto start = view.depth();
        view.play();
        view.alt_click("exposureCompensation");
        view.toggle("exposureCompensation");
        view.enter(view.number("exposureCompensation").id, "2");
        view.toggle("bloomIntensity");
        REQUIRE(view.flag_of("overrideBloomIntensity"));
        (void) view.editor.ok("play.stop");
        view.select();
        CHECK(view.flag_of("overrideExposureCompensation"));
        CHECK(view.number_of("exposureCompensation") == 2.0f);
        CHECK_FALSE(view.flag_of("overrideBloomIntensity"));
        REQUIRE(view.depth() == start + 1);
        view.undo();
        CHECK(view.component() == before);
    }

    /*-----------------------------------------------------------------------*/
    // Several volumes

    TEST_CASE("volume_rows - Size needs every volume to be a box and Radius every one a sphere") {
        inspector view(2);
        CHECK(view.shows("size"));
        CHECK_FALSE(view.shows("radius"));
        view.one_step([&] { view.enter(view.number("size", 1).id, "5"); });
        for (const usize volume : {OTHER, SHOWN}) {
            CHECK(view.get("size", volume).root()[1].as_f32() == 5.0f);
        }
        // Whichever of the two the Inspector shows.
        for (const usize volume : {OTHER, SHOWN}) {
            CAPTURE(volume);
            view.set("shape", "SPHERE", volume);
            CHECK_FALSE(view.shows("size"));
            CHECK_FALSE(view.shows("radius"));
            CHECK(view.shows("offset"));
            view.set("shape", "BOX", volume);
        }
        view.set("shape", "SPHERE", OTHER);
        view.set("shape", "SPHERE", SHOWN);
        CHECK_FALSE(view.shows("size"));
        CHECK(view.shows("radius"));
    }

    TEST_CASE("volume_rows - a sum counts with each volume's own number within the limits") {
        inspector view(2);
        for (const usize volume : {OTHER, SHOWN}) {
            view.set("overrideExposureCompensation", true, volume);
        }
        view.set("exposureCompensation", 1.0f, OTHER);
        view.set("exposureCompensation", 9.0f, SHOWN);
        view.set("fadeDistance", 7.0f, OTHER);
        view.set("bloomIntensity", 0.5f, OTHER);
        auto expected = view.components();
        REQUIRE(expected[OTHER].set_pointer("/exposureCompensation", 3.0f));
        REQUIRE(expected[SHOWN].set_pointer("/exposureCompensation", 10.0f));
        view.one_step([&] { view.enter(view.number("exposureCompensation").id, "— + 2"); });
        // All else stays each volume's own.
        for (const usize volume : {OTHER, SHOWN}) {
            CAPTURE(volume);
            CHECK(same_json_value(view.component(volume).root(), expected[volume].root()));
        }
        const auto entries = view.editor.context().undo().entries();
        REQUIRE_FALSE(entries.empty());
        CHECK(entries.back()->label == "Edit selected objects");
    }

    TEST_CASE("volume_rows - values that differ show the dash and a plain number replaces them") {
        inspector view(2);
        for (const usize volume : {OTHER, SHOWN}) {
            view.set("overrideExposureCompensation", true, volume);
        }
        view.set("exposureCompensation", 1.0f, OTHER);
        view.set("exposureCompensation", 9.0f, SHOWN);
        const auto edit_start = [&] {
            editor_ui_test::activate_text_field(view.number("exposureCompensation").id);
            view.refresh();
            std::string text(kit::require_kit().edits().buffer());
            kit_test::key(ImGuiKey_Escape, true);
            view.draw();
            kit_test::key(ImGuiKey_Escape, false);
            view.refresh();
            return text;
        };
        CHECK(edit_start() == "—");
        // The number the Inspector holds already is still an edit for the other volume.
        view.one_step([&] { view.enter(view.number("exposureCompensation").id, "9"); });
        CHECK(view.number_of("exposureCompensation", OTHER) == 9.0f);
        CHECK(view.number_of("exposureCompensation", SHOWN) == 9.0f);
        CHECK(edit_start() == "9");
    }

    TEST_CASE("volume_rows - a sum one volume cannot take leaves all of them alone") {
        inspector view(2);
        for (const usize volume : {OTHER, SHOWN}) {
            view.set("overrideExposureCompensation", true, volume);
        }
        view.set("exposureCompensation", 0.0f, OTHER);
        view.set("exposureCompensation", 4.0f, SHOWN);
        const auto before = view.components();
        const auto start = view.depth();
        view.enter(view.number("exposureCompensation").id, "8 / —");
        CHECK(view.components() == before);
        CHECK(view.depth() == start);
    }

    TEST_CASE("volume_rows - a drag reaches every volume in one step when it is let go") {
        inspector view(2);
        for (const usize volume : {OTHER, SHOWN}) {
            view.set("overrideExposureCompensation", true, volume);
        }
        view.set("exposureCompensation", -2.0f, OTHER);
        view.set("exposureCompensation", 1.0f, SHOWN);
        const auto before = view.components();
        view.one_step([&] {
            view.hold("exposureCompensation");
            CHECK(view.components() == before);
            view.release("exposureCompensation");
        });
        CHECK(view.number_of("exposureCompensation", SHOWN) > 1.0f);
        CHECK(view.number_of("exposureCompensation", OTHER) == view.number_of("exposureCompensation", SHOWN));
    }

    TEST_CASE("volume_rows - a tick that differs is half ticked and a click ticks every volume") {
        inspector view(2);
        view.set("exposureCompensation", 1.0f, OTHER);
        view.set("exposureCompensation", 2.0f, SHOWN);
        CHECK(view.tick("exposureCompensation").fill == kit::colour_token::SUNKEN);
        usize ticked = OTHER;
        SUBCASE("the volume shown is not ticked") {}
        SUBCASE("the volume shown is ticked") {
            ticked = SHOWN;
        }
        view.set("overrideExposureCompensation", true, ticked);
        CHECK(view.tick("exposureCompensation").fill == kit::colour_token::ACCENT_FILL);
        CHECK(view.row("exposureCompensation").text == kit::colour_token::BODY_TEXT);
        // The value waits until every volume uses it.
        CHECK(view.number("exposureCompensation").has(kit::item_state_flags::DISABLED));
        const auto start = view.depth();
        view.enter(view.number("exposureCompensation").id, "5");
        CHECK(view.depth() == start);
        view.one_step([&] { view.toggle("exposureCompensation"); });
        const auto check = [&](bool on) {
            for (const usize volume : {OTHER, SHOWN}) {
                CAPTURE(volume);
                CHECK(view.flag_of("overrideExposureCompensation", volume) == on);
            }
            CHECK(view.number("exposureCompensation").has(kit::item_state_flags::DISABLED) == !on);
            CHECK(view.number_of("exposureCompensation", OTHER) == 1.0f);
            CHECK(view.number_of("exposureCompensation", SHOWN) == 2.0f);
        };
        check(true);
        view.one_step([&] { view.toggle("exposureCompensation"); });
        check(false);
    }

    TEST_CASE("volume_rows - the choice one volume has already can be given to all of them") {
        inspector view(2);
        std::string_view field = "bloomEnabled";
        std::string_view flag = "overrideBloomEnabled";
        std::string_view chosen = "On";
        SUBCASE("On or Off") {
            view.set(field, false, OTHER);
        }
        SUBCASE("a mode") {
            field = "exposure";
            flag = "overrideExposure";
            chosen = "Automatic";
            view.set(field, "MANUAL", OTHER);
        }
        view.set(flag, true, OTHER);
        view.set(flag, true, SHOWN);
        const auto shown = view.get(field, SHOWN);
        REQUIRE_FALSE(view.get(field, OTHER) == shown);
        view.one_step([&] { view.choose(field, chosen); });
        CHECK(view.get(field, OTHER) == shown);
        CHECK(view.get(field, SHOWN) == shown);
    }

    TEST_CASE("volume_rows - Reset clears the tick and the value of every volume in one step") {
        inspector view(2);
        // The volume shown is at the default already.
        view.set("overrideExposureCompensation", true, OTHER);
        view.set("exposureCompensation", 2.0f, OTHER);
        view.set("fadeDistance", 4.0f, OTHER);
        view.one_step([&] { view.menu("exposureCompensation", RESET_VALUE_ITEM); });
        for (const usize volume : {OTHER, SHOWN}) {
            CAPTURE(volume);
            CHECK_FALSE(view.flag_of("overrideExposureCompensation", volume));
            CHECK(view.number_of("exposureCompensation", volume) == 0.0f);
        }
        CHECK(view.number_of("fadeDistance", OTHER) == 4.0f);
        CHECK(view.number_of("fadeDistance", SHOWN) == 1.0f);
    }

    TEST_CASE("volume_rows - a paste press cannot follow a change of selection") {
        inspector view(3);
        const auto selectPair = [&](usize first) {
            (void) view.editor.ok("selection.set", core::json::object({
              {"entities", core::json::array({view.volumes[first], view.volumes[2]})},
            }));
            view.refresh();
        };
        selectPair(0);
        bool ordinary = false;
        SUBCASE("paired tick and value") {}
        SUBCASE("ordinary number") {
            ordinary = true;
        }
        const auto at = view.label_at(ordinary ? "fadeDistance" : "exposureCompensation");
        const auto before = view.component(0);
        const auto depth = view.editor.context().undo().cursor();
        editor_ui_test::use_panel_clipboard("1.5");
        kit_test::key(ImGuiMod_Shift, true);
        view.mouse(at, false);
        view.mouse(at, true);
        selectPair(1);
        view.mouse(at, false);
        kit_test::key(ImGuiMod_Shift, false);
        view.draw();
        for (usize i = 0; i < 3; ++i) {
            CHECK(view.component(i) == before);
        }
        CHECK(view.editor.context().undo().cursor() == depth);
        view.shift_click(ordinary ? "fadeDistance" : "exposureCompensation", ImGuiMouseButton_Left);
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        CHECK(view.number_of(ordinary ? "fadeDistance" : "exposureCompensation", 1) == 1.5f);
        CHECK(view.component(0) == before);
    }

    TEST_CASE("volume_rows - Paste ticks and sets every volume in one step") {
        inspector view(2);
        view.set("overrideExposureCompensation", true, OTHER);
        view.set("exposureCompensation", 2.0f, OTHER);
        editor_ui_test::use_panel_clipboard("1.5");
        view.one_step([&] { view.menu("exposureCompensation", PASTE_VALUE_ITEM); });
        for (const usize volume : {OTHER, SHOWN}) {
            CAPTURE(volume);
            CHECK(view.flag_of("overrideExposureCompensation", volume));
            CHECK(view.number_of("exposureCompensation", volume) == 1.5f);
        }
    }

    TEST_CASE("volume_rows - Copy and pins need one volume") {
        inspector view(2);
        editor_ui_test::use_panel_clipboard("untouched");
        view.open_menu("exposureCompensation");
        CHECK_FALSE(view.can_choose(COPY_VALUE_ITEM));
        CHECK_FALSE(view.can_choose(COPY_FIELD_NAME_ITEM));
        view.close_menu();
        view.shift_click("exposureCompensation", ImGuiMouseButton_Right);
        CHECK(std::string_view(ImGui::GetClipboardText()) == "untouched");
        view.play();
        view.open_menu("exposureCompensation");
        CHECK_FALSE(view.can_choose(PIN_VALUE_ITEM));
        view.close_menu();
        view.alt_click("exposureCompensation");
        CHECK(view.pins().empty());
        (void) view.editor.ok("play.stop");
    }
}

#endif
