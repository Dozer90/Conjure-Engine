#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/kit/edit_session.h"
#include "kit/support/kit_test_support.h"
#include "ui/module_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/reflect/field_info.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/core/result.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/modules/module_manager.h"
#include "conjure/renderer/camera.h"
#include "conjure/renderer/components.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// property_drawer.h: one kit field per field kind (04b_editor_widget_kit.md 3.16.4), in the property rows the registry
// opens for them (3.16.5), drawn without a renderer backend.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using conjure::core::reflect::field_kind;
using conjure::core::reflect::field_unit;

namespace {
    constexpr f32 GRID_WIDTH = 400.0f;

    using section_body = std::function<void(kit::property_section &section)>;

    /// <summary>
    /// One frame of a 400 px property grid holding one open section, keyed "section", whose body 'body' draws.
    /// </summary>
    ImGuiWindow *frame_of(kit_test::kit_test_frame &frame, const section_body &body) {
        return frame.frame([&]() {
            kit::property_grid grid("grid", {.width = GRID_WIDTH});
            kit::property_section section(grid, "section", {.title = "Section"});
            if (section.open()) {
                body(section);
            }
        });
    }

    [[nodiscard]] const kit::frame_record &record(kit_test::kit_test_frame &frame) {
        return frame.kit().record();
    }

    /// <summary>
    /// The last frame's items of a kind, in submission order.
    /// </summary>
    [[nodiscard]] std::vector<const kit::record_item *> items_of(
      kit_test::kit_test_frame &frame,
      kit::widget_kind kind
    ) {
        std::vector<const kit::record_item *> found = {};
        for (const kit::record_item &item : record(frame).items()) {
            if (item.kind == kind) {
                found.push_back(&item);
            }
        }
        return found;
    }

    /// <summary>
    /// The texts the last frame's number fields showed, in order ("inf", "0.25", "nan").
    /// </summary>
    [[nodiscard]] std::vector<std::string> number_texts(kit_test::kit_test_frame &frame) {
        std::vector<std::string> texts = {};
        for (const kit::record_item *item : items_of(frame, kit::widget_kind::NUMBER_FIELD)) {
            texts.emplace_back(record(frame).text_of(*item));
        }
        return texts;
    }

    [[nodiscard]] usize count_text(const std::vector<std::string> &texts, std::string_view text) {
        return static_cast<usize>(std::count(texts.begin(), texts.end(), text));
    }

    /// <summary>
    /// The last frame's property row of a key.
    /// </summary>
    [[nodiscard]] const kit::record_item &row_of(kit_test::kit_test_frame &frame, std::string_view key) {
        for (const kit::record_item &item : record(frame).items()) {
            if (item.kind == kit::widget_kind::PROPERTY_ROW && record(frame).key_of(item) == key) {
                return item;
            }
        }
        FAIL("no property row " << key);
        return record(frame).items().front();
    }

    /// <summary>
    /// The nth item of a kind the last frame recorded inside 'area' (a row's), or nullptr.
    /// </summary>
    [[nodiscard]] const kit::record_item *inside(
      kit_test::kit_test_frame &frame,
      kit::widget_kind kind,
      const kit::rect &area,
      usize nth = 0
    ) {
        for (const kit::record_item &item : record(frame).items()) {
            const bool within = item.bounds.min.x >= area.min.x - 0.5f && item.bounds.max.x <= area.max.x + 0.5f &&
              item.bounds.min.y >= area.min.y - 0.5f && item.bounds.max.y <= area.max.y + 0.5f;
            if (item.kind != kind || !within) {
                continue;
            }
            if (nth == 0) {
                return &item;
            }
            --nth;
        }
        return nullptr;
    }

    /// <summary>
    /// The id of the nth number field of a row.
    /// </summary>
    [[nodiscard]] u32 number_in(kit_test::kit_test_frame &frame, std::string_view rowKey, usize nth = 0) {
        const kit::rect &row = row_of(frame, rowKey).bounds;
        const kit::record_item *field = inside(frame, kit::widget_kind::NUMBER_FIELD, row, nth);
        REQUIRE(field != nullptr);
        return field->id;
    }

    /// <summary>
    /// Types text into a field and presses Enter, as a user does: the field is activated for text input (a number
    /// field's text edit), the characters arrive on the next frame and Enter commits; each step one frame.
    /// </summary>
    void type_into(kit_test::kit_test_frame &frame, const section_body &body, u32 id, const char *text) {
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        kit_test::type_text(text);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        (void) frame_of(frame, body);
    }

    /// <summary>
    /// Clicks a widget by id (ImGui::ActivateItemByID), pressed in the next frame, then one frame more.
    /// </summary>
    void click(kit_test::kit_test_frame &frame, const section_body &body, u32 id) {
        ImGui::ActivateItemByID(id);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
    }

    /// <summary>
    /// An Alt + left click at 'point' (editor UX round 2, item 14d: how a row is pinned): Alt down with the pointer
    /// there for two frames, the left button down for a frame and up for the next, Alt up, then two frames more with
    /// the pointer away.
    /// </summary>
    void alt_click(kit_test::kit_test_frame &frame, const section_body &body, const math::vec2 &point) {
        frame.set_mouse(point, false);
        kit_test::key(ImGuiMod_Alt, true);
        kit_test::key(ImGuiKey_LeftAlt, true);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        frame.set_mouse(point, true);
        (void) frame_of(frame, body);
        frame.set_mouse(point, false);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiMod_Alt, false);
        kit_test::key(ImGuiKey_LeftAlt, false);
        (void) frame_of(frame, body);
        frame.set_mouse(math::vec2(-1000.0f, -1000.0f), false);
        (void) frame_of(frame, body);
    }

    [[nodiscard]] core::reflect::field_info float_field(const char *name, core::reflect::field_kind kind) {
        core::reflect::field_info field = {};
        field.name = name;
        field.kind = kind;
        return field;
    }

    [[nodiscard]] core::reflect::field_info angle_field(
      const char *name,
      core::reflect::field_kind kind,
      core::reflect::field_unit unit
    ) {
        core::reflect::field_info field = float_field(name, kind);
        field.attributes.unit = unit;
        return field;
    }

    [[nodiscard]] core::json::document scalar(u64 value) {
        return core::json::document::from_value(core::json::object({{"v", value}}).root()["v"]);
    }

    [[nodiscard]] core::json::document text_value(std::string_view value) {
        return core::json::document::from_value(core::json::object({{"v", value}}).root()["v"]);
    }

    [[nodiscard]] core::json::document float_value(f64 value) {
        return core::json::document::from_value(core::json::object({{"v", value}}).root()["v"]);
    }

    /// <summary>
    /// A number field's recorded text for an angle: the value and the degree sign, which the record joins with a space.
    /// </summary>
    [[nodiscard]] std::string angle_text(std::string_view number) {
        return std::format("{} {}", number, kit::ANGLE_UNIT);
    }

    /// <summary>
    /// The JSON form of a flags enum with no bit set.
    /// </summary>
    [[nodiscard]] core::json::document no_flags() {
        return core::json::document::from_value(core::json::object({{"v", ""}}).root()["v"]);
    }

    [[nodiscard]] core::json::document transform_json(f32 x) {
        return core::json::object({
          {"position", core::json::array({x, 0.0f, 0.0f})},
          {"rotation", core::json::array({0.0f, 0.0f, 0.0f, 1.0f})},
          {"scale", core::json::array({1.0f, 1.0f, 1.0f})},
        });
    }

    /// <summary>
    /// One property of a kind in a row keyed 'key', as the inspector draws a field.
    /// </summary>
    [[nodiscard]] bool draw_value(
      const property_drawer_registry &registry,
      kit::property_section &section,
      std::string_view key,
      core::reflect::field_kind kind,
      const property_draw_context &context,
      core::json::document &value
    ) {
        return registry.draw_row(section, key, kind, context, value).changed;
    }

    [[nodiscard]] property_draw_context labelled(
      std::string_view label,
      const core::reflect::field_info *field = nullptr
    ) {
        property_draw_context context = {};
        context.label = std::string(label);
        context.field = field;
        return context;
    }

    /// <summary>
    /// The JSON text the UI plugin's drawer last received, parsed (REQUIREd to parse).
    /// </summary>
    [[nodiscard]] core::json::document drawn_value() {
        core::result<core::json::document> parsed = core::json::document::parse(editor_test::ui_plugin().drawerValue);
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed.value());
    }
}

TEST_SUITE("editor/ui/property_drawer") {

    TEST_CASE("property_drawer_registry - installs a drawer for every kind and a fallback") {
        property_drawer_registry registry = {};
        for (u32 index = 0; index < static_cast<u32>(core::reflect::field_kind::COUNT); ++index) {
            const core::reflect::field_kind kind = static_cast<core::reflect::field_kind>(index);
            if (kind == core::reflect::field_kind::STRUCT || kind == core::reflect::field_kind::ARRAY) {
                continue;
            }
            CHECK_MESSAGE(static_cast<bool>(registry.drawer(kind)), core::reflect::to_string(kind));
        }
        CHECK(static_cast<bool>(registry.drawer(core::reflect::field_kind::COUNT)));
        int calls = 0;
        registry.set(core::reflect::field_kind::BOOL, [&calls](const property_draw_context &, core::json::document &) {
            ++calls;
            return true;
        });
        property_draw_context context = {};
        context.label = "x";
        core::json::document value = core::json::object({{"v", true}});
        CHECK(registry.draw(core::reflect::field_kind::BOOL, context, value));
        CHECK(calls == 1);
        // An empty drawer restores the built-in one; COUNT is no kind and changes nothing.
        registry.set(core::reflect::field_kind::BOOL, {});
        CHECK(static_cast<bool>(registry.drawer(core::reflect::field_kind::BOOL)));
        registry.set(core::reflect::field_kind::COUNT, {});
        CHECK(static_cast<bool>(registry.drawer(core::reflect::field_kind::COUNT)));
    }

    TEST_CASE("value_lines - four for a matrix, three for a transform, a flag each for a flags enum, else one") {
        using core::reflect::field_kind;
        CHECK(value_lines(field_kind::MAT4, nullptr) == 4);
        CHECK(value_lines(field_kind::TRANSFORM, nullptr) == 3);
        CHECK(value_lines(field_kind::VEC3, nullptr) == 1);
        CHECK(value_lines(field_kind::ENUM, nullptr) == 1);
        core::reflect::enum_info flags = {};
        flags.isFlags = true;
        flags.values = {{"NONE", 0}, {"A", 1}, {"B", 2}, {"C", 4}};
        core::reflect::field_info field = {};
        field.kind = field_kind::ENUM;
        field.enumType = &flags;
        CHECK(value_lines(field_kind::ENUM, &field) == 3);
        // An enumeration that is not flags, and flags with no bit but zero, are one line.
        flags.isFlags = false;
        CHECK(value_lines(field_kind::ENUM, &field) == 1);
        flags.isFlags = true;
        flags.values = {{"NONE", 0}};
        CHECK(value_lines(field_kind::ENUM, &field) == 1);
    }

    TEST_CASE("property_drawer_registry - draw_object renders every component type without edits, with the kit alone") {
        editor_test::headless_editor editor = {};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame(math::vec2(800.0f, 4000.0f));
        kit_test::kit_probe_scope probe;
        for (const ecs::component_info &info : editor.context().components().types()) {
            if (info.reflection == nullptr) {
                continue;
            }
            CAPTURE(info.name.view());
            core::json::document object = core::json::document::object();
            bool changed = false;
            probe.reset();
            (void) frame_of(frame, [&](kit::property_section &section) {
                changed = registry.draw_object(*info.reflection, object, false, section) || changed;
            });
            CHECK_FALSE(changed);
            CHECK(probe.stock_items() == 0);
            CHECK(frame.last_canary().vertices == 0);
        }
    }

    TEST_CASE("property_drawer_registry - draw_json handles scalars, vectors, arrays and objects") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document number = core::json::document::from_value(core::json::object({{"v", 1.5}}).root()["v"]);
        core::json::document text = core::json::document::from_value(core::json::object({{"v", "words"}}).root()["v"]);
        core::json::document flag = core::json::document::from_value(core::json::object({{"v", true}}).root()["v"]);
        core::json::document vector = core::json::array({1.0f, 2.0f, 3.0f});
        core::json::document list = core::json::array({"a", "b"});
        core::json::document object = core::json::object({{"inner", core::json::object({{"x", 1}})}, {"n", nullptr}});
        bool changed = false;
        (void) frame_of(frame, [&](kit::property_section &section) {
            changed = registry.draw_json("number", number, false, section, {.basePointer = "/number"}) || changed;
            changed = registry.draw_json("text", text, true, section, {.basePointer = "/text"}) || changed;
            changed = registry.draw_json("flag", flag, false, section, {.basePointer = "/flag"}) || changed;
            changed = registry.draw_json("vector", vector, false, section, {.basePointer = "/vector"}) || changed;
            changed = registry.draw_json("list", list, false, section, {.basePointer = "/list"}) || changed;
            changed = registry.draw_json("object", object, false, section, {.basePointer = "/object"}) || changed;
        });
        CHECK_FALSE(changed);
        CHECK(number.root().as_f64() == doctest::Approx(1.5));
        CHECK(object.root()["inner"]["x"].as_i64() == 1);
        // A leaf is one row labelled as given; a list's elements and an object's members are rows of their own, and
        // a nested object a group, each keyed by its pointer; null shows as "none".
        CHECK(record(frame).text_of(row_of(frame, "/number")) == "number");
        CHECK(record(frame).text_of(row_of(frame, "/vector")) == "vector");
        CHECK(record(frame).text_of(row_of(frame, "/list/0")) == "[0]");
        CHECK(record(frame).text_of(row_of(frame, "/object/inner/x")) == "X");
        const kit::record_item *group = record(frame).find("/object/inner");
        REQUIRE(group != nullptr);
        CHECK(group->kind == kit::widget_kind::PROPERTY_GROUP);
        const kit::record_item *none = inside(frame, kit::widget_kind::LABEL, row_of(frame, "/object/n").bounds);
        REQUIRE(none != nullptr);
        CHECK(record(frame).text_of(*none) == "none");
        // The read-only text keeps its value as it shows it.
        const kit::record_item *words = inside(frame, kit::widget_kind::TEXT_FIELD, row_of(frame, "/text").bounds);
        REQUIRE(words != nullptr);
        CHECK(record(frame).text_of(*words) == "words");
    }

    TEST_CASE("property_drawer_registry - the transform and enum drawers accept the component JSON forms") {
        editor_test::headless_editor editor = {};
        property_drawer_registry registry = {};
        const ecs::component_id cameraId = editor.context().components().find(
          core::string_id("conjure.renderer.camera")
        );
        REQUIRE(cameraId.is_valid());
        const core::reflect::type_info *camera = editor.context().components().info(cameraId).reflection;
        REQUIRE(camera != nullptr);
        core::json::document value = core::json::object({
          {"cameraData", core::json::object({{"projection", "ORTHOGRAPHIC"}, {"verticalFovRadians", 1.0f}})},
          {"priority", 3},
          {"isMain", true},
        });
        kit_test::kit_test_frame frame(math::vec2(800.0f, 1200.0f));
        bool changed = false;
        (void) frame_of(frame, [&](kit::property_section &section) {
            changed = registry.draw_object(*camera, value, false, section) || changed;
        });
        CHECK_FALSE(changed);
        CHECK(value.root()["cameraData"]["projection"].as_string() == "ORTHOGRAPHIC");
        // The enumeration shows its enumerator in sentence words; the struct is a group of its fields.
        const kit::record_item &projection = row_of(frame, "/cameraData/projection");
        const kit::record_item *dropdown = inside(frame, kit::widget_kind::DROPDOWN, projection.bounds);
        REQUIRE(dropdown != nullptr);
        CHECK(record(frame).text_of(*dropdown).find("Orthographic") != std::string_view::npos);

        core::json::document transform = core::json::object({
          {"position", core::json::array({1.0f, 2.0f, 3.0f})},
          {"rotation", core::json::array({0.0f, 0.0f, 0.0f, 1.0f})},
          {"scale", core::json::array({1.0f, 1.0f, 1.0f})},
        });
        core::json::document quaternion = core::json::array({0.0f, 0.0f, 0.0f, 1.0f});
        core::json::document matrix = core::json::document::array();
        for (int index = 0; index < 16; ++index) {
            matrix.push_back(index % 5 == 0 ? 1.0f : 0.0f);
        }
        using core::reflect::field_kind;
        (void) frame_of(frame, [&](kit::property_section &section) {
            const property_draw_context pose = labelled("Transform");
            changed = draw_value(registry, section, "/transform", field_kind::TRANSFORM, pose, transform) || changed;
            changed = draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), quaternion) ||
              changed;
            changed = draw_value(registry, section, "/matrix", field_kind::MAT4, labelled("Matrix"), matrix) || changed;
        });
        CHECK_FALSE(changed);
        CHECK(transform.root()["position"][2].as_f32() == doctest::Approx(3.0f));
        // A transform's row holds three lines (position, rotation, scale: nine fields), a matrix's four of four.
        CHECK(row_of(frame, "/transform").bounds.height() > row_of(frame, "/rotation").bounds.height() * 2.5f);
        const std::vector<std::string> shown = number_texts(frame);
        CHECK(shown.size() == 9 + 3 + 16);
        CHECK(inside(frame, kit::widget_kind::NUMBER_FIELD, row_of(frame, "/matrix").bounds, 15) != nullptr);
        CHECK(inside(frame, kit::widget_kind::NUMBER_FIELD, row_of(frame, "/matrix").bounds, 16) == nullptr);
    }

    TEST_CASE("property_drawer_registry - only the resting rotation rounds to three decimals") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const auto turn = glm::angleAxis(glm::radians(45.0002f), math::vec3(0.0f, 1.0f, 0.0f));
        auto rotation = core::json::array({turn.x, turn.y, turn.z, turn.w});
        const auto original = rotation.to_string();
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), rotation);
        };
        (void) frame_of(frame, body);
        REQUIRE(number_texts(frame).size() == 3);
        CHECK(number_texts(frame)[1] == angle_text("45"));
        CHECK(rotation.to_string() == original);
        type_into(frame, body, number_in(frame, "/rotation", 1), "1.23456");
        CHECK(number_texts(frame)[1] == angle_text("1.235"));
        const auto saved = rotation.to_string();
        const auto id = number_in(frame, "/rotation", 1);
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const auto *state = ImGui::GetInputTextState(id);
        REQUIRE(state != nullptr);
        CHECK(std::string(state->TextA.Data, static_cast<usize>(state->TextLen)) == "1.23456");
        kit_test::key(ImGuiKey_Enter, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        (void) frame_of(frame, body);
        CHECK(rotation.to_string() == saved);
    }

    TEST_CASE("regression - #273 a stored rotation opens for editing as the angle it was made from, without noise") {
        property_drawer_registry registry = {};
        const auto opened = [&registry](const math::vec3 &degrees, usize axis) {
            // A field that never held these angles, as after a restart or another selection.
            kit_test::kit_test_frame frame;
            const math::quat turn = glm::normalize(math::quat(glm::radians(degrees)));
            auto rotation = core::json::array({turn.x, turn.y, turn.z, turn.w});
            const auto original = rotation.to_string();
            const section_body body = [&](kit::property_section &section) {
                (void) draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), rotation);
            };
            (void) frame_of(frame, body);
            const auto id = number_in(frame, "/rotation", axis);
            ImGui::ActivateItemByID(id);
            ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
            (void) frame_of(frame, body);
            (void) frame_of(frame, body);
            const auto *state = ImGui::GetInputTextState(id);
            REQUIRE(state != nullptr);
            CHECK(rotation.to_string() == original);
            return std::string(state->TextA.Data, static_cast<usize>(state->TextLen));
        };
        CHECK(opened(math::vec3(-9.0f, 0.0f, 0.0f), 0) == "-9");
        CHECK(opened(math::vec3(-9.0f, 0.0f, 0.0f), 1) == "0");
        CHECK(opened(math::vec3(0.0f, 90.0f, 0.0f), 1) == "90");
        CHECK(opened(math::vec3(33.0f, -47.5f, 12.345f), 0) == "33");
        CHECK(opened(math::vec3(33.0f, -47.5f, 12.345f), 1) == "-47.5");
        CHECK(opened(math::vec3(33.0f, -47.5f, 12.345f), 2) == "12.345");
        // A small turn made on purpose is no noise.
        CHECK(opened(math::vec3(0.0f, 0.0012f, 0.0f), 1) == "0.0012");
        CHECK(opened(math::vec3(-9.0f, 0.00004f, 33.3333f), 0) == "-9");
        // Beside larger turns an angle takes on more noise than its own size suggests.
        CHECK(opened(math::vec3(2.0f, 40.0f, 30.0f), 0) == "2");
        CHECK(opened(math::vec3(0.0f, 40.0f, 30.0f), 0) == "0");
        CHECK(opened(math::vec3(-150.2f, 86.3f, -82.4f), 0) == "-150.2");
        CHECK(opened(math::vec3(-150.2f, 86.3f, -82.4f), 2) == "-82.4");
        // At a pole X and Z are one turn, which X shows whole.
        CHECK(opened(math::vec3(30.0f, 90.0f, 20.0f), 0) == "10");
        CHECK(opened(math::vec3(30.0f, 90.0f, 20.0f), 2) == "0");
        CHECK(opened(math::vec3(30.0f, -90.0f, 20.0f), 0) == "50");
    }

    TEST_CASE("property_drawer_registry - #273 a tiny turn opens for editing even over a cached identity") {
        for (const f32 sign : {1.0f, -1.0f}) {
            CAPTURE(sign);
            property_drawer_registry registry = {};
            kit_test::kit_test_frame frame;
            auto rotation = core::json::array({0.0f, 0.0f, 0.0f, 1.0f});
            const section_body body = [&](kit::property_section &section) {
                (void) draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), rotation);
            };
            (void) frame_of(frame, body);
            rotation = core::json::array({0.0f, sign * 3.4906585e-7f, 0.0f, sign});
            const auto saved = rotation.to_string();
            (void) frame_of(frame, body);
            REQUIRE(number_texts(frame).size() == 3);
            CHECK(number_texts(frame)[1] == angle_text("0"));
            const auto id = number_in(frame, "/rotation", 1);
            ImGui::ActivateItemByID(id);
            ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
            (void) frame_of(frame, body);
            (void) frame_of(frame, body);
            const auto *state = ImGui::GetInputTextState(id);
            REQUIRE(state != nullptr);
            f32 angle = 0.0f;
            const char *end = state->TextA.Data + state->TextLen;
            const auto parsed = std::from_chars(state->TextA.Data, end, angle);
            REQUIRE(parsed.ptr == end);
            CHECK(std::abs(angle - 0.00004f) < 1.0e-9f);
            CHECK(rotation.to_string() == saved);
        }
    }

    TEST_CASE("property_drawer_registry - #273 typing X leaves the full Y and Z turns in the quaternion") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        auto rotation = core::json::array({0.0f, 3.4906585e-7f, -2.617994e-7f, 1.0f});
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), rotation);
        };
        SUBCASE("two real turns smaller than the resting precision") {
            (void) frame_of(frame, body);
            type_into(frame, body, number_in(frame, "/rotation", 0), "10");
            const auto expected = math::quat(glm::radians(math::vec3(10.0f, 0.00004f, -0.00003f)));
            CHECK(std::abs(rotation.root()[0].as_f32() - expected.x) < 1.0e-7f);
            CHECK(std::abs(rotation.root()[1].as_f32() - expected.y) < 1.0e-10f);
            CHECK(std::abs(rotation.root()[2].as_f32() - expected.z) < 1.0e-10f);
        }
        SUBCASE("a turn whose short text is 60 still carries its last few bits") {
            constexpr f32 Y = 0.50000018f;
            constexpr f32 W = 0.8660253f;
            rotation = core::json::array({0.0f, Y, 0.0f, W});
            (void) frame_of(frame, body);
            type_into(frame, body, number_in(frame, "/rotation", 0), "180");
            // With X at 180 the former Y and W have moved to -Z and X.
            CHECK(std::abs(rotation.root()[2].as_f32() + Y) < 1.0e-7f);
            CHECK(std::abs(rotation.root()[0].as_f32() - W) < 1.0e-7f);
        }
    }

    TEST_CASE("property_drawer_registry - #273 editing close to either pole preserves the tilt") {
        for (const f32 sign : {1.0f, -1.0f}) {
            CAPTURE(sign);
            property_drawer_registry registry = {};
            kit_test::kit_test_frame frame;
            const auto turn = glm::angleAxis(glm::radians(sign * 89.99f), math::vec3(0.0f, 1.0f, 0.0f));
            auto rotation = core::json::array({turn.x, turn.y, turn.z, turn.w});
            const section_body body = [&](kit::property_section &section) {
                (void) draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), rotation);
            };
            (void) frame_of(frame, body);
            type_into(frame, body, number_in(frame, "/rotation", 0), "25");
            const auto expected = turn * glm::angleAxis(glm::radians(25.0f), math::vec3(1.0f, 0.0f, 0.0f));
            const auto value = rotation.root();
            const math::quat actual(value[3].as_f32(), value[0].as_f32(), value[1].as_f32(), value[2].as_f32());
            CHECK(math::same_rotation(actual, expected, 5.0e-7f));

            // At the exact pole, the shared X/Z turn is placed on X. Lowering Y reveals it.
            rotation = core::json::array({0.5f, sign * 0.5f, -sign * 0.5f, 0.5f});
            (void) frame_of(frame, body);
            type_into(frame, body, number_in(frame, "/rotation", 1), "0");
            CHECK(rotation.root()[0].as_f32() == doctest::Approx(0.70710678f));
            CHECK(rotation.root()[1].as_f32() == 0.0f);
            CHECK(rotation.root()[2].as_f32() == 0.0f);
            CHECK(rotation.root()[3].as_f32() == doctest::Approx(0.70710678f));
        }
    }

    TEST_CASE("property_drawer_registry - a rotation typed past 90 degrees keeps its Euler angles for the next edit") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document rotation = core::json::array({0.0f, 0.0f, 0.0f, 1.0f});
        const section_body body = [&](kit::property_section &section) {
            const property_draw_context context = labelled("Rotation");
            (void) draw_value(registry, section, "/rotation", core::reflect::field_kind::QUAT, context, rotation);
        };
        (void) frame_of(frame, body);
        // Yaw to 100 degrees, then set pitch to 0: the second edit must start from (0, 100, 0), not from the
        // decomposition (180, 80, 180) of the stored quaternion.
        type_into(frame, body, number_in(frame, "/rotation", 1), "100");
        type_into(frame, body, number_in(frame, "/rotation", 0), "0");
        const math::quat result = math::quat(
          rotation.root()[3].as_f32(),
          rotation.root()[0].as_f32(),
          rotation.root()[1].as_f32(),
          rotation.root()[2].as_f32()
        );
        const math::quat expected = math::quat(glm::radians(math::vec3(0.0f, 100.0f, 0.0f)));
        CHECK(std::abs(glm::dot(result, expected)) > 0.9999f);
        // The angles show with their unit (the record joins the value and the unit with a space).
        CHECK(number_texts(frame)[1] == "100 " + std::string(kit::ANGLE_UNIT));
    }

    TEST_CASE("regression - code sweep F213 property_drawer_registry cached Euler angles follow a rotation changed "
              "from outside by a hundredth of a degree") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document rotation = core::json::array({0.0f, 0.0f, 0.0f, 1.0f});
        const section_body body = [&](kit::property_section &section) {
            const property_draw_context context = labelled("Rotation");
            (void) draw_value(registry, section, "/rotation", core::reflect::field_kind::QUAT, context, rotation);
        };
        (void) frame_of(frame, body);
        // Yaw 100 degrees is cached as typed; its decomposition would show (180, 80, 180).
        type_into(frame, body, number_in(frame, "/rotation", 1), "100");
        const std::string typedYaw = angle_text("100");
        REQUIRE(count_text(number_texts(frame), typedYaw) == 1);
        const math::quat typed = math::quat(
          rotation.root()[3].as_f32(),
          rotation.root()[0].as_f32(),
          rotation.root()[1].as_f32(),
          rotation.root()[2].as_f32()
        );
        const auto store = [&rotation](const math::quat &value) {
            rotation = core::json::array({value.x, value.y, value.z, value.w});
        };
        SUBCASE("a change of 0.01 degrees is a new rotation: the angles are decomposed again") {
            // Inside the cosine tolerance the check used before (0.16 degrees), which kept the stale angles.
            store(typed * glm::angleAxis(glm::radians(0.01f), math::vec3(1.0f, 0.0f, 0.0f)));
            (void) frame_of(frame, body);
            CHECK(count_text(number_texts(frame), typedYaw) == 0);
        }
        SUBCASE("float rounding of the stored value keeps the angles as typed") {
            store(math::quat(typed.w, typed.x + 2.0e-6f, typed.y - 2.0e-6f, typed.z));
            (void) frame_of(frame, body);
            CHECK(count_text(number_texts(frame), typedYaw) == 1);
        }
        SUBCASE("the same rotation as -q keeps the angles as typed") {
            store(-typed);
            (void) frame_of(frame, body);
            CHECK(count_text(number_texts(frame), typedYaw) == 1);
        }
    }

    TEST_CASE("property_drawer_registry - typing into an unranged u64 field writes the typed value") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document value = scalar(5);
        core::json::document small = scalar(5);
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/big", core::reflect::field_kind::U64, labelled("Big"), value);
            (void) draw_value(registry, section, "/small", core::reflect::field_kind::I8, labelled("Small"), small);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/big"), "12345678901234567890");
        CHECK(value.root().as_u64() == 12345678901234567890ull);
        // A narrower kind clamps a typed value to its own range.
        type_into(frame, body, number_in(frame, "/small"), "300");
        CHECK(small.root().as_i64() == 127);
        type_into(frame, body, number_in(frame, "/small"), "-300");
        CHECK(small.root().as_i64() == -128);
    }

    TEST_CASE("property_drawer_registry - a field with only a minimum draws a field clamped to it") {
        core::reflect::field_info count = {};
        count.name = "count";
        count.kind = core::reflect::field_kind::I32;
        count.attributes.min = 0.0;
        core::reflect::field_info speed = {};
        speed.name = "speed";
        speed.kind = core::reflect::field_kind::F32;
        speed.attributes.min = 0.0;
        core::reflect::type_info type = {};
        type.name = "test.bounded";
        type.fields = {count, speed};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({{"count", 5}, {"speed", 1.0f}});
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/count"), "-5");
        CHECK(object.root()["count"].as_i64() == 0);
        type_into(frame, body, number_in(frame, "/speed"), "-5");
        CHECK(object.root()["speed"].as_f64() == doctest::Approx(0.0));
        // Typing above the open end is kept.
        type_into(frame, body, number_in(frame, "/count"), "123456");
        CHECK(object.root()["count"].as_i64() == 123456);
    }

    TEST_CASE("property_drawer_registry - an f32 field bounded beyond the float range's half is clamped, not refused") {
        // ImGui's float slider asserted on a bound beyond half the float range: the kit's field has no slider, and
        // keeps to the bounds whatever their size.
        core::reflect::field_info wide = {};
        wide.name = "wide";
        wide.kind = core::reflect::field_kind::F32;
        wide.attributes.min = 0.0;
        wide.attributes.max = 3.0e38;
        core::reflect::type_info type = {};
        type.name = "test.wide";
        type.fields = {wide};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({{"wide", 1.0f}});
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/wide"), "5");
        CHECK(object.root()["wide"].as_f64() == doctest::Approx(5.0));
        type_into(frame, body, number_in(frame, "/wide"), "-5");
        CHECK(object.root()["wide"].as_f64() == doctest::Approx(0.0));
    }

    TEST_CASE("property_drawer_registry - a narrow range opens the exact number for editing") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        auto context = labelled("Damping");
        context.range = property_number_range{0.12, 0.13};
        core::json::document value = core::json::init_value(0.123456789012).to_document();
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/damping", field_kind::F64, context, value);
        };
        (void) frame_of(frame, body);
        const auto id = number_in(frame, "/damping");
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        REQUIRE(frame.kit().edits().owns(id));
        CHECK(frame.kit().edits().buffer() == "0.123456789012");
        kit_test::key(ImGuiKey_Escape, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Escape, false);
        (void) frame_of(frame, body);
        CHECK(value.root().as_f64() == 0.123456789012);
    }

    TEST_CASE("property_drawer_registry - editing one of two transform fields leaves the other unchanged") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document startValue = transform_json(1.0f);
        core::json::document endValue = transform_json(1.0f);
        using core::reflect::field_kind;
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/start", field_kind::TRANSFORM, labelled("Start"), startValue);
            (void) draw_value(registry, section, "/end", field_kind::TRANSFORM, labelled("End"), endValue);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/start"), "7");
        CHECK(startValue.root()["position"][0].as_f32() == doctest::Approx(7.0f));
        CHECK(endValue.root()["position"][0].as_f32() == doctest::Approx(1.0f));
        // The scale, the third line's first field, is its own.
        type_into(frame, body, number_in(frame, "/end", 6), "2");
        CHECK(endValue.root()["scale"][0].as_f32() == doctest::Approx(2.0f));
        CHECK(endValue.root()["position"][0].as_f32() == doctest::Approx(1.0f));
    }

    TEST_CASE("property_drawer_registry - two flag fields of one enum toggle independently") {
        core::reflect::enum_info flags = {};
        flags.name = "test.flags";
        flags.isFlags = true;
        flags.values = {{"NONE", 0}, {"A", 1}, {"B", 2}};
        core::reflect::field_info firstField = {};
        firstField.name = "first";
        firstField.kind = core::reflect::field_kind::ENUM;
        firstField.enumType = &flags;
        core::reflect::field_info secondField = firstField;
        secondField.name = "second";
        core::json::document firstValue = no_flags();
        core::json::document secondValue = no_flags();
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        using core::reflect::field_kind;
        const section_body body = [&](kit::property_section &section) {
            const property_draw_context first = labelled("First", &firstField);
            const property_draw_context second = labelled("Second", &secondField);
            (void) draw_value(registry, section, "/first", field_kind::ENUM, first, firstValue);
            (void) draw_value(registry, section, "/second", field_kind::ENUM, second, secondValue);
        };
        (void) frame_of(frame, body);
        // A checkbox per flag, one a line, labelled in sentence words; NONE has none.
        const kit::record_item &second = row_of(frame, "/second");
        const kit::record_item *b = inside(frame, kit::widget_kind::CHECKBOX, second.bounds, 1);
        REQUIRE(b != nullptr);
        CHECK(record(frame).text_of(*b) == "B");
        CHECK(inside(frame, kit::widget_kind::CHECKBOX, second.bounds, 2) == nullptr);
        click(frame, body, b->id);
        CHECK(flags.parse_value(secondValue.root().as_string()).value_or(-1) == 2);
        CHECK(flags.parse_value(firstValue.root().as_string()).value_or(-1) == 0);
        // And off again.
        click(frame, body, inside(frame, kit::widget_kind::CHECKBOX, row_of(frame, "/second").bounds, 1)->id);
        CHECK(flags.parse_value(secondValue.root().as_string()).value_or(-1) == 0);
    }

    TEST_CASE("property_drawer_registry - an enum field opens on its value and writes the enumerator chosen") {
        core::reflect::enum_info space = {};
        space.name = "test.space";
        space.values = {{"WORLD", 0}, {"SCREEN", 1}};
        core::reflect::field_info field = {};
        field.name = "space";
        field.kind = core::reflect::field_kind::ENUM;
        field.enumType = &space;
        core::json::document value = core::json::document::from_value(core::json::object({{"v", "WORLD"}}).root()["v"]);
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            const property_draw_context context = labelled("Space", &field);
            const bool drawn = draw_value(registry, section, "/space", core::reflect::field_kind::ENUM, context, value);
            changed = drawn || changed;
        };
        (void) frame_of(frame, body);
        const kit::record_item *dropdown = inside(frame, kit::widget_kind::DROPDOWN, row_of(frame, "/space").bounds);
        REQUIRE(dropdown != nullptr);
        CHECK(record(frame).text_of(*dropdown).find("World") != std::string_view::npos);
        click(frame, body, dropdown->id);
        // The list's rows, the current one first in the keyboard's hands: Down then Enter chooses Screen.
        std::vector<const kit::record_item *> rows = items_of(frame, kit::widget_kind::LIST_ROW);
        REQUIRE(rows.size() == 2);
        CHECK(record(frame).text_of(*rows[1]) == "Screen");
        CHECK_FALSE(changed);
        click(frame, body, rows[1]->id);
        CHECK(changed);
        CHECK(value.root().as_string() == "SCREEN");
        // A value no enumerator has shows as it is.
        value = core::json::document::from_value(core::json::object({{"v", "ELSEWHERE"}}).root()["v"]);
        (void) frame_of(frame, body);
        dropdown = inside(frame, kit::widget_kind::DROPDOWN, row_of(frame, "/space").bounds);
        REQUIRE(dropdown != nullptr);
        CHECK(record(frame).text_of(*dropdown).find("ELSEWHERE") != std::string_view::npos);
    }

    TEST_CASE("property_drawer_registry - a bool is a checkbox the row's read-only mark keeps from changing") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document visible = core::json::document::from_value(core::json::object({{"v", false}}).root()["v"]);
        core::json::document locked = core::json::document::from_value(core::json::object({{"v", false}}).root()["v"]);
        const section_body body = [&](kit::property_section &section) {
            const property_draw_context context = labelled("Visible");
            (void) draw_value(registry, section, "/visible", core::reflect::field_kind::BOOL, context, visible);
            property_draw_context readOnly = labelled("Locked");
            readOnly.readOnly = true;
            (void) draw_value(registry, section, "/locked", core::reflect::field_kind::BOOL, readOnly, locked);
        };
        (void) frame_of(frame, body);
        const kit::record_item *box = inside(frame, kit::widget_kind::CHECKBOX, row_of(frame, "/visible").bounds);
        REQUIRE(box != nullptr);
        // Its accessible name is the row's label.
        CHECK(record(frame).text_of(*box) == "Visible");
        click(frame, body, box->id);
        CHECK(visible.root().as_bool());
        const kit::record_item *lockedBox = inside(frame, kit::widget_kind::CHECKBOX, row_of(frame, "/locked").bounds);
        REQUIRE(lockedBox != nullptr);
        click(frame, body, lockedBox->id);
        CHECK_FALSE(locked.root().as_bool());
    }

    TEST_CASE("property_drawer_registry - no name is an empty field, and an emptied field stores no name") {
        const std::string none = core::string_id::null().to_string();
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document group = text_value(none);
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            const auto kind = core::reflect::field_kind::STRING_ID;
            changed = draw_value(registry, section, "/group", kind, labelled("Group"), group);
        };
        (void) frame_of(frame, body);
        const auto field = [&]() {
            const kit::record_item *found = inside(frame, kit::widget_kind::TEXT_FIELD, row_of(frame, "/group").bounds);
            REQUIRE(found != nullptr);
            return *found;
        };
        // Drawing it is no edit, and what is stored stays the null id.
        CHECK(std::string(record(frame).text_of(field())).find('#') == std::string::npos);
        CHECK_FALSE(changed);
        CHECK(group.root().as_string() == none);

        type_into(frame, body, field().id, "Music");
        CHECK(group.root().as_string() == "Music");
        CHECK(std::string(record(frame).text_of(field())).find("Music") != std::string::npos);

        ImGui::ActivateItemByID(field().id);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Backspace, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Backspace, false);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, true);
        (void) frame_of(frame, body);
        CHECK(changed);
        kit_test::key(ImGuiKey_Enter, false);
        (void) frame_of(frame, body);
        CHECK(group.root().as_string() == none);
    }

    TEST_CASE("property_drawer_registry - a text writes on a commit only, and a guid that does not parse never") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document name = core::json::document::from_value(core::json::object({{"v", "old"}}).root()["v"]);
        core::json::document guid = core::json::document::from_value(core::json::object({{"v", ""}}).root()["v"]);
        using core::reflect::field_kind;
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/name", field_kind::STRING, labelled("Name"), name);
            (void) draw_value(registry, section, "/guid", field_kind::UUID, labelled("Guid"), guid);
        };
        (void) frame_of(frame, body);
        const auto field_of = [&](std::string_view row) {
            const kit::record_item *field = inside(frame, kit::widget_kind::TEXT_FIELD, row_of(frame, row).bounds);
            REQUIRE(field != nullptr);
            return field->id;
        };
        // Typing alone writes nothing; Enter commits (the field's text replaced as it was selected on activation).
        ImGui::ActivateItemByID(field_of("/name"));
        (void) frame_of(frame, body);
        kit_test::type_text("new");
        (void) frame_of(frame, body);
        CHECK(name.root().as_string() == "old");
        kit_test::key(ImGuiKey_Enter, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        (void) frame_of(frame, body);
        CHECK(name.root().as_string() == "new");

        type_into(frame, body, field_of("/guid"), "not a guid");
        CHECK(guid.root().as_string().empty());
        type_into(frame, body, field_of("/guid"), "00000000-0000-0000-0000-00000000002a");
        CHECK(guid.root().as_string() == "00000000-0000-0000-0000-00000000002a");
        // A stored text that is no guid is marked invalid.
        guid = core::json::document::from_value(core::json::object({{"v", "broken"}}).root()["v"]);
        (void) frame_of(frame, body);
        const kit::record_item *field = inside(frame, kit::widget_kind::TEXT_FIELD, row_of(frame, "/guid").bounds);
        REQUIRE(field != nullptr);
        CHECK(field->line == kit::colour_token::ERR);
    }

    TEST_CASE("property_drawer_registry - an entity reference shows its entity's name, invalid when it names none") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const std::string known = "00000000-0000-0000-0000-000000000001";
        const std::string gone = "00000000-0000-0000-0000-000000000002";
        const entity_name_fn names = [&](std::string_view guid) -> std::optional<std::string> {
            if (guid == known) {
                return std::string("Board");
            }
            return std::nullopt;
        };
        core::json::document target = core::json::document::from_value(core::json::object({{"v", known}}).root()["v"]);
        const section_body body = [&](kit::property_section &section) {
            property_draw_context context = labelled("Target");
            context.entityName = &names;
            (void) draw_value(registry, section, "/target", core::reflect::field_kind::ENTITY, context, target);
        };
        (void) frame_of(frame, body);
        const auto field = [&]() {
            const kit::rect &row = row_of(frame, "/target").bounds;
            const kit::record_item *found = inside(frame, kit::widget_kind::DROPDOWN, row);
            REQUIRE(found != nullptr);
            return found;
        };
        CHECK(record(frame).text_of(*field()).find("Board") != std::string_view::npos);
        CHECK(field()->line != kit::colour_token::ERR);
        target = core::json::document::from_value(core::json::object({{"v", gone}}).root()["v"]);
        (void) frame_of(frame, body);
        CHECK(field()->line == kit::colour_token::ERR);
        CHECK(record(frame).text_of(*field()).find("Missing Object") != std::string_view::npos);
        CHECK(record(frame).text_of(*field()).find(gone) == std::string_view::npos);
        // Choosing None clears even an unresolved reference.
        ImGui::ActivateItemByID(field()->id);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const auto rows = items_of(frame, kit::widget_kind::LIST_ROW);
        REQUIRE(rows.size() == 1);
        CHECK(record(frame).text_of(*rows[0]).find("None") != std::string_view::npos);
        ImGui::ActivateItemByID(rows[0]->id);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        CHECK(target.root().is_null());
        CHECK(record(frame).text_of(*field()).find("None") != std::string_view::npos);
    }

    TEST_CASE("property_drawer_registry - a held grip names the object or enum in the script list") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        property_list_edit edit = {};
        object_source objects = {};
        objects.resolve = [](u64 handle, std::string_view) -> std::optional<object_choice> {
            if (handle == 42) {
                return object_choice{.handle = handle, .name = "Beacon", .icon = "component.light"};
            }
            return std::nullopt;
        };
        json_member_info list = {};
        list.kind = field_kind::ENTITY;
        list.list = true;
        list.newItem = core::json::document::parse("0").value();
        i32 item = 42;
        std::string_view title = "Beacon";
        std::string_view icon = "component.light";
        SUBCASE("a named object with its icon") {
            item = 42;
        }
        SUBCASE("unassigned") {
            item = 0;
            title = "None";
            icon = {};
        }
        SUBCASE("the target disappeared") {
            item = 7;
            title = "Missing Object";
            icon = {};
        }
        SUBCASE("a declared enum value") {
            list.kind = field_kind::ENUM;
            list.choices.emplace().values = {{"Go", 42}, {"Wait", 71}};
            title = "Go";
            icon = {};
        }
        const json_member_fn member = [&](std::string_view) { return list; };
        const property_walk walk = {
          .objects = &objects, .listEdit = &edit, .listScope = "Script", .member = &member,
        };
        auto fields = core::json::object({{"Items", core::json::array({item})}});
        const section_body body = [&](kit::property_section &section) {
            CHECK_FALSE(registry.draw_json("Script", fields, false, section, walk));
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const auto from = CONJURE_REQUIRE_NOT_NULL(record(frame).find("move_item")).bounds.centre();
        frame.set_mouse(from, false);
        (void) frame_of(frame, body);
        frame.set_mouse(from, true);
        (void) frame_of(frame, body);
        frame.set_mouse(from + math::vec2(10.0f, 0.0f), true);
        (void) frame_of(frame, body);
        REQUIRE(edit.grip != 0);
        CHECK(edit.title == title);
        CHECK(edit.icon == icon);
        frame.set_mouse(from, false);
        (void) frame_of(frame, body);
    }

    TEST_CASE("property_drawer_registry - an open object field reuses the rows built on its first frame") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        object_source source = {};
        usize builds = 0;
        source.list = [&]() {
            ++builds;
            return std::vector<object_choice>{{.handle = 1, .name = "Door"}};
        };
        auto target = core::json::document::parse("0").value();
        const section_body body = [&](kit::property_section &section) {
            property_draw_context context = labelled("Target");
            context.objects = &source;
            (void) draw_value(registry, section, "/target", core::reflect::field_kind::ENTITY, context, target);
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        REQUIRE(builds == 0);
        const auto fields = items_of(frame, kit::widget_kind::DROPDOWN);
        REQUIRE(fields.size() == 1);
        ImGui::ActivateItemByID(fields.front()->id);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        REQUIRE(source.rows.size() == 2);
        const auto *rows = source.rows.data();
        CHECK(rows[1].text == "Door");
        kit_test::type_text("oo");
        for (int index = 0; index < 4; ++index) {
            (void) frame_of(frame, body);
            CHECK(source.rows.data() == rows);
            CHECK(items_of(frame, kit::widget_kind::LIST_ROW).size() == 2);
        }
        CHECK(builds == 1);
    }

    TEST_CASE("regression - code sweep F250 property_drawer_registry shows an infinite or NaN float as inf, -inf or "
      "nan") {
        // The reflection JSON of a float: +infinity is "inf", -infinity "-inf" and NaN null (10_core.md C15).
        core::reflect::field_info bounded = float_field("bounded", core::reflect::field_kind::F32);
        bounded.attributes.min = 0.0;
        bounded.attributes.max = 10.0;
        core::reflect::type_info type = {};
        type.name = "test.limits";
        type.fields = {
            float_field("limit", core::reflect::field_kind::F32),
            float_field("range", core::reflect::field_kind::F64),
            float_field("ratio", core::reflect::field_kind::F32),
            bounded,
            float_field("offset", core::reflect::field_kind::VEC3),
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({
          {"limit", "inf"},
          {"range", "-inf"},
          {"ratio", nullptr},
          {"bounded", "inf"},
          {"offset", core::json::array({1.5f, "-inf", nullptr})},
        });
        const std::string before = object.to_string();
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            changed = registry.draw_object(type, object, false, section) || changed;
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const std::vector<std::string> shown = number_texts(frame);
        CAPTURE(shown.size());
        // limit, bounded / range, offset.y / ratio, offset.z.
        CHECK(count_text(shown, "inf") == 2);
        CHECK(count_text(shown, "-inf") == 2);
        CHECK(count_text(shown, "nan") == 2);
        CHECK(count_text(shown, "1.5") == 1);
        CHECK(count_text(shown, "0") == 0);
        // Showing a value is not an edit.
        CHECK_FALSE(changed);
        CHECK(object.to_string() == before);
    }

    TEST_CASE("regression - code sweep F250 property_drawer_registry an infinite or NaN component survives an edit "
      "of its neighbour") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document vector = core::json::array({1.0f, "inf", nullptr, "-inf"});
        core::json::document matrix = core::json::document::array();
        for (int index = 0; index < 16; ++index) {
            if (index == 5) {
                matrix.push_back("inf");
            } else if (index == 10) {
                matrix.push_back(nullptr);
            } else {
                matrix.push_back(0.0f);
            }
        }
        using core::reflect::field_kind;
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/offset", field_kind::VEC4, labelled("Offset"), vector);
            (void) draw_value(registry, section, "/matrix", field_kind::MAT4, labelled("Matrix"), matrix);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/offset", 0), "7");
        CHECK(vector.to_string() == R"([7.0,"inf",null,"-inf"])");

        // A number typed over an infinity or a NaN replaces it; the rest stays.
        type_into(frame, body, number_in(frame, "/offset", 1), "2");
        CHECK(vector.to_string() == R"([7.0,2.0,null,"-inf"])");
        type_into(frame, body, number_in(frame, "/offset", 2), "3");
        CHECK(vector.to_string() == R"([7.0,2.0,3.0,"-inf"])");

        // The same for the cells of a matrix.
        type_into(frame, body, number_in(frame, "/matrix", 0), "4");
        CHECK(matrix.root()[0].as_f32() == doctest::Approx(4.0f));
        CHECK(matrix.root()[5].as_string() == "inf");
        CHECK(matrix.root()[10].is_null());
        CHECK(matrix.root()[15].as_f32(1.0f) == doctest::Approx(0.0f));
    }

    TEST_CASE("regression - phase3b images-9 a UV rect shows its corner and size, X Y W H, and writes its corners") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        using core::reflect::field_kind;
        const core::reflect::field_info uvRect = float_field("uvRect", field_kind::VEC4);
        const core::reflect::field_info shadowUvRect = float_field("shadowUvRect", field_kind::VEC4);
        const core::reflect::field_info offset = float_field("offset", field_kind::VEC4);
        core::json::document uv = core::json::array({0.25f, 0.5f, 0.75f, 1.0f});
        core::json::document shadow = core::json::array({0.0f, 0.0f, 0.5f, 0.5f});
        core::json::document plain = core::json::array({0.25f, 0.5f, 0.75f, 1.0f});
        core::json::document endless = core::json::array({0.0f, 0.0f, "inf", 1.0f});
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/uvRect", field_kind::VEC4, labelled("UV rect", &uvRect), uv);
            const property_draw_context shadowContext = labelled("Shadow", &shadowUvRect);
            (void) draw_value(registry, section, "/shadow", field_kind::VEC4, shadowContext, shadow);
            (void) draw_value(registry, section, "/offset", field_kind::VEC4, labelled("Offset", &offset), plain);
            (void) draw_value(registry, section, "/endless", field_kind::VEC4, labelled("Endless", &uvRect), endless);
        };
        (void) frame_of(frame, body);
        const auto tags_of = [&](std::string_view rowKey) {
            const kit::record_item *field = inside(frame, kit::widget_kind::VECTOR_FIELD, row_of(frame, rowKey).bounds);
            REQUIRE(field != nullptr);
            return std::string(record(frame).text_of(*field));
        };
        const auto numbers_of = [&](std::string_view rowKey) {
            std::vector<std::string> texts = {};
            for (usize index = 0; index < 4; ++index) {
                const kit::rect &row = row_of(frame, rowKey).bounds;
                const kit::record_item *number = inside(frame, kit::widget_kind::NUMBER_FIELD, row, index);
                REQUIRE(number != nullptr);
                texts.emplace_back(record(frame).text_of(*number));
            }
            return texts;
        };
        // The corners (0.25, 0.5) and (0.75, 1) read as the corner (0.25, 0.5) and the size 0.5 by 0.5.
        CHECK(tags_of("/uvRect") == "X Y W H");
        CHECK(numbers_of("/uvRect") == std::vector<std::string>{"0.25", "0.5", "0.5", "0.5"});
        CHECK(tags_of("/shadow") == "X Y W H");
        // Any other vec4 keeps its axis tags and its four numbers; so does a rect with an infinite corner.
        CHECK(tags_of("/offset") == "X Y Z W");
        CHECK(numbers_of("/offset") == std::vector<std::string>{"0.25", "0.5", "0.75", "1"});
        CHECK(tags_of("/endless") == "X Y Z W");

        // W resizes: the second corner is the first plus the new width.
        type_into(frame, body, number_in(frame, "/uvRect", 2), "0.25");
        CHECK(uv.root()[0].as_f32() == doctest::Approx(0.25f));
        CHECK(uv.root()[1].as_f32() == doctest::Approx(0.5f));
        CHECK(uv.root()[2].as_f32() == doctest::Approx(0.5f));
        CHECK(uv.root()[3].as_f32() == doctest::Approx(1.0f));
        // X moves: both corners, the size kept.
        type_into(frame, body, number_in(frame, "/uvRect", 0), "0");
        CHECK(uv.root()[0].as_f32() == doctest::Approx(0.0f));
        CHECK(uv.root()[2].as_f32() == doctest::Approx(0.25f));
        CHECK(numbers_of("/uvRect") == std::vector<std::string>{"0", "0.5", "0.25", "0.5"});
        // The plain vec4 writes its components as they are.
        type_into(frame, body, number_in(frame, "/offset", 2), "2");
        CHECK(plain.root()[2].as_f32() == doctest::Approx(2.0f));
        CHECK(plain.root()[3].as_f32() == doctest::Approx(1.0f));
    }

    TEST_CASE("regression - code sweep F250 property_drawer_registry a typed inf or nan is not written") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        // No draw may report an edit either: the inspector would send a component.set that changes nothing.
        bool changed = false;
        core::json::document vector = core::json::array({1.0f, 2.0f, "inf"});
        core::json::document range = core::json::document::from_value(core::json::object({{"v", 1.5}}).root()["v"]);
        core::json::document rotation = core::json::array({0.0f, 0.0f, 0.0f, 1.0f});
        using core::reflect::field_kind;
        const section_body body = [&](kit::property_section &section) {
            changed = draw_value(registry, section, "/offset", field_kind::VEC3, labelled("Offset"), vector) || changed;
            changed = draw_value(registry, section, "/range", field_kind::F64, labelled("Range"), range) || changed;
            changed = draw_value(registry, section, "/rotation", field_kind::QUAT, labelled("Rotation"), rotation) ||
              changed;
        };
        (void) frame_of(frame, body);
        const std::string before = vector.to_string();
        for (const char *typed : {"inf", "-inf", "nan"}) {
            CAPTURE(typed);
            type_into(frame, body, number_in(frame, "/offset", 0), typed);
            CHECK(vector.to_string() == before);
            CHECK_FALSE(changed);
        }
        // A scalar refuses it as well.
        type_into(frame, body, number_in(frame, "/range"), "inf");
        CHECK(range.root().as_f64() == doctest::Approx(1.5));
        CHECK_FALSE(changed);
        // A rotation angle typed as inf would make every component NaN.
        type_into(frame, body, number_in(frame, "/rotation", 1), "inf");
        CHECK(rotation.to_string() == R"([0.0,0.0,0.0,1.0])");
        CHECK_FALSE(changed);
    }

    TEST_CASE("property_drawer_registry - a scalar holding an infinity takes a typed number and leaves its "
      "neighbours alone") {
        core::reflect::type_info type = {};
        type.name = "test.limits";
        type.fields = {
            float_field("limit", core::reflect::field_kind::F32),
            float_field("range", core::reflect::field_kind::F64),
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({{"limit", "inf"}, {"range", "-inf"}});
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/limit"), "5");
        CHECK(object.root()["limit"].as_f64() == doctest::Approx(5.0));
        CHECK(object.root()["range"].as_string() == "-inf");
        type_into(frame, body, number_in(frame, "/range"), "8");
        CHECK(object.root()["range"].as_f64() == doctest::Approx(8.0));
    }

    TEST_CASE("regression - code sweep F250 property_drawer_registry a colour with an infinite channel is edited as "
      "numbers") {
        // A swatch's colour is 8-bit, which an infinity has no value for: such a colour is a vector of its channels.
        const core::reflect::field_info tint = float_field("tint", core::reflect::field_kind::VEC4);
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document colour = core::json::array({0.25f, "inf", 0.0f, 1.0f});
        const section_body body = [&](kit::property_section &section) {
            const property_draw_context context = labelled("Tint", &tint);
            (void) draw_value(registry, section, "/tint", core::reflect::field_kind::VEC4, context, colour);
        };
        (void) frame_of(frame, body);
        const std::vector<std::string> shown = number_texts(frame);
        CHECK(count_text(shown, "inf") == 1);
        CHECK(count_text(shown, "0.25") == 1);
        CHECK(items_of(frame, kit::widget_kind::COLOUR_SWATCH).empty());
        type_into(frame, body, number_in(frame, "/tint", 0), "0.5");
        CHECK(colour.to_string() == R"([0.5,"inf",0.0,1.0])");
        // A finite colour keeps its numbers alongside the preview.
        type_into(frame, body, number_in(frame, "/tint", 1), "0.75");
        CHECK(colour.to_string() == R"([0.5,0.75,0.0,1.0])");
        (void) frame_of(frame, body);
        CHECK(items_of(frame, kit::widget_kind::COLOUR_SWATCH).size() == 1);
        CHECK(number_texts(frame) == std::vector<std::string>{"0.5", "0.75", "0", "1"});
    }

    TEST_CASE("regression - phase4a images-2 a colour's swatch is HDR only where its field or its value allows it") {
        // The v10 images: every float colour opened the HDR picker (no hex, unclamped channels), the sprite's 0 to 1
        // tint included. A colour is held to 0 to 1, with its hex, unless its field's limits reach past them or its
        // value already does (which a picker held to 0 to 1 would clamp at its first edit).
        core::reflect::field_info plain = float_field("colour", core::reflect::field_kind::VEC4);
        core::reflect::field_info bright = float_field("emissiveColour", core::reflect::field_kind::VEC3);
        bright.attributes.max = 16.0;
        core::reflect::field_info signedTint = float_field("tint", core::reflect::field_kind::VEC3);
        signedTint.attributes.min = -1.0;
        core::reflect::field_info bounded = float_field("tint", core::reflect::field_kind::VEC3);
        bounded.attributes.min = 0.0;
        bounded.attributes.max = 1.0;
        struct sample {
            const core::reflect::field_info *field = nullptr;
            core::reflect::field_kind kind = core::reflect::field_kind::VEC4;
            core::json::document value = core::json::document::array();
            bool hdr = false;
        };
        const std::array<sample, 6> samples = {{
            {&plain, core::reflect::field_kind::VEC4, core::json::array({1.0f, 0.5f, 0.25f, 1.0f}), false},
            {&bounded, core::reflect::field_kind::VEC3, core::json::array({0.0f, 0.5f, 1.0f}), false},
            {&bright, core::reflect::field_kind::VEC3, core::json::array({1.0f, 0.5f, 0.25f}), true},
            {&signedTint, core::reflect::field_kind::VEC3, core::json::array({0.5f, 0.5f, 0.5f}), true},
            {&plain, core::reflect::field_kind::VEC4, core::json::array({2.4f, 1.2f, 0.36f, 1.0f}), true},
            {nullptr, core::reflect::field_kind::VEC3, core::json::array({0.25f, 0.5f, 0.75f}), false},
        }};
        for (usize index = 0; index < samples.size(); ++index) {
            CAPTURE(index);
            const sample &shown = samples[index];
            property_drawer_registry registry = {};
            kit_test::kit_test_frame frame;
            // A popup of labels without text metrics has no size: the picker needs metrics.
            const kit::fixed_text_metrics metrics;
            frame.kit().set_metrics(&metrics);
            core::json::document value = core::json::document::from_value(shown.value.root());
            const section_body body = [&](kit::property_section &section) {
                property_draw_context context = labelled("Colour", shown.field);
                if (shown.field == nullptr) {
                    // An unreflected value (a script's JSON field) is a colour by its name alone.
                    context.field = nullptr;
                }
                (void) draw_value(registry, section, "/colour", shown.kind, context, value);
            };
            (void) frame_of(frame, body);
            const std::vector<const kit::record_item *> swatches = items_of(frame, kit::widget_kind::COLOUR_SWATCH);
            if (shown.field == nullptr) {
                // Without a field nothing names the value a colour: it is a vector of numbers, never HDR either.
                CHECK(swatches.empty());
                continue;
            }
            REQUIRE(swatches.size() == 1);
            // Its picker: a hex field exactly when the colour is held to 0 to 1.
            click(frame, body, swatches.front()->id);
            (void) frame_of(frame, body);
            (void) frame_of(frame, body);
            REQUIRE_FALSE(items_of(frame, kit::widget_kind::COLOUR_PICKER).empty());
            REQUIRE(record(frame).find("channels") != nullptr);
            CHECK((record(frame).find("##hex") != nullptr) == !shown.hdr);
            // Opening it changes nothing.
            CHECK(value.root() == shown.value.root());
        }
    }

    TEST_CASE("regression - code sweep F250 property_drawer_registry a rotation with an infinite or NaN component "
      "shows nan and a typed angle repairs it") {
        // An infinity turns into a NaN by arithmetic (inf * 0 while normalising), which carries a sign on some
        // hosts: the C library would print it as "-nan(ind)" or "-nan".
        struct broken_rotation {
            usize index = 0;
            std::string_view text = {};   // empty for a NaN (null)
        };
        for (const broken_rotation &broken : {
               broken_rotation{1, ""},
               broken_rotation{1, "inf"},
               broken_rotation{0, "-inf"},
               broken_rotation{3, "inf"},
             }) {
            CAPTURE(broken.index);
            CAPTURE(broken.text);
            property_drawer_registry registry = {};
            kit_test::kit_test_frame frame;
            core::json::document rotation = core::json::document::array();
            for (usize index = 0; index < 4; ++index) {
                if (index != broken.index) {
                    rotation.push_back(index == 3 ? 1.0f : 0.0f);
                } else if (!broken.text.empty()) {
                    rotation.push_back(broken.text);
                } else {
                    rotation.push_back(nullptr);
                }
            }
            const std::string before = rotation.to_string();
            bool changed = false;
            const section_body body = [&](kit::property_section &section) {
                changed = draw_value(registry, section, "/rotation", core::reflect::field_kind::QUAT,
                  labelled("Rotation"), rotation) || changed;
            };
            (void) frame_of(frame, body);
            const std::vector<std::string> shown = number_texts(frame);
            const std::string degrees = " " + std::string(kit::ANGLE_UNIT);
            CHECK(count_text(shown, "nan" + degrees) == 3);
            CHECK(count_text(shown, "-nan" + degrees) == 0);
            CHECK(count_text(shown, "0" + degrees) == 0);
            CHECK_FALSE(changed);
            CHECK(rotation.to_string() == before);
            // Yaw typed: the two angles that are still not numbers count as zero.
            type_into(frame, body, number_in(frame, "/rotation", 1), "90");
            REQUIRE(rotation.root().size() == 4);
            for (usize index = 0; index < 4; ++index) {
                CAPTURE(index);
                REQUIRE(rotation.root()[index].is_number());
            }
            const math::quat result = math::quat(
              rotation.root()[3].as_f32(),
              rotation.root()[0].as_f32(),
              rotation.root()[1].as_f32(),
              rotation.root()[2].as_f32()
            );
            const math::quat expected = math::quat(glm::radians(math::vec3(0.0f, 90.0f, 0.0f)));
            CHECK(std::abs(glm::dot(result, expected)) > 0.9999f);
        }
    }

    TEST_CASE("regression - code sweep F250 property_drawer_registry a float member the object does not hold is "
      "drawn as zero, not as nan") {
        // Null is NaN only where the object holds it; a missing member copies as null too.
        core::reflect::type_info inner = {};
        inner.name = "test.inner";
        inner.fields = {
            float_field("ratio", core::reflect::field_kind::F32),
            float_field("span", core::reflect::field_kind::F64),
        };
        core::reflect::field_info nested = {};
        nested.name = "nested";
        nested.kind = core::reflect::field_kind::STRUCT;
        nested.structType = &inner;
        core::reflect::type_info type = {};
        type.name = "test.partial";
        type.fields = {
            float_field("speed", core::reflect::field_kind::F32),
            float_field("range", core::reflect::field_kind::F64),
            nested,
        };
        property_drawer_registry registry = {};
        // 'nested' missing, then present but not an object: its floats are missing members either way.
        for (core::json::document object : {core::json::document::object(), core::json::object({{"nested", 5}})}) {
            kit_test::kit_test_frame frame;
            const std::string before = object.to_string();
            CAPTURE(before);
            bool changed = false;
            (void) frame_of(frame, [&](kit::property_section &section) {
                changed = registry.draw_object(type, object, false, section) || changed;
            });
            const std::vector<std::string> shown = number_texts(frame);
            // speed, range, nested.ratio, nested.span.
            CHECK(count_text(shown, "0") == 4);
            CHECK(count_text(shown, "nan") == 0);
            CHECK_FALSE(changed);
            CHECK(object.to_string() == before);
        }
        // A member the object holds as null is still a NaN.
        kit_test::kit_test_frame frame;
        core::json::document held = core::json::object({{"speed", nullptr}, {"range", 2.0}});
        (void) frame_of(frame, [&](kit::property_section &section) {
            (void) registry.draw_object(type, held, false, section);
        });
        CHECK(count_text(number_texts(frame), "nan") == 1);
        CHECK(held.root()["speed"].is_null());
    }

    TEST_CASE("property_drawer_registry - a typed inf is never written: unbounded it changes nothing, bounded it is "
      "the bound") {
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::reflect::field_info bounded = float_field("bounded", core::reflect::field_kind::F32);
        bounded.attributes.min = 0.0;
        bounded.attributes.max = 10.0;
        core::json::document speed = core::json::document::from_value(core::json::object({{"v", 1.5}}).root()["v"]);
        core::json::document value = core::json::document::from_value(core::json::object({{"v", 2.5}}).root()["v"]);
        bool speedChanged = false;
        using core::reflect::field_kind;
        const section_body body = [&](kit::property_section &section) {
            speedChanged = draw_value(registry, section, "/speed", field_kind::F32, labelled("Speed"), speed) ||
              speedChanged;
            (void) draw_value(registry, section, "/bounded", field_kind::F32, labelled("Bounded", &bounded), value);
        };
        (void) frame_of(frame, body);
        type_into(frame, body, number_in(frame, "/speed"), "inf");
        CHECK(speed.root().as_f64() == doctest::Approx(1.5));
        CHECK_FALSE(speedChanged);
        // The field holds a typed value within its limits: an infinity is the maximum, a finite value.
        type_into(frame, body, number_in(frame, "/bounded"), "inf");
        CHECK(value.root().as_f64() == doctest::Approx(10.0));
    }

    /*-----------------------------------------------------------------------*/
    // Row marks (the inspector's pins and change dots, 04_editor.md 3.13; 04b 3.16.5)

    TEST_CASE("property_drawer_registry - the marks get the path and pointer of members, structs and elements") {
        core::reflect::type_info inner = {};
        inner.name = "test.band";
        inner.fields = {float_field("low", core::reflect::field_kind::F32)};
        core::reflect::field_info band = {};
        band.name = "band";
        band.kind = core::reflect::field_kind::STRUCT;
        band.structType = &inner;
        core::reflect::field_info stages = {};
        stages.name = "stages";
        stages.kind = core::reflect::field_kind::ARRAY;
        stages.elementKind = core::reflect::field_kind::STRUCT;
        stages.structType = &inner;
        core::reflect::field_info weights = {};
        weights.name = "weights";
        weights.kind = core::reflect::field_kind::ARRAY;
        weights.elementKind = core::reflect::field_kind::F32;
        core::reflect::field_info secret = float_field("secret", core::reflect::field_kind::F32);
        secret.attributes.hidden = true;
        core::reflect::type_info type = {};
        type.name = "test.mixer";
        type.fields = {float_field("volume", core::reflect::field_kind::F32), band, stages, weights, secret};
        core::json::document object = core::json::object({
          {"volume", 1.0f},
          {"band", core::json::object({{"low", 0.5f}})},
          {"stages", core::json::array({core::json::object({{"low", 1.0f}}), core::json::object({{"low", 2.0f}})})},
          {"weights", core::json::array({0.25f, 0.75f})},
          {"secret", 3.0f},
        });
        const std::string before = object.to_string();

        std::vector<std::string> events = {};
        property_marks marks = {};
        marks.marks = [&](const property_field &field) {
            const std::string_view name = field.field != nullptr ? std::string_view(field.field->name) : "-";
            events.push_back(std::format("{} {} {} {}", field.path, field.pointer, field.container, name));
            return property_field_marks{};
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame(math::vec2(800.0f, 1200.0f));
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            changed = registry.draw_object(type, object, false, section, {.basePath = "test.mixer", .marks = &marks}) ||
              changed;
        };
        (void) frame_of(frame, body);
        // Lists draw closed: open both, so their elements are walked too.
        click(frame, body, record(frame).find("/stages")->id);
        click(frame, body, record(frame).find("/weights")->id);
        events.clear();
        (void) frame_of(frame, body);
        CHECK_FALSE(changed);
        CHECK(object.to_string() == before);

        const std::vector<std::string> expected = {
            "test.mixer.volume /volume false volume",
            "test.mixer.band /band true band",
            "test.mixer.band.low /band/low false low",
            "test.mixer.stages /stages true stages",
            "test.mixer.stages[0] /stages/0 true stages",
            "test.mixer.stages[0].low /stages/0/low false low",
            "test.mixer.stages[1] /stages/1 true stages",
            "test.mixer.stages[1].low /stages/1/low false low",
            "test.mixer.weights /weights true weights",
            "test.mixer.weights[0] /weights/0 false weights",
            "test.mixer.weights[1] /weights/1 false weights",
        };
        // Every field once, in the order it is drawn; the hidden field is not there.
        CHECK(events == expected);
        // Each row and group is keyed by its pointer, labelled in sentence words or by its index.
        CHECK(record(frame).text_of(row_of(frame, "/stages/1/low")) == "Low");
        CHECK(record(frame).text_of(row_of(frame, "/weights/1")) == "[1]");
        const kit::record_item *list = record(frame).find("/weights");
        REQUIRE(list != nullptr);
        CHECK(record(frame).text_of(*list).find("2 items") != std::string_view::npos);
    }

    /*-----------------------------------------------------------------------*/
    // A module's drawer (kit_drawer_desc, 04b 3.16.9)

    TEST_CASE("property_drawer_registry - a module's drawer draws its type in one row, its changes written back") {
        editor_test::headless_editor editor = {};
        modules::module_manager &manager = *editor.context().modules();
        CONJURE_REQUIRE_OK(manager.load(editor_test::add_ui_plugin(editor)));
        editor_test::ui_plugin_probe &probe = editor_test::ui_plugin();
        // A track with a spline member and a list of splines: the plugin draws test::spline_settings.
        core::reflect::type_info spline = {};
        spline.name = std::string(editor_test::UI_PLUGIN_DRAWER_TYPE);
        spline.fields = {float_field("tension", core::reflect::field_kind::F32)};
        core::reflect::field_info path = {};
        path.name = "path";
        path.kind = core::reflect::field_kind::STRUCT;
        path.structType = &spline;
        core::reflect::field_info keys = {};
        keys.name = "keys";
        keys.kind = core::reflect::field_kind::ARRAY;
        keys.elementKind = core::reflect::field_kind::STRUCT;
        keys.structType = &spline;
        core::reflect::type_info track = {};
        track.name = "test.track";
        track.fields = {path, keys};
        const auto fresh = []() {
            return core::json::object({
              {"path", core::json::object({{"tension", 0.5}})},
              {"keys", core::json::array({core::json::object({{"tension", 0.25}})})},
            });
        };
        core::json::document object = fresh();

        property_drawer_registry registry = {};
        registry.set_module_drawers(&editor.context().module_consumer());
        CHECK(registry.module_drawers() == &editor.context().module_consumer());
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        bool changed = false;
        bool readOnly = false;
        const section_body body = [&](kit::property_section &section) {
            changed = registry.draw_object(track, object, readOnly, section, {.basePath = "test.track"}) || changed;
        };
        (void) frame_of(frame, body);
        // One row, keyed by the member's pointer and labelled as any row, whose values the plugin drew: no group and
        // no row of the struct's own fields.
        const kit::record_item &row = row_of(frame, "/path");
        CHECK(record(frame).text_of(row) == "Path");
        for (const kit::record_item &item : record(frame).items()) {
            CHECK_FALSE((item.kind == kit::widget_kind::PROPERTY_GROUP && record(frame).key_of(item) == "/path"));
            CHECK_FALSE((item.kind == kit::widget_kind::PROPERTY_ROW && record(frame).key_of(item) == "/path/tension"));
        }
        // The callback got the row and the value; the list is closed, so one call.
        CHECK(probe.drawerDraws == 1);
        CHECK(probe.drawerRow != nullptr);
        CHECK_FALSE(probe.drawerRowReadOnly);
        CHECK(drawn_value() == core::json::object({{"tension", 0.5}}));
        CHECK_FALSE(changed);
        CHECK(object == fresh());

        // Opened, the list's elements are rows the plugin draws too, labelled by their index.
        click(frame, body, record(frame).find("/keys")->id);
        probe.drawerDraws = 0;
        (void) frame_of(frame, body);
        CHECK(probe.drawerDraws == 2);
        CHECK(record(frame).text_of(row_of(frame, "/keys/0")) == "[0]");
        CHECK(drawn_value() == core::json::object({{"tension", 0.25}}));
        CHECK_FALSE(changed);

        // The plugin's changes are written back, the member's and the element's.
        probe.drawerEdits = true;
        (void) frame_of(frame, body);
        CHECK(changed);
        CHECK(object.root()["path"]["tension"].as_f64() == editor_test::UI_PLUGIN_DRAWER_TENSION);
        CHECK(object.root()["keys"][0]["tension"].as_f64() == editor_test::UI_PLUGIN_DRAWER_TENSION);

        // A read-only object: the plugin draws a READ_ONLY row and nothing it does is kept.
        object = fresh();
        changed = false;
        readOnly = true;
        (void) frame_of(frame, body);
        CHECK(probe.drawerRowReadOnly);
        CHECK_FALSE(changed);
        CHECK(object == fresh());
        probe.drawerEdits = false;
        readOnly = false;

        // Once the module unloads, the struct is a group of its fields again, and the callback is not called.
        CONJURE_REQUIRE_OK(manager.unload(editor_test::ui_plugin_id(editor)));
        probe.drawerDraws = 0;
        (void) frame_of(frame, body);
        CHECK(probe.drawerDraws == 0);
        CHECK(record(frame).find("/path") != nullptr);
        CHECK(record(frame).find("/path")->kind == kit::widget_kind::PROPERTY_GROUP);
        CHECK(record(frame).text_of(row_of(frame, "/path/tension")) == "Tension");
    }

    TEST_CASE("property_drawer_registry - without the module consumer a struct of a drawn type stays a group") {
        editor_test::headless_editor editor = {};
        CONJURE_REQUIRE_OK(editor.context().modules()->load(editor_test::add_ui_plugin(editor)));
        core::reflect::type_info spline = {};
        spline.name = std::string(editor_test::UI_PLUGIN_DRAWER_TYPE);
        spline.fields = {float_field("tension", core::reflect::field_kind::F32)};
        core::reflect::field_info path = {};
        path.name = "path";
        path.kind = core::reflect::field_kind::STRUCT;
        path.structType = &spline;
        core::reflect::type_info track = {};
        track.name = "test.track";
        track.fields = {path};
        core::json::document object = core::json::object({{"path", core::json::object({{"tension", 0.5}})}});
        const property_drawer_registry registry = {};
        CHECK(registry.module_drawers() == nullptr);
        kit_test::kit_test_frame frame;
        (void) frame_of(frame, [&](kit::property_section &section) {
            (void) registry.draw_object(track, object, false, section);
        });
        CHECK(editor_test::ui_plugin().drawerDraws == 0);
        REQUIRE(record(frame).find("/path") != nullptr);
        CHECK(record(frame).find("/path")->kind == kit::widget_kind::PROPERTY_GROUP);
        CHECK(record(frame).text_of(row_of(frame, "/path/tension")) == "Tension");
    }

    TEST_CASE("property_drawer_registry - the marks of draw_json get every member below the base, not the base") {
        core::json::document value = core::json::object({
          {"scripts", core::json::array({core::json::object({
            {"class", "Game.Mover"},
            {"fields", core::json::object({
              {"speed", 1.5},
              {"dir", core::json::array({1.0, 2.0})},
              {"a/b~c", true},
            })},
          })})},
        });
        const std::string before = value.to_string();
        std::vector<std::string> events = {};
        property_marks marks = {};
        marks.marks = [&](const property_field &field) {
            CHECK(field.field == nullptr);
            events.push_back(std::format("{} {} {}", field.path, field.pointer, field.container));
            return property_field_marks{};
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        bool changed = false;
        (void) frame_of(frame, [&](kit::property_section &section) {
            const property_walk walk = {.basePath = "conjure.scripting.script_component", .marks = &marks};
            changed = registry.draw_json("script", value, false, section, walk);
        });
        CHECK_FALSE(changed);
        CHECK(value.to_string() == before);
        const std::vector<std::string> expected = {
            "conjure.scripting.script_component.scripts /scripts true",
            "conjure.scripting.script_component.scripts[0] /scripts/0 true",
            "conjure.scripting.script_component.scripts[0].class /scripts/0/class false",
            "conjure.scripting.script_component.scripts[0].fields /scripts/0/fields true",
            "conjure.scripting.script_component.scripts[0].fields.speed /scripts/0/fields/speed false",
            // Two numbers draw as one vector field: a leaf.
            "conjure.scripting.script_component.scripts[0].fields.dir /scripts/0/fields/dir false",
            // RFC 6901 escapes a slash and a tilde inside a key.
            "conjure.scripting.script_component.scripts[0].fields.a/b~c /scripts/0/fields/a~1b~0c false",
        };
        CHECK(events == expected);
    }

    TEST_CASE("property_drawer_registry - a field's marks show on its row alone, and its pin reports its path") {
        core::reflect::type_info type = {};
        type.name = "test.pair";
        type.fields = {
            float_field("first", core::reflect::field_kind::F32),
            float_field("second", core::reflect::field_kind::F32),
        };
        core::json::document object = core::json::object({{"first", 1.0f}, {"second", 2.0f}});
        std::vector<std::string> pressed = {};
        bool firstPinned = true;
        property_marks marks = {};
        marks.marks = [&](const property_field &field) {
            property_field_marks out = {};
            out.marks.pinnable = true;
            if (field.path == "test.pair.first") {
                out.marks.persisted = firstPinned;
                out.marks.changedByPlay = true;
                out.marks.pin = firstPinned ? kit::pin_state::PINNED : kit::pin_state::OFF;
                out.pinLabel = "Pinned first";
            }
            return out;
        };
        marks.pinPressed = [&](const property_field &field) {
            pressed.emplace_back(field.path);
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section, {.basePath = "test.pair", .marks = &marks});
        };
        (void) frame_of(frame, body);
        const kit::record_item &first = row_of(frame, "/first");
        const kit::record_item &second = row_of(frame, "/second");
        // The persisted mark: the first's field in persist, the second's in its own edge.
        const kit::record_item *firstField = inside(frame, kit::widget_kind::NUMBER_FIELD, first.bounds);
        const kit::record_item *secondField = inside(frame, kit::widget_kind::NUMBER_FIELD, second.bounds);
        REQUIRE(firstField != nullptr);
        REQUIRE(secondField != nullptr);
        CHECK(firstField->line == kit::colour_token::PERSIST);
        CHECK(secondField->line != kit::colour_token::PERSIST);
        // editor UX round 2, item 14: the status column shows the pinned first's pin in place of its change dot; the
        // second, unchanged and unpinned, shows neither.
        CHECK(inside(frame, kit::widget_kind::DOT, first.bounds) == nullptr);
        CHECK(inside(frame, kit::widget_kind::DOT, second.bounds) == nullptr);
        // editor UX round 2, item 14: the status pin shows on the pinned row alone, named by its label; it reports its
        // field's path when pressed, and an Alt + left click on the unpinned row reports that row's.
        const kit::record_item *firstPin = inside(frame, kit::widget_kind::PIN_TOGGLE, first.bounds);
        const kit::record_item *secondPin = inside(frame, kit::widget_kind::PIN_TOGGLE, second.bounds);
        REQUIRE(firstPin != nullptr);
        CHECK(secondPin == nullptr);
        CHECK(record(frame).text_of(*firstPin) == "Pinned first");
        click(frame, body, firstPin->id);
        CHECK(pressed == std::vector<std::string>{"test.pair.first"});
        pressed.clear();
        alt_click(frame, body, math::vec2(second.bounds.min.x + 30.0f, second.bounds.min.y + 11.0f));
        CHECK(pressed == std::vector<std::string>{"test.pair.second"});
        // Unpinned, the first shows its change dot, the second none.
        firstPinned = false;
        (void) frame_of(frame, body);
        CHECK(inside(frame, kit::widget_kind::DOT, row_of(frame, "/first").bounds) != nullptr);
        CHECK(inside(frame, kit::widget_kind::DOT, row_of(frame, "/second").bounds) == nullptr);
        // Without marks, rows carry none.
        (void) frame_of(frame, [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section, {.basePath = "test.pair"});
        });
        CHECK(items_of(frame, kit::widget_kind::PIN_TOGGLE).empty());
        CHECK(items_of(frame, kit::widget_kind::DOT).empty());
    }

    TEST_CASE("property_drawer_registry - an asset reference shows its name at rest and its guid while edited") {
        // editor UX round 2, item 13: outside Advanced the inspector names assets; the stored guid is what an edit
        // starts from and what it writes.
        const std::string guid = "0f8fad5b-d9cb-469f-a165-70867728950e";
        const std::string other = "7c9e6679-7425-40de-944b-e07fc1f90ae7";
        core::json::document value = text_value(guid);
        const asset_name_fn names = [&](std::string_view reference) -> std::optional<std::string> {
            if (reference == guid) {
                return std::string("crate.png");
            }
            return std::nullopt;
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        bool named = true;
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            property_draw_context context = labelled("Texture");
            context.assetName = named ? &names : nullptr;
            changed = draw_value(registry, section, "/texture", core::reflect::field_kind::ASSET_REF, context, value) ||
              changed;
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const auto slot_text = [&]() {
            const kit::rect &row = row_of(frame, "/texture").bounds;
            const kit::record_item *field = inside(frame, kit::widget_kind::TEXT_FIELD, row);
            REQUIRE(field != nullptr);
            return std::string(record(frame).text_of(*field));
        };
        const auto slot_id = [&]() {
            const kit::rect &row = row_of(frame, "/texture").bounds;
            const kit::record_item *field = inside(frame, kit::widget_kind::TEXT_FIELD, row);
            REQUIRE(field != nullptr);
            return field->id;
        };
        // At rest: the asset's name, the value still its guid.
        CHECK(slot_text().find("crate.png") != std::string::npos);
        CHECK(slot_text().find(guid) == std::string::npos);
        CHECK(value.root().as_string() == guid);
        // Edited: a click on the slot starts the edit from the guid, and the typed guid is written.
        const auto slot_centre = [&]() {
            const kit::rect &row = row_of(frame, "/texture").bounds;
            const kit::record_item *field = inside(frame, kit::widget_kind::TEXT_FIELD, row);
            REQUIRE(field != nullptr);
            return (field->bounds.min + field->bounds.max) * 0.5f;
        };
        const math::vec2 centre = slot_centre();
        frame.set_mouse(centre, false);
        (void) frame_of(frame, body);
        frame.set_mouse(centre, true);
        (void) frame_of(frame, body);
        frame.set_mouse(centre, false);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        CHECK(ImGui::GetCurrentContext()->ActiveId == slot_id());
        const ImGuiInputTextState *state = ImGui::GetInputTextState(slot_id());
        REQUIRE(state != nullptr);
        CHECK(std::string(state->TextA.Data, static_cast<usize>(state->TextLen)) == guid);
        kit_test::key(ImGuiMod_Ctrl, true);
        kit_test::key(ImGuiKey_A, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_A, false);
        kit_test::key(ImGuiMod_Ctrl, false);
        kit_test::type_text(other.c_str());
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        (void) frame_of(frame, body);
        CHECK(changed);
        CHECK(value.root().as_string() == other);
        // A guid the namer does not know shows as itself; without a namer (Advanced) every guid does.
        (void) frame_of(frame, body);
        CHECK(slot_text().find(other) != std::string::npos);
        value = text_value(guid);
        named = false;
        (void) frame_of(frame, body);
        CHECK(slot_text().find(guid) != std::string::npos);
    }

    TEST_CASE("property_drawer_registry - #417 a dropped asset becomes the value only where the field takes its type") {
        constexpr std::string_view SOUND = "0f8fad5b-d9cb-469f-a165-70867728950e";
        constexpr std::string_view MODEL = "7c9e6679-7425-40de-944b-e07fc1f90ae7";
        constexpr std::string_view NOTES = "5a1c6f52-3a4e-4d0c-9c0b-3f4a5b6c7d8e";
        constexpr std::string_view SHAPE = "16fd2706-8baf-433b-82eb-8c7fada847da";
        constexpr std::string_view SKY = "6fa459ea-ee8a-4ca4-894e-db77e160355e";
        const asset_kind_fn kinds = [&](std::string_view reference) {
            if (reference == SHAPE) {
                return asset_kind{"conjure.physics.collision_mesh", "tile.model"};
            }
            if (reference == SKY) {
                return asset_kind{"conjure.renderer.environment", "tile.image"};
            }
            if (reference == SOUND) {
                return asset_kind{"conjure.audio.clip", "tile.sound"};
            }
            if (reference == MODEL) {
                return asset_kind{"conjure.renderer.model", "tile.model"};
            }
            return asset_kind{"", "tile.file"};
        };
        struct drop_case {
            std::string_view field = {};
            std::string_view type = {};
            std::string_view dragged = {};
            std::string_view refusal = {};      // empty: taken
        };
        constexpr std::array<drop_case, 11> CASES = {{
            {"Clip", "conjure.audio.clip", SOUND, ""},
            {"Clip", "conjure.audio.clip", MODEL, "Clip takes a sound file"},
            {"Clip", "conjure.audio.clip", NOTES, "Clip takes a sound file"},
            {"Texture", "conjure.renderer.texture", SOUND, "Texture takes an image file"},
            {"Mesh", "conjure.renderer.mesh", MODEL, "Mesh takes one mesh, not a whole model"},
            {"Mesh", "conjure.renderer.mesh", SHAPE, "Mesh takes one mesh, not a collision mesh"},
            {"Texture", "conjure.renderer.texture", SKY, "Texture takes a picture, not an environment image"},
            {"Mesh", "conjure.renderer.mesh", SOUND, "Mesh takes one mesh"},
            {"Mesh", "conjure.physics.collision_mesh", MODEL, "Mesh takes a collision mesh"},
            {"Level", "test.board_layout", SOUND, "Level takes assets of the type Board layout"},
            {"Anything", "", SOUND, ""},
        }};
        property_drawer_registry registry = {};
        for (const drop_case &tried : CASES) {
            CAPTURE(tried.field);
            CAPTURE(tried.type);
            CAPTURE(tried.dragged);
            core::json::document value = text_value("");
            bool readOnly = false;
            bool carrying = false;
            usize changes = 0;
            kit_test::kit_test_frame frame;
            const section_body body = [&](kit::property_section &section) {
                if (carrying) {
                    kit_test::carry_tile(tried.dragged);
                }
                property_draw_context context = labelled("[0]");
                context.listLabel = std::string(tried.field);           // the reason names the list, not the element
                context.assetKind = &kinds;
                context.assetType = tried.type;
                context.readOnly = readOnly;
                const bool changed = draw_value(registry, section, "/asset", field_kind::ASSET_REF, context, value);
                changes += changed ? 1 : 0;
            };
            (void) frame_of(frame, body);
            (void) frame_of(frame, body);
            const kit::record_item *slot = inside(frame, kit::widget_kind::ASSET_SLOT, row_of(frame, "/asset").bounds);
            REQUIRE(slot != nullptr);
            const math::vec2 centre = slot->bounds.centre();
            const auto drop = [&] {
                frame.set_mouse(centre, true);
                carrying = true;
                (void) frame_of(frame, body);
                (void) frame_of(frame, body);
                const std::string said = std::string(frame.kit().drag_refusal());
                carrying = false;
                frame.set_mouse(centre, false);
                (void) frame_of(frame, body);
                (void) frame_of(frame, body);
                return said;
            };
            // A read-only row takes nothing and gives no reason.
            readOnly = true;
            CHECK(drop().empty());
            CHECK(changes == 0);
            readOnly = false;
            CHECK(drop() == tried.refusal);
            CHECK(changes == (tried.refusal.empty() ? 1 : 0));
            CHECK(value.root().as_string() == (tried.refusal.empty() ? tried.dragged : std::string_view()));
        }
    }

    TEST_CASE("property_drawer_registry - #431 a model dropped on a mesh slot gives its mesh, several open a list at "
      "the pointer, none is refused") {
        constexpr std::string_view MODEL = "7c9e6679-7425-40de-944b-e07fc1f90ae7";
        constexpr std::string_view OLD_MESH = "0f8fad5b-d9cb-469f-a165-70867728950e";
        const asset_part body = {"16fd2706-8baf-433b-82eb-8c7fada847da", "Body"};
        const asset_part wheel = {"6fa459ea-ee8a-4ca4-894e-db77e160355e", "Wheel"};
        const asset_kind_fn kinds = [&](std::string_view reference) {
            return asset_kind{reference == MODEL ? "conjure.renderer.model" : "conjure.renderer.mesh", "tile.model"};
        };
        std::vector<asset_part> meshes = {};
        asset_part_source source = {};
        source.find = [&](std::string_view holder, std::string_view type) -> std::span<const asset_part> {
            CHECK(holder == MODEL);
            CHECK(type == "conjure.renderer.mesh");
            return meshes;
        };
        property_drawer_registry registry = {};
        core::json::document value = text_value(OLD_MESH);
        std::string_view wanted = "conjure.renderer.mesh";
        bool carrying = false;
        usize changes = 0;
        kit_test::kit_test_frame frame;
        const section_body draws = [&](kit::property_section &section) {
            if (carrying) {
                kit_test::carry_tile(MODEL);
            }
            property_draw_context context = labelled("Mesh");
            context.assetKind = &kinds;
            context.assetParts = &source;
            context.assetType = wanted;
            changes += draw_value(registry, section, "/mesh", field_kind::ASSET_REF, context, value) ? 1u : 0u;
        };
        (void) frame_of(frame, draws);
        (void) frame_of(frame, draws);
        const kit::record_item *slot = inside(frame, kit::widget_kind::ASSET_SLOT, row_of(frame, "/mesh").bounds);
        REQUIRE(slot != nullptr);
        const math::vec2 at = slot->bounds.centre();
        const auto drop = [&] {
            frame.set_mouse(at, true);
            carrying = true;
            (void) frame_of(frame, draws);
            (void) frame_of(frame, draws);
            const std::string said = std::string(frame.kit().drag_refusal());
            carrying = false;
            frame.set_mouse(at, false);
            (void) frame_of(frame, draws);
            (void) frame_of(frame, draws);
            (void) frame_of(frame, draws);
            return said;
        };
        const auto rows = [&] {
            std::vector<kit::record_item> listed = {};
            for (const kit::record_item &item : record(frame).items()) {
                if (item.kind == kit::widget_kind::LIST_ROW) {
                    listed.push_back(item);
                }
            }
            return listed;
        };
        // None: refused with the reason.
        CHECK(drop() == "No mesh was found in this model");
        CHECK(changes == 0);
        CHECK(rows().empty());
        // One: it is the value, the slot's old one replaced in one edit; dropped again it is no edit.
        meshes = {body};
        CHECK(drop().empty());
        CHECK(changes == 1);
        CHECK(value.root().as_string() == body.guid);
        CHECK(rows().empty());
        (void) drop();
        CHECK(changes == 1);
        // Several: a list of their names at the pointer, and nothing changed until one is chosen.
        meshes = {body, wheel};
        value = text_value(OLD_MESH);
        CHECK(drop().empty());
        REQUIRE(rows().size() == 2);
        CHECK(record(frame).text_of(rows()[0]) == "Body");
        CHECK(record(frame).text_of(rows()[1]) == "Wheel");
        CHECK(std::abs(rows()[0].bounds.min.x - at.x) < 16.0f);
        CHECK(std::abs(rows()[0].bounds.min.y - at.y) < 16.0f);
        CHECK(changes == 1);
        CHECK(value.root().as_string() == OLD_MESH);
        // Escape leaves the slot as it was.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;       // Escape closes a popup only with it
        kit_test::key(ImGuiKey_Escape, true);
        (void) frame_of(frame, draws);
        kit_test::key(ImGuiKey_Escape, false);
        (void) frame_of(frame, draws);
        (void) frame_of(frame, draws);
        CHECK(rows().empty());
        CHECK(changes == 1);
        CHECK(value.root().as_string() == OLD_MESH);
        // A click on the second is one edit to it.
        (void) drop();
        REQUIRE(rows().size() == 2);
        const math::vec2 second = rows()[1].bounds.centre();
        frame.set_mouse(second, false);
        (void) frame_of(frame, draws);
        frame.set_mouse(second, true);
        (void) frame_of(frame, draws);
        frame.set_mouse(second, false);
        (void) frame_of(frame, draws);
        (void) frame_of(frame, draws);
        CHECK(rows().empty());
        CHECK(changes == 2);
        CHECK(value.root().as_string() == wheel.guid);
        // Only a mesh slot takes a model apart.
        wanted = "conjure.physics.collision_mesh";
        CHECK(drop() == "Mesh takes a collision mesh");
        CHECK(changes == 2);
    }

    TEST_CASE("property_drawer_registry - a named asset slot reached by Tab starts its edit from the guid on Enter or "
      "Space, and Space typed in another field leaves it showing the name") {
        // editor UX round 2, item 13: the slot shows the asset's name as its display and edits the guid; a key the
        // slot does not take never shows the guid, and a Tab only moves the keyboard to it.
        const std::string guid = "0f8fad5b-d9cb-469f-a165-70867728950e";
        core::json::document title = text_value("Crate");
        core::json::document value = text_value(guid);
        const asset_name_fn names = [&](std::string_view reference) -> std::optional<std::string> {
            if (reference == guid) {
                return std::string("crate.png");
            }
            return std::nullopt;
        };
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        // The keyboard navigates, as in the editor.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const section_body body = [&](kit::property_section &section) {
            (void) draw_value(registry, section, "/title", field_kind::STRING, labelled("Title"), title);
            property_draw_context context = labelled("Texture");
            context.assetName = &names;
            (void) draw_value(registry, section, "/texture", field_kind::ASSET_REF, context, value);
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const auto field_of = [&](std::string_view key) {
            const kit::record_item *field = inside(frame, kit::widget_kind::TEXT_FIELD, row_of(frame, key).bounds);
            REQUIRE(field != nullptr);
            return *field;
        };
        const auto slot_shows_name = [&]() {
            const std::string shown = std::string(record(frame).text_of(field_of("/texture")));
            return shown.find("crate.png") != std::string::npos && shown.find(guid) == std::string::npos;
        };
        REQUIRE(slot_shows_name());
        // The title's edit, started by a click.
        const kit::record_item titleField = field_of("/title");
        const math::vec2 centre = (titleField.bounds.min + titleField.bounds.max) * 0.5f;
        frame.set_mouse(centre, false);
        (void) frame_of(frame, body);
        frame.set_mouse(centre, true);
        (void) frame_of(frame, body);
        frame.set_mouse(centre, false);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        REQUIRE(ImGui::GetCurrentContext()->ActiveId == titleField.id);
        // Spaces typed into it: the slot shows the asset's name in every frame.
        for (usize press = 0; press < 3; ++press) {
            CAPTURE(press);
            kit_test::key(ImGuiKey_Space, true);
            kit_test::type_text(" ");
            (void) frame_of(frame, body);
            CHECK(slot_shows_name());
            kit_test::key(ImGuiKey_Space, false);
            (void) frame_of(frame, body);
            CHECK(slot_shows_name());
        }
        // Tab: the title's edit ends and the keyboard moves to the slot, which starts no edit and keeps showing the
        // name.
        kit_test::key(ImGuiKey_Tab, true);
        (void) frame_of(frame, body);
        CHECK(slot_shows_name());
        kit_test::key(ImGuiKey_Tab, false);
        (void) frame_of(frame, body);
        CHECK(slot_shows_name());
        (void) frame_of(frame, body);
        CHECK(slot_shows_name());
        const u32 slotId = field_of("/texture").id;
        REQUIRE(ImGui::GetCurrentContext()->NavId == slotId);
        CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
        // Enter on the focused slot starts its edit, from the guid.
        kit_test::key(ImGuiKey_Enter, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Enter, false);
        (void) frame_of(frame, body);
        REQUIRE(ImGui::GetCurrentContext()->ActiveId == slotId);
        const ImGuiInputTextState *state = ImGui::GetInputTextState(slotId);
        REQUIRE(state != nullptr);
        CHECK(std::string(state->TextA.Data, static_cast<usize>(state->TextLen)) == guid);
        // Escape ends it unchanged: the name again, the value still the guid.
        kit_test::key(ImGuiKey_Escape, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Escape, false);
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
        CHECK(slot_shows_name());
        CHECK(value.root().as_string() == guid);
        // Space on the slot, which keeps the navigation focus, starts its edit from the guid again.
        kit_test::key(ImGuiKey_Space, true);
        (void) frame_of(frame, body);
        kit_test::key(ImGuiKey_Space, false);
        (void) frame_of(frame, body);
        REQUIRE(ImGui::GetCurrentContext()->ActiveId == slotId);
        state = ImGui::GetInputTextState(slotId);
        REQUIRE(state != nullptr);
        CHECK(std::string(state->TextA.Data, static_cast<usize>(state->TextLen)) == guid);
    }

    TEST_CASE("property_drawer_registry - Alt+click on a channel of a colour drawn as numbers reports it, on a swatch "
      "the whole colour") {
        // editor UX round 2, item 14e: a colour with a NaN channel has no swatch; it is a vector field with channel
        // tags, so its channels pin one by one, as a plain vector's components do.
        core::reflect::field_info tint = float_field("tint", field_kind::VEC3);
        core::json::document numbers = core::json::array({0.5f, nullptr, 0.25f});
        core::json::document swatch = core::json::array({0.5f, 0.75f, 0.25f});
        std::vector<std::pair<std::string, std::optional<u8>>> pressed = {};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        property_field_marks marks = {};
        marks.marks.pinnable = true;
        const section_body body = [&](kit::property_section &section) {
            property_draw_context context = labelled("Tint");
            context.field = &tint;
            const property_row_reply first =
              registry.draw_row(section, "/numbers", field_kind::VEC3, context, numbers, marks);
            if (first.pinPressed) {
                pressed.emplace_back("numbers", first.pinComponent);
            }
            const property_row_reply second =
              registry.draw_row(section, "/swatch", field_kind::VEC3, context, swatch, marks);
            if (second.pinPressed) {
                pressed.emplace_back("swatch", second.pinComponent);
            }
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const kit::rect &numbersRow = row_of(frame, "/numbers").bounds;
        const kit::record_item *green = inside(frame, kit::widget_kind::NUMBER_FIELD, numbersRow, 1);
        REQUIRE(green != nullptr);
        alt_click(frame, body, (green->bounds.min + green->bounds.max) * 0.5f);
        REQUIRE(pressed.size() == 1);
        CHECK(pressed[0].first == "numbers");
        CHECK(pressed[0].second == std::optional<u8>(u8{1}));
        // Kept alone, that channel shows the persisted mark on its own field.
        marks.persistedComponents = 0b010;
        (void) frame_of(frame, body);
        for (const u8 k : {u8{0}, u8{1}, u8{2}}) {
            CAPTURE(k);
            const kit::record_item *field =
              inside(frame, kit::widget_kind::NUMBER_FIELD, row_of(frame, "/numbers").bounds, k);
            REQUIRE(field != nullptr);
            CHECK((field->line == kit::colour_token::PERSIST) == (k == 1));
        }
        marks.persistedComponents = 0;
        // A finite colour is a swatch: it pins whole.
        const kit::rect &swatchRow = row_of(frame, "/swatch").bounds;
        const kit::record_item *chip = inside(frame, kit::widget_kind::COLOUR_SWATCH, swatchRow);
        REQUIRE(chip != nullptr);
        pressed.clear();
        alt_click(frame, body, (chip->bounds.min + chip->bounds.max) * 0.5f);
        REQUIRE(pressed.size() == 1);
        CHECK(pressed[0].first == "swatch");
        CHECK_FALSE(pressed[0].second.has_value());
    }

    TEST_CASE("property_drawer_registry - Alt+click on component k of a VEC3 reports k, on a rotation the whole "
      "property") {
        // editor UX round 2, item 14e: a component of a plain vector pins alone; a rotation (shown as angles) is one.
        core::json::document vector = core::json::array({1.0f, 2.0f, 3.0f});
        core::json::document rotation = core::json::array({0.0f, 0.0f, 0.0f, 1.0f});
        std::vector<std::pair<std::string, std::optional<u8>>> pressed = {};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        property_field_marks marks = {};
        marks.marks.pinnable = true;
        const section_body body = [&](kit::property_section &section) {
            const property_row_reply offset =
              registry.draw_row(section, "/offset", core::reflect::field_kind::VEC3, labelled("Offset"), vector, marks);
            if (offset.pinPressed) {
                pressed.emplace_back("offset", offset.pinComponent);
            }
            const property_row_reply turn = registry.draw_row(
              section, "/rotation", core::reflect::field_kind::QUAT, labelled("Rotation"), rotation, marks
            );
            if (turn.pinPressed) {
                pressed.emplace_back("rotation", turn.pinComponent);
            }
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const std::string before = vector.to_string();
        for (const u8 k : {u8{0}, u8{1}, u8{2}}) {
            CAPTURE(k);
            const kit::rect &row = row_of(frame, "/offset").bounds;
            const kit::record_item *field = inside(frame, kit::widget_kind::NUMBER_FIELD, row, k);
            REQUIRE(field != nullptr);
            pressed.clear();
            alt_click(frame, body, (field->bounds.min + field->bounds.max) * 0.5f);
            REQUIRE(pressed.size() == 1);
            CHECK(pressed[0].first == "offset");
            CHECK(pressed[0].second == std::optional<u8>(k));
        }
        // The label pins the whole vector; nothing was edited by the clicks.
        pressed.clear();
        const kit::record_item &offsetRow = row_of(frame, "/offset");
        alt_click(frame, body, math::vec2(offsetRow.bounds.min.x + 20.0f, offsetRow.bounds.min.y + 11.0f));
        REQUIRE(pressed.size() == 1);
        CHECK_FALSE(pressed[0].second.has_value());
        CHECK(vector.to_string() == before);
        // A rotation's angle field pins the whole rotation.
        const kit::rect &rotationRow = row_of(frame, "/rotation").bounds;
        const kit::record_item *angle = inside(frame, kit::widget_kind::NUMBER_FIELD, rotationRow, 1);
        REQUIRE(angle != nullptr);
        pressed.clear();
        alt_click(frame, body, (angle->bounds.min + angle->bounds.max) * 0.5f);
        REQUIRE(pressed.size() == 1);
        CHECK(pressed[0].first == "rotation");
        CHECK_FALSE(pressed[0].second.has_value());
        // A component kept alone shows persisted on that field only.
        marks.persistedComponents = 0b010;
        (void) frame_of(frame, body);
        for (const u8 k : {u8{0}, u8{1}, u8{2}}) {
            CAPTURE(k);
            const kit::rect &row = row_of(frame, "/offset").bounds;
            const kit::record_item *field = inside(frame, kit::widget_kind::NUMBER_FIELD, row, k);
            REQUIRE(field != nullptr);
            CHECK((field->line == kit::colour_token::PERSIST) == (k == 1));
        }
    }

    TEST_CASE("property_drawer_registry - a read-only row's fields take READ_ONLY, its hint the field's tooltip") {
        core::reflect::field_info locked = float_field("locked", core::reflect::field_kind::F32);
        locked.attributes.readOnly = true;
        locked.attributes.tooltip = "Set by the engine";
        core::reflect::type_info type = {};
        type.name = "test.locked";
        type.fields = {locked};
        core::json::document object = core::json::object({{"locked", 1.0f}});
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            changed = registry.draw_object(type, object, false, section) || changed;
        };
        (void) frame_of(frame, body);
        const kit::record_item *field = inside(frame, kit::widget_kind::NUMBER_FIELD, row_of(frame, "/locked").bounds);
        REQUIRE(field != nullptr);
        // A read-only field has no sunken well and never changes its value.
        CHECK(field->fill == kit::colour_token::CLEAR);
        type_into(frame, body, field->id, "5");
        CHECK(object.root()["locked"].as_f32() == doctest::Approx(1.0f));
        CHECK_FALSE(changed);
        // The hint shows over the row.
        const kit::record_item &row = row_of(frame, "/locked");
        const math::vec2 over = row.bounds.min + math::vec2(30.0f, row.bounds.height() * 0.5f);
        frame.set_mouse(over, false);
        for (int index = 0; index < 60; ++index) {
            (void) frame_of(frame, body);
        }
        bool hinted = false;
        for (const kit::record_item &item : record(frame).items()) {
            hinted = hinted || record(frame).text_of(item) == "Set by the engine";
        }
        CHECK(hinted);
    }

    TEST_CASE("property_drawer_registry - every kind in its rows: zero canary and zero stock items, "
      "every built-in theme [kit_conformance]") {
        core::reflect::enum_info space = {};
        space.name = "test.space";
        space.values = {{"WORLD", 0}, {"SCREEN", 1}};
        core::reflect::enum_info flags = {};
        flags.name = "test.flags";
        flags.isFlags = true;
        flags.values = {{"NONE", 0}, {"A", 1}, {"B", 2}};
        using core::reflect::field_kind;
        std::vector<core::reflect::field_info> fields = {};
        const auto add = [&](const char *name, field_kind kind, const core::reflect::enum_info *info = nullptr) {
            core::reflect::field_info field = float_field(name, kind);
            field.enumType = info;
            fields.push_back(field);
        };
        add("flag", field_kind::BOOL);
        add("count", field_kind::I32);
        add("big", field_kind::U64);
        add("speed", field_kind::F32);
        add("range", field_kind::F64);
        add("title", field_kind::STRING);
        add("id", field_kind::UUID);
        add("size", field_kind::VEC2);
        add("offset", field_kind::VEC3);
        add("colour", field_kind::VEC4);
        add("rotation", field_kind::QUAT);
        add("matrix", field_kind::MAT4);
        add("pose", field_kind::TRANSFORM);
        add("space", field_kind::ENUM, &space);
        add("mask", field_kind::ENUM, &flags);
        add("target", field_kind::ENTITY);
        add("texture", field_kind::ASSET_REF);
        core::reflect::type_info type = {};
        type.name = "test.everything";
        type.fields = fields;
        property_drawer_registry registry = {};
        for (const std::string_view theme : kit_test::builtin_theme_names()) {
            CAPTURE(theme);
            kit_test::kit_test_frame frame(math::vec2(800.0f, 1600.0f));
            frame.kit().apply_theme(kit_test::builtin(theme), 1.0f);
            kit_test::kit_probe_scope probe;
            core::json::document object = core::json::document::object();
            (void) frame_of(frame, [&](kit::property_section &section) {
                (void) registry.draw_object(type, object, false, section);
            });
            probe.reset();
            (void) frame_of(frame, [&](kit::property_section &section) {
                (void) registry.draw_object(type, object, false, section);
            });
            CHECK(probe.stock_items() == 0);
            CHECK(probe.kit_items() > 0);
            CHECK(frame.last_canary().vertices == 0);
            CHECK(kit_test::canary_vertices() == 0);
        }
    }

    TEST_CASE("property_drawer_registry - the angle of a new camera reads 60 degrees") {
        const core::reflect::type_info camera = core::reflect::describe_struct<renderer::camera>();
        const core::reflect::field_info *fov = camera.find_field("verticalFovRadians");
        REQUIRE(fov != nullptr);
        core::reflect::type_info type = {};
        type.name = "test.new_camera";
        type.fields = {*fov};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object(
          {{"verticalFovRadians", renderer::camera().verticalFovRadians}}
        );
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section);
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        CHECK(number_texts(frame) == std::vector<std::string>{angle_text("60")});
    }

    TEST_CASE("regression - code sweep F628 property_drawer_registry shows a radian angle in degrees and writes what "
      "is typed back in radians") {
        // The camera's own field description: tagged RADIANS, with its limits (0.01, 3.1) authored in radians.
        const core::reflect::type_info camera = core::reflect::describe_struct<renderer::camera>();
        const core::reflect::field_info *fov = camera.find_field("verticalFovRadians");
        REQUIRE(fov != nullptr);
        core::reflect::type_info type = {};
        type.name = "test.fov";
        type.fields = {*fov};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({{"verticalFovRadians", std::numbers::pi / 3.0}});
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section);
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        CHECK(number_texts(frame) == std::vector<std::string>{angle_text("60")});
        type_into(frame, body, number_in(frame, "/verticalFovRadians"), "90");
        CHECK(object.root()["verticalFovRadians"].as_f64() == doctest::Approx(std::numbers::pi / 2.0).epsilon(1.0e-6));
        // The limits apply in radians whatever the unit typed in: 200 degrees is past 3.1 radians, 0 below 0.01.
        type_into(frame, body, number_in(frame, "/verticalFovRadians"), "200");
        CHECK(object.root()["verticalFovRadians"].as_f64() == doctest::Approx(3.1));
        type_into(frame, body, number_in(frame, "/verticalFovRadians"), "0");
        CHECK(object.root()["verticalFovRadians"].as_f64() == doctest::Approx(0.01));
    }

    TEST_CASE("property_drawer_registry - a weld hides drives and only the distance spring needs damping") {
        core::reflect::type_info type = {};
        type.name = "conjure.physics.joint";
        type.fields = {
            float_field("minimumLength", field_kind::F32),
            float_field("frequency", field_kind::F32),
            float_field("maxForce", field_kind::F32),
        };
        auto data = core::json::object({
          {"kind", "FIXED"}, {"drive", "SPRING"}, {"spring", false},
          {"frequency", 2.0}, {"minimumLength", 1.0}, {"maximumLength", 1.0}, {"maxForce", 5.0},
        });
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const section_body draw = [&](kit::property_section &section) {
            CHECK_FALSE(registry.draw_object(type, data, false, section));
        };
        (void) frame_of(frame, draw);
        CHECK(number_texts(frame).empty());
        data.set("kind", "DISTANCE");
        (void) frame_of(frame, draw);
        CHECK(number_texts(frame).size() == 1);
        data.set("spring", true);
        (void) frame_of(frame, draw);
        CHECK(number_texts(frame).size() == 2);
    }

    TEST_CASE("property_drawer_registry - speed and travel rows use only the selected joint kind") {
        core::reflect::type_info type = {};
        type.name = "conjure.physics.joint";
        type.fields = {
            angle_field("angularSpeed", field_kind::F32, field_unit::RADIANS),
            float_field("speed", field_kind::F32),
            float_field("maximumTravel", field_kind::F32),
        };
        auto data = core::json::object({
          {"kind", "HINGE"}, {"drive", "SPEED"}, {"limits", true},
          {"speed", 3.0}, {"angularSpeed", 1.0}, {"maximumTravel", 7.0},
        });
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const section_body draw = [&](kit::property_section &section) {
            CHECK_FALSE(registry.draw_object(type, data, false, section));
        };
        (void) frame_of(frame, draw);
        CHECK(number_texts(frame).size() == 1);
        data.set("kind", "SLIDER");
        (void) frame_of(frame, draw);
        CHECK(number_texts(frame).size() == 2);
        data.set("drive", "OFF");
        data.set("limits", false);
        (void) frame_of(frame, draw);
        CHECK(number_texts(frame).empty());
    }

    TEST_CASE("property_drawer_registry - joint rows follow the drive and limits without editing hidden values") {
        core::reflect::type_info type = {};
        type.name = "conjure.physics.joint";
        type.fields = {
            angle_field("minimumAngle", field_kind::F32, field_unit::RADIANS),
            float_field("frequency", field_kind::F32),
            float_field("maxForce", field_kind::F32),
        };
        auto data = core::json::object({
          {"drive", "OFF"}, {"limits", false}, {"minimumAngle", -1.0}, {"frequency", 2.0}, {"maxForce", 0.0}
        });
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const section_body body = [&](kit::property_section &section) {
            CHECK_FALSE(registry.draw_object(type, data, false, section));
        };
        (void) frame_of(frame, body);
        CHECK(number_texts(frame).empty());
        data.set("limits", true);
        (void) frame_of(frame, body);
        CHECK(number_texts(frame).size() == 1);
        data.set("drive", "SPRING");
        (void) frame_of(frame, body);
        CHECK(number_texts(frame).size() == 3);
        CHECK(record(frame).text_of(row_of(frame, "/minimumAngle")) == "Minimum Angle");
        CHECK(record(frame).text_of(row_of(frame, "/maxForce")) == "Max Force");
        CHECK(data.root()["frequency"].as_f32() == 2.0f);
    }

    TEST_CASE("property_drawer_registry - a light shows only the settings its type uses") {
        core::reflect::type_info type = {};
        type.name = "conjure.renderer.light_data";
        constexpr std::array<const char *, 9> NAMES = {
            "position", "direction", "intensity", "range", "innerRange", "falloff", "innerConeRadians",
            "outerConeRadians", "shadowResolution",
        };
        auto data = core::json::object({{"attenuation", "NATURAL"}});
        for (usize index = 0; index < NAMES.size(); ++index) {
            type.fields.push_back(float_field(NAMES[index], field_kind::F32));
            data.set(NAMES[index], static_cast<f32>(index + 1));
        }
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const section_body draw = [&](kit::property_section &section) {
            CHECK_FALSE(registry.draw_object(type, data, false, section));
        };
        const auto shown = [&](std::string_view kind) {
            data.set("type", kind);
            (void) frame_of(frame, draw);
            return number_texts(frame);
        };
        using texts = std::vector<std::string>;
        // Never the position, which is its entity's.
        CHECK(shown("DIRECTIONAL") == texts{"2", "3"});
        CHECK(shown("SPOT") == texts{"2", "3", "4", "7", "8", "9"});
        CHECK(shown("POINT") == texts{"3", "4", "5", "9"});
        CHECK(record(frame).text_of(row_of(frame, "/innerRange")) == "Inner Range");
        data.set("attenuation", "SMOOTH");
        CHECK(shown("POINT") == texts{"3", "4", "5", "6", "9"});
        // The falloff is a point light's, whatever another type still holds.
        CHECK(shown("SPOT") == texts{"2", "3", "4", "7", "8", "9"});
        // The hidden settings keep their values.
        CHECK(data.root()["position"].as_f32() == 1.0f);
        CHECK(data.root()["falloff"].as_f32() == 6.0f);
    }

    TEST_CASE("regression - F759 an f32 angle shows the same degrees for both JSON spellings") {
        core::reflect::type_info type = {};
        type.name = "test.angles";
        type.fields = {
            angle_field("current", field_kind::F32, field_unit::RADIANS),
            angle_field("legacy", field_kind::F32, field_unit::RADIANS),
        };
        // Multiplying the short decimal by the unit scale before narrowing loses one ulp in degrees.
        core::json::document object = core::json::object({{"current", 1.1}, {"legacy", static_cast<f64>(1.1f)}});
        const std::string before = object.to_string();
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        const section_body body = [&](kit::property_section &section) {
            CHECK_FALSE(registry.draw_object(type, object, false, section));
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const std::string expected = angle_text("63.02536");
        CHECK(number_texts(frame) == std::vector<std::string>{expected, expected});
        CHECK(object.to_string() == before);
    }

    TEST_CASE("property_drawer_registry - a radian field that is only shown keeps its exact value and its infinity") {
        const core::reflect::field_info loose = angle_field("loose", field_kind::F32, field_unit::RADIANS);
        const core::reflect::field_info wide = angle_field("wide", field_kind::F64, field_unit::RADIANS);
        core::reflect::field_info endless = angle_field("endless", field_kind::F32, field_unit::RADIANS);
        endless.attributes.min = 0.0;
        core::reflect::type_info type = {};
        type.name = "test.angles";
        type.fields = {loose, wide, endless};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({{"loose", 1.0}, {"wide", -1.0}, {"endless", "inf"}});
        const std::string before = object.to_string();
        bool changed = false;
        const section_body body = [&](kit::property_section &section) {
            changed = registry.draw_object(type, object, false, section) || changed;
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const std::vector<std::string> shown = number_texts(frame);
        REQUIRE(shown.size() == 3);
        CAPTURE(shown[0]);
        CAPTURE(shown[1]);
        // 1 radian is 57.2957795... degrees: the f32 field shows its float's shortest text, the f64 field its double's.
        CHECK(shown[0].starts_with("57.2957"));
        CHECK(shown[0].ends_with(kit::ANGLE_UNIT));
        CHECK(shown[1].starts_with("-57.2957795"));
        CHECK(shown[1].ends_with(kit::ANGLE_UNIT));
        CHECK(shown[2] == angle_text("inf"));
        CHECK_FALSE(changed);
        CHECK(object.to_string() == before);
    }

    TEST_CASE("property_drawer_registry - a degree field is shown as stored, an f64 or array radian field converts") {
        core::reflect::field_info slope = angle_field("slope", field_kind::F32, field_unit::DEGREES);
        slope.attributes.min = 0.0;
        slope.attributes.max = 90.0;
        const core::reflect::field_info heading = angle_field("heading", field_kind::F64, field_unit::RADIANS);
        core::reflect::field_info limits = angle_field("limits", field_kind::ARRAY, field_unit::RADIANS);
        limits.elementKind = field_kind::F32;
        limits.arrayCount = 2;
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        SUBCASE("degrees") {
            core::json::document value = float_value(45.0);
            const section_body body = [&](kit::property_section &section) {
                (void) draw_value(registry, section, "/slope", field_kind::F32, labelled("Slope", &slope), value);
            };
            (void) frame_of(frame, body);
            CHECK(number_texts(frame) == std::vector<std::string>{angle_text("45")});
            type_into(frame, body, number_in(frame, "/slope"), "30");
            CHECK(value.root().as_f64() == doctest::Approx(30.0));
            type_into(frame, body, number_in(frame, "/slope"), "120");
            CHECK(value.root().as_f64() == doctest::Approx(90.0));
        }
        SUBCASE("an f64 radian field") {
            core::json::document value = float_value(1.0);
            const section_body body = [&](kit::property_section &section) {
                (void) draw_value(registry, section, "/heading", field_kind::F64, labelled("Heading", &heading), value);
            };
            (void) frame_of(frame, body);
            const std::vector<std::string> shown = number_texts(frame);
            REQUIRE(shown.size() == 1);
            CAPTURE(shown[0]);
            CHECK(shown[0].starts_with("57.2957795"));
            CHECK(shown[0].ends_with(kit::ANGLE_UNIT));
            type_into(frame, body, number_in(frame, "/heading"), "180");
            CHECK(value.root().as_f64() == doctest::Approx(std::numbers::pi).epsilon(1.0e-9));
        }
        SUBCASE("the elements of a radian array") {
            core::reflect::type_info type = {};
            type.name = "test.limits_array";
            type.fields = {limits};
            core::json::document object = core::json::object({{"limits", core::json::array({0.5f, 1.0f})}});
            const section_body body = [&](kit::property_section &section) {
                (void) registry.draw_object(type, object, false, section);
            };
            (void) frame_of(frame, body);
            // Lists draw closed: open it, so its elements are drawn.
            click(frame, body, record(frame).find("/limits")->id);
            (void) frame_of(frame, body);
            const std::vector<std::string> shown = number_texts(frame);
            REQUIRE(shown.size() == 2);
            CAPTURE(shown[0]);
            CAPTURE(shown[1]);
            CHECK(shown[0].starts_with("28.6478"));
            CHECK(shown[0].ends_with(kit::ANGLE_UNIT));
            CHECK(shown[1].starts_with("57.2957"));
            CHECK(shown[1].ends_with(kit::ANGLE_UNIT));
            type_into(frame, body, number_in(frame, "/limits/0"), "45");
            CHECK(object.root()["limits"][0].as_f64() == doctest::Approx(std::numbers::pi / 4.0).epsilon(1.0e-6));
            CHECK(object.root()["limits"][1].as_f64() == doctest::Approx(1.0));
        }
    }

    TEST_CASE("property_drawer_registry - a drag over an angle moves in degrees and takes its step in stored units") {
        struct drag_case {
            std::string_view name = {};
            field_unit unit = field_unit::NONE;
            f64 step = 0.0;
            f64 expected = 0.0;
        };
        // 10 pixels: half a degree per pixel without a step, one step per pixel with one, whatever the unit.
        const drag_case cases[] = {
          {"radians without a step", field_unit::RADIANS, 0.0, 5.0 * std::numbers::pi / 180.0},
          {"radians with a step", field_unit::RADIANS, 0.01, 0.1},
          {"degrees without a step", field_unit::DEGREES, 0.0, 5.0},
          {"degrees with a step", field_unit::DEGREES, 0.25, 2.5},
          {"no unit with a step", field_unit::NONE, 0.01, 0.1},
          {"no unit without a step", field_unit::NONE, 0.0, 0.5},
        };
        for (const drag_case &dragged : cases) {
            CAPTURE(dragged.name);
            // A context of its own: a press where the last case pressed would be a double click, which edits the text.
            kit_test::kit_test_frame frame;
            property_drawer_registry registry = {};
            core::reflect::field_info field = angle_field("turn", field_kind::F32, dragged.unit);
            field.attributes.step = dragged.step;
            core::json::document value = float_value(0.0);
            const section_body body = [&](kit::property_section &section) {
                (void) draw_value(registry, section, "/turn", field_kind::F32, labelled("Turn", &field), value);
            };
            (void) frame_of(frame, body);
            (void) frame_of(frame, body);
            const kit::rect row = row_of(frame, "/turn").bounds;
            const kit::record_item *number = inside(frame, kit::widget_kind::NUMBER_FIELD, row);
            REQUIRE(number != nullptr);
            // A press at the field's centre, a move 10 pixels to the right in two steps, and the release.
            const math::vec2 centre = (number->bounds.min + number->bounds.max) * 0.5f;
            frame.set_mouse(centre, false);
            (void) frame_of(frame, body);
            frame.set_mouse(centre, true);
            (void) frame_of(frame, body);
            frame.set_mouse(centre + math::vec2(5.0f, 0.0f), true);
            (void) frame_of(frame, body);
            frame.set_mouse(centre + math::vec2(10.0f, 0.0f), true);
            (void) frame_of(frame, body);
            frame.set_mouse(centre + math::vec2(10.0f, 0.0f), false);
            (void) frame_of(frame, body);
            CHECK(value.root().as_f64() == doctest::Approx(dragged.expected).epsilon(1.0e-3));
        }
    }

    TEST_CASE("property_drawer_registry - a unit on a field that holds no float changes nothing") {
        // validate_layout refuses such a field; a hand-built description reaches the drawers anyway.
        core::reflect::field_info offset = angle_field("offset", field_kind::VEC3, field_unit::RADIANS);
        offset.attributes.step = 0.01;
        const core::reflect::field_info count = angle_field("count", field_kind::I32, field_unit::DEGREES);
        core::reflect::type_info type = {};
        type.name = "test.no_float";
        type.fields = {offset, count};
        property_drawer_registry registry = {};
        kit_test::kit_test_frame frame;
        core::json::document object = core::json::object({
          {"offset", core::json::array({1.0f, 2.0f, 3.0f})},
          {"count", 7},
        });
        const section_body body = [&](kit::property_section &section) {
            (void) registry.draw_object(type, object, false, section);
        };
        (void) frame_of(frame, body);
        (void) frame_of(frame, body);
        const std::vector<std::string> shown = number_texts(frame);
        CAPTURE(shown.size());
        for (const std::string &number : shown) {
            CAPTURE(number);
            CHECK(number.find(kit::ANGLE_UNIT) == std::string::npos);
        }
        CHECK(count_text(shown, "1") == 1);
        CHECK(count_text(shown, "7") == 1);
    }
}
